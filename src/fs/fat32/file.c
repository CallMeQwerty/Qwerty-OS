#include "fs/fat32/file.h"
#include "fs/fat32/directory.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* Contents go straight between the disk and the caller's buffer, as many sectors at once as
 * follow each other on the disk. Only a sector that is needed in part goes through the cache. */

/* A piece of a transfer: sectors whole ones, or if that is 0 a part of one. */
struct piece {
    uint32_t sector, sectors;
    uint32_t start;                             /* of the part, in its sector */
    uint32_t len;                               /* bytes */
};

/* The first piece of len bytes at offset, all of them inside the node's chain. */
static int next_piece(struct fat_volume *v, struct fat_node *n, uint32_t offset, uint32_t len,
                      struct piece *p)
{
    uint32_t index = offset / v->cluster_size, inside = offset % v->cluster_size / FAT_SECTOR;
    uint32_t cluster, sectors = len / FAT_SECTOR;
    int r = fat_cluster_at(v, n, index, &cluster);
    if (r != 0)
        return r;
    p->sector = fat_cluster_sector(v, cluster) + inside;
    p->start = offset % FAT_SECTOR;
    if (p->start != 0 || sectors == 0) {
        p->sectors = 0;
        p->len = len < FAT_SECTOR - p->start ? len : FAT_SECTOR - p->start;
        return 0;
    }
    if (sectors > BLOCK_MAX_SECTORS)
        sectors = BLOCK_MAX_SECTORS;
    uint32_t have = v->cluster_sectors - inside;
    while (have < sectors) {
        uint32_t next;
        r = fat_next(v, cluster, &next);
        if (r != 0)
            return r;
        if (next != cluster + 1)
            break;
        cluster = next;
        n->seen = cluster;
        n->seen_index = ++index;
        have += v->cluster_sectors;
    }
    p->sectors = have < sectors ? have : sectors;
    p->len = p->sectors * FAT_SECTOR;
    return 0;
}

int32_t fat_read_file(struct fat_volume *v, struct fat_node *n, uint32_t offset, void *buf,
                      uint32_t len)
{
    uint8_t *to = buf;
    for (uint32_t done = 0; done < len;) {
        struct piece p;
        int r = next_piece(v, n, offset + done, len - done, &p);
        if (r != 0)
            return r;
        if (p.sectors == 0) {
            uint8_t *sector;
            r = fat_sector(v, p.sector, &sector);
            if (r != 0)
                return r;
            memcpy(to + done, sector + p.start, p.len);
        } else if (block_read(v->dev, p.sector, p.sectors, to + done) != 0) {
            return VFS_ERR_IO;
        }
        done += p.len;
    }
    return (int32_t)len;
}

/* Writes len bytes from from, or zeros if that is NULL, into the node's chain. Up to size the
 * file has contents to keep; what is behind that in the same sector becomes zero. *done says how
 * many bytes were written, also if it fails. */
static int put_bytes(struct fat_volume *v, struct fat_node *n, uint32_t offset, const uint8_t *from,
                     uint32_t len, uint32_t size, uint32_t *done)
{
    static uint8_t part[FAT_SECTOR];
    for (*done = 0; *done < len;) {
        struct piece p;
        uint32_t at = offset + *done;
        int r = next_piece(v, n, at, len - *done, &p);
        if (r != 0)
            return r;
        if (p.sectors == 0) {
            memset(part, 0, FAT_SECTOR);
            if (at - p.start < size) {
                uint8_t *sector;
                uint32_t keep = size - (at - p.start);
                r = fat_sector(v, p.sector, &sector);
                if (r != 0)
                    return r;
                memcpy(part, sector, keep < FAT_SECTOR ? keep : FAT_SECTOR);
            }
            if (from)
                memcpy(part + p.start, from + *done, p.len);
            else
                memset(part + p.start, 0, p.len);
            r = fat_write(v, p.sector, 1, part);
        } else if (from) {
            r = fat_write(v, p.sector, p.sectors, from + *done);
        } else {
            r = fat_zero(v, p.sector, p.sectors);
        }
        if (r != 0)
            return r;
        *done += p.len;
    }
    return 0;
}

static uint32_t clusters_for(const struct fat_volume *v, uint32_t size)
{
    return size / v->cluster_size + (size % v->cluster_size != 0);
}

int fat_check_chain(struct fat_volume *v, struct fat_node *n)
{
    int r = fat_find_end(v, n);
    if (r == 0 && n->clusters < clusters_for(v, n->v.size))
        r = fat_damaged(v, "a file is longer than its chain of clusters");
    return r;
}

/* Makes the chain long enough for *end bytes. If the disk is too full for that, *end becomes
 * what fits; if that is not more than least, nothing changes. */
