#ifndef QWERTY_TESTS_HOST_VGA_H
#define QWERTY_TESTS_HOST_VGA_H

#include <stdint.h>

/* Takes the place of src/drivers/vga.h in the host tests: the test has the text screen. */

#define VGA_TEXT_COLS   80
#define VGA_TEXT_ROWS   25
#define VGA_TEXT_MEMORY vga_text

extern volatile uint16_t vga_text[VGA_TEXT_ROWS * VGA_TEXT_COLS];

void vga_set_cursor(int row, int col);

#endif
