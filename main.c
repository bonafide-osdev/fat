/*******************************************************************
 ** An 'in the works' FAT driver for bfos                         **
 **                                                               **
 ** Loads up the FAT tables, root directory, and has functions for**
 ** reading files when ready.                                     **
 **                                                               **
 ** TODO: fat 16/32 are currently unsupported.                  **
 **                                                               **
 ** By John Hawthorn                                              **
 *******************************************************************/

#include "stdio.h"
#include "types.h"
#include "os.h"
#include "vfs/vfs.h"
#include "threads.h"
#include "fat.h"
#include "block.h"
#include "diag.h"
#include "malloc.h"
#include "string.h"

#include "debug.h"

thread_num vfs;

bool disk_read(char *buffer, thread_num device_handler, u32 did, u32 sector, u32 numsects){
	u32 code;

	struct block_request diskrequest;
	diskrequest.did = did;
	diskrequest.sector = sector;
	diskrequest.nbsector = numsects;
	
	send_ipc(device_handler, CODE_disk_read, &diskrequest, sizeof(struct block_request), NULL, 0);

	// (the reply can come from any of the driver's threads: the IDE driver's
	// interrupt thread answers, as in ext2 from svn r503)
	device_handler.tid = INVALID_TID;
	receive_ipc_from(device_handler, &code, buffer, (numsects * 512), NULL, 0);
	
	return code == 1;
}

static bool is_fat(fat16_bpb_t *bpb){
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

static int get_fat_type(fat_disk *disk){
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

// Read count of the volume's sectors from sector into buffer (the block
// drivers read 512 byte sectors)
bool fat_read_sectors(fat_disk *disk, void *buffer, u32 sector, u32 count){
	u32 per_sector = disk->bpb->bpb_bytesPerSector / 512;
	
	for(u32 i = 0; i < count * per_sector; i++){
		if(!disk_read((char *)buffer + i * 512, disk->handler, disk->did, sector * per_sector + i, 1)){
			return false;
		}
	}
	return true;
}

static bool read_fat(fat_disk *disk){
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
	return fat_read_sectors(disk, disk->rootdir, disk->rootdir_sect, disk->root_dir_sectors);
}

void entry(void){
	set_ipc_name("fatfs");

	vfs = get_vfs();
	
	char name[] = "fatfs";
	send_ipc(vfs, VFS_dev_add_fs, name, sizeof(name), NULL, 0);

	u32 code;
	thread_num sender;
	device_details_t request;
	// one boot sector, kept for every request
	static char buffer[512];

	while(1){
		receive_ipc(&sender, &code, &request, sizeof(device_details_t), NULL, 0);
		if(code == VFS_dev_detect_fs){
			if(request.handler.pid == INVALID_PID || request.handler.tid == INVALID_TID){
				printf("Invalid device handler!\n");
				send_ipc(sender, false, NULL, 0, NULL, 0);
			}else if(!disk_read(buffer, request.handler, request.did, 0, 1)){
				dprintf("fat: couldn't read the boot sector\n");
				send_ipc(sender, false, NULL, 0, NULL, 0);
			}else if(is_fat((fat16_bpb_t *)buffer)){
				// kept, for reading the volume later
				fat_disk *disk = malloc(sizeof(fat_disk));
				fat16_bpb_t *bpb = malloc(sizeof(buffer));
				
				if(disk == NULL || bpb == NULL){
					free(disk);
					free(bpb);
					send_ipc(sender, false, NULL, 0, NULL, 0);
					continue;
				}
				memcpy(bpb, buffer, sizeof(buffer));
				
				disk->handler = request.handler;
				disk->did = request.did;
				disk->bpb = bpb;
				disk->fat = NULL;
				disk->rootdir = NULL;
				
				disk->type = get_fat_type(disk);
				printf("fat %d detected\n", disk->type);
				
				if(disk->type == 12 && read_fat(disk)){
					fat12_test(disk);
				}
				
				send_ipc(sender, true, NULL, 0, NULL, 0);
			}else{
				printf("not fat volume!\n");
				send_ipc(sender, false, NULL, 0, NULL, 0);
			}
		}else if(code == VFS_dev_file_op){
//			vfs_fs_file_request *ffr = (vfs_fs_file_request *)buffer;
//			if(ffr->type == OPEN){
//				char *path = malloc(ffr->length + 1);
//				receive_ipc_from(vfs, &code, path , ffr->length+1 , NULL , 0);
				/* if(find_file(path,ffr->mimetype) == NULL){ (does the file exist)
					if((ffr->mode & 2) == 2){ // if not
						touch(path,ffr->mimetype); // attempt to create file
						if(find_file(path,ffr->mimetype) == NULL){ // still not there
							ffr->fs_id = 0; // error (cannot open file)
							ffr->length = VFS_err_no_file; // no such file
							send_ipc(vfs, VFS_dev_file_op,ffr, sizeof(vfs_fs_file_request), NULL, 0); // tell vfs
						}else{ // if it got created , open normally
							fatfs_open(ffr,path); // open the file , return the status
						}
					}else{ // not in write mode , WILL NOT create the file
						ffr->fs_id = 0; // error (cannot open file)
						ffr->length = VFS_err_no_file; // no such file
						send_ipc(vfs, VFS_dev_file_op,ffr, sizeof(vfs_fs_file_request), NULL, 0);
					}
				}else{ // file exists
					fatfs_open(ffr,path); // open the file , return the status
				} // done
				*/
//				free(path);
//			}else{ // possibly read or write
//				dprintf("Unknown file operation 0x%x\n",ffr->type);
//			}
		}else{
			dprintf("fat: unknown IPC code 0x%x\n", (unsigned)code);
		}
	}
}