static int grow_chain(struct fat_volume *v, struct fat_node *n, uint32_t least, uint32_t *end)
{
    int r = fat_check_chain(v, n);
    uint32_t want = clusters_for(v, *end);
    if (r != 0 || want <= n->clusters)
        return r;
    r = fat_count_free(v);
    if (r != 0)
        return r;
    if (want - n->clusters > v->free) {
        want = n->clusters + v->free;
        uint64_t fits = (uint64_t)want * v->cluster_size;
        if (fits <= least)
            return VFS_ERR_NO_SPACE;
        *end = (uint32_t)fits;
    }
    int leads = n->sector && n->first;
    while (n->clusters < want) {
        uint32_t first, count;
        r = fat_extend(v, n->last, want - n->clusters, &first, &count);
        if (r == 0 && n->first) {
            /* Nothing leads to the chain of a new file yet, nor to that of a removed one. */
            r = leads ? fat_flush(v) : 0;
            if (r == 0)
                r = fat_link(v, n->last, first);
            if (r != 0 && !v->read_only)
                fat_cut(v, 0, first);           /* nothing leads there */
        }
        if (r < 0)
            return r;                           /* the space may be lost */
        if (!n->first)
            n->first = first;
        n->last = first + count - 1;
        n->clusters += count;
    }
    return 0;
}

/* Gives back what the chain has beyond its first keep clusters. The first one stays as long as
 * the entry leads there, which it can do in a file without contents from another system. */
static int shrink_chain(struct fat_volume *v, struct fat_node *n, uint32_t keep)
{
    uint32_t last = 0, first = n->first;
    uint8_t *p;
    int r = fat_find_end(v, n);
    if (r == 0 && keep == 0 && n->sector) {
        r = fat_sector(v, n->sector, &p);
        if (r == 0 && fat_entry_first(p + n->slot % FAT_SECTOR_SLOTS * FAT_SLOT))
            keep = 1;
    }
    if (r != 0 || keep >= n->clusters)
        return r;
    if (keep > 0) {
        r = fat_cluster_at(v, n, keep - 1, &last);
        if (r == 0)
            r = fat_next(v, last, &first);
        if (r != 0)
            return r;
    } else {
        n->first = 0;
        n->seen = 0;
    }
    n->last = last;
    n->clusters = keep;
    r = fat_cut(v, last, first);
    if (r != 0)
        n->last = 0;                            /* the chain may be as long as before */
    return r;
}

/* Makes the node's entry say its size and, unless that is 0, its first cluster. A removed file
 * has no entry. */
static int update_entry(struct fat_volume *v, const struct fat_node *n)
{
    uint8_t *p;
    if (!n->sector)
        return 0;
    int r = fat_sector(v, n->sector, &p);
    if (r != 0)
        return r;
    uint8_t *raw = p + n->slot % FAT_SECTOR_SLOTS * FAT_SLOT;
    fat_set_entry_first(raw, n->v.size ? n->first : 0);
    fat_put32(raw + ENTRY_SIZE, n->v.size);
    fat_put_now(raw + ENTRY_WRITTEN);
    memcpy(raw + ENTRY_ACCESSED, raw + ENTRY_WRITTEN + 2, 2);
    raw[ENTRY_ATTRIBUTES] |= ATTR_ARCHIVE;
    return fat_write_meta(v, n->sector, p);
}

/* What is in a file that grows must be on the disk before its new size. A removed file has no
 * entry, so nothing has to wait for it. */
static int flush_contents(struct fat_volume *v, const struct fat_node *n)
{
    return n->sector ? fat_flush(v) : 0;
}

/* Every change of a file starts with this. */
static int begin_change(struct fat_volume *v, const struct fat_node *n)
{
    return n->attributes & ATTR_READ_ONLY ? VFS_ERR_READ_ONLY : fat_begin(v);
}

int32_t fat_write_file(struct fat_volume *v, struct fat_node *n, uint32_t offset, const void *buf,
                       uint32_t len)
{
    uint32_t size = n->v.size, end = offset + len, done = 0;
    int r = begin_change(v, n);
    if (r != 0)
        return r;
    r = grow_chain(v, n, offset, &end);
    if (r == 0 && offset > size)
        r = put_bytes(v, n, size, NULL, offset - size, size, &done);
    if (r == 0)
        r = put_bytes(v, n, offset, buf, end - offset, size, &done);
    else
        done = 0;
    if (done > 0) {
        int error = 0;
        if (offset + done > size) {
            n->v.size = offset + done;
            error = flush_contents(v, n);
        }
        if (error == 0)
            error = update_entry(v, n);
        if (error != 0) {
            n->v.size = size;
            done = 0;
            r = error;
        }
    }
    /* If this fails, the file has clusters it does not need, until it grows or is removed. */
    if (r != 0 && !v->read_only)
        shrink_chain(v, n, clusters_for(v, n->v.size));
    return done > 0 ? (int32_t)done : r;
}

int fat_resize_file(struct fat_volume *v, struct fat_node *n, uint32_t size)
{
    uint32_t old = n->v.size, end = size, done;
    int r = begin_change(v, n);
    if (r != 0 || size == old)
        return r;
    if (size > old) {
        r = grow_chain(v, n, size - 1, &end);
        if (r == 0)
            r = put_bytes(v, n, old, NULL, size - old, old, &done);
        if (r == 0)
            r = flush_contents(v, n);
    } else {
        r = fat_check_chain(v, n);
    }
    if (r == 0) {
        n->v.size = size;
        r = update_entry(v, n);
        if (r != 0)
            n->v.size = old;
        /* Also if no cluster comes free: what is behind the new end can be written again. A
         * removed file has no entry that must be on the disk before that. */
        else if (size < old && n->sector)
            r = fat_flush_entry(v);
    }
    /* From here on the file is as it should be, or as it was. */
    if (!v->read_only)
        shrink_chain(v, n, clusters_for(v, n->v.size));
    return r;
}
