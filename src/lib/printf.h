#ifndef QWERTY_LIB_PRINTF_H
#define QWERTY_LIB_PRINTF_H

#include <stdarg.h>
#include <stddef.h>

/* The kernel's printf. It knows %c %s %d %i %u %x %X %o %p %% as C has them, with the flags - 0 + #
 * and space, a width, a precision, and hh h l ll j z t. There is no floating point and no %n. %p
 * always has 8 digits, and a string that is NULL is "(null)". The formatter hands each character to
 * an emit function, so one engine serves every destination: the console (kprintf), strings
 * (ksnprintf) and whatever comes next. */

typedef void (*format_emit_fn)(char c, void *ctx);

void vformat(format_emit_fn emit, void *ctx, const char *fmt, va_list ap);

/* Formats into buf; always NUL-terminates. Returns the untruncated length. */
int ksnprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#endif
