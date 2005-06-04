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

// Opens a file (path as given, such as /boot/grub/menu.lst: each name is
// made the 8.3, space padded, upper case name FAT stores): its id, or 0 if
// it isn't there (or is a directory) or can't be read
u16 fat12_open(fat_disk *disk, const char *search){
	fat_dir *dir = disk->rootdir;
	u32 entries = disk->bpb->bpb_roots;
	char *data = NULL;	// the directory last read
	
	u16 fileid;
	for(fileid = 0; fileid < MAX_FILES; fileid++){
		if(!files[fileid].exists) break;
	}
	if(fileid == MAX_FILES){
		printf("FAT: OUT OF FILES!!!!!!\n");
		return 0;
	}
	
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
		// (the rest of the path: anything but slashes?)
		bool last = search[strspn(search, "/")] == 0;
		if(found == NULL || directory == last){
			printf("File Not Found\n");
			free(data);
			return 0;
		}
		if(last){
			files[fileid].startcluster = found->DIR_FstClusLO;
			files[fileid].filesize = found->DIR_FileSize;
			files[fileid].exists = true;
			free(data);	// (found was in it)
			return fileid + 1;
		}
		
		u32 length;
		char *next = fat12_read_chain(disk, found->DIR_FstClusLO, found->DIR_FileSize, directory, &length);
		free(data);	// (found was in it)
		data = next;
		if(data == NULL){
			return 0;
		}
		dir = (fat_dir *)data;
		entries = length / sizeof(fat_dir);
	}
	
	printf("File Not Found\n");	// (no name: the root)
	free(data);
	return 0;
}

void *fat12_read(fat_disk *disk, u16 fileid, u32 *length){
	if(fileid == 0 || fileid > MAX_FILES || !files[fileid - 1].exists){
		return NULL;
	}
	return fat12_read_chain(disk, files[fileid - 1].startcluster, files[fileid - 1].filesize, false, length);
}

// The size of the open file fileid: false if it isn't open
bool fat12_size(u16 fileid, u32 *size){
	if(fileid == 0 || fileid > MAX_FILES || !files[fileid - 1].exists){
		return false;
	}
	*size = files[fileid - 1].filesize;
	return true;
}

//a test, temporary
void fat12_test(fat_disk *disk){
	u16 fileid = fat12_open(disk, "/boot/grub/menu.lst");
	
	printf("%u\n", (unsigned)fileid);
	
	u32 length;
	char *file = fat12_read(disk, fileid, &length);
	if(file != NULL){
		printf("%s\n", file);
		free(file);
	}
	
	printf("done\n");
}
