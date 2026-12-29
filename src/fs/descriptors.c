#include "fs/file.h"
#include "fs/vfs.h"
#include "kernel/handles.h"

#include <stddef.h>
#include <stdint.h>

/* The descriptors of fs/vfs.h: handles that all of the kernel's threads share. */
static struct handle_table table;

_Static_assert(VFS_OPEN_MAX == HANDLE_MAX, "a descriptor is a handle");

int file_open_in(struct handle_table *t, const char *path, int flags)
{
    /* The handle first: without one no file is made or emptied. */
    int handle = handle_reserve(t);
    if (handle < 0)
        return VFS_ERR_TOO_MANY_OPEN;
    struct file *f;
    int r = file_open(path, flags, &f);
    if (r != 0) {
        handle_cancel(t, handle);
        return r;
    }
    handle_set(t, handle, &f->object);
    return handle;
}

struct file *file_get(struct handle_table *t, int handle)
{
    return (struct file *)handle_get(t, handle, &file_type);
}

void file_put(struct file *f)
{
    object_put(&f->object);
}

int vfs_open(const char *path, int flags)
{
    return file_open_in(&table, path, flags);
}

int vfs_close(int fd)
{
    return handle_close(&table, fd) == 0 ? 0 : VFS_ERR_BAD_FD;
}

int vfs_dup(int fd)
{
    struct file *f = file_get(&table, fd);
    if (!f)
        return VFS_ERR_BAD_FD;
    int copy = handle_reserve(&table);
    if (copy < 0) {
        file_put(f);
        return VFS_ERR_TOO_MANY_OPEN;
    }
    handle_set(&table, copy, &f->object);
    return copy;
}

int32_t vfs_read(int fd, void *buf, uint32_t len)
{
    struct file *f = file_get(&table, fd);
    if (!f)
        return VFS_ERR_BAD_FD;
    int32_t n = file_read(f, buf, len);
    file_put(f);
    return n;
}

int32_t vfs_write(int fd, const void *buf, uint32_t len)
{
    struct file *f = file_get(&table, fd);
    if (!f)
        return VFS_ERR_BAD_FD;
    int32_t n = file_write(f, buf, len);
    file_put(f);
    return n;
}

int64_t vfs_seek(int fd, int64_t offset, enum vfs_whence whence)
{
    struct file *f = file_get(&table, fd);
    if (!f)
        return VFS_ERR_BAD_FD;
    int64_t pos = file_seek(f, offset, whence);
    file_put(f);
    return pos;
}

int vfs_truncate(int fd, uint32_t size)
{
    struct file *f = file_get(&table, fd);
    if (!f)
        return VFS_ERR_BAD_FD;
    int r = file_truncate(f, size);
    file_put(f);
    return r;
}

int vfs_fstat(int fd, struct vfs_stat *out)
{
    struct file *f = file_get(&table, fd);
    if (!f)
        return VFS_ERR_BAD_FD;
    file_stat(f, out);
    file_put(f);
    return 0;
}

int vfs_readdir(int fd, struct vfs_dirent *out, uint32_t max)
{
    struct file *f = file_get(&table, fd);
    if (!f)
        return VFS_ERR_BAD_FD;
    int n = file_readdir(f, out, max);
    file_put(f);
    return n;
}
