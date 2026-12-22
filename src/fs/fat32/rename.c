#include "fs/fat32/rename.h"
#include "fs/fat32/file.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* A file must be in the FAT and in one directory entry at any time. If its old and its new entry
 * are in the same sector, one write moves it. If they are not, there is a moment with either two
 * entries for the same clusters or none. Two would be worse: whichever is removed later frees
 * the clusters of the other.
 *
 * So the rename is written down first, in the last of the sectors that the volume keeps free
 * before its FATs, with what both entries are before and after. Then the old entry goes and the
 * new one comes, and the sector is cleared. If the session ends in between, the next
 * mount does the same steps again: they do no harm to what is done already. */

#define RECORD_MAGIC    "QWERTY RENAME\n\0"     /* 16 bytes with the NUL at the end */
#define RECORD_OLD      16                      /* sector, from the start of the volume */
#define RECORD_OLD_SLOT 20                      /* of the short name, in that sector */
#define RECORD_OLD_LONG 24                      /* slots of the long name, in that sector too */
#define RECORD_NEW      28                      /* sector */
#define RECORD_NEW_SLOT 32
#define RECORD_ABOVE    36                      /* the sector with "..", if that changes, or 0 */
#define RECORD_ABOVE_TO 40                      /* the first cluster it gets */
#define RECORD_WAS_OLD  64                      /* the old slot before */
#define RECORD_WAS_NEW  96                      /* the new slot before */
#define RECORD_BECOMES  128                     /* the new slot after */
#define RECORD_SUM      508

static uint32_t checksum(const uint8_t *record)
{
    uint32_t sum = 0;
    for (uint32_t i = 0; i < RECORD_SUM; i++)
        sum = (sum >> 1 | sum << 31) + record[i];
    return sum;
}

/* The record's steps. Each of them can be repeated. */
static int do_steps(struct fat_volume *v, const uint8_t *record)
{
    uint32_t old = v->start + fat_get32(record + RECORD_OLD);
    uint32_t new = v->start + fat_get32(record + RECORD_NEW);
    uint32_t last = fat_get32(record + RECORD_OLD_SLOT), above = fat_get32(record + RECORD_ABOVE);
    uint8_t *p;
    int r = fat_sector(v, old, &p);
    if (r != 0)
        return r;
    if (p[last * FAT_SLOT] != SLOT_DELETED) {
        for (uint32_t i = last - fat_get32(record + RECORD_OLD_LONG); i <= last; i++)
            p[i * FAT_SLOT] = SLOT_DELETED;
        r = fat_write_meta(v, old, p);
    }
    if (r == 0 && above) {
        r = fat_sector(v, v->start + above, &p);
        if (r == 0) {
            fat_set_entry_first(p + FAT_SLOT, fat_get32(record + RECORD_ABOVE_TO));
            r = fat_write_meta(v, v->start + above, p);
        }
    }
    if (r == 0)
        r = fat_sector(v, new, &p);
    if (r == 0) {
        memcpy(p + fat_get32(record + RECORD_NEW_SLOT) * FAT_SLOT, record + RECORD_BECOMES,
               FAT_SLOT);
        r = fat_write_meta(v, new, p);
    }
    return r;
}

static int clear_record(struct fat_volume *v)
{
    static const uint8_t zeros[FAT_SECTOR];
    return fat_write_meta(v, v->record, zeros);
}

/* Writes the record, does what it says and clears it again. If that stops halfway, the record
 * has to stay as it is, so nothing else may be written until the next mount. */
static int do_recorded(struct fat_volume *v, uint8_t *record)
{
    memcpy(record, RECORD_MAGIC, 16);
    fat_put32(record + RECORD_SUM, checksum(record));
    int r = fat_flush(v);                       /* what the new entry points at comes first */
    if (r == 0)
        r = fat_write_meta(v, v->record, record);
    if (r == 0)
        r = fat_flush(v);
    if (r == 0)
        r = do_steps(v, record);
    if (r == 0)
        r = fat_flush(v);
    if (r == 0)
        r = clear_record(v);
    if (r != 0 && !v->read_only)
        v->read_only = "the disk failed in the middle of a rename";
    return r;
}

/* ---------- renaming ---------- */

static uint8_t *slot_in(uint8_t *sector, uint32_t slot)
{
    return sector + slot % FAT_SECTOR_SLOTS * FAT_SLOT;
}

/* Gives raw, a slot with a name, everything else that the entry was has. */
static void take_over(uint8_t *raw, const uint8_t *was)
{
    raw[ENTRY_ATTRIBUTES] = was[ENTRY_ATTRIBUTES];
    memcpy(raw + ENTRY_CASE + 1, was + ENTRY_CASE + 1, FAT_SLOT - ENTRY_CASE - 1);
}

/* Moves the entry of n, whose slot is was, to a slot in another sector that is there already: a
 * deleted one, or that of the file it replaces. becomes is what that gets. */
