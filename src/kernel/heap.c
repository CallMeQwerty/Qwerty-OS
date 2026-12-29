#include "kernel/heap.h"
#include "kernel/mutex.h"
#include "kernel/panic.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* Every block, in use or free, starts with this header. The blocks tile the heap from
 * heap_start to heap_end without gaps, so a block's size leads to the next one and its
 * prev_size back to the one before. */
struct block {
    uint32_t magic;                             /* BLOCK_USED or BLOCK_FREE */
    uint32_t size;                              /* the whole block, header included */
    uint32_t prev_size;                         /* size of the block before; 0 for the first */
    uint32_t requested;                         /* in use: bytes asked for; free: 0 */
};

/* A free block keeps its free list links right after its header. */
struct links {
    struct block *next, *prev;
};

_Static_assert(sizeof(struct block) == HEAP_ALIGN, "the header keeps the payload aligned");

#define BLOCK_USED  0xA110C8EDu
#define BLOCK_FREE  0xF4EEB10Cu
#define HEADER      ((uint32_t)sizeof(struct block))
#define MIN_BLOCK   32u                         /* a header and the links, rounded up */
#define CANARY_MIN  4u                          /* canary bytes after every allocation, at least */
#define CANARY      0xCBu
#define PAGE        VMM_PAGE_SIZE
#define GROW_MIN    (16u * PAGE)                /* map at least 64 KiB at a time */
#define TRIM_MIN    (16u * PAGE)                /* unmap the end once 64 KiB of it are free */
#define MAX_REQUEST 0x40000000u                 /* 1 GiB: larger requests fail at once, so the
                                                 * size arithmetic cannot overflow */

static const char DOUBLE_FREE[] = "double free: the block is free already";

static uintptr_t heap_start, heap_end;
static struct block *last;                      /* the highest block; NULL while empty */
static struct block *free_list;
static uint32_t free_count;                     /* blocks on the free list */
static uint32_t used_bytes, free_bytes, allocations;
static uint32_t changes;                        /* all threads' heap_changes */
/* Where the current kmalloc, kzalloc, krealloc, kfree or heap_check was called from,
 * for the panic message. */
static const void *caller;
static int blocks_left = -1;                    /* set by heap_fail_after; -1: no limit */
static const struct thread *limited;            /* the thread that it is for */
/* Every public function holds it, so all of the above changes together. */
static struct mutex lock = MUTEX("kernel heap", MUTEX_HEAP);

/* ---------- blocks ---------- */

static uint32_t align_up(uint32_t v, uint32_t a)
{
    return (v + a - 1) & ~(a - 1);
}

static void *payload(struct block *b)
{
    return b + 1;
}

static struct links *links(const struct block *b)
{
    return (struct links *)(uintptr_t)(b + 1);
}

static struct block *next_block(const struct block *b)
{
    uintptr_t n = (uintptr_t)b + b->size;
    return n < heap_end ? (struct block *)n : NULL;
}

static struct block *prev_block(const struct block *b)
{
    return b->prev_size ? (struct block *)((uintptr_t)b - b->prev_size) : NULL;
}

/* The block size for an allocation of size bytes, or 0 if there can be none. */
static uint32_t block_size_for(size_t size)
{
    if (size == 0 || size > MAX_REQUEST)
        return 0;
    uint32_t n = align_up(HEADER + (uint32_t)size + CANARY_MIN, HEAP_ALIGN);
    return n < MIN_BLOCK ? MIN_BLOCK : n;
}

static int magic_ok(uint32_t magic)
{
    return magic == BLOCK_USED || magic == BLOCK_FREE;
}

/* Can a header at b be read: aligned and inside the heap? */
static int header_in_heap(const struct block *b)
{
    uintptr_t a = (uintptr_t)b;
    return a % HEAP_ALIGN == 0 && a >= heap_start && a < heap_end && heap_end - a >= MIN_BLOCK;
}

static void fill_canary(struct block *b)
{
    memset((uint8_t *)payload(b) + b->requested, CANARY, b->size - HEADER - b->requested);
}

/* ---------- checks ---------- */

/* Checks a block's header, that its neighbours lead to it and back, and for a block in
 * use its canary. Returns NULL, or what is wrong and sets *at to where it shows. */
