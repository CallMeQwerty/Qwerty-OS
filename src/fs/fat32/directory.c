#include "fs/fat32/directory.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

#define MAX_SLOTS  65536u                       /* the largest directory that FAT allows */
#define LONG_FIRST 0x40                         /* set in the first slot of a long name */
#define LONG_UNITS 13u                          /* in one slot */
#define LONG_SLOTS 20u

/* Where a slot has its 13 units of a long name. */
static const uint8_t unit_at[LONG_UNITS] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };

uint32_t fat_entry_first(const uint8_t *raw)
{
    return fat_get16(raw + ENTRY_FIRST_HIGH) << 16 | fat_get16(raw + ENTRY_FIRST_LOW);
}

void fat_set_entry_first(uint8_t *raw, uint32_t first)
{
    fat_put16(raw + ENTRY_FIRST_HIGH, first >> 16);
    fat_put16(raw + ENTRY_FIRST_LOW, first);
}

int fat_is_dot_entry(const uint8_t *raw)
{
    return memcmp(raw, ".          ", FAT_SHORT_SIZE) == 0 ||
           memcmp(raw, "..         ", FAT_SHORT_SIZE) == 0;
}

/* ---------- chains ---------- */

int fat_cluster_at(struct fat_volume *v, struct fat_node *n, uint32_t index, uint32_t *cluster)
{
    int from_seen = n->seen && n->seen_index <= index;
    uint32_t c = from_seen ? n->seen : n->first;
    if (!fat_is_cluster(v, c))
        return fat_damaged(v, "a file starts at an impossible cluster");
    for (uint32_t i = from_seen ? n->seen_index : 0; i < index; i++) {
        uint32_t next;
        int r = fat_next(v, c, &next);
        if (r != 0)
            return r;
        if (!next)
            return fat_damaged(v, "a file is longer than its chain of clusters");
        c = next;
    }
    n->seen = c;
    n->seen_index = index;
    *cluster = c;
    return 0;
}

int fat_find_end(struct fat_volume *v, struct fat_node *n)
{
    if (n->last)
        return 0;
    n->clusters = 0;
    if (!n->first && n->v.type == VFS_FILE)
        return 0;
    uint32_t index = n->seen ? n->seen_index : 0, c, next;
    int r = fat_cluster_at(v, n, index, &c);
    for (; r == 0; c = next, index++) {
        r = fat_next(v, c, &next);
        if (r != 0 || !next)
            break;
        if (index == v->last_cluster)           /* more than there are */
            return fat_damaged(v, "a chain of clusters goes in circles");
    }
    if (r != 0)
        return r;
    n->clusters = index + 1;
    n->last = c;
    return 0;
}

/* ---------- slots ---------- */

static uint32_t slots_in(const struct fat_volume *v, uint32_t clusters)
{
    return clusters * (v->cluster_size / FAT_SLOT);
}

int fat_slot_sector(struct fat_volume *v, struct fat_node *dir, uint32_t slot, uint32_t *sector)
{
    uint32_t cluster, per_cluster = slots_in(v, 1);
    int r = fat_cluster_at(v, dir, slot / per_cluster, &cluster);
    if (r == 0)
        *sector = fat_cluster_sector(v, cluster) + slot % per_cluster / FAT_SECTOR_SLOTS;
    return r;
}

/* The bytes of a slot, in the cache. */
static int get_slot(struct fat_volume *v, struct fat_node *dir, uint32_t slot, uint8_t **raw)
{
    uint32_t sector;
    int r = fat_slot_sector(v, dir, slot, &sector);
    if (r == 0)
        r = fat_sector(v, sector, raw);
    if (r == 0)
        *raw += slot % FAT_SECTOR_SLOTS * FAT_SLOT;
    return r;
}

static int is_long(const uint8_t *raw)
{
    return raw[0] != SLOT_DELETED && raw[0] != 0 &&
           (raw[ENTRY_ATTRIBUTES] & ATTR_LONG_MASK) == ATTR_LONG;
}

/* A long name while its slots go by, the last 13 units first. */
struct long_name {
    uint32_t expected;                          /* the number of the slot that must come next; 0
                                                 * after the last one */
    uint32_t slots;                             /* so far; 0 if there is no name */
    uint8_t checksum;
};

