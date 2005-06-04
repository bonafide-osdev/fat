#ifndef fat_h
#define fat_h

#include "types.h"
#include "os.h"

typedef struct
{
	u8 bs_jmpboot[3];		// 0xEB, 0x??, 0x90
	u8 bs_oemName[8];		// "MSWIN4.1"
	u16 bpb_bytesPerSector;
	u8 bpb_sectorsPerCluster;
	u16 bpb_reservedSectors;
	u8 bpb_numfats;			// should always be 2
	u16 bpb_roots;
	u16 bpb_totalSectors16;
	u8 bpb_media;
	u16 bpb_FATSz16;
	u16 bpb_sectorsPerTrack;
	u16 bpb_numheads;
	u32 bpb_hiddensectors;
	u32 bpb_totalSectors32;
	u8 bs_drivenum;
	u8 bs_reserved;
	u8 bs_bootsig;			// should always be 0x29
	u32 bs_volumeID;
	u8 bs_volumeName[11];
	u8 bs_fsType[8];
} __attribute__((packed)) fat16_bpb_t;

typedef struct
{
	u8 bs_jmpboot[3];
	u8 bs_oemName[8];
	u16 bpb_bytesPerSector;
	u8 bpb_sectorsPerCluster;
	u16 bpb_reservedSectors;
	u8 bpb_numfats;
	u16 bpb_roots;
	u16 bpb_totalSectors16;
	u8 bpb_media;
	u16 bpb_FATSz16;
	u16 bpb_sectorsPerTrack;
	u16 bpb_numheads;
	u32 bpb_hiddensectors;
	u32 bpb_totalSectors32;
	u32 bpb_FATSz32;
	u16 bpb_extflags;
	u16 bpb_fsversion;
	u32 bpb_rootcluster;
	u16 bpb_fsinfo;
	u16 bpb_backupBootSector;	// should always be 6
	u8 bpb_reserved[12];
	u8 bs_drivenum;
	u8 bs_reserved;
	u8 bs_bootsig;
	u32 bs_volumeID;
	u8 bs_volumeName[11];
	u8 bs_fsType[8];
} __attribute__((packed)) fat32_bpb_t;

#define ATTR_READ_ONLY	0x01
#define ATTR_HIDDEN		0x02
#define ATTR_SYSTEM		0x04
#define ATTR_VOLUME_ID	0x08
#define ATTR_DIRECTORY	0x10
#define ATTR_ARCHIVE	0x20
#define ATTR_LONG_NAME	(ATTR_READ_ONLY | ATTR_HIDDEN | ATTR_SYSTEM | ATTR_VOLUME_ID)

typedef struct{
	u8 DIR_name[11];
	u8 DIR_attr;
	u8 NTreserved;
	u8 DIR_CrtTimeTenth;
	u16 DIR_CrtTime;
	u16 DIR_CrtDate;
	u16 DIR_LstAccDate;
	u16 DIR_FstClusHI;		//on fat 12/16, always 0
	u16 DIR_WrtTime;
	u16 DIR_WrtDate;
	u16 DIR_FstClusLO;
	u32 DIR_FileSize;
} __attribute__((packed)) fat_dir;

typedef struct{
	thread_num handler;
	u32 did;
	
	fat16_bpb_t *bpb;
	void *fat; // the File Allocation Table
	void *rootdir;
	int type; // 12, 16 or 32
	
	u32 fatsize;		// in sectors, for each FAT
	u32 total_sectors;
	u32 first_data_sect;
	u32 rootdir_sect;
	u32 root_dir_sectors;
	
	bool exists;	// (an entry of disks in use)
} fat_disk;

// An open file
typedef struct{
	u16 startcluster;
	u32 filesize;
	
	bool exists;	// (an entry of files in use)
} fat_file;

#define MAX_DISKS 16
#define MAX_FILES 64

// The volumes, and the open files (a file's id is its index + 1, as is a
// volume's)
extern fat_disk disks[MAX_DISKS];
extern fat_file files[MAX_FILES];	//change to linked lists

bool is_fat(fat16_bpb_t *bpb);
int get_fat_type(fat_disk *disk);
bool read_fat(fat_disk *disk);

void fat12_test(fat_disk *disk);
u16 get_fat12_entry(void *fat, u16 entry);
// Opens a file (path as given, such as /boot/grub/menu.lst): its id, or 0
// if it isn't there or can't be read
u16 fat12_open(fat_disk *disk, const char *search);
// The whole of file fileid, in memory it allocates (*length gets its
// length); NULL if it can't be read
void *fat12_read(fat_disk *disk, u16 fileid, u32 *length);
bool fat12_size(u16 fileid, u32 *size);

bool disk_read(char *buffer, thread_num device_handler, u32 did, u32 sector, u32 numsects);
bool fat_read_sectors(fat_disk *disk, void *buffer, u32 sector, u32 count);

int fat16_format(u32 length);		// length in 512 byte sectors
int fat32_format(u32 length);		// length in 512 byte sectors
int fat16_detect(void);
int fat32_detect(void);
int fat16_read(const char *path, u32 offset, char *buffer, u32 length);
int fat32_read(const char *path, u32 offset, char *buffer, u32 length);
int fat16_write(const char *path, u32 offset, const char *buffer, u32 length);
int fat32_write(const char *path, u32 offset, const char *buffer, u32 length);

#endif
