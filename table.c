//              ---- table.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

// The File Allocation Table: which cluster is after each one. Only some of it is in memory

#include "stdio.h"
#include "stdlib.h"
#include "string.h"

#include "fat.h"

#define FREE 0
#define BAD 1 // (what's never after a cluster: we couldn't read it)

static u32 end_mark(const fat_disk *disk){
	return (disk->type == 12) ? 0xFFF : (disk->type == 16) ? 0xFFFF : 0x0FFFFFFF;
}

// Where a cluster's entry is
static u32 entry_at(const fat_disk *disk, u32 cluster){
	return (disk->type == 12) ? cluster + cluster / 2 : cluster * (disk->type / 8);
}

static bool save_sector(fat_disk *disk, struct fat_piece *piece, u32 i){
	for(u32 copy = 0; (piece->changed & (1u << i)) && copy < disk->fat_count; copy++){
		if(!fs_disk_write(disk->disk, disk->fat_sect + copy * disk->fat_size + piece->first + i, 1, &piece->data[i * SECTOR])){
			return false;
		}
	}
	piece->changed &= ~(1u << i);
	return true;
}

// Write what's changed in one of the FAT's sectors, if it's here
static bool save_one(fat_disk *disk, u32 sector){
	for(struct fat_piece *p = disk->pieces; p < disk->pieces + FAT_PIECES; p++){
		if(p->used && p->first == sector / FAT_PIECE * FAT_PIECE){
			return save_sector(disk, p, sector % FAT_PIECE);
		}
	}
	return true;
}

// The link is written last, so the disk never says that free clusters are part of a file
static bool save_table(fat_disk *disk){
	const u32 at = entry_at(disk, disk->link);
	const u32 first = at / SECTOR, last = (at + 1) / SECTOR;
	for(struct fat_piece *p = disk->pieces; p < disk->pieces + FAT_PIECES; p++){
		for(u32 i = 0; p->used && i < FAT_PIECE; i++){
			const bool is_link = (disk->link != 0 && p->first + i >= first && p->first + i <= last);
			if(!is_link && !save_sector(disk, p, i)){
				return false;
			}
		}
	}
	if(disk->link != 0 && !(save_one(disk, last) && save_one(disk, first))){
		return false;
	}
	disk->link = 0;
	return true;
}

static void save_info(fat_disk *disk){
	fat_info info;
	disk->info_changed = false;
	if(disk->info_sect == 0 || !fs_disk_read(disk->disk, disk->info_sect, 1, &info)){
		return; // (it's only to save others some time)
	}
	info.free_count = disk->free_count;
	info.next_free = disk->last_new;
	fs_disk_write(disk->disk, disk->info_sect, 1, &info);
}

bool fat_save(fat_disk *disk){
	if(disk->failed || !save_table(disk)){
		return false;
	}
	if(disk->info_changed){
		save_info(disk);
	}
	return disk->disk->writable;
}

void fat_forget(fat_disk *disk){
	for(size_t i = 0; i < FAT_PIECES; i++){
		disk->pieces[i].used = false;
	}
	disk->failed = false;
	disk->link = 0;
	disk->place.first = 0;
	disk->free_count = INFO_UNKNOWN;
	disk->info_changed = false;
}

// Get the piece of the FAT that has this sector. NULL: it can't be read
static struct fat_piece *get_piece(fat_disk *disk, u32 sector){
	const u32 first = sector / FAT_PIECE * FAT_PIECE;
	struct fat_piece *old = NULL;
	for(struct fat_piece *p = disk->pieces; p < disk->pieces + FAT_PIECES; p++){
		if(p->used && p->first == first){
			p->last_use = ++disk->uses;
			return p;
		}
		// (the oldest that hasn't changed)
		if(!p->used){
			p->last_use = 0;
			p->changed = 0;
		}
		if(p->changed == 0 && (old == NULL || p->last_use < old->last_use)){
			old = p;
		}
	}
	if(old == NULL){
		if(!save_table(disk)){
			disk->failed = true;
			return NULL;
		}
		old = &disk->pieces[0];
		for(struct fat_piece *p = disk->pieces; p < disk->pieces + FAT_PIECES; p++){
			old = (p->last_use < old->last_use) ? p : old;
		}
	}
	const u32 left = disk->fat_size - first;
	old->used = false;
	if(!fs_disk_read(disk->disk, disk->fat_sect + first, (left < FAT_PIECE) ? left : FAT_PIECE, old->data)){
		disk->failed = true;
		return NULL;
	}
	old->used = true;
	old->first = first;
	old->changed = 0;
	old->last_use = ++disk->uses;
	return old;
}

