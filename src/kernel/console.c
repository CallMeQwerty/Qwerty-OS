#include "kernel/console.h"
#include "drivers/keyboard.h"
#include "drivers/serial.h"
#include "drivers/vga.h"
#include "lib/printf.h"

#include <stdarg.h>
#include <stdint.h>

_Static_assert(CONSOLE_COLS == VGA_TEXT_COLS && CONSOLE_ROWS == VGA_TEXT_ROWS,
               "the console grid is copied to and from the VGA text screen");

/* ---------- cell grid (VGA text memory or a GUI buffer) ---------- */

static volatile uint16_t *const vga_mem = VGA_TEXT_MEMORY;
static volatile uint16_t *cells = VGA_TEXT_MEMORY;
static int on_vga = 1;
static int row, col;
static uint8_t attr = VGA_LIGHT_GREY | (VGA_BLACK << 4);
static int dirty_first = CONSOLE_ROWS, dirty_last = -1;
static void (*flush_hook)(void);

static inline uint16_t cell(char c)
{
    return (uint16_t)(unsigned char)c | (uint16_t)attr << 8;
}

static void mark_dirty(int first, int last)
{
    if (first < dirty_first)
        dirty_first = first;
    if (last > dirty_last)
        dirty_last = last;
}

static void update_cursor(void)
{
    if (!on_vga) {
        mark_dirty(row, row);               /* the GUI draws the cursor */
        return;
    }
    vga_set_cursor(row, col);
}

static void scroll(void)
{
    for (int i = 0; i < (CONSOLE_ROWS - 1) * CONSOLE_COLS; i++)
        cells[i] = cells[i + CONSOLE_COLS];
    for (int i = (CONSOLE_ROWS - 1) * CONSOLE_COLS; i < CONSOLE_ROWS * CONSOLE_COLS; i++)
        cells[i] = cell(' ');
    row = CONSOLE_ROWS - 1;
    mark_dirty(0, CONSOLE_ROWS - 1);
}

static void screen_putchar(char c)
{
    mark_dirty(row, row);                   /* old cursor position */
    switch (c) {
    case '\n':
        col = 0;
        row++;
        break;
    case '\r':
        col = 0;
        break;
    case '\b':                              /* move back and erase */
        if (col > 0) {
            col--;
        } else if (row > 0) {
            row--;
            col = CONSOLE_COLS - 1;
        }
        cells[row * CONSOLE_COLS + col] = cell(' ');
        break;
    case '\t':
        col = (col + 8) & ~7;
        if (col >= CONSOLE_COLS) {
            col = 0;
            row++;
        }
        break;
    default:
        cells[row * CONSOLE_COLS + col] = cell(c);
        if (++col >= CONSOLE_COLS) {
            col = 0;
            row++;
        }
        break;
    }
    if (row >= CONSOLE_ROWS)
        scroll();
    update_cursor();
}

/* ---------- console ---------- */

void console_init(void)
{
    serial_init();
    console_clear();
}

void console_clear(void)
{
    for (int i = 0; i < CONSOLE_COLS * CONSOLE_ROWS; i++)
        cells[i] = cell(' ');
    row = col = 0;
    mark_dirty(0, CONSOLE_ROWS - 1);
    update_cursor();
    serial_putchar('\n');                   /* a terminal cannot be cleared: start a new line */
}

void console_set_color(uint8_t fg, uint8_t bg)
{
    attr = (uint8_t)((fg & 0x0F) | (bg & 0x0F) << 4);
}

void console_putchar(char c)
{
    screen_putchar(c);
    serial_putchar(c);
}

void console_write(const char *s)
{
    while (*s)
        console_putchar(*s++);
}

char console_getchar(void)
{
    for (;;) {
        int c = keyboard_poll();
        if (c < 0)
            c = serial_getkey();
        if (c >= 0)
            return (char)c;

        /* sti takes effect after the next instruction, so no IRQ can slip in
         * between the check and hlt. The 100 Hz timer wakes us to poll serial. */
        __asm__ volatile ("cli");
        if (!keyboard_pending())
            __asm__ volatile ("sti; hlt");
        else
            __asm__ volatile ("sti");
    }
}

void console_use_buffer(uint16_t *buf)
{
    for (int i = 0; i < CONSOLE_COLS * CONSOLE_ROWS; i++)
        buf[i] = vga_mem[i];
    cells = buf;
    on_vga = 0;
    mark_dirty(0, CONSOLE_ROWS - 1);
}

void console_use_vga(void)
{
    if (on_vga)
        return;
    for (int i = 0; i < CONSOLE_COLS * CONSOLE_ROWS; i++)
        vga_mem[i] = cells[i];
    cells = vga_mem;
    on_vga = 1;
    update_cursor();
}

const volatile uint16_t *console_cells(void)
{
    return cells;
}

void console_cursor(int *r, int *c)
{
    *r = row;
    *c = col;
}

int console_take_dirty(int *first_row, int *last_row)
{
    if (dirty_last < dirty_first)
        return 0;
    *first_row = dirty_first;
    *last_row = dirty_last;
    dirty_first = CONSOLE_ROWS;
    dirty_last = -1;
    return 1;
}

void console_set_flush_hook(void (*hook)(void))
{
    flush_hook = hook;
}

void console_flush(void)
{
    if (flush_hook)
        flush_hook();
}

/* ---------- kprintf ---------- */

static void emit_console(char c, void *ctx)
{
    (void)ctx;
    console_putchar(c);
}

void kprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vformat(emit_console, 0, fmt, ap);
    va_end(ap);
}
