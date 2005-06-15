// Recognising a FAT volume, and reading what describes it (svn r651 moved
// these out of main.c)
#include "types.h"
#include "stdio.h"
#include "malloc.h"

#include "fat.h"

bool is_fat(fat16_bpb_t *bpb){
	if(bpb->bs_jmpboot[0] == 0xeb){
		if(bpb->bs_jmpboot[2] != 0x90){
			printf("Incorrect Second Byte of Bootsector jumpcode (%i)\n", bpb->bs_jmpboot[2]);
			return false;
		}
	}else if(bpb->bs_jmpboot[0] != 0xe9){
		printf("Incorrect Bootsector jumpcode (%i)\n", bpb->bs_jmpboot[0]);
		return false;
	}

	switch(bpb->bpb_bytesPerSector){
		case 512:
		case 1024:
		case 2048:
		case 4096:
			break;
		default:
			return false;
	}

	switch(bpb->bpb_sectorsPerCluster){
		case 1:
		case 2:
		case 4:
		case 8:
		case 16:
		case 32:
		case 64:
		case 128:
			break;
		default:
			printf("ERROR: bad number of sectors per cluster (%u)\n", (unsigned)bpb->bpb_sectorsPerCluster);
			return false;
	}
	
	if(bpb->bpb_bytesPerSector * bpb->bpb_sectorsPerCluster > 32*1024){
		printf("WARNING: bytes per cluster calculates to be over 32k!!!\nWill not work with some fat drivers\n");
	}
	
	if(bpb->bpb_reservedSectors == 0){
		printf("FAT: ERROR - no reserved sectors\n");
		return false;
	}
	printf("%u reserved sectors\n", (unsigned)bpb->bpb_reservedSectors);
	
	if(bpb->bpb_numfats != 2){
		printf("WARNING: number of FATs (%u) isn't 2\nWill not work with some fat drivers\n", (unsigned)bpb->bpb_numfats);
	}
	printf("%u FATs\n", (unsigned)bpb->bpb_numfats);
	
	switch(bpb->bpb_media){
		case 0xf0:
		case 0xf8:
		case 0xf9:
		case 0xfa:
		case 0xfb:
		case 0xfc:
		case 0xfd:
		case 0xfe:
		case 0xff:
			break;
		default:
			printf("Invalid Media type 0x%x\n", (unsigned)bpb->bpb_media);
			return false;
	}
	
	// (these fields are space padded, not terminated)
	printf("Found fat volume '%.11s' created by %.8s\n", bpb->bs_volumeName, bpb->bs_oemName);
	
	printf("Disk says type is '%.8s'\n", bpb->bs_fsType);
	
	return true;
}

int get_fat_type(fat_disk *disk){
	fat16_bpb_t *bpb = disk->bpb;
	
	disk->root_dir_sectors = ((bpb->bpb_roots * 32) + (bpb->bpb_bytesPerSector - 1)) / bpb->bpb_bytesPerSector;
	printf("root dir sectors == %u\n", (unsigned)disk->root_dir_sectors);

	if(bpb->bpb_FATSz16 != 0){
		disk->fatsize = bpb->bpb_FATSz16;
	}else{
		disk->fatsize = ((fat32_bpb_t *)bpb)->bpb_FATSz32;
	}
	
	if(bpb->bpb_totalSectors16 != 0){
		disk->total_sectors = bpb->bpb_totalSectors16;
	}else{
		disk->total_sectors = bpb->bpb_totalSectors32;
	}
	
	// the root directory follows the FATs, and the data follows it
	disk->rootdir_sect = bpb->bpb_reservedSectors + (bpb->bpb_numfats * disk->fatsize);
	disk->first_data_sect = disk->rootdir_sect + disk->root_dir_sectors;
	
	printf("fat size: %u\n", (unsigned)disk->fatsize);
	printf("total sectors: %u\n", (unsigned)disk->total_sectors);
	printf("first data sector: %u\n", (unsigned)disk->first_data_sect);
	
	
	u32 data_sec = disk->total_sectors > disk->first_data_sect ? disk->total_sectors - disk->first_data_sect : 0;
	u32 cluster_count = data_sec / bpb->bpb_sectorsPerCluster;
	
	if(cluster_count < 4085){
		return 12;
	}else if(cluster_count < 65525){
		return 16;
	}else{
		return 32;
	}
}

bool read_fat(fat_disk *disk){
	u32 bytes = disk->fatsize * disk->bpb->bpb_bytesPerSector;
	
	printf("total FAT size: %u bytes\n", (unsigned)bytes);

	printf("reading FAT\n");
	
	disk->fat = malloc(bytes);
	if(disk->fat == NULL){
		return false;
	}
	
	if(!fat_read_sectors(disk, disk->fat, disk->bpb->bpb_reservedSectors, disk->fatsize)){
		return false;
	}
	
	printf("reading root dir (sector %u)\n", (unsigned)disk->rootdir_sect);
	disk->rootdir = malloc(disk->root_dir_sectors * disk->bpb->bpb_bytesPerSector);
	if(disk->rootdir == NULL){
		return false;
	}
	if (!fat_read_sectors(disk, disk->rootdir, disk->rootdir_sect, disk->root_dir_sectors))
		return false;
	printf("done\n");	// (svn r748)
	return true;
}
