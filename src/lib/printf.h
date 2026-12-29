#ifndef QWERTY_LIB_PRINTF_H
#define QWERTY_LIB_PRINTF_H

#include <stdarg.h>
#include <stddef.h>

/* The kernel's printf. It knows %c %s %d %i %u %x %X %o %p %% as C has them, with the flags - 0 + #
 * and space, a width, a precision, and hh h l ll j z t. %p always has 8 digits, and a string that
 * is NULL is "(null)". A width or a precision of more than 100 million is cut to that.
 *
 * There is no floating point and no %n: these come out as they stand in the format, and their
 * argument is left out. From a letter that it does not know on, all of the format comes out like
 * that and no argument is read, because nobody knows what the letter takes. gcc accepts two more
 * without a warning: the L of %Lf is such a letter, and %ls and %lc ignore the l, because there are
 * no wide characters.
 *
 * The formatter hands each character to an emit function, so one engine serves every destination:
 * the console (kprintf), strings (ksnprintf) and whatever comes next. */

typedef void (*format_emit_fn)(char c, void *ctx);

void vformat(format_emit_fn emit, void *ctx, const char *fmt, va_list ap);

/* Formats into buf; always NUL-terminates. Returns the untruncated length, at most INT32_MAX. */
int ksnprintf(char *buf, size_t size, const char *fmt, ...)
    __attribute__((format(__printf__, 3, 4)));
int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap);

#endif
