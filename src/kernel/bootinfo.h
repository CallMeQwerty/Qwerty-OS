#ifndef QWERTY_KERNEL_BOOTINFO_H
#define QWERTY_KERNEL_BOOTINFO_H

#include "kernel/multiboot.h"

#include <stdint.h>

/* What the boot loader reported, kept for code that runs later and has no Multiboot
 * information of its own, such as the System window. */

/* kernel_main calls it first thing, with the physical address that the boot loader passed. Returns
 * the Multiboot information, which stays where it is. Panics if the information, or anything it
 * leads to apart from the modules themselves, is out of the kernel's reach (kernel/phys.h). */
const struct multiboot_info *bootinfo_init(uint32_t info);
/* The boot loader's name, or NULL if it gave none. */
const char *bootinfo_loader_name(void);

#endif
