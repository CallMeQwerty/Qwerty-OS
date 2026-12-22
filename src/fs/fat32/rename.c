#include "fs/fat32/rename.h"
#include "fs/fat32/file.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* If the old and the new entry of a file are in the same sector, one write moves it. If they are
 * not, the new one is written first. For a moment the file then has two names, but it is never
 * without one, whoever uses the disk next. Two names must not stay, though: whichever is removed
 * first frees the clusters of the other.
 *
 * So the rename is written down before, in the last of the sectors that the volume keeps free
 * before its FATs. If the session ends in between, the next mount finds both names there and
 * takes the old one away. */

#define RECORD_MAGIC     "QWERTY RENAME\n\0"    /* 16 bytes with the NUL at the end */
/* Where the short names are: a sector, counted from the start of the volume, and a slot in it. */
#define RECORD_OLD       16
#define RECORD_NEW       24
#define RECORD_OLD_LONG  32                     /* slots of the old long name in that sector */
#define RECORD_ABOVE     36                     /* 1 if a directory gets another parent */
#define RECORD_PARENT    40                     /* what its ".." then leads to */
#define RECORD_ENTRY     64                     /* the old slot as it was */
#define RECORD_SUM       508

static uint8_t record[FAT_SECTOR];

static uint32_t checksum(void)
{
    uint32_t sum = 0;
    for (uint32_t i = 0; i < RECORD_SUM; i++)
        sum = (sum >> 1 | sum << 31) + record[i];
    return sum;
}

static int clear_record(struct fat_volume *v)
{
    static const uint8_t zeros[FAT_SECTOR];
    return fat_write_meta(v, v->record, zeros);
}

/* ---------- entries ---------- */

static uint8_t *slot_in(uint8_t *sector, uint32_t slot)
{
    return sector + slot % FAT_SECTOR_SLOTS * FAT_SLOT;
}

/* What an entry has behind its name, apart from the attributes. */
#define REST      (ENTRY_CASE + 1)
#define REST_SIZE (FAT_SLOT - REST)

/* Gives raw, a slot with a name, everything else that the entry was has. */
static void take_over(uint8_t *raw, const uint8_t *was)
{
    raw[ENTRY_ATTRIBUTES] = was[ENTRY_ATTRIBUTES];
    memcpy(raw + REST, was + REST, REST_SIZE);
}

/* ---------- the steps ---------- */

/* Writes down that n, whose slot is was, gets a new entry in another sector that is there already.
 * new_parent is NULL if ".." stays as it is. */
static int write_record(struct fat_volume *v, const struct fat_node *n, const uint8_t *was,
                        uint32_t sector, uint32_t slot, const struct fat_node *new_parent)
{
    uint32_t last = n->slot % FAT_SECTOR_SLOTS;
    memset(record, 0, FAT_SECTOR);
    memcpy(record, RECORD_MAGIC, 16);
    fat_put32(record + RECORD_OLD, n->sector - v->start);
    fat_put32(record + RECORD_OLD + 4, last);
    fat_put32(record + RECORD_NEW, sector - v->start);
    fat_put32(record + RECORD_NEW + 4, slot % FAT_SECTOR_SLOTS);
    fat_put32(record + RECORD_OLD_LONG, n->long_slots < last ? n->long_slots : last);
    if (new_parent) {
        fat_put32(record + RECORD_ABOVE, 1);
        fat_put32(record + RECORD_PARENT, new_parent == &v->root ? 0 : new_parent->first);
    }
    memcpy(record + RECORD_ENTRY, was, FAT_SLOT);
    fat_put32(record + RECORD_SUM, checksum());
    int r = fat_flush(v);                       /* no old name may be at the new place after it */
    if (r == 0)
        r = fat_write_meta(v, v->record, record);
    return r ? r : fat_flush(v);
}

/* What the record says is left to do once the new entry is there. Each step can be repeated. */
static int remove_old_name(struct fat_volume *v)
{
    uint32_t last = fat_get32(record + RECORD_OLD + 4);
    uint32_t old = v->start + fat_get32(record + RECORD_OLD);
    uint8_t *p;
    int r = 0;
    if (fat_get32(record + RECORD_ABOVE)) {
        uint32_t above = fat_cluster_sector(v, fat_entry_first(record + RECORD_ENTRY));
        r = fat_flush(v);                       /* ".." must not lead there before the new entry */
        if (r == 0)
            r = fat_sector(v, above, &p);
        /* On a damaged disk a file can be where ".." should be. */
        if (r == 0 && fat_is_dot_entry(p + FAT_SLOT)) {
            fat_set_entry_first(p + FAT_SLOT, fat_get32(record + RECORD_PARENT));
            r = fat_write_meta(v, above, p);
        }
    }
    if (r == 0)
        r = fat_flush(v);                       /* the old entry must not go before this */
    if (r == 0)
        r = fat_sector(v, old, &p);
    if (r == 0) {
        p[last * FAT_SLOT] = SLOT_DELETED;
        for (uint32_t i = last - fat_get32(record + RECORD_OLD_LONG); i < last; i++)
            if ((p[i * FAT_SLOT + ENTRY_ATTRIBUTES] & ATTR_LONG_MASK) == ATTR_LONG)
                p[i * FAT_SLOT] = SLOT_DELETED;
        r = fat_write_meta(v, old, p);
    }
    return r ? r : fat_flush(v);                /* it must be gone before the record is */
}

