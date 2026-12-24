//              ---- fat.h ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#ifndef fat_h
#define fat_h

#include "sys/types.h"
#include "vfs/disk.h"
#include "vfs/file.h"
#include "vfs/fs.h"

#define SECTOR 512 // (the only size we like, otherwise we get confused)

// What the first sector starts with (BIOS parameter block)
typedef struct {
	u8 bs_jmpboot[3]; // 0xEB, 0x??, 0x90
	char bs_oemName[8]; // "MSWIN4.1"
	u16 bpb_bytesPerSector;
	u8 bpb_sectorsPerCluster;
	u16 bpb_reservedSectors;
	u8 bpb_numfats; // should always be 2
	u16 bpb_roots;
	u16 bpb_totalSectors16;
	u8 bpb_media;
	u16 bpb_FATSz16; // (0: it's FAT32)
	u16 bpb_sectorsPerTrack;
	u16 bpb_numheads;
	u32 bpb_hiddensectors;
	u32 bpb_totalSectors32;
} __attribute__((packed)) fat_bpb;

// After that, FAT32 has this
typedef struct {
	u32 bpb_FATSz32;
	u16 bpb_extFlags; // (with 0x80, only one of the FATs is used: the low 4 bits say which)
	u16 bpb_version; // should always be 0
	u32 bpb_rootCluster;
	u16 bpb_FSInfo; // which sector that's in
	u16 bpb_backupBoot;
	u8 bpb_reserved[12];
} __attribute__((packed)) fat32_bpb;

// and then they all have this
typedef struct {
	u8 bs_drivenum;
	u8 bs_reserved;
	u8 bs_bootsig; // should always be 0x29
	u32 bs_volumeID;
	char bs_volumeName[11];
	char bs_fsType[8];
} __attribute__((packed)) fat_bs;

// FAT32 keeps these, so nobody has to count. They could be wrong
typedef struct {
	u32 lead_sig;
	u8 reserved[480];
	u32 struct_sig;
	u32 free_count; // how many clusters are free (0xFFFFFFFF: nobody knows)
	u32 next_free; // where to start looking for one
	u8 reserved2[12];
	u32 trail_sig;
} __attribute__((packed)) fat_info;

#define INFO_LEAD_SIG 0x41615252
#define INFO_STRUCT_SIG 0x61417272
#define INFO_TRAIL_SIG 0xAA550000
#define INFO_UNKNOWN 0xFFFFFFFF

#define ATTR_READ_ONLY 0x01
#define ATTR_VOLUME_ID 0x08 // (and what a long name is in has it too)
#define ATTR_DIRECTORY 0x10
#define ATTR_LONG_NAME 0x0F
#define NAME_DELETED 0xE5
// (in NTreserved) the name is really in small letters, or what's after its dot is
#define SMALL_BASE 0x08
#define SMALL_EXT 0x10

typedef struct {
	u8 DIR_name[11];
	u8 DIR_attr;
	u8 NTreserved;
	u8 DIR_CrtTimeTenth;
	u16 DIR_CrtTime;
	u16 DIR_CrtDate;
	u16 DIR_LstAccDate;
	u16 DIR_FstClusHI; // (only for FAT32)
	u16 DIR_WrtTime;
	u16 DIR_WrtDate;
	u16 DIR_FstClusLO;
	u32 DIR_FileSize;
} __attribute__((packed)) fat_dir;

// A long name is in the entries that are before the file's own. They have 13 characters each, and
// the last ones are first
typedef struct {
	u8 order; // from 1, and with 0x40 for the one that's the end of the name
	u16 name1[5];
	u8 attr; // ATTR_LONG_NAME
	u8 type;
	u8 checksum; // of the name in the file's entry, or it's not for that one
	u16 name2[6];
	u16 cluster; // always 0
	u16 name3[2];
} __attribute__((packed)) fat_long;

#define LONG_END 0x40
#define LONG_CHARS 13
#define LONG_ENTRIES 20
#define NAME_MAX_16 255 // (in UTF-16, which is what they're in)
#define NAME_SPACE (NAME_MAX_16 * 3 + 1) // and in UTF-8, with a 0

#define PER_SECTOR (SECTOR / sizeof(fat_dir))

// Some of the FAT, as it can be too big for all of it to be in memory
#define FAT_PIECE 8 // (in sectors)
#define FAT_PIECES 16
struct fat_piece {
	bool used;
	u32 first; // its first sector, in the FAT
	u32 changed; // which aren't on the disk yet (a bit for each)
	u32 last_use;
	u8 data[FAT_PIECE * SECTOR];
};

typedef struct fat_disk_s {
	struct fat_disk_s *next;
	u32 id; // VFS's for it
	cap_id driver; // how to talk to the disk's driver
	u32 localid; // its id for the disk
	u64 first; // and its number for the first block (it could be a partition)

	int type; // 12, 16 or 32
	u32 sectors_per_cluster;
	u32 fat_sect; // the first FAT's first sector
	u32 fat_size; // how many it has
	u32 fat_count; // and how many copies there are
	u32 root_cluster; // where the root directory starts, for FAT32. Others (0) have it here:
	u32 rootdir_sect;
	u32 rootdir_size; // in sectors
	u32 first_data_sect;
	u32 clusters; // how many. (The first is number 2)
	u32 info_sect; // where FAT32's fat_info is (0: there isn't one)

	struct fat_piece *pieces;
	u32 uses; // (for last_use)
	bool failed; // couldn't something in the FAT be read ?
	u32 link; // a cluster that has new ones after it (0: there isn't one)
	u32 last_new; // the last cluster that was given to a file
	u32 free_count; // (INFO_UNKNOWN: we don't know)
	bool info_changed;
	struct { // the last place that we found in a file, as finding it again could be slow
		u32 first; // its first cluster (0: nowhere)
		u32 index;
		u32 cluster;
	} place;
	bool writable;
	char label[12]; // ("": it doesn't have one)
} fat_disk;