static const char *check_block(const struct block *b, const void **at)
{
    *at = b;
    if (!magic_ok(b->magic))
        return "bad header magic: not a block from kmalloc, or its header was overwritten";
    uintptr_t a = (uintptr_t)b, end = a + b->size;
    if (b->size % HEAP_ALIGN || b->size < MIN_BLOCK || b->size > heap_end - a ||
        (end < heap_end && heap_end - end < MIN_BLOCK)) {
        *at = &b->size;
        return "block size overwritten";
    }

    if (b->prev_size == 0 ? a != heap_start
                          : b->prev_size % HEAP_ALIGN || b->prev_size < MIN_BLOCK ||
                                b->prev_size > a - heap_start ||
                                !magic_ok(prev_block(b)->magic) ||
                                prev_block(b)->size != b->prev_size) {
        *at = &b->prev_size;
        return "the block before does not lead here: a header was overwritten";
    }
    const struct block *n = next_block(b);
    if (n && (!magic_ok(n->magic) || n->prev_size != b->size)) {
        *at = n;
        return "the block after does not lead back here: a header was overwritten";
    }

    if (b->magic == BLOCK_USED) {
        if (b->requested == 0 || b->requested > b->size - HEADER - CANARY_MIN) {
            *at = &b->requested;
            return "requested size overwritten";
        }
        const uint8_t *c = (const uint8_t *)(b + 1) + b->requested;
        for (; c < (const uint8_t *)b + b->size; c++) {
            if (*c != CANARY) {
                *at = c;
                return "canary overwritten: a write ran past the end of the allocation";
            }
        }
    }
    return NULL;
}

/* Checks that p is a block in use, which kfree and krealloc may change. Returns NULL,
 * or what is wrong and sets *at to where it shows. */
static const char *check_pointer(const void *p, const void **at)
{
    uintptr_t a = (uintptr_t)p;
    *at = p;
    if (a % HEAP_ALIGN || a < heap_start + HEADER || a >= heap_end)
        return "not a pointer from kmalloc: it is outside the heap or not aligned";
    const struct block *b = (const struct block *)p - 1;
    if (b->magic == BLOCK_FREE)
        return DOUBLE_FREE;
    return check_block(b, at);
}

/* Is b a free block that may be on the free list? */
static int free_block_ok(const struct block *b)
{
    return header_in_heap(b) && b->magic == BLOCK_FREE;
}

static __attribute__((noreturn)) void heap_panic(const char *what, const char *fn,
                                                 const void *p, const void *at)
{
    const struct block *b = (const struct block *)p - 1;
    if (header_in_heap(b))
        panic("Kernel heap: %s\n%s(%p): block at %p, magic %08x, size %u, requested %u\n"
              "Problem at %p, called from %p.",
              what, fn, p, (const void *)b, b->magic, b->size, b->requested, at, caller);
    panic("Kernel heap: %s\n%s(%p), called from %p", what, fn, p, caller);
}

/* Checks a free block before kmalloc, kfree or krealloc merge, split or take it: its
 * size must be sane and its neighbours must agree, or the heap would write outside its
 * blocks. */
static void check_free(const struct block *b, const char *fn)
{
    const void *at;
    const char *what = check_block(b, &at);
    if (what)
        heap_panic(what, fn, b + 1, at);
}

/* ---------- the free list ---------- */

static void list_insert(struct block *b)
{
    struct links *l = links(b);
    l->prev = NULL;
    l->next = free_list;
    if (free_list)
        links(free_list)->prev = b;
    free_list = b;
    free_count++;
}

static void list_remove(struct block *b, const char *fn)
{
    struct links *l = links(b);
    if ((l->prev && !free_block_ok(l->prev)) || (l->next && !free_block_ok(l->next)) ||
        (l->prev ? links(l->prev)->next : free_list) != b ||
        (l->next && links(l->next)->prev != b))
        heap_panic("free list links overwritten: a write to freed memory?", fn, payload(b), l);
    if (l->prev)
        links(l->prev)->next = l->next;
    else
        free_list = l->next;
    if (l->next)
        links(l->next)->prev = l->prev;
    free_count--;
}

/* The first free block of at least size bytes, or NULL. */
static struct block *find_fit(uint32_t size)
{
    uint32_t seen = 0;
    for (struct block *b = free_list; b; b = links(b)->next) {
        if (!free_block_ok(b))
            heap_panic("the free list leads to a block that is not free", "kmalloc",
                       payload(b), b);
        if (++seen > free_count)
            heap_panic("the free list loops", "kmalloc", payload(b), b);
        if (b->size >= size) {
            check_free(b, "kmalloc");
            return b;
        }
    }
    return NULL;
}

