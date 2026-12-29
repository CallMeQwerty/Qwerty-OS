#ifndef _STDLIB_H
#define _STDLIB_H

#include <stddef.h>

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX     0x7FFFFFFF

/* Ends the program, after the functions given to atexit, the last one first. A return from main
 * does the same. */
_Noreturn void exit(int status);
/* Ends it at once. */
_Noreturn void _Exit(int status);
/* Ends it at once with status 134, for a program that cannot go on. */
_Noreturn void abort(void);
/* There is room for 32 functions. Returns 0, or -1 if it is full. */
int   atexit(void (*function)(void));
char *getenv(const char *name);

int                atoi(const char *s);
long               atol(const char *s);
long long          atoll(const char *s);
long               strtol(const char *restrict s, char **restrict end, int base);
long long          strtoll(const char *restrict s, char **restrict end, int base);
unsigned long      strtoul(const char *restrict s, char **restrict end, int base);
unsigned long long strtoull(const char *restrict s, char **restrict end, int base);

typedef struct { int quot, rem; } div_t;
typedef struct { long quot, rem; } ldiv_t;
typedef struct { long long quot, rem; } lldiv_t;

int       abs(int n);
long      labs(long n);
long long llabs(long long n);
div_t     div(int a, int b);
ldiv_t    ldiv(long a, long b);
lldiv_t   lldiv(long long a, long long b);

/* Needs no memory, and is no slower if the array is sorted already. Equal elements can change
 * places. */
void  qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));
void *bsearch(const void *key, const void *base, size_t count, size_t size,
              int (*compare)(const void *, const void *));

/* The same numbers after the same srand; without one, as after srand(1). */
int  rand(void);
void srand(unsigned seed);

#endif
