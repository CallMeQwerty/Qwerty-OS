#include "drivers/rtc.h"
#include "drivers/timer.h"
#include "fs/fat32/directory.h"
#include "fs/fat32/fat32.h"
#include "fs/fat32/volume.h"
#include "kernel/heap.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* The first sectors of a volume: reading them, and formatting a new disk. */

/* The boot sector. */
#define BOOT_SYSTEM          3
#define BOOT_SECTOR_SIZE     11
#define BOOT_CLUSTER_SECTORS 13
#define BOOT_RESERVED        14                 /* sectors before the first FAT */
#define BOOT_FATS            16
#define BOOT_ROOT_ENTRIES    17                 /* 0 on FAT32, like the two below */
#define BOOT_SECTORS_16      19
#define BOOT_FAT_SECTORS_16  22
#define BOOT_MEDIA           21
#define BOOT_TRACK_SECTORS   24
#define BOOT_HEADS           26
#define BOOT_SECTORS         32
#define BOOT_FAT_SECTORS     36
#define BOOT_FLAGS           40
#define BOOT_VERSION         42
#define BOOT_ROOT            44
#define BOOT_INFO            48
#define BOOT_BACKUP          50
#define BOOT_DRIVE           64
#define BOOT_EXTENDED        66
#define BOOT_ID              67
#define BOOT_LABEL           71
#define BOOT_KIND            82
#define BOOT_CODE            90

#define FLAG_ONE_FAT         0x80               /* only the FAT with the number in bits 0 to 3 */

/* The FSInfo sector. */
#define INFO_START           0x41615252u        /* at 0 */
#define INFO_MIDDLE          0x61417272u        /* at 484 */
#define INFO_FREE            488
#define INFO_NEXT            492

#define SIGNATURE_AT         510                /* of all of them, and of a partition table */
#define SIGNATURE            0xAA55

/* The partition table: four entries of 16 bytes. */
#define PARTITIONS_AT        446
#define PARTITION_SIZE       16
#define PARTITION_TYPE       4
#define PARTITION_START      8
#define PARTITION_SECTORS    12
#define TYPE_GPT             0xEE

void fat_put_now(uint8_t *p)
{
    struct rtc_date_time t;
    rtc_now(&t);
    fat_put16(p, (uint32_t)(t.hour << 11 | t.minute << 5 | t.second / 2));
    fat_put16(p + 2, (uint32_t)((t.year - 1980) << 9 | t.month << 5 | t.day));
}

/* ---------- opening ---------- */

/* Does the sector have the numbers that every kind of FAT has at its start? A partition table
 * has the same signature, and program code or zeros in their place. */
static int is_boot_sector(const uint8_t *p)
{
    uint32_t size = fat_get16(p + BOOT_SECTOR_SIZE), cluster = p[BOOT_CLUSTER_SECTORS];
    return fat_get16(p + SIGNATURE_AT) == SIGNATURE && (p[0] == 0xEB || p[0] == 0xE9) &&
           size >= 512 && size <= 4096 && (size & (size - 1)) == 0 && cluster != 0 &&
           (cluster & (cluster - 1)) == 0 && fat_get16(p + BOOT_RESERVED) != 0 &&
           p[BOOT_FATS] != 0;
}

