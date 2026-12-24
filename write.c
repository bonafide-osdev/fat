//              ---- write.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

// Writing files. If the computer stops in the middle of it, there should only be some clusters
// that nothing uses: a file's data is written first, then the FAT, and then its directory entry
// (and that's first when they're being freed)

#include "ctype.h"
#include "string.h"
#include "time.h"

#include "fat.h"

#define PER_SECTOR (SECTOR / sizeof(fat_dir))
#define FREE 0
#define MAX_SIZE 0xFFFFFFFFu
#define DELETED 0xE5
#define LONG_NAME_MAX 20 // (entries, for 255 characters)

static u32 end_mark(const fat_disk *disk){
	return (disk->type == 12) ? 0xFFF : 0xFFFF;
}

// Where a cluster's entry is in the FAT
static size_t entry_at(const fat_disk *disk, u32 cluster){
	return (disk->type == 12) ? cluster + cluster / 2 : cluster * 2;
}

static void set_next(fat_disk *disk, u32 cluster, u32 next){
	const size_t at = entry_at(disk, cluster);
	u8 *entry = &disk->fat[at];
	if(disk->type == 16){
		entry[0] = next;
		entry[1] = next >> 8;
	}else if(cluster & 1){ // (each is a byte and a half)
		entry[0] = (entry[0] & 0x0F) | (next << 4);
		entry[1] = next >> 4;
	}else{
		entry[0] = next;
		entry[1] = (entry[1] & 0xF0) | ((next >> 8) & 0x0F);
	}
	disk->fat_changed[at / SECTOR] = true;
	disk->fat_changed[(at + 1) / SECTOR] = true;
}

static bool write_fat_sector(fat_disk *disk, u32 i){
	for(u32 copy = 0; disk->fat_changed[i] && copy < disk->fat_count; copy++){
		if(!sd_write(disk, disk->fat_sect + copy * disk->fat_size + i, 1, &disk->fat[i * SECTOR])){
			return false;
		}
	}
	disk->fat_changed[i] = false;
	return true;
}

// Write what's changed in the FAT, to all of its copies. link is a cluster that has new ones after
// it (0: there isn't one). That's written last, so it never says that free ones are part of a file
static bool write_fat(fat_disk *disk, u32 link){
	const u32 first = entry_at(disk, link) / SECTOR, last = (entry_at(disk, link) + 1) / SECTOR;
	for(u32 i = 0; i < disk->fat_size; i++){
		if((link == 0 || i < first || i > last) && !write_fat_sector(disk, i)){
			return false;
		}
	}
	return link == 0 || (write_fat_sector(disk, last) && write_fat_sector(disk, first));
}

// Take a free cluster. (It's the end of whatever it's put in.) 0: there aren't any
static u32 new_cluster(fat_disk *disk){
	for(u32 i = 0; i < disk->clusters; i++){
		const u32 cluster = 2 + (disk->last_new - 1 + i) % disk->clusters;
		if(fat_next(disk, cluster) == FREE){
			set_next(disk, cluster, end_mark(disk));
			disk->last_new = cluster;
			return cluster;
		}
	}
	return 0;
}

// Free this cluster, and all that are after it
static void free_clusters(fat_disk *disk, u32 cluster){
	while(fat_is_cluster(disk, cluster)){
		const u32 next = fat_next(disk, cluster);
		set_next(disk, cluster, FREE);
		cluster = next;
	}
}

// Have at least this many clusters, that start with *first (0: there aren't any yet). *link is for
// write_fat. false: there's no room, and nothing has changed
static bool have_clusters(fat_disk *disk, u32 *first, u32 count, u32 *link){
	u32 last = 0, cluster = *first;
	*link = 0;
	for(; count > 0 && fat_is_cluster(disk, cluster); count--){
		last = cluster;
		cluster = fat_next(disk, cluster);
	}
	const u32 old_last = last;
	u32 first_new = 0;
	for(; count > 0; count--){
		cluster = new_cluster(disk);
		if(cluster == 0){
			free_clusters(disk, first_new);
			if(old_last != 0){
				set_next(disk, old_last, end_mark(disk));
			}
			return false;
		}
		if(first_new == 0){
			first_new = cluster;
		}
		if(last != 0){
			set_next(disk, last, cluster);
		}
		last = cluster;
	}
	if(old_last == 0 && first_new != 0){
		*first = first_new;
	}
	*link = (first_new != 0) ? old_last : 0;
	return true;
}

