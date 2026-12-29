/* Runs the IDE driver, src/drivers/ata.c, on the host with a simulated channel and two drives.
 * The drives in QEMU answer at once. Here any command can take as long as the test likes, which
 * shows what the driver does with a drive that is still busy when it wants to go on: no command
 * may reach the wrong drive, and no late answer may be taken for that to another command.
 *
 * Each test runs in a process of its own, because the driver has no way to start over. */
#include "arch/x86/io.h"
#include "drivers/ata.h"
#include "drivers/block.h"
#include "drivers/timer.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define SECTORS 1024u                           /* on the larger drive */
#define BSY     0x80
#define RDY     0x40
#define IDLE    (RDY | 0x10)
#define DRQ     0x08
#define ERR     0x01

static unsigned seed;

#define CHECK(ok, ...)                                          \
    do {                                                        \
        if (!(ok)) {                                            \
            printf("      seed %u, line %d: ", seed, __LINE__); \
            printf(__VA_ARGS__);                                \
            printf("\n");                                       \
            exit(1);                                            \
        }                                                       \
    } while (0)

/* ---------- the drives ---------- */

struct drive {
    int present, atapi;
    const char *model;
    uint32_t sectors, largest_block;
    uint32_t base;                              /* the first sector in disk: the ones before it
                                                 * cannot be read or written */
    uint8_t slow_command;                       /* takes slow_ms instead of a moment */
    double slow_ms;
    int slow_one_in;                            /* any command is slow, once in so many */
    double reset_ms;                            /* how long a reset takes, 2 if it is 0 */
    int dead;                                   /* stays busy for ever, even when it is reset */
    int unplugged;                              /* is gone once it has got so many commands */
    double ready_ms;                            /* how long after a reset it is not ready */
    double ready_at;                            /* until then it only takes IDENTIFY */
    uint32_t bad_sector;                        /* one that cannot be read or written, or 0 */
    int offers_bad;                             /* reports the error and wants to go on */

    uint8_t reg[8];                             /* as this drive has them */
    uint8_t status, next_status;                /* after busy_until */
    double busy_until;
    uint32_t block, sector, left;               /* left: to go, this block included */
    int writing;
    uint8_t buffer[128 * 512];
    uint32_t at, end;                           /* in buffer */
    uint8_t disk[SECTORS * 512];
};

static struct drive drives[2];
static double now_ms;
static uint8_t floating = 0xFF;                 /* the status when no drive answers */
/* ATA does not say what a register write does while a drive is busy. Either the busy drive
 * alone misses it, or, as in QEMU, both do if the selected drive is busy. */
static int both_miss;
static uint8_t control;
static double reset_end = -2;                   /* when the last one was over */

uint32_t timer_ticks(void)
{
    return (uint32_t)(now_ms * TIMER_HZ / 1000);
}

void timer_sleep_ms(uint32_t ms)
{
    now_ms += ms;
}

static void settle(struct drive *d)
{
    if ((d->status & BSY) && now_ms >= d->busy_until && !d->dead)
        d->status = d->next_status;
}

static void busy(struct drive *d, double ms, uint8_t next_status)
{
    d->status = BSY;
    d->next_status = next_status;
    d->busy_until = now_ms + ms;
}

static int is_selected(int i)
{
    return drives[i].present && (drives[i].reg[6] >> 4 & 1) == i;
}

/* As it is in the status register: a drive can be idle for a while before it is ready. */
static uint8_t status_of(const struct drive *d)
{
    return now_ms < d->ready_at ? d->status & ~RDY : d->status;
}

static uint8_t read_status(void)
{
    uint8_t status = 0;
    if (!is_selected(0) && !is_selected(1))
        return drives[0].present ? 0 : floating;  /* a master answers for a missing slave */
    for (int i = 0; i < 2; i++) {
        settle(&drives[i]);
        if (is_selected(i))
            status |= status_of(&drives[i]);
    }
    return status;
}

static double answer_time(const struct drive *d, uint8_t command)
{
    if (command == d->slow_command || (d->slow_one_in && rand() % d->slow_one_in == 0))
        return d->slow_ms;
    return 0.5;
}

/* Is the bad sector among the count from sector on? */
static int is_bad(const struct drive *d, uint32_t sector, uint32_t count)
{
    return d->bad_sector && d->bad_sector >= sector && d->bad_sector < sector + count;
}

