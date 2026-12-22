#ifndef QWERTY_LIB_KSTRING_H
#define QWERTY_LIB_KSTRING_H

#include <stddef.h>

/* GCC may emit calls to the first four even in freestanding code, so they must exist. */
void  *memset(void *dst, int c, size_t n);
void  *memcpy(void *dst, const void *src, size_t n);
void  *memmove(void *dst, const void *src, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);
/* strcmp that takes A to Z and a to z for the same letters. */
int    strcasecmp(const char *a, const char *b);

/* Parses a non-negative decimal number. Returns 0 on success, -1 if s is not one. */
int parse_uint(const char *s, unsigned *out);

#endif
