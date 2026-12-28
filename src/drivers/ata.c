#include "drivers/ata.h"
#include "arch/x86/io.h"
#include "drivers/block.h"
#include "drivers/timer.h"

#include <stdint.h>

/* ATA disks on the legacy IDE channels, in PIO mode: the CPU moves every word through the data
 * register. The commands and the order of the register accesses follow ATA/ATAPI-6 (T13/1410D).
 *
 * The drives' interrupts are off and the driver polls the status. The CPU's interrupts stay on:
 * a drive waits for as long as the CPU is away, between any two words. Every wait ends after a
 * time limit, and a drive that ran into one is reset, so the next command finds it idle. */

/* Registers, from the channel's I/O base. */
#define REG_DATA     0
#define REG_COUNT    2
#define REG_LBA_LOW  3                          /* sector number bits 0-7 */
#define REG_LBA_MID  4                          /* bits 8-15 */
#define REG_LBA_HIGH 5                          /* bits 16-23 */
#define REG_DEVICE   6                          /* bits 24-27, and which drive */
#define REG_STATUS   7                          /* read */
#define REG_COMMAND  7                          /* write */

/* The control port: reads as the status, too. */
#define CONTROL_NIEN 0x02                       /* no interrupts from the drives */
#define CONTROL_SRST 0x04                       /* resets both drives while it is set */

#define DEVICE_LBA   0xE0                       /* sector numbers, not cylinders and heads */
#define DEVICE_SLAVE 0x10

#define STATUS_ERR 0x01
#define STATUS_DRQ 0x08                         /* the drive wants to move data */
#define STATUS_DF  0x20                         /* drive fault */
#define STATUS_RDY 0x40                         /* a disk that is there and takes commands */
#define STATUS_BSY 0x80                         /* the other bits mean nothing while it is set */

#define CMD_READ_SECTORS   0x20                 /* one sector for each wait */
#define CMD_WRITE_SECTORS  0x30
#define CMD_READ_MULTIPLE  0xC4                 /* a block of sectors for each wait */
#define CMD_WRITE_MULTIPLE 0xC5
#define CMD_SET_MULTIPLE   0xC6                 /* sets the size of that block */
#define CMD_FLUSH_CACHE    0xE7
#define CMD_IDENTIFY       0xEC

#define SECTOR_WORDS  (BLOCK_SECTOR_SIZE / 2)
#define LBA28_SECTORS 0x10000000u               /* 128 GiB */

/* Words of the IDENTIFY data. */
#define ID_GENERAL         0
#define ID_MODEL           27                   /* to 46, two characters in each */
#define ID_MULTIPLE        47                   /* low byte: the largest block, or 0 */
#define ID_CAPABILITIES    49
#define ID_LBA28_SECTORS   60                   /* and 61 */
#define ID_COMMAND_SETS    83
#define ID_SECTOR_SIZE     106
#define MODEL_WORDS        20
#define GENERAL_NOT_ATA    0x8000
#define CAPABILITIES_LBA   0x0200
#define VALID_MASK         0xC000               /* words 83 and 106 count only if these two */
#define VALID              0x4000               /* bits are 01 */
#define COMMAND_SETS_FLUSH 0x1000
#define SECTOR_SIZE_LARGE  0x1000               /* logical sectors of more than 512 bytes */

/* Time limits in milliseconds. A disk that had stopped spinning needs several seconds for its
 * first sector, and writing out a full cache can take longer still. IDENTIFY needs no spinning
 * disk, and a drive that hangs must not hold up the boot for long. */
#define IDENTIFY_LIMIT_MS 1000u
#define COMMAND_LIMIT_MS  10000u
#define FLUSH_LIMIT_MS    30000u

struct channel {
    uint16_t io;
    uint16_t control;
};

struct drive {
    struct block_device block;
    const struct channel *channel;
    uint8_t select;                             /* 0 or DEVICE_SLAVE */
    uint8_t max_block;                          /* sectors in a block, at most */
    uint8_t block_sectors;                      /* 1: without the MULTIPLE commands */
    int has_flush;
    int gone;                                   /* did not come back from a reset */
    char model[MODEL_WORDS * 2 + 1];
};

