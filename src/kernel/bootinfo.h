#ifndef QWERTY_KERNEL_BOOTINFO_H
#define QWERTY_KERNEL_BOOTINFO_H

#include "kernel/multiboot.h"

/* What the boot loader reported, kept for code that runs later and has no Multiboot
 * information of its own, such as the System window. */

/* kernel_main calls it first thing, with the information the boot loader passed. */
void bootinfo_save(const struct multiboot_info *mbi);
/* The boot loader's name, or NULL if it gave none. */
const char *bootinfo_loader_name(void);

#endif
