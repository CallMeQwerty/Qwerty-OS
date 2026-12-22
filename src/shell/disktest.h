#ifndef QWERTY_SHELL_DISKTEST_H
#define QWERTY_SHELL_DISKTEST_H

/* The shell's disktest command: checks a disk through drivers/block.h.
 *
 *   disktest <disk>              reads only, so it is safe on every disk
 *   disktest <disk> write <n>    writes pattern n, 0 to 9999, in several places
 *   disktest <disk> check <n>    checks that pattern n is there, also after a restart
 *
 * write and check work only on a test disk, one whose first sector starts with the line
 * DISKTEST_MARK. Nothing in Qwerty OS writes that line, and no partition table or file system
 * starts with it, so write cannot damage a disk that holds data. */

#define DISKTEST_MARK "QWERTY OS TEST DISK\n"

void disktest(const char *args);

#endif
