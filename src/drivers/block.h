#ifndef QWERTY_DRIVERS_BLOCK_H
#define QWERTY_DRIVERS_BLOCK_H

#include <stdint.h>

/* Block devices: what a file system knows of a disk. A driver fills in a struct block_device
 * for each disk it finds and registers it; file systems and the shell call the functions
 * below and never the driver.
 *
 * Every call returns 0 or a negative BLOCK_ERR_ code and never panics. It returns only when
 * the disk is done, so the desktop stands still that long. BLOCK_MAX_SECTORS keeps that short:
 * whoever moves more calls again for each piece. Interrupts stay on meanwhile, so the clock
 * runs and keys and mouse movements are queued.
 *
 * There is no lock: interrupt handlers must not use block devices. */

#define BLOCK_SECTOR_SIZE 512u
#define BLOCK_MAX_SECTORS 128u                  /* in one call: 64 KiB, FAT32's largest cluster */
#define BLOCK_MAX_DEVICES 4u

enum block_error {
    BLOCK_ERR_INVALID = -1,                     /* no sectors, too many, or interrupts are off */
    BLOCK_ERR_RANGE = -2,                       /* past the end of the disk */
    BLOCK_ERR_IO = -3,                          /* the disk reported an error */
    BLOCK_ERR_TIMEOUT = -4,                     /* the disk did not answer in time */
    BLOCK_ERR_GONE = -5,                        /* it stopped answering earlier, for good */
};

/* Words for a person, without a capital or a full stop. Never NULL. */
const char *block_error_text(int error);

struct block_device;

/* What a driver implements. The functions below have checked the arguments already. */
struct block_ops {
    int (*read)(struct block_device *dev, uint32_t sector, uint32_t count, void *buf);
    int (*write)(struct block_device *dev, uint32_t sector, uint32_t count, const void *buf);
    int (*flush)(struct block_device *dev);
};

struct block_device {
    const struct block_ops *ops;
    void *driver_data;                          /* the driver's own */
    const char *model;
    const char *location;                       /* where it is attached: "primary master" */
    uint32_t sectors;                           /* of BLOCK_SECTOR_SIZE bytes */
};

/* Adds a disk, which must stay valid for good. Returns 0, or -1 if the table is full. */
int block_register(struct block_device *dev);
/* The disks in the order they were found, 0 to block_count() - 1. NULL for any other index. */
struct block_device *block_get(unsigned index);
unsigned block_count(void);

/* Reads or writes count sectors, 1 to BLOCK_MAX_SECTORS, from sector on. buf holds
 * count * BLOCK_SECTOR_SIZE bytes, at any address.
 *
 * A write that returns 0 has been accepted by the disk, all of it: nothing stays behind in the
 * kernel, so it survives a reboot, and QEMU being closed.
 *
 * After BLOCK_ERR_INVALID and BLOCK_ERR_RANGE nothing happened. After any other error a read
 * leaves buf undefined, and a write may have changed some of the sectors, but no others. */
int block_read(struct block_device *dev, uint32_t sector, uint32_t count, void *buf);
int block_write(struct block_device *dev, uint32_t sector, uint32_t count, const void *buf);
/* Has the disk write out its own cache, where an accepted write may still be. Once this
 * returns 0, everything written before it also survives a power cut. It can take many times
 * as long as a small write, so call it where that matters, not after every write. */
int block_flush(struct block_device *dev);

#endif
