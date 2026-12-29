#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>

/* ---------- from text ---------- */

static int digit(char c)
{
    if (isdigit((unsigned char)c))
        return c - '0';
    return isalpha((unsigned char)c) ? tolower((unsigned char)c) - 'a' + 10 : 99;
}

/* Reads what all functions of this kind take: spaces, a sign, 0x where the base allows it, and
 * digits. A number beyond max becomes max, and errno is ERANGE; a signed type has one more below
 * 0. With a minus the unsigned types count down from 0. */
static unsigned long long parse(const char *s, char **end, int base, unsigned long long max,
                                int is_signed)
{
    const char *p = s, *after = s;
    unsigned long long n = 0;
    int minus = 0, over = 0;
    if (base != 0 && (base < 2 || base > 36)) {
        errno = EINVAL;
        return 0;
    }
    while (isspace((unsigned char)*p))
        p++;
    if (*p == '+' || *p == '-')
        minus = *p++ == '-';
    if ((base == 0 || base == 16) && *p == '0' && (p[1] == 'x' || p[1] == 'X') &&
        digit(p[2]) < 16) {
        p += 2;
        base = 16;
    }
    if (base == 0)
        base = *p == '0' ? 8 : 10;
    for (; digit(*p) < base; after = ++p)
        over |= __builtin_mul_overflow(n, (unsigned)base, &n) ||
                __builtin_add_overflow(n, (unsigned)digit(*p), &n);
    if (end)
        *end = (char *)after;
    max += is_signed && minus;
    if (over || n > max) {
        errno = ERANGE;
        n = max;
        minus = minus && is_signed;
    }
    return minus ? 0 - n : n;
}

long strtol(const char *restrict s, char **restrict end, int base)
{
    return (long)parse(s, end, base, LONG_MAX, 1);
}

long long strtoll(const char *restrict s, char **restrict end, int base)
{
    return (long long)parse(s, end, base, LLONG_MAX, 1);
}

unsigned long strtoul(const char *restrict s, char **restrict end, int base)
{
    return (unsigned long)parse(s, end, base, ULONG_MAX, 0);
}

unsigned long long strtoull(const char *restrict s, char **restrict end, int base)
{
    return parse(s, end, base, ULLONG_MAX, 0);
}

int atoi(const char *s)
{
    return (int)strtol(s, NULL, 10);
}

long atol(const char *s)
{
    return strtol(s, NULL, 10);
}

long long atoll(const char *s)
{
    return strtoll(s, NULL, 10);
}

/* ---------- arithmetic ---------- */

int abs(int n)
{
    return n < 0 ? -n : n;
}

long labs(long n)
{
    return n < 0 ? -n : n;
}

long long llabs(long long n)
{
    return n < 0 ? -n : n;
}

div_t div(int a, int b)
{
    return (div_t){ a / b, a % b };
}

ldiv_t ldiv(long a, long b)
{
    return (ldiv_t){ a / b, a % b };
}

lldiv_t lldiv(long long a, long long b)
{
    return (lldiv_t){ a / b, a % b };
}

/* ---------- random numbers ---------- */

static unsigned long long state = 1;

void srand(unsigned seed)
{
    state = seed;
}

/* The upper bits of a linear congruential generator, with the constants of Knuth's MMIX. */
int rand(void)
{
    state = state * 6364136223846793005ull + 1442695040888963407ull;
    return (int)(state >> 33);
}
