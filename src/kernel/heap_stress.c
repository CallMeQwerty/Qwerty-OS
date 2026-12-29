#include "kernel/heap.h"
#include "kernel/console.h"
#include "kernel/pmm.h"

#include <stddef.h>
#include <stdint.h>

/* The heap tests behind the shell's heaptest command.
 *
 * heap_stress_test: random kmalloc, kzalloc, krealloc and kfree calls of mixed sizes on a
 * table of slots. Every byte of every block holds a pattern made from the block's seed
 * and the byte's offset, and is checked before the block is resized or freed, so a block
 * that overlaps another, loses bytes in krealloc or is written by the heap itself shows
 * up. heap_check() walks the whole heap every CHECK_EVERY operations.
 *
 * heap_oom_test: runs the heap out of memory and checks that it fails cleanly and gives
 * every frame back. */

#define SLOTS       128u
#define CHECK_EVERY 64
#define SEED        0x51574552u                 /* "QWER": the same run every time */
#define FILL_BLOCK  (64u * 1024)
#define TABLE_SPAN  (4u * 1024 * 1024)          /* address space one page table maps */

/* Prints why a test failed and leaves through its clean-up. */
#define FAIL(...)                                                                          \
    do {                                                                                   \
        kprintf("heaptest: FAILED: " __VA_ARGS__);                                         \
        goto out;                                                                          \
    } while (0)

struct slot {
    uint8_t *p;
    uint32_t size;
    uint32_t seed;
};

