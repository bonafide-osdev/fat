#ifndef fat_h
#define fat_h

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

typedef struct{
	fat16_bpb_t *bpb;
	int type; // 12, 16 or 32
	
}fat_disk;

int fat16_format(u32 length);		// length in 512 byte sectors
int fat32_format(u32 length);		// length in 512 byte sectors
int fat16_detect(void);
int fat32_detect(void);
int fat16_read(const char *path, u32 offset, char *buffer, u32 length);
int fat32_read(const char *path, u32 offset, char *buffer, u32 length);
int fat16_write(const char *path, u32 offset, const char *buffer, u32 length);
int fat32_write(const char *path, u32 offset, const char *buffer, u32 length);

#endif