/* Gets the next block of a transfer ready, or ends it. */
static void next_block(struct drive *d, double ms)
{
    uint32_t n = d->left < d->block ? d->left : d->block;
    d->at = 0;
    d->end = n * 512;
    if (!d->writing && is_bad(d, d->sector, n)) {
        memset(d->buffer, '?', d->end);
        busy(d, ms, IDLE | ERR | (d->offers_bad ? DRQ : 0));
        return;
    }
    if (!d->writing)
        memcpy(d->buffer, d->disk + (d->sector - d->base) * 512, d->end);
    busy(d, ms, IDLE | (n ? DRQ : 0));
}

static void identify(struct drive *d, double ms)
{
    uint8_t *id = d->buffer;
    size_t len = strlen(d->model);
    if (d->atapi) {
        busy(d, ms, IDLE | ERR);
        return;
    }
    memset(id, 0, 512);
    for (size_t i = 0; i < 40; i++)
        id[54 + (i ^ 1)] = (uint8_t)(i < len ? d->model[i] : ' ');
    id[94] = (uint8_t)d->largest_block;
    id[99] = 0x02;                              /* takes sector numbers */
    for (int i = 0; i < 4; i++)
        id[120 + i] = (uint8_t)(d->sectors >> 8 * i);
    id[167] = 0x50;                             /* has FLUSH CACHE */
    d->left = 0;
    d->writing = 0;
    d->at = 0;
    d->end = 512;
    busy(d, ms, IDLE | DRQ);
}

static void command(struct drive *d, uint8_t c)
{
    double ms = answer_time(d, c);
    uint32_t count = d->reg[2] ? d->reg[2] : 256;
    uint32_t sector = d->reg[3] | d->reg[4] << 8 | d->reg[5] << 16 | (d->reg[6] & 15u) << 24;
    int multiple = c == 0xC4 || c == 0xC5;
    if (d->unplugged && --d->unplugged == 0)
        d->present = 0;
    if (now_ms < d->ready_at && c != 0xEC) {
        busy(d, ms, IDLE | ERR);
        return;
    }
    switch (c) {
    case 0xEC:
        identify(d, ms);
        break;
    case 0xC6:
        d->block = d->reg[2];
        busy(d, ms, IDLE);
        break;
    case 0xE7:
        busy(d, ms, IDLE);
        break;
    case 0x20:
    case 0x30:
    case 0xC4:
    case 0xC5:
        if (sector < d->base || sector + count > d->sectors || (multiple && !d->block)) {
            busy(d, ms, IDLE | ERR);
            break;
        }
        if (!multiple)
            d->block = 1;
        d->writing = c == 0x30 || c == 0xC5;
        d->sector = sector;
        d->left = count;
        next_block(d, ms);
        break;
    default:
        busy(d, ms, IDLE | ERR);
    }
}

/* The whole block went through the data register. */
static void block_done(struct drive *d)
{
    uint32_t n = d->end / 512;
    if (!d->left) {                             /* IDENTIFY */
        d->status = IDLE;
        return;
    }
    if (d->writing && is_bad(d, d->sector, n)) {
        d->left -= n;
        busy(d, 0.5, IDLE | ERR | (d->offers_bad && d->left ? DRQ : 0));
        return;
    }
    if (d->writing)
        memcpy(d->disk + (d->sector - d->base) * 512, d->buffer, d->end);
    d->sector += n;
    d->left -= n;
    next_block(d, 0.5);
}

/* ---------- the ports: only the primary channel is there ---------- */

uint8_t inb(uint16_t port)
{
    now_ms += 0.1;                              /* far too long, but it saves waiting */
    if (port == 0x1F7 || port == 0x3F6) {
        CHECK(now_ms - reset_end >= 2, "the status is read %.1f ms after a reset",
              now_ms - reset_end);
        return read_status();
    }
    return 0xFF;
}