/* If the disk failed between the steps, nothing else may be written until the next mount. */
static int check_step(struct fat_volume *v, int r)
{
    if (r != 0 && !v->read_only)
        v->read_only = "the disk failed in the middle of a rename";
    return r;
}

/* Ends a rename. r says whether the new entry has been written. If the steps stop halfway, the
 * record has to stay as it is. */
static int finish(struct fat_volume *v, int r)
{
    if (r == 0)
        r = remove_old_name(v);
    if (r == 0)
        r = clear_record(v);
    return check_step(v, r);
}

/* ---------- renaming ---------- */

/* Puts n where replaced is. One write turns the entry of the one file into that of the other. */
static int replace(struct fat_volume *v, struct fat_node *n, const uint8_t *was,
                   struct fat_node *replaced)
{
    uint8_t *p;
    int beside = replaced->sector == n->sector;
    int r = fat_check_chain(v, replaced);       /* it is freed later */
    if (r != 0)
        return r;
    if (!beside)
        r = write_record(v, n, was, replaced->sector, replaced->slot, NULL);
    if (r == 0)
        r = fat_sector(v, replaced->sector, &p);
    if (r == 0) {
        take_over(slot_in(p, replaced->slot), was);
        r = beside ? fat_delete_entry(v, n)     /* writes the sector */
                   : fat_write_meta(v, replaced->sector, p);
    }
    if (!beside)
        r = finish(v, r);
    if (r != 0)
        return r;
    n->sector = replaced->sector;
    n->slot = replaced->slot;
    n->long_slots = replaced->long_slots;
    replaced->sector = 0;
    return 0;
}

/* Gives n a new entry in to. */
static int give_entry(struct fat_volume *v, struct fat_node *n, const uint8_t *was,
                      struct fat_node *from, struct fat_node *to, const struct vfs_name *name)
{
    uint16_t units[FAT_NAME_MAX];
    struct fat_new_entry entry;
    uint32_t slot, last, sector, grow = 0;
    int beside = 0;
    int r = fat_name_entry(v, to, name, from == to ? n : NULL, units, &entry);
    if (r != 0)
        return r;
    take_over(entry.raw, was);
    if (from == to)
        beside = r = fat_find_slots_beside(v, to, n, entry.slots, &slot);
    if (r == 0)
        r = fat_find_slots(v, to, entry.slots, &slot, &grow);
    if (r >= 0 && grow > 0) {
        r = fat_count_free(v);
        if (r == 0)
            r = grow > v->free ? VFS_ERR_NO_SPACE : fat_grow_directory(v, to, grow);
    }
    if (r < 0)
        return r;
    last = slot + entry.slots - 1;
    if (beside) {
        r = fat_write_entry(v, to, slot, &entry, n, &sector);
    } else {
        /* Behind the end of the directory there can be an old name of this very file. The next
         * mount must not take that for the new one. */
        r = fat_clear_behind_end(v, to, slot, entry.slots);
        if (r >= 0)
            r = fat_slot_sector(v, to, last, &sector);
        if (r == 0)
            r = write_record(v, n, was, sector, last,
                             from != to && n->v.type == VFS_DIR ? to : NULL);
        if (r == 0)
            r = fat_write_entry(v, to, slot, &entry, NULL, &sector);
        r = finish(v, r);
    }
    if (r != 0)
        return r;
    n->sector = sector;
    n->slot = last;
    n->long_slots = entry.slots - 1;
    return 0;
}

int fat_rename(struct fat_volume *v, struct fat_node *n, struct fat_node *from, struct fat_node *to,
               const struct vfs_name *name, struct fat_node *replaced)
{
    uint8_t *p, was[FAT_SLOT];
    struct fat_node old = *n;                   /* for its slots */
    if (replaced && (replaced->attributes & ATTR_READ_ONLY))
        return VFS_ERR_READ_ONLY;
    int r = fat_begin(v);
    if (r == 0)
        r = fat_flush(v);                       /* its contents must be there before the name */
    if (r == 0)
        r = fat_sector(v, n->sector, &p);
    if (r != 0)
        return r;
    memcpy(was, slot_in(p, n->slot), FAT_SLOT);
    r = replaced ? replace(v, n, was, replaced) : give_entry(v, n, was, from, to, name);
    /* One write has moved it within a sector. The rest of its old name must not go before that,
     * nor the clusters of a replaced file come free. With a record, finish has seen to it. */
    if (r == 0 && n->sector == old.sector)
        r = check_step(v, fat_flush(v));
    /* The file has moved. If this fails, parts of its old name stay behind, which nobody sees. */
    if (r == 0)
        fat_delete_rest(v, from, &old);
    return r;
}

