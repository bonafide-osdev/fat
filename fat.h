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
	u8 bs_drivenum;
	u8 bs_reserved;
	u8 bs_bootsig; // should always be 0x29
	u32 bs_volumeID;
	char bs_volumeName[11];
	char bs_fsType[8];
} __attribute__((packed)) fat16_bpb_t;

#define ATTR_READ_ONLY 0x01
#define ATTR_VOLUME_ID 0x08 // (and what a long name is in has it too)
#define ATTR_DIRECTORY 0x10
#define ATTR_LONG_NAME 0x0F

typedef struct {
	u8 DIR_name[11];
	u8 DIR_attr;
	u8 NTreserved;
	u8 DIR_CrtTimeTenth;
	u16 DIR_CrtTime;
	u16 DIR_CrtDate;
	u16 DIR_LstAccDate;
	u16 DIR_FstClusHI; // on fat 12/16, always 0
	u16 DIR_WrtTime;
	u16 DIR_WrtDate;
	u16 DIR_FstClusLO;
	u32 DIR_FileSize;
} __attribute__((packed)) fat_dir;

typedef struct fat_disk_s {
	struct fat_disk_s *next;
	u32 id; // VFS's for it
	cap_id driver; // how to talk to the disk's driver
	u32 localid; // its id for the disk
	u64 first; // and its number for the first block (it could be a partition)

	int type; // 12 or 16
	u32 sectors_per_cluster;
	u32 fat_sect; // the first FAT's first sector
	u32 fat_size; // how many it has
	u32 fat_count; // and how many copies there are
	u32 rootdir_sect;
	u32 rootdir_size; // in sectors
	u32 first_data_sect;
	u32 clusters; // how many. (The first is number 2)

	u8 *fat; // the File Allocation Table
	bool *fat_changed; // which of its sectors aren't on the disk yet
	u32 last_new; // the last cluster that was given to a file
	fat_dir *rootdir;
	bool writable;
	char label[12]; // ("": it doesn't have one)
} fat_disk;

// Where a directory entry is: a sector, and which of those in it
typedef struct {
	u32 sector;
	u32 index;
} fat_place;

// from detect.c
bool fat_check(const void *sector, u64 blocks, fat_disk *disk); // is it one ? (and if so, fill in where everything is)

// from fat12.c
void fat_name(const fat_dir *entry, char name[13]); // (as in "HELLO.TXT")
bool fat_is_cluster(const fat_disk *disk, u32 cluster);
u32 fat_next(const fat_disk *disk, u32 cluster); // which is after this one. (It isn't a cluster at the end)
u32 fat_sector(const fat_disk *disk, u32 cluster); // its first
// Read what's in the clusters that start with this one, from an offset. (It stops at the last one)
size_t fat_read_at(fat_disk *disk, u32 cluster, size_t offset, void *to, size_t max);
size_t fat_read(fat_disk *disk, const fat_dir *file, size_t offset, void *to, size_t max);

// from file.c
// Find a file ("/dir/file.txt") or a directory. length is how much of the path it is. in_root: it's
// the root directory, so found and place aren't anything
bool fat_find_any(fat_disk *disk, const char *path, size_t length, fat_dir *found, fat_place *place, bool *in_root);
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
