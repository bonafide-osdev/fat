//              ---- file.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#include "ctype.h"
#include "stdlib.h"
#include "string.h"

#include "fat.h"

#define DIR_MAX (1024 * 1024) // (in bytes. They can have 65536 entries, which is twice this, but don't)

// Is this what a directory entry is called ? (FAT's names are all in capitals)
static bool is_name(const fat_dir *entry, const char *name, size_t length){
	char ours[13];
	fat_name(entry, ours);
	for(size_t i = 0; i < length; i++){
		if(ours[i] == '\0' || toupper((unsigned char)name[i]) != ours[i]){
			return false;
		}
	}
	return ours[length] == '\0';
}

static bool find_in(const fat_dir *entries, size_t count, const char *name, size_t length, fat_dir *found){
	for(size_t i = 0; i < count && entries[i].DIR_name[0] != 0; i++){
		if(entries[i].DIR_name[0] != 0xE5 && !(entries[i].DIR_attr & ATTR_VOLUME_ID) && is_name(&entries[i], name, length)){
			*found = entries[i];
			return true;
		}
	}
	return false;
}

// Find something in a directory that isn't the root one
static bool find_in_dir(fat_disk *disk, const fat_dir *dir, const char *name, size_t length, fat_dir *found){
	const size_t cluster = (size_t)disk->sectors_per_cluster * SECTOR;
	char *entries = malloc(cluster);
	bool ok = false, more = (entries != NULL);
	for(size_t at = 0; more && !ok && at < DIR_MAX; at += cluster){
		// (their sizes are 0: they end when their clusters do)
		more = fat_read_at(disk, dir->DIR_FstClusLO, at, entries, cluster) == cluster;
		ok = more && find_in((const fat_dir *)entries, cluster / sizeof(fat_dir), name, length, found);
	}
	free(entries);
	return ok;
}

bool fat_find(fat_disk *disk, const char *path, fat_dir *found){
	bool in_root = true;
	while(1){
		path += strspn(path, "/");
		const size_t length = strcspn(path, "/");
		if(length == 0){
			return false; // (it's a directory)
		}
		fat_dir dir;
		if(!in_root){
			dir = *found;
		}
		if(!(in_root ? find_in(disk->rootdir, disk->rootdir_size * (SECTOR / sizeof(fat_dir)), path, length, found)
		             : find_in_dir(disk, &dir, path, length, found))){
			return false;
		}
		path += length;
		if(!(found->DIR_attr & ATTR_DIRECTORY)){
			return *path == '\0';
		}
		// (".." of one that's in the root is cluster 0)
		in_root = (found->DIR_FstClusLO == 0);
	}
}
