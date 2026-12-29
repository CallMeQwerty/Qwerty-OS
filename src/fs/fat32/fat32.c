#include "fs/fat32/fat32.h"
#include "fs/fat32/directory.h"
#include "fs/fat32/file.h"
#include "fs/fat32/rename.h"
#include "fs/fat32/volume.h"
#include "fs/filesystem.h"
#include "kernel/heap.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* What the VFS sees: files and directories in use, and the operations on them. */

static const struct fs_ops fat32_ops;

static struct fat_volume *to_volume(struct filesystem *fs)
{
    return (struct fat_volume *)fs;
}

static struct fat_node *to_node(struct vnode *node)
{
    return (struct fat_node *)node;
}

/* ---------- nodes ---------- */

/* A node is known by the place of its short entry, which no other file has at the same time.
 * Those in use are in a list; there are few. */
static struct fat_node *find_node(struct fat_volume *v, uint32_t sector, uint32_t slot)
{
    for (struct fat_node *n = v->nodes; n; n = n->next)
        if (n->sector == sector && n->slot % FAT_SECTOR_SLOTS == slot % FAT_SECTOR_SLOTS)
            return n;
    return NULL;
}

/* Fills in a new node for the entry raw in dir, adds it to the list and holds it. */
static struct vnode *use_node(struct fat_volume *v, struct fat_node *n, struct fat_node *dir,
                              const uint8_t *raw)
{
    n->v.fs = &v->fs;
    n->v.type = raw[ENTRY_ATTRIBUTES] & ATTR_DIRECTORY ? VFS_DIR : VFS_FILE;
    n->first = fat_entry_first(raw);
    n->attributes = raw[ENTRY_ATTRIBUTES];
    n->dir = dir->first;
    if (n->v.type == VFS_DIR)
        n->v.parent = vfs_hold(&dir->v);
    else
        n->v.size = fat_get32(raw + ENTRY_SIZE);
    n->next = v->nodes;
    v->nodes = n;
    return vfs_hold(&n->v);
}

/* Checks the first cluster in an entry of dir before there is a node for it, so that of a node
 * is always one of the volume, or 0 for an empty file. */
static int check_first(struct fat_volume *v, const struct fat_node *dir, const uint8_t *raw)
{
    uint32_t first = fat_entry_first(raw), next;
    int is_dir = raw[ENTRY_ATTRIBUTES] & ATTR_DIRECTORY;
    uint8_t *p;
    if (!first && !is_dir)
        return 0;
    if (!fat_is_cluster(v, first))
        return fat_damaged(v, is_dir ? "a directory starts at an impossible cluster"
                                     : "a file starts at an impossible cluster");
    /* A directory in itself would make a path that goes on for ever. */
    for (const struct vnode *up = is_dir ? &dir->v : NULL; up; up = up->parent)
        if (((const struct fat_node *)up)->first == first)
            return fat_damaged(v, "a directory contains itself");
    /* If the cluster is free, the next new file could get it. If another entry in use leads to
     * it, the one that is removed first frees the clusters of the other. Then nothing must be
     * written any more, but what is there can still be read. */
    int r = fat_next(v, first, &next);
    if (r != 0 && r != VFS_ERR_DAMAGED)
        return r;
    if (first == v->root.first)
        fat_damaged(v, "an entry leads to the root directory");
    for (const struct fat_node *n = v->nodes; n; n = n->next)
        if (n->first == first)
            fat_damaged(v, "two entries lead to the same cluster");
    if (!is_dir)
        return 0;
    /* The first entry of a directory leads to itself. If not, this is something else by now, and
     * a new entry would be written into it. */
    r = fat_sector(v, fat_cluster_sector(v, first), &p);
    if (r == 0 && (!fat_is_dot_entry(p) || fat_entry_first(p) != first))
        r = fat_damaged(v, "a directory does not start with itself");
    return r;
}

/* ---------- names ---------- */

/* The name of an entry as units and as text: the long one if it has one that could be used in a
 * path, else the short one. Returns how many units. */
static uint32_t entry_name(const struct fat_entry *e, uint16_t *units, char *text)
{
    uint32_t len = e->len;
    if (e->long_slots && fat_check_name(e->name, len) == 0 &&
        fat_to_utf8(e->name, len, text, VFS_NAME_MAX + 1) >= 0) {
        memcpy(units, e->name, len * sizeof(units[0]));
        return len;
    }
    len = fat_short_text(e->raw, e->raw[ENTRY_CASE], units);
    fat_to_utf8(units, len, text, VFS_NAME_MAX + 1);
    return len;
}

