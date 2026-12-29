//              ---- main.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and Scott Parlane, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

// A FAT12, FAT16 and FAT32 driver for bfos
//
// By John Hawthorn

#include "stdio.h"
#include "stdlib.h"
#include "string.h"

#include "fat.h"

// For debugging: what's in the root dir, and the start of the first file
static void show_disk(fat_disk *disk){
	static fat_walk walk;
	static fat_found found;
	fat_dir first = { 0 };
	fat_walk_start(disk, &walk, 0);
	while(fat_walk_next(disk, &walk, &found)){
		if(found.entry.DIR_attr & ATTR_DIRECTORY){
			printf("FAT: '%s' is a directory\n", found.name);
			continue;
		}
		printf("FAT: '%s' is %u bytes long (starts @ %u)\n", found.name, (unsigned)found.entry.DIR_FileSize,
			(unsigned)fat_first(disk, &found.entry));
		if(first.DIR_FileSize == 0){
			first = found.entry;
		}
	}
	if(first.DIR_FileSize > 0){
		char text[128];
		size_t length = fat_read(disk, &first, 0, text, sizeof(text));
		printf("FAT: the first file starts with: %.*s\n", (int)length, text);
	}
}

static bool is_ours(const fs_disk *from, const void *data, char label[16]){
	static fat_disk disk;
	if(from->block_size != SECTOR || !fat_check(data, from->blocks, &disk)){
		return false;
	}
	strcpy(label, disk.label);
	return true;
}

static bool start(fs_disk *from){
	u8 sector[SECTOR];
	fat_disk *disk = malloc(sizeof(*disk));
	if(disk == NULL || !fs_disk_read(from, 0, 1, sector) || !fat_check(sector, from->blocks, disk)){
		free(disk);
		return false;
	}
	disk->disk = from;
	if(!fat_start(disk)){
		free(disk);
		return false;
	}
	from->fs = disk;
	show_disk(disk);
	return true;
}

static vfs_file_status read(fs_disk *from, const char *path, u64 offset, void *to, u32 *count, u64 *size){
	static fat_found found;
	fat_disk *disk = from->fs;
	if(!fat_find(disk, path, strlen(path), &found)){
		return vfs_file_not_found;
	}
	if(found.entry.DIR_attr & ATTR_DIRECTORY){
		return vfs_file_is_directory;
	}
	*size = found.entry.DIR_FileSize;
	const u64 left = (offset < *size) ? *size - offset : 0;
	*count = (left < *count) ? left : *count;
	return (*count == 0 || fat_read(disk, &found.entry, offset, to, *count) == *count) ? vfs_file_ok : vfs_file_error;
}

static int list(fs_disk *from, const char *path, size_t first, vfs_file_entry *to, size_t max){
	return fat_list(from->fs, path, first, to, max);
}

static vfs_file_status write(fs_disk *from, const vfs_file_ask *ask, u64 *size){
	return fat_write(from->fs, ask, size);
}

int main(void){
	static const fs_driver driver = {
		.name = "FAT",
		.type = "FAT",
		.check_size = SECTOR,
		.is_ours = is_ours,
		.start = start,
		.read = read,
		.list = list,
		.write = write,
	};
	return fs_driver_main(&driver);
}