/* ---------- changing blocks ---------- */

/* Cuts b down to size bytes. If the rest is big enough for a block, it becomes one,
 * marked free but not put on the free list, and is returned; otherwise b stays whole
 * and the result is NULL. */
static struct block *split(struct block *b, uint32_t size)
{
    uint32_t rest = b->size - size;
    if (rest < MIN_BLOCK)
        return NULL;
    struct block *r = (struct block *)((uintptr_t)b + size);
    r->magic = BLOCK_FREE;
    r->size = rest;
    r->prev_size = size;
    r->requested = 0;
    b->size = size;
    struct block *n = next_block(r);
    if (n)
        n->prev_size = rest;
    else
        last = r;
    return r;
}

/* Makes b free (its bytes already counted as free), merges it with a free block on
 * either side, and puts the result on the free list. A merged block's old header keeps
 * the free magic, so a second kfree of it is still a double free. */
static void release(struct block *b, const char *fn)
{
    b->magic = BLOCK_FREE;
    b->requested = 0;
    struct block *n = next_block(b);
    if (n && n->magic == BLOCK_FREE) {
        check_free(n, fn);
        list_remove(n, fn);
        b->size += n->size;
    }
    struct block *p = prev_block(b);
    if (p && p->magic == BLOCK_FREE) {
        p->size += b->size;                     /* p is on the free list already */
        b = p;
    } else {
        list_insert(b);
    }
    struct block *after = next_block(b);
    if (after)
        after->prev_size = b->size;
    else
        last = b;
}

/* Unmaps bytes of the heap from virt and gives their frames back. */
static void unmap_range(uintptr_t virt, uint32_t bytes)
{
    for (uint32_t off = 0; off < bytes; off += PAGE) {
        uint32_t phys;
        if (vmm_translate(virt + off, &phys) == 0 && vmm_unmap(virt + off) == 0)
            pmm_free_frame(phys & ~(PAGE - 1));
    }
}

/* Maps bytes of new pages at virt, each backed by a free frame. If a frame or a page
 * table runs out, gives back what it mapped and returns -1. */
static int map_pages(uintptr_t virt, uint32_t bytes)
{
    for (uint32_t off = 0; off < bytes; off += PAGE) {
        uint32_t frame = pmm_alloc_frame();
        if (!frame || vmm_map(virt + off, frame, VMM_WRITE) != 0) {
            if (frame)
                pmm_free_frame(frame);
            unmap_range(virt, off);
            return -1;
        }
    }
    return 0;
}

/* Maps enough pages at the end of the heap for a free block of size bytes there, and
 * returns that block, or NULL if no frame or no address space is left. It maps at least
 * GROW_MIN, or just what it needs when that much is not to be had. */
static struct block *grow(uint32_t size)
{
    if (last && last->magic == BLOCK_FREE)
        check_free(last, "kmalloc");
    uint32_t have = last && last->magic == BLOCK_FREE ? last->size : 0;
    uint32_t need = align_up(size - have, PAGE);
    uintptr_t window_start, window_end;
    if (vmm_free_window(&window_start, &window_end) != 0 || heap_end >= window_end ||
        need > window_end - heap_end)
        return NULL;
    uint32_t bytes = need < GROW_MIN && GROW_MIN <= window_end - heap_end ? GROW_MIN : need;
    if (map_pages(heap_end, bytes) != 0) {
        if (bytes == need || map_pages(heap_end, need) != 0)
            return NULL;
        bytes = need;
    }

    struct block *b = (struct block *)heap_end;
    heap_end += bytes;
    free_bytes += bytes;
    if (have) {
        last->size += bytes;
        return last;
    }
    b->magic = BLOCK_FREE;
    b->size = bytes;
    b->prev_size = last ? last->size : 0;
    b->requested = 0;
    last = b;
    list_insert(b);
    return b;
}

/* Unmaps the end of the heap when the last block is free and at least min bytes of it
 * lie in whole pages. The block keeps its first page or so. */