void outb(uint16_t port, uint8_t val)
{
    now_ms += 0.1;
    if (port == 0x3F6) {
        for (int i = 0; i < 2 && (val & 4) && !(control & 4); i++) {
            memset(drives[i].reg, 0, sizeof(drives[i].reg));
            drives[i].block = 0;
            busy(&drives[i], drives[i].reset_ms ? drives[i].reset_ms : 2, IDLE);
            drives[i].ready_at = now_ms + drives[i].ready_ms;
        }
        if ((control & 4) && !(val & 4))
            reset_end = now_ms;
        control = val;
        return;
    }
    if (port <= 0x1F0 || port > 0x1F7)
        return;
    int selected[2] = { is_selected(0), is_selected(1) };
    int selected_busy = (selected[0] || selected[1]) && (read_status() & (BSY | DRQ));
    for (int i = 0; i < 2; i++) {
        struct drive *d = &drives[i];
        settle(d);
        if (!d->present || (d->status & (BSY | DRQ)) || (both_miss && selected_busy))
            continue;
        if (port != 0x1F7)
            d->reg[port & 7] = val;
        else if (selected[i])
            command(d, val);
    }
}

/* Moves count words through the data register of the selected drive. The driver must only do
 * that while the drive wants it. */
static void move_words(uint8_t *in, const uint8_t *out, uint32_t count)
{
    CHECK(is_selected(0) != is_selected(1), "data was moved with %s selected",
          is_selected(0) ? "both drives" : "no drive");
    struct drive *d = &drives[is_selected(1)];
    for (uint32_t done = 0, n; done < count * 2; done += n) {
        settle(d);
        CHECK((d->status & (BSY | DRQ)) == DRQ && d->writing == !in,
              "data was moved that %s did not ask for", d->model);
        n = d->end - d->at < count * 2 - done ? d->end - d->at : count * 2 - done;
        if (in)
            memcpy(in + done, d->buffer + d->at, n);
        else
            memcpy(d->buffer + d->at, out + done, n);
        d->at += n;
        if (d->at == d->end)
            block_done(d);
    }
}

void insw(uint16_t port, void *dst, uint32_t count)
{
    CHECK(port == 0x1F0, "insw from port %x", port);
    move_words(dst, NULL, count);
}

void outsw(uint16_t port, const void *src, uint32_t count)
{
    CHECK(port == 0x1F0, "outsw to port %x", port);
    move_words(NULL, src, count);
}

/* ---------- the tests ---------- */

static uint8_t expected[2][SECTORS * 512];

static void add_drive(int i, const char *model, uint32_t sectors, uint32_t largest_block)
{
    drives[i].present = 1;
    drives[i].model = model;
    drives[i].sectors = sectors;
    drives[i].largest_block = largest_block;
    drives[i].status = IDLE;
}

/* The two that most tests use. */
static void add_drives(void)
{
    add_drive(0, "MASTER", SECTORS, 16);
    add_drive(1, "SLAVE", SECTORS / 4, 16);
}

/* The block device of a drive, or NULL. Whatever was registered must be what it says it is. */
static struct block_device *device(int i)
{
    static const char *const locations[] = { "primary master", "primary slave" };
    for (unsigned k = 0; k < block_count(); k++) {
        struct block_device *dev = block_get(k);
        if (strcmp(dev->location, locations[i]) != 0)
            continue;
        CHECK(strcmp(dev->model, drives[i].model) == 0 && dev->sectors == drives[i].sectors,
              "the %s is registered as %s with %u sectors", locations[i], dev->model, dev->sectors);
        return dev;
    }
    return NULL;
}

static void check_disks(const char *when)
{
    for (int i = 0; i < 2; i++)
        for (uint32_t s = 0; s < drives[i].sectors - drives[i].base; s++)
            CHECK(memcmp(drives[i].disk + s * 512, expected[i] + s * 512, 512) == 0,
                  "%s, sector %u of %s is wrong", when, s, drives[i].model);
}

/* A random read or write. Success must mean that all of it is right. An error may leave any part
 * of a write on the disk, but only there. */
