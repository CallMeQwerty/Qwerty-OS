#include "fs/storage.h"
#include "drivers/block.h"
#include "fs/fat32/fat32.h"
#include "fs/filesystem.h"
#include "fs/vfs.h"
#include "kernel/console.h"
#include "kernel/memory.h"

#include <stddef.h>
#include <stdint.h>

static struct filesystem *mounted;
static unsigned mounted_index;
static const char *not_mounted[BLOCK_MAX_DEVICES];      /* why */

/* The initial files may have a directory with that name. The disk covers it then. */
static int mount(struct filesystem *fs)
{
    int made = vfs_mkdir(STORAGE_PATH);
    if (made != 0 && made != VFS_ERR_EXISTS)
        return made;
    int r = vfs_mount(STORAGE_PATH, fs);
    if (r != 0 && made == 0)
        vfs_rmdir(STORAGE_PATH);
    return r;
}

/* Returns NULL, or why the disk is not mounted. */
static const char *use_disk(unsigned index)
{
    struct block_device *dev = block_get(index);
    const char *why = NULL;
    if (mounted)
        return "another disk is, at " STORAGE_PATH;
    if (fat32_format_new(dev, &why) < 0)
        return why;
    struct filesystem *fs = fat32_open(dev, &why);
    if (!fs)
        return why;
    int r = mount(fs);
    if (r != 0) {
        fs->ops->destroy(fs);
        return vfs_error_text(r);
    }
    mounted = fs;
    mounted_index = index;
    return NULL;
}

void storage_init(void)
{
    for (unsigned i = 0; i < block_count(); i++)
        not_mounted[i] = use_disk(i);
}

static void print_mib(uint32_t kib)
{
    uint32_t tenths = memory_mib_tenths(kib);
    kprintf("%u.%u MiB", tenths / 10, tenths % 10);
}

void storage_print(unsigned index)
{
    struct fat32_space space;
    if (!mounted || index != mounted_index) {
        kprintf("  Not mounted: %s.\n", not_mounted[index]);
        return;
    }
    vfs_lock();                                 /* it does not go through the VFS */
    int r = fat32_get_space(mounted, &space);
    vfs_unlock();
    kprintf("  FAT32 at " STORAGE_PATH ", ");
    print_mib(space.kib);
    if (r == 0) {
        kprintf(", ");
        print_mib(space.free_kib);
        kprintf(" free\n");
    } else {
        kprintf(", free space unknown: %s\n", vfs_error_text(r));
    }
    if (space.read_only)
        kprintf("  Read-only: %s.\n", space.read_only);
}
