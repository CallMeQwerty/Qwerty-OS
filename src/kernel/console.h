#ifndef QWERTY_KERNEL_CONSOLE_H
#define QWERTY_KERNEL_CONSOLE_H

#include <stdint.h>

#define CONSOLE_COLS 80
#define CONSOLE_ROWS 25
#define CONSOLE_KEPT 1000                       /* lines kept above the grid, at most */

enum vga_color {
    VGA_BLACK, VGA_BLUE, VGA_GREEN, VGA_CYAN, VGA_RED, VGA_MAGENTA, VGA_BROWN,
    VGA_LIGHT_GREY, VGA_DARK_GREY, VGA_LIGHT_BLUE, VGA_LIGHT_GREEN,
    VGA_LIGHT_CYAN, VGA_LIGHT_RED, VGA_LIGHT_MAGENTA, VGA_YELLOW, VGA_WHITE,
};

/* An 80x25 grid of VGA-style cells (char | attribute << 8). At boot the grid is
 * the VGA text screen; the GUI moves it to memory and draws it in a window. The
 * lines that scroll out at its top are kept, the last CONSOLE_KEPT of them.
 * All output is mirrored to the COM1 serial port.
 *
 * Any thread may print, but no interrupt handler. What one call prints stays together. The color
 * is the console's, not the thread's. */
void console_init(void);
/* Empties the grid, and forgets the kept lines. */
void console_clear(void);
void console_set_color(uint8_t fg, uint8_t bg);
void console_putchar(char c);
void console_write(const char *s);
/* Prints what a program wrote, which can be any bytes. One that is neither text nor '\n', '\r',
 * '\t' or '\b' becomes a '?': it could start an escape sequence in the terminal at the other end of
 * the serial port. */
void console_write_bytes(const char *bytes, uint32_t len);

/* Formatted output to the console; lib/printf.h lists the formats. */
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* ---- used by the GUI ---- */
void console_use_memory(void);              /* moves the text screen into memory */
void console_use_vga(void);                 /* back to the VGA text screen */

/* The view: CONSOLE_ROWS lines in a row, of the kept ones and the grid. It starts at the end,
 * where it shows the grid. Scrolled back, it stays on its lines while new ones come in below;
 * once they fall out of the kept ones, it stays on the oldest that are left. console_clear
 * returns it to the end. Only the GUI scrolls it: the VGA text screen always shows the grid. */
int  console_kept(void);                    /* how many lines are kept now */
int  console_view(void);                    /* how many lines back the view is, 0 at the end */
void console_set_view(int back);            /* as far back as there are lines, or to the end */
void console_move_view(int lines);          /* further back by that many, or forward if negative */
/* Copies the cells of one row of the view, and says where the cursor is in it. The cursor's row is
 * CONSOLE_ROWS or more while the cursor is below the view. What another thread prints between two
 * of these calls is in the next console_take_dirty. */
void console_view_row(int row, uint16_t cells[CONSOLE_COLS]);
void console_cursor(int *row, int *col);
/* The rows of the view that changed since the last call. Returns 0 if none did. */
int  console_take_dirty(int *first_row, int *last_row);
/* Called by console_flush(), e.g. to repaint the screen before a panic halts. */
void console_set_flush_hook(void (*hook)(void));
void console_flush(void);

#endif
