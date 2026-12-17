#include "kernel/console.h"
#include "arch/x86/io.h"

#include <stdarg.h>
#include <stdint.h>

/* ---------- cell grid (VGA text memory or a GUI buffer) ---------- */

static volatile uint16_t *const vga_mem = (volatile uint16_t *)0xB8000;
static volatile uint16_t *cells = (volatile uint16_t *)0xB8000;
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
    uint16_t pos = (uint16_t)(row * CONSOLE_COLS + col);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)(pos >> 8));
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

/* ---------- COM1 serial (38400 8N1) ---------- */

#define COM1 0x3F8

static void serial_init(void)
{
    outb(COM1 + 1, 0x00);                   /* no serial interrupts, we poll */
    outb(COM1 + 3, 0x80);                   /* DLAB on */
    outb(COM1 + 0, 0x03);                   /* divisor 3 -> 38400 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);                   /* DLAB off, 8 bits, no parity, 1 stop */
    outb(COM1 + 2, 0xC7);                   /* enable + clear FIFOs */
    outb(COM1 + 4, 0x03);                   /* DTR + RTS */
}

static void serial_raw(char c)
{
    /* Bounded wait: if the line never drains, drop the byte instead of hanging. */
    for (int i = 0; i < 100000 && !(inb(COM1 + 5) & 0x20); i++)
        ;
    outb(COM1, (uint8_t)c);
}

static void serial_putchar(char c)
{
    if (c == '\n') {
        serial_raw('\r');
        serial_raw('\n');
    } else if (c == '\b') {
        serial_raw('\b');
        serial_raw(' ');
        serial_raw('\b');
    } else {
        serial_raw(c);
    }
}

int serial_read(void)
{
    uint8_t lsr = inb(COM1 + 5);
    if (lsr == 0xFF || !(lsr & 0x01))       /* 0xFF: no UART present */
        return -1;
    return inb(COM1);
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
    serial_raw('\r');
    serial_raw('\n');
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

/* ---------- formatting ---------- */

typedef void (*emit_fn)(char c, void *ctx);

static void emit_uint(emit_fn emit, void *ctx, uint32_t v, unsigned base, int width, char pad)
{
    static const char digits[] = "0123456789abcdef";
    char buf[32];
    int i = 0;

    if (width > (int)sizeof(buf))
        width = sizeof(buf);
    do {
        buf[i++] = digits[v % base];
        v /= base;
    } while (v);
    while (i < width)
        buf[i++] = pad;
    while (i)
        emit(buf[--i], ctx);
}

static void emit_str(emit_fn emit, void *ctx, const char *s)
{
    while (*s)
        emit(*s++, ctx);
}

static void vformat(emit_fn emit, void *ctx, const char *fmt, va_list ap)
{
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            emit(*fmt, ctx);
            continue;
        }
        fmt++;

        char pad = ' ';
        int width = 0;
        if (*fmt == '0') {
            pad = '0';
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');

        switch (*fmt) {
        case 'c':
            emit((char)va_arg(ap, int), ctx);
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            emit_str(emit, ctx, s ? s : "(null)");
            break;
        }
        case 'd':
        case 'i': {
            int n = va_arg(ap, int);
            uint32_t u = (uint32_t)n;
            if (n < 0) {
                emit('-', ctx);
                u = 0u - u;                 /* safe for INT_MIN */
                if (width > 0)
                    width--;
            }
            emit_uint(emit, ctx, u, 10, width, pad);
            break;
        }
        case 'u':
            emit_uint(emit, ctx, va_arg(ap, unsigned), 10, width, pad);
            break;
        case 'x':
            emit_uint(emit, ctx, va_arg(ap, unsigned), 16, width, pad);
            break;
        case 'p':
            emit_str(emit, ctx, "0x");
            emit_uint(emit, ctx, (uint32_t)(uintptr_t)va_arg(ap, void *), 16, 8, '0');
            break;
        case '%':
            emit('%', ctx);
            break;
        case '\0':                          /* lone % at the end */
            fmt--;
            break;
        default:
            emit('%', ctx);
            emit(*fmt, ctx);
            break;
        }
    }
}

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

struct sbuf {
    char *buf;
    size_t size;
    size_t len;
};

static void emit_buffer(char c, void *ctx)
{
    struct sbuf *b = ctx;
    if (b->len + 1 < b->size)
        b->buf[b->len] = c;
    b->len++;
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...)
{
    struct sbuf b = { buf, size, 0 };
    va_list ap;
    va_start(ap, fmt);
    vformat(emit_buffer, &b, fmt, ap);
    va_end(ap);
    if (size > 0)
        buf[b.len < size ? b.len : size - 1] = '\0';
    return (int)b.len;
}
