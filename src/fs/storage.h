#ifndef QWERTY_FS_STORAGE_H
#define QWERTY_FS_STORAGE_H

/* The files on the disks. */

#define STORAGE_PATH "/disk"

/* Mounts the first disk with a FAT32 volume at STORAGE_PATH, which exists only then. Before
 * that, a disk that a script has just made is formatted: fs/fat32/fat32.h says which. Prints
 * nothing; the shell's disks command calls storage_print. Needs the block devices, interrupts
 * and the root file system with the initial files in it, so that none of them goes to a disk. */
void storage_init(void);

/* Prints a line about the files on disk number index: how much space there is, or why it is not
 * mounted. */
void storage_print(unsigned index);

#endif