/* Adds a slot of a long name to e->name. One that does not fit ends the name. */
static void add_long_slot(struct long_name *l, const uint8_t *raw, struct fat_entry *e)
{
    uint32_t number = raw[0] & ~LONG_FIRST;
    if (raw[0] & LONG_FIRST) {
        l->expected = number;
        l->checksum = raw[13];
        l->slots = 0;
    }
    if (number == 0 || number > LONG_SLOTS || number != l->expected || raw[13] != l->checksum) {
        l->expected = 0;
        l->slots = 0;
        return;
    }
    if (l->slots == 0)
        e->len = 0;
    for (uint32_t i = LONG_UNITS; i-- > 0;) {
        uint32_t at = (number - 1) * LONG_UNITS + i, unit = fat_get16(raw + unit_at[i]);
        if (at < FAT_NAME_MAX)
            e->name[at] = (uint16_t)unit;
        /* The name ends before the first 0, or with the last unit of the first slot. */
        if (raw[0] & LONG_FIRST) {
            if (unit == 0)
                e->len = at;
            else if (i == LONG_UNITS - 1)
                e->len = at + 1;
        }
    }
    l->slots++;
    l->expected--;
}

/* Does the long name belong to the short one after it? */
static int is_name_of(const struct long_name *l, const struct fat_entry *e)
{
    return l->slots && l->expected == 0 && l->checksum == fat_short_checksum(e->raw) &&
           e->len <= FAT_NAME_MAX && (e->len + LONG_UNITS - 1) / LONG_UNITS == l->slots;
}

int fat_scan(struct fat_volume *v, struct fat_node *dir, uint32_t *slot, struct fat_entry *e)
{
    struct long_name l = { 0, 0, 0 };
    uint32_t sector = 0, end;
    uint8_t *p = NULL;
    int r = fat_find_end(v, dir);
    if (r != 0)
        return r;
    end = slots_in(v, dir->clusters);
    if (end > MAX_SLOTS)
        return fat_damaged(v, "a directory is too large");
    for (; *slot < end; (*slot)++) {
        if (!p || *slot % FAT_SECTOR_SLOTS == 0) {
            r = fat_slot_sector(v, dir, *slot, &sector);
            if (r == 0)
                r = fat_sector(v, sector, &p);
            if (r != 0)
                return r;
        }
        const uint8_t *raw = p + *slot % FAT_SECTOR_SLOTS * FAT_SLOT;
        if (raw[0] == 0)
            return 0;
        if (raw[0] == SLOT_DELETED) {
            l.slots = 0;
            l.expected = 0;
        } else if (is_long(raw)) {
            add_long_slot(&l, raw, e);
        } else {
            memcpy(e->raw, raw, FAT_SLOT);
            e->slot = *slot;
            e->sector = sector;
            e->long_slots = is_name_of(&l, e) ? l.slots : 0;
            if (!e->long_slots)
                e->len = 0;
            (*slot)++;
            return 1;
        }
    }
    return 0;
}

/* ---------- names for new entries ---------- */

/* Finds a number for the short name base that no entry of dir has yet, and puts it in. There
 * can be 32768 files whose names start in the same way, so each pass looks for a free one among
 * the next 1024 numbers. */
#define NUMBERS 1024u

static int number_short(struct fat_volume *v, struct fat_node *dir, const struct fat_node *own,
                        struct fat_entry *e, uint8_t *name)
{
    uint8_t base[FAT_SHORT_SIZE], taken[NUMBERS / 8];
    memcpy(base, name, FAT_SHORT_SIZE);
    for (uint32_t from = 1;; from += NUMBERS) {
        uint32_t slot = 0;
        int r;
        memset(taken, 0, sizeof(taken));
        while ((r = fat_scan(v, dir, &slot, e)) == 1) {
            uint32_t number = fat_short_number(base, e->raw);
            if (number >= from && number - from < NUMBERS && !(own && own->sector == e->sector &&
                                                               own->slot == e->slot))
                taken[(number - from) / 8] |= (uint8_t)(1u << (number - from) % 8);
        }
        if (r != 0)
            return r;
        for (uint32_t i = 0; i < NUMBERS; i++) {
            if (!(taken[i / 8] & 1u << i % 8)) {
                fat_number_short(base, from + i, name);
                return 0;
            }
        }
    }
}

