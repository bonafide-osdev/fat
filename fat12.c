#include "types.h"
#include "stdio.h"
#include "malloc.h"
#include "os.h"
#include "fat.h"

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

static void print_FileName(fat_dir *dir, u32 entries){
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
	
	print_FileName((fat_dir *)disk->rootdir, disk->bpb->bpb_roots);
}
