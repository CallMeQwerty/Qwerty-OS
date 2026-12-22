#ifndef QWERTY_FS_RAMFS_H
#define QWERTY_FS_RAMFS_H

/* The RAM file system: files and directories on the kernel heap, gone after a reboot. The one
 * at "/" is mounted at boot. Names are compared byte by byte, so upper and lower case differ,
 * and may have any character but '/' and control characters. Only memory limits its size. */

struct filesystem;

/* Returns a new, empty file system for vfs_mount, or NULL if there is no memory. */
struct filesystem *ramfs_create(void);

#endif
