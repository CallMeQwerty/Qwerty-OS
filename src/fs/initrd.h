#ifndef QWERTY_FS_INITRD_H
#define QWERTY_FS_INITRD_H

#include "kernel/multiboot.h"

#include <stdint.h>

/* Unpacks the initial files into "/", which must be mounted: the first ustar archive among the
 * modules that the boot loader loaded. Then gives the archive's memory back. The files leave
 * at least keep_free bytes of page frames for whatever starts next, unless there were fewer to
 * begin with.
 *
 * No module is not an error, and then "/" stays as it is. Prints nothing if all went well, else
 * what went wrong; whatever could be unpacked is there. */
void initrd_unpack(const struct multiboot_info *mbi, uint32_t keep_free);

#endif
