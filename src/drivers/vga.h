#ifndef QWERTY_DRIVERS_VGA_H
#define QWERTY_DRIVERS_VGA_H

#include "kernel/phys.h"

#include <stdint.h>

/* The VGA text mode the boot loader leaves us in: 80x25 cells of
 * char | attribute << 8, with a blinking hardware cursor. */
#define VGA_TEXT_COLS   80
#define VGA_TEXT_ROWS   25
#define VGA_TEXT_MEMORY ((volatile uint16_t *)(KERNEL_OFFSET + 0xB8000))

void vga_set_cursor(int row, int col);

/* Copies the 8x16 font out of VGA memory (256 * 16 bytes). Call while still in text mode. */
void vga_font_load(uint8_t *dst);

#endif
