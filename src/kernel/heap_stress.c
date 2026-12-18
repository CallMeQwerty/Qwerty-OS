#include "kernel/heap.h"
#include "kernel/console.h"

#include <stddef.h>
#include <stdint.h>

/* The heap stress test behind the shell's heaptest command: random kmalloc, kzalloc,
 * krealloc and kfree calls of mixed sizes on a table of slots. Every byte of every
 * block holds a pattern made from the block's seed and the byte's offset, and is
 * checked before the block is resized or freed, so a block that overlaps another, loses
 * bytes in krealloc or is written by the heap itself shows up. heap_check() walks the
 * whole heap every CHECK_EVERY operations. */

#define SLOTS       128u
#define CHECK_EVERY 64
#define SEED        0x51574552u                 /* "QWER": the same run every time */

struct slot {
    uint8_t *p;
    uint32_t size;
    uint32_t seed;
};

static uint32_t rng_state;
static uint32_t bytes_checked;

/* xorshift32 (Marsaglia, "Xorshift RNGs", 2003). */
static uint32_t rng(void)
{
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng_state = x;
}

/* Mostly small blocks, some medium ones and a few large ones that make the heap grow
 * and shrink. */
static uint32_t random_size(void)
{
    uint32_t r = rng() % 100;
    if (r < 70)
        return 1 + rng() % 128;
    if (r < 95)
        return 129 + rng() % 4000;
    return 4129 + rng() % 61407;                /* up to 64 KiB */
}

static uint8_t pattern(uint32_t seed, uint32_t i)
{
    return (uint8_t)((seed >> (8 * (i % 4))) ^ (i / 4) ^ (i >> 10));
}

static void fill(const struct slot *s, uint32_t from, uint32_t to)
{
    for (uint32_t i = from; i < to; i++)
        s->p[i] = pattern(s->seed, i);
    bytes_checked += to - from;
}

/* Returns the offset of the first byte in [from, to) that does not hold its pattern,
 * or -1. */
static int32_t verify(const struct slot *s, uint32_t from, uint32_t to)
{
    bytes_checked += to - from;
    for (uint32_t i = from; i < to; i++)
        if (s->p[i] != pattern(s->seed, i))
            return (int32_t)i;
    return -1;
}

int heap_stress_test(uint32_t operations)
{
    struct heap_stats start, now;
    uint32_t mallocs = 0, zallocs = 0, reallocs = 0, frees = 0, peak = 0;
    int32_t bad;

    heap_check();
    heap_get_stats(&start);
    rng_state = SEED;
    bytes_checked = 0;
    struct slot *slots = kzalloc(SLOTS * sizeof(*slots));
    if (!slots) {
        kprintf("heaptest: FAILED: no memory for the slot table\n");
        return -1;
    }
    kprintf("heaptest: %u operations on %u slots, blocks of 1 B to 64 KiB\n", operations, SLOTS);

    for (uint32_t op = 0; op < operations; op++) {
        struct slot *s = &slots[rng() % SLOTS];
        if (!s->p) {
            uint32_t size = random_size();
            int zeroed = rng() % 4 == 0;
            s->p = zeroed ? kzalloc(size) : kmalloc(size);
            if (!s->p) {
                kprintf("heaptest: FAILED: kmalloc(%u) returned NULL\n", size);
                return -1;
            }
            if (zeroed)
                zallocs++;
            else
                mallocs++;
            if ((uintptr_t)s->p % HEAP_ALIGN) {
                kprintf("heaptest: FAILED: %p is not 16-byte aligned\n", (void *)s->p);
                return -1;
            }
            for (uint32_t i = 0; zeroed && i < size; i++) {
                if (s->p[i]) {
                    kprintf("heaptest: FAILED: kzalloc(%u) left byte %u set\n", size, i);
                    return -1;
                }
            }
            s->size = size;
            s->seed = rng();
            fill(s, 0, size);
        } else {
            if ((bad = verify(s, 0, s->size)) >= 0) {
                kprintf("heaptest: FAILED: byte %d of the %u-byte block at %p changed\n", bad,
                        s->size, (void *)s->p);
                return -1;
            }
            if (rng() % 2) {
                kfree(s->p);
                s->p = NULL;
                frees++;
            } else {
                uint32_t size = random_size();
                uint8_t *q = krealloc(s->p, size);
                if (!q) {
                    kprintf("heaptest: FAILED: krealloc(%p, %u) returned NULL\n", (void *)s->p,
                            size);
                    return -1;
                }
                reallocs++;
                s->p = q;
                uint32_t kept = size < s->size ? size : s->size;
                if ((uintptr_t)q % HEAP_ALIGN || (bad = verify(s, 0, kept)) >= 0) {
                    kprintf("heaptest: FAILED: krealloc to %u bytes at %p lost byte %d\n", size,
                            (void *)q, bad);
                    return -1;
                }
                if (size > s->size)
                    fill(s, s->size, size);
                s->size = size;
            }
        }
        if (op % CHECK_EVERY == CHECK_EVERY - 1)
            heap_check();
        heap_get_stats(&now);
        if (now.size > peak)
            peak = now.size;
    }

    for (uint32_t i = 0; i < SLOTS; i++) {
        struct slot *s = &slots[i];
        if (s->p && (bad = verify(s, 0, s->size)) >= 0) {
            kprintf("heaptest: FAILED: byte %d of the %u-byte block at %p changed\n", bad,
                    s->size, (void *)s->p);
            return -1;
        }
        kfree(s->p);
    }
    kfree(slots);
    heap_check();
    heap_get_stats(&now);

    kprintf("heaptest: %u kmalloc, %u kzalloc, %u krealloc, %u kfree\n", mallocs, zallocs,
            reallocs, frees);
    kprintf("heaptest: %u KiB written and checked\n", bytes_checked / 1024);
    kprintf("heaptest: heap grew from %u KiB to %u KiB and is %u KiB again\n", start.size / 1024,
            peak / 1024, now.size / 1024);
    if (now.allocations != start.allocations || now.used_bytes != start.used_bytes) {
        kprintf("heaptest: FAILED: %u blocks with %u bytes in use afterwards, %u and %u before\n",
                now.allocations, now.used_bytes, start.allocations, start.used_bytes);
        return -1;
    }
    if (peak > start.size && now.size >= peak) {
        kprintf("heaptest: FAILED: the heap did not unmap its free end\n");
        return -1;
    }
    kprintf("heaptest: passed\n");
    return 0;
}
