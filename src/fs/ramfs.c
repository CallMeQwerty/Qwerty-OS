#include "fs/ramfs.h"
#include "fs/filesystem.h"
#include "kernel/heap.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* A file's contents are blocks of 4 KiB and a table of pointers to them. An append touches the
 * last block only. The table doubles when it is full, so what it copies stays small too: 4
 * bytes for each 4 KiB. It ends with the last block again when the file is cut. A block that
 * was never written is NULL and reads as zeros. The bytes of a block past the end of the file
 * are always zero, so a file can grow without clearing them. */
#define BLOCK       4096u
#define FIRST_TABLE 4u                          /* pointers in a file's first table */

struct node {
    struct vnode v;                             /* first: a vnode's address is its node's */
    char *name;                                 /* not NUL-terminated; NULL for the root */
    uint32_t name_len;
    struct node *prev, *next;                   /* in the directory, in the order added */
    uint64_t id;                                /* grows along that list: a listing's position */
    /* a directory */
    struct node *first, *last;
    uint64_t last_id;                           /* the highest given out; never reused */
    struct node *listed;                        /* what a listing returned last; or NULL */
    /* a file */
    uint8_t **blocks;
    uint32_t capacity;                          /* pointers in blocks */
};

struct ramfs {
    struct filesystem fs;                       /* first, like a node's vnode */
    struct node root;
};

static const struct fs_ops ramfs_ops;

static struct node *to_node(struct vnode *v)
{
    return (struct node *)v;
}

/* ---------- the tree ---------- */

static void attach(struct node *dir, struct node *n)
{
    n->v.parent = &dir->v;
    n->id = ++dir->last_id;
    n->prev = dir->last;
    n->next = NULL;
    if (dir->last)
        dir->last->next = n;
    else
        dir->first = n;
    dir->last = n;
}

static void detach(struct node *n)
{
    struct node *dir = to_node(n->v.parent);
    if (dir->listed == n)
        dir->listed = n->prev;
    if (n->prev)
        n->prev->next = n->next;
    else
        dir->first = n->next;
    if (n->next)
        n->next->prev = n->prev;
    else
        dir->last = n->prev;
    n->prev = n->next = NULL;
    n->v.parent = NULL;
}

static void free_blocks(struct node *n, uint32_t from)
{
    for (uint32_t i = from; i < n->capacity; i++) {
        kfree(n->blocks[i]);
        n->blocks[i] = NULL;
    }
}

static void free_node(struct node *n)
{
    free_blocks(n, 0);
    kfree(n->blocks);
    kfree(n->name);
    kfree(n);
}

/* A copy of name on the heap. Control characters are refused, so that a listing cannot upset
 * the terminal. */
static int copy_name(const struct vfs_name *name, char **out)
{
    for (uint32_t i = 0; i < name->len; i++)
        if ((unsigned char)name->text[i] < 32 || name->text[i] == 127)
            return VFS_ERR_NAME;
    char *copy = kmalloc(name->len);
    if (!copy)
        return VFS_ERR_NO_MEMORY;
    memcpy(copy, name->text, name->len);
    *out = copy;
    return 0;
}

static int ramfs_lookup(struct vnode *dir, const struct vfs_name *name, struct vnode **out)
{
    for (struct node *n = to_node(dir)->first; n; n = n->next) {
        if (n->name_len == name->len && memcmp(n->name, name->text, name->len) == 0) {
            *out = vfs_hold(&n->v);
            return 0;
        }
    }
    return VFS_ERR_NOT_FOUND;
}

static int ramfs_create_node(struct vnode *dir, const struct vfs_name *name, enum vfs_type type,
                             struct vnode **out)
{
    char *copy;
    int r = copy_name(name, &copy);
    if (r != 0)
        return r;
    struct node *n = kzalloc(sizeof(*n));
    if (!n) {
        kfree(copy);
        return VFS_ERR_NO_MEMORY;
    }
    n->v.fs = dir->fs;
    n->v.type = type;
    n->name = copy;
    n->name_len = name->len;
    attach(to_node(dir), n);
    *out = vfs_hold(&n->v);
    return 0;
}

static int ramfs_remove(struct vnode *dir, struct vnode *node)
{
    (void)dir;
    if (to_node(node)->first)
        return VFS_ERR_NOT_EMPTY;
    detach(to_node(node));                      /* ramfs_release frees it */
    return 0;
}

static int ramfs_rename(struct vnode *node, struct vnode *from_dir, struct vnode *to_dir,
                        const struct vfs_name *name, struct vnode *replaced)
{
    struct node *n = to_node(node);
    char *copy;
    int r = copy_name(name, &copy);             /* the only step that can fail comes first */
    if (r != 0)
        return r;
    if (replaced)
        detach(to_node(replaced));
    kfree(n->name);
    n->name = copy;
    n->name_len = name->len;
    /* In its own directory it keeps its place, so a listing does not see it twice. */
    if (from_dir != to_dir) {
        detach(n);
        attach(to_node(to_dir), n);
    }
    return 0;
}

static int ramfs_readdir(struct vnode *dir, uint64_t *pos, struct vfs_dirent *out)
{
    /* The position is the id of the last entry returned, which may be gone by now. That entry
     * is mostly the one in listed. If it is not, because of another listing, any entry up to
     * the position will do to start from: the ids grow along the list. */
    struct node *d = to_node(dir);
    struct node *n = d->listed && d->listed->id <= *pos ? d->listed : d->first;
    while (n && n->id <= *pos)
        n = n->next;
    if (!n)
        return 0;
    d->listed = n;
    *pos = n->id;
    out->type = n->v.type;
    out->size = n->v.size;
    memcpy(out->name, n->name, n->name_len);
    out->name[n->name_len] = '\0';
    return 1;
}

