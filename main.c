#include "types.h"
#include "os.h"
#include "uvfs.h"
#include "threads.h"
#include "fat.h"

void entry(void)
{
	set_ipc_name("fatfs");

	char name[] = "fatfs";
	send_ipc(get_vfs(), CODE_vfs_add_fs, name, sizeof(name), NULL, 0);

	while (1)
	{
		i_give_up();
	}
}
