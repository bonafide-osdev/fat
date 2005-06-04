/*******************************************************************
 ** A FAT12 driver for bfos                                       **
 **                                                               **
 ** TODO: Fat 16 and 32 are currently unsupported.                **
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

fat_disk disks[MAX_DISKS];
fat_file files[MAX_FILES];

// The volume a request from the VFS is for (its id, from our answer to
// VFS_dev_detect_fs, is the index + 1): NULL if there isn't one
static fat_disk *find_disk(u32 fs_dev_id){
	if(fs_dev_id == 0 || fs_dev_id > MAX_DISKS || !disks[fs_dev_id - 1].exists){
		return NULL;
	}
	return &disks[fs_dev_id - 1];
}

// Detects whether request's drive holds a FAT volume: its id (from 1) if it
// does, and it's read, else 0
static u32 detect(device_details_t *request){
	// one boot sector, kept for every request
	static char buffer[512];
	
	if(request->handler.pid == INVALID_PID || request->handler.tid == INVALID_TID){
		printf("Invalid device handler!\n");
		return 0;
	}
	if(!disk_read(buffer, request->handler, request->did, 0, 1)){
		dprintf("fat: couldn't read the boot sector\n");
		return 0;
	}
	if(!is_fat((fat16_bpb_t *)buffer)){
		printf("not fat volume!\n");
		return 0;
	}
	
	int i;
	for(i = 0; i < MAX_DISKS; i++){
		if(!disks[i].exists) break;
	}
	if(i == MAX_DISKS){
		printf("FAT: OUT OF DISKS!!!!!!\n");
		return 0;
	}
	
	// kept, for reading the volume later
	fat_disk *disk = &disks[i];
	fat16_bpb_t *bpb = malloc(sizeof(buffer));
	if(bpb == NULL){
		return 0;
	}
	memcpy(bpb, buffer, sizeof(buffer));
	
	disk->handler = request->handler;
	disk->did = request->did;
	disk->bpb = bpb;
	disk->fat = NULL;
	disk->rootdir = NULL;
	
	disk->type = get_fat_type(disk);
	printf("fat %d detected\n", disk->type);
	
	// (only FAT12 is read)
	if(disk->type != 12 || !read_fat(disk)){
		free(disk->fat);
		free(disk->rootdir);
		free(bpb);
		return 0;
	}
	disk->exists = true;
	
	//fat12_test(disk);
	
	return (u32)i + 1;
}

// Opens the file ffr asks for (its path follows, from the VFS), and answers
static void file_open(vfs_fs_file_request *ffr){
	u32 code;
	static char path[MAX_PATH];
	
	receive_ipc_from(vfs, &code, path, sizeof(path), NULL, 0);
	path[sizeof(path) - 1] = '\0';
	printf("open(%s)\n", path);
	
	fat_disk *disk = find_disk(ffr->fs_dev_id);
	ffr->fs_id = disk == NULL ? 0 : fat12_open(disk, path);
	
	if(ffr->fs_id == 0){
		printf("%s: no such file or directory\n", path);
		ffr->length = VFS_err_no_file; // no such file
	}
	send_ipc(vfs, VFS_dev_file_op, ffr, sizeof(vfs_fs_file_request), NULL, 0);
}

// Reads ffr->length bytes from ffr->offset of the open file ffr->fs_id,
// and answers with them (fewer if the file ends first)
static void file_read(vfs_fs_file_request *ffr){
	fat_disk *disk = find_disk(ffr->fs_dev_id);
	u32 length = 0;
	char *fdata = disk == NULL ? NULL : fat12_read(disk, (u16)ffr->fs_id, &length);
	
	if(fdata == NULL){
		ffr->fs_id = 0; // error
		ffr->length = VFS_err_invalid_file_handler;
	}else if(ffr->offset > length){
		ffr->fs_id = 0; // error
		ffr->length = VFS_err_file_data_oor;
	}else if(ffr->length > length - ffr->offset){
		ffr->length = length - ffr->offset; // (only what's there: a short read)
	}
	
	if(ffr->fs_id != 0 && ffr->length != 0){
		size_t size = (size_t)ffr->length;
		void *temp_buff = virt_alloc(size);
		if(temp_buff != NULL){
			memcpy(temp_buff, fdata + ffr->offset, size);
			send_ipc(vfs, VFS_dev_file_op, ffr, sizeof(vfs_fs_file_request), temp_buff, size);
			virt_free(temp_buff, size);
			free(fdata);
			return;
		}
		ffr->fs_id = 0; // error
		ffr->length = VFS_err_file_data_oor;
	}
	send_ipc(vfs, VFS_dev_file_op, ffr, sizeof(vfs_fs_file_request), NULL, 0);
	free(fdata);
}

// Answers with the size of the open file ffr->fs_id (stdio asks, to buffer
// it: svn r696)
static void file_size(vfs_fs_file_request *ffr){
	u32 size;
	if(fat12_size((u16)ffr->fs_id, &size)){
		ffr->length = size;
	}else{
		ffr->fs_id = 0; // error
		ffr->length = VFS_err_invalid_file_handler;
	}
	send_ipc(vfs, VFS_dev_file_op, ffr, sizeof(vfs_fs_file_request), NULL, 0);
}

void entry(void){
	set_ipc_name("fatfs");
	
	for(int i = 0; i < MAX_DISKS; i++){
		disks[i].exists = false;
	}
	for(int i = 0; i < MAX_FILES; i++){
		files[i].exists = false;
	}

	vfs = get_vfs();
	
	char name[] = "fatfs";
	send_ipc(vfs, VFS_dev_add_fs, name, sizeof(name), NULL, 0);

	u32 code;
	thread_num sender;
	// what the VFS sends: a drive to detect, or a file operation
	union {
		device_details_t device;
		vfs_fs_file_request file;
	} request;

	while(1){
		receive_ipc(&sender, &code, &request, sizeof(request), NULL, 0);
		
		if(code == VFS_dev_detect_fs){
			send_ipc(sender, detect(&request.device), NULL, 0, NULL, 0);
		}else if(code == VFS_dev_file_op){
			if(request.file.type == OPEN){
				file_open(&request.file);
			}else if(request.file.type == READ){
				file_read(&request.file);
			}else if(request.file.type == GETFILESZ){
				file_size(&request.file);
			}else{
				// (answered, so whoever asked isn't left waiting)
				dprintf("Unknown file operation 0x%x\n", (unsigned)request.file.type);
				request.file.fs_id = 0; // error
				request.file.length = VFS_err_invalid_file_handler;
				send_ipc(vfs, VFS_dev_file_op, &request.file, sizeof(vfs_fs_file_request), NULL, 0);
			}
		}else{
			dprintf("fat: unknown IPC code 0x%x\n", (unsigned)code);
		}
	}
}
