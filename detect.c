//              ---- detect.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#include "stdio.h"
#include "string.h"

#include "fat.h"

static bool is_fat(const fat16_bpb_t *bpb){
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
	fat16_bpb_t bpb;
	memcpy(&bpb, sector, sizeof(bpb));
	if(!is_fat(&bpb)){
		return false;
	}
	if(bpb.bpb_FATSz16 == 0){
		printf("FAT: it's FAT32, which isn't supported yet\n");
		return false;
	}
	u32 total = (bpb.bpb_totalSectors16 != 0) ? bpb.bpb_totalSectors16 : bpb.bpb_totalSectors32;
	disk->sectors_per_cluster = bpb.bpb_sectorsPerCluster;
	disk->fat_sect = bpb.bpb_reservedSectors;
	disk->fat_size = bpb.bpb_FATSz16;
	disk->fat_count = bpb.bpb_numfats;
	disk->rootdir_sect = disk->fat_sect + bpb.bpb_numfats * disk->fat_size;
	disk->rootdir_size = (bpb.bpb_roots * sizeof(fat_dir) + SECTOR - 1) / SECTOR;
	disk->first_data_sect = disk->rootdir_sect + disk->rootdir_size;
	if(total > blocks || disk->first_data_sect >= total){
		printf("FAT: it doesn't fit on the disk\n");
		return false;
	}
	disk->clusters = (total - disk->first_data_sect) / disk->sectors_per_cluster;
	disk->type = (disk->clusters < 4085) ? 12 : 16; // (this is what decides it)
	// (there could be more than its FAT has room for)
	const u32 in_fat = (disk->type == 12) ? disk->fat_size * SECTOR * 2 / 3 : disk->fat_size * SECTOR / 2;
	if(in_fat < 3){
		return false;
	}
	if(disk->clusters > in_fat - 2){
		disk->clusters = in_fat - 2;
	}
	printf("FAT: Found fat volume '%.11s' created by %.8s\n", bpb.bs_volumeName, bpb.bs_oemName);
	disk->label[0] = '\0';
	if(bpb.bs_bootsig == 0x29 && memcmp(bpb.bs_volumeName, "NO NAME    ", 11) != 0){
		memcpy(disk->label, bpb.bs_volumeName, 11);
		disk->label[11] = '\0';
	}
	printf("FAT: it's FAT%i, with %u clusters of %u sectors\n", disk->type, (unsigned)disk->clusters,
		(unsigned)disk->sectors_per_cluster);
	return true;
}
