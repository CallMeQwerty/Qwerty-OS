#ifndef QWERTY_FS_FILE_H
#define QWERTY_FS_FILE_H

#include "fs/vfs.h"
#include "kernel/handles.h"

#include <stdint.h>

/* Open files, for an owner with a handle table of its own. The kernel's own code uses the
 * descriptors of fs/vfs.h, which are handles in the kernel's table (fs/descriptors.c).
 *
 * The functions do what those of the same name in fs/vfs.h do, and return the same. The caller
 * holds the file it passes. */

/* Opening a file twice gives two, each with its own position. */
struct file {
    struct object object;                       /* of file_type */
    /* The rest is for fs/vfs.c. */
    struct vnode *node;                         /* held */
    int flags;                                  /* VFS_READ and so on */
    uint64_t pos;                               /* in a file, at most VFS_SIZE_MAX; in a
                                                 * directory, whatever its file system keeps */
};

extern const struct object_type file_type;

/* Opens a file that the caller then holds, in *out. */
int file_open(const char *path, int flags, struct file **out);
/* Opens a file and returns its handle in t. */
int file_open_in(struct handle_table *t, const char *path, int flags);
/* The open file behind a handle, held until file_put, or NULL: nothing is open there, or something
 * that is not a file. */
struct file *file_get(struct handle_table *t, int handle);
void file_put(struct file *f);

int32_t file_read(struct file *f, void *buf, uint32_t len);
int32_t file_write(struct file *f, const void *buf, uint32_t len);
int64_t file_seek(struct file *f, int64_t offset, enum vfs_whence whence);
int file_truncate(struct file *f, uint32_t size);
void file_stat(const struct file *f, struct vfs_stat *out);
/* A number that is another one than before if what is in f has changed since: the bytes of a file,
 * or the entries of a directory with their names, types and sizes. It also moves when a directory
 * is removed. It does not wait for the file systems: see vfs_moves. */
uint32_t file_changes(const struct file *f);
/* Does path still lead to f, a file or a directory? Returns 1, or 0 if it leads to another one,
 * which can have the same name, or an error if it leads nowhere. */
int file_is_at(const struct file *f, const char *path);
int file_readdir(struct file *f, struct vfs_dirent *out, uint32_t max);

/* Are both the same file or directory, opened twice? */
int file_same(const struct file *a, const struct file *b);
/* vfs_rename that replaces only the file that known has open, or with NULL nothing: any other file
 * at to is VFS_ERR_EXISTS. Looking at to first would not do, because another thread can remove what
 * is there, or take the name, in between. Where letter case does not matter, to can lead to the
 * file or directory itself, and then only its spelling changes. */
int vfs_rename_onto(const char *from, const char *to, const struct file *known);

#endif
