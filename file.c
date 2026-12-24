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

// Find a file, or a directory. in_root: it's the root one (so found isn't anything)
static bool find_any(fat_disk *disk, const char *path, fat_dir *found, bool *in_root){
	*in_root = true;
	while(1){
		path += strspn(path, "/");
		const size_t length = strcspn(path, "/");
		if(length == 0){
			return true;
		}
		fat_dir dir;
		if(!*in_root){
			dir = *found;
		}
		if(!(*in_root ? find_in(disk->rootdir, disk->rootdir_size * (SECTOR / sizeof(fat_dir)), path, length, found)
		              : find_in_dir(disk, &dir, path, length, found))){
			return false;
		}
		path += length;
		if(!(found->DIR_attr & ATTR_DIRECTORY)){
			*in_root = false;
			return *path == '\0';
		}
		// (".." of one that's in the root is cluster 0)
		*in_root = (found->DIR_FstClusLO == 0);
	}
}

bool fat_find(fat_disk *disk, const char *path, fat_dir *found){
	bool in_root;
	return find_any(disk, path, found, &in_root) && !in_root && !(found->DIR_attr & ATTR_DIRECTORY);
}

static vfs_file_entry about(const fat_dir *entry){
	vfs_file_entry e = {
		.size = entry->DIR_FileSize,
		.directory = (entry->DIR_attr & ATTR_DIRECTORY) != 0,
	};
	char name[13];
	fat_name(entry, name);
	strcpy(e.name, name);
	return e;
}

// Which entries to give, and how many there have been
struct list {
	vfs_file_entry *to;
	size_t skip, max, count;
};

// false: that's all of them, or as many as there's room for
static bool list_some(struct list *list, const fat_dir *entries, size_t count){
	for(size_t i = 0; i < count; i++){
		const fat_dir *entry = &entries[i];
		if(entry->DIR_name[0] == 0 || list->count == list->max){
			return false;
		}
		if(entry->DIR_name[0] == 0xE5 || (entry->DIR_attr & ATTR_VOLUME_ID) || entry->DIR_name[0] == '.'){
			continue; // (it's been deleted, isn't a file, or is "." or "..")
		}
		if(list->skip > 0){
			list->skip--;
			continue;
		}
		list->to[list->count++] = about(entry);
	}
	return true;
}

int fat_list(fat_disk *disk, const char *path, size_t first, vfs_file_entry *to, size_t max){
	struct list list = { .to = to, .skip = first, .max = max };
	fat_dir dir;
	bool in_root;
	if(!find_any(disk, path, &dir, &in_root)){
		return -1;
	}
	if(in_root){
		list_some(&list, disk->rootdir, disk->rootdir_size * (SECTOR / sizeof(fat_dir)));
	}else if(!(dir.DIR_attr & ATTR_DIRECTORY)){
		list_some(&list, &dir, 1);
	}else{
		const size_t cluster = (size_t)disk->sectors_per_cluster * SECTOR;
		fat_dir *entries = malloc(cluster);
		bool more = (entries != NULL);
		for(size_t at = 0; more && at < DIR_MAX; at += cluster){
			more = fat_read_at(disk, dir.DIR_FstClusLO, at, entries, cluster) == cluster
				&& list_some(&list, entries, cluster / sizeof(fat_dir));
		}
		free(entries);
	}
	return list.count;
}
