//              ---- fat12.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#include "string.h"

#include "fat.h"

void fat_name(const fat_dir *entry, char name[13]){
	size_t length = 0;
	for(size_t i = 0; i < sizeof(entry->DIR_name); i++){
		if(entry->DIR_name[i] == ' '){
			continue;
		}
		if(i >= 8 && memchr(name, '.', length) == NULL){
			name[length++] = '.';
		}
		name[length++] = entry->DIR_name[i];
	}
	name[length] = '\0';
}

static bool is_cluster(const fat_disk *disk, u32 cluster){
	return cluster >= 2 && cluster < disk->clusters + 2;
}

// Which cluster is after this one. (If it's the end, what this says isn't a cluster)
static u32 next_cluster(const fat_disk *disk, u32 cluster){
	size_t at = (disk->type == 12) ? cluster + cluster / 2 : cluster * 2;
	if(at + 1 >= (size_t)disk->fat_size * SECTOR){
		return 0;
	}
	u32 entry = disk->fat[at] | (disk->fat[at + 1] << 8);
	if(disk->type == 16){
		return entry;
	}
	return (cluster & 1) ? entry >> 4 : entry & 0xFFF; // (each is a byte and a half)
}

size_t fat_read(fat_disk *disk, const fat_dir *file, void *to, size_t max){
	size_t size = (file->DIR_FileSize < max) ? file->DIR_FileSize : max;
	size_t done = 0;
	u32 cluster = file->DIR_FstClusLO;
	while(done < size && is_cluster(disk, cluster)){
		u32 first = disk->first_data_sect + (cluster - 2) * disk->sectors_per_cluster;
		for(u32 i = 0; i < disk->sectors_per_cluster && done < size; i++){
			char sector[SECTOR];
			if(!sd_read(disk, first + i, 1, sector)){
				return done;
			}
			size_t length = (size - done < SECTOR) ? size - done : SECTOR;
			memcpy((char *)to + done, sector, length);
			done += length;
		}
		cluster = next_cluster(disk, cluster);
	}
	return done;
}
