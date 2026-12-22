#ifndef QWERTY_GUI_GUI_H
#define QWERTY_GUI_GUI_H

#include "kernel/multiboot.h"

#include <stdint.h>

/* How much of the kernel heap the desktop needs to start, or 0 without a display adapter. */
uint32_t gui_heap_bytes(void);

/* Switches to graphics (display_start) and runs the desktop forever. Returns, still in text
 * mode, only if it cannot: 0 if there is no display adapter, -1 if there is one but it could
 * not be used (the framebuffer could not be mapped, the heap had no back buffer, or the mode
 * switch failed). */
int gui_run(const struct multiboot_info *mbi);

#endif
