#ifndef QWERTY_KERNEL_MEMORY_H
#define QWERTY_KERNEL_MEMORY_H

#include "kernel/multiboot.h"

#include <stdint.h>

/* Total usable RAM from the boot loader's memory map, in MiB. */
uint32_t memory_usable_mib(const struct multiboot_info *mbi);

#endif
