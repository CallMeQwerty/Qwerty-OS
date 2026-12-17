#include "lib/printf.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

static void emit_uint(format_emit_fn emit, void *ctx, uint32_t v, unsigned base, int width, char pad)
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

static void emit_str(format_emit_fn emit, void *ctx, const char *s)
{
    while (*s)
        emit(*s++, ctx);
}

void vformat(format_emit_fn emit, void *ctx, const char *fmt, va_list ap)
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