static int move_recorded(struct fat_volume *v, const struct fat_node *n, const uint8_t *was,
                         uint32_t sector, uint32_t slot, const uint8_t *becomes,
                         const struct fat_node *new_parent)
{
    static uint8_t record[FAT_SECTOR];
    uint32_t last = n->slot % FAT_SECTOR_SLOTS;
    uint8_t *p;
    int r = fat_sector(v, sector, &p);
    if (r != 0)
        return r;
    memset(record, 0, FAT_SECTOR);
    memcpy(record + RECORD_WAS_OLD, was, FAT_SLOT);
    memcpy(record + RECORD_WAS_NEW, slot_in(p, slot), FAT_SLOT);
    memcpy(record + RECORD_BECOMES, becomes, FAT_SLOT);
    fat_put32(record + RECORD_OLD, n->sector - v->start);
    fat_put32(record + RECORD_OLD_SLOT, last);
    fat_put32(record + RECORD_OLD_LONG, n->long_slots < last ? n->long_slots : last);
    fat_put32(record + RECORD_NEW, sector - v->start);
    fat_put32(record + RECORD_NEW_SLOT, slot % FAT_SECTOR_SLOTS);
    if (new_parent)
        r = fat_sector(v, fat_cluster_sector(v, n->first), &p);
    if (r != 0)
        return r;
    /* On a damaged disk a file can be where ".." should be. */
    if (new_parent && fat_is_dot_entry(p + FAT_SLOT)) {
        fat_put32(record + RECORD_ABOVE, fat_cluster_sector(v, n->first) - v->start);
        fat_put32(record + RECORD_ABOVE_TO, new_parent == &v->root ? 0 : new_parent->first);
    }
    return do_recorded(v, record);
}

/* Puts n where replaced is. */
static int replace(struct fat_volume *v, struct fat_node *n, const uint8_t *was,
                   struct fat_node *replaced)
{
    uint8_t *p, becomes[FAT_SLOT];
    int r = fat_check_chain(v, replaced);       /* it is freed later */
    if (r == 0)
        r = fat_sector(v, replaced->sector, &p);
    if (r != 0)
        return r;
    memcpy(becomes, slot_in(p, replaced->slot), FAT_SLOT);
    take_over(becomes, was);
    if (replaced->sector == n->sector) {
        memcpy(slot_in(p, replaced->slot), becomes, FAT_SLOT);
        r = fat_delete_entry(v, n);             /* writes the sector */
    } else {
        r = move_recorded(v, n, was, replaced->sector, replaced->slot, becomes, NULL);
    }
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
    uint32_t slot, sector, grow = 0;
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
    r = fat_write_entry(v, to, slot, &entry, beside ? n : NULL, !beside, &sector);
    if (r == 0 && !beside)
        r = move_recorded(v, n, was, sector, slot + entry.slots - 1, entry.raw,
                          from != to && n->v.type == VFS_DIR ? to : NULL);
    if (r != 0)
        return r;
    n->sector = sector;
    n->slot = slot + entry.slots - 1;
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
        r = fat_sector(v, n->sector, &p);
    if (r != 0)
        return r;
    memcpy(was, slot_in(p, n->slot), FAT_SLOT);
    r = replaced ? replace(v, n, was, replaced) : give_entry(v, n, was, from, to, name);
    /* The file has moved. If this fails, parts of its old name stay behind, which nobody sees. */
    if (r == 0)
        fat_delete_rest(v, from, &old);
    return r;
}

/* ---------- after a session that was cut off ---------- */

/* Is the slot in the sector, counted from the start of the volume, one of two versions? deleted
 * says that the second one is the first, deleted. */
static int slot_is(struct fat_volume *v, uint32_t sector, uint32_t slot, const uint8_t *a,
                   const uint8_t *b, int deleted)
{
    uint8_t *p;
    if (sector < v->data - v->start || sector >= v->sectors || slot >= FAT_SECTOR_SLOTS ||
        fat_sector(v, v->start + sector, &p) != 0)
        return 0;
    p += slot * FAT_SLOT;
    return memcmp(p, a, FAT_SLOT) == 0 ||
           (deleted ? p[0] == SLOT_DELETED && memcmp(p + 1, b + 1, FAT_SLOT - 1) == 0
                    : memcmp(p, b, FAT_SLOT) == 0);
}

/* Is the volume as the rename left it? Another system may have used it since. That one has put a
 * number into the FSInfo sector, and has perhaps freed the clusters of a file without an entry. */
static int can_finish(struct fat_volume *v, const uint8_t *record)
{
    const uint8_t *was_old = record + RECORD_WAS_OLD, *becomes = record + RECORD_BECOMES;
    uint32_t first = fat_entry_first(becomes), above = fat_get32(record + RECORD_ABOVE);
    uint32_t parent = fat_get32(record + RECORD_ABOVE_TO), next;
    uint8_t *p;
    if (!v->copy_unsure ||
        fat_get32(record + RECORD_OLD_LONG) > fat_get32(record + RECORD_OLD_SLOT) ||
        !slot_is(v, fat_get32(record + RECORD_OLD), fat_get32(record + RECORD_OLD_SLOT), was_old,
                 was_old, 1) ||
        !slot_is(v, fat_get32(record + RECORD_NEW), fat_get32(record + RECORD_NEW_SLOT),
                 record + RECORD_WAS_NEW, becomes, 0))
        return 0;
    if (first && (!fat_is_cluster(v, first) || fat_next(v, first, &next) != 0)) {
        v->read_only = NULL;                    /* freed by another system: no damage */
        return 0;
    }
    return !above || (fat_is_cluster(v, first) && (!parent || fat_is_cluster(v, parent)) &&
                      above == fat_cluster_sector(v, first) - v->start &&
                      fat_sector(v, v->start + above, &p) == 0 && fat_is_dot_entry(p + FAT_SLOT));
}

void fat_finish_rename(struct fat_volume *v)
{
    static uint8_t record[FAT_SECTOR];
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
    if (fat_get32(record + RECORD_SUM) == checksum(record) && can_finish(v, record))
        r = do_steps(v, record);
    if (r == 0)
        r = fat_flush(v);
    if (r == 0 && !v->read_only)
        r = clear_record(v);
    if (r != 0 && !v->read_only)
        v->read_only = "a rename that was cut off could not be finished";
}