int fat_name_entry(struct fat_volume *v, struct fat_node *dir, const struct vfs_name *name,
                   const struct fat_node *own, uint16_t *units, struct fat_new_entry *entry)
{
    int len = fat_to_utf16(name->text, name->len, units), r;
    if (len < 0 || fat_check_name(units, (uint32_t)len) != 0)
        return VFS_ERR_NAME;
    memset(entry->raw, 0, FAT_SLOT);
    int kind = fat_make_short(units, (uint32_t)len, entry->raw);
    entry->name = units;
    entry->len = kind == 1 ? 0 : (uint32_t)len;

    struct fat_entry e;
    uint32_t slot = 0;
    int taken = kind < 0;
    while (!taken && (r = fat_scan(v, dir, &slot, &e)) != 0) {
        if (r < 0)
            return r;
        taken = memcmp(e.raw, entry->raw, FAT_SHORT_SIZE) == 0 &&
                !(own && own->sector == e.sector && own->slot == e.slot);
    }
    if (taken) {
        entry->len = (uint32_t)len;
        r = number_short(v, dir, own, &e, entry->raw);
        if (r != 0)
            return r;
    }
    entry->slots = 1 + (entry->len + LONG_UNITS - 1) / LONG_UNITS;
    return 0;
}

/* ---------- finding room ---------- */

int fat_find_slots(struct fat_volume *v, struct fat_node *dir, uint32_t slots, uint32_t *slot,
                   uint32_t *grow)
{
    struct fat_entry e;
    uint32_t at = 0, from = 0;                  /* from: the start of a row of free slots */
    int r;
    *grow = 0;
    /* What is between two entries is free: deleted slots, and parts of long names without a
     * short one, which a session that was cut off may have left. */
    while ((r = fat_scan(v, dir, &at, &e)) == 1) {
        if (e.slot - e.long_slots - from >= slots) {
            *slot = from;
            return 0;
        }
        from = e.slot + 1;
    }
    if (r != 0)
        return r;
    uint32_t end = slots_in(v, dir->clusters), per_cluster = slots_in(v, 1);
    *slot = from;
    if (from + slots > MAX_SLOTS)
        return VFS_ERR_NO_SPACE;
    if (from + slots > end)
        *grow = (from + slots - end + per_cluster - 1) / per_cluster;
    return 0;
}

/* Takes the first place in the free slots from from to to (not included) that puts the last
 * slot of an entry into the sector that starts with slot sector_start. It must begin at most at
 * slot end, or there would be a gap that reads as the end of the directory. */
static int place_in_sector(struct fat_volume *v, struct fat_node *dir, uint32_t from, uint32_t to,
                           uint32_t sector_start, uint32_t end, uint32_t slots, uint32_t *slot)
{
    uint32_t last = from + slots - 1 > sector_start ? from + slots - 1 : sector_start;
    for (; last < to && last < sector_start + FAT_SECTOR_SLOTS && last + 1 - slots <= end; last++) {
        uint32_t start = last + 1 - slots;
        /* A left-over part of a long name right before could be taken for this one's. */
        if (start > from) {
            uint8_t *raw;
            int r = get_slot(v, dir, start - 1, &raw);
            if (r != 0)
                return r;
            if (is_long(raw))
                continue;
        }
        *slot = start;
        return 1;
    }
    return 0;
}

int fat_find_slots_beside(struct fat_volume *v, struct fat_node *dir, const struct fat_node *own,
                          uint32_t slots, uint32_t *slot)
{
    struct fat_entry e;
    uint32_t at = 0, from = 0, sector_start = own->slot / FAT_SECTOR_SLOTS * FAT_SECTOR_SLOTS;
    int r;
    while ((r = fat_scan(v, dir, &at, &e)) == 1) {
        uint32_t used = e.slot - e.long_slots;
        if (e.slot == own->slot && used >= sector_start)
            continue;                           /* all of its slots are free */
        r = place_in_sector(v, dir, from, used, sector_start, used, slots, slot);
        if (r != 0)
            return r;
        from = e.slot == own->slot ? sector_start : e.slot + 1;
    }
    if (r != 0)
        return r;
    return place_in_sector(v, dir, from, slots_in(v, dir->clusters), sector_start, at, slots,
                           slot);
}

int fat_grow_directory(struct fat_volume *v, struct fat_node *dir, uint32_t clusters)
{
    int r = fat_find_end(v, dir);
    while (r == 0 && clusters > 0) {
        uint32_t first, count;
        r = fat_extend(v, 0, clusters, &first, &count);
        if (r != 0)
            break;
        r = fat_zero(v, fat_cluster_sector(v, first), count * v->cluster_sectors);
        if (r == 0)
            r = fat_flush(v);                   /* what was in there must not become entries */
        if (r == 0)
            r = fat_link(v, dir->last, first);
        if (r != 0) {
            if (!v->read_only)
                fat_cut(v, 0, first);           /* nothing leads there */
            break;
        }
        dir->last = first + count - 1;
        dir->clusters += count;
        clusters -= count;
    }
    return r;
}

/* ---------- writing entries ---------- */

