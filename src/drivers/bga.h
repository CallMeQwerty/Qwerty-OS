#ifndef QWERTY_DRIVERS_BGA_H
#define QWERTY_DRIVERS_BGA_H

#include <stdint.h>

/* Bochs Graphics Adapter: the display of QEMU (-vga std), Bochs and VirtualBox.
 * Sets linear framebuffer video modes through two I/O ports. */

/* Is an adapter with 32-bit color support present? */
int      bga_detect(void);
/* Switches to width x height x bpp with the linear framebuffer on. Returns 1 on
 * success; otherwise the adapter is switched off again. */
int      bga_set_mode(int width, int height, int bpp);
/* Pixels per scanline in memory, which can exceed the visible width. */
int      bga_virtual_width(void);
/* Physical address of the linear framebuffer. */
uint32_t bga_framebuffer(void);

#endif
