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

bool fat_is_cluster(const fat_disk *disk, u32 cluster){
	return cluster >= 2 && cluster < disk->clusters + 2;
}

u32 fat_next(const fat_disk *disk, u32 cluster){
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

u32 fat_sector(const fat_disk *disk, u32 cluster){
	return disk->first_data_sect + (cluster - 2) * disk->sectors_per_cluster;
}

size_t fat_read_at(fat_disk *disk, u32 cluster, size_t offset, void *to, size_t max){
	const u32 per_cluster = disk->sectors_per_cluster;
	size_t done = 0;
	u32 sector = offset / SECTOR; // (in this cluster, or after it)
	size_t skip = offset % SECTOR;
	while(done < max && fat_is_cluster(disk, cluster)){
		if(sector >= per_cluster){
			sector -= per_cluster;
			cluster = fat_next(disk, cluster);
			continue;
		}
		const u32 first = fat_sector(disk, cluster) + sector;
		if(skip == 0 && max - done >= SECTOR){
			// As many whole ones as there are
			u32 count = (max - done) / SECTOR;
			if(count > per_cluster - sector){
				count = per_cluster - sector;
			}
			if(!sd_read(disk, first, count, (char *)to + done)){
				break;
			}
			done += (size_t)count * SECTOR;
			sector += count;
			continue;
		}
		char part[SECTOR];
		if(!sd_read(disk, first, 1, part)){
			break;
		}
		const size_t length = (max - done < SECTOR - skip) ? max - done : SECTOR - skip;
		memcpy((char *)to + done, part + skip, length);
		done += length;
		skip = 0;
		sector++;
	}
	return done;
}

size_t fat_read(fat_disk *disk, const fat_dir *file, size_t offset, void *to, size_t max){
	if(offset >= file->DIR_FileSize){
		return 0;
	}
	const size_t left = file->DIR_FileSize - offset;
	return fat_read_at(disk, file->DIR_FstClusLO, offset, to, (left < max) ? left : max);
}
