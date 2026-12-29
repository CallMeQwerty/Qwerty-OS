/* Runs the printf engine, src/lib/printf.c, on the host. What C defines has to come out as from the
 * printf of this machine, for random formats and values. What only the kernel has, such as %p with
 * 8 digits, is compared with what it has to be. */
#include "lib/printf.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FORMATS 2000000
#define ROOM    128

/* Always the same numbers, so that a failure comes again. */
static uint32_t rnd(uint32_t below)
{
    static uint32_t x = 1;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x % below;
}

static void fail(const char *fmt, const char *ours, int our_len, const char *theirs, int len)
{
    printf("FAIL  \"%s\" gives \"%s\" (%d), not \"%s\" (%d)\n", fmt, ours, our_len, theirs, len);
    exit(1);
}

/* ---------- as in C ---------- */

/* Two calls with the same arguments. Both write into a buffer of the same size, which can be too
 * small for it all. Nothing behind the size may change. */
#define COMPARE(our_call, their_call) do { \
        char ours[ROOM], theirs[ROOM]; \
        size_t size = rnd(4) ? ROOM : rnd(20); \
        memset(ours, '~', ROOM); \
        memset(theirs, '~', ROOM); \
        int our_len = our_call, len = their_call; \
        if (our_len != len || memcmp(ours, theirs, ROOM) != 0) { \
            ours[ROOM - 1] = theirs[ROOM - 1] = '\0'; \
            fail(fmt, ours, our_len, theirs, len); \
        } \
    } while (0)

/* stars: how many arguments for a * come before the value. */
#define COMPARE_STARS(value, their_value) do { \
        if (stars == 0) \
            COMPARE(ksnprintf(ours, size, fmt, value), snprintf(theirs, size, fmt, their_value)); \
        else if (stars == 1) \
            COMPARE(ksnprintf(ours, size, fmt, star[0], value), \
                    snprintf(theirs, size, fmt, star[0], their_value)); \
        else \
            COMPARE(ksnprintf(ours, size, fmt, star[0], star[1], value), \
                    snprintf(theirs, size, fmt, star[0], star[1], their_value)); \
    } while (0)

/* Numbers of any length in bits, and often at a limit. */
static uint64_t number(void)
{
    uint64_t n = (uint64_t)rnd(UINT32_MAX) << 32 | rnd(UINT32_MAX);
    unsigned bits = rnd(64);
    switch (rnd(4)) {
    case 0:
        return n >> bits;
    case 1:
        return 0 - (n >> bits);
    case 2:
        return (1ull << bits) - 2 + rnd(4);
    default:
        return rnd(3);
    }
}

/* "%", flags, width, precision and size. Returns where the letter goes, and in star what stands for
 * each *. */
static char *random_format(char *fmt, int is_number, int star[2], int *stars, int *precision,
                           int *large)
{
    static const char *const sizes[] = { "", "hh", "h", "l", "ll", "j", "z", "t" };
    const char *flags = is_number ? "-0+ #" : "-";
    char *p = fmt;
    *p++ = '%';
    for (uint32_t n = rnd(4); n; n--)
        *p++ = flags[rnd((uint32_t)strlen(flags))];
    *stars = 0;
    *precision = -1;
    *large = 0;
    switch (rnd(3)) {
    case 0:
        p += sprintf(p, "%u", 1 + rnd(40));     /* not 0, which would be a flag */
        break;
    case 1:
        star[(*stars)++] = (int)rnd(60) - 30;
        *p++ = '*';
    }
    switch (rnd(4)) {
    case 0:
        *precision = (int)rnd(30);
        p += sprintf(p, ".%d", *precision);
        break;
    case 1:
        *precision = (int)rnd(40) - 10;         /* below 0 it is as if there were none */
        star[(*stars)++] = *precision;
        p += sprintf(p, ".*");
        break;
    case 2:
        if (rnd(4) == 0) {
            *precision = 0;
            *p++ = '.';
        }
    }
    if (is_number) {
        uint32_t size = rnd(8);
        *large = size >= 3;                     /* all of these have 64 bits here */
        p += sprintf(p, "%s", sizes[size]);
    }
    return p;
}

static void test_numbers(void)
{
    for (int i = 0; i < FORMATS; i++) {
        char fmt[32];
        int star[2], stars, precision, large;
        char *p = random_format(fmt, 1, star, &stars, &precision, &large);
        uint64_t n = number();
        *p++ = "diuxXo"[rnd(6)];
        strcpy(p, rnd(2) ? "" : "|%%");
        if (large)
            COMPARE_STARS(n, n);
        else
            COMPARE_STARS((unsigned)n, (unsigned)n);
    }
}

static void test_text(void)
{
    for (int i = 0; i < FORMATS / 4; i++) {
        char fmt[32];
        int star[2], stars, precision, large;
        char *p = random_format(fmt, 0, star, &stars, &precision, &large);
        if (rnd(4) == 0) {
            int c = (int)rnd(256);
            strcpy(p, "c");
            COMPARE_STARS(c, c);
            continue;
        }
        /* Ours is in memory of its own, without a NUL if the precision ends it before, so that the
         * sanitizer sees a read behind it. */
        static const char letters[] = "abcdefghijklmnopqrst";
        const char *text = letters + rnd(sizeof(letters));
        size_t len = strlen(text), bytes = precision >= 0 && (size_t)precision <= len
                                           ? (size_t)precision : len + 1;
        char *ours_only = malloc(bytes);
        memcpy(ours_only, text, bytes);
        strcpy(p, "s.");
        COMPARE_STARS(ours_only, text);
        free(ours_only);
    }
}

/* ---------- as in the kernel ---------- */

#define IS(expected, ...) do { \
        char got[ROOM]; \
        int len = ksnprintf(got, sizeof(got), __VA_ARGS__); \
        if (strcmp(got, expected) != 0 || len != (int)strlen(expected)) \
            fail(#__VA_ARGS__, got, len, expected, (int)strlen(expected)); \
    } while (0)

/* Keeps from the compiler what it would warn about. */
__attribute__((noipa)) static const char *unchecked(const char *fmt)
{
    return fmt;
}

static void test_kernel(void)
{
    IS("0x00000000 0x000b8000 0xffffffff", "%p %p %p", NULL, (void *)0xB8000, (void *)0xFFFFFFFF);
    IS("  0x00001000|0x00001000  |", "%12p|%-12p|", (void *)0x1000, (void *)0x1000);
    IS("(null) (nu", unchecked("%s %.3s"), NULL, NULL);
    IS("%k %q", unchecked("%k %5q"), 1, 2);     /* a letter that it does not know, as it is */
    IS("%f", unchecked("%f"), 1.0);
    IS("100", unchecked("100%"), 1);            /* nothing for a % at the end */
    IS("100", unchecked("100%-08.3l"), 1);
    IS("", unchecked(""), 1);
    /* Formats that the kernel uses. */
    IS("100% done, 0 of -5", "%u%% done, %d of %d", 100, 0, -5);
    IS("00400000-dfffffff", "%08x-%08x", 0x400000, 0xDFFFFFFFu);
    IS(" 9:05:00 AM", "%2d:%02d:%02d %s", 9, 5, 0, "AM");
    IS("     1234  4294967295", "%9u %11u", 1234, UINT_MAX);
    IS("-2147483648", "%d", INT_MIN);
    IS("x=a", "%c=%s", 'x', "a");
}

int main(void)
{
    test_numbers();
    test_text();
    test_kernel();
    printf("All printf tests passed.\n");
    return 0;
}