static const struct channel channels[2] = { { 0x1F0, 0x3F6 }, { 0x170, 0x376 } };
static const char *const locations[4] = { "primary master", "primary slave", "secondary master",
                                          "secondary slave" };
static struct drive drives[4];                  /* in the order of locations[] */

/* A drive needs 400 ns before its status is valid after a command, a change of drive or a
 * block of data. Reading a port takes at least 100 ns. */
static void delay_400ns(const struct channel *c)
{
    for (int i = 0; i < 4; i++)
        inb(c->control);
}

/* Waits until the drive is not busy, and ready too if ready is STATUS_RDY and not 0. Returns its
 * status, or -1 after the time limit. */
static int wait_idle(const struct channel *c, uint8_t ready, uint32_t limit_ms)
{
    uint32_t start = timer_ticks();
    delay_400ns(c);
    for (;;) {
        /* The time first: other threads can run in between, and a drive that was done before
         * they ran is not late. */
        int late = timer_ticks() - start > limit_ms * TIMER_HZ / 1000;
        uint8_t status = inb(c->control);
        if ((status & (STATUS_BSY | ready)) == ready)
            return status;
        if (late)
            return -1;
    }
}

/* Selects a drive and waits as wait_idle does, until it can take a command. STATUS_DRQ in the
 * status means that something is left over from an earlier one.
 *
 * A drive that is busy may miss the device register, and then the next command would go to the
 * wrong drive, or to both. So the register is written again once nothing is busy. It has to be
 * written before the first wait too: the drive selected until now may not exist, and then the
 * status means nothing. */
static int select_drive(const struct channel *c, uint8_t device, uint8_t ready, uint32_t limit_ms)
{
    outb(c->io + REG_DEVICE, device);
    int status = wait_idle(c, 0, limit_ms);
    if (status < 0 || (status & STATUS_DRQ))
        return status;
    outb(c->io + REG_DEVICE, device);
    return wait_idle(c, ready, limit_ms);
}

/* Has the drive move its largest block of sectors at a time instead of one, which is several
 * times faster in QEMU. A drive that cannot do it, or refuses, stays at one. Returns 0 if the
 * drive does not answer, or not as it should: it may still be busy, and the caller has to reset
 * the channel or give up the drive. */
static int set_block(struct drive *d)
{
    const struct channel *c = d->channel;
    d->block_sectors = 1;
    int status = select_drive(c, DEVICE_LBA | d->select, STATUS_RDY, COMMAND_LIMIT_MS);
    if (status < 0 || (status & STATUS_DRQ))
        return 0;
    if (d->max_block <= 1)
        return 1;
    outb(c->io + REG_COUNT, d->max_block);
    outb(c->io + REG_COMMAND, CMD_SET_MULTIPLE);
    status = wait_idle(c, STATUS_RDY, COMMAND_LIMIT_MS);
    if (status < 0 || (status & STATUS_DRQ))
        return 0;
    if (!(status & (STATUS_ERR | STATUS_DF)))
        d->block_sectors = d->max_block;
    return 1;
}

/* Resets both drives of the channel, which ends whatever they were doing. A drive that does
 * not answer even then is not used again, so that later calls do not wait for it. */
static void reset(const struct channel *c)
{
    outb(c->control, CONTROL_NIEN | CONTROL_SRST);
    timer_sleep_ms(1);                          /* 5 us are enough */
    outb(c->control, CONTROL_NIEN);
    timer_sleep_ms(10);                         /* 2 ms before the first look at the status */

    for (int i = 0; i < 4; i++)
        if (drives[i].channel == c && !drives[i].gone)
            drives[i].gone = !set_block(&drives[i]);
}

/* Resets the channel after a drive did not answer as it should at boot. A master must be back
 * before the slave is asked: they share the bus, and a slave that is well would be left out. */