// Write to clusters that are there already. (from is NULL: it's all 0)
static bool write_at(fat_disk *disk, u32 cluster, size_t offset, const char *from, size_t length){
	static const char zeros[SECTOR];
	const size_t size = (size_t)disk->sectors_per_cluster * SECTOR;
	for(; offset >= size; offset -= size){
		cluster = fat_next(disk, cluster);
	}
	while(length > 0){
		if(!fat_is_cluster(disk, cluster)){
			return false;
		}
		const u32 sector = fat_sector(disk, cluster) + offset / SECTOR;
		const size_t skip = offset % SECTOR;
		size_t done;
		if(skip == 0 && length >= SECTOR){
			// As many whole ones as there are in this cluster
			const size_t left = (length < size - offset) ? length : size - offset;
			const u32 count = (from != NULL) ? left / SECTOR : 1;
			done = (size_t)count * SECTOR;
			if(!sd_write(disk, sector, count, (from != NULL) ? from : zeros)){
				return false;
			}
		}else{
			char part[SECTOR];
			done = (length < SECTOR - skip) ? length : SECTOR - skip;
			if(!sd_read(disk, sector, 1, part)){
				return false;
			}
			if(from != NULL){
				memcpy(part + skip, from, done);
			}else{
				memset(part + skip, 0, done);
			}
			if(!sd_write(disk, sector, 1, part)){
				return false;
			}
		}
		from = (from != NULL) ? from + done : NULL;
		length -= done;
		offset += done;
		if(offset == size){
			offset = 0;
			cluster = fat_next(disk, cluster);
		}
	}
	return true;
}

// Write one of a directory's sectors
static bool write_dir_sector(fat_disk *disk, u32 sector, const fat_dir entries[PER_SECTOR]){
	if(!sd_write(disk, sector, 1, entries)){
		return false;
	}
	if(sector >= disk->rootdir_sect && sector < disk->rootdir_sect + disk->rootdir_size){
		memcpy(&disk->rootdir[(sector - disk->rootdir_sect) * PER_SECTOR], entries, SECTOR);
	}
	return true;
}

static bool write_entry(fat_disk *disk, const fat_place *place, const fat_dir *entry){
	fat_dir entries[PER_SECTOR];
	if(!sd_read(disk, place->sector, 1, entries)){
		return false;
	}
	entries[place->index] = *entry;
	return write_dir_sector(disk, place->sector, entries);
}

// What a file would be called in its directory entry. false: it can't be
static bool make_name(const char *name, u8 entry[11]){
	const char *dot = strrchr(name, '.');
	const size_t length = strlen(name), base = (dot != NULL) ? (size_t)(dot - name) : length;
	if(base == 0 || base > 8 || length - base > 4){
		return false;
	}
	memset(entry, ' ', 11);
	for(size_t i = 0; i < length; i++){
		const unsigned char c = name[i];
		if(i == base){
			continue; // (the dot isn't in it)
		}
		if(c <= ' ' || c >= 127 || strchr("\"*+,./:;<=>?[\\]|", c) != NULL){
			return false;
		}
		entry[(i < base) ? i : 8 + i - base - 1] = toupper(c);
	}
	return true;
}

// The sector that's after this one in a directory (its first: sector is 0). 0: there isn't one.
// cluster is which it's in (0: it's the root one)
static u32 next_dir_sector(const fat_disk *disk, u32 sector, u32 *cluster){
	if(*cluster == 0){
		sector = (sector == 0) ? disk->rootdir_sect : sector + 1;
		return (sector < disk->rootdir_sect + disk->rootdir_size) ? sector : 0;
	}
	if(sector == 0){
		return fat_is_cluster(disk, *cluster) ? fat_sector(disk, *cluster) : 0;
	}
	if(++sector < fat_sector(disk, *cluster) + disk->sectors_per_cluster){
		return sector;
	}
	const u32 next = fat_next(disk, *cluster);
	if(!fat_is_cluster(disk, next)){
		return 0;
	}
	*cluster = next;
	return fat_sector(disk, next);
}

