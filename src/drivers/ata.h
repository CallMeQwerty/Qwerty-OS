#ifndef QWERTY_DRIVERS_ATA_H
#define QWERTY_DRIVERS_ATA_H

/* IDE disks on the two legacy channels, read and written with the CPU (PIO) and 28-bit
 * sector numbers, so up to 128 GiB of each. */

/* Finds the disks and registers them as block devices (drivers/block.h). Call once, with
 * interrupts on: the time limits need the timer. */
void ata_init(void);

#endif
