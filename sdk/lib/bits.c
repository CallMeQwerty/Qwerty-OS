#include <stdint.h>

/* gcc has builtins for bits, such as __builtin_popcount. Where the CPU has no instruction for one,
 * the compiler calls a function, which is missing for the same reason as those in divide.c. */

int __popcountsi2(uint32_t n);
int __popcountdi2(uint64_t n);
int __ctzdi2(uint64_t n);
int __ffsdi2(uint64_t n);
int __clrsbsi2(int32_t n);
int __clrsbdi2(int64_t n);

/* How many bits are 1. Each step adds neighbours: bits, then groups of 2, 4 and 8 bits. */
int __popcountsi2(uint32_t n)
{
    n -= n >> 1 & 0x55555555;
    n = (n & 0x33333333) + (n >> 2 & 0x33333333);
    n = (n + (n >> 4)) & 0x0F0F0F0F;
    return (int)(n * 0x01010101 >> 24);
}

int __popcountdi2(uint64_t n)
{
    return __popcountsi2((uint32_t)n) + __popcountsi2((uint32_t)(n >> 32));
}

/* How many bits below the lowest 1. As for __builtin_ctzll, n is not 0. */
int __ctzdi2(uint64_t n)
{
    uint32_t low = (uint32_t)n;
    return low ? __builtin_ctz(low) : 32 + __builtin_ctz((uint32_t)(n >> 32));
}

/* The place of the lowest 1, counted from 1, or 0. */
int __ffsdi2(uint64_t n)
{
    return n ? __ctzdi2(n) + 1 : 0;
}

/* How many bits below the sign are the same as the sign. */
int __clrsbsi2(int32_t n)
{
    uint32_t other = (uint32_t)(n < 0 ? ~n : n);
    return other ? __builtin_clz(other) - 1 : 31;
}

int __clrsbdi2(int64_t n)
{
    uint64_t other = (uint64_t)(n < 0 ? ~n : n);
    return other ? __builtin_clzll(other) - 1 : 63;
}
