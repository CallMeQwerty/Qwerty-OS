#include "fs/fat32/volume.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* ---------- sectors ---------- */

/* The cache holds directories, the FAT and parts of files. It is written through: a sector in
 * it is never newer than the disk. Lines are read in one go, because a lookup goes through a
 * whole directory. */

int fat_sector(struct fat_volume *v, uint32_t sector, uint8_t **out)
{
    uint32_t first = sector / FAT_LINE * FAT_LINE, bit = 1u << (sector - first);
    struct fat_line *line = NULL, *oldest = v->lines;
    for (uint32_t i = 0; i < FAT_LINES && !line; i++) {
        struct fat_line *l = &v->lines[i];
        if (l->valid && l->first == first)
            line = l;
        else if (l->used < oldest->used)
            oldest = l;
    }
    if (!line) {
        line = oldest;
        line->first = first;
        line->valid = 0;
    }
    line->used = ++v->clock;
    uint8_t *data = line->data + (sector - first) * FAT_SECTOR;
    if (!(line->valid & bit)) {
        uint32_t left = v->dev->sectors - first, count = left < FAT_LINE ? left : FAT_LINE;
        /* If the line cannot be read, one of the other sectors may be the reason. */
        if (!line->valid && block_read(v->dev, first, count, line->data) == 0)
            line->valid = (1u << count) - 1;
        else if (block_read(v->dev, sector, 1, data) == 0)
            line->valid |= bit;
        else
            return VFS_ERR_IO;
    }
    *out = data;
    return 0;
}

int fat_write(struct fat_volume *v, uint32_t sector, uint32_t count, const void *buf)
{
    int error = block_write(v->dev, sector, count, buf);
    for (struct fat_line *l = v->lines; l < v->lines + FAT_LINES; l++) {
        if (!l->valid || l->first >= sector + count || l->first + FAT_LINE <= sector)
            continue;
        for (uint32_t i = 0; i < FAT_LINE; i++) {
            uint32_t at = l->first + i;
            if (!(l->valid & 1u << i) || at < sector || at >= sector + count)
                continue;
            if (error)
                l->valid &= ~(1u << i);         /* the disk may have either */
            else
                memmove(l->data + i * FAT_SECTOR,
                        (const uint8_t *)buf + (at - sector) * FAT_SECTOR, FAT_SECTOR);
        }
    }
    return error ? VFS_ERR_IO : 0;
}

int fat_write_meta(struct fat_volume *v, uint32_t sector, const uint8_t *buf)
{
    int r = fat_write(v, sector, 1, buf);
    if (r != 0 && !v->read_only)
        v->read_only = "the disk failed while it was written";
    return r;
}

int fat_zero(struct fat_volume *v, uint32_t sector, uint32_t count)
{
    static const uint8_t zeros[FAT_ZEROS * FAT_SECTOR];
    while (count > 0) {
        uint32_t n = count < FAT_ZEROS ? count : FAT_ZEROS;
        int r = fat_write(v, sector, n, zeros);
        if (r != 0)
            return r;
        sector += n;
        count -= n;
    }
    return 0;
}

int fat_flush(struct fat_volume *v)
{
    return block_flush(v->dev) ? VFS_ERR_IO : 0;
}

int fat_flush_entry(struct fat_volume *v)
{
    int r = fat_flush(v);
    if (r != 0 && !v->read_only)
        v->read_only = "the disk failed while it was written";
    return r;
}

int fat_damaged(struct fat_volume *v, const char *why)
{
    if (!v->read_only)
        v->read_only = why;
    return VFS_ERR_DAMAGED;
}

/* ---------- the FSInfo sector ---------- */

/* It holds the number of free clusters and where to look for one. The count would be wrong
 * between two sectors of nearly every change. So the first change of a session sets it to
 * "unknown", which every system understands, and fat_sync puts the number back. */
static int write_info(struct fat_volume *v, uint32_t free)
{
    uint8_t *p;
    int r = fat_sector(v, v->info, &p);
    if (r != 0)
        return r;
    fat_put32(p + 488, free);
    fat_put32(p + 492, v->next_free);
    return fat_write_meta(v, v->info, p);
}

/* Makes the second FAT the same as the first. They differ by one sector if the last session
 * ended between the two. */
static int repair_copy(struct fat_volume *v)
{
    for (uint32_t i = 0; v->copies == 2 && i < v->fat_sectors; i++) {
        uint8_t *p, *copy;
        int r = fat_sector(v, v->fat + i, &p);
        if (r == 0)
            r = fat_sector(v, v->fat + v->fat_sectors + i, &copy);
        if (r == 0 && memcmp(p, copy, FAT_SECTOR) != 0)
            r = fat_write_meta(v, v->fat + v->fat_sectors + i, p);
        if (r != 0)
            return r;
    }
    return 0;
}

