#ifndef QWERTY_FS_FAT32_DIRECTORY_H
#define QWERTY_FS_FAT32_DIRECTORY_H

#include "fs/fat32/names.h"
#include "fs/fat32/volume.h"

#include <stdint.h>

/* Directories: chains of clusters full of slots of 32 bytes. An entry takes one slot for the
 * short name, with the size and the first cluster, and before it one for each 13 units of the
 * long name. A deleted slot starts with 0xE5, and one that starts with 0 is the end. */

/* Where things are in the slot of a short name. */
#define ENTRY_ATTRIBUTES 11
#define ENTRY_CASE       12
#define ENTRY_CREATED    14                     /* time, then date */
#define ENTRY_ACCESSED   18                     /* date */
#define ENTRY_FIRST_HIGH 20
#define ENTRY_WRITTEN    22                     /* time, then date */
#define ENTRY_FIRST_LOW  26
#define ENTRY_SIZE       28

#define ATTR_READ_ONLY   0x01
#define ATTR_VOLUME      0x08                   /* the name of the volume, not a file */
#define ATTR_DIRECTORY   0x10
#define ATTR_ARCHIVE     0x20                   /* changed since a backup */
#define ATTR_LONG        0x0F                   /* a part of a long name */
#define ATTR_LONG_MASK   0x3F

#define SLOT_DELETED     0xE5

/* An entry as a scan finds it. It takes 560 bytes: mind the 16 KiB stack. */
struct fat_entry {
    uint32_t slot, sector;                      /* of the short name */
    uint32_t long_slots;                        /* before it, 0 if there is no long name */
    uint8_t raw[FAT_SLOT];
    uint16_t name[FAT_NAME_MAX];                /* the long name */
    uint32_t len;
};

/* A new entry. */
struct fat_new_entry {
    const uint16_t *name;                       /* the long name */
    uint32_t len;                               /* 0 if the short one is enough */
    uint32_t slots;                             /* in all */
    uint8_t raw[FAT_SLOT];                      /* the slot of the short name */
};

uint32_t fat_entry_first(const uint8_t *raw);
void fat_set_entry_first(uint8_t *raw, uint32_t first);
/* Is it the "." or ".." of a directory? */
int fat_is_dot_entry(const uint8_t *raw);

/* The number index cluster of the node's chain. */
int fat_cluster_at(struct fat_volume *v, struct fat_node *n, uint32_t index, uint32_t *cluster);
/* Fills in n->clusters and n->last, going to the end of the chain. */
int fat_find_end(struct fat_volume *v, struct fat_node *n);

/* The sector of a slot, which is before the end of the directory's last cluster. */
int fat_slot_sector(struct fat_volume *v, struct fat_node *dir, uint32_t slot, uint32_t *sector);

/* Finds the first entry at or after *slot, whatever it is, and moves *slot past it. Returns 1,
 * or 0 at the end of the directory, where *slot then is. */
int fat_scan(struct fat_volume *v, struct fat_node *dir, uint32_t *slot, struct fat_entry *e);

/* Checks name and makes the entry for it, apart from its attributes, first cluster and size.
 * units has room for FAT_NAME_MAX. The short name is one that no entry of dir has, apart from
 * own, which may be NULL. */
int fat_name_entry(struct fat_volume *v, struct fat_node *dir, const struct vfs_name *name,
                   const struct fat_node *own, uint16_t *units, struct fat_new_entry *entry);

/* Finds free slots in a row for an entry. If there are too few, *slot is where they start and
 * *grow how many clusters fat_grow_directory must add first. */
int fat_find_slots(struct fat_volume *v, struct fat_node *dir, uint32_t slots, uint32_t *slot,
                   uint32_t *grow);
/* Finds a place for the new entry of own, which is in dir already, whose last slot is in the
 * same sector as own's. The slots of own in that sector count as free. Returns 1 and *slot, or
 * 0 if there is none. */
int fat_find_slots_beside(struct fat_volume *v, struct fat_node *dir, const struct fat_node *own,
                          uint32_t slots, uint32_t *slot);
int fat_grow_directory(struct fat_volume *v, struct fat_node *dir, uint32_t clusters);

/* Behind the end of a directory there should be zeros. If an entry in these slots would go over
 * the end mark and there are not, this clears them, so that they do not show up between two
 * writes. Returns 1 if it wrote something, which has to be flushed before the entry is written,
 * 0 if not, or an error. fat_write_entry does all of this too. */
int fat_clear_behind_end(struct fat_volume *v, struct fat_node *dir, uint32_t slot, uint32_t slots);
/* Writes the entry, the sector with the short name last: until then it is not there. The sectors
 * before it are flushed first, so a power cut cannot change that. The last write also deletes the
 * slots of beside, if it is not NULL, in the same sector. *sector becomes that of the short
 * name. */
int fat_write_entry(struct fat_volume *v, struct fat_node *dir, uint32_t slot,
                    const struct fat_new_entry *entry, const struct fat_node *beside,
                    uint32_t *sector);
/* Deletes the slot of the node's short name and those of its long name in the same sector. The
 * file is gone then. fat_delete_rest deletes those in the sectors before. */
int fat_delete_entry(struct fat_volume *v, const struct fat_node *n);
int fat_delete_rest(struct fat_volume *v, struct fat_node *dir, const struct fat_node *n);

#endif
