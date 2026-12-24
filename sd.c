//              ---- sd.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "sys/os.h"

#include "fat.h"

#define WAIT 1000 // (in 100ths of a second)

// Ask the disk's driver for as much as it can send at once, and wait for that
static bool read_some(fat_disk *disk, u64 block, u32 count, void *to){
	static u32 uid = 0;
	static union {
		vfs_disk_read_reply reply;
		char data[sizeof(vfs_disk_read_reply) + VFS_DISK_READ_MAX];
	} r;
	const vfs_disk_read vdr = {
		.header = { VFS_DISK_READ, sizeof(vdr) - sizeof(vfs_packet) },
		.localid = disk->localid,
		.uid = ++uid,
		.block = disk->first + block,
		.count = count,
	};
	if(!ipc_reply(disk->driver, (void *)&vdr, sizeof(vdr), NULL, 0)){
		return false;
	}
	u64 start, now;
	get_time(&start);
	do{
		cap_id from = disk->driver;
		size_t size = ipc_recv(&from, &r, sizeof(r), NULL, 0, true);
		if(size >= sizeof(r.reply) && r.reply.header.type == VFS_DISK_READ && r.reply.uid == uid){
			if(r.reply.count != count || size != sizeof(r.reply) + count * SECTOR){
				return false;
			}
			memcpy(to, r.reply.data, count * SECTOR);
			return true;
		}
		if(size == 0){
			yield(); // (NPM's doesn't wait, and MM's doesn't if the driver's gone)
		}
		get_time(&now);
	}while(now - start < WAIT);
	return false;
}

// Send the driver something to do that's this type, and wait for it to say how much it's done
static bool ask_driver(fat_disk *disk, const void *ask, size_t size, u32 type, u32 uid, u32 count){
	vfs_disk_read_reply reply;
	if(!ipc_reply(disk->driver, (void *)ask, size, NULL, 0)){
		return false;
	}
	u64 start, now;
	get_time(&start);
	do{
		cap_id from = disk->driver;
		const size_t got = ipc_recv(&from, &reply, sizeof(reply), NULL, 0, true);
		if(got == sizeof(reply) && reply.header.type == type && reply.uid == uid){
			return reply.count == count;
		}
		if(got == 0){
			yield(); // (NPM's doesn't wait, and MM's doesn't if the driver's gone)
		}
		get_time(&now);
	}while(now - start < WAIT);
	return false;
}

static u32 last_uid = 0;

static bool write_some(fat_disk *disk, u64 block, u32 count, const void *from){
	static union {
		vfs_disk_write write;
		char data[sizeof(vfs_disk_write) + VFS_DISK_READ_MAX];
	} m;
	const size_t length = (size_t)count * SECTOR;
	m.write = (vfs_disk_write){
		.header = { VFS_DISK_WRITE, sizeof(vfs_disk_write) - sizeof(vfs_packet) + length },
		.localid = disk->localid,
		.uid = ++last_uid,
		.block = disk->first + block,
		.count = count,
	};
	memcpy(m.write.data, from, length);
	return ask_driver(disk, &m, sizeof(vfs_disk_write) + length, VFS_DISK_WRITE, last_uid, count);
}

bool sd_sync(fat_disk *disk){
	const vfs_disk_sync vds = {
		.header = { VFS_DISK_SYNC, sizeof(vds) - sizeof(vfs_packet) },
		.localid = disk->localid,
		.uid = ++last_uid,
	};
	return ask_driver(disk, &vds, sizeof(vds), VFS_DISK_SYNC, last_uid, 1);
}

bool sd_write(fat_disk *disk, u64 block, u32 count, const void *from){
	const u32 max = VFS_DISK_READ_MAX / SECTOR;
	for(u32 done = 0; done < count; done += max){
		u32 some = (count - done < max) ? count - done : max;
		if(!disk->writable || !write_some(disk, block + done, some, (const char *)from + (size_t)done * SECTOR)){
			// (what's here might not be what's there now, so writing more could make it worse)
			printf("FAT: couldn't write to the disk, so it's read-only from now on\n");
			disk->writable = false;
			return false;
		}
	}
	return true;
}

bool sd_read(fat_disk *disk, u64 block, u32 count, void *to){
	const u32 max = VFS_DISK_READ_MAX / SECTOR;
	for(u32 done = 0; done < count; done += max){
		u32 some = (count - done < max) ? count - done : max;
		if(!read_some(disk, block + done, some, (char *)to + (size_t)done * SECTOR)){
			printf("FAT: couldn't read from the disk\n");
			return false;
		}
	}
	return true;
}

// For debugging: what's in the root dir, and the start of the first file
static void show_disk(fat_disk *disk){
	const fat_dir *first = NULL;
	for(size_t i = 0; i < disk->rootdir_size * (SECTOR / sizeof(fat_dir)); i++){
		const fat_dir *entry = &disk->rootdir[i];
		if(entry->DIR_name[0] == 0){
			break; // (there are no more)
		}
		if(entry->DIR_name[0] == 0xE5 || (entry->DIR_attr & ATTR_VOLUME_ID)){
			continue; // (it's been deleted, or isn't a file)
		}
		char name[13];
		fat_name(entry, name);
		if(entry->DIR_attr & ATTR_DIRECTORY){
			printf("FAT: '%s' is a directory\n", name);
			continue;
		}
		printf("FAT: '%s' is %u bytes long (starts @ %u)\n", name, (unsigned)entry->DIR_FileSize, entry->DIR_FstClusLO);
		if(first == NULL && entry->DIR_FileSize > 0){
			first = entry;
		}
	}
	if(first != NULL){
		char text[128];
		size_t length = fat_read(disk, first, 0, text, sizeof(text));
		printf("FAT: the first file starts with: %.*s\n", (int)length, text);
	}
}

static fat_disk *disks = NULL;

fat_disk *sd_find(u32 id){
	fat_disk *disk = disks; // (the newest is first)
	while(disk != NULL && disk->id != id){
		disk = disk->next;
	}
	return disk;
}

void sd_add_disk(const fat_disk *from){
	fat_disk *disk = malloc(sizeof(fat_disk));
	if(disk == NULL){
		printf("FAT: no memory for a disk\n");
		return;
	}
	*disk = *from;
	disk->last_new = 1;
	disk->fat = malloc((size_t)disk->fat_size * SECTOR);
	disk->fat_changed = calloc(disk->fat_size, sizeof(bool));
	disk->rootdir = malloc((size_t)disk->rootdir_size * SECTOR);
	if(disk->fat == NULL || disk->fat_changed == NULL || disk->rootdir == NULL
	   || !sd_read(disk, disk->fat_sect, disk->fat_size, disk->fat)
	   || !sd_read(disk, disk->rootdir_sect, disk->rootdir_size, disk->rootdir)){
		printf("FAT: can't use this disk\n");
		free(disk->fat);
		free(disk->fat_changed);
		free(disk->rootdir);
		free(disk);
		return;
	}
	show_disk(disk);
	disk->next = disks;
	disks = disk;
}
