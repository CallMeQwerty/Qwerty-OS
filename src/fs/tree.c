#include "fs/tree.h"
#include "fs/path.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* Entries that tree_list reads at once. For each piece `main` may have to wait for a step of a
 * command that uses the disk, so there must not be many pieces. */
#define PIECE 128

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

int tree_list(const char *path, int (*fn)(const struct vfs_dirent *e, void *arg), void *arg)
{
    static struct vfs_dirent piece[PIECE];      /* not on the stack: it is large */
    int n, r = 0, fd = vfs_open(path, VFS_READ);
    if (fd < 0)
        return fd;
    while (r == 0 && (n = vfs_readdir(fd, piece, PIECE)) != 0) {
        r = n < 0 ? n : 0;
        for (int i = 0; i < n && r == 0; i++)
            r = fn(&piece[i], arg);
    }
    vfs_close(fd);
    return r;
}

/* The directories that tree_count has still to look into: their paths, one after the other,
 * each with its NUL. */
struct queue {
    char *text;
    uint32_t len, size;
    uint32_t dir;                               /* the offset of the one that it looks into */
    uint32_t count;                             /* the entries so far */
    uint32_t print;                             /* of them, and of the directories they are in */
};

/* FNV-1a. */
static uint32_t print_on(uint32_t print, const void *data, uint32_t len)
{
    const uint8_t *bytes = data;
    for (uint32_t i = 0; i < len; i++)
        print = (print ^ bytes[i]) * 0x01000193;
    return print;
}

/* Counts an entry of the directory at offset dir. If it is a directory, its path goes to the end of
 * the queue. */
static int count_entry(const struct vfs_dirent *e, void *arg)
{
    struct queue *q = arg;
    uint32_t dir_len = strlen(q->text + q->dir), name_len = strlen(e->name);
    uint32_t about[] = { e->type, e->size };
    q->count++;
    q->print = print_on(print_on(q->print, e->name, name_len + 1), about, sizeof(about));
    if (e->type != VFS_DIR)
        return 0;
    uint32_t need = q->len + dir_len + 1 + name_len + 1;
    if (need > q->size) {
        char *text = krealloc(q->text, need * 2);
        if (!text)
            return VFS_ERR_NO_MEMORY;
        q->text = text;
        q->size = need * 2;
    }
    memcpy(q->text + q->len, q->text + q->dir, dir_len);
    q->text[q->len + dir_len] = '/';
    memcpy(q->text + q->len + dir_len + 1, e->name, name_len + 1);
    q->len = need;
    return 0;
}

int tree_count(const char *path, uint32_t *count, uint32_t *print)
{
    struct queue q = { .len = strlen(path) + 1, .print = 0x811C9DC5 };
    int r = 0;
    *count = *print = 0;
    q.size = q.len;
    q.text = kmalloc(q.size);
    if (!q.text)
        return VFS_ERR_NO_MEMORY;
    memcpy(q.text, path, q.len);
    /* A path stays in the queue after its directory was read, and count_entry can move them all:
     * so they are found by their offset. */
    for (; r == 0 && q.dir < q.len; q.dir += strlen(q.text + q.dir) + 1) {
        q.print = print_on(q.print, q.text + q.dir, strlen(q.text + q.dir) + 1);
        r = tree_list(q.text + q.dir, count_entry, &q);
    }
    *count = q.count;
    *print = q.print;
    kfree(q.text);
    return r;
}