/* Is it a file or directory, not the name of the volume, "." or ".."? */
static int is_listed(const struct fat_entry *e)
{
    return !(e->raw[ENTRY_ATTRIBUTES] & ATTR_VOLUME) && !fat_is_dot_entry(e->raw);
}

/* Does the entry have this name, long or short? */
static int has_name(const struct fat_entry *e, const uint16_t *units, uint32_t len)
{
    uint16_t text[FAT_SHORT_TEXT];
    if (e->long_slots && fat_names_equal(e->name, e->len, units, len))
        return 1;
    return fat_names_equal(text, fat_short_text(e->raw, 0, text), units, len);
}

/* ---------- operations ---------- */

static int fat32_lookup(struct vnode *dir, const struct vfs_name *name, struct vnode **out)
{
    struct fat_volume *v = to_volume(dir->fs);
    struct fat_node *d = to_node(dir);
    uint16_t units[FAT_NAME_MAX];
    struct fat_entry e;
    uint32_t slot = 0;
    int len = fat_to_utf16(name->text, name->len, units), r;
    if (len < 0)
        return VFS_ERR_NOT_FOUND;
    while ((r = fat_scan(v, d, &slot, &e)) == 1)
        if (is_listed(&e) && has_name(&e, units, (uint32_t)len))
            break;
    if (r != 1)
        return r ? r : VFS_ERR_NOT_FOUND;
    struct fat_node *n = find_node(v, e.sector, e.slot);
    if (n) {
        /* n->slot is right in one directory only. In another one it is that of another file. */
        if (n->dir != d->first)
            fat_damaged(v, "two directories share a cluster");
        *out = vfs_hold(&n->v);
        return 0;
    }
    r = check_first(v, d, e.raw);
    if (r != 0)
        return r;
    n = kzalloc(sizeof(*n));
    if (!n)
        return VFS_ERR_NO_MEMORY;
    n->sector = e.sector;
    n->slot = e.slot;
    n->long_slots = e.long_slots;
    *out = use_node(v, n, d, e.raw);
    return 0;
}

/* Takes a cluster for a new directory in dir and fills in "." and "..". If raw then leads to the
 * cluster, it was taken, also if this fails. */
static int make_directory(struct fat_volume *v, const struct fat_node *dir, uint8_t *raw)
{
    uint32_t first, count;
    uint8_t *p;
    int r = fat_extend(v, 0, 1, &first, &count);
    if (r != 0)
        return r;
    fat_set_entry_first(raw, first);
    r = fat_zero(v, fat_cluster_sector(v, first), v->cluster_sectors);
    if (r == 0)
        r = fat_sector(v, fat_cluster_sector(v, first), &p);
    if (r != 0)
        return r;
    memcpy(p, raw, FAT_SLOT);
    memset(p, ' ', FAT_SHORT_SIZE);
    memcpy(p + FAT_SLOT, p, FAT_SLOT);
    p[0] = p[FAT_SLOT] = p[FAT_SLOT + 1] = '.';
    fat_set_entry_first(p + FAT_SLOT, dir == &v->root ? 0 : dir->first);
    r = fat_write_meta(v, fat_cluster_sector(v, first), p);
    return r ? r : fat_flush(v);                /* before an entry leads there */
}

static int fat32_create(struct vnode *dir, const struct vfs_name *name, enum vfs_type type,
                        struct vnode **out)
{
    struct fat_volume *v = to_volume(dir->fs);
    struct fat_node *d = to_node(dir);
    uint16_t units[FAT_NAME_MAX];
    struct fat_new_entry entry;
    uint32_t slot, grow, need;
    int r = fat_begin(v);
    if (r == 0)
        r = fat_name_entry(v, d, name, NULL, units, &entry);
    if (r == 0)
        r = fat_find_slots(v, d, entry.slots, &slot, &grow);
    if (r == 0)
        r = fat_count_free(v);
    if (r != 0)
        return r;
    need = grow + (type == VFS_DIR);
    if (need > v->free)
        return VFS_ERR_NO_SPACE;
    struct fat_node *n = kzalloc(sizeof(*n));
    if (!n)
        return VFS_ERR_NO_MEMORY;

