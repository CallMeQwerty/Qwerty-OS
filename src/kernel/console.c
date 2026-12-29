#include "kernel/console.h"
#include "arch/x86/cpu.h"
#include "drivers/input.h"
#include "drivers/keyboard.h"
#include "drivers/serial.h"
#include "drivers/vga.h"
#include "kernel/mutex.h"
#include "kernel/request.h"
#include "lib/printf.h"

#include <stdarg.h>
#include <stdint.h>

_Static_assert(CONSOLE_COLS == VGA_TEXT_COLS && CONSOLE_ROWS == VGA_TEXT_ROWS,
               "the console grid is copied to and from the VGA text screen");

/* Two locks, because the serial port is slow: a character takes a quarter of a millisecond, and
 * more if the other end does not read. output is held for all of a kprintf, so that the lines of
 * two threads do not mix, and for the serial port. grid is held for one character, and protects
 * everything up to the console functions below. The desktop needs only that one to paint the
 * Terminal, so it never waits for the serial port. */
static struct mutex output = MUTEX("console output", MUTEX_OUTPUT);
static struct mutex grid = MUTEX("console grid", MUTEX_GRID);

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

static void clear_grid(void)
{
    MUTEX_HOLD(&grid);
    for (int r = 0; r < CONSOLE_ROWS; r++)
        blank_line(r);
    row = col = 0;
    kept = view = 0;
    mark_all_dirty();
    update_cursor();
}

void console_clear(void)
{
    MUTEX_HOLD(&output);
    clear_grid();
    serial_putchar('\n');                   /* a terminal cannot be cleared: start a new line */
}

void console_set_color(uint8_t fg, uint8_t bg)
{
    MUTEX_HOLD(&grid);
    attr = (uint8_t)((fg & 0x0F) | (bg & 0x0F) << 4);
}

/* With output held. */
static void put(char c)
{
    mutex_lock(&grid);
    screen_putchar(c);
    mutex_unlock(&grid);
    serial_putchar(c);
}

void console_putchar(char c)
{
    MUTEX_HOLD(&output);
    put(c);
}

void console_write(const char *s)
{
    MUTEX_HOLD(&output);
    while (*s)
        put(*s++);
}

int console_getkey(void)
{
    int c = keyboard_poll();
    if (c < 0)
        c = serial_getkey();
    if (c >= 0)
        return (char)c;

    uint32_t flags = irq_save();
    if (!keyboard_pending() && !request_pending())
        input_wait();                       /* a tick at most, to poll the serial port */
    irq_restore(flags);
    return -1;
}

void console_use_memory(void)
{
    MUTEX_HOLD(&grid);
    if (!on_vga)
        return;
    for (int r = 0; r < CONSOLE_ROWS; r++)
        copy_line(ring_line(r), line_cells(r));
    on_vga = 0;
    mark_all_dirty();
}

void console_use_vga(void)
{
    MUTEX_HOLD(&grid);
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

/* The caller holds grid. */
static void set_view(int back)
{
    back = back < 0 ? 0 : back > kept ? kept : back;
    if (back == view)
        return;
    view = back;
    mark_all_dirty();
}

void console_set_view(int back)
{
    MUTEX_HOLD(&grid);
    set_view(back);
}

void console_move_view(int lines)
{
    MUTEX_HOLD(&grid);                      /* what is printed also moves it */
    set_view(view + lines);
}

void console_view_row(int r, uint16_t cells[CONSOLE_COLS])
{
    MUTEX_HOLD(&grid);
    const volatile uint16_t *line = line_cells(r - view);
    for (int i = 0; i < CONSOLE_COLS; i++)
        cells[i] = line[i];
}

void console_cursor(int *r, int *c)
{
    MUTEX_HOLD(&grid);
    *r = row + view;
    *c = col;
}

int console_take_dirty(int *first_row, int *last_row)
{
    MUTEX_HOLD(&grid);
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
    put(c);
}

void kprintf(const char *fmt, ...)
{
    MUTEX_HOLD(&output);
    va_list ap;
    va_start(ap, fmt);
    vformat(emit_console, 0, fmt, ap);
    va_end(ap);
}