static int random_transfer(int i)
{
    static uint8_t buf[BLOCK_MAX_SECTORS * 512];
    struct block_device *dev = device(i);
    uint32_t count = 1 + (uint32_t)rand() % BLOCK_MAX_SECTORS;
    uint32_t base = drives[i].base, len = count * 512;
    uint32_t at = (uint32_t)rand() % (dev->sectors - base - count + 1);
    if (rand() % 20 == 0)
        at = dev->sectors - base - count;
    uint32_t sector = base + at;
    uint8_t *there = expected[i] + at * 512;
    int error, bad = is_bad(&drives[i], sector, count);
    if (rand() % 2) {
        error = block_read(dev, sector, count, buf);
        CHECK(!bad || error, "%s: a bad sector was read", dev->model);
        CHECK(error || memcmp(buf, there, len) == 0, "%s: a read of %u at %u is wrong", dev->model,
              count, sector);
        return error;
    }
    for (uint32_t k = 0; k < len; k++)
        buf[k] = (uint8_t)(rand() >> 8);
    error = block_write(dev, sector, count, buf);
    CHECK(!bad || error, "%s: a bad sector was written", dev->model);
    if (!error)
        memcpy(there, buf, len);
    for (uint32_t s = 0; error && s < count; s++)
        if (memcmp(drives[i].disk + (at + s) * 512, buf + s * 512, 512) == 0)
            memcpy(there + s * 512, buf + s * 512, 512);
    return error;
}

static void test_transfers(void)
{
    static const uint32_t blocks[] = { 0, 1, 2, 8, 16, 128 };
    int which = rand() % 6;
    add_drive(0, "MASTER", SECTORS, blocks[which]);
    add_drive(1, "SLAVE", SECTORS / 4, blocks[(which + 1) % 6]);
    ata_init();
    CHECK(device(0) && device(1), "a drive was not found");
    for (int k = 0; k < 500; k++) {
        int error = random_transfer(k % 2);
        CHECK(!error, "transfer %d: %s", k, block_error_text(error));
    }
    check_disks("after random transfers");
}

/* Finds the drives, which may take so many seconds. */
static void boot(double limit)
{
    double start = now_ms;
    ata_init();
    CHECK(now_ms - start < limit * 1000 + 200, "the boot took %.1f s", (now_ms - start) / 1000);
}

/* Boots with one drive that does not answer as it should. It may be left out, but what is
 * registered must be right, the other drive must be there, and writes must go where they
 * belong. */
static void boot_with_bad_drive(int bad)
{
    static uint8_t buf[8 * 512];
    boot(12);
    for (int i = 0; i < 2; i++) {
        struct block_device *dev = device(i);
        if (!dev)
            continue;
        memset(buf, 'a' + i, sizeof(buf));
        int error = block_write(dev, 100, 8, buf);
        CHECK(!error, "writing to %s: %s", dev->model, block_error_text(error));
        memcpy(expected[i] + 100 * 512, buf, sizeof(buf));
    }
    check_disks("after a write to each drive");
    CHECK(device(!bad), "the drive beside the bad one was not found");
}

static void boot_with_slow_drive(uint8_t command)
{
    int slow = rand() % 2;
    add_drives();
    drives[slow].slow_command = command;
    drives[slow].slow_ms = 900 + rand() % 3000;
    boot_with_bad_drive(slow);
}

static void test_slow_identify(void)
{
    boot_with_slow_drive(0xEC);
}

static void test_slow_set_multiple(void)
{
    boot_with_slow_drive(0xC6);
    CHECK(device(0) && device(1), "the slow drive was left out");
}

/* The master takes seconds to come back from the reset that follows. The slave is well, so it
 * must be found. */
static void test_slow_master(void)
{
    add_drives();
    drives[0].slow_command = 0xEC;
    drives[0].slow_ms = 5000;
    drives[0].reset_ms = 1000 + rand() % 8000;
    boot_with_bad_drive(0);
}

/* Drives that say what they are, but need seconds until they take other commands: at boot, after
 * a reset, and now and then. None may be left out, and no call may fail. */
static void test_slow_to_be_ready(void)
{
    add_drives();
    for (int i = 0; i < 2; i++)
        drives[i].ready_at = drives[i].ready_ms = 1500 + rand() % 8000;
    boot(10);
    CHECK(device(0) && device(1), "a drive was not found");
    for (int k = 0; k < 100; k++) {
        int i = rand() % 2;
        if (k % 10 == 9)
            drives[i].ready_at = now_ms + 3000;
        int error = random_transfer(i);
        CHECK(!error, "transfer %d: %s", k, block_error_text(error));
    }
    check_disks("after drives that were not ready");
}

/* A drive that never answers. It must not hold up the boot for long. The master beside it must
 * work; a slave cannot, because a master that stays busy for ever keeps the bus busy. */
