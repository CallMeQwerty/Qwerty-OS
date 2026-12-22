#ifndef QWERTY_FS_FILESYSTEM_H
#define QWERTY_FS_FILESYSTEM_H

#include "fs/vfs.h"

#include <stdint.h>

/* What a file system gives the VFS. Everything else uses fs/vfs.h.
 *
 * The VFS takes paths apart, crosses mount points, handles "." and "..", keeps descriptors and
 * positions, and refuses what makes no sense on any file system. A file system looks up and
 * changes one name in one directory at a time, and moves the bytes. How it compares names, and
 * which ones it allows, is its own business. */

struct filesystem;

/* A file or directory in use. The file system allocates it, usually as the first member of a
 * larger structure. While anyone holds one, every lookup of the same file must return the same
 * vnode, because all users share its size and contents. */
struct vnode {
    struct filesystem *fs;
    struct vnode *parent;                       /* the directory a directory is in, valid as long
                                                 * as this vnode; NULL for the root and for a
                                                 * removed one. The VFS does not use a file's */
    enum vfs_type type;
    uint32_t size;                              /* of a file; the file system keeps it current */
    uint32_t holds;                             /* vfs_hold and vfs_put count them */
};

/* A name in a path: not NUL-terminated, 1 to VFS_NAME_MAX bytes, without '/', and never "."
 * or "..". */
struct vfs_name {
    const char *text;
    uint32_t len;
};

/* Each function returns 0 or a VFS_ERR_ code. One that fails must leave the file system as it
 * was. dir is always a directory of this file system. */
struct fs_ops {
    /* Finds name in dir and holds it for the caller, or returns VFS_ERR_NOT_FOUND. */
    int (*lookup)(struct vnode *dir, const struct vfs_name *name, struct vnode **out);
    /* Adds an empty file or directory, which lookup did not find, and holds it for the caller.
     * VFS_ERR_NAME or VFS_ERR_NAME_TOO_LONG if name is not allowed. */
    int (*create)(struct vnode *dir, const struct vfs_name *name, enum vfs_type type,
                  struct vnode **out);
    /* Takes node out of dir; a directory with entries is VFS_ERR_NOT_EMPTY. The caller holds
     * node, and others may: what it contains stays until release. Must not need memory or
     * space, so that a full file system can be emptied. */
    int (*remove)(struct vnode *dir, struct vnode *node);
    /* Moves node from from_dir to to_dir under name. replaced is the file that has that name
     * now, to be taken out as remove does, or NULL. If node has that name already, for example
     * in other letter case, only the spelling changes. */
    int (*rename)(struct vnode *node, struct vnode *from_dir, struct vnode *to_dir,
                  const struct vfs_name *name, struct vnode *replaced);
    /* Fills in the entry at *pos and moves *pos past it. Returns 1, or 0 at the end. *pos is 0
     * at the start; its other values are the file system's. No "." and "..". */
    int (*readdir)(struct vnode *dir, uint64_t *pos, struct vfs_dirent *out);

    /* Reads len bytes at offset, all of them before node->size. Returns how many. */
    int32_t (*read)(struct vnode *node, uint32_t offset, void *buf, uint32_t len);
    /* Writes len bytes at offset, which may be past the end; the gap reads as zeros. offset +
     * len is at most VFS_SIZE_MAX. Returns how many it wrote, with node->size to match, or an
     * error if it wrote none. */
    int32_t (*write)(struct vnode *node, uint32_t offset, const void *buf, uint32_t len);
    int (*truncate)(struct vnode *node, uint32_t size);

    /* Nobody holds node any more. If it was removed, its contents go now. */
    void (*release)(struct vnode *node);
    /* Frees fs, which is not mounted and of which nobody holds a vnode. */
    void (*destroy)(struct filesystem *fs);
};

struct filesystem {
    const struct fs_ops *ops;
    struct vnode *root;
    uint32_t holds;                             /* on all of its vnodes together */
};

/* Keeps node in use until vfs_put, and returns it. */
struct vnode *vfs_hold(struct vnode *node);
void vfs_put(struct vnode *node);

#endif
