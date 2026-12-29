#ifndef _STDLIB_H
#define _STDLIB_H

#define __need_size_t
#define __need_wchar_t
#define __need_NULL
#include <stddef.h>

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX     0x7FFFFFFF

/* Ends the program, after the functions given to atexit, the last one first. A return from main
 * does the same. */
_Noreturn void exit(int __status);
/* Ends it at once. */
_Noreturn void _Exit(int __status);
/* Ends it at once with status 134, for a program that cannot go on. */
_Noreturn void abort(void);
/* There is room for 32 functions. Returns 0, or -1 if it is full. */
int   atexit(void (*__function)(void));
char *getenv(const char *__name);

/* The memory is aligned for every type. malloc and realloc do not clear it. malloc(0) gives an
 * address too, and realloc(p, 0) a smaller block; neither is a free. If there is no memory, they
 * return NULL, errno is ENOMEM, and realloc leaves the old block as it was. A program that gives
 * free or realloc a wrong address, or writes past its memory, ends when that is noticed. */
void *malloc(size_t __size);
void *calloc(size_t __count, size_t __size);
void *realloc(void *__p, size_t __size);
void  free(void *__p);

int                atoi(const char *__s);
long               atol(const char *__s);
long long          atoll(const char *__s);
long               strtol(const char *__restrict __s, char **__restrict __end, int __base);
long long          strtoll(const char *__restrict __s, char **__restrict __end, int __base);
unsigned long      strtoul(const char *__restrict __s, char **__restrict __end, int __base);
unsigned long long strtoull(const char *__restrict __s, char **__restrict __end, int __base);

typedef struct { int quot, rem; } div_t;
typedef struct { long quot, rem; } ldiv_t;
typedef struct { long long quot, rem; } lldiv_t;

int       abs(int __n);
long      labs(long __n);
long long llabs(long long __n);
div_t     div(int __a, int __b);
ldiv_t    ldiv(long __a, long __b);
lldiv_t   lldiv(long long __a, long long __b);

/* Needs no memory, and is no slower if the array is sorted already. Equal elements can change
 * places. */
void  qsort(void *__base, size_t __count, size_t __size,
            int (*__compare)(const void *, const void *));
void *bsearch(const void *__key, const void *__base, size_t __count, size_t __size,
              int (*__compare)(const void *, const void *));

/* The same numbers after the same srand; without one, as after srand(1). */
int  rand(void);
void srand(unsigned __seed);

#endif
