#ifndef QWERTY_FS_TREE_H
#define QWERTY_FS_TREE_H

#include "fs/path.h"
#include "fs/vfs.h"

/* Whole directory trees, on top of the VFS. */

/* Removes the file or directory at p, of this type, with everything in it. It goes down by
 * adding names to p and up by cutting them off, and starts each directory's listing again when
 * it comes back to it, so the stack and the descriptors it uses do not depend on the depth of
 * the tree. p must not end in a slash. It stops at the first thing that does not go, and
 * returns 0 or a VFS_ERR_ code.
 * After an error p names what did not go, which can be below where it started. The caller asks
 * vfs_has_mount first: otherwise the files next to a mounted file system are gone before
 * VFS_ERR_BUSY tells of it. */
int tree_remove(struct path *p, enum vfs_type type);

/* Calls fn(entry, arg) for each entry of the directory at path, until it returns something other
 * than 0. Returns that, or 0 at the end, or a VFS_ERR_ code. The entry is only there during the
 * call. Only for `main`, and not from fn: the buffer is there once. */
int tree_list(const char *path, int (*fn)(const struct vfs_dirent *e, void *arg), void *arg);

/* Counts the files and directories in the directory at path, at any depth, in *count: what to
 * say before removing it. *print is a number that is another one once something in there was
 * added, removed, moved or renamed, or a file has another size. Returns 0 or a VFS_ERR_ code; the
 * memory it needs grows with the number of directories. Only for `main`, as it uses tree_list. */
int tree_count(const char *path, uint32_t *count, uint32_t *print);

#endif