static void unmap_free_end(uint32_t min)
{
    if (!last || last->magic != BLOCK_FREE)
        return;
    uintptr_t keep = align_up((uintptr_t)last + MIN_BLOCK, PAGE);
    if (keep >= heap_end || heap_end - keep < min)
        return;
    uint32_t bytes = heap_end - keep;
    unmap_range(keep, bytes);
    last->size -= bytes;
    heap_end = keep;
    free_bytes -= bytes;
}

/* After kfree and krealloc: only once TRIM_MIN of the end is free. */
static void trim(void)
{
    unmap_free_end(TRIM_MIN);
}

/* ---------- public ---------- */

void heap_init(void)
{
    uintptr_t start, end;
    if (vmm_free_window(&start, &end) != 0)
        panic("No free address space above RAM for the kernel heap");
    heap_start = heap_end = start;
}

/* Counts blocks and bytes that the calling thread takes, or gives back if they are negative. */
static void count(int32_t blocks, int32_t bytes)
{
    struct thread *t = thread_current();
    allocations += (uint32_t)blocks;
    used_bytes += (uint32_t)bytes;
    free_bytes -= (uint32_t)bytes;
    changes++;
    t->heap_blocks += blocks;
    t->heap_bytes += bytes;
    t->heap_changes++;
}

/* kmalloc without setting caller, for the heap's own use. */
static void *alloc(size_t size)
{
    uint32_t need = block_size_for(size);
    int limit = blocks_left >= 0 && limited == thread_current();
    if (!need || (limit && blocks_left == 0))
        return NULL;
    struct block *b = find_fit(need);
    if (!b && !(b = grow(need)))
        return NULL;

    if (limit)
        blocks_left--;
    list_remove(b, "kmalloc");
    /* b was free, so the block after it is in use: the rest needs no merging. */
    struct block *rest = split(b, need);
    if (rest)
        list_insert(rest);
    b->magic = BLOCK_USED;
    b->requested = (uint32_t)size;
    fill_canary(b);
    count(1, (int32_t)b->size);
    return payload(b);
}

/* kfree without setting caller; fn names the public function for the panic message. */
static void free_pointer(void *p, const char *fn)
{
    const void *at;
    const char *what = check_pointer(p, &at);
    if (what)
        heap_panic(what, fn, p, at);

    struct block *b = (struct block *)p - 1;
    count(-1, -(int32_t)b->size);
    release(b, fn);
    trim();
}

void *kmalloc(size_t size)
{
    MUTEX_HOLD(&lock);
    caller = __builtin_return_address(0);
    return alloc(size);
}

void *kzalloc(size_t size)
{
    void *p;
    {
        MUTEX_HOLD(&lock);
        caller = __builtin_return_address(0);
        p = alloc(size);
    }
    if (p)
        memset(p, 0, size);
    return p;
}

void kfree(void *p)
{
    MUTEX_HOLD(&lock);
    caller = __builtin_return_address(0);
    if (p)
        free_pointer(p, "kfree");
}

void *krealloc(void *p, size_t size)
{
    MUTEX_HOLD(&lock);
    caller = __builtin_return_address(0);
    if (!p)
        return alloc(size);
    const void *at;
    const char *what = check_pointer(p, &at);
    if (what)
        heap_panic(what, "krealloc", p, at);
    if (size == 0) {
        free_pointer(p, "krealloc");
        return NULL;
    }
    uint32_t need = block_size_for(size);
    if (!need)
        return NULL;

    /* Grow in place into a free block after it, if that is enough. */
    struct block *b = (struct block *)p - 1;
    struct block *n = next_block(b);
    if (b->size < need && n && n->magic == BLOCK_FREE)
        check_free(n, "krealloc");
    if (b->size < need && n && n->magic == BLOCK_FREE && b->size + n->size >= need) {
        list_remove(n, "krealloc");
        count(0, (int32_t)n->size);
        b->size += n->size;
        struct block *after = next_block(b);
        if (after)
            after->prev_size = b->size;
        else
            last = b;
    }

    if (b->size >= need) {
        struct block *rest = split(b, need);
        if (rest) {
            count(0, -(int32_t)rest->size);
            release(rest, "krealloc");
        }
        b->requested = (uint32_t)size;
        fill_canary(b);
        trim();
        return p;
    }

    void *q = alloc(size);
    if (!q)
        return NULL;
    memcpy(q, p, b->requested);                 /* fewer than size: it grew */
    free_pointer(p, "krealloc");
    return q;
}

