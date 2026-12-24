//              ---- main.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

// A FAT12 (and FAT16) driver for bfos
//
// TODO: Fat 32 is currently unsupported, and so are long names.
//
// By John Hawthorn

#include "sys/os.h"
#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "devmgr/devmgr.h"

#include "fat.h"

// Any of the packets that devmgr or VFS sends
union packet {
	devmgr_packet header; // (VFS's is the same)
	devmgr_driver_engine_connect engine;
	vfs_fs_is_disk is_disk;
	vfs_file_ask file;
	char data[sizeof(vfs_file_ask) + VFS_FILE_READ_MAX]; // (the biggest)
};

static cap_id vfs = { 0 }; // (once it has us)

static void engine_connected(cap_id engine){
	vfs = engine;
	const vfs_fs_register vfr = {
		.header = { VFS_FS_REGISTER, sizeof(vfr) - sizeof(vfs_packet) },
		.read = true,
		.write = true,
		.disk = true,
		.type = "FAT",
	};
	if(!ipc_reply(vfs, (void *)&vfr, sizeof(vfr), NULL, 0)){
		printf("FAT: couldn't talk to VFS\n");
	}
}

// Say something about this disk. (start and count are only for a request, and label for a yes)
static void answer(const vfs_fs_is_disk *about, vfs_fs_is_disk_state state, u64 start, u32 count, const char *label){
	vfs_fs_is_disk vfid = {
		.header = { VFS_FS_IS_DISK, sizeof(vfid) - sizeof(vfs_packet) },
		.state = state,
		.id = about->id,
		.start = start,
		.count = count,
	};
	strncpy(vfid.label, label, sizeof(vfid.label) - 1);
	if(!ipc_reply(vfs, &vfid, sizeof(vfid), NULL, 0)){
		printf("FAT: couldn't talk to VFS\n");
	}
}

// What we said yes to, and VFS hasn't given us yet
struct accepted {
	struct accepted *next;
	u32 id;
	fat_disk disk;
};

static struct accepted *accepted = NULL;

static void check_disk(const vfs_fs_is_disk *vfid){
	struct accepted *a = malloc(sizeof(struct accepted));
	if(a == NULL || !fat_check(vfid->data, vfid->blocks, &a->disk)){
		free(a);
		answer(vfid, vfs_fs_is_disk_reject, 0, 0, "");
		return;
	}
	a->id = vfid->id;
	a->next = accepted;
	accepted = a;
	answer(vfid, vfs_fs_is_disk_accept, 0, 0, a->disk.label);
}

static void got_disk(const vfs_fs_is_disk *vfid, cap_id cap){
	for(struct accepted **p = &accepted; *p != NULL; p = &(*p)->next){
		struct accepted *a = *p;
		if(a->id == vfid->id){
			*p = a->next;
			a->disk.driver = cap;
			a->disk.localid = vfid->localid;
			a->disk.first = vfid->start;
			a->disk.writable = vfid->writable;
			a->disk.id = vfid->id;
			sd_add_disk(&a->disk);
			free(a);
			return;
		}
	}
	printf("FAT: VFS gave us a disk that isn't ours\n");
}

static void is_disk(const vfs_fs_is_disk *vfid, size_t size, cap_id cap){
	if(vfid->state == vfs_fs_is_disk_inform){
		if(vfid->block_size == SECTOR){
			answer(vfid, vfs_fs_is_disk_req, 0, 1, "");
		}else{
			answer(vfid, vfs_fs_is_disk_reject, 0, 0, "");
		}
	}else if(vfid->state == vfs_fs_is_disk_data){
		if(vfid->count == 1 && vfid->start == 0 && size == sizeof(*vfid) + SECTOR){
			check_disk(vfid);
		}else{
			answer(vfid, vfs_fs_is_disk_reject, 0, 0, "");
		}
	}else if(vfid->state == vfs_fs_is_disk_accept && cap.id != 0){
		got_disk(vfid, cap);
	}else{
		printf("FAT: Unknown state (%u) of vfs_fs_is_disk message\n", (unsigned)vfid->state);
	}
}

static void write_file(const vfs_file_ask *ask){
	vfs_file_answer a = {
		.header = { VFS_FILE_WRITE, sizeof(a) - sizeof(vfs_packet) },
		.uid = ask->uid,
		.status = vfs_file_not_found,
	};
	fat_disk *disk = sd_find(ask->disk);
	if(disk != NULL && memchr(ask->path, '\0', sizeof(ask->path)) != NULL){
		a.status = fat_write(disk, ask, &a.size);
		a.count = (a.status == vfs_file_ok) ? ask->count : 0;
	}
	if(!ipc_reply(vfs, &a, sizeof(a), NULL, 0)){
		printf("FAT: couldn't talk to VFS\n");
	}
}

static void sync_disk(const vfs_file_ask *ask){
	fat_disk *disk = sd_find(ask->disk);
	const vfs_file_answer a = {
		.header = { VFS_FILE_SYNC, sizeof(a) - sizeof(vfs_packet) },
		.uid = ask->uid,
		.status = (disk != NULL && sd_sync(disk)) ? vfs_file_ok : vfs_file_error,
	};
	if(!ipc_reply(vfs, (void *)&a, sizeof(a), NULL, 0)){
		printf("FAT: couldn't talk to VFS\n");
	}
}