/* ---------- after a session that was cut off ---------- */

/* Is the name of a file or directory that starts with the cluster first at the place that the
 * record has at at? Then *p is its slot, in the cache. */
static int find_name(struct fat_volume *v, uint32_t at, uint32_t first, uint8_t **p)
{
    uint32_t sector = fat_get32(record + at), slot = fat_get32(record + at + 4);
    if (sector < v->data - v->start || sector >= v->sectors || slot >= FAT_SECTOR_SLOTS ||
        fat_sector(v, v->start + sector, p) != 0)
        return 0;
    *p += slot * FAT_SLOT;
    return **p != 0 && **p != SLOT_DELETED && !((*p)[ENTRY_ATTRIBUTES] & ATTR_VOLUME) &&
           !fat_is_dot_entry(*p) && fat_entry_first(*p) == first;
}

/* Writes the sector with the slot p, which is at the place that the record has at at. */
static int write_slot(struct fat_volume *v, uint32_t at, const uint8_t *p)
{
    return fat_write_meta(v, v->start + fat_get32(record + at),
                          p - fat_get32(record + at + 4) * FAT_SLOT);
}

/* Can the record be from this driver? Its sum says so already. This keeps the steps inside the
 * volume, whatever it says. */
static int is_possible(const struct fat_volume *v)
{
    uint32_t first = fat_entry_first(record + RECORD_ENTRY);
    uint32_t parent = fat_get32(record + RECORD_PARENT);
    return memcmp(record + RECORD_OLD, record + RECORD_NEW, 8) != 0 &&
           fat_get32(record + RECORD_OLD_LONG) <= fat_get32(record + RECORD_OLD + 4) &&
           (first ? fat_is_cluster(v, first) : !fat_get32(record + RECORD_ABOVE)) &&
           (!parent || fat_is_cluster(v, parent));
}

/* Finishes the rename if both names are there, also if another system has used the volume since.
 * Without the new one it has not begun, and without the old one it is done. */
static int finish_two_names(struct fat_volume *v)
{
    const uint8_t *was = record + RECORD_ENTRY;
    uint32_t first = fat_entry_first(was);
    uint8_t *old, *new;
    if (!find_name(v, RECORD_OLD, first, &old) || !find_name(v, RECORD_NEW, first, &new))
        return 0;
    int old_changed = memcmp(old + REST, was + REST, REST_SIZE) != 0;
    int new_changed = memcmp(new + REST, was + REST, REST_SIZE) != 0;
    /* Empty files share nothing. If one of the two was changed, they are two files by now. */
    if (!first && (old_changed || new_changed))
        return 0;
    /* The other system has written to the file under its old name, so that entry has the size. */
    if (old_changed && !new_changed) {
        take_over(new, old);
        int r = write_slot(v, RECORD_NEW, new);
        if (r != 0)
            return r;
    }
    return remove_old_name(v);
}

/* If another system has removed or emptied the file under one of its names, its clusters are free,
 * and the name at the place at must not lead to them. A file is empty then, and a directory
 * goes. */
static int let_go_of_free(struct fat_volume *v, uint32_t at)
{
    uint32_t first = fat_entry_first(record + RECORD_ENTRY);
    uint8_t *p;
    int free;
    if (!first || !find_name(v, at, first, &p))
        return 0;
    int r = fat_is_free(v, first, &free);
    if (r != 0 || !free)
        return r;
    if (p[ENTRY_ATTRIBUTES] & ATTR_DIRECTORY)
        p[0] = SLOT_DELETED;
    fat_set_entry_first(p, 0);
    fat_put32(p + ENTRY_SIZE, 0);
    return write_slot(v, at, p);
}

void fat_finish_rename(struct fat_volume *v)
{
    uint8_t *p;
    if (v->read_only)
        return;
    if (fat_sector(v, v->record, &p) != 0) {
        v->read_only = "a sector that is needed for renaming cannot be read";
        return;
    }
    memcpy(record, p, FAT_SECTOR);
    uint32_t used = 0;
    for (uint32_t i = 0; i < FAT_SECTOR; i++)
        used |= record[i];
    if (!used)
        return;
    if (memcmp(record, RECORD_MAGIC, 16) != 0) {
        v->read_only = "the volume has no free sector to write a rename down";
        return;
    }
    int r = 0;
    /* With a wrong sum the record was not written to its end, so nothing else was done either. */
    if (fat_get32(record + RECORD_SUM) == checksum() && is_possible(v)) {
        r = let_go_of_free(v, RECORD_OLD);
        if (r == 0)
            r = let_go_of_free(v, RECORD_NEW);
        if (r == 0)
            r = finish_two_names(v);
    }
    if (r == 0)
        r = fat_flush(v);
    if (r == 0)
        r = clear_record(v);
    if (r != 0 && !v->read_only)
        v->read_only = "a rename that was cut off could not be finished";
}