void heap_trim(void)
{
    MUTEX_HOLD(&lock);
    caller = __builtin_return_address(0);
    if (!last || last->magic != BLOCK_FREE)
        return;
    check_free(last, "heap_trim");
    if ((uintptr_t)last % PAGE) {
        unmap_free_end(PAGE);
        return;
    }
    /* The block starts on a page, so all of it can go. The block before it is in use
     * (free blocks are merged) and ends the heap now, or the heap is empty again. Its
     * header is read before its pages are unmapped. */
    struct block *b = last;
    uint32_t size = b->size;
    list_remove(b, "heap_trim");
    last = prev_block(b);
    heap_end = (uintptr_t)b;
    free_bytes -= size;
    unmap_range((uintptr_t)b, size);
}

void heap_get_stats(struct heap_stats *s)
{
    MUTEX_HOLD(&lock);
    s->start = heap_start;
    s->size = heap_end - heap_start;
    s->used_bytes = used_bytes;
    s->free_bytes = free_bytes;
    s->allocations = allocations;
    const struct thread *t = thread_current();
    s->own_blocks = t->heap_blocks;
    s->own_bytes = t->heap_bytes;
    s->others = changes - t->heap_changes;
}

void heap_fail_after(int n)
{
    MUTEX_HOLD(&lock);
    blocks_left = n;
    limited = thread_current();
}

/* Walks the heap. Returns NULL, or what is wrong, with the block (*bad) and the
 * address (*at) where it shows. */
static const char *walk(const struct block **bad, const void **at)
{
    uint32_t used = 0, free = 0, count = 0, frees = 0;
    const struct block *prev = NULL;
    for (uintptr_t a = heap_start; a < heap_end; a += prev->size) {
        const struct block *b = (const struct block *)a;
        *bad = b;
        const char *what = check_block(b, at);
        if (what)
            return what;
        if (b->magic == BLOCK_USED) {
            used += b->size;
            count++;
        } else {
            if (prev && prev->magic == BLOCK_FREE)
                return "two free blocks side by side: they were not merged";
            free += b->size;
            frees++;
        }
        prev = b;
    }
    *bad = last;
    *at = last;
    if (prev != last)
        return "the pointer to the last block is wrong";

    const struct block *lp = NULL;
    uint32_t listed = 0;
    for (const struct block *b = free_list; b; b = links(b)->next) {
        *bad = b;
        *at = b;
        if (!free_block_ok(b))
            return "the free list leads to a block that is not free";
        if (++listed > frees)
            return "the free list loops or holds a block twice";
        /* A stale header inside a merged block still says free; its neighbours give it
         * away. */
        const char *what = check_block(b, at);
        if (what)
            return what;
        if (links(b)->prev != lp) {
            *at = links(b);
            return "free list links overwritten: a write to freed memory?";
        }
        lp = b;
    }
    *bad = NULL;
    *at = free_list;
    if (listed != frees || listed != free_count)
        return "the free list misses a free block";
    if (used != used_bytes || free != free_bytes || count != allocations ||
        used + free != heap_end - heap_start)
        return "the heap's counts do not match its blocks";
    return NULL;
}

void heap_check(void)
{
    MUTEX_HOLD(&lock);
    caller = __builtin_return_address(0);
    const struct block *bad;
    const void *at;
    const char *what = walk(&bad, &at);
    if (what)
        heap_panic(what, "heap_check", bad ? payload((struct block *)(uintptr_t)bad) : NULL,
                   at);
}

/* ---------- self-test ---------- */

static int all_bytes(const uint8_t *p, uint8_t value, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        if (p[i] != value)
            return 0;
    return 1;
}

/* heap_trim on the empty heap at boot, along its three paths: a short free end after a
 * block in use keeps the page that the free block's first bytes sit in; a free block that
 * starts on a page goes completely, and the block in use before it ends the heap; when
 * that free block is the only block, the heap is empty again. */
