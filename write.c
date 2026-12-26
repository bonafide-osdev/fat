//              ---- write.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

// Writing files. If the computer stops in the middle of it, there should only be some clusters
// that nothing uses: a file's data is written first, then the FAT, and then its directory entry
// (and that's first when they're being freed). A file that's being renamed can have both names.
// (FAT12 has some entries that are half in one sector and half in the next, so stopping between those
// can be worse)

#include "string.h"
#include "time.h"

#include "fat.h"

#define MAX_SIZE 0xFFFFFFFFu
#define NUMBER_MAX 999999 // (for "A~999999.TXT")

// A new file, or directory: what goes in its entries, and where they go
struct new_file {
	fat_found file;
	int length; // of its long name (0: it doesn't need one)
	u16 name[NAME_MAX_16];
};

// Have at least this many clusters, that start with *first (0: there aren't any yet).
// false: there's no room, and nothing has changed
static bool have_clusters(fat_disk *disk, u32 *first, u32 count){
	u32 old_last = 0;
	if(count > 0 && fat_is_cluster(disk, *first)){
		u32 index = count - 1;
		old_last = fat_skip(disk, *first, &index);
		count = index;
	}
	// (the file isn't joined to these until we have them all)
	u32 first_new = 0, last = 0;
	for(; count > 0; count--){
		const u32 cluster = fat_new_cluster(disk);
		if(cluster == 0){
			fat_free_clusters(disk, first_new);
			return false;
		}
		if(first_new == 0){
			first_new = cluster;
		}else{
			fat_set_next(disk, last, cluster);
		}
		last = cluster;
	}
	if(first_new != 0 && old_last != 0){
		disk->link = old_last;
		fat_set_next(disk, old_last, first_new);
	}else if(first_new != 0){
		*first = first_new;
	}
	return true;
}

