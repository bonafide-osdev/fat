#include "types.h"
#include "os.h"
#include "uvfs.h"
#include "threads.h"
#include "fat.h"

thread_num vfs;

void entry(void)
{
	set_ipc_name("fatfs");

	vfs = get_vfs();
	
	char name[] = "fatfs";
	send_ipc(vfs, CODE_vfs_add_fs, name, sizeof(name), NULL, 0);

	while (1)
	{
		// (detects nothing yet: says so, so the VFS doesn't wait for ever)
		thread_num sender;
		u32 code;
		detectfs_request request;
		receive_ipc(&sender, &code, &request, sizeof(request), NULL, 0);
		if (code == CODE_vfs_detect_fs)
		{
			send_ipc(sender, 0, NULL, 0, NULL, 0);
		}
	}
}
