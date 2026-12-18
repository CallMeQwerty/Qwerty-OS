#ifndef QWERTY_KERNEL_MEMORY_H
#define QWERTY_KERNEL_MEMORY_H

#include "kernel/multiboot.h"

#include <stdint.h>

/* Usable RAM as the boot loader reports it, split at 4 GiB: without PAE the kernel can
 * use only the RAM below. Both are 0 if the boot loader reported no memory. */
struct memory_usable {
    uint32_t below_4g_kib;
    uint32_t above_4g_kib;
};

/* Sums the usable (type 1) entries of the Multiboot memory map, or takes mem_lower +
 * mem_upper if there is no map. Every byte counts, also in a frame that an entry covers
 * only in part, so the page frame allocator's total can come out a little lower. */
void memory_usable(const struct multiboot_info *mbi, struct memory_usable *u);

/* kib in tenths of a MiB, rounded down: 3145212 KiB is 30714, shown as 3071.4 MiB.
 * Everything that shows memory in MiB uses it, so the same amount reads the same
 * everywhere. */
uint32_t memory_mib_tenths(uint32_t kib);

#endif