/* Takes the layout from the boot sector p. The volume may have limit sectors. */
static const char *take_layout(struct fat_volume *v, const uint8_t *p, uint32_t limit)
{
    uint32_t reserved = fat_get16(p + BOOT_RESERVED), fats = p[BOOT_FATS];
    uint32_t flags = fat_get16(p + BOOT_FLAGS), root = fat_get32(p + BOOT_ROOT);
    if (fat_get16(p + BOOT_ROOT_ENTRIES) != 0 || fat_get16(p + BOOT_FAT_SECTORS_16) != 0)
        return "it has a FAT12 or FAT16 volume, not a FAT32 one";
    if (fat_get16(p + BOOT_SECTOR_SIZE) != FAT_SECTOR)
        return "the volume does not use sectors of 512 bytes";
    if (fat_get16(p + BOOT_VERSION) != 0 || fats > 2)
        return "the volume is of an unknown kind of FAT32";

    v->sectors = fat_get32(p + BOOT_SECTORS);
    v->fat_sectors = fat_get32(p + BOOT_FAT_SECTORS);
    v->cluster_sectors = p[BOOT_CLUSTER_SECTORS];
    v->cluster_size = v->cluster_sectors * FAT_SECTOR;
    if (v->sectors > limit)
        return "the volume is larger than the disk or its partition";
    uint64_t data = reserved + (uint64_t)fats * v->fat_sectors;
    if (v->fat_sectors == 0 || data + v->cluster_sectors > v->sectors)
        return "the boot sector of the volume is damaged";
    uint32_t clusters = (v->sectors - (uint32_t)data) / v->cluster_sectors;
    v->last_cluster = clusters + 1;
    v->data = v->start + (uint32_t)data;
    if (v->last_cluster > 0x0FFFFFF6u || v->last_cluster / (FAT_SECTOR / 4) >= v->fat_sectors ||
        !fat_is_cluster(v, root))
        return "the boot sector of the volume is damaged";
    v->root.first = root;

    v->fat = v->start + reserved;
    v->copies = (int)fats;
    if (flags & FLAG_ONE_FAT) {
        if ((flags & 15) >= fats)
            return "the boot sector of the volume is damaged";
        v->fat += (flags & 15) * v->fat_sectors;
        v->copies = 1;
    }
    v->info = v->start + fat_get16(p + BOOT_INFO);
    v->record = v->start + reserved - 1;
    return NULL;
}

/* The partition with the volume, from the partition table p. */
static const char *find_partition(struct fat_volume *v, const uint8_t *p, uint32_t *limit)
{
    if (fat_get16(p + SIGNATURE_AT) != SIGNATURE)
        return "there is no FAT32 volume on it";
    for (int i = 0; i < 4; i++) {
        const uint8_t *entry = p + PARTITIONS_AT + i * PARTITION_SIZE;
        uint8_t type = entry[PARTITION_TYPE];
        if (type == TYPE_GPT)
            return "its partition table is a GPT, which Qwerty OS cannot read yet";
        if (type != 0x0B && type != 0x0C)       /* FAT32 with old and with new addresses */
            continue;
        v->start = fat_get32(entry + PARTITION_START);
        *limit = fat_get32(entry + PARTITION_SECTORS);
        if (v->start == 0 || v->start >= v->dev->sectors || *limit > v->dev->sectors - v->start)
            return "its partition table is damaged";
        return NULL;
    }
    return "there is no FAT32 volume on it";
}

/* Looks at the sectors that a change needs. Without them the volume can still be read. */
static int read_info(struct fat_volume *v)
{
    uint8_t *p;
    v->free = FAT_FREE_UNKNOWN;                 /* counted when it is needed, not believed */
    v->next_free = FAT_FIRST_CLUSTER;
    if (v->info <= v->start || v->info >= v->record || fat_sector(v, v->info, &p) != 0 ||
        fat_get32(p) != INFO_START || fat_get32(p + 484) != INFO_MIDDLE ||
        fat_get16(p + SIGNATURE_AT) != SIGNATURE) {
        v->read_only = "the volume has no valid FSInfo sector";
        return 0;
    }
    if (fat_is_cluster(v, fat_get32(p + INFO_NEXT)))
        v->next_free = fat_get32(p + INFO_NEXT);
    return fat_get32(p + INFO_FREE) == FAT_FREE_UNKNOWN;
}