static void test_dead_at_boot(void)
{
    int i = rand() % 2;
    add_drives();
    drives[i].dead = 1;
    drives[i].status = BSY;
    boot(i == 0 ? 12 : 1);
    CHECK(!device(i), "a dead drive was registered");
    CHECK(i == 0 || (device(0) && random_transfer(0) == 0), "the master does not work");
}

/* A drive that answers IDENTIFY and is unplugged with the next command. */
static void test_unplugged_at_boot(void)
{
    int i = rand() % 2;
    add_drives();
    floating = rand() % 2 ? 0xFF : 0x00;
    drives[i].unplugged = 2;
    boot(i == 0 ? 21 : 10);
    CHECK(!device(i), "a drive that is not there any more was registered");
    CHECK(device(!i) && random_transfer(!i) == 0, "the other drive was not found or does not work");
}

/* Sectors that cannot be read or written, reported with and without an offer to go on. The call
 * must fail, and all others must work. */
static void test_bad_sectors(void)
{
    add_drives();
    for (int i = 0; i < 2; i++) {
        drives[i].bad_sector = 1 + (uint32_t)rand() % (drives[i].sectors - 1);
        drives[i].offers_bad = rand() % 2;
    }
    ata_init();
    CHECK(device(0) && device(1), "a drive was not found");
    for (int k = 0; k < 500; k++) {
        double start = now_ms;
        int i = k % 2, error = random_transfer(i);
        CHECK(!error || error == BLOCK_ERR_IO, "transfer %d: %s", k, block_error_text(error));
        CHECK(now_ms - start < 5000, "transfer %d took %.1f s", k, (now_ms - start) / 1000);
        if (error) {                            /* the next one must not suffer from it */
            uint32_t bad = drives[i].bad_sector;
            drives[i].bad_sector = 0;
            error = random_transfer(i);
            CHECK(!error, "after a bad sector: %s", block_error_text(error));
            drives[i].bad_sector = bad;
        }
    }
    check_disks("after transfers with bad sectors");
}

/* The last sectors of disks that need all 28 bits of the sector number. */
static void test_large_disks(void)
{
    add_drives();
    drives[0].sectors = 0x0FFFFFFF;
    drives[1].sectors = 0x05A5A5A5;
    for (int i = 0; i < 2; i++)
        drives[i].base = drives[i].sectors - SECTORS;
    ata_init();
    CHECK(device(0) && device(1), "a drive was not found");
    for (int k = 0; k < 100; k++) {
        int error = random_transfer(k % 2);
        CHECK(!error, "transfer %d: %s", k, block_error_text(error));
    }
    check_disks("after transfers at the end of large disks");
}

/* The drive still has data for a command from before the boot, which is no answer to IDENTIFY. */
static void test_left_over_data(void)
{
    int bad = rand() % 2;
    add_drives();
    memset(drives[bad].buffer, '*', 512);       /* it would pass for a disk */
    drives[bad].end = 512;
    drives[bad].status = IDLE | DRQ;
    boot_with_bad_drive(bad);
}

/* Every fiftieth command takes up to 60 s. */
static void test_slow_commands(void)
{
    int errors = 0;
    add_drives();
    ata_init();
    CHECK(device(0) && device(1), "a drive was not found");
    for (int i = 0; i < 2; i++) {
        drives[i].slow_one_in = 50;
        drives[i].slow_ms = 1000 + rand() % 60000;
    }
    for (int k = 0; k < 300; k++) {
        errors += random_transfer(rand() % 2) != 0;
        check_disks("after a slow command");
    }
    CHECK(errors > 0 || drives[0].slow_ms < 10000 || drives[1].slow_ms < 10000,
          "no command ran into the time limit");
}

/* A drive stops for good or is unplugged. The call must fail in time, and the next one at once. */
static void test_dead_drive(void)
{
    static uint8_t buf[512];
    uint32_t largest_block = rand() % 2 ? 16 : 0;
    add_drive(0, "MASTER", SECTORS, largest_block);
    add_drive(1, "SLAVE", SECTORS / 4, largest_block);
    ata_init();
    int i = rand() % 2, flush = rand() % 2;
    struct block_device *dev = device(i);
    CHECK(dev && random_transfer(i) == 0, "a drive was not found, or does not work");
    if (rand() % 2)
        drives[i].dead = 1;
    else
        drives[i].unplugged = 1;
    double start = now_ms, limit = flush ? 50000 : 30000;
    int error = flush ? block_flush(dev) : block_write(dev, 0, 1, buf);
    CHECK((error == BLOCK_ERR_TIMEOUT || (error == BLOCK_ERR_IO && !drives[i].present)) &&
              now_ms - start < limit + 200,
          "%s after %.1f s", block_error_text(error), (now_ms - start) / 1000);
    start = now_ms;
    error = block_read(dev, 0, 1, buf);
    CHECK(error == BLOCK_ERR_GONE && now_ms - start < 1, "%s after %.1f s", block_error_text(error),
          (now_ms - start) / 1000);
}

