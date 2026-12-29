#include <stdint.h>

/* A 32-bit CPU cannot divide 64-bit numbers at once, so the compiler calls these functions. They
 * usually come from its own library, libgcc, but the compiler of a 64-bit Linux has none for
 * 32-bit programs. The names are the compiler's. */

uint64_t __udivmoddi4(uint64_t a, uint64_t b, uint64_t *rest);
int64_t __divmoddi4(int64_t a, int64_t b, int64_t *rest);
uint64_t __udivdi3(uint64_t a, uint64_t b);
uint64_t __umoddi3(uint64_t a, uint64_t b);
int64_t __divdi3(int64_t a, int64_t b);
int64_t __moddi3(int64_t a, int64_t b);

uint64_t __udivmoddi4(uint64_t a, uint64_t b, uint64_t *rest)
{
    uint32_t a_high = (uint32_t)(a >> 32), b_high = (uint32_t)(b >> 32);
    uint64_t q = 0;
    if (b_high == 0) {
        /* As on paper, with two digits of 32 bits. The rest of the first division is smaller than
         * b, so the second result fits into 32 bits. A b of 0 faults here, as it should. */
        uint32_t divisor = (uint32_t)b, low, r = a_high % divisor;
        __asm__ ("divl %2" : "=a"(low), "=d"(r) : "r"(divisor), "a"((uint32_t)a), "d"(r));
        q = (uint64_t)(a_high / divisor) << 32 | low;
        a = r;
    } else if (a >= b) {
        /* Bit by bit. b has at least 33 bits, so there are at most 32 steps. */
        int shift = __builtin_clz(b_high) - __builtin_clz(a_high);
        for (b <<= shift; shift >= 0; shift--, b >>= 1) {
            q <<= 1;
            if (a >= b) {
                a -= b;
                q |= 1;
            }
        }
    }
    if (rest)
        *rest = a;
    return q;
}

static uint64_t size_of(int64_t n)
{
    return n < 0 ? 0 - (uint64_t)n : (uint64_t)n;
}

/* The result goes towards 0, and the rest has the sign of a. */
int64_t __divmoddi4(int64_t a, int64_t b, int64_t *rest)
{
    uint64_t r, q = __udivmoddi4(size_of(a), size_of(b), &r);
    if (rest)
        *rest = (int64_t)(a < 0 ? 0 - r : r);
    return (int64_t)((a < 0) != (b < 0) ? 0 - q : q);
}

uint64_t __udivdi3(uint64_t a, uint64_t b)
{
    return __udivmoddi4(a, b, 0);
}

uint64_t __umoddi3(uint64_t a, uint64_t b)
{
    uint64_t rest;
    __udivmoddi4(a, b, &rest);
    return rest;
}

int64_t __divdi3(int64_t a, int64_t b)
{
    return __divmoddi4(a, b, 0);
}

int64_t __moddi3(int64_t a, int64_t b)
{
    int64_t rest;
    __divmoddi4(a, b, &rest);
    return rest;
}