static const char *trim_test(void)
{
    const struct block *bad;
    const void *at;
    const char *what;
    if (last || heap_end != heap_start)
        return "the heap is not empty at boot";

    /* The heap grows by 64 KiB for this block and keeps the rest as its free end. */
    uint8_t *e = kmalloc(1000);
    if (!e)
        return "kmalloc returned NULL";
    const struct block *eh = (const struct block *)e - 1;
    uintptr_t e_end = (uintptr_t)eh + eh->size;
    heap_trim();
    if ((what = walk(&bad, &at)))
        return what;
    if (heap_end != align_up(e_end + MIN_BLOCK, PAGE))
        return "heap_trim did not unmap a short free end after a block in use";

    /* f fills the rest of that page, so the heap's last block in use ends on a page. The
     * heap grows by 64 KiB for g; freed, g leaves a free block that starts on a page. */
    uint8_t *f = kmalloc(heap_end - e_end - HEADER - CANARY_MIN), *g = f ? kmalloc(100) : NULL;
    if (!f || !g)
        return "kmalloc returned NULL";
    const struct block *fh = (const struct block *)f - 1;
    if ((uintptr_t)fh + fh->size != (uintptr_t)g - HEADER)
        return "a block did not fill the rest of a page";
    kfree(g);
    heap_trim();
    if ((what = walk(&bad, &at)))
        return what;
    if (last != fh || heap_end != (uintptr_t)fh + fh->size)
        return "heap_trim did not drop a free block that starts on a page";

    kfree(f);
    kfree(e);
    heap_trim();
    if ((what = walk(&bad, &at)))
        return what;
    if (last || heap_end != heap_start)
        return "heap_trim did not drop the heap's only block, a free one";
    return NULL;
}

const char *heap_self_test(void)
{
    const struct block *bad;
    const void *at;
    struct heap_stats before, peak, after;
    heap_get_stats(&before);

    const char *what = trim_test();
    if (what)
        return what;
    if (kmalloc(0) || kmalloc(0xFFFFFFF0u))
        return "kmalloc of 0 bytes or of almost 4 GiB did not return NULL";
    uint8_t *a = kmalloc(1), *b = kmalloc(100), *c = kzalloc(5000), *d = kmalloc(100000);
    if (!a || !b || !c || !d)
        return "kmalloc returned NULL";
    if (((uintptr_t)a | (uintptr_t)b | (uintptr_t)c | (uintptr_t)d) % HEAP_ALIGN)
        return "an allocation is not 16-byte aligned";
    if (!all_bytes(c, 0, 5000))
        return "kzalloc did not clear the memory";
    a[0] = 0x11;
    memset(b, 0x22, 100);
    memset(c, 0x33, 5000);
    memset(d, 0x44, 100000);
    what = walk(&bad, &at);
    if (what)
        return what;
    heap_get_stats(&peak);

    /* The checks must catch damage: a byte written past the end of a, a wrong link
     * between c and d, a double free of b, and a wrong size in b's free header. */
    a[1] ^= 0xFF;
    what = check_pointer(a, &at);
    a[1] ^= 0xFF;
    if (!what || at != a + 1)
        return "a write past the end of an allocation went unnoticed";
    struct block *dh = (struct block *)d - 1;
    dh->prev_size += HEAP_ALIGN;
    what = check_pointer(c, &at);
    dh->prev_size -= HEAP_ALIGN;
    if (!what || at != dh)
        return "an overwritten header of the next block went unnoticed";
    kfree(b);
    if (check_pointer(b, &at) != DOUBLE_FREE)
        return "a double free went unnoticed";
    struct block *bh = (struct block *)b - 1;   /* free now, between a and c */
    bh->size += 4 * PAGE;
    what = check_block(bh, &at);
    bh->size -= 4 * PAGE;
    if (!what)
        return "an overwritten size of a free block went unnoticed";

    /* krealloc keeps the contents: shrinking in place, growing into the free block
     * that b left, and moving. */
    uint8_t *d2 = krealloc(d, 200);
    if (d2 != d || !all_bytes(d2, 0x44, 200))
        return "krealloc did not shrink a block in place, keeping its contents";
    uint8_t *a2 = krealloc(a, 90);
    if (a2 != a || a2[0] != 0x11)
        return "krealloc did not grow a block into the free block after it";
    uint8_t *c2 = krealloc(c, 9000);
    if (!c2 || !all_bytes(c2, 0x33, 5000))
        return "krealloc lost the contents of a block it moved";

    kfree(a2);
    kfree(c2);
    kfree(d2);
    if ((what = walk(&bad, &at)))
        return what;
    heap_get_stats(&after);
    if (after.allocations != before.allocations || after.used_bytes != before.used_bytes)
        return "the heap did not get back to where it started";
    if (after.size >= peak.size)
        return "the heap did not unmap its free end";
    return NULL;
}
