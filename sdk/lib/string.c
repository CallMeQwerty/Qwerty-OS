#include <ctype.h>
#include <string.h>

/* memset, memcpy, memmove, memcmp, strlen, strcmp and strcasecmp come from the kernel's
 * src/lib/kstring.c. */

void *memchr(const void *s, int c, size_t n)
{
    for (const unsigned char *p = s; n; n--, p++)
        if (*p == (unsigned char)c)
            return (void *)p;
    return NULL;
}

size_t strnlen(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n])
        n++;
    return n;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++)
        if (*a != *b || !*a)
            return (unsigned char)*a - (unsigned char)*b;
    return 0;
}

int strncasecmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y || !x)
            return x - y;
    }
    return 0;
}

char *strcpy(char *restrict dst, const char *restrict src)
{
    memcpy(dst, src, strlen(src) + 1);
    return dst;
}

char *strncpy(char *restrict dst, const char *restrict src, size_t n)
{
    size_t len = strnlen(src, n);
    memcpy(dst, src, len);
    memset(dst + len, 0, n - len);
    return dst;
}

char *strcat(char *restrict dst, const char *restrict src)
{
    strcpy(dst + strlen(dst), src);
    return dst;
}

char *strncat(char *restrict dst, const char *restrict src, size_t n)
{
    size_t at = strlen(dst), len = strnlen(src, n);
    memcpy(dst + at, src, len);
    dst[at + len] = '\0';
    return dst;
}

char *strchr(const char *s, int c)
{
    return memchr(s, c, strlen(s) + 1);
}

char *strrchr(const char *s, int c)
{
    for (size_t i = strlen(s) + 1; i; i--)
        if (s[i - 1] == (char)c)
            return (char *)s + i - 1;
    return NULL;
}

char *strstr(const char *s, const char *what)
{
    size_t len = strlen(what);
    for (; strncmp(s, what, len) != 0; s++)
        if (!*s)
            return NULL;
    return (char *)s;
}

/* How many bytes at the start of s are in any, or are not. */
static size_t span(const char *s, const char *any, int in)
{
    size_t n = 0;
    while (s[n] && (strchr(any, s[n]) != NULL) == in)
        n++;
    return n;
}

size_t strspn(const char *s, const char *any)
{
    return span(s, any, 1);
}

size_t strcspn(const char *s, const char *any)
{
    return span(s, any, 0);
}

char *strpbrk(const char *s, const char *any)
{
    s += strcspn(s, any);
    return *s ? (char *)s : NULL;
}

char *strtok(char *restrict s, const char *restrict any)
{
    static char *next;
    if (s)
        next = s;
    if (!next)
        return NULL;
    s = next + strspn(next, any);
    next = NULL;
    if (!*s)
        return NULL;
    char *end = s + strcspn(s, any);
    if (*end) {
        *end = '\0';
        next = end + 1;
    }
    return s;
}
