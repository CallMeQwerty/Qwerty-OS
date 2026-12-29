#include "fs/tree.h"
#include "fs/path.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

#define PIECE 128                               /* entries that tree_count reads at once */

/* Removes the files in the directory p up to its first subdirectory, whose name it adds to p.
 * If something cannot be removed, p names it. */
static int remove_files(struct path *p)
{
    struct vfs_dirent e;
    int r, progress = 0, fd = vfs_open(path_text(p), VFS_READ);
    if (fd < 0)
        return fd;
    while ((r = vfs_readdir(fd, &e, 1)) == 1) {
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

/* The directories that tree_count has still to look into: their paths, one after the other,
 * each with its NUL. */
struct queue {
    char *text;
    uint32_t len, size;
};

/* Adds the path at offset dir of the queue, a slash and name. */
static int enqueue(struct queue *q, uint32_t dir, const char *name)
{
    uint32_t dir_len = strlen(q->text + dir), name_len = strlen(name);
    uint32_t need = q->len + dir_len + 1 + name_len + 1;
    if (need > q->size) {
        char *text = krealloc(q->text, need * 2);
        if (!text)
            return VFS_ERR_NO_MEMORY;
        q->text = text;
        q->size = need * 2;
    }
    memcpy(q->text + q->len, q->text + dir, dir_len);
    q->text[q->len + dir_len] = '/';
    memcpy(q->text + q->len + dir_len + 1, name, name_len + 1);
    q->len = need;
    return 0;
}

int tree_count(const char *path, uint32_t *count)
{
    static struct vfs_dirent piece[PIECE];      /* not on the stack: it is large */
    struct queue q;
    int r = 0;
    *count = 0;
    q.len = q.size = strlen(path) + 1;
    q.text = kmalloc(q.size);
    if (!q.text)
        return VFS_ERR_NO_MEMORY;
    memcpy(q.text, path, q.len);
    /* A path stays in the queue after its directory was read, and enqueue can move them all:
     * so they are found by their offset. */
    for (uint32_t dir = 0; r == 0 && dir < q.len; dir += strlen(q.text + dir) + 1) {
        int fd = vfs_open(q.text + dir, VFS_READ);
        if (fd < 0) {
            r = fd;
            break;
        }
        while ((r = vfs_readdir(fd, piece, PIECE)) > 0) {
            int n = r;
            *count += (uint32_t)n;
            r = 0;
            for (int i = 0; i < n && r == 0; i++)
                if (piece[i].type == VFS_DIR)
                    r = enqueue(&q, dir, piece[i].name);
            if (r != 0)
                break;
        }
        vfs_close(fd);
    }
    kfree(q.text);
    return r;
}