    entry.raw[ENTRY_ATTRIBUTES] = type == VFS_DIR ? ATTR_DIRECTORY : ATTR_ARCHIVE;
    fat_put_now(entry.raw + ENTRY_CREATED);
    memcpy(entry.raw + ENTRY_WRITTEN, entry.raw + ENTRY_CREATED, 4);
    memcpy(entry.raw + ENTRY_ACCESSED, entry.raw + ENTRY_CREATED + 2, 2);
    if (type == VFS_DIR)
        r = make_directory(v, d, entry.raw);
    if (r == 0 && grow > 0)
        r = fat_grow_directory(v, d, grow);
    if (r == 0)
        r = fat_write_entry(v, d, slot, &entry, NULL, &n->sector);
    if (r != 0) {
        /* The short name comes last, so nothing leads to the cluster of a new directory. */
        uint32_t first = fat_entry_first(entry.raw);
        if (first && !v->read_only)
            fat_cut(v, 0, first);
        kfree(n);
        return r;
    }
    n->slot = slot + entry.slots - 1;
    n->long_slots = entry.slots - 1;
    *out = use_node(v, n, d, entry.raw);
    return 0;
}

static int check_empty(struct fat_volume *v, struct fat_node *dir)
{
    struct fat_entry e;
    uint32_t slot = 0;
    int r;
    while ((r = fat_scan(v, dir, &slot, &e)) == 1)
        if (is_listed(&e))
            return VFS_ERR_NOT_EMPTY;
    return r;
}

/* n has no entry any more. A directory gives up the hold on the one it was in, which the caller
 * holds too. */
static void mark_removed(struct fat_node *n)
{
    n->sector = 0;
    if (n->v.parent)
        vfs_put(n->v.parent);
    n->v.parent = NULL;
}

static int fat32_remove(struct vnode *dir, struct vnode *node)
{
    struct fat_volume *v = to_volume(dir->fs);
    struct fat_node *n = to_node(node);
    int r = fat_begin(v);
    if (r == 0)
        r = node->type == VFS_DIR                ? check_empty(v, n)
            : n->attributes & ATTR_READ_ONLY ? VFS_ERR_READ_ONLY
                                             : fat_check_chain(v, n);
    if (r == 0)
        r = fat_delete_entry(v, n);
    /* The clusters come free later, and the name may start in the sector before. */
    if (r == 0 && (n->first || n->long_slots > n->slot % FAT_SECTOR_SLOTS))
        r = fat_flush_entry(v);
    if (r != 0)
        return r;
    /* The file is gone. If this fails, parts of its name stay behind, which nobody sees. */
    fat_delete_rest(v, to_node(dir), n);
    mark_removed(n);
    return 0;
}

static int fat32_rename(struct vnode *node, struct vnode *from_dir, struct vnode *to_dir,
                        const struct vfs_name *name, struct vnode *replaced)
{
    int r = fat_rename(to_volume(node->fs), to_node(node), to_node(from_dir), to_node(to_dir), name,
                       replaced ? to_node(replaced) : NULL);
    if (r != 0)
        return r;
    to_node(node)->dir = to_node(to_dir)->first;
    /* The parent need not be from_dir: on a damaged disk a directory can have two entries, and
     * node was found through one of them before. It is the parent that node holds. */
    struct vnode *parent = node->parent;
    if (node->type == VFS_DIR && parent != to_dir) {
        node->parent = vfs_hold(to_dir);
        vfs_put(parent);
    }
    return 0;
}

static int fat32_readdir(struct vnode *dir, uint64_t *pos, struct vfs_dirent *out)
{
    uint16_t units[FAT_NAME_MAX];
    struct fat_entry e;
    uint32_t slot = (uint32_t)*pos;
    int r;
    while ((r = fat_scan(to_volume(dir->fs), to_node(dir), &slot, &e)) == 1 && !is_listed(&e))
        ;
    if (r != 1)
        return r;
    *pos = slot;
    entry_name(&e, units, out->name);
    out->type = e.raw[ENTRY_ATTRIBUTES] & ATTR_DIRECTORY ? VFS_DIR : VFS_FILE;
    out->size = out->type == VFS_DIR ? 0 : fat_get32(e.raw + ENTRY_SIZE);
    return 1;
}