// Get some of an entry, or change the bits of it that are in mask
static bool use_byte(fat_disk *disk, u32 at, u8 *value, u8 mask){
	struct fat_piece *p = (at / SECTOR < disk->fat_size) ? get_piece(disk, at / SECTOR) : NULL;
	if(p == NULL){
		return false;
	}
	u8 *byte = &p->data[at - p->first * SECTOR];
	if(mask != 0){
		*byte = (*byte & ~mask) | (*value & mask);
		p->changed |= 1u << (at / SECTOR - p->first);
	}
	*value = *byte;
	return true;
}

u32 fat_next(fat_disk *disk, u32 cluster){
	const u32 at = entry_at(disk, cluster), bytes = (disk->type == 32) ? 4 : 2;
	u32 entry = 0;
	for(u32 i = 0; i < bytes; i++){
		u8 byte;
		if(!use_byte(disk, at + i, &byte, 0)){
			return BAD;
		}
		entry |= (u32)byte << (i * 8);
	}
	if(disk->type == 12){
		return (cluster & 1) ? entry >> 4 : entry & 0xFFF; // (each is a byte and a half)
	}
	return entry & 0x0FFFFFFF; // (the top 4 bits aren't part of it)
}

void fat_set_next(fat_disk *disk, u32 cluster, u32 next){
	const u32 at = entry_at(disk, cluster), bytes = (disk->type == 32) ? 4 : 2;
	u32 mask = (disk->type == 32) ? 0x0FFFFFFF : 0xFFFF;
	if(disk->type == 12){
		mask = (cluster & 1) ? 0xFFF0 : 0x0FFF;
		next = (cluster & 1) ? next << 4 : next;
	}
	for(u32 i = 0; i < bytes; i++){
		u8 byte = next >> (i * 8);
		if(!use_byte(disk, at + i, &byte, mask >> (i * 8))){
			return; // (so it's failed)
		}
	}
}

u32 fat_new_cluster(fat_disk *disk){
	for(u32 i = 0; i < disk->clusters && !disk->failed; i++){
		const u32 cluster = 2 + (disk->last_new - 1 + i) % disk->clusters;
		if(fat_next(disk, cluster) == FREE){
			fat_set_next(disk, cluster, end_mark(disk));
			disk->last_new = cluster;
			if(disk->free_count != INFO_UNKNOWN && disk->free_count > 0){
				disk->free_count--;
			}
			disk->info_changed = true;
			return disk->failed ? 0 : cluster;
		}
	}
	return 0;
}

void fat_free_clusters(fat_disk *disk, u32 cluster){
	disk->place.first = 0;
	while(fat_is_cluster(disk, cluster)){
		const u32 next = fat_next(disk, cluster);
		if(next == FREE || disk->failed){
			return; // (it was already, so the disk is damaged)
		}
		fat_set_next(disk, cluster, FREE);
		if(disk->free_count < disk->clusters){
			disk->free_count++;
		}
		disk->info_changed = true;
		cluster = next;
	}
}

u32 fat_skip(fat_disk *disk, u32 cluster, u32 *index){
	const u32 first = cluster;
	u32 at = 0;
	if(disk->place.first == first && disk->place.index <= *index){
		at = disk->place.index;
		cluster = disk->place.cluster;
	}
	while(at < *index){
		const u32 next = fat_next(disk, cluster);
		if(!fat_is_cluster(disk, next)){
			break;
		}
		cluster = next;
		at++;
	}
	if(fat_is_cluster(disk, first)){
		disk->place.first = first;
		disk->place.index = at;
		disk->place.cluster = cluster;
	}
	*index -= at;
	return cluster;
}

bool fat_start(fat_disk *disk){
	disk->last_new = 1;
	disk->pieces = calloc(FAT_PIECES, sizeof(struct fat_piece));
	if(disk->pieces == NULL){
		return false;
	}
	fat_forget(disk);
	fat_info info;
	if(disk->info_sect == 0){
		return true;
	}
	if(!fs_disk_read(disk->disk, disk->info_sect, 1, &info)){
		fat_stop(disk);
		return false;
	}
	if(info.lead_sig != INFO_LEAD_SIG || info.struct_sig != INFO_STRUCT_SIG || info.trail_sig != INFO_TRAIL_SIG){
		disk->info_sect = 0; // (so we don't write to it either)
		return true;
	}
	if(info.free_count <= disk->clusters){
		disk->free_count = info.free_count;
	}
	if(fat_is_cluster(disk, info.next_free)){
		disk->last_new = info.next_free;
	}
	return true;
}

void fat_stop(fat_disk *disk){
	free(disk->pieces);
	disk->pieces = NULL;
}
