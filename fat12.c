#include "types.h"
#include "stdio.h"
#include "malloc.h"
#include "os.h"
#include "io.h"
#include "string.h"
#include "ctype.h"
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

// Reads the cluster chain starting at entry into memory it allocates: the
// first size bytes (a file's), or all of it (a directory's, whose size is
// 0: all_of_it). *length gets how many bytes it holds. NULL if it can't
// be read
static char *fat12_read_chain(fat_disk *disk, u16 entry, u32 size, bool all_of_it, u32 *length){
	u32 cluster_size = disk->bpb->bpb_sectorsPerCluster * disk->bpb->bpb_bytesPerSector;
	// (the file's size says how many clusters it has, whatever the chain
	// says; a directory has at most as many as the FAT can hold)
	u32 clusters = all_of_it ? 4085 : (size + cluster_size - 1) / cluster_size;
	char *data = malloc(all_of_it ? 1 : clusters * cluster_size + 1);
	if(data == NULL){
		return NULL;
	}
	
	u32 j;
	for(j = 0; j < clusters; j++){
		if(all_of_it && entry >= 0xff8){
			break;	// the end of the directory
		}
		if(entry < 2 || entry >= 0xff0){
			printf("corrupt! cluster 0x%x in the chain\n", (unsigned)entry);
			free(data);
			return NULL;
		}
		if(all_of_it){
			char *bigger = realloc(data, (j + 1) * cluster_size + 1);
			if(bigger == NULL){
				free(data);
				return NULL;
			}
			data = bigger;
		}
		printf(".");
		// (the data area starts with cluster 2)
		if(!fat_read_sectors(disk, data + j * cluster_size,
				disk->first_data_sect + (entry - 2) * disk->bpb->bpb_sectorsPerCluster,
				disk->bpb->bpb_sectorsPerCluster)){
			printf("couldn't read the file\n");
			free(data);
			return NULL;
		}
		
		entry = get_fat12_entry(disk->fat, entry);
	}
	printf("\n");
	*length = all_of_it ? j * cluster_size : size;
	data[*length] = 0;	// (so it can be printed, if it's text)
	return data;
}

// Reads a file (path as given, such as /boot/grub/menu.lst: each name is
// made the 8.3, space padded, upper case name FAT stores) into memory it
// allocates; NULL if it isn't there or can't be read
void *fat12_open(fat_disk *disk, const char *search){
	fat_dir *dir = disk->rootdir;
	u32 entries = disk->bpb->bpb_roots;
	char *data = NULL;	// the directory or file last read
	
	while(*search){
		if(*search == '/'){
			search++;
			continue;
		}
		char fatname[12];
		memset(fatname, ' ', 11);
		fatname[11] = 0;
		
		for(int n = 0; n < 8; n++){
			if(*search == 0 || *search == '.' || *search == '/'){
				break;
			}
			fatname[n] = (char)toupper((unsigned char)*search);
			search++;
		}
		
		if(*search == '.'){
			search++;
			for(int j = 0; j < 3; j++){
				if(*search == 0 || *search == '/'){
					break;
				}
				fatname[8 + j] = (char)toupper((unsigned char)*search);
				search++;
			}
		}
		// (anything else of a longer name is skipped)
		while(*search != 0 && *search != '/'){
			search++;
		}
		
		printf("fatname: |%s|\n", fatname);
		
		fat_dir *found = NULL;
		for(u32 i = 0; i < entries; i++){
			if(dir[i].DIR_name[0] == 0){
				break;	// no entries after this one
			}
			if(memcmp(dir[i].DIR_name , fatname, 11) == 0){
				printf("found!\n");
				found = &dir[i];
				break;
			}
		}
		bool directory = found != NULL && (found->DIR_attr & 0x10) != 0;
		if(found == NULL || (*search == '/' && !directory)){
			printf("File Not Found\n");
			free(data);
			return NULL;
		}
		
		u32 length;
		char *next = fat12_read_chain(disk, found->DIR_FstClusLO, found->DIR_FileSize, directory, &length);
		free(data);	// (found was in it)
		data = next;
		if(data == NULL){
			return NULL;
		}
		dir = (fat_dir *)data;
		entries = length / sizeof(fat_dir);
	}
	
	return data;
}

//a test, temporary
void fat12_test(fat_disk *disk){
	char *file = fat12_open(disk, "/boot/grub/menu.lst");
	if(file != NULL){
		printf("%s\n", file);
		free(file);
	}
	
	printf("done\n");
}
