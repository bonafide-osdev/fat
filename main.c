#include "stdio.h"
#include "types.h"
#include "os.h"
#include "uvfs.h"
#include "threads.h"
#include "fat.h"
#include "block.h"
#include "diag.h"

thread_num vfs;

static bool disk_read(char *buffer, thread_num device_handler, u32 did, u32 sector, u32 numsects){
	u32 code;

	struct block_request diskrequest;
	diskrequest.did = did;
	diskrequest.sector = sector;
	diskrequest.nbsector = numsects;
	
	send_ipc(device_handler, CODE_disk_read, &diskrequest, sizeof(struct block_request), NULL, 0);

	receive_ipc_from(device_handler, &code, buffer, (numsects * 512), NULL, 0);
	
	return code == 1;
}

static bool is_fat(fat16_bpb_t *bpb){
	if(bpb->bs_jmpboot[0] == 0xeb){
		if(bpb->bs_jmpboot[2] != 0x90){
			return false;
		}
	}else if(bpb->bs_jmpboot[0] != 0xe9){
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

static int get_fat_type(fat16_bpb_t *bpb){
	u32 root_dir_sectors = ((bpb->bpb_roots * 32) + (bpb->bpb_bytesPerSector - 1)) / bpb->bpb_bytesPerSector;
	printf("root dir sectors == %u\n", (unsigned)root_dir_sectors);
	
	u32 fatsize;
	if(bpb->bpb_FATSz16 != 0){
		fatsize = bpb->bpb_FATSz16;
	}else{
		fatsize = ((fat32_bpb_t *)bpb)->bpb_FATSz32;
	}
	
	u32 total_sectors;
	if(bpb->bpb_totalSectors16 != 0){
		total_sectors = bpb->bpb_totalSectors16;
	}else{
		total_sectors = bpb->bpb_totalSectors32;
	}
	
	u32 first_data_sect = bpb->bpb_reservedSectors + (bpb->bpb_numfats * fatsize) + root_dir_sectors;
	
	printf("fat size: %u\n", (unsigned)fatsize);
	printf("total sectors: %u\n", (unsigned)total_sectors);
	printf("first data sector: %u\n", (unsigned)first_data_sect);
	
	
	u32 data_sec = total_sectors > first_data_sect ? total_sectors - first_data_sect : 0;
	u32 cluster_count = data_sec / bpb->bpb_sectorsPerCluster;

	if(cluster_count < 4085){
		printf("fat 12 detected\n");
		return 12;
	}else if(cluster_count < 65525){
		printf("fat 16 detected\n");
		return 16;
	}else{
		printf("fat 32 detected\n");
		return 32;
	}
}

void entry(void){
	set_ipc_name("fatfs");

	vfs = get_vfs();
	
	char name[] = "fatfs";
	send_ipc(vfs, CODE_vfs_add_fs, name, sizeof(name), NULL, 0);

	u32 code;
	thread_num sender;
	detectfs_request request;
	// one boot sector, kept for every request
	static char buffer[512];

	while(1){
		receive_ipc(&sender, &code, &request, sizeof(detectfs_request), NULL, 0);
		if(code == CODE_vfs_detect_fs){
			if(request.device_handler.pid == INVALID_PID || request.device_handler.tid == INVALID_TID){
				printf("Invalid device handler!\n");
				send_ipc(sender, false, NULL, 0, NULL, 0);
			}else if(!disk_read(buffer, request.device_handler, request.did, 0, 1)){
				dprintf("fat: couldn't read the boot sector\n");
				send_ipc(sender, false, NULL, 0, NULL, 0);
			}else if(is_fat((fat16_bpb_t *)buffer)){
				get_fat_type((fat16_bpb_t *)buffer);

				send_ipc(sender, true, NULL, 0, NULL, 0);
			}else{
				printf("not fat volume!\n");
				send_ipc(sender, false, NULL, 0, NULL, 0);
			}
		}else{
			dprintf("fat: unknown IPC code 0x%x\n", (unsigned)code);
		}
	}
}
