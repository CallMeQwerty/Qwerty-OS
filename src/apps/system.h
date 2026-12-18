#ifndef QWERTY_APPS_SYSTEM_H
#define QWERTY_APPS_SYSTEM_H

#include "gui/wm.h"
#include "kernel/multiboot.h"

/* The System window: usable, used and free memory, the screen mode, the uptime, the
 * clock and the boot loader's name. */

/* Remembers the boot loader's name from the Multiboot information, for the window to
 * show. Until it is called, the window shows "unknown". */
void system_set_boot_info(const struct multiboot_info *mbi);
/* Opens the System window, or returns it if it is open already. NULL if the heap is out
 * of memory. */
struct window *system_open(void);

#endif
