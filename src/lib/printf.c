#include "lib/printf.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

enum { LEFT = 1, ZEROS = 2, PLUS = 4, SPACE = 8, ALTERNATE = 16 };

#define LONGEST 100000000                       /* width and precision; a sum of them fits an int */

static const char lower[] = "0123456789abcdef", upper[] = "0123456789ABCDEF";

/* One conversion, such as %-8.3d, and where its output goes. It has to stay small on the stack: a
 * panic prints with this too. */
struct spec {
    format_emit_fn emit;
    void *ctx;
    va_list ap;
    int flags, width;
    int precision;                              /* -1: none */
    size_t size;                                /* of a number, in bytes */
};

/* ---------- output ---------- */

static void repeat(const struct spec *s, char c, int times)
{
    while (times-- > 0)
        s->emit(c, s->ctx);
}

static void emit_text(const struct spec *s, const char *text, int len)
{
    while (len-- > 0)
        s->emit(*text++, s->ctx);
}

/* The length of the text, or max if that is less. With a max below 0 only the NUL counts. */
static int length(const char *text, int max)
{
    int len = 0;
    while (len != max && text[len])
        len++;
    return len;
}

/* prefix, zeros and text, with spaces before or after them up to the width. */
static void emit_field(const struct spec *s, const char *prefix, int zeros, const char *text,
                       int len)
{
    int prefix_len = length(prefix, -1), spaces = s->width - prefix_len - zeros - len;
    if (!(s->flags & LEFT))
        repeat(s, ' ', spaces);
    emit_text(s, prefix, prefix_len);
    repeat(s, '0', zeros);
    emit_text(s, text, len);
    if (s->flags & LEFT)
        repeat(s, ' ', spaces);
}

/* Divides *v by a base of at most 16 and returns the rest. It takes 16 bits at a time, because the
 * i386 has no instruction for 64, and the kernel no function. */
static unsigned divide(uint64_t *v, unsigned base)
{
    uint64_t result = 0;
    uint32_t rest = 0;
    for (int shift = 48; shift >= 0; shift -= 16) {
        uint32_t part = rest << 16 | (uint16_t)(*v >> shift);
        result |= (uint64_t)(part / base) << shift;
        rest = part % base;
    }
    *v = result;
    return rest;
}

/* prefix is a sign, 0x or empty. */
static void emit_number(const struct spec *s, uint64_t v, unsigned base, const char *digits,
                        const char *prefix)
{
    char buf[22];                               /* 64 bits in base 8 */
    int at = sizeof(buf);
    while (v)
        buf[--at] = digits[divide(&v, base)];

    /* The 0 flag asks for as many digits as fit into the width, but a precision counts more. */
    int len = (int)sizeof(buf) - at, wanted = s->precision;
    if (wanted < 0) {
        wanted = (s->flags & (ZEROS | LEFT)) == ZEROS ? s->width - length(prefix, -1) : 1;
        if (wanted < 1)
            wanted = 1;
    }
    if (base == 8 && (s->flags & ALTERNATE) && wanted <= len)
        wanted = len + 1;                       /* # makes a number in base 8 start with a 0 */
    emit_field(s, prefix, wanted > len ? wanted - len : 0, buf + at, len);
}

/* ---------- what stands after the % ---------- */

static int parse_flags(const char **fmt)
{
    static const char names[] = "-0+ #";        /* in the order of the enum */
    int flags = 0;
    for (;; (*fmt)++) {
        int i = 0;
        while (names[i] && names[i] != **fmt)
            i++;
        if (!names[i])
            return flags;
        flags |= 1 << i;
    }
}

/* A width or a precision, cut to LONGEST. A * takes it from the arguments. */
static int parse_number(struct spec *s, const char **fmt)
{
    int n = 0;
    if (**fmt == '*') {
        (*fmt)++;
        n = va_arg(s->ap, int);
        return n > LONGEST ? LONGEST : n < -LONGEST ? -LONGEST : n;
    }
    for (; **fmt >= '0' && **fmt <= '9'; (*fmt)++) {
        n = n * 10 + (**fmt - '0');
        if (n > LONGEST)
            n = LONGEST;
    }
    return n;
}