int fat_begin(struct fat_volume *v)
{
    if (v->read_only)
        return VFS_ERR_READ_ONLY;
    if (v->copy_unsure) {
        int r = repair_copy(v);
        if (r != 0)
            return r;
        v->copy_unsure = 0;
    }
    if (v->changing)
        return 0;
    int r = write_info(v, FAT_FREE_UNKNOWN);
    if (r == 0)
        r = fat_flush(v);                       /* no change may get there before it */
    v->changing = r == 0;
    return r;
}

int fat_sync(struct fat_volume *v)
{
    int r = fat_flush(v);                       /* the count must not get there first */
    if (r != 0 || !v->changing || v->read_only)
        return r;
    r = fat_count_free(v);
    if (r == 0)
        r = write_info(v, v->free);
    if (r != 0)
        return r;
    v->changing = 0;
    return fat_flush(v);
}

/* ---------- the FAT ---------- */

/* One 32-bit entry for each cluster: 0 if it is free, else the number of the next one in its
 * chain or a mark for the end. The top 4 bits are not ours and stay as they are. */
#define ENTRIES     (FAT_SECTOR / 4)
#define ENTRY_MASK  0x0FFFFFFFu
#define CHAIN_END   0x0FFFFFF8u                 /* or higher */
#define NEW_END     0x0FFFFFFFu

int fat_is_cluster(const struct fat_volume *v, uint32_t cluster)
{
    return cluster >= FAT_FIRST_CLUSTER && cluster <= v->last_cluster;
}

uint32_t fat_cluster_sector(const struct fat_volume *v, uint32_t cluster)
{
    return v->data + (cluster - FAT_FIRST_CLUSTER) * v->cluster_sectors;
}

static uint32_t get_entry(const uint8_t *p, uint32_t cluster)
{
    return fat_get32(p + cluster % ENTRIES * 4) & ENTRY_MASK;
}

static void set_entry(uint8_t *p, uint32_t cluster, uint32_t value)
{
    uint8_t *entry = p + cluster % ENTRIES * 4;
    fat_put32(entry, (fat_get32(entry) & ~ENTRY_MASK) | value);
}

/* Numbers of clusters are checked where they are read from the disk. But the sector of the FAT
 * for one that is too high would be in somebody's file, so every function here that is given a
 * number checks it once more. */
static int check_cluster(struct fat_volume *v, uint32_t cluster)
{
    return fat_is_cluster(v, cluster) ? 0 : fat_damaged(v, "a cluster is not in the volume");
}

/* The FAT is only read and written through these two. *p is the sector with the entry of
 * cluster, in the cache. */
static int read_entries(struct fat_volume *v, uint32_t cluster, uint8_t **p)
{
    int r = check_cluster(v, cluster);
    return r ? r : fat_sector(v, v->fat + cluster / ENTRIES, p);
}

/* p is the cached sector with the entry of cluster. Readers go by the first FAT, so between
 * the two writes the volume is already in its new state. */
static int write_entries(struct fat_volume *v, uint32_t cluster, const uint8_t *p)
{
    uint32_t sector = v->fat + cluster / ENTRIES;
    int r = check_cluster(v, cluster);
    if (r == 0)
        r = fat_write_meta(v, sector, p);
    if (r == 0 && v->copies == 2)
        r = fat_write_meta(v, sector + v->fat_sectors, p);
    return r;
}

int fat_next(struct fat_volume *v, uint32_t cluster, uint32_t *next)
{
    uint8_t *p;
    int r = read_entries(v, cluster, &p);
    if (r != 0)
        return r;
    uint32_t value = get_entry(p, cluster);
    if (value >= CHAIN_END) {
        *next = 0;
        return 0;
    }
    if (!fat_is_cluster(v, value))
        return fat_damaged(v, "a chain of clusters is broken");
    *next = value;
    return 0;
}

int fat_is_free(struct fat_volume *v, uint32_t cluster, int *free)
{
    uint8_t *p;
    int r = read_entries(v, cluster, &p);
    if (r == 0)
        *free = get_entry(p, cluster) == 0;
    return r;
}

int fat_count_free(struct fat_volume *v)
{
    if (v->free != FAT_FREE_UNKNOWN)
        return 0;
    uint32_t free = 0;
    uint8_t *p = NULL;
    for (uint32_t c = FAT_FIRST_CLUSTER; c <= v->last_cluster; c++) {
        if (!p || c % ENTRIES == 0) {
            int r = read_entries(v, c, &p);
            if (r != 0)
                return r;
        }
        free += get_entry(p, c) == 0;
    }
    v->free = free;
    return 0;
}