/* A drive comes back from a reset only after the driver has given it up. From then on it takes
 * commands again, but none for the other drive may reach it. */
static void test_slow_reset(void)
{
    int i = rand() % 2;
    add_drives();
    ata_init();
    CHECK(device(0) && device(1), "a drive was not found");
    drives[i].slow_command = 0xE7;
    drives[i].slow_ms = 31000;
    drives[i].reset_ms = 10500 + rand() % 20000;
    CHECK(block_flush(device(i)) == BLOCK_ERR_TIMEOUT, "a flush did not run into the time limit");
    for (int k = 0; k < 50; k++)
        random_transfer(!i);
    check_disks("after a slow reset");
}

static void test_slave_alone(void)
{
    static const uint8_t nobody[] = { 0xFF, 0x7F, 0x00 };
    floating = nobody[rand() % 3];
    add_drive(1, "SLAVE", SECTORS / 4, 16);
    ata_init();
    CHECK(device(1) && block_count() == 1, "with %02x on the bus the slave was not found",
          floating);
    CHECK(random_transfer(1) == 0, "it does not work");
    drives[1].slow_command = 0xE7;
    drives[1].slow_ms = 31000;
    CHECK(block_flush(device(1)) == BLOCK_ERR_TIMEOUT, "a flush did not run into the time limit");
    CHECK(random_transfer(1) == 0, "it does not work after a reset");
}

static void test_cd_drive(void)
{
    int cd = rand() % 2;
    add_drives();
    drives[cd].atapi = 1;
    ata_init();
    CHECK(!device(cd) && device(!cd), "a CD drive was taken for a disk, or the disk was not found");
    CHECK(random_transfer(!cd) == 0, "the disk beside it does not work");
}

static void test_no_drives(void)
{
    ata_init();
    CHECK(block_count() == 0, "a drive was found where there is none");
}

/* Runs a test with 40 different seeds, three at a time, half of them with each way to miss a
 * register write. */
static int run(const char *name, void (*test)(void))
{
    int failed = 0, status;
    fflush(stdout);
    for (seed = 0; seed < 40; seed++) {
        if (seed >= 3 && wait(&status) > 0)
            failed += status != 0;
        pid_t pid = fork();
        if (pid == 0) {
            srand(seed);
            both_miss = seed % 2;
            test();
            exit(0);
        }
        failed += pid < 0;
    }
    while (wait(&status) > 0)
        failed += status != 0;
    printf(failed ? "FAIL  %s: %d of %u runs\n" : "ok    %s\n", name, failed, seed);
    return failed;
}

int main(void)
{
    int failed = run("random transfers on two drives", test_transfers);
    failed += run("a drive that is slow to answer IDENTIFY", test_slow_identify);
    failed += run("a drive that is slow to answer SET MULTIPLE", test_slow_set_multiple);
    failed += run("a slave beside a master that is slow to come back", test_slow_master);
    failed += run("drives that are slow to become ready", test_slow_to_be_ready);
    failed += run("a drive that never answers", test_dead_at_boot);
    failed += run("a drive that is unplugged at boot", test_unplugged_at_boot);
    failed += run("sectors that cannot be read or written", test_bad_sectors);
    failed += run("the end of large disks", test_large_disks);
    failed += run("a drive with data left over from before the boot", test_left_over_data);
    failed += run("commands that take up to 60 s", test_slow_commands);
    failed += run("a drive that stops for good", test_dead_drive);
    failed += run("a drive that is slow to come back from a reset", test_slow_reset);
    failed += run("a slave without a master", test_slave_alone);
    failed += run("a CD drive beside a disk", test_cd_drive);
    failed += run("no drives", test_no_drives);
    return failed != 0;
}
