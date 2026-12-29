#include "fs/fs_test.h"
#include "fs/vfs.h"
#include "kernel/console.h"
#include "lib/kstring.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

#define LEVELS    16                            /* directories inside each other, at most */
#define PATH_SIZE 512

/* The CRC of the POSIX cksum command: polynomial 0x04C11DB7, highest bit first. */
static uint32_t crc_byte(uint32_t crc, uint8_t byte)
{
    crc ^= (uint32_t)byte << 24;
    for (int bit = 0; bit < 8; bit++)
        crc = crc & 0x80000000u ? crc << 1 ^ 0x04C11DB7u : crc << 1;
    return crc;
}

/* Prints the line that 'cksum path' prints on Linux. Returns 0 or a VFS_ERR_ code. */
static int print_sum(const char *path)
{
    static uint8_t buf[512];
    uint32_t crc = 0, size = 0;
    int32_t n;
    int fd = vfs_open(path, VFS_READ);
    if (fd < 0)
        return fd;
    while ((n = vfs_read(fd, buf, sizeof(buf))) > 0) {
        for (int32_t i = 0; i < n; i++)
            crc = crc_byte(crc, buf[i]);
        size += (uint32_t)n;
    }
    vfs_close(fd);
    if (n < 0)
        return n;
    for (uint32_t rest = size; rest; rest >>= 8)
        crc = crc_byte(crc, (uint8_t)rest);
    kprintf("%u %u %s\n", ~crc, size, path);
    return 0;
}

int fs_list_files(void)
{
    static char path[PATH_SIZE];
    static struct vfs_dirent e;
    int fds[LEVELS], level = 0, r;
    size_t ends[LEVELS] = { 0 };                /* where each open directory's path ends */
    uint32_t files = 0;

    r = fds[0] = vfs_open("/", VFS_READ);
    path[0] = '\0';
    while (r >= 0 && level >= 0) {
        r = vfs_readdir(fds[level], &e, 1);
        if (r == 0)
            vfs_close(fds[level--]);
        if (r != 1)
            continue;
        size_t end = ends[level], room = sizeof(path) - end;
        if ((size_t)ksnprintf(path + end, room, "/%s", e.name) >= room)
            r = VFS_ERR_NAME_TOO_LONG;
        else if (e.type == VFS_FILE)
            files += (r = print_sum(path)) == 0;
        else if (level + 1 == LEVELS)
            r = VFS_ERR_TOO_MANY_OPEN;
        else if ((r = vfs_open(path, VFS_READ)) >= 0) {
            kprintf("%s/\n", path);
            fds[++level] = r;
            ends[level] = strlen(path);
        }
    }
    if (r < 0) {
        while (level >= 0 && fds[0] >= 0)
            vfs_close(fds[level--]);
        kprintf("fstest: FAILED: %s: %s\n", path, vfs_error_text(r));
        return -1;
    }
    kprintf("fstest: %u files\n", files);
    return 0;
}
