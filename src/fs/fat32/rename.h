#ifndef QWERTY_FS_FAT32_RENAME_H
#define QWERTY_FS_FAT32_RENAME_H

#include "fs/fat32/directory.h"
#include "fs/fat32/volume.h"

/* Moves the entry of n from from to to, and updates n->sector and what goes with it. The rest is
 * as rename in struct fs_ops. The entry of replaced becomes that of n, and keeps the spelling of
 * its name. */
int fat_rename(struct fat_volume *v, struct fat_node *n, struct fat_node *from, struct fat_node *to,
               const struct vfs_name *name, struct fat_node *replaced);

/* Finishes the rename that was going on when the last session ended, if there was one. To be
 * called before anything else is done with a volume. A volume without a place to write a rename
 * down becomes read-only. */
void fat_finish_rename(struct fat_volume *v);

#endif
