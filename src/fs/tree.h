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

/* Counts the files and directories in the directory at path, at any depth, in *count: what to
 * say before removing it. Returns 0 or a VFS_ERR_ code; the memory it needs grows with the
 * number of directories. Only for `main`: its buffer is there once. */
int tree_count(const char *path, uint32_t *count);

#endif
