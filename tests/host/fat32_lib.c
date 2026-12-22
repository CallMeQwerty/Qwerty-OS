/* The FAT32 driver and the VFS as a library for the host, with a disk in memory. fat32_test.py
 * loads it and calls the functions of fs/vfs.h and those below.
 *
 * The disk keeps a list of every sector written, so a test can build the image that a session
 * would have left if it had ended after any of them, and it can fail on request. It also keeps
 * where the flushes were, because a power cut may lose any of the sectors since the last one. */
#include "drivers/block.h"
#include "drivers/rtc.h"
#include "drivers/timer.h"
#include "fs/fat32/fat32.h"
#include "fs/fat32/volume.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "kernel/panic.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

/* ---------- what the driver needs of the kernel ---------- */

static int heap_left = -1;                      /* allocations until it fails, -1: never */
static int allocations;                         /* in use */

void heap_fail_after(int n)
{
    heap_left = n;
}

int heap_allocations(void);
int heap_allocations(void)
{
    return allocations;
}

void *kmalloc(size_t size)
{
    if (heap_left == 0)
        return NULL;
    if (heap_left > 0)
        heap_left--;
    allocations++;
    return malloc(size);
}

void *kzalloc(size_t size)
{
    void *p = kmalloc(size);
    return p ? memset(p, 0, size) : NULL;
}

void kfree(void *p)
{
    allocations -= p != NULL;
    free(p);
}

void panic(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "PANIC: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    abort();
}

uint32_t timer_ticks(void)
{
    return 0;
}

void rtc_now(struct rtc_date_time *out)
{
    *out = (struct rtc_date_time){ 2026, 12, 24, 18, 30, 58 };
}

/* ---------- the disk ---------- */

/* What the test sets and reads. */
struct disk_state {
    uint8_t *data;
    uint32_t sectors;
    /* the sectors written since the test set this to 0, in the order they were */
    uint32_t written;
    uint32_t reads, writes, flushes;            /* calls */
    /* The call with this number fails, counted from 0, and with fail_all every one after it.
     * -1: none. A write that fails has written half of its sectors. */
    int32_t fail_read, fail_write, fail_flush;
    int32_t fail_all;
    uint32_t failed_write;                      /* the first sector of the last write that failed */
};

struct disk_state disk;
static uint32_t *log_sectors;
static uint32_t *log_flushes;                   /* how many flushes were before each sector */
static uint32_t flushed;
static uint8_t *log_data;
static uint32_t log_size;

static int fails(uint32_t call, int32_t at)
{
    return at >= 0 && (call == (uint32_t)at || (disk.fail_all && call > (uint32_t)at));
}

static int disk_read(struct block_device *dev, uint32_t sector, uint32_t count, void *buf)
{
    (void)dev;
    if (fails(disk.reads++, disk.fail_read)) {
        memset(buf, 0xAA, count * 512);         /* what is in buf then has no meaning */
        return BLOCK_ERR_IO;
    }
    memcpy(buf, disk.data + (uint64_t)sector * 512, count * 512);
    return 0;
}

static int disk_write(struct block_device *dev, uint32_t sector, uint32_t count, const void *buf)
{
    (void)dev;
    int failed = fails(disk.writes++, disk.fail_write);
    if (failed) {
        disk.failed_write = sector;
        count /= 2;
    }
    if (count == 0)
        return BLOCK_ERR_IO;
    if (disk.written + count > log_size) {
        log_size = (disk.written + count) * 2;
        log_sectors = realloc(log_sectors, log_size * sizeof(*log_sectors));
        log_flushes = realloc(log_flushes, log_size * sizeof(*log_flushes));
        log_data = realloc(log_data, (size_t)log_size * 512);
    }
    for (uint32_t i = 0; i < count; i++) {
        log_sectors[disk.written + i] = sector + i;
        log_flushes[disk.written + i] = flushed;
    }
    memcpy(log_data + (size_t)disk.written * 512, buf, count * 512);
    disk.written += count;
    memcpy(disk.data + (uint64_t)sector * 512, buf, count * 512);
    return failed ? BLOCK_ERR_IO : 0;
}

static int disk_flush(struct block_device *dev)
{
    (void)dev;
    if (fails(disk.flushes++, disk.fail_flush))
        return BLOCK_ERR_IO;
    flushed++;
    return 0;
}

static const struct block_ops disk_ops = { disk_read, disk_write, disk_flush };
static struct block_device device = { &disk_ops, NULL, "TEST DISK", "memory", 0 };

/* A blank disk. Its memory is only used where something is written, so it can be large. */
void disk_make(uint32_t sectors);
void disk_make(uint32_t sectors)
{
    if (disk.data)
        munmap(disk.data, (size_t)disk.sectors * 512);
    disk = (struct disk_state){ .sectors = sectors, .fail_read = -1, .fail_write = -1,
                                .fail_flush = -1 };
    disk.data = mmap(NULL, (size_t)sectors * 512, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (disk.data == MAP_FAILED)
        abort();
    device.sectors = sectors;
}

const uint32_t *disk_log_sectors(void);
const uint32_t *disk_log_sectors(void)
{
    return log_sectors;
}

const uint32_t *disk_log_flushes(void);
const uint32_t *disk_log_flushes(void)
{
    return log_flushes;
}

const uint8_t *disk_log_data(void);
const uint8_t *disk_log_data(void)
{
    return log_data;
}

/* ---------- mounting ---------- */

static struct filesystem *mounted;

/* Mounts the disk at "/". Returns NULL or why it did not. */
const char *disk_mount(void);
const char *disk_mount(void)
{
    const char *why = NULL;
    mounted = fat32_open(&device, &why);
    if (mounted && vfs_mount("/", mounted) != 0)
        abort();
    return mounted ? NULL : why;
}

/* The mounted volume, for the functions of fs/fat32/volume.h. */
struct fat_volume *disk_volume(void);
struct fat_volume *disk_volume(void)
{
    return (struct fat_volume *)mounted;
}

int disk_format(const char **why);
int disk_format(const char **why)
{
    return fat32_format_new(&device, why);
}

int disk_space(struct fat32_space *out);
int disk_space(struct fat32_space *out)
{
    return fat32_get_space(mounted, out);
}