// Where a directory entry is: a sector, and which of those in it
typedef struct {
	u32 sector;
	u32 index;
} fat_place;

// Something in a directory
typedef struct {
	fat_dir entry;
	fat_place place;
	char name[NAME_SPACE]; // (the long one, if it has one)
	fat_place parts[LONG_ENTRIES]; // where the entries for its long name are
	u32 part_count;
	u32 directory; // which one it's in (its first cluster. 0: the root one)
} fat_found;

// Going through a directory
typedef struct {
	u32 cluster;
	fat_place place; // where we're up to
	u32 count; // how many entries there have been
	bool failed; // couldn't it be read ?
	u16 name[LONG_ENTRIES * LONG_CHARS]; // (the long name so far)
	u8 order; // the part of it that we had last (0: it's no good)
	u8 checksum;
} fat_walk;

// from detect.c
bool fat_check(const void *sector, u64 blocks, fat_disk *disk); // is it one ? (and if so, fill in where everything is)

// from table.c: the FAT
bool fat_start(fat_disk *disk); // get ready to use it. false: we can't
void fat_stop(fat_disk *disk); // (that's all been undone)
u32 fat_next(fat_disk *disk, u32 cluster); // which is after this one. (It isn't a cluster at the end)
// Find the one that's so many after this one, or as near to it as we know. *index is how many are left
u32 fat_skip(fat_disk *disk, u32 cluster, u32 *index);
void fat_set_next(fat_disk *disk, u32 cluster, u32 next);
// Take a free cluster. (It's the end of whatever it's put in.) 0: there aren't any
u32 fat_new_cluster(fat_disk *disk);
void fat_free_clusters(fat_disk *disk, u32 cluster); // this one, and all that are after it
bool fat_save(fat_disk *disk); // write what's changed to all of the copies
void fat_forget(fat_disk *disk); // forget what's changed, if that didn't work

// from fat12.c: clusters
bool fat_is_cluster(const fat_disk *disk, u32 cluster);
u32 fat_sector(const fat_disk *disk, u32 cluster); // its first
u32 fat_first(const fat_disk *disk, const fat_dir *entry); // a file's first cluster
void fat_set_first(const fat_disk *disk, fat_dir *entry, u32 cluster);
size_t fat_read(fat_disk *disk, const fat_dir *file, size_t offset, void *to, size_t max);

// from names.c
void fat_short_name(const fat_dir *entry, char name[13]); // (as in "HELLO.TXT")
bool fat_same_name(const char *a, const char *b, size_t length); // (b is that long. a ends with a 0)
u8 fat_checksum(const u8 name[11]);
void fat_from_utf16(const u16 *from, size_t length, char to[NAME_SPACE]);
int fat_to_utf16(const char *from, u16 to[NAME_MAX_16]); // returns how many. -1: it can't be a name
// What a file's name would be in its own entry. false: it needs a long one as well.
// *number: and this one has to have a number, as it's not the same
bool fat_make_short(const char *name, fat_dir *entry, bool *number);
void fat_number_name(u8 name[11], u32 number); // as in "LONGNA~1.TXT"
u32 fat_name_number(const u8 base[11], const u8 name[11]); // which number does this have ? (0: it's not like that)

// from file.c: directories
const fat_dir *fat_dir_read(fat_disk *disk, u32 sector); // a sector of one. NULL: it can't be read
bool fat_dir_write(fat_disk *disk, u32 sector, const fat_dir entries[PER_SECTOR]);
void fat_dir_forget(void); // (what's in the clusters has changed)
// The place that's after this one. false: that was the end of the directory's clusters
bool fat_dir_next(fat_disk *disk, u32 *cluster, fat_place *place);
bool fat_dir_start(const fat_disk *disk, u32 *cluster, fat_place *place);

void fat_walk_start(fat_disk *disk, fat_walk *walk, u32 directory);
bool fat_walk_next(fat_disk *disk, fat_walk *walk, fat_found *found); // the next file or directory. false: that's all

// Find a file ("/dir/file.txt") or a directory. length is how much of the path it is. The root
// directory doesn't have an entry, so its place's sector is 0
bool fat_find(fat_disk *disk, const char *path, size_t length, fat_found *found);
bool fat_is_root(const fat_found *found);
// Only a directory: its first cluster (0: it's the root one)
bool fat_find_dir(fat_disk *disk, const char *path, size_t length, u32 *cluster);

// Some of what's in a directory (skipping first of them), or just the file if it's one. Returns
// how many, or -1: there isn't one
int fat_list(fat_disk *disk, const char *path, size_t first, vfs_file_entry *to, size_t max);

// from write.c
// Do what VFS asks, for a program. Returns its status. size is how big the file is then
vfs_file_status fat_write(fat_disk *disk, const vfs_file_ask *ask, u64 *size);

// from sd.c
bool sd_read(fat_disk *disk, u64 block, u32 count, void *to);
bool sd_write(fat_disk *disk, u64 block, u32 count, const void *from);
bool sd_sync(fat_disk *disk); // is all that's been written safe now ?
void sd_add_disk(const fat_disk *disk); // (it's copied)
fat_disk *sd_find(u32 id); // (NULL: we don't have it)

#endif