// What's after the last entry might not be 0 any more, once there's another one
static bool end_directory(fat_disk *disk, u32 cluster, fat_place place){
	fat_dir entries[PER_SECTOR];
	if(++place.index == PER_SECTOR){
		place.index = 0;
		place.sector = next_dir_sector(disk, place.sector, &cluster);
		if(place.sector == 0){
			return true; // (it's full)
		}
	}
	if(!sd_read(disk, place.sector, 1, entries)){
		return false;
	}
	if(entries[place.index].DIR_name[0] == 0){
		return true;
	}
	memset(&entries[place.index], 0, sizeof(fat_dir));
	return write_dir_sector(disk, place.sector, entries);
}

// A file can have a long name, in the entries that are before its own. Those have to go too
static bool delete_long_name(fat_disk *disk, u32 cluster, const fat_place *file){
	fat_place parts[LONG_NAME_MAX];
	size_t count = 0;
	fat_dir entries[PER_SECTOR];
	for(u32 sector = 0; (sector = next_dir_sector(disk, sector, &cluster)) != 0; ){
		if(!sd_read(disk, sector, 1, entries)){
			return false;
		}
		for(size_t i = 0; i < PER_SECTOR; i++){
			if(sector == file->sector && i == file->index){
				while(count > 0){
					const fat_place *part = &parts[--count];
					if(!sd_read(disk, part->sector, 1, entries)){
						return false;
					}
					entries[part->index].DIR_name[0] = DELETED;
					if(!write_dir_sector(disk, part->sector, entries)){
						return false;
					}
				}
				return true;
			}
			const bool is_part = entries[i].DIR_name[0] != DELETED && entries[i].DIR_attr == ATTR_LONG_NAME;
			if(!is_part || count == LONG_NAME_MAX){
				count = 0;
			}
			if(is_part){
				parts[count++] = (fat_place){ sector, i };
			}
		}
	}
	return true;
}

// Find somewhere for a new entry in a directory (0: the root one), which gets bigger if it has to
static vfs_file_status find_room(fat_disk *disk, u32 cluster, fat_place *place){
	fat_dir entries[PER_SECTOR];
	const bool root = (cluster == 0);
	for(u32 sector = 0; (sector = next_dir_sector(disk, sector, &cluster)) != 0; ){
		if(!sd_read(disk, sector, 1, entries)){
			return vfs_file_error;
		}
		for(size_t i = 0; i < PER_SECTOR; i++){
			const u8 first = entries[i].DIR_name[0];
			*place = (fat_place){ sector, i };
			if(first == DELETED || (first == 0 && end_directory(disk, cluster, *place))){
				return vfs_file_ok;
			}
			if(first == 0){
				return vfs_file_error;
			}
		}
	}
	if(root){
		return vfs_file_full; // (it can't)
	}
	const u32 new = new_cluster(disk);
	if(new == 0){
		return vfs_file_full;
	}
	if(!write_at(disk, new, 0, NULL, (size_t)disk->sectors_per_cluster * SECTOR)){
		return vfs_file_error;
	}
	set_next(disk, cluster, new);
	*place = (fat_place){ fat_sector(disk, new), 0 };
	return write_fat(disk, cluster) ? vfs_file_ok : vfs_file_error;
}

// It's been written now
static void set_times(fat_dir *file){
	const time_t now = time(NULL);
	const struct tm *t = gmtime(&now);
	if(t == NULL || t->tm_year < 80 || t->tm_year > 80 + 127){
		return; // (FAT can't say that)
	}
	file->DIR_WrtTime = (t->tm_hour << 11) | (t->tm_min << 5) | (t->tm_sec / 2);
	file->DIR_WrtDate = ((t->tm_year - 80) << 9) | ((t->tm_mon + 1) << 5) | t->tm_mday;
	file->DIR_LstAccDate = file->DIR_WrtDate;
}