static size_t parse_size(const char **fmt)
{
    int twice = (*fmt)[0] && (*fmt)[0] == (*fmt)[1];
    size_t size;
    switch (**fmt) {
    case 'h':
        size = twice ? sizeof(char) : sizeof(short);
        break;
    case 'l':
        size = twice ? sizeof(long long) : sizeof(long);
        break;
    case 'j':
        size = sizeof(uint64_t);
        break;
    case 'z':
    case 't':
        size = sizeof(size_t);
        break;
    default:
        return sizeof(int);
    }
    *fmt += twice ? 2 : 1;
    return size;
}

/* The next argument. A char or a short comes as an int, of which only the low bytes count. */
static uint64_t number_arg(struct spec *s, int is_signed)
{
    int unused = 64 - 8 * (int)s->size;
    uint64_t v = s->size > sizeof(int) ? va_arg(s->ap, uint64_t) : va_arg(s->ap, unsigned);
    v <<= unused;
    return is_signed ? (uint64_t)((int64_t)v >> unused) : v >> unused;
}

/* What convert has done with the argument. */
enum converted { PRINTED, SKIPPED, UNKNOWN };

static enum converted convert(struct spec *s, char type)
{
    const char *text;
    uint64_t v;
    char c;

    switch (type) {
    case 'c':
        c = (char)va_arg(s->ap, int);
        emit_field(s, "", 0, &c, 1);
        break;
    case 's':
        text = va_arg(s->ap, const char *);
        if (!text)
            text = "(null)";
        emit_field(s, "", 0, text, length(text, s->precision));
        break;
    case 'd':
    case 'i':
        v = number_arg(s, 1);
        if ((int64_t)v < 0)
            emit_number(s, 0 - v, 10, lower, "-");
        else
            emit_number(s, v, 10, lower, s->flags & PLUS ? "+" : s->flags & SPACE ? " " : "");
        break;
    case 'u':
        emit_number(s, number_arg(s, 0), 10, lower, "");
        break;
    case 'o':
        emit_number(s, number_arg(s, 0), 8, lower, "");
        break;
    case 'x':
        v = number_arg(s, 0);
        emit_number(s, v, 16, lower, v && (s->flags & ALTERNATE) ? "0x" : "");
        break;
    case 'X':
        v = number_arg(s, 0);
        emit_number(s, v, 16, upper, v && (s->flags & ALTERNATE) ? "0X" : "");
        break;
    case 'p':
        s->precision = 8;
        emit_number(s, (uintptr_t)va_arg(s->ap, void *), 16, lower, "0x");
        break;
    case '%':
        s->emit('%', s->ctx);
        break;
    /* Not for us, but the next conversion must find its own argument. */
    case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A':
        (void)va_arg(s->ap, double);            /* needs no FPU: it only goes past it */
        return SKIPPED;
    case 'n':
        (void)va_arg(s->ap, void *);
        return SKIPPED;
    default:
        return UNKNOWN;
    }
    return PRINTED;
}

void vformat(format_emit_fn emit, void *ctx, const char *fmt, va_list ap)
{
    struct spec s = { .emit = emit, .ctx = ctx };
    va_copy(s.ap, ap);
    while (*fmt) {
        if (*fmt != '%') {
            emit(*fmt++, ctx);
            continue;
        }
        const char *start = fmt++;
        s.flags = parse_flags(&fmt);
        s.width = parse_number(&s, &fmt);
        if (s.width < 0) {
            s.flags |= LEFT;
            s.width = -s.width;
        }
        s.precision = -1;
        if (*fmt == '.') {
            fmt++;
            s.precision = parse_number(&s, &fmt);
        }
        s.size = parse_size(&fmt);
        if (!*fmt)                              /* nothing for a lone % at the end */
            break;
        enum converted result = convert(&s, *fmt++);
        if (result == PRINTED)
            continue;
        /* It comes out as it stands in the format. Nobody knows what an unknown letter takes, so
         * the rest does too, or it would read the wrong arguments. */
        int len = result == SKIPPED ? (int)(fmt - start) : length(start, -1);
        emit_text(&s, start, len);
        fmt = start + len;
    }
    va_end(s.ap);
}

/* ---------- strings ---------- */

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
    if (b->len < INT32_MAX)                     /* or it would begin again at 0 one day */
        b->len++;
}

int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    struct sbuf b = { buf, size, 0 };
    vformat(emit_buffer, &b, fmt, ap);
    if (size > 0)
        buf[b.len < size ? b.len : size - 1] = '\0';
    return (int)b.len;
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int len = kvsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return len;
}
