#include "kernel/console.h"
#include "arch/x86/cpu.h"
#include "drivers/keyboard.h"
#include "drivers/serial.h"
#include "drivers/vga.h"
#include "lib/printf.h"

#include <stdarg.h>
#include <stdint.h>

_Static_assert(CONSOLE_COLS == VGA_TEXT_COLS && CONSOLE_ROWS == VGA_TEXT_ROWS,
               "the console grid is copied to and from the VGA text screen");

/* ---------- lines: the grid and what scrolled out above it ---------- */

/* A ring of lines. The grid is the CONSOLE_ROWS lines from grid_top on, and the kept lines are
 * those before it, so scrolling only moves grid_top on by one and copies nothing. While the
 * grid is on the VGA text screen, its lines in the ring are unused. */
#define RING_LINES (CONSOLE_KEPT + CONSOLE_ROWS)
static volatile uint16_t ring[RING_LINES][CONSOLE_COLS];
static int grid_top, kept;

static volatile uint16_t *const vga_mem = VGA_TEXT_MEMORY;
static int on_vga = 1;
static int row, col;                            /* the cursor, in the grid */
static uint8_t attr = VGA_LIGHT_GREY | (VGA_BLACK << 4);
static int view;                                /* how many lines back the view is */
static int dirty_first = CONSOLE_ROWS, dirty_last = -1;     /* rows of the view */
static void (*flush_hook)(void);

/* The line of the ring for row r of the grid, or for a kept one: -1 is the last, -kept the
 * oldest. CONSOLE_ROWS is the line that the grid gets next. */
static volatile uint16_t *ring_line(int r)
{
    int i = grid_top + r;
    if (i < 0)
        i += RING_LINES;
    else if (i >= RING_LINES)
        i -= RING_LINES;
    return ring[i];
}

/* The same, on the VGA text screen if the grid is there. */
static volatile uint16_t *line_cells(int r)
{
    return on_vga && r >= 0 ? vga_mem + r * CONSOLE_COLS : ring_line(r);
}

static inline uint16_t cell(char c)
{
    return (uint16_t)(unsigned char)c | (uint16_t)attr << 8;
}

static void copy_line(volatile uint16_t *to, const volatile uint16_t *from)
{
    for (int i = 0; i < CONSOLE_COLS; i++)
        to[i] = from[i];
}

static void blank_line(int r)
{
    volatile uint16_t *cells = line_cells(r);
    for (int i = 0; i < CONSOLE_COLS; i++)
        cells[i] = cell(' ');
}

/* Row r of the grid changed: the view shows it that much further down, if at all. */
static void mark_dirty(int r)
{
    r += view;
    if (r >= CONSOLE_ROWS)
        return;
    if (r < dirty_first)
        dirty_first = r;
    if (r > dirty_last)
        dirty_last = r;
}

static void mark_all_dirty(void)
{
    dirty_first = 0;
    dirty_last = CONSOLE_ROWS - 1;
}

static void update_cursor(void)
{
    if (!on_vga) {
        mark_dirty(row);                    /* the GUI draws the cursor */
        return;
    }
    vga_set_cursor(row, col);
}

/* The grid's first line becomes the last kept one. With CONSOLE_KEPT of them, the oldest falls
 * out, and its place in the ring is the grid's new last line. */
static void scroll(void)
{
    if (on_vga) {
        copy_line(ring_line(0), vga_mem);
        for (int r = 0; r < CONSOLE_ROWS - 1; r++)
            copy_line(line_cells(r), line_cells(r + 1));
        blank_line(CONSOLE_ROWS - 1);
    } else {
        blank_line(CONSOLE_ROWS);           /* first, so that no panic finds old text in it */
    }
    grid_top = (grid_top + 1) % RING_LINES;
    if (kept < CONSOLE_KEPT)
        kept++;
    row = CONSOLE_ROWS - 1;

    if (view > 0 && view < CONSOLE_KEPT)
        view++;                             /* the same lines, one further back: no change */
    else
        mark_all_dirty();                   /* at the end, or the oldest line was in view */
}

static void screen_putchar(char c)
{
    mark_dirty(row);                        /* old cursor position */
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
        line_cells(row)[col] = cell(' ');
        break;
    case '\t':
        col = (col + 8) & ~7;
        if (col >= CONSOLE_COLS) {
            col = 0;
            row++;
        }
        break;
    default:
        line_cells(row)[col] = cell(c);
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
    for (int r = 0; r < CONSOLE_ROWS; r++)
        blank_line(r);
    row = col = 0;
    kept = view = 0;
    mark_all_dirty();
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
        irq_disable();
        if (!keyboard_pending())
            irq_enable_and_halt();
        else
            irq_enable();
    }
}

void console_use_memory(void)
{
    if (!on_vga)
        return;
    for (int r = 0; r < CONSOLE_ROWS; r++)
        copy_line(ring_line(r), line_cells(r));
    on_vga = 0;
    mark_all_dirty();
}

void console_use_vga(void)
{
    if (on_vga)
        return;
    on_vga = 1;
    for (int r = 0; r < CONSOLE_ROWS; r++)
        copy_line(line_cells(r), ring_line(r));
    view = 0;
    update_cursor();
}

int console_kept(void)
{
    return kept;
}

int console_view(void)
{
    return view;
}

void console_set_view(int back)
{
    back = back < 0 ? 0 : back > kept ? kept : back;
    if (back == view)
        return;
    view = back;
    mark_all_dirty();
}

const volatile uint16_t *console_view_row(int r)
{
    return line_cells(r - view);
}

void console_cursor(int *r, int *c)
{
    *r = row + view;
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
