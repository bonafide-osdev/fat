//              ---- file.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

// Directories, and finding what's in them

#include "stdlib.h"
#include "string.h"
#include "time.h"

#include "fat.h"

#define DIR_MAX 65536 // (how many entries a directory can have)

// The parts of directories that were used last, as they're often used again
#define PIECE 8 // (in sectors)
#define PIECES 4
static struct {
	const fat_disk *disk; // (NULL: there's nothing here)
	u32 first;
	u32 count;
	fat_dir entries[PIECE * PER_SECTOR];
} pieces[PIECES];

const fat_dir *fat_dir_read(fat_disk *disk, u32 sector){
	static size_t next = 0;
	for(size_t i = 0; i < PIECES; i++){
		if(pieces[i].disk == disk && sector >= pieces[i].first && sector < pieces[i].first + pieces[i].count){
			return &pieces[i].entries[(sector - pieces[i].first) * PER_SECTOR];
		}
	}
	// (as much as there is of the cluster, or the root directory)
	u32 left;
	if(sector < disk->first_data_sect){
		left = disk->first_data_sect - sector;
	}else{
		left = disk->sectors_per_cluster - (sector - disk->first_data_sect) % disk->sectors_per_cluster;
	}
	const size_t i = next;
	next = (next + 1) % PIECES;
	pieces[i].disk = NULL;
	pieces[i].first = sector;
	pieces[i].count = (left < PIECE) ? left : PIECE;
	if(!fs_disk_read(disk->disk, sector, pieces[i].count, pieces[i].entries)){
		return NULL;
	}
	pieces[i].disk = disk;
	return pieces[i].entries;
}

bool fat_dir_write(fat_disk *disk, u32 sector, const fat_dir entries[PER_SECTOR]){
	if(!fs_disk_write(disk->disk, sector, 1, entries)){
		fat_dir_forget();
		return false;
	}
	for(size_t i = 0; i < PIECES; i++){
		if(pieces[i].disk == disk && sector >= pieces[i].first && sector < pieces[i].first + pieces[i].count){
			memcpy(&pieces[i].entries[(sector - pieces[i].first) * PER_SECTOR], entries, SECTOR);
		}
	}
	return true;
}

void fat_dir_forget(void){
	for(size_t i = 0; i < PIECES; i++){
		pieces[i].disk = NULL;
	}
}

bool fat_dir_start(const fat_disk *disk, u32 *cluster, fat_place *place){
	if(*cluster == 0){
		*cluster = disk->root_cluster;
	}
	*place = (fat_place){ 0 };
	if(*cluster == 0){
		place->sector = disk->rootdir_sect;
		return disk->rootdir_size > 0;
	}
	if(!fat_is_cluster(disk, *cluster)){
		return false;
	}
	place->sector = fat_sector(disk, *cluster);
	return true;
}

bool fat_dir_next(fat_disk *disk, u32 *cluster, fat_place *place){
	if(++place->index < PER_SECTOR){
		return true;
	}
	place->index = 0;
	place->sector++;
	if(*cluster == 0){
		return place->sector < disk->rootdir_sect + disk->rootdir_size;
	}
	if(place->sector < fat_sector(disk, *cluster) + disk->sectors_per_cluster){
		return true;
	}
	const u32 next = fat_next(disk, *cluster);
	if(!fat_is_cluster(disk, next)){
		return false; // (*cluster is still the last one)
	}
	*cluster = next;
	place->sector = fat_sector(disk, next);
	return true;
}

void fat_walk_start(fat_disk *disk, fat_walk *walk, u32 directory){
	memset(walk, 0, sizeof(*walk));
	walk->cluster = directory;
	if(!fat_dir_start(disk, &walk->cluster, &walk->place)){
		walk->failed = true;
	}
}

// Part of a long name
static void add_part(fat_walk *walk, fat_found *found, const fat_long *part){
	const u8 order = part->order & ~LONG_END;
	if(part->order & LONG_END){
		walk->order = (order <= LONG_ENTRIES) ? order : 0;
		walk->checksum = part->checksum;
		memset(walk->name, 0, sizeof(walk->name));
		found->part_count = 0;
	}else{
		walk->order = (walk->order > 1 && order == walk->order - 1 && part->checksum == walk->checksum) ? order : 0;
	}
	if(found->part_count == LONG_ENTRIES){
		found->part_count = 0;
	}
	found->parts[found->part_count++] = walk->place;
	if(walk->order != 0){
		u16 *to = &walk->name[(walk->order - 1) * LONG_CHARS];
		memcpy(to, part->name1, sizeof(part->name1));
		memcpy(to + 5, part->name2, sizeof(part->name2));
		memcpy(to + 11, part->name3, sizeof(part->name3));
	}
}