const char *fat_read_layout(struct fat_volume *v)
{
    uint8_t *p;
    uint32_t limit = v->dev->sectors;
    v->start = 0;
    if (fat_sector(v, 0, &p) != 0)
        return "its first sector cannot be read";
    if (!is_boot_sector(p)) {
        const char *why = find_partition(v, p, &limit);
        if (why)
            return why;
        if (fat_sector(v, v->start, &p) != 0)
            return "the first sector of its partition cannot be read";
        if (!is_boot_sector(p))
            return "its partition is not formatted";
    }
    const char *why = take_layout(v, p, limit);
    if (why)
        return why;
    v->changing = v->copy_unsure = read_info(v);
    return NULL;
}

/* ---------- formatting ---------- */

#define NEW_RESERVED 32u
#define NEW_INFO     1u
#define NEW_BACKUP   6u                         /* of the boot sector; that of FSInfo follows */
#define NEW_ROOT     2u
#define MIN_SECTORS  66600u                     /* with less, others take it for FAT16 */

static int is_new_disk(const uint8_t *p)
{
    uint32_t len = sizeof(FAT32_NEW_DISK) - 1;
    if (memcmp(p, FAT32_NEW_DISK, len) != 0)
        return 0;
    for (uint32_t i = len; i < FAT_SECTOR; i++)
        if (p[i])
            return 0;
    return 1;
}

/* The sizes that Windows uses. */
static uint32_t choose_cluster_sectors(uint32_t sectors)
{
    static const uint32_t largest[][2] = {      /* the disk, in MiB, and the cluster */
        { 260, 1 }, { 8192, 8 }, { 16384, 16 }, { 32768, 32 },
    };
    for (uint32_t i = 0; i < sizeof(largest) / sizeof(largest[0]); i++)
        if (sectors <= largest[i][0] * 2048)
            return largest[i][1];
    return 64;
}

static void make_boot_sector(uint8_t *p, uint32_t sectors, uint32_t cluster, uint32_t fat)
{
    /* It cannot start anything: it asks the BIOS for the next boot device, or stops. */
    static const uint8_t code[] = { 0xCD, 0x18, 0xF4, 0xEB, 0xFD };
    memset(p, 0, FAT_SECTOR);
    p[0] = 0xEB;                                /* jumps to BOOT_CODE */
    p[1] = BOOT_CODE - 2;
    p[2] = 0x90;
    memcpy(p + BOOT_SYSTEM, "QWERTYOS", 8);
    fat_put16(p + BOOT_SECTOR_SIZE, FAT_SECTOR);
    p[BOOT_CLUSTER_SECTORS] = (uint8_t)cluster;
    fat_put16(p + BOOT_RESERVED, NEW_RESERVED);
    p[BOOT_FATS] = 2;
    p[BOOT_MEDIA] = 0xF8;                       /* a hard disk */
    fat_put16(p + BOOT_TRACK_SECTORS, 63);
    fat_put16(p + BOOT_HEADS, 255);
    fat_put32(p + BOOT_SECTORS, sectors);
    fat_put32(p + BOOT_FAT_SECTORS, fat);
    fat_put32(p + BOOT_ROOT, NEW_ROOT);
    fat_put16(p + BOOT_INFO, NEW_INFO);
    fat_put16(p + BOOT_BACKUP, NEW_BACKUP);
    p[BOOT_DRIVE] = 0x80;
    p[BOOT_EXTENDED] = 0x29;                    /* the next three are there */
    fat_put_now(p + BOOT_ID);
    p[BOOT_ID] ^= (uint8_t)timer_ticks();
    memcpy(p + BOOT_LABEL, "QWERTY OS  ", 11);
    memcpy(p + BOOT_KIND, "FAT32   ", 8);
    memcpy(p + BOOT_CODE, code, sizeof(code));
    fat_put16(p + SIGNATURE_AT, SIGNATURE);
}