/* Fills in slot number i of the entry. */
static void make_slot(const struct fat_new_entry *entry, uint32_t i, uint8_t *raw)
{
    uint32_t number = entry->slots - 1 - i;     /* counts down to 1 for the long name */
    if (number == 0) {
        memcpy(raw, entry->raw, FAT_SLOT);
        return;
    }
    memset(raw, 0, FAT_SLOT);
    raw[0] = (uint8_t)(number | (i == 0 ? LONG_FIRST : 0));
    raw[ENTRY_ATTRIBUTES] = ATTR_LONG;
    raw[13] = fat_short_checksum(entry->raw);
    for (uint32_t k = 0; k < LONG_UNITS; k++) {
        uint32_t at = (number - 1) * LONG_UNITS + k;
        fat_put16(raw + unit_at[k], at < entry->len ? entry->name[at] : at == entry->len ? 0
                                                                                         : 0xFFFF);
    }
}

/* Marks the slots of n that are in the same sector as its short name, which is at p. */
static void delete_slots(const struct fat_node *n, uint8_t *p)
{
    uint32_t last = n->slot % FAT_SECTOR_SLOTS;
    uint32_t count = n->long_slots < last ? n->long_slots : last;
    for (uint32_t i = last - count; i <= last; i++)
        p[i * FAT_SLOT] = SLOT_DELETED;
}

int fat_clear_behind_end(struct fat_volume *v, struct fat_node *dir, uint32_t slot, uint32_t slots)
{
    int r = fat_find_end(v, dir), ends = 0, wrote = 0;
    uint32_t all = r == 0 ? slots_in(v, dir->clusters) : 0;
    for (uint32_t at = slot; r == 0 && at <= slot + slots && at < all; at++) {
        uint8_t *raw;
        r = get_slot(v, dir, at, &raw);
        if (r != 0)
            return r;
        if (ends && raw[0] != 0) {
            uint32_t sector;
            r = fat_slot_sector(v, dir, at, &sector);
            if (r != 0)
                return r;
            raw[0] = 0;
            r = fat_write_meta(v, sector, raw - at % FAT_SECTOR_SLOTS * FAT_SLOT);
            wrote = 1;
        }
        ends |= at < slot + slots && raw[0] == 0;
    }
    return r ? r : wrote;
}

int fat_write_entry(struct fat_volume *v, struct fat_node *dir, uint32_t slot,
                    const struct fat_new_entry *entry, const struct fat_node *beside,
                    uint32_t *sector)
{
    int r = fat_clear_behind_end(v, dir, slot, entry->slots);
    if (r == 1)
        r = fat_flush(v);
    for (uint32_t i = 0; r == 0 && i < entry->slots;) {
        uint8_t *p, *raw;
        /* The short name comes last. Without the sector before it, it could stand behind the end
         * of the directory, where nobody sees it, or stay without its long name. */
        if (i > 0)
            r = fat_flush(v);
        if (r == 0)
            r = fat_slot_sector(v, dir, slot + i, sector);
        if (r == 0)
            r = fat_sector(v, *sector, &p);
        if (r != 0)
            return r;
        uint32_t left = FAT_SECTOR_SLOTS - (slot + i) % FAT_SECTOR_SLOTS;
        if (beside && entry->slots - i <= left)
            delete_slots(beside, p);
        do {
            raw = p + (slot + i) % FAT_SECTOR_SLOTS * FAT_SLOT;
            make_slot(entry, i++, raw);
        } while (i < entry->slots && --left > 0);
        r = fat_write_meta(v, *sector, p);
    }
    return r;
}

int fat_delete_entry(struct fat_volume *v, const struct fat_node *n)
{
    uint8_t *p;
    int r = fat_sector(v, n->sector, &p);
    if (r != 0)
        return r;
    delete_slots(n, p);
    return fat_write_meta(v, n->sector, p);
}

int fat_delete_rest(struct fat_volume *v, struct fat_node *dir, const struct fat_node *n)
{
    uint32_t end = n->slot / FAT_SECTOR_SLOTS * FAT_SECTOR_SLOTS, at = n->slot - n->long_slots;
    while (at < end) {
        uint32_t sector;
        uint8_t *p;
        int r = fat_slot_sector(v, dir, at, &sector);
        if (r == 0)
            r = fat_sector(v, sector, &p);
        if (r != 0)
            return r;
        do
            p[at % FAT_SECTOR_SLOTS * FAT_SLOT] = SLOT_DELETED;
        while (++at < end && at % FAT_SECTOR_SLOTS != 0);
        r = fat_write_meta(v, sector, p);
        if (r != 0)
            return r;
    }
    return 0;
}