static void find_name(const fat_walk *walk, fat_found *found){
	if(walk->order == 1 && walk->checksum == fat_checksum(found->entry.DIR_name)){
		size_t length = 0;
		while(length < NAME_MAX_16 && walk->name[length] != 0){
			length++;
		}
		fat_from_utf16(walk->name, length, found->name);
		if(length > 0 && strchr(found->name, '/') == NULL){
			return;
		}
	}
	fat_short_name(&found->entry, found->name); // (it doesn't have a long one, or it's for something else)
}

bool fat_walk_next(fat_disk *disk, fat_walk *walk, fat_found *found){
	found->part_count = 0;
	walk->order = 0;
	while(!walk->failed && walk->count < DIR_MAX){
		const fat_dir *entries = fat_dir_read(disk, walk->place.sector);
		if(entries == NULL){
			walk->failed = true;
			return false;
		}
		const fat_dir *entry = &entries[walk->place.index];
		if(entry->DIR_name[0] == 0){
			return false;
		}
		bool is_file = false;
		if(entry->DIR_name[0] != NAME_DELETED && entry->DIR_attr == ATTR_LONG_NAME){
			add_part(walk, found, (const fat_long *)entry);
		}else if(entry->DIR_name[0] == NAME_DELETED || (entry->DIR_attr & ATTR_VOLUME_ID)){
			found->part_count = 0;
			walk->order = 0;
		}else{
			is_file = true;
			found->entry = *entry;
			found->place = walk->place;
			find_name(walk, found);
		}
		walk->count++;
		if(!fat_dir_next(disk, &walk->cluster, &walk->place)){
			walk->count = DIR_MAX; // (that was the last one)
			walk->failed = disk->failed;
		}
		if(is_file){
			return true;
		}
	}
	return false;
}

bool fat_is_root(const fat_found *found){
	return found->place.sector == 0;
}

static bool find_in(fat_disk *disk, u32 directory, const char *name, size_t length, fat_found *found){
	static fat_walk walk;
	fat_walk_start(disk, &walk, directory);
	while(fat_walk_next(disk, &walk, found)){
		char other[13];
		fat_short_name(&found->entry, other);
		if(fat_same_name(found->name, name, length) || fat_same_name(other, name, length)){
			found->directory = directory;
			return true;
		}
	}
	return false;
}

static void found_root(fat_found *found){
	memset(found, 0, sizeof(*found));
	found->entry.DIR_attr = ATTR_DIRECTORY;
}

bool fat_find(fat_disk *disk, const char *path, size_t path_length, fat_found *found){
	const char *end = path + path_length;
	found_root(found);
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
		if(!(found->entry.DIR_attr & ATTR_DIRECTORY) || !find_in(disk, fat_first(disk, &found->entry), path, length, found)){
			return false;
		}
		path += length;
		if(!(found->entry.DIR_attr & ATTR_DIRECTORY)){
			return path == end;
		}
		if(fat_first(disk, &found->entry) == 0){
			found_root(found); // (it's ".." of one that's in the root)
		}
	}
}

bool fat_find_dir(fat_disk *disk, const char *path, size_t length, u32 *cluster){
	static fat_found found;
	if(!fat_find(disk, path, length, &found) || !(found.entry.DIR_attr & ATTR_DIRECTORY)){
		return false;
	}
	*cluster = fat_first(disk, &found.entry);
	return true;
}

static u32 get_time_of(const fat_dir *entry){
	const u32 date = entry->DIR_WrtDate, time = entry->DIR_WrtTime;
	struct tm t = {
		.tm_year = 80 + (date >> 9),
		.tm_mon = (int)((date >> 5) & 15) - 1,
		.tm_mday = date & 31,
		.tm_hour = time >> 11,
		.tm_min = (time >> 5) & 63,
		.tm_sec = (time & 31) * 2,
	};
	return (date == 0) ? 0 : (u32)mktime(&t); // (there are no time zones)
}

static vfs_file_entry about(const fat_found *found){
	vfs_file_entry e = {
		.size = found->entry.DIR_FileSize,
		.directory = (found->entry.DIR_attr & ATTR_DIRECTORY) != 0,
		.time = get_time_of(&found->entry),
	};
	if(strlen(found->name) < sizeof(e.name)){
		strcpy(e.name, found->name);
	}else{
		fat_short_name(&found->entry, e.name);
	}
	return e;
}

int fat_list(fat_disk *disk, const char *path, size_t first, vfs_file_entry *to, size_t max){
	static fat_found found;
	static fat_walk walk;
	if(!fat_find(disk, path, strlen(path), &found)){
		return -1;
	}
	if(!(found.entry.DIR_attr & ATTR_DIRECTORY)){
		if(first > 0 || max == 0){
			return 0;
		}
		to[0] = about(&found);
		return 1;
	}
	size_t count = 0;
	fat_walk_start(disk, &walk, fat_first(disk, &found.entry));
	while(count < max && fat_walk_next(disk, &walk, &found)){
		if(found.entry.DIR_name[0] == '.'){
			continue; // (it's "." or "..")
		}
		if(first > 0){
			first--;
			continue;
		}
		to[count++] = about(&found);
	}
	return count;
}
