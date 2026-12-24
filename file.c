//              ---- file.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#include "ctype.h"
#include "stdlib.h"
#include "string.h"

#include "fat.h"

#define PER_SECTOR (SECTOR / sizeof(fat_dir))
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

// (index: which one it is)
static bool find_in(const fat_dir *entries, size_t count, const char *name, size_t length, fat_dir *found, size_t *index){
	for(size_t i = 0; i < count && entries[i].DIR_name[0] != 0; i++){
		if(entries[i].DIR_name[0] != 0xE5 && !(entries[i].DIR_attr & ATTR_VOLUME_ID) && is_name(&entries[i], name, length)){
			*found = entries[i];
			*index = i;
			return true;
		}
	}
	return false;
}

// Find something in the root directory
static bool find_in_root(const fat_disk *disk, const char *name, size_t length, fat_dir *found, fat_place *place){
	size_t index;
	if(!find_in(disk->rootdir, disk->rootdir_size * PER_SECTOR, name, length, found, &index)){
		return false;
	}
	*place = (fat_place){ disk->rootdir_sect + index / PER_SECTOR, index % PER_SECTOR };
	return true;
}

// and in one that isn't
static bool find_in_dir(fat_disk *disk, const fat_dir *dir, const char *name, size_t length, fat_dir *found, fat_place *place){
	const size_t cluster = (size_t)disk->sectors_per_cluster * SECTOR;
	char *entries = malloc(cluster);
	bool ok = false, more = (entries != NULL);
	u32 current = dir->DIR_FstClusLO;
	for(size_t at = 0; more && !ok && at < DIR_MAX; at += cluster, current = fat_next(disk, current)){
		// (their sizes are 0: they end when their clusters do)
		size_t index = 0;
		more = fat_read_at(disk, current, 0, entries, cluster) == cluster;
		ok = more && find_in((const fat_dir *)entries, cluster / sizeof(fat_dir), name, length, found, &index);
		if(ok){
			*place = (fat_place){ fat_sector(disk, current) + index / PER_SECTOR, index % PER_SECTOR };
		}
	}
	free(entries);
	return ok;
}

// Find a file, or a directory, from this much of a path. in_root: it's the root one (so found and
// place aren't anything)
static bool find_any(fat_disk *disk, const char *path, size_t path_length, fat_dir *found, fat_place *place, bool *in_root){
	const char *end = path + path_length;
	*in_root = true;
	while(1){
		while(path < end && *path == '/'){
			path++;
		}
		size_t length = 0;
		while(path + length < end && path[length] != '/'){
			length++;
		}
		if(length == 0){
			return true;
		}
		fat_dir dir;
		if(!*in_root){
			dir = *found;
		}
		if(!(*in_root ? find_in_root(disk, path, length, found, place) : find_in_dir(disk, &dir, path, length, found, place))){
			return false;
		}
		path += length;
		if(!(found->DIR_attr & ATTR_DIRECTORY)){
			*in_root = false;
			return path == end;
		}
		// (".." of one that's in the root is cluster 0)
		*in_root = (found->DIR_FstClusLO == 0);
	}
}

bool fat_find(fat_disk *disk, const char *path, fat_dir *found, fat_place *place){
	bool in_root;
	return find_any(disk, path, strlen(path), found, place, &in_root) && !in_root && !(found->DIR_attr & ATTR_DIRECTORY);
}

bool fat_find_dir(fat_disk *disk, const char *path, size_t length, u32 *cluster){
	fat_dir dir;
	fat_place place;
	bool in_root;
	if(!find_any(disk, path, length, &dir, &place, &in_root) || (!in_root && !(dir.DIR_attr & ATTR_DIRECTORY))){
		return false;
	}
	*cluster = in_root ? 0 : dir.DIR_FstClusLO;
	return true;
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
	fat_place place;
	bool in_root;
	if(!find_any(disk, path, strlen(path), &dir, &place, &in_root)){
		return -1;
	}
	if(in_root){
		list_some(&list, disk->rootdir, disk->rootdir_size * PER_SECTOR);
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
