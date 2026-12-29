#ifndef QWERTY_FS_FAT32_VOLUME_H
#define QWERTY_FS_FAT32_VOLUME_H

#include "drivers/block.h"
#include "fs/filesystem.h"

#include <stdint.h>

/* Inside the FAT32 driver: the volume, its cache and its FAT. Sectors are numbered from the
 * start of the disk. Functions return 0 or a VFS_ERR_ code. */

#define FAT_SECTOR        BLOCK_SECTOR_SIZE
#define FAT_SLOT          32u                   /* bytes in a slot of a directory */
#define FAT_SECTOR_SLOTS  (FAT_SECTOR / FAT_SLOT)
#define FAT_LINES         32u                   /* lines in the cache */
#define FAT_LINE          8u                    /* sectors in a line */
#define FAT_ZEROS         32u                   /* sectors that fat_zero writes at once */
#define FAT_FIRST_CLUSTER 2u                    /* clusters are numbered from 2 */
#define FAT_FREE_UNKNOWN  0xFFFFFFFFu           /* also in the FSInfo sector */

/* A file or directory in use. */
struct fat_node {
    struct vnode v;                             /* first: a vnode's address is its node's */
    struct fat_node *next;                      /* in the volume's list */
    uint32_t first;                             /* its first cluster, or 0 */
    uint32_t sector;                            /* of its short entry; 0 for the root and for a
                                                 * removed one */
    uint32_t dir;                               /* the first cluster of the directory it is in */
    uint32_t slot;                              /* of its short entry, counted from the start of
                                                 * that directory */
    uint32_t long_slots;                        /* of its long name, right before that */
    uint8_t attributes;
    /* The cluster looked up last, so that reading on does not start from the first one. */
    uint32_t seen, seen_index;                  /* seen is 0 if there is none */
    /* The end of the chain; last is 0 if it has not been looked up, or there is no chain. */
    uint32_t clusters, last;
};

struct fat_line {
    uint32_t first;                             /* a multiple of FAT_LINE */
    uint32_t valid;                             /* bit i: sector first + i is in data */
    uint64_t used;                              /* when, for picking the oldest */
    uint8_t *data;
};

struct fat_volume {
    struct filesystem fs;                       /* first, like a node's vnode */
    struct block_device *dev;
    uint32_t start, sectors;                    /* where the volume is */
    uint32_t cluster_sectors, cluster_size;     /* the size in bytes */
    uint32_t data;                              /* the first sector of the first cluster */
    uint32_t last_cluster;                      /* the highest number */
    uint32_t fat, fat_sectors;                  /* the FAT in use */
    int copies;                                 /* 2: another FAT follows and is kept the same */
    uint32_t info;                              /* the FSInfo sector */
    uint32_t record;                            /* where a rename is written down: rename.c */
    const char *read_only;                      /* why it is, or NULL */
    uint32_t free;                              /* clusters, or FAT_FREE_UNKNOWN */
    uint32_t next_free;                         /* where to look for the next free one */
    int changing;                               /* this session has changed something, and FSInfo
                                                 * says that the free count is unknown */
    int copy_unsure;                            /* FSInfo said so at the mount: the last session was
                                                 * cut off, so the second FAT may lack a sector */
    struct fat_node root;
    struct fat_node *nodes;                     /* in use, without the root */
    struct fat_line lines[FAT_LINES];
    uint64_t clock;
    uint8_t *cache;                             /* FAT_LINES * FAT_LINE sectors */
};

static inline uint32_t fat_get16(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8;
}

static inline uint32_t fat_get32(const uint8_t *p)
{
    return fat_get16(p) | fat_get16(p + 2) << 16;
}

static inline void fat_put16(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static inline void fat_put32(uint8_t *p, uint32_t value)
{
    fat_put16(p, value);
    fat_put16(p + 2, value >> 16);
}

/* ---------- sectors ---------- */

/* *out points to the 512 bytes of the sector, in the cache. It stays right while at most one
 * other sector is asked for. To change a sector, change it there and hand it to fat_write_meta
 * at once. */
int fat_sector(struct fat_volume *v, uint32_t sector, uint8_t **out);
/* Writes sectors of a file's contents, and corrects the cache. buf may be in the cache. */
int fat_write(struct fat_volume *v, uint32_t sector, uint32_t count, const void *buf);
/* Writes one sector of anything else. If that fails, nobody knows what the disk holds, so the
 * volume becomes read-only. */
int fat_write_meta(struct fat_volume *v, uint32_t sector, const uint8_t *buf);
/* Zeroes count sectors, with fat_write. */
int fat_zero(struct fat_volume *v, uint32_t sector, uint32_t count);
/* Has the disk write out its cache. Whatever is written later cannot get there before what is
 * written already. Without this it can: a power cut then leaves any part of it. */
int fat_flush(struct fat_volume *v);
/* The same after an entry has let go of clusters or of a part of its name, before that is used
 * for something else. If it fails, the disk may still have the old entry, so the volume becomes
 * read-only. */
int fat_flush_entry(struct fat_volume *v);

/* Makes the volume read-only because of what is on the disk. Returns VFS_ERR_DAMAGED. */
int fat_damaged(struct fat_volume *v, const char *why);

/* Reads where everything is on the disk v->dev, whose cache is empty (boot.c). Returns NULL, or
 * why it is no volume that this driver can use. */
const char *fat_read_layout(struct fat_volume *v);
/* Puts the time and the date of now in four bytes, as entries have them (boot.c). */
void fat_put_now(uint8_t *p);

/* ---------- changes ---------- */

/* Every operation that writes starts with this. VFS_ERR_READ_ONLY if it must not. */
int fat_begin(struct fat_volume *v);
/* Brings FSInfo up to date and flushes the disk. */
int fat_sync(struct fat_volume *v);

/* ---------- clusters ---------- */

/* Is there a cluster with this number? Every number that comes from the disk must pass this
 * before it is used. The functions below refuse any other with VFS_ERR_DAMAGED. */
int fat_is_cluster(const struct fat_volume *v, uint32_t cluster);
uint32_t fat_cluster_sector(const struct fat_volume *v, uint32_t cluster);
/* The cluster after cluster in its chain, or 0 at the end. */
int fat_next(struct fat_volume *v, uint32_t cluster, uint32_t *next);
/* *free says whether the cluster belongs to nobody. */
int fat_is_free(struct fat_volume *v, uint32_t cluster, int *free);
/* Makes v->free known. */
int fat_count_free(struct fat_volume *v);
/* Takes up to want free clusters that follow each other, at least one: the caller knows that
 * there are enough. Makes a chain of them. last is the end of another chain, or 0. If all of this
 * is in one sector of the FAT, the new chain goes behind last in the same write, and the function
 * returns 1. If it returns 0, that is left for fat_link, after a flush if last belongs to a file:
 * the link must not get to the disk before the chain it leads to. */
int fat_extend(struct fat_volume *v, uint32_t last, uint32_t want, uint32_t *first,
               uint32_t *count);
/* Puts the chain that starts with first behind last. */
int fat_link(struct fat_volume *v, uint32_t last, uint32_t first);
/* Frees the chain from first on. last is the cluster before it, where the rest of the chain
 * then ends, or 0. The entry of the file must be on the disk already, flushed: it must not need
 * these clusters any more. If the flush after the new end fails, what is not free yet stays in the
 * chain, so the caller must look up its end again. */
int fat_cut(struct fat_volume *v, uint32_t last, uint32_t first);

#endif