// Write to clusters that are there already. (from is NULL: it's all 0)
static bool write_at(fat_disk *disk, u32 cluster, size_t offset, const char *from, size_t length){
	static const char zeros[SECTOR];
	const size_t size = (size_t)disk->sectors_per_cluster * SECTOR;
	fat_dir_forget(); // (these could have been a directory's)
	u32 index = offset / size;
	cluster = fat_skip(disk, cluster, &index);
	if(index != 0){
		return false;
	}
	offset %= size;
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
			if(!fs_disk_write(disk->disk, sector, count, (from != NULL) ? from : zeros)){
				return false;
			}
		}else{
			char part[SECTOR];
			done = (length < SECTOR - skip) ? length : SECTOR - skip;
			if(!fs_disk_read(disk->disk, sector, 1, part)){
				return false;
			}
			if(from != NULL){
				memcpy(part + skip, from, done);
			}else{
				memset(part + skip, 0, done);
			}
			if(!fs_disk_write(disk->disk, sector, 1, part)){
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

// Write some entries, which are in order. (Those that are in the same sector are written together)
static bool write_entries(fat_disk *disk, const fat_place *places, const fat_dir *entries, size_t count){
	for(size_t i = 0; i < count; ){
		fat_dir sector[PER_SECTOR];
		const fat_dir *old = fat_dir_read(disk, places[i].sector);
		if(old == NULL){
			return false;
		}
		memcpy(sector, old, SECTOR);
		const u32 which = places[i].sector;
		for(; i < count && places[i].sector == which; i++){
			sector[places[i].index] = entries[i];
		}
		if(!fat_dir_write(disk, which, sector)){
			return false;
		}
	}
	return true;
}

static bool write_entry(fat_disk *disk, const fat_found *file){
	return write_entries(disk, &file->place, &file->entry, 1);
}

// What's after the last entry might not be 0 any more, once there are others. Anything that isn't
// from here is made to be
static bool clear_entries(fat_disk *disk, u32 cluster, fat_place place, size_t count){
	for(; count > 0; count--){
		const fat_dir *entries = fat_dir_read(disk, place.sector), none = { 0 };
		if(entries == NULL){
			return false;
		}
		if(entries[place.index].DIR_name[0] != 0 && !write_entries(disk, &place, &none, 1)){
			return false;
		}
		if(!fat_dir_next(disk, &cluster, &place)){
			return !disk->failed;
		}
	}
	return true;
}

// Give a directory another cluster (cluster is its last one)
static vfs_file_status make_longer(fat_disk *disk, u32 cluster){
	const u32 new = fat_new_cluster(disk);
	if(new == 0){
		return vfs_file_full;
	}
	if(!write_at(disk, new, 0, NULL, (size_t)disk->sectors_per_cluster * SECTOR)){
		return vfs_file_error;
	}
	disk->link = cluster;
	fat_set_next(disk, cluster, new);
	return fat_save(disk) ? vfs_file_ok : vfs_file_error;
}

// Find somewhere for a new file's entries, which have to be next to each other. The directory gets
// bigger if it has to
static vfs_file_status find_room(fat_disk *disk, fat_found *file){
	const size_t needed = file->part_count + 1;
	fat_place places[LONG_ENTRIES + 1], end = { 0 }, at;
	u32 cluster = file->directory, end_cluster = 0;
	size_t count = 0, after_end = 0;
	if(!fat_dir_start(disk, &cluster, &at)){
		return vfs_file_error;
	}
	for(u32 total = 1; count < needed; total++){
		if(after_end == 0){
			const fat_dir *entries = fat_dir_read(disk, at.sector);
			if(entries == NULL){
				return vfs_file_error;
			}
			const u8 first = entries[at.index].DIR_name[0];
			if(first == 0){
				end = at;
				end_cluster = cluster;
				after_end = 1;
			}else if(first != NAME_DELETED){
				count = 0;
			}
			if(first == 0 || first == NAME_DELETED){
				places[count++] = at;
			}
		}else{
			places[count++] = at;
			after_end++;
		}
		if(count == needed){
			break;
		}
		const fat_place last = at;
		if(total == 65536){
			return vfs_file_full; // (that's as many as there can be)
		}
		if(!fat_dir_next(disk, &cluster, &at)){
			if(disk->failed){
				return vfs_file_error;
			}
			if(cluster == 0){
				return vfs_file_full; // (it's the root one, which can't be longer)
			}
			const vfs_file_status status = make_longer(disk, cluster);
			if(status != vfs_file_ok){
				return status;
			}
			at = last;
			if(!fat_dir_next(disk, &cluster, &at)){
				return vfs_file_error;
			}
		}
	}
	// (and the one after them)
	if(after_end > 0 && !clear_entries(disk, end_cluster, end, after_end + 1)){
		return vfs_file_error;
	}
	memcpy(file->parts, places, file->part_count * sizeof(places[0]));
	file->place = places[needed - 1];
	return vfs_file_ok;
}

// Write a new file's entries. (The long name's are first, so it never has only some of that)
static bool write_new(fat_disk *disk, const struct new_file *new){
	fat_dir entries[LONG_ENTRIES + 1];
	fat_place places[LONG_ENTRIES + 1];
	const u32 parts = new->file.part_count;
	for(u32 i = 0; i < parts; i++){
		const u32 order = parts - i; // (the end of the name is first)
		u16 text[LONG_CHARS];
		for(u32 c = 0; c < LONG_CHARS; c++){
			const int at = (order - 1) * LONG_CHARS + c;
			text[c] = (at < new->length) ? new->name[at] : (at == new->length) ? 0 : 0xFFFF;
		}
		fat_long part = {
			.order = order | ((i == 0) ? LONG_END : 0),
			.attr = ATTR_LONG_NAME,
			.checksum = fat_checksum(new->file.entry.DIR_name),
		};
		memcpy(part.name1, text, sizeof(part.name1));
		memcpy(part.name2, text + 5, sizeof(part.name2));
		memcpy(part.name3, text + 11, sizeof(part.name3));
		memcpy(&entries[i], &part, sizeof(part));
		places[i] = new->file.parts[i];
	}
	entries[parts] = new->file.entry;
	places[parts] = new->file.place;
	return write_entries(disk, places, entries, parts + 1);
}

// Give a new file a name that nothing else in its directory has, for those that only know short ones
static vfs_file_status number_name(fat_disk *disk, struct new_file *new){
	static fat_walk walk;
	static fat_found other;
	u32 last = 0;
	fat_walk_start(disk, &walk, new->file.directory);
	while(fat_walk_next(disk, &walk, &other)){
		const u32 number = fat_name_number(new->file.entry.DIR_name, other.entry.DIR_name);
		last = (number > last) ? number : last;
	}
	if(walk.failed){
		return vfs_file_error;
	}
	if(last >= NUMBER_MAX){
		return vfs_file_full;
	}
	fat_number_name(new->file.entry.DIR_name, last + 1);
	return vfs_file_ok;
}

// Say when it was written. (Something can only be from 1980 to 2107)
static void set_time(fat_dir *file, time_t when){
	const time_t first = 315532800;
	const struct tm *t = gmtime((when < first) ? &first : &when);
	if(t == NULL || t->tm_year > 80 + 127){
		return;
	}
	file->DIR_WrtTime = (t->tm_hour << 11) | (t->tm_min << 5) | (t->tm_sec / 2);
	file->DIR_WrtDate = ((t->tm_year - 80) << 9) | ((t->tm_mon + 1) << 5) | t->tm_mday;
	file->DIR_LstAccDate = file->DIR_WrtDate;
}

static void set_times(fat_dir *file){
	set_time(file, time(NULL));
}

// Get ready to make a file. Its entries are written once it has its data
static vfs_file_status make(fat_disk *disk, const char *path, struct new_file *new){
	const char *slash = strrchr(path, '/');
	const char *name = (slash != NULL) ? slash + 1 : path;
	fat_dir *entry = &new->file.entry;
	memset(new, 0, sizeof(*new));
	if(*name == '\0' || !fat_find_dir(disk, path, name - path, &new->file.directory)){
		return vfs_file_not_found;
	}
	new->length = fat_to_utf16(name, new->name);
	if(new->length <= 0){
		return vfs_file_bad_name;
	}
	bool number;
	if(fat_make_short(name, entry, &number)){
		new->length = 0;
	}
	if(number){
		const vfs_file_status status = number_name(disk, new);
		if(status != vfs_file_ok){
			return status;
		}
	}
	new->file.part_count = (new->length + LONG_CHARS - 1) / LONG_CHARS;
	set_times(entry);
	entry->DIR_CrtTime = entry->DIR_WrtTime;
	entry->DIR_CrtDate = entry->DIR_WrtDate;
	return find_room(disk, &new->file);
}

// Its entry doesn't have any clusters, so they can be freed
static bool free_file(fat_disk *disk, u32 cluster){
	fat_free_clusters(disk, cluster);
	return fat_save(disk);
}

// new is for if it is (otherwise, NULL)
static vfs_file_status write_data(fat_disk *disk, fat_found *file, struct new_file *new, u64 at, const char *data, u32 count){
	if(at + count > MAX_SIZE){
		return vfs_file_full;
	}
	const u32 end = at + count, cluster_size = disk->sectors_per_cluster * SECTOR;
	const u32 old_size = file->entry.DIR_FileSize;
	u32 first = fat_first(disk, &file->entry);
	const u32 size = (end > old_size) ? end : old_size;
	if(!have_clusters(disk, &first, size / cluster_size + (size % cluster_size != 0))){
		return fat_save(disk) ? vfs_file_full : vfs_file_error;
	}
	// (what's between the old end and the new data is all 0)
	if((at > old_size && !write_at(disk, first, old_size, NULL, at - old_size))
	   || !write_at(disk, first, at, data, count) || !fat_save(disk)){
		return vfs_file_error;
	}
	fat_set_first(disk, &file->entry, first);
	file->entry.DIR_FileSize = size;
	set_times(&file->entry);
	return ((new != NULL) ? write_new(disk, new) : write_entry(disk, file)) ? vfs_file_ok : vfs_file_error;
}

// Take out a file's, or a directory's, entries, and free what it has
static vfs_file_status remove_entries(fat_disk *disk, const fat_found *file){
	fat_dir entries[LONG_ENTRIES + 1];
	fat_place places[LONG_ENTRIES + 1];
	for(u32 i = 0; i <= file->part_count; i++){
		places[i] = (i < file->part_count) ? file->parts[i] : file->place;
		const fat_dir *old = fat_dir_read(disk, places[i].sector);
		if(old == NULL){
			return vfs_file_error;
		}
		entries[i] = old[places[i].index];
		entries[i].DIR_name[0] = NAME_DELETED;
	}
	// (the sector with the file's own is first, and then backwards, so what's left always has its start)
	for(size_t end = file->part_count + 1, first; end > 0; end = first){
		first = end - 1;
		while(first > 0 && places[first - 1].sector == places[end - 1].sector){
			first--;
		}
		if(!write_entries(disk, &places[first], &entries[first], end - first)){
			return vfs_file_error;
		}
	}
	return vfs_file_ok;
}

static vfs_file_status delete(fat_disk *disk, const fat_found *file){
	const vfs_file_status status = remove_entries(disk, file);
	return (status == vfs_file_ok && !free_file(disk, fat_first(disk, &file->entry))) ? vfs_file_error : status;
}

static vfs_file_status make_directory(fat_disk *disk, const char *path){
	static struct new_file new;
	const vfs_file_status status = make(disk, path, &new);
	if(status != vfs_file_ok){
		return status;
	}
	const u32 cluster = fat_new_cluster(disk);
	if(cluster == 0){
		return disk->failed ? vfs_file_error : vfs_file_full;
	}
	new.file.entry.DIR_attr = ATTR_DIRECTORY;
	fat_set_first(disk, &new.file.entry, cluster);
	// It starts with itself ("."), and the one that it's in ("..")
	fat_dir entries[PER_SECTOR];
	memset(entries, 0, sizeof(entries));
	entries[0] = entries[1] = new.file.entry;
	memcpy(entries[0].DIR_name, ".          ", sizeof(entries[0].DIR_name));
	memcpy(entries[1].DIR_name, "..         ", sizeof(entries[1].DIR_name));
	entries[0].NTreserved = entries[1].NTreserved = 0;
	fat_set_first(disk, &entries[1], new.file.directory);
	return (write_at(disk, cluster, 0, NULL, (size_t)disk->sectors_per_cluster * SECTOR)
		&& fs_disk_write(disk->disk, fat_sector(disk, cluster), 1, entries) && fat_save(disk)
		&& write_new(disk, &new)) ? vfs_file_ok : vfs_file_error;
}

// Is there nothing in it, apart from "." and ".." ?
static vfs_file_status is_empty(fat_disk *disk, u32 cluster){
	static fat_walk walk;
	static fat_found found;
	fat_walk_start(disk, &walk, cluster);
	while(fat_walk_next(disk, &walk, &found)){
		if(found.entry.DIR_name[0] != '.'){
			return vfs_file_not_empty;
		}
	}
	return walk.failed ? vfs_file_error : vfs_file_ok;
}

// Make or delete a directory
static vfs_file_status change_directory(fat_disk *disk, const vfs_file_ask *ask){
	char path[VFS_PATH_MAX];
	strcpy(path, ask->path);
	for(size_t length = strlen(path); length > 0 && path[length - 1] == '/'; ){
		path[--length] = '\0'; // (these don't matter)
	}
	static fat_found dir;
	if(!fat_find(disk, path, strlen(path), &dir)){
		if(!(ask->flags & VFS_FILE_CREATE) || (ask->flags & VFS_FILE_DELETE)){
			return vfs_file_not_found;
		}
		return disk->disk->writable ? make_directory(disk, path) : vfs_file_read_only;
	}
	if(!(ask->flags & VFS_FILE_DELETE)){
		return vfs_file_exists;
	}
	if(fat_is_root(&dir)){
		return vfs_file_bad_name;
	}
	if(!(dir.entry.DIR_attr & ATTR_DIRECTORY)){
		return vfs_file_not_directory;
	}
	if(dir.entry.DIR_name[0] == '.'){
		return vfs_file_bad_name; // (that's not its real entry)
	}
	if(!disk->disk->writable || (dir.entry.DIR_attr & ATTR_READ_ONLY)){
		return vfs_file_read_only;
	}
	const vfs_file_status status = is_empty(disk, fat_first(disk, &dir.entry));
	return (status == vfs_file_ok) ? delete(disk, &dir) : status;
}

// The new entry is written first, so if the computer stops then it has both, and nothing's lost
static vfs_file_status rename_file(fat_disk *disk, const vfs_file_ask *ask){
	static fat_found old, there;
	static struct new_file new;
	const char *to = ask->data;
	const size_t length = strlen(ask->path);
	if(ask->count == 0 || ask->count > VFS_PATH_MAX || to[ask->count - 1] != '\0'){
		return vfs_file_bad_name;
	}
	if(!fat_find(disk, ask->path, length, &old)){
		return vfs_file_not_found;
	}
	const bool directory = (old.entry.DIR_attr & ATTR_DIRECTORY) != 0;
	if(fat_is_root(&old) || old.entry.DIR_name[0] == '.'){
		return vfs_file_bad_name;
	}
	if(!disk->disk->writable || (old.entry.DIR_attr & ATTR_READ_ONLY)){
		return vfs_file_read_only;
	}
	if(directory && strlen(to) > length && to[length] == '/'){
		char start[VFS_PATH_MAX];
		memcpy(start, to, length);
		start[length] = '\0';
		static fat_found parent;
		if(fat_find(disk, start, length, &parent) && !fat_is_root(&parent) && parent.place.sector == old.place.sector && parent.place.index == old.place.index){
			return vfs_file_bad_name; // (it can't be in itself)
		}
	}
	const bool exists = fat_find(disk, to, strlen(to), &there);
	const bool same = exists && !fat_is_root(&there) && there.place.sector == old.place.sector && there.place.index == old.place.index;
	if(exists && !same){
		if(directory || (there.entry.DIR_attr & ATTR_DIRECTORY)){
			return vfs_file_exists;
		}
		if(there.entry.DIR_attr & ATTR_READ_ONLY){
			return vfs_file_read_only;
		}
		// (the other file's entry gets what this one has)
		const u32 unused = fat_first(disk, &there.entry);
		fat_dir entry = old.entry;
		memcpy(entry.DIR_name, there.entry.DIR_name, sizeof(entry.DIR_name));
		entry.NTreserved = there.entry.NTreserved;
		there.entry = entry;
		if(!write_entry(disk, &there) || remove_entries(disk, &old) != vfs_file_ok || !free_file(disk, unused)){
			return vfs_file_error;
		}
		return vfs_file_ok;
	}
	const char *slash = strrchr(to, '/');
	if(same && strcmp(old.name, (slash != NULL) ? slash + 1 : to) == 0){
		return vfs_file_ok;
	}
	// (if it's the same one, it has other capitals)
	const vfs_file_status status = make(disk, to, &new);
	if(status != vfs_file_ok){
		return status;
	}
	fat_dir entry = old.entry;
	memcpy(entry.DIR_name, new.file.entry.DIR_name, sizeof(entry.DIR_name));
	entry.NTreserved = new.file.entry.NTreserved;
	new.file.entry = entry;
	if(directory && new.file.directory != old.directory){ // its ".." is another one now
		const u32 sector = fat_sector(disk, fat_first(disk, &entry));
		fat_dir entries[PER_SECTOR];
		const fat_dir *all = fat_dir_read(disk, sector);
		if(all == NULL){
			return vfs_file_error;
		}
		memcpy(entries, all, SECTOR);
		fat_set_first(disk, &entries[1], new.file.directory);
		if(entries[1].DIR_name[0] != '.' || !fat_dir_write(disk, sector, entries)){
			return vfs_file_error;
		}
	}
	return write_new(disk, &new) ? remove_entries(disk, &old) : vfs_file_error;
}

static vfs_file_status change_file(fat_disk *disk, const vfs_file_ask *ask, u64 *size){
	static fat_found old;
	static struct new_file new;
	const bool is_new = !fat_find(disk, ask->path, strlen(ask->path), &old);
	if(!is_new && (old.entry.DIR_attr & ATTR_DIRECTORY)){
		return (ask->flags & VFS_FILE_NEW) ? vfs_file_exists : vfs_file_is_directory;
	}
	if(is_new && (!(ask->flags & VFS_FILE_CREATE) || (ask->flags & VFS_FILE_DELETE))){
		return vfs_file_not_found;
	}
	if(!is_new && (ask->flags & VFS_FILE_NEW)){
		return vfs_file_exists;
	}
	if(!disk->disk->writable || (!is_new && (old.entry.DIR_attr & ATTR_READ_ONLY))){
		return vfs_file_read_only;
	}
	if(ask->flags & VFS_FILE_DELETE){
		return delete(disk, &old);
	}
	fat_found *file = is_new ? &new.file : &old;
	if(is_new){
		const vfs_file_status status = make(disk, ask->path, &new);
		if(status != vfs_file_ok){
			return status;
		}
	}else if(ask->flags & VFS_FILE_TRUNCATE){
		const u32 old_first = fat_first(disk, &file->entry);
		fat_set_first(disk, &file->entry, 0);
		file->entry.DIR_FileSize = 0;
		set_times(&file->entry);
		if(!write_entry(disk, file) || !free_file(disk, old_first)){
			return vfs_file_error;
		}
	}
	if(ask->count > 0){
		const u64 at = (ask->flags & VFS_FILE_APPEND) ? file->entry.DIR_FileSize : ask->offset;
		const vfs_file_status status = write_data(disk, file, is_new ? &new : NULL, at, ask->data, ask->count);
		if(status != vfs_file_ok){
			return status;
		}
	}else if(is_new && !write_new(disk, &new)){
		return vfs_file_error;
	}
	*size = file->entry.DIR_FileSize;
	return vfs_file_ok;
}

static vfs_file_status change_time(fat_disk *disk, const vfs_file_ask *ask){
	char path[VFS_PATH_MAX];
	strcpy(path, ask->path);
	for(size_t length = strlen(path); length > 0 && path[length - 1] == '/'; ){
		path[--length] = '\0';
	}
	static fat_found file;
	if(!fat_find(disk, path, strlen(path), &file)){
		return vfs_file_not_found;
	}
	if(!disk->disk->writable || (!fat_is_root(&file) && (file.entry.DIR_attr & ATTR_READ_ONLY))){
		return vfs_file_read_only;
	}
	if(fat_is_root(&file) || file.entry.DIR_name[0] == '.'){
		return vfs_file_ok; // (it doesn't have one)
	}
	set_time(&file.entry, ask->offset);
	return write_entry(disk, &file) ? vfs_file_ok : vfs_file_error;
}

vfs_file_status fat_write(fat_disk *disk, const vfs_file_ask *ask, u64 *size){
	vfs_file_status status = (ask->flags & VFS_FILE_RENAME) ? rename_file(disk, ask) : (ask->flags & VFS_FILE_TIME) ? change_time(disk, ask)
		: (ask->flags & VFS_FILE_DIRECTORY) ? change_directory(disk, ask) : change_file(disk, ask, size);
	if(disk->failed){
		status = vfs_file_error; // (we couldn't look for it properly)
	}
	if(status == vfs_file_error){
		fat_forget(disk); // (the disk might not have what we do)
		fat_dir_forget();
	}
	return status;
}