static void list_files(const vfs_file_ask *ask){
	static union {
		vfs_file_answer answer;
		char data[sizeof(vfs_file_answer) + VFS_FILE_READ_MAX];
	} r;
	const u32 max = (ask->count < VFS_FILE_READ_MAX) ? ask->count : VFS_FILE_READ_MAX;
	fat_disk *disk = sd_find(ask->disk);
	int count = -1;
	if(disk != NULL && memchr(ask->path, '\0', sizeof(ask->path)) != NULL){
		count = fat_list(disk, ask->path, ask->offset, (vfs_file_entry *)r.answer.data, max / sizeof(vfs_file_entry));
	}
	const size_t length = (count > 0) ? count * sizeof(vfs_file_entry) : 0;
	r.answer = (vfs_file_answer){
		.header = { VFS_FILE_LIST, sizeof(vfs_file_answer) - sizeof(vfs_packet) + length },
		.uid = ask->uid,
		.status = (count >= 0) ? vfs_file_ok : vfs_file_not_found,
		.count = length,
	};
	if(!ipc_reply(vfs, &r, sizeof(vfs_file_answer) + length, NULL, 0)){
		printf("FAT: couldn't talk to VFS\n");
	}
}

static bool find_file(fat_disk *disk, const char *path, fat_dir *file, u32 *status){
	fat_place place;
	bool in_root;
	if(!fat_find_any(disk, path, strlen(path), file, &place, &in_root)){
		return false; // (it's not found)
	}
	if(in_root || (file->DIR_attr & ATTR_DIRECTORY)){
		*status = vfs_file_is_directory;
		return false;
	}
	return true;
}

// VFS wants some of a file, for a program
static void read_file(const vfs_file_ask *vfr){
	static union {
		vfs_file_answer reply;
		char data[sizeof(vfs_file_answer) + VFS_FILE_READ_MAX];
	} r;
	r.reply = (vfs_file_answer){ .uid = vfr->uid, .status = vfs_file_not_found };
	fat_disk *disk = sd_find(vfr->disk);
	fat_dir file;
	if(disk != NULL && memchr(vfr->path, '\0', sizeof(vfr->path)) != NULL && find_file(disk, vfr->path, &file, &r.reply.status)){
		const u32 max = (vfr->count < VFS_FILE_READ_MAX) ? vfr->count : VFS_FILE_READ_MAX;
		const u64 left = (vfr->offset < file.DIR_FileSize) ? file.DIR_FileSize - vfr->offset : 0;
		const u32 count = (left < max) ? left : max;
		r.reply.size = file.DIR_FileSize;
		if(count == 0 || fat_read(disk, &file, vfr->offset, r.reply.data, count) == count){
			r.reply.status = vfs_file_ok;
			r.reply.count = count;
		}else{
			r.reply.status = vfs_file_error;
		}
	}
	r.reply.header = (vfs_packet){ VFS_FILE_READ, sizeof(r.reply) - sizeof(vfs_packet) + r.reply.count };
	if(!ipc_reply(vfs, &r, sizeof(r.reply) + r.reply.count, NULL, 0)){
		printf("FAT: couldn't talk to VFS\n");
	}
}

int main(void){
	if(!devmgr_driv_init("FAT", "FS", "DISK")){
		printf("FAT: FAILED TO INIT DevMgr\n");
		return 1;
	}
	if(devmgr_dev_add_nonPnP(1) == 0){
		printf("FAT: devmgr doesn't want us\n");
		return 1;
	}
	while(1){
		static union packet p;
		cap_id from = { CAP_ALL }, cap = { 0 };
		size_t size = ipc_recv(&from, &p, sizeof(p), &cap, 1, true);
		if(size == 0){
			yield(); // (NPM's doesn't wait)
		}else if(from.id == devmgr_get_cap().id && size == sizeof(p.engine) && p.header.type == DEVMGR_DRIVER_ENGINE_CONNECT){
			engine_connected(p.engine.cap);
		}else if(from.id == vfs.id && size >= sizeof(p.is_disk) && p.header.type == VFS_FS_IS_DISK){
			is_disk(&p.is_disk, size, cap);
		}else if(from.id == vfs.id && size == sizeof(p.file) && p.header.type == VFS_FILE_READ){
			read_file(&p.file);
		}else if(from.id == vfs.id && size >= sizeof(p.file) && p.header.type == VFS_FILE_WRITE && size - sizeof(p.file) == p.file.count){
			write_file(&p.file);
		}else if(from.id == vfs.id && size == sizeof(p.file) && p.header.type == VFS_FILE_LIST){
			list_files(&p.file);
		}else if(from.id == vfs.id && size == sizeof(p.file) && p.header.type == VFS_FILE_SYNC){
			sync_disk(&p.file);
		}else{
			printf("FAT: not sure what to do with 0x%x (%u bytes)\n", (unsigned)p.header.type, (unsigned)size);
		}
	}
}
