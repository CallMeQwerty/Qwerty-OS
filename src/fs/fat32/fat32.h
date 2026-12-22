#ifndef QWERTY_FS_FAT32_FAT32_H
#define QWERTY_FS_FAT32_FAT32_H

#include <stdint.h>

/* The FAT32 file system on a disk, for vfs_mount. docs/architecture/fat32.md describes it.
 *
 * Every change goes to the disk before the call returns, in an order that keeps the volume
 * sound after each single sector: closing QEMU's window can lose space, but never damages a
 * file. Nothing on the disk is trusted. What makes no sense gives VFS_ERR_DAMAGED, and from
 * then on the volume is read-only. */

struct block_device;
struct filesystem;

/* The text with which the first sector of a new disk starts; the rest of that sector is zero.
 * Only the scripts that make disk images write it (tools/make-disk.sh, run-windows.ps1). */
#define FAT32_NEW_DISK "QWERTY OS NEW DISK: FORMAT ME AS FAT32\n"

/* Finds the FAT32 volume on dev, in a partition or on the whole disk. Returns the file system,
 * or NULL and in *why the reason, as words that fit after "not mounted: ". */
struct filesystem *fat32_open(struct block_device *dev, const char **why);

/* Formats a new disk, one whose first sector is FAT32_NEW_DISK and zeros and nothing else.
 * Returns 1 if it did, 0 if dev is not a new disk, which it then has not touched, and -1 and
 * *why if the disk could not be read or formatted. The mark is replaced last, so formatting that
 * was interrupted starts again. */
int fat32_format_new(struct block_device *dev, const char **why);

struct fat32_space {
    uint32_t kib, free_kib;
    const char *read_only;                      /* why nothing can be written, or NULL */
};

/* The space on a mounted volume. Counting it reads the whole FAT the first time. Returns 0 or a
 * VFS_ERR_ code; read_only is right in both cases. */
int fat32_get_space(struct filesystem *fs, struct fat32_space *out);

#endif
