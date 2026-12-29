/* Runs the console, src/kernel/console.c, on the host. Random output, scrolling and clearing go to
 * it and to a simple model, which keeps every line and counts from the start. The two must agree
 * on what is kept, on what the view shows, and on which of its rows have to be repainted. */
#include "drivers/keyboard.h"
#include "drivers/serial.h"
#include "drivers/vga.h"
#include "kernel/console.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUNS  40                                /* consoles to use at random */
#define STEPS 3000                              /* things to do with each */

static uint32_t seed;

#define CHECK(ok)                                                                                  \
    do {                                                                                           \
        if (!(ok)) {                                                                               \
            printf("FAIL  line %d, seed %u: %s\n", __LINE__, seed, #ok);                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static uint32_t rnd(uint32_t below)
{
    static uint32_t x, of;
    if (of != seed) {
        of = seed;
        x = seed * 2654435761u + 1;
    }
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x % below;
}

/* ---------- the devices ---------- */

volatile uint16_t vga_text[VGA_TEXT_ROWS * VGA_TEXT_COLS];
static int vga_row, vga_col;
static char serial_last;
static uint32_t serial_count;

void vga_set_cursor(int row, int col)
{
    vga_row = row;
    vga_col = col;
}

void serial_init(void)
{
}

void serial_putchar(char c)
{
    serial_last = c;
    serial_count++;
}

int serial_getkey(void)
{
    return -1;
}

int keyboard_poll(void)
{
    return -1;
}

int request_pending(void)
{
    return 0;
}

void input_wait(void)
{
}

int keyboard_pending(void)
{
    return 0;
}

/* ---------- the model ---------- */

/* Every line since the last clear, the grid's last. */
#define LINES_MAX 200000
static uint16_t (*lines)[CONSOLE_COLS];
static int count;                               /* of lines */
static int at_row, at_col;                      /* the cursor: a line, and its column */
static int top;                                 /* the first line in view */
static uint8_t color;

static int grid(void)                           /* the grid's first line */
{
    return count - CONSOLE_ROWS;
}

static int oldest(void)                         /* the oldest line that is kept */
{
    return grid() > CONSOLE_KEPT ? grid() - CONSOLE_KEPT : 0;
}

static uint16_t model_cell(char c)
{
    return (uint16_t)((unsigned char)c | color << 8);
}

static void model_add_line(void)
{
    CHECK(count < LINES_MAX);
    for (int i = 0; i < CONSOLE_COLS; i++)
        lines[count][i] = model_cell(' ');
    count++;
}

static void model_clear(void)
{
    count = 0;
    for (int i = 0; i < CONSOLE_ROWS; i++)
        model_add_line();
    at_row = at_col = top = 0;
}

static void model_put(char c)
{
    int at_end = top == grid();
    if (c == '\n') {
        at_row++;
        at_col = 0;
    } else if (c == '\r') {
        at_col = 0;
    } else if (c == '\t') {
        at_col = at_col / 8 * 8 + 8;
    } else if (c == '\b') {
        if (at_col > 0) {
            at_col--;
        } else if (at_row > grid()) {
            at_row--;
            at_col = CONSOLE_COLS - 1;
        }
        lines[at_row][at_col] = model_cell(' ');
    } else {
        lines[at_row][at_col++] = model_cell(c);
    }
    if (at_col >= CONSOLE_COLS) {
        at_row++;
        at_col = 0;
    }
    if (at_row == count)
        model_add_line();
    if (at_end)
        top = grid();
    else if (top < oldest())
        top = oldest();
}

static void model_set_view(int back)
{
    top = grid() - back;
    if (top < oldest())
        top = oldest();
    if (top > grid())
        top = grid();
}

/* ---------- the window ---------- */

/* What the Terminal has on the screen: it repaints only the rows that console_take_dirty names,
 * with the cursor if it is there. */
static uint16_t shown[CONSOLE_ROWS][CONSOLE_COLS];
static int shown_cursor[CONSOLE_ROWS];          /* its column, or -1 */

/* Repaints, and returns how many rows. */
static int repaint(void)
{
    int first, last, row, col;
    if (!console_take_dirty(&first, &last))
        return 0;
    CHECK(first >= 0 && first <= last && last < CONSOLE_ROWS);
    console_cursor(&row, &col);
    for (int r = first; r <= last; r++) {
        console_view_row(r, shown[r]);
        shown_cursor[r] = r == row ? col : -1;
    }
    CHECK(!console_take_dirty(&first, &last));  /* once is enough */
    return last - first + 1;
}

/* The console is what the model is, and the window shows it. */
static void compare(void)
{
    CHECK(console_kept() == grid() - oldest());
    CHECK(console_view() == grid() - top);
    for (int r = 0; r < CONSOLE_ROWS; r++) {
        CHECK(memcmp(shown[r], lines[top + r], sizeof(shown[r])) == 0);
        CHECK(shown_cursor[r] == (top + r == at_row ? at_col : -1));
    }
}

/* The text screen always shows the grid, with the cursor. */
static void compare_vga(void)
{
    for (int r = 0; r < CONSOLE_ROWS; r++)
        for (int c = 0; c < CONSOLE_COLS; c++)
            CHECK(vga_text[r * CONSOLE_COLS + c] == lines[grid() + r][c]);
    CHECK(vga_row == at_row - grid() && vga_col == at_col);
    CHECK(console_kept() == grid() - oldest() && console_view() == 0);
}

/* ---------- the test ---------- */

/* How often the test got to what is easy to get wrong. */
static struct {
    int full;                                   /* output with CONSOLE_KEPT lines kept */
    int pushed;                                 /* a view that fell out of the kept lines */
    int still;                                  /* output below the view, without a repaint */
    int cleared;                                /* a clear while scrolled back */
    int from_vga;                               /* lines kept in text mode, seen afterwards */
} seen;

static void put(char c)
{
    uint32_t before = serial_count;
    console_putchar(c);
    CHECK(serial_count == before + 1 && serial_last == c);
    model_put(c);
}

static void put_random(void)
{
    static const char controls[] = "\n\n\n\r\t\b\b\b";
    if (rnd(8) == 0)
        put(controls[rnd(sizeof(controls) - 1)]);
    else
        put((char)(' ' + rnd(95)));
}

/* Lines of all lengths, some wider than the grid. */
static void put_lines(int n)
{
    while (n--) {
        for (int len = (int)rnd(rnd(10) ? 12 : 170); len > 0; len--)
            put((char)('!' + rnd(94)));
        put('\n');
    }
}

static void clear(void)
{
    console_clear();
    CHECK(serial_last == '\n');                 /* a serial terminal starts a new line */
    model_clear();
}

static void output(void)
{
    int back = console_view(), full = console_kept() == CONSOLE_KEPT, was = top;
    /* Is the whole grid below the view? */
    int below = back >= CONSOLE_ROWS;
    if (below)
        repaint();
    switch (rnd(12)) {
    case 0:
        put_lines((int)rnd(300));
        break;
    case 1:
        put_lines((int)rnd(rnd(8) ? 40 : 2600));
        break;
    case 2:
        put('\n');
        break;
    default:
        for (int n = (int)rnd(60); n > 0; n--)
            put_random();
        break;
    }
    seen.full += full;
    seen.pushed += back > 0 && top != was;
    if (below && top == was) {
        CHECK(repaint() == 0);                  /* nothing in view changed */
        seen.still++;
    }
}

static void scroll_view(void)
{
    static const int steps[] = { 24, -24, 25, -25, 1, -1 };
    int back;
    switch (rnd(8)) {
    case 0:
        back = 0;
        break;
    case 1:                                     /* the oldest lines, and past them */
        back = grid() - oldest() - 2 + (int)rnd(5);
        break;
    case 2:
        back = (int)rnd(CONSOLE_KEPT + 100) - 50;
        break;
    default:
        back = console_view() + steps[rnd(sizeof(steps) / sizeof(steps[0]))];
        break;
    }
    int same = top;
    repaint();
    console_set_view(back);
    model_set_view(back);
    CHECK(repaint() == (top == same ? 0 : CONSOLE_ROWS));
}

static void test_random(void)
{
    for (seed = 1; seed <= RUNS; seed++) {
        /* The first one starts like the kernel, in text mode; the others find there what the last
         * one left. */
        console_use_vga();
        color = VGA_LIGHT_GREY;
        console_set_color(VGA_LIGHT_GREY, VGA_BLACK);
        clear();
        put_lines((int)rnd(rnd(2) ? 60 : 1500));
        compare_vga();
        console_use_memory();
        seen.from_vga += console_kept() > 0;
        repaint();
        compare();
        for (int step = 0; step < STEPS; step++) {
            uint32_t what = rnd(1000);
            if (what < 3) {
                seen.cleared += console_view() > 0;
                clear();
            } else if (what < 5) {              /* back to text mode, and to the desktop */
                console_use_vga();
                model_set_view(0);
                compare_vga();
                put_lines((int)rnd(30));
                compare_vga();
                console_use_memory();
            } else if (what < 50) {
                uint32_t fg = rnd(16), bg = rnd(16);
                color = (uint8_t)(fg | bg << 4);
                console_set_color((uint8_t)fg, (uint8_t)bg);
            } else if (what < 500) {
                scroll_view();
            } else {
                output();
            }
            /* The window is not repainted after every change. */
            if (rnd(3)) {
                repaint();
                compare();
            }
        }
    }
    CHECK(seen.full > 100 && seen.pushed > 100 && seen.still > 100 && seen.cleared > 10 &&
          seen.from_vga > 10);
}

/* The first character of a row of the view. */
static int first_char(int r)
{
    uint16_t cells[CONSOLE_COLS];
    console_view_row(r, cells);
    return cells[0] & 0xFF;
}

/* The numbers around the first line that is kept, and around the first that falls out. */
static void test_limits(void)
{
    seed = 0;
    clear();
    for (int i = 0; i < CONSOLE_ROWS - 1; i++)
        put('\n');
    CHECK(console_kept() == 0);                 /* the grid is full, with the cursor below */
    console_set_view(1);
    CHECK(console_view() == 0);                 /* nowhere to go */
    put('A');
    put('\n');
    CHECK(console_kept() == 1);
    for (int i = 1; i < CONSOLE_KEPT; i++) {
        put((char)('a' + i % 26));
        put('\n');
    }
    CHECK(console_kept() == CONSOLE_KEPT);
    console_set_view(CONSOLE_KEPT + 1);
    model_set_view(CONSOLE_KEPT + 1);
    CHECK(console_view() == CONSOLE_KEPT);
    CHECK(first_char(CONSOLE_ROWS - 1) == 'A');
    repaint();
    compare();
    put('\n');                                  /* one line falls out, and the view moves by one */
    CHECK(console_kept() == CONSOLE_KEPT && console_view() == CONSOLE_KEPT);
    CHECK(first_char(CONSOLE_ROWS - 2) == 'A');
    CHECK(repaint() == CONSOLE_ROWS);
    compare();
}

int main(void)
{
    lines = malloc(sizeof(*lines) * LINES_MAX);
    if (!lines)
        return 1;
    console_init();
    model_clear();
    color = VGA_LIGHT_GREY;
    test_random();
    printf("ok    random output, scrolling and clearing, as in the model\n");
    test_limits();
    printf("ok    the first line that is kept, and the first that falls out\n");
    printf("All console tests passed.\n");
    free(lines);
    return 0;
}
