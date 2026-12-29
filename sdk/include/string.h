#ifndef _STRING_H
#define _STRING_H

/* Only these two: the other names of stddef.h belong to the program. The parameters have two
 * underscores for the same reason: a program can have a macro with any other name. */
#define __need_size_t
#define __need_NULL
#include <stddef.h>

void  *memset(void *__dst, int __c, size_t __n);
void  *memcpy(void *__restrict __dst, const void *__restrict __src, size_t __n);
void  *memmove(void *__dst, const void *__src, size_t __n);
int    memcmp(const void *__a, const void *__b, size_t __n);
void  *memchr(const void *__s, int __c, size_t __n);

size_t strlen(const char *__s);
size_t strnlen(const char *__s, size_t __max);
int    strcmp(const char *__a, const char *__b);
int    strncmp(const char *__a, const char *__b, size_t __n);
/* A to Z and a to z are the same letters for these two. */
int    strcasecmp(const char *__a, const char *__b);
int    strncasecmp(const char *__a, const char *__b, size_t __n);

char  *strcpy(char *__restrict __dst, const char *__restrict __src);
char  *strncpy(char *__restrict __dst, const char *__restrict __src, size_t __n);
char  *strcat(char *__restrict __dst, const char *__restrict __src);
char  *strncat(char *__restrict __dst, const char *__restrict __src, size_t __n);

char  *strchr(const char *__s, int __c);
char  *strrchr(const char *__s, int __c);
char  *strstr(const char *__s, const char *__what);
size_t strspn(const char *__s, const char *__any);
size_t strcspn(const char *__s, const char *__any);
char  *strpbrk(const char *__s, const char *__any);
char  *strtok(char *__restrict __s, const char *__restrict __any);

/* A copy in memory from malloc, for the program to free. NULL if there is no memory. */
char  *strdup(const char *__s);

/* Words for a value of errno. */
char  *strerror(int __error);

#endif
