//              ---- detect.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and Scott Parlane, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#include "stdio.h"
#include "string.h"

#include "fat.h"

static bool is_fat(const fat_bpb *bpb){
	if(!(bpb->bs_jmpboot[0] == 0xEB && bpb->bs_jmpboot[2] == 0x90) && bpb->bs_jmpboot[0] != 0xE9){
		printf("FAT: Incorrect Bootsector jumpcode (0x%x)\n", bpb->bs_jmpboot[0]);
		return false;
	}
	u8 spc = bpb->bpb_sectorsPerCluster;
	if(spc == 0 || (spc & (spc - 1)) != 0){
		printf("FAT: bad number of sectors per cluster (%u)\n", spc);
		return false;
	}
	if(bpb->bpb_bytesPerSector != SECTOR){
		printf("FAT: can't use sectors of %u bytes\n", bpb->bpb_bytesPerSector);
		return false;
	}
	if(bpb->bpb_reservedSectors == 0){
		printf("FAT: no reserved sectors\n");
		return false;
	}
	if(bpb->bpb_media != 0xF0 && bpb->bpb_media < 0xF8){
		printf("FAT: Invalid Media type 0x%x\n", bpb->bpb_media);
		return false;
	}
	if(bpb->bpb_numfats == 0){
		printf("FAT: no FATs\n");
		return false;
	}
	return true;
}

bool fat_check(const void *sector, u64 blocks, fat_disk *disk){
	const u8 *from = sector;
	fat_bpb bpb;
	fat32_bpb bpb32;
	fat_bs bs;
	memcpy(&bpb, from, sizeof(bpb));
	if(!is_fat(&bpb)){
		return false;
	}
	memcpy(&bpb32, from + sizeof(bpb), sizeof(bpb32));
	const bool is_32 = (bpb.bpb_FATSz16 == 0);
	memcpy(&bs, from + sizeof(bpb) + (is_32 ? sizeof(bpb32) : 0), sizeof(bs));
	const u32 total = (bpb.bpb_totalSectors16 != 0) ? bpb.bpb_totalSectors16 : bpb.bpb_totalSectors32;
	memset(disk, 0, sizeof(*disk));
	disk->sectors_per_cluster = bpb.bpb_sectorsPerCluster;
	disk->fat_sect = bpb.bpb_reservedSectors;
	disk->fat_size = is_32 ? bpb32.bpb_FATSz32 : bpb.bpb_FATSz16;
	disk->fat_count = bpb.bpb_numfats;
	const u64 rootdir_sect = disk->fat_sect + (u64)bpb.bpb_numfats * disk->fat_size;
	disk->rootdir_size = (bpb.bpb_roots * sizeof(fat_dir) + SECTOR - 1) / SECTOR;
	if(total > blocks || rootdir_sect + disk->rootdir_size >= total){
		printf("FAT: it doesn't fit on the disk\n");
		return false;
	}
	disk->rootdir_sect = rootdir_sect;
	disk->first_data_sect = disk->rootdir_sect + disk->rootdir_size;
	disk->clusters = (total - disk->first_data_sect) / disk->sectors_per_cluster;
	// (how many there are decides which of these it is)
	disk->type = is_32 ? 32 : (disk->clusters < 4085) ? 12 : 16;
	// (there could be more than its FAT has room for)
	const u64 in_fat = (u64)disk->fat_size * SECTOR * 8 / disk->type;
	if(in_fat < 3){
		return false;
	}
	if(disk->clusters > in_fat - 2){
		disk->clusters = in_fat - 2;
	}
	if(is_32){
		if(bpb32.bpb_version != 0 || disk->rootdir_size != 0 || disk->clusters > 0x0FFFFFF5
		   || !fat_is_cluster(disk, bpb32.bpb_rootCluster)){
			printf("FAT: not a FAT32 that we know\n");
			return false;
		}
		disk->root_cluster = bpb32.bpb_rootCluster;
		if(bpb32.bpb_FSInfo != 0 && bpb32.bpb_FSInfo < bpb.bpb_reservedSectors){
			disk->info_sect = bpb32.bpb_FSInfo;
		}
		if(bpb32.bpb_extFlags & 0x80){
			const u32 which = bpb32.bpb_extFlags & 0xF;
			if(which >= disk->fat_count){
				return false;
			}
			disk->fat_sect += which * disk->fat_size;
			disk->fat_count = 1;
		}
	}
	printf("FAT: Found fat volume '%.11s' created by %.8s\n", bs.bs_volumeName, bpb.bs_oemName);
	if(bs.bs_bootsig == 0x29 && memcmp(bs.bs_volumeName, "NO NAME    ", 11) != 0){
		memcpy(disk->label, bs.bs_volumeName, 11);
	}
	printf("FAT: it's FAT%i, with %u clusters of %u sectors\n", disk->type, (unsigned)disk->clusters,
		(unsigned)disk->sectors_per_cluster);
	return true;
}
