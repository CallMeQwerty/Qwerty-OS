#include "shell/disktest.h"
#include "arch/x86/cpu.h"
#include "drivers/block.h"
#include "drivers/timer.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "lib/kstring.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

#define BUFFER_SIZE  (BLOCK_MAX_SECTORS * BLOCK_SECTOR_SIZE)
#define GUARD_SIZE   16u                        /* after the buffer: no transfer may touch it */
#define GUARD_BYTE   0xA5
#define LINE_SIZE    16u                        /* of the pattern */
#define PATTERN_MAX  9999u
#define READ_SECTORS 16384u                     /* 8 MiB for the read test */
#define CHECK_RUN    100u                       /* not a run length that the writes use */
#define LISTED_MAX   5u                         /* bad sectors to name */

#define FAIL(...) kprintf("disktest: FAILED: " __VA_ARGS__)

/* Where write puts the pattern, and how many sectors it writes at once. An area that does not
 * fit on the disk is left out; one at the end of the disk is added. */
struct area {
    uint32_t first, count, run;
};

static const struct area areas[] = {
    { 1, 8192, BLOCK_MAX_SECTORS },             /* 4 MiB after the mark */
    { 10000, 300, 1 },
    { 0x10000 - 50, 100, 7 },                   /* where the sector number needs a third byte */
    { 0x1000000 - 50, 100, 100 },               /* and its last four bits, at 8 GiB */
};
#define NUM_AREAS (sizeof(areas) / sizeof(areas[0]))
#define END_AREA  130u                          /* sectors at the end of the disk */

/* Area i of the disk, the one at its end last. Returns 0 if the disk is too small for it. */
static int get_area(const struct block_device *dev, unsigned i, struct area *a)
{
    if (i < NUM_AREAS)
        *a = areas[i];
    else
        *a = (struct area){ dev->sectors - END_AREA, END_AREA, BLOCK_MAX_SECTORS };
    return dev->sectors > END_AREA && a->first < dev->sectors &&
           a->count <= dev->sectors - a->first;
}

/* Each sector is 32 lines of text, "<pattern> <sector in hex> <line in hex>", so a sector or
 * a part of one in the wrong place shows, and the image can be checked from outside too. */
static void fill(uint8_t *buf, uint32_t sector, uint32_t count, unsigned pattern)
{
    char line[LINE_SIZE + 1];
    for (uint32_t i = 0; i < count * (BLOCK_SECTOR_SIZE / LINE_SIZE); i++, buf += LINE_SIZE) {
        ksnprintf(line, sizeof(line), "%04u %07x %02x\n", pattern,
                  sector + i / (BLOCK_SECTOR_SIZE / LINE_SIZE),
                  i % (BLOCK_SECTOR_SIZE / LINE_SIZE));
        memcpy(buf, line, LINE_SIZE);
    }
}

static int guard_intact(const uint8_t *buf)
{
    for (uint32_t i = 0; i < GUARD_SIZE; i++)
        if (buf[BUFFER_SIZE + i] != GUARD_BYTE)
            return 0;
    return 1;
}

/* The requests that must be refused without reaching the disk. Writes are tried only if
 * may_write is set, on a test disk: if one got through, it could destroy data. */
static int check_limits(struct block_device *dev, uint8_t *buf, int may_write)
{
    const struct {
        uint32_t sector, count;
        int error;
    } bad[] = {
        { dev->sectors, 1, BLOCK_ERR_RANGE },
        { dev->sectors - 1, 2, BLOCK_ERR_RANGE },
        { 0xFFFFFFFFu, 2, BLOCK_ERR_RANGE },    /* the sum wraps around to 1 */
        { 0, 0, BLOCK_ERR_INVALID },
        { 0, BLOCK_MAX_SECTORS + 1, BLOCK_ERR_INVALID },
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        if (block_read(dev, bad[i].sector, bad[i].count, buf) != bad[i].error ||
            (may_write && block_write(dev, bad[i].sector, bad[i].count, buf) != bad[i].error)) {
            FAIL("%u sectors from %u were not refused\n", bad[i].count, bad[i].sector);
            return 0;
        }
    }
    irq_disable();
    int error = block_read(dev, 0, 1, buf);
    irq_enable();
    if (error != BLOCK_ERR_INVALID) {
        FAIL("a read with interrupts off was not refused\n");
        return 0;
    }
    kprintf("disktest: requests past the end refused\n");
    return 1;
}

/* Reads the sectors of a run that failed one by one, to find the bad ones, and names the first
 * few. Returns how many are bad, or 0 if the disk stopped answering. */
static uint32_t find_bad(struct block_device *dev, uint8_t *buf, uint32_t sector, uint32_t count,
                         uint32_t listed)
{
    uint32_t bad = 0;
    for (uint32_t s = sector; s < sector + count; s++) {
        int error = block_read(dev, s, 1, buf);
        if (error == BLOCK_ERR_TIMEOUT || error == BLOCK_ERR_GONE)
            return 0;
        if (error && listed + bad++ < LISTED_MAX)
            kprintf("disktest: sector %u: %s\n", s, block_error_text(error));
    }
    return bad;
}

