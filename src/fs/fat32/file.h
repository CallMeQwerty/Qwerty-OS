#ifndef QWERTY_FS_FAT32_FILE_H
#define QWERTY_FS_FAT32_FILE_H

#include "fs/fat32/volume.h"

#include <stdint.h>

/* The contents of files, and the size and the first cluster in their entries. A chain may have
 * more clusters than the size needs, never fewer: it grows before the size in the entry does,
 * and shrinks after it, with a flush in between. Functions return 0 or a VFS_ERR_ code unless they
 * say otherwise. */

/* As read, write and truncate in struct fs_ops. */
int32_t fat_read_file(struct fat_volume *v, struct fat_node *n, uint32_t offset, void *buf,
                      uint32_t len);
int32_t fat_write_file(struct fat_volume *v, struct fat_node *n, uint32_t offset, const void *buf,
                       uint32_t len);
int fat_resize_file(struct fat_volume *v, struct fat_node *n, uint32_t size);

/* Goes along the file's chain, which must have an end and be long enough for the file. A file
 * must pass this before its clusters are freed. */
int fat_check_chain(struct fat_volume *v, struct fat_node *n);

#endif