static int32_t fat32_read(struct vnode *node, uint32_t offset, void *buf, uint32_t len)
{
    return fat_read_file(to_volume(node->fs), to_node(node), offset, buf, len);
}

static int32_t fat32_write(struct vnode *node, uint32_t offset, const void *buf, uint32_t len)
{
    return fat_write_file(to_volume(node->fs), to_node(node), offset, buf, len);
}

static int fat32_truncate(struct vnode *node, uint32_t size)
{
    return fat_resize_file(to_volume(node->fs), to_node(node), size);
}

/* A file does not hold its directory, so that can be in use or not. */
static struct vnode *fat32_directory(struct vnode *file)
{
    struct fat_volume *v = to_volume(file->fs);
    const struct fat_node *n = to_node(file);
    if (!n->sector)
        return NULL;
    if (n->dir == v->root.first)
        return &v->root.v;
    for (struct fat_node *d = v->nodes; d; d = d->next)
        if (d->v.type == VFS_DIR && d->first == n->dir)
            return &d->v;
    return NULL;
}

/* ---------- lifetime ---------- */

/* Frees the node, and then the directories above it that only it kept in use. That is a loop,
 * and not a vfs_put of the parent: the tree may be deeper than the stack. */
static void fat32_release(struct vnode *node)
{
    struct fat_volume *v = to_volume(node->fs);
    struct fat_node *n = to_node(node);
    if (n == &v->root)
        return;
    if (!n->sector && n->first && fat_begin(v) == 0)
        fat_cut(v, 0, n->first);                /* if this fails, the space is lost */
    while (n != &v->root) {
        struct fat_node *parent = n->v.parent ? to_node(n->v.parent) : &v->root;
        int held = n->v.parent != NULL;
        struct fat_node **at = &v->nodes;
        while (*at != n)
            at = &(*at)->next;
        *at = n->next;
        kfree(n);
        if (!held)
            return;
        v->fs.holds--;
        if (--parent->v.holds > 0)
            return;
        n = parent;
    }
}

static int fat32_sync(struct filesystem *fs)
{
    return fat_sync(to_volume(fs));
}

static void free_volume(struct fat_volume *v)
{
    if (v)
        kfree(v->cache);
    kfree(v);
}

static void fat32_destroy(struct filesystem *fs)
{
    fat32_sync(fs);
    free_volume(to_volume(fs));
}

static const struct fs_ops fat32_ops = {
    .lookup = fat32_lookup,
    .create = fat32_create,
    .remove = fat32_remove,
    .rename = fat32_rename,
    .readdir = fat32_readdir,
    .read = fat32_read,
    .write = fat32_write,
    .truncate = fat32_truncate,
    .directory = fat32_directory,
    .release = fat32_release,
    .destroy = fat32_destroy,
    .sync = fat32_sync,
};

struct filesystem *fat32_open(struct block_device *dev, const char **why)
{
    struct fat_volume *v = kzalloc(sizeof(*v));
    if (v)
        v->cache = kmalloc(FAT_LINES * FAT_LINE * FAT_SECTOR);
    if (!v || !v->cache) {
        free_volume(v);
        *why = "there is not enough memory";
        return NULL;
    }
    v->fs.ops = &fat32_ops;
    v->fs.root = &v->root.v;
    v->root.v.fs = &v->fs;
    v->root.v.type = VFS_DIR;
    v->dev = dev;
    for (uint32_t i = 0; i < FAT_LINES; i++)
        v->lines[i].data = v->cache + i * FAT_LINE * FAT_SECTOR;
    *why = fat_read_layout(v);
    if (*why) {
        free_volume(v);
        return NULL;
    }
    fat_finish_rename(v);
    /* Now, before anything else uses the file systems: it reads the whole FAT, and the first change
     * would keep everybody waiting for that. If it fails, the first change tries again. */
    fat_count_free(v);
    return &v->fs;
}

int fat32_get_space(struct filesystem *fs, struct fat32_space *out)
{
    struct fat_volume *v = to_volume(fs);
    int r = fat_count_free(v);
    out->kib = (v->last_cluster - 1) * (v->cluster_size / 512) / 2;
    out->free_kib = r == 0 ? v->free * (v->cluster_size / 512) / 2 : 0;
    out->read_only = v->read_only;
    return r;
}