static void reset_at_boot(const struct channel *c, uint8_t select)
{
    reset(c);
    if (select != DEVICE_SLAVE)
        wait_idle(c, 0, COMMAND_LIMIT_MS);
}

/* Ends a command that went wrong; status is the drive's, or -1 if the wait for it ran out. A
 * drive that reported an error is idle again, unless it still wants to move data. */
static int fail(const struct drive *d, int status)
{
    if (status < 0 || (status & STATUS_DRQ) || !(status & (STATUS_ERR | STATUS_DF)))
        reset(d->channel);
    return status < 0 ? BLOCK_ERR_TIMEOUT : BLOCK_ERR_IO;
}

/* Selects the drive and gives it a command. Returns 0 or an error. */
static int start(const struct drive *d, uint8_t command, uint32_t sector, uint32_t count)
{
    const struct channel *c = d->channel;
    if (d->gone)
        return BLOCK_ERR_GONE;
    int status = select_drive(c, (uint8_t)(DEVICE_LBA | d->select | ((sector >> 24) & 0x0F)),
                              STATUS_RDY, COMMAND_LIMIT_MS);
    if (status < 0 || (status & STATUS_DRQ))
        return fail(d, status);
    outb(c->io + REG_COUNT, (uint8_t)count);
    outb(c->io + REG_LBA_LOW, (uint8_t)sector);
    outb(c->io + REG_LBA_MID, (uint8_t)(sector >> 8));
    outb(c->io + REG_LBA_HIGH, (uint8_t)(sector >> 16));
    outb(c->io + REG_COMMAND, command);
    return 0;
}

/* Waits until the drive is ready for the next block of data (drq is STATUS_DRQ), or done with
 * the command (0). Returns 0 or an error. The status must say that a drive is there: without one
 * it can read as 0. */
static int wait_step(const struct drive *d, uint8_t drq, uint32_t limit_ms)
{
    int status = wait_idle(d->channel, 0, limit_ms);
    if (status < 0 ||
        (status & (STATUS_ERR | STATUS_DF | STATUS_DRQ | STATUS_RDY)) != (drq | STATUS_RDY))
        return fail(d, status);
    return 0;
}

/* The size of the next block, in sectors, when left of them are still to go. */
static uint32_t next_block(const struct drive *d, uint32_t left)
{
    return left < d->block_sectors ? left : d->block_sectors;
}

static int ata_read(struct block_device *dev, uint32_t sector, uint32_t count, void *buf)
{
    const struct drive *d = dev->driver_data;
    uint8_t *p = buf;
    uint8_t command = d->block_sectors > 1 ? CMD_READ_MULTIPLE : CMD_READ_SECTORS;
    int error = start(d, command, sector, count);
    while (count > 0 && !error) {
        error = wait_step(d, STATUS_DRQ, COMMAND_LIMIT_MS);
        if (!error) {
            uint32_t n = next_block(d, count);
            insw(d->channel->io + REG_DATA, p, n * SECTOR_WORDS);
            p += n * BLOCK_SECTOR_SIZE;
            count -= n;
        }
    }
    return error ? error : wait_step(d, 0, COMMAND_LIMIT_MS);
}

static int ata_write(struct block_device *dev, uint32_t sector, uint32_t count, const void *buf)
{
    const struct drive *d = dev->driver_data;
    const uint8_t *p = buf;
    uint8_t command = d->block_sectors > 1 ? CMD_WRITE_MULTIPLE : CMD_WRITE_SECTORS;
    int error = start(d, command, sector, count);
    while (count > 0 && !error) {
        error = wait_step(d, STATUS_DRQ, COMMAND_LIMIT_MS);
        if (!error) {
            uint32_t n = next_block(d, count);
            outsw(d->channel->io + REG_DATA, p, n * SECTOR_WORDS);
            p += n * BLOCK_SECTOR_SIZE;
            count -= n;
        }
    }
    return error ? error : wait_step(d, 0, COMMAND_LIMIT_MS);
}

