#include "drivers/block.h"
#include "arch/x86/cpu.h"
#include "kernel/mutex.h"

#include <stddef.h>
#include <stdint.h>

static struct block_device *devices[BLOCK_MAX_DEVICES];
static unsigned device_count;

/* One for all disks: two drives on an IDE channel share its registers, and could not work at the
 * same time either. */
static struct mutex lock = MUTEX("disks", MUTEX_DISKS);

const char *block_error_text(int error)
{
    switch (error) {
    case 0:
        return "no error";
    case BLOCK_ERR_INVALID:
        return "invalid request";
    case BLOCK_ERR_RANGE:
        return "past the end of the disk";
    case BLOCK_ERR_IO:
        return "the disk reported an error";
    case BLOCK_ERR_TIMEOUT:
        return "the disk did not answer in time";
    case BLOCK_ERR_GONE:
        return "the disk has stopped answering";
    default:
        return "unknown error";
    }
}

int block_register(struct block_device *dev)
{
    if (device_count == BLOCK_MAX_DEVICES)
        return -1;
    devices[device_count++] = dev;
    return 0;
}

struct block_device *block_get(unsigned index)
{
    return index < device_count ? devices[index] : NULL;
}

unsigned block_count(void)
{
    return device_count;
}

/* With interrupts off the timer stands still, and with it the drivers' time limits. It also
 * means that an interrupt handler is calling, perhaps in the middle of another transfer. */
static int check_request(const struct block_device *dev, uint32_t sector, uint32_t count)
{
    if (!irq_enabled() || count == 0 || count > BLOCK_MAX_SECTORS)
        return BLOCK_ERR_INVALID;
    /* Subtracts instead of adding: sector + count can wrap around. */
    if (sector >= dev->sectors || count > dev->sectors - sector)
        return BLOCK_ERR_RANGE;
    return 0;
}

int block_read(struct block_device *dev, uint32_t sector, uint32_t count, void *buf)
{
    int error = check_request(dev, sector, count);
    if (error)
        return error;
    MUTEX_HOLD(&lock);
    return dev->ops->read(dev, sector, count, buf);
}

int block_write(struct block_device *dev, uint32_t sector, uint32_t count, const void *buf)
{
    int error = check_request(dev, sector, count);
    if (error)
        return error;
    MUTEX_HOLD(&lock);
    return dev->ops->write(dev, sector, count, buf);
}

int block_flush(struct block_device *dev)
{
    if (!irq_enabled())
        return BLOCK_ERR_INVALID;
    MUTEX_HOLD(&lock);
    return dev->ops->flush(dev);
}