/* ---------- contents ---------- */

/* The part of a transfer of len bytes at offset that lies in offset's block. */
static uint32_t part_in_block(uint32_t offset, uint32_t len)
{
    uint32_t rest = BLOCK - offset % BLOCK;
    return len < rest ? len : rest;
}

static int32_t ramfs_read(struct vnode *node, uint32_t offset, void *buf, uint32_t len)
{
    const struct node *n = to_node(node);
    uint8_t *to = buf;
    for (uint32_t done = 0; done < len;) {
        uint32_t at = offset + done, i = at / BLOCK;
        uint32_t part = part_in_block(at, len - done);
        if (i < n->capacity && n->blocks[i])
            memcpy(to + done, n->blocks[i] + at % BLOCK, part);
        else
            memset(to + done, 0, part);
        done += part;
    }
    return (int32_t)len;
}

/* Makes the table long enough for block i. */
static int grow_table(struct node *n, uint32_t i)
{
    if (i < n->capacity)
        return 0;
    uint32_t capacity = n->capacity ? n->capacity * 2 : FIRST_TABLE;
    if (capacity <= i)
        capacity = i + 1;
    uint8_t **blocks = krealloc(n->blocks, capacity * sizeof(*blocks));
    if (!blocks)
        return -1;
    memset(blocks + n->capacity, 0, (capacity - n->capacity) * sizeof(*blocks));
    n->blocks = blocks;
    n->capacity = capacity;
    return 0;
}

/* Lets the table end with its last block. If there is no memory to move it to a shorter one,
 * it stays: cutting a file must always work. */
static void shrink_table(struct node *n)
{
    uint32_t capacity = n->capacity;
    while (capacity && !n->blocks[capacity - 1])
        capacity--;
    if (capacity == n->capacity)
        return;
    uint8_t **blocks = NULL;
    if (capacity) {
        blocks = krealloc(n->blocks, capacity * sizeof(*blocks));
        if (!blocks)
            return;
    } else {
        kfree(n->blocks);
    }
    n->blocks = blocks;
    n->capacity = capacity;
}

/* The size follows every block, so a write that runs out of memory leaves a file that ends
 * with the last byte written. */
static int32_t ramfs_write(struct vnode *node, uint32_t offset, const void *buf, uint32_t len)
{
    struct node *n = to_node(node);
    const uint8_t *from = buf;
    uint32_t done = 0;
    while (done < len) {
        uint32_t at = offset + done, i = at / BLOCK, start = at % BLOCK;
        uint32_t part = part_in_block(at, len - done);
        if (grow_table(n, i) != 0)
            break;
        if (!n->blocks[i]) {
            uint8_t *block = kmalloc(BLOCK);
            if (!block)
                break;
            memset(block, 0, start);
            memset(block + start + part, 0, BLOCK - start - part);
            n->blocks[i] = block;
        }
        memcpy(n->blocks[i] + start, from + done, part);
        done += part;
        if (at + part > node->size)
            node->size = at + part;
    }
    if (done < len)
        shrink_table(n);                        /* it may have grown for a block far out */
    return done || !len ? (int32_t)done : VFS_ERR_NO_MEMORY;
}

static int ramfs_truncate(struct vnode *node, uint32_t size)
{
    struct node *n = to_node(node);
    if (size < node->size) {
        uint32_t i = size / BLOCK, start = size % BLOCK;
        free_blocks(n, start ? i + 1 : i);
        if (start && i < n->capacity && n->blocks[i])
            memset(n->blocks[i] + start, 0, BLOCK - start);
        shrink_table(n);
    }
    node->size = size;
    return 0;
}

/* ---------- lifetime ---------- */

/* A node in the tree stays in memory whether anybody holds it or not. */
static void ramfs_release(struct vnode *node)
{
    if (!node->parent && node != node->fs->root)
        free_node(to_node(node));
}

/* Frees the nodes from the leaves up, without recursion: the tree may be deeper than the
 * stack. */
static void ramfs_destroy(struct filesystem *fs)
{
    struct node *root = to_node(fs->root), *n = root;
    for (;;) {
        while (n->first)
            n = n->first;
        if (n == root)
            break;
        struct node *dir = to_node(n->v.parent);
        detach(n);
        free_node(n);
        n = dir;
    }
    kfree(fs);
}

static struct vnode *ramfs_directory(struct vnode *file)
{
    return file->parent;
}

static const struct fs_ops ramfs_ops = {
    .lookup = ramfs_lookup,
    .create = ramfs_create_node,
    .remove = ramfs_remove,
    .rename = ramfs_rename,
    .readdir = ramfs_readdir,
    .read = ramfs_read,
    .write = ramfs_write,
    .truncate = ramfs_truncate,
    .directory = ramfs_directory,
    .release = ramfs_release,
    .destroy = ramfs_destroy,
};

struct filesystem *ramfs_create(void)
{
    struct ramfs *r = kzalloc(sizeof(*r));
    if (!r)
        return NULL;
    r->fs.ops = &ramfs_ops;
    r->fs.root = &r->root.v;
    r->root.v.fs = &r->fs;
    r->root.v.type = VFS_DIR;
    return &r->fs;
}