/* The first free cluster from from to to, or 0. */
static int find_free(struct fat_volume *v, uint32_t from, uint32_t to, uint32_t *found)
{
    uint8_t *p = NULL;
    *found = 0;
    for (uint32_t c = from; c <= to; c++) {
        if (!p || c % ENTRIES == 0) {
            int r = read_entries(v, c, &p);
            if (r != 0)
                return r;
        }
        if (get_entry(p, c) == 0) {
            *found = c;
            return 0;
        }
    }
    return 0;
}

/* How many clusters from first on are free, want at most. first is. */
static int count_run(struct fat_volume *v, uint32_t first, uint32_t want, uint32_t *count)
{
    uint8_t *p = NULL;
    uint32_t n = 1;
    for (; n < want && first + n <= v->last_cluster; n++) {
        if (!p || (first + n) % ENTRIES == 0) {
            int r = read_entries(v, first + n, &p);
            if (r != 0)
                return r;
        }
        if (get_entry(p, first + n) != 0)
            break;
    }
    *count = n;
    return 0;
}

int fat_extend(struct fat_volume *v, uint32_t last, uint32_t want, uint32_t *first,
               uint32_t *count)
{
    int r = last ? check_cluster(v, last) : 0;
    if (r == 0)
        r = find_free(v, v->next_free, v->last_cluster, first);
    if (r == 0 && !*first)
        r = find_free(v, FAT_FIRST_CLUSTER, v->next_free - 1, first);
    if (r == 0 && !*first)
        r = VFS_ERR_NO_SPACE;
    if (r == 0)
        r = count_run(v, *first, want, count);
    if (r != 0)
        return r;

    /* From the end of the run to its start. If this stops halfway, the clusters are lost, but
     * what is there does not lead to free ones, which a file could get. */
    uint32_t end = *first + *count - 1, top = end / ENTRIES, bottom = *first / ENTRIES;
    uint32_t free = v->free;
    int along = last && top == bottom && last / ENTRIES == top;
    v->free = FAT_FREE_UNKNOWN;                 /* it is, if this stops halfway */
    for (uint32_t s = top + 1; s-- > bottom;) {
        uint32_t from = s == bottom ? *first : s * ENTRIES;
        uint32_t to = s == top ? end : s * ENTRIES + ENTRIES - 1;
        uint8_t *p;
        r = read_entries(v, from, &p);
        if (r != 0)
            return r;
        for (uint32_t c = from; c <= to; c++)
            set_entry(p, c, c == end ? NEW_END : c + 1);
        if (along)
            set_entry(p, last, *first);
        r = write_entries(v, from, p);
        if (r != 0)
            return r;
    }
    v->free = free == FAT_FREE_UNKNOWN ? free : free - *count;
    v->next_free = end < v->last_cluster ? end + 1 : FAT_FIRST_CLUSTER;
    return along;
}

int fat_link(struct fat_volume *v, uint32_t last, uint32_t first)
{
    uint8_t *p;
    int r = first == NEW_END ? 0 : check_cluster(v, first);
    if (r == 0)
        r = read_entries(v, last, &p);
    if (r != 0)
        return r;
    set_entry(p, last, first);
    return write_entries(v, last, p);
}

int fat_cut(struct fat_volume *v, uint32_t last, uint32_t first)
{
    uint8_t *p;
    int r = check_cluster(v, first);
    if (r == 0 && last)
        r = check_cluster(v, last);
    if (r != 0)
        return r;
    /* First the rest of the chain gets its end, along with what is in the same sector. Once the
     * disk has that, the clusters belong to nobody, and it does not matter where the freeing
     * stops. */
    uint32_t rest = last;
    if (last && last / ENTRIES != first / ENTRIES) {
        r = fat_link(v, last, NEW_END);
        if (r != 0)
            return r;
        last = 0;
    }
    for (uint32_t c = first; c;) {
        uint32_t s = c / ENTRIES, from = c, next;
        if (rest && !last) {
            r = fat_flush(v);
            /* Then no more may come free. They stay in the chain, or they would be lost. */
            if (r != 0) {
                fat_link(v, rest, c);
                return r;
            }
            rest = 0;
        }
        r = read_entries(v, c, &p);
        if (r != 0)
            return r;
        if (last)
            set_entry(p, last, NEW_END);
        last = 0;
        uint32_t count = 0;
        do {
            next = get_entry(p, c);
            set_entry(p, c, 0);
            count++;
            c = fat_is_cluster(v, next) ? next : 0;
        } while (c && c / ENTRIES == s);
        r = write_entries(v, from, p);
        if (r != 0) {
            v->free = FAT_FREE_UNKNOWN;
            return r;
        }
        if (v->free != FAT_FREE_UNKNOWN)
            v->free += count;
        /* A chain that leads back into itself ends here too, at the entry freed before. Then
         * that one was counted twice. */
        if (!c && next < CHAIN_END) {
            v->free = FAT_FREE_UNKNOWN;
            return fat_damaged(v, "a chain of clusters is broken");
        }
    }
    return 0;
}
