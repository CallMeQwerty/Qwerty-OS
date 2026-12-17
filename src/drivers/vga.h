#ifndef QWERTY_DRIVERS_VGA_H
#define QWERTY_DRIVERS_VGA_H

#include <stdint.h>

/* Copies the 8x16 font out of VGA memory (256 * 16 bytes). Call while still in text mode. */
void vga_font_load(uint8_t *dst);

#endif
