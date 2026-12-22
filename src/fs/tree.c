#include "fs/tree.h"
#include "fs/path.h"
#include "fs/vfs.h"

#include <stdint.h>

/* Removes the files in the directory p up to its first subdirectory, whose name it adds to p.
 * If something cannot be removed, p names it. */
static int remove_files(struct path *p)
{
    struct vfs_dirent e;
    int r, progress = 0, fd = vfs_open(path_text(p), VFS_READ);
    if (fd < 0)
        return fd;
    while ((r = vfs_readdir(fd, &e)) == 1) {
        r = path_add(p, e.name);
        progress = 1;
        if (r != 0 || e.type == VFS_DIR)
            break;
        r = vfs_unlink(path_text(p));
        if (r != 0)
            break;
        path_cut(p);
    }
    vfs_close(fd);
    return r != 0 || progress ? r : VFS_ERR_NOT_EMPTY;
}

int tree_remove(struct path *p, enum vfs_type type)
{
    uint32_t top = p->len;
    if (type == VFS_FILE)
        return vfs_unlink(path_text(p));
    for (;;) {
        int r = vfs_rmdir(path_text(p));
        if (r == 0 && p->len == top)
            return 0;
        if (r == 0)
            path_cut(p);
        else if (r != VFS_ERR_NOT_EMPTY || (r = remove_files(p)) != 0)
            return r;
    }
}