static int write_zeros(struct block_device *dev, uint32_t sector, uint32_t count, uint8_t *zeros)
{
    int r = 0;
    memset(zeros, 0, BLOCK_MAX_SECTORS * FAT_SECTOR);
    for (; r == 0 && count > 0;) {
        uint32_t n = count < BLOCK_MAX_SECTORS ? count : BLOCK_MAX_SECTORS;
        r = block_write(dev, sector, n, zeros);
        sector += n;
        count -= n;
    }
    return r;
}

/* Writes everything but the boot sector, with buf for BLOCK_MAX_SECTORS. */
static int write_volume(struct block_device *dev, uint32_t cluster, uint32_t fat, uint8_t *buf)
{
    uint32_t data = NEW_RESERVED + 2 * fat;
    int r = write_zeros(dev, 1, data + cluster - 1, buf);

    /* The FATs start with two entries that belong to no cluster, then the root directory. */
    fat_put32(buf, 0x0FFFFFF8);
    fat_put32(buf + 4, 0x0FFFFFFF);
    fat_put32(buf + 4 * NEW_ROOT, 0x0FFFFFFF);
    for (uint32_t i = 0; r == 0 && i < 2; i++)
        r = block_write(dev, NEW_RESERVED + i * fat, 1, buf);

    memset(buf, 0, FAT_SECTOR);
    memcpy(buf, "QWERTY OS  ", FAT_SHORT_SIZE);
    buf[ENTRY_ATTRIBUTES] = ATTR_VOLUME;
    fat_put_now(buf + ENTRY_WRITTEN);
    if (r == 0)
        r = block_write(dev, data, 1, buf);

    uint32_t clusters = (dev->sectors - data) / cluster;
    memset(buf, 0, FAT_SECTOR);
    fat_put32(buf, INFO_START);
    fat_put32(buf + 484, INFO_MIDDLE);
    fat_put32(buf + INFO_FREE, clusters - 1);
    fat_put32(buf + INFO_NEXT, NEW_ROOT + 1);
    fat_put16(buf + SIGNATURE_AT, SIGNATURE);
    if (r == 0)
        r = block_write(dev, NEW_INFO, 1, buf);
    return r ? r : block_write(dev, NEW_BACKUP + 1, 1, buf);
}

/* Formats the whole disk, with buf for BLOCK_MAX_SECTORS. */
static int format(struct block_device *dev, uint8_t *buf)
{
    /* Each FAT has room for all clusters that fit beside it. A multiple of 4 sectors lets every
     * cluster of 4 KiB start at a multiple of 4 KiB. */
    uint32_t cluster = choose_cluster_sectors(dev->sectors), per_sector = 128 * cluster + 2;
    uint32_t fat = (dev->sectors - NEW_RESERVED + 2 * cluster + per_sector - 1) / per_sector;
    fat = (fat + 3) & ~3u;
    int r = write_volume(dev, cluster, fat, buf);
    make_boot_sector(buf, dev->sectors, cluster, fat);
    if (r == 0)
        r = block_write(dev, NEW_BACKUP, 1, buf);
    if (r == 0)
        r = block_flush(dev);
    if (r == 0)
        r = block_write(dev, 0, 1, buf);        /* takes the mark's place */
    return r ? r : block_flush(dev);
}

int fat32_format_new(struct block_device *dev, const char **why)
{
    uint8_t *buf = kmalloc(BLOCK_MAX_SECTORS * FAT_SECTOR);
    *why = "there is not enough memory";
    if (!buf)
        return -1;
    int r = block_read(dev, 0, 1, buf);
    if (r == 0 && is_new_disk(buf) && dev->sectors >= MIN_SECTORS) {
        r = format(dev, buf);
        *why = "formatting it failed";
        r = r == 0 ? 1 : -1;
    } else if (r != 0) {
        *why = "its first sector cannot be read";
        r = -1;
    } else if (is_new_disk(buf)) {
        *why = "FAT32 needs at least 33 MiB";
        r = -1;
    }
    kfree(buf);
    return r;
}
