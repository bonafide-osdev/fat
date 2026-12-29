//              ---- fat12.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and Scott Parlane, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#include "string.h"

#include "fat.h"

bool fat_is_cluster(const fat_disk *disk, u32 cluster){
	return cluster >= 2 && cluster < disk->clusters + 2;
}

u32 fat_sector(const fat_disk *disk, u32 cluster){
	return disk->first_data_sect + (cluster - 2) * disk->sectors_per_cluster;
}

u32 fat_first(const fat_disk *disk, const fat_dir *entry){
	return entry->DIR_FstClusLO | ((disk->type == 32) ? (u32)entry->DIR_FstClusHI << 16 : 0);
}

void fat_set_first(const fat_disk *disk, fat_dir *entry, u32 cluster){
	entry->DIR_FstClusLO = cluster;
	if(disk->type == 32){
		entry->DIR_FstClusHI = cluster >> 16;
	}
}

// Read what's in the clusters that start with this one, from an offset. (It stops at the last one)
static size_t read_at(fat_disk *disk, u32 cluster, size_t offset, void *to, size_t max){
	const u32 per_cluster = disk->sectors_per_cluster;
	size_t done = 0;
	u32 sector = offset / SECTOR; // (in this cluster, or after it)
	if(sector >= per_cluster){
		u32 index = sector / per_cluster;
		cluster = fat_skip(disk, cluster, &index);
		sector = index * per_cluster + sector % per_cluster;
	}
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
			if(!fs_disk_read(disk->disk, first, count, (char *)to + done)){
				break;
			}
			done += (size_t)count * SECTOR;
			sector += count;
			continue;
		}
		char part[SECTOR];
		if(!fs_disk_read(disk->disk, first, 1, part)){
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
	return read_at(disk, fat_first(disk, file), offset, to, (left < max) ? left : max);
}
