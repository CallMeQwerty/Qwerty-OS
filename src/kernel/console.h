#ifndef QWERTY_KERNEL_CONSOLE_H
#define QWERTY_KERNEL_CONSOLE_H

#include <stddef.h>
#include <stdint.h>

#define CONSOLE_COLS 80
#define CONSOLE_ROWS 25

enum vga_color {
    VGA_BLACK, VGA_BLUE, VGA_GREEN, VGA_CYAN, VGA_RED, VGA_MAGENTA, VGA_BROWN,
    VGA_LIGHT_GREY, VGA_DARK_GREY, VGA_LIGHT_BLUE, VGA_LIGHT_GREEN,
    VGA_LIGHT_CYAN, VGA_LIGHT_RED, VGA_LIGHT_MAGENTA, VGA_YELLOW, VGA_WHITE,
};

/* An 80x25 grid of VGA-style cells (char | attribute << 8). At boot the grid is
 * the VGA text screen; the GUI swaps in a memory buffer it draws in a window.
 * All output is mirrored to the COM1 serial port. */
void console_init(void);
void console_clear(void);
void console_set_color(uint8_t fg, uint8_t bg);
void console_putchar(char c);
void console_write(const char *s);
/* Blocks (halting the CPU between interrupts) until a key arrives from the
 * PS/2 keyboard or the serial port. */
char console_getchar(void);

/* Supports %c %s %d %i %u %x %p %% with an optional 0 flag and width (e.g. %08x). */
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* Same formats into buf; always NUL-terminates. Returns the untruncated length. */
int ksnprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

/* ---- used by the GUI ---- */
void console_use_buffer(uint16_t *buf);     /* copies the text screen into buf */
void console_use_vga(void);                 /* back to the VGA text screen */
const volatile uint16_t *console_cells(void);
void console_cursor(int *row, int *col);
/* Rows changed since the last call. Returns 0 if nothing changed. */
int  console_take_dirty(int *first_row, int *last_row);
/* Called by console_flush(), e.g. to repaint the screen before a panic halts. */
void console_set_flush_hook(void (*hook)(void));
void console_flush(void);

#endif