/* A drive without the command is older than ATA-5; there is no way to ask it. */
static int ata_flush(struct block_device *dev)
{
    const struct drive *d = dev->driver_data;
    if (!d->has_flush)
        return d->gone ? BLOCK_ERR_GONE : 0;
    int error = start(d, CMD_FLUSH_CACHE, 0, 0);
    return error ? error : wait_step(d, 0, FLUSH_LIMIT_MS);
}

static const struct block_ops ata_ops = { ata_read, ata_write, ata_flush };

/* Asks the drive what it is. Returns 1 if it is a disk this driver can use, 0 if it is not or
 * there is no drive, and -1 if it did not answer as it should. It may do so later, so the
 * channel must be reset then. */
static int identify(const struct channel *c, uint8_t select, uint16_t *id)
{
    int status = select_drive(c, DEVICE_LBA | select, 0, IDENTIFY_LIMIT_MS);
    if (status < 0 || (status & STATUS_DRQ))
        return -1;
    outb(c->io + REG_COMMAND, CMD_IDENTIFY);
    status = wait_idle(c, 0, IDENTIFY_LIMIT_MS);
    if (status == 0)                            /* a master answers so for a missing slave */
        return 0;
    if (status < 0 || !(status & (STATUS_ERR | STATUS_DF | STATUS_DRQ)))
        return -1;
    if (status & (STATUS_ERR | STATUS_DF))      /* an ATAPI drive (a CD-ROM) refuses */
        return status & STATUS_DRQ ? -1 : 0;
    insw(c->io + REG_DATA, id, SECTOR_WORDS);

    if ((id[ID_GENERAL] & GENERAL_NOT_ATA) || !(id[ID_CAPABILITIES] & CAPABILITIES_LBA))
        return 0;
    return (id[ID_SECTOR_SIZE] & (VALID_MASK | SECTOR_SIZE_LARGE)) != (VALID | SECTOR_SIZE_LARGE);
}

/* Two characters in each word, the first in the high byte, padded with spaces. */
static void copy_model(char *model, const uint16_t *words)
{
    int len = 0;
    for (int i = 0; i < MODEL_WORDS * 2; i++) {
        char ch = (char)(i % 2 ? words[i / 2] : words[i / 2] >> 8);
        model[i] = ch >= ' ' && ch <= '~' ? ch : ' ';
        if (model[i] != ' ')
            len = i + 1;
    }
    model[len] = '\0';
}

void ata_init(void)
{
    uint16_t id[SECTOR_WORDS];

    for (int i = 0; i < 4; i++) {
        const struct channel *c = &channels[i / 2];
        struct drive *d = &drives[i];
        uint8_t select = i % 2 ? DEVICE_SLAVE : 0;

        outb(c->control, CONTROL_NIEN);
        outb(c->io + REG_DEVICE, DEVICE_LBA | select);
        delay_400ns(c);
        if (inb(c->io + REG_STATUS) == 0xFF)    /* nothing drives the bus */
            continue;
        int found = identify(c, select, id);
        if (found < 0)
            reset_at_boot(c, select);
        if (found <= 0)
            continue;
        uint32_t sectors = id[ID_LBA28_SECTORS] | (uint32_t)id[ID_LBA28_SECTORS + 1] << 16;
        if (sectors == 0)
            continue;
        if (sectors > LBA28_SECTORS)            /* or the first sectors would be hit instead */
            sectors = LBA28_SECTORS;

        copy_model(d->model, &id[ID_MODEL]);
        d->channel = c;
        d->select = select;
        d->max_block = id[ID_MULTIPLE] & 0xFF;
        d->gone = !set_block(d);                /* may take longer: the disk is there */
        if (d->gone) {
            reset_at_boot(c, select);
            continue;
        }
        d->has_flush = (id[ID_COMMAND_SETS] & (VALID_MASK | COMMAND_SETS_FLUSH)) ==
                       (VALID | COMMAND_SETS_FLUSH);
        d->block = (struct block_device){ &ata_ops, d, d->model, locations[i], sectors };
        block_register(&d->block);              /* cannot fail: it has room for four */
    }
}