// Get ready to make a file, in *directory (0: the root one). Its entry's written once it has its data
static vfs_file_status make(fat_disk *disk, const char *path, fat_dir *file, fat_place *place, u32 *directory){
	const char *slash = strrchr(path, '/');
	const char *name = (slash != NULL) ? slash + 1 : path;
	if(*name == '\0' || !fat_find_dir(disk, path, name - path, directory)){
		return vfs_file_not_found;
	}
	memset(file, 0, sizeof(*file));
	if(!make_name(name, file->DIR_name)){
		return vfs_file_bad_name;
	}
	set_times(file);
	file->DIR_CrtTime = file->DIR_WrtTime;
	file->DIR_CrtDate = file->DIR_WrtDate;
	return find_room(disk, *directory, place);
}

// Its entry doesn't have any clusters, so they can be freed
static bool free_file(fat_disk *disk, const fat_place *place, const fat_dir *entry, u32 cluster){
	if(!write_entry(disk, place, entry)){
		return false;
	}
	free_clusters(disk, cluster);
	return write_fat(disk, 0);
}

static vfs_file_status write_data(fat_disk *disk, fat_dir *file, const fat_place *place, u64 at, const char *data, u32 count){
	if(at + count > MAX_SIZE){
		return vfs_file_full;
	}
	const u32 end = at + count, cluster_size = disk->sectors_per_cluster * SECTOR;
	const u32 old_size = file->DIR_FileSize;
	u32 first = file->DIR_FstClusLO, link;
	const u32 size = (end > old_size) ? end : old_size;
	if(!have_clusters(disk, &first, size / cluster_size + (size % cluster_size != 0), &link)){
		return write_fat(disk, 0) ? vfs_file_full : vfs_file_error;
	}
	// (what's between the old end and the new data is all 0)
	if((at > old_size && !write_at(disk, first, old_size, NULL, at - old_size))
	   || !write_at(disk, first, at, data, count) || !write_fat(disk, link)){
		return vfs_file_error;
	}
	file->DIR_FstClusLO = first;
	file->DIR_FileSize = size;
	set_times(file);
	return write_entry(disk, place, file) ? vfs_file_ok : vfs_file_error;
}

// Take out a file's, or a directory's, entry, and free what it has
static vfs_file_status delete(fat_disk *disk, const char *path, fat_dir *file, const fat_place *place){
	const char *slash = strrchr(path, '/');
	u32 directory;
	if(!fat_find_dir(disk, path, (slash != NULL) ? (size_t)(slash - path) : 0, &directory)
	   || !delete_long_name(disk, directory, place)){
		return vfs_file_error;
	}
	file->DIR_name[0] = DELETED;
	return free_file(disk, place, file, file->DIR_FstClusLO) ? vfs_file_ok : vfs_file_error;
}

static vfs_file_status make_directory(fat_disk *disk, const char *path){
	fat_dir dir;
	fat_place place;
	u32 parent;
	const vfs_file_status status = make(disk, path, &dir, &place, &parent);
	if(status != vfs_file_ok){
		return status;
	}
	const u32 cluster = new_cluster(disk);
	if(cluster == 0){
		return vfs_file_full;
	}
	dir.DIR_attr = ATTR_DIRECTORY;
	dir.DIR_FstClusLO = cluster;
	// It starts with itself ("."), and the one that it's in ("..")
	fat_dir entries[PER_SECTOR];
	memset(entries, 0, sizeof(entries));
	entries[0] = entries[1] = dir;
	memcpy(entries[0].DIR_name, ".          ", sizeof(dir.DIR_name));
	memcpy(entries[1].DIR_name, "..         ", sizeof(dir.DIR_name));
	entries[1].DIR_FstClusLO = parent;
	return (write_at(disk, cluster, 0, NULL, (size_t)disk->sectors_per_cluster * SECTOR)
		&& sd_write(disk, fat_sector(disk, cluster), 1, entries) && write_fat(disk, 0)
		&& write_entry(disk, &place, &dir)) ? vfs_file_ok : vfs_file_error;
}