static uint32_t rng_state;
static uint64_t bytes_checked;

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
    int result = -1;

    /* kfree unmaps the heap's free end only once 64 KiB of it are free, so how much of it
     * stays mapped depends on what was freed in which order: a short free end from before
     * the run can go, and the run can leave one. Trimmed all the way, the heap's size
     * depends only on where its last block in use ends, which the run must not change. */
    heap_check();
    heap_trim();
    heap_get_stats(&start);
    rng_state = SEED;
    bytes_checked = 0;
    struct slot *slots = kzalloc(SLOTS * sizeof(*slots));
    if (!slots)
        FAIL("no memory for the slot table\n");
    kprintf("heaptest: %u operations on %u slots, blocks of 1 B to 64 KiB\n", operations, SLOTS);

    for (uint32_t op = 0; op < operations; op++) {
        struct slot *s = &slots[rng() % SLOTS];
        if (!s->p) {
            uint32_t size = random_size();
            int zeroed = rng() % 4 == 0;
            s->p = zeroed ? kzalloc(size) : kmalloc(size);
            if (!s->p)
                FAIL("kmalloc(%u) returned NULL\n", size);
            if (zeroed)
                zallocs++;
            else
                mallocs++;
            s->size = size;
            if ((uintptr_t)s->p % HEAP_ALIGN)
                FAIL("%p is not 16-byte aligned\n", (void *)s->p);
            for (uint32_t i = 0; zeroed && i < size; i++)
                if (s->p[i])
                    FAIL("kzalloc(%u) left byte %u set\n", size, i);
            s->seed = rng();
            fill(s, 0, size);
        } else {
            if ((bad = verify(s, 0, s->size)) >= 0)
                FAIL("byte %d of the %u-byte block at %p changed\n", bad, s->size,
                     (void *)s->p);
            if (rng() % 2) {
                kfree(s->p);
                s->p = NULL;
                frees++;
            } else {
                uint32_t size = random_size();
                uint8_t *q = krealloc(s->p, size);
                if (!q)
                    FAIL("krealloc(%p, %u) returned NULL\n", (void *)s->p, size);
                reallocs++;
                s->p = q;
                uint32_t kept = size < s->size ? size : s->size;
                if ((uintptr_t)q % HEAP_ALIGN || (bad = verify(s, 0, kept)) >= 0)
                    FAIL("krealloc to %u bytes at %p lost byte %d\n", size, (void *)q, bad);
                fill(s, kept, size);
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
        if (s->p && (bad = verify(s, 0, s->size)) >= 0)
            FAIL("byte %d of the %u-byte block at %p changed\n", bad, s->size, (void *)s->p);
        kfree(s->p);
        s->p = NULL;
    }
    kfree(slots);
    slots = NULL;
    heap_check();
    heap_get_stats(&now);

    kprintf("heaptest: %u kmalloc, %u kzalloc, %u krealloc, %u kfree\n", mallocs, zallocs,
            reallocs, frees);
    kprintf("heaptest: %u KiB written and checked\n", (uint32_t)(bytes_checked >> 10));
    kprintf("heaptest: heap grew from %u KiB to %u KiB and is %u KiB again\n", start.size / 1024,
            peak / 1024, now.size / 1024);
    if (now.own_blocks != start.own_blocks || now.own_bytes != start.own_bytes)
        FAIL("%d blocks with %d bytes were not given back\n", now.own_blocks - start.own_blocks,
             now.own_bytes - start.own_bytes);
    if (now.others == start.others && peak > start.size && now.size >= peak)
        FAIL("the heap did not unmap its free end\n");
    heap_trim();
    heap_check();
    heap_get_stats(&now);
    if (now.others == start.others && now.size != start.size)
        FAIL("the heap has %u KiB, trimmed, it had %u KiB\n", now.size / 1024, start.size / 1024);
    kprintf("heaptest: passed\n");
    result = 0;

out:
    if (slots) {
        for (uint32_t i = 0; i < SLOTS; i++)
            kfree(slots[i].p);
        kfree(slots);
    }
    return result;
}

/* Has no other thread used the heap since start? Else the free page frames say nothing. */
static int left_alone(const struct heap_stats *start)
{
    struct heap_stats now;
    heap_get_stats(&now);
    return now.others == start->others;
}

int heap_oom_test(void)
{
    struct heap_stats start, now;
    uint8_t *chain = NULL;                      /* fill blocks, each pointing at the one before */
    uint8_t *p = NULL;
    int result = -1;

    heap_check();
    heap_trim();                                /* as in heap_stress_test */
    heap_get_stats(&start);
    uint32_t free0 = pmm_free_frames();
    /* A block of another thread at the end of the heap can leave much free in front of it. */
    uint64_t more = ((uint64_t)free0 + 256) * PMM_FRAME_SIZE + start.free_bytes;
    uint32_t want = more > 0x3FFFF000u ? 0x3FFFF000u : (uint32_t)more;
    kprintf("heaptest: out of memory, with %u KiB of RAM free\n", free0 * 4);

    /* More than there is: the heap maps pages until frames run out, then must give every
     * one back. Only the page tables it took stay, one per 4 MiB. */
    if ((p = kmalloc(want)))
        FAIL("kmalloc(%u KiB) succeeded\n", want / 1024);
    uint32_t free1 = pmm_free_frames();
    uint32_t tables = want / TABLE_SPAN + 2;
    if (left_alone(&start) && (free1 > free0 || free0 - free1 > tables))
        FAIL("a failed kmalloc kept %d frames, more than %u page tables\n", (int)(free0 - free1),
             tables);
    heap_get_stats(&now);
    if (now.others == start.others && now.size != start.size)
        FAIL("a failed kmalloc left the heap at %u KiB, it was %u KiB\n", now.size / 1024,
             start.size / 1024);
    /* Again: the page tables are there now, so every frame must come back. */
    p = kmalloc(want);
    uint32_t again = pmm_free_frames();
    if (p || (left_alone(&start) && again != free1))
        FAIL("a second failed kmalloc kept %d frames\n", (int)(free1 - again));
    kprintf("heaptest: kmalloc(%u KiB) -> NULL, frames back, %u kept as page tables\n", want / 1024,
            free0 - free1);

    /* krealloc to more than there is fails and leaves the block as it was. */
    if (!(p = kmalloc(1000)))
        FAIL("kmalloc(1000) returned NULL\n");
    for (uint32_t i = 0; i < 1000; i++)
        p[i] = (uint8_t)i;
    uint8_t *q = krealloc(p, want);
    if (q) {
        p = q;
        FAIL("krealloc to %u KiB succeeded\n", want / 1024);
    }
    for (uint32_t i = 0; i < 1000; i++)
        if (p[i] != (uint8_t)i)
            FAIL("a failed krealloc changed byte %u of the block\n", i);
    kfree(p);
    p = NULL;
    kprintf("heaptest: krealloc to %u KiB -> NULL, the block kept its contents\n", want / 1024);

    /* Fill the heap until kmalloc says no, then free it all. */
    uint32_t blocks = 0;
    for (uint8_t *b; (b = kmalloc(FILL_BLOCK)); blocks++) {
        *(uint8_t **)b = chain;
        chain = b;
    }
    heap_check();
    kprintf("heaptest: %u blocks of 64 KiB filled the heap before kmalloc returned NULL\n",
            blocks);
    while (chain) {
        uint8_t *prev = *(uint8_t **)chain;
        kfree(chain);
        chain = prev;
    }
    heap_check();
    heap_trim();
    heap_check();
    heap_get_stats(&now);
    if (now.own_bytes != start.own_bytes || now.own_blocks != start.own_blocks ||
        (now.others == start.others && now.size != start.size))
        FAIL("the heap has %u KiB, it had %u KiB, and %d blocks were not given back\n",
             now.size / 1024, start.size / 1024, now.own_blocks - start.own_blocks);
    /* The fill may have needed page tables beyond the first test's. */
    uint32_t free2 = pmm_free_frames();
    tables = blocks / (TABLE_SPAN / FILL_BLOCK) + 2;
    if (left_alone(&start) && (free2 > free1 || free1 - free2 > tables))
        FAIL("filling and freeing the heap kept %d frames, more than %u page tables\n",
             (int)(free1 - free2), tables);
    kprintf("heaptest: all freed, heap as before, frames back, %u kept as page tables\n",
            free0 - free2);
    kprintf("heaptest: passed\n");
    result = 0;

out:
    kfree(p);
    while (chain) {
        uint8_t *prev = *(uint8_t **)chain;
        kfree(chain);
        chain = prev;
    }
    return result;
}