/* Reads the first 8 MiB and the last sector. Changes nothing. */
static int read_test(struct block_device *dev, uint8_t *buf)
{
    uint32_t sectors = dev->sectors < READ_SECTORS ? dev->sectors : READ_SECTORS;
    uint32_t bad = 0;
    int error;

    if (!check_limits(dev, buf, 0))
        return 0;
    uint32_t start = timer_ticks();
    for (uint32_t s = 0, run; s < sectors; s += run) {
        run = sectors - s < BLOCK_MAX_SECTORS ? sectors - s : BLOCK_MAX_SECTORS;
        error = block_read(dev, s, run, buf);
        if (error == BLOCK_ERR_IO) {
            uint32_t found = find_bad(dev, buf, s, run, bad);
            bad += found;
            if (found)
                continue;
        }
        if (error) {
            FAIL("reading sectors %u to %u: %s\n", s, s + run - 1, block_error_text(error));
            return 0;
        }
    }
    uint32_t ms = (timer_ticks() - start) * (1000 / TIMER_HZ);
    error = block_read(dev, dev->sectors - 1, 1, buf);
    if (error) {
        FAIL("reading the last sector: %s\n", block_error_text(error));
        return 0;
    }
    if (bad) {
        FAIL("%u of the first %u sectors cannot be read\n", bad, sectors);
        return 0;
    }
    kprintf("disktest: read %u KiB in %u ms\n", sectors / 2, ms);
    return 1;
}

static int is_test_disk(struct block_device *dev, uint8_t *buf)
{
    int error = block_read(dev, 0, 1, buf);
    if (error)
        FAIL("reading sector 0: %s\n", block_error_text(error));
    else if (memcmp(buf, DISKTEST_MARK, strlen(DISKTEST_MARK)) != 0)
        kprintf("disktest: this is not a test disk, so nothing was written or checked\n");
    else
        return 1;
    return 0;
}

static int write_test(struct block_device *dev, uint8_t *buf, unsigned pattern)
{
    struct area a;
    if (!check_limits(dev, buf, 1))
        return 0;
    for (unsigned i = 0; i <= NUM_AREAS; i++) {
        if (!get_area(dev, i, &a))
            continue;
        for (uint32_t done = 0, run; done < a.count; done += run) {
            run = a.count - done < a.run ? a.count - done : a.run;
            fill(buf, a.first + done, run, pattern);
            int error = block_write(dev, a.first + done, run, buf);
            if (error) {
                FAIL("writing sectors %u to %u: %s\n", a.first + done, a.first + done + run - 1,
                     block_error_text(error));
                return 0;
            }
        }
    }
    int error = block_flush(dev);
    if (error) {
        FAIL("flushing the disk's cache: %s\n", block_error_text(error));
        return 0;
    }
    /* Only now, because a write is not finished before the flush. */
    for (unsigned i = 0; i <= NUM_AREAS; i++)
        if (get_area(dev, i, &a))
            kprintf("disktest: wrote sectors %u to %u, pattern %04u\n", a.first,
                    a.first + a.count - 1, pattern);
    return 1;
}

static int check_test(struct block_device *dev, uint8_t *buf, unsigned pattern)
{
    uint8_t expected[BLOCK_SECTOR_SIZE];
    struct area a;
    for (unsigned i = 0; i <= NUM_AREAS; i++) {
        if (!get_area(dev, i, &a))
            continue;
        for (uint32_t done = 0, run; done < a.count; done += run) {
            run = a.count - done < CHECK_RUN ? a.count - done : CHECK_RUN;
            int error = block_read(dev, a.first + done, run, buf);
            if (error) {
                FAIL("reading sectors %u to %u: %s\n", a.first + done, a.first + done + run - 1,
                     block_error_text(error));
                return 0;
            }
            for (uint32_t s = 0; s < run; s++) {
                fill(expected, a.first + done + s, 1, pattern);
                if (memcmp(buf + s * BLOCK_SECTOR_SIZE, expected, BLOCK_SECTOR_SIZE) != 0) {
                    FAIL("sector %u does not hold pattern %04u\n", a.first + done + s, pattern);
                    return 0;
                }
            }
        }
        kprintf("disktest: sectors %u to %u hold pattern %04u\n", a.first, a.first + a.count - 1,
                pattern);
    }
    return 1;
}

/* Copies the next word of *args and moves *args past it. A word that is too long is cut off,
 * and then matches nothing. */
static void next_word(const char **args, char *word, size_t size)
{
    size_t len = 0;
    while (**args == ' ')
        (*args)++;
    for (; **args && **args != ' '; (*args)++)
        if (len + 1 < size)
            word[len++] = **args;
    word[len] = '\0';
}

void disktest(const char *args)
{
    char disk[8], action[8], number[8];
    unsigned index, pattern = 0;
    next_word(&args, disk, sizeof(disk));
    next_word(&args, action, sizeof(action));
    next_word(&args, number, sizeof(number));
    int write = strcmp(action, "write") == 0, check = strcmp(action, "check") == 0;

    if (parse_uint(disk, &index) || *args || (*action && !write && !check) ||
        (*action && (parse_uint(number, &pattern) || pattern > PATTERN_MAX))) {
        kprintf("usage: disktest <disk> [write|check <pattern, 0 to %u>]\n", PATTERN_MAX);
        return;
    }
    struct block_device *dev = block_get(index);
    if (!dev) {
        kprintf("disktest: there is no disk %u (try 'disks')\n", index);
        return;
    }
    uint8_t *buf = kmalloc(BUFFER_SIZE + GUARD_SIZE);
    if (!buf) {
        kprintf("disktest: out of memory\n");
        return;
    }
    memset(buf + BUFFER_SIZE, GUARD_BYTE, GUARD_SIZE);

    int passed;
    if (!*action)
        passed = read_test(dev, buf);
    else
        passed = is_test_disk(dev, buf) &&
                 (write ? write_test(dev, buf, pattern) : check_test(dev, buf, pattern));
    if (!guard_intact(buf))
        FAIL("a read went past the end of its buffer\n");
    else if (passed)
        kprintf("disktest: passed\n");
    kfree(buf);
}