// Is there nothing in it, apart from "." and ".." ?
static vfs_file_status is_empty(fat_disk *disk, u32 cluster){
	fat_dir entries[PER_SECTOR];
	for(u32 sector = 0; (sector = next_dir_sector(disk, sector, &cluster)) != 0; ){
		if(!sd_read(disk, sector, 1, entries)){
			return vfs_file_error;
		}
		for(size_t i = 0; i < PER_SECTOR; i++){
			const u8 first = entries[i].DIR_name[0];
			if(first == 0){
				return vfs_file_ok;
			}
			if(first != DELETED && first != '.' && !(entries[i].DIR_attr & ATTR_VOLUME_ID)){
				return vfs_file_not_empty;
			}
		}
	}
	return vfs_file_ok;
}

// Make or delete a directory
static vfs_file_status change_directory(fat_disk *disk, const vfs_file_ask *ask){
	char path[VFS_PATH_MAX];
	strcpy(path, ask->path);
	for(size_t length = strlen(path); length > 0 && path[length - 1] == '/'; ){
		path[--length] = '\0'; // (these don't matter)
	}
	fat_dir dir;
	fat_place place;
	bool in_root;
	if(!fat_find_any(disk, path, strlen(path), &dir, &place, &in_root)){
		if(!(ask->flags & VFS_FILE_CREATE) || (ask->flags & VFS_FILE_DELETE)){
			return vfs_file_not_found;
		}
		return disk->writable ? make_directory(disk, path) : vfs_file_read_only;
	}
	if(!(ask->flags & VFS_FILE_DELETE)){
		return vfs_file_exists;
	}
	if(in_root){
		return vfs_file_error;
	}
	if(!(dir.DIR_attr & ATTR_DIRECTORY)){
		return vfs_file_not_directory;
	}
	if(dir.DIR_name[0] == '.'){
		return vfs_file_bad_name; // (that's not its real entry)
	}
	if(!disk->writable || (dir.DIR_attr & ATTR_READ_ONLY)){
		return vfs_file_read_only;
	}
	const vfs_file_status status = is_empty(disk, dir.DIR_FstClusLO);
	return (status == vfs_file_ok) ? delete(disk, path, &dir, &place) : status;
}

vfs_file_status fat_write(fat_disk *disk, const vfs_file_ask *ask, u64 *size){
	fat_dir file;
	fat_place place;
	bool in_root;
	u32 directory;
	if(ask->flags & VFS_FILE_DIRECTORY){
		return change_directory(disk, ask);
	}
	const bool new = !fat_find_any(disk, ask->path, strlen(ask->path), &file, &place, &in_root);
	if(!new && (in_root || (file.DIR_attr & ATTR_DIRECTORY))){
		return (ask->flags & VFS_FILE_NEW) ? vfs_file_exists : vfs_file_is_directory;
	}
	if(new && (!(ask->flags & VFS_FILE_CREATE) || (ask->flags & VFS_FILE_DELETE))){
		return vfs_file_not_found;
	}
	if(!new && (ask->flags & VFS_FILE_NEW)){
		return vfs_file_exists;
	}
	if(!disk->writable || (!new && (file.DIR_attr & ATTR_READ_ONLY))){
		return vfs_file_read_only;
	}
	if(ask->flags & VFS_FILE_DELETE){
		return delete(disk, ask->path, &file, &place);
	}
	if(new){
		const vfs_file_status status = make(disk, ask->path, &file, &place, &directory);
		if(status != vfs_file_ok){
			return status;
		}
	}else if(ask->flags & VFS_FILE_TRUNCATE){
		const u32 old_first = file.DIR_FstClusLO;
		file.DIR_FstClusLO = 0;
		file.DIR_FileSize = 0;
		set_times(&file);
		if(!free_file(disk, &place, &file, old_first)){
			return vfs_file_error;
		}
	}
	if(ask->count > 0){
		const u64 at = (ask->flags & VFS_FILE_APPEND) ? file.DIR_FileSize : ask->offset;
		const vfs_file_status status = write_data(disk, &file, &place, at, ask->data, ask->count);
		if(status != vfs_file_ok){
			return status;
		}
	}else if(new && !write_entry(disk, &place, &file)){
		return vfs_file_error;
	}
	*size = file.DIR_FileSize;
	return vfs_file_ok;
}
