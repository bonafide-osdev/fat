#include "types.h"
#include "stdio.h"
#include "malloc.h"
#include "os.h"
#include "io.h"
#include "string.h"
#include "fat.h"


///////////////////////////////////////////
// Sends memory out of the parallel port, for debugging

static void sendbytetolpt(unsigned char b){
   outportb(0x378, b); // data register (+0)

   unsigned char tmp = inportb(0x378 + 2); // control register (+2)
   outportb(0x378 + 2, tmp | 1); // Set Low pulse >0.5 us to send
   
   for (unsigned int i = 0; i < 0xFF; i++) // should delay 0.5us (won't work on faster processors, i think)
      __asm__ volatile("nop"::);

   outportb(0x378 + 2, tmp);
} 

__attribute__((unused)) static void dump_lpt(char *location, size_t length){
	grab_ioports(0x378, 1);
	grab_ioports(0x378 + 2, 1);
	
	for(size_t i=0; i < length; i++){
		sendbytetolpt(location[i]);
	}
}

///////////////////////////////////////////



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

void follow_file(fat_disk *disk, u16 current_entry){
	while(1){
		current_entry = get_fat12_entry(disk->fat, current_entry);
		printf("ent: %u\n", (unsigned)current_entry);
		if(current_entry >= 0xff8){
			printf("end\n");
			return;
		}else if(current_entry == 0){
			printf("corrupt! unexpected free cluster\n");
			return;
		}else if(current_entry == 0xff7){
			printf("corrupt! bad cluster in link\n");
			return;
		}else if(current_entry >= 0xff0){
			printf("corrupt! reserved cluster in link\n");
			return;
		}
	}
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

bool fat12_open_file(fat_disk *disk, const char *search){
	fat_dir *current = disk->rootdir;	//holds the directory we are in
	u32 entries = disk->bpb->bpb_roots;	//and how many entries it has
	fat_dir *found = NULL;			//the last name found
	
	while(1){
		if(search[0] == 0){
			printf("found!\n");
			return 1;
		}
		if(search[0] == '/'){
			if(found == NULL || (found->DIR_attr & ATTR_DIRECTORY)){
				search++;
			}else{
				printf("Not a Directory\n");
				return 0;
			}
			if(found != NULL){
				// (a directory's entries are in its clusters: not read yet)
				printf("Subdirectories aren't supported yet\n");
				return 0;
			}
			continue;
		}
		
		char srch[12];
		
		memset(srch, ' ', 11);  //' ' == 0x20
		
		srch[11] = 0;//don't need this, but printf likes it
		
		// 8.3: up to 8 name characters, then up to 3 after the '.'
		for(int i = 0; search[0] != '/' && search[0] != 0; search++){
			if(search[0] == '.'){
				i = 8;
				continue;
			}
			if(i < 11){
				srch[i++] = search[0];
			}
		}
		
		printf("'%s'\n", srch);
		
		found = NULL;
		for(u32 i = 0; i < entries; i++){
			//printf("%s\n", (current+i)->DIR_name);
			
			if((current+i)->DIR_name[0] == 0xe5){
				continue;
			}else if((current+i)->DIR_name[0] == 0){
				break;	// no entries after this one
			}
			if(memcmp((current+i)->DIR_name , srch, 11) == 0){
				found = current + i;
				break;
			}
		}
		if(found == NULL){
			printf("File Not Found\n");
			return 0;
		}
	}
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
	
	//dump_lpt(disk->fat, 1024);
	
	fat12_open_file(disk, "/VFS.BIN");
}
