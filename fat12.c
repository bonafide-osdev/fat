#include "types.h"
#include "stdio.h"
#include "malloc.h"
#include "os.h"
#include "io.h"
#include "string.h"
#include "fat.h"

#include "debug.h"

// Each FAT12 entry is 12 bits: an even entry is the low 12 bits of the
// 16 bits at its offset, an odd one the high 12
u16 get_fat12_entry(void *fat, u16 entry){
	u32 fat_offset = entry + (entry / 2);  //multiply by 1.5
	u8 *bytes = (u8 *)fat + fat_offset;
	
	u16 entval = bytes[0] | (bytes[1] << 8);
	
	if(entry & 1){
		entval >>= 4;
	}else{
		entval &= 0x0fff;
	}
	
	return entval;
}

// (fat12_test looks a file up now, rather than listing them)
__attribute__((unused)) static void print_FileName(fat_dir *dir, u32 entries){
	for(u32 i = 0; i < entries; i++){
		fat_dir *direntry = &dir[i];
		if(direntry->DIR_name[0] == 0){
			return;		// no entries after this one
		}
		if(direntry->DIR_name[0] == 0xe5){
			continue;	// deleted
		}
		// (space padded, not terminated)
		printf("name: %.11s\n", direntry->DIR_name);
	}
}

// Reads a file in the root directory (name as stored: 8.3, space padded),
// into memory it allocates; NULL if it isn't there or can't be read
void *fat12_open_test(fat_disk *disk, const char *search){
	fat_dir *dir = disk->rootdir;
	fat_dir *found = NULL;
	
	for(u32 i = 0; i < disk->bpb->bpb_roots; i++){
		if(dir[i].DIR_name[0] == 0){
			break;	// no entries after this one
		}
		if(memcmp(dir[i].DIR_name , search, 11) == 0){
			printf("found!\n");
			found = &dir[i];
			break;
		}
	}
	if(found == NULL){
		printf("File Not Found\n");
		return NULL;
	}
	
	u32 cluster_size = disk->bpb->bpb_sectorsPerCluster * disk->bpb->bpb_bytesPerSector;
	u32 clusters = (found->DIR_FileSize + cluster_size - 1) / cluster_size;
	char *temp = malloc(clusters * cluster_size + 1);
	if(temp == NULL){
		return NULL;
	}
	u16 entry = found->DIR_FstClusLO;
	
	// (the file's size says how many clusters it has, whatever the chain says)
	for(u32 j = 0; j < clusters; j++){
		if(entry < 2 || entry >= 0xff0){
			printf("corrupt! cluster 0x%x in the chain\n", (unsigned)entry);
			free(temp);
			return NULL;
		}
		printf(".");
		// (the data area starts with cluster 2)
		if(!fat_read_sectors(disk, temp + j * cluster_size,
				disk->first_data_sect + (entry - 2) * disk->bpb->bpb_sectorsPerCluster,
				disk->bpb->bpb_sectorsPerCluster)){
			printf("couldn't read the file\n");
			free(temp);
			return NULL;
		}
		
		entry = get_fat12_entry(disk->fat, entry);
	}
	printf("\n");
	temp[found->DIR_FileSize] = 0;	// (so it can be printed, if it's text)
	
	//dump_lpt(temp, found->DIR_FileSize);
	
	return temp;
}

//a test, temporary
void fat12_test(fat_disk *disk){
	disk->rootdir = malloc(disk->root_dir_sectors * disk->bpb->bpb_bytesPerSector);
	if(disk->rootdir == NULL){
		return;
	}
	
	printf("reading root dir (sector %u)\n", (unsigned)disk->rootdir_sect);
	if(!fat_read_sectors(disk, disk->rootdir, disk->rootdir_sect, disk->root_dir_sectors)){
		printf("couldn't read the root dir\n");
		return;
	}
	
	free(fat12_open_test(disk, "IDLE    BIN"));
	
	printf("done\n");
}
