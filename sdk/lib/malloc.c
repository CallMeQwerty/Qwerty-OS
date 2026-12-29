#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <qwerty/sys.h>

/* The kernel gives whole pages, at any address. Each such area is filled with blocks from its start
 * to its end, where a header without a block stands. An area without a block in use goes back to
 * the kernel. A program has one thread, so there is no lock. */

/* In front of each block, in use or not. */
struct block {
    uint32_t magic;
    uint32_t size;                              /* with this header; 0 at the end of the area */
    uint32_t before;                            /* size of the block before; 0 for the first */
    uint32_t unused;                            /* what follows has to be aligned to 16 bytes */
};

/* After the header of a block that is free. */
struct links {
    struct block *next, *prev;
};

#define USED     0xA110CA7Eu
#define FREE     0xF4EEB10Cu
#define HEADER   ((uint32_t)sizeof(struct block))
#define ALIGN    16u
#define SMALLEST (HEADER + ALIGN)               /* has room for the links */
#define PAGE     4096u
#define AREA     (16 * PAGE)                    /* what it asks for if less would do */
#define LARGEST  0x7FFFFFFFu                    /* so that adding a header cannot overflow */

_Static_assert(sizeof(struct block) == ALIGN, "a block starts at the wrong address");
_Static_assert(sizeof(struct links) <= ALIGN, "the smallest block has no room for the links");

static struct block *free_list;
/* An area without a block in use that stays, so that a program that takes and gives back one block
 * again and again does not ask the kernel each time. It is in the list too. */
static struct block *spare;

static struct links *links(struct block *b)
{
    return (struct links *)(b + 1);
}

static struct block *after(struct block *b)
{
    return (struct block *)((char *)b + b->size);
}

static struct block *before(struct block *b)
{
    return (struct block *)((char *)b - b->before);
}

/* ---------- mistakes of the program ---------- */

/* A program that goes on now would sooner or later use the same memory for two things. */
static _Noreturn void stop(const char *why)
{
    static const char start[] = "The program has to end: ";
    sys_write(SYS_HANDLE_ERROR, start, sizeof(start) - 1);
    sys_write(SYS_HANDLE_ERROR, why, strlen(why));
    sys_write(SYS_HANDLE_ERROR, "\n", 1);
    abort();
}

static int is_block(const struct block *b)
{
    return b->magic == USED || b->magic == FREE;
}

/* The block in use at p, once its header and those next to it fit together. */
static struct block *used_block(void *p)
{
    struct block *b = (struct block *)p - 1;
    if ((uintptr_t)p % ALIGN)
        stop("free or realloc with an address that is not from malloc");
    if (b->magic == FREE)
        stop("free or realloc with memory that is free already");
    if (b->magic != USED)
        stop("free or realloc with an address that is not from malloc, or a write before it");
    if (b->size < SMALLEST || b->size % ALIGN || !is_block(after(b)) || after(b)->before != b->size)
        stop("a write behind the end of memory from malloc");
    if (b->before % ALIGN ||
        (b->before && (!is_block(before(b)) || before(b)->size != b->before)))
        stop("a write before the start of memory from malloc");
    return b;
}

/* ---------- blocks that are free ---------- */

static void list_insert(struct block *b)
{
    b->magic = FREE;
    *links(b) = (struct links){ free_list, NULL };
    if (free_list)
        links(free_list)->prev = b;
    free_list = b;
}

static void list_remove(struct block *b)
{
    struct links l = *links(b);
    if (b->size % ALIGN || after(b)->before != b->size ||
        (l.prev ? links(l.prev)->next : free_list) != b || (l.next && links(l.next)->prev != b))
        stop("a write to memory that is free");
    if (l.prev)
        links(l.prev)->next = l.next;
    else
        free_list = l.next;
    if (l.next)
        links(l.next)->prev = l.prev;
    if (b == spare)
        spare = NULL;
}

/* Gives b another size. The header after it has to know. */
static void resize(struct block *b, uint32_t size)
{
    b->size = size;
    after(b)->before = size;
}

/* Gives the area of b, which is not in the list, back to the kernel. If that fails, it stays in use
 * here. */
static void give_back(struct block *b)
{
    if (sys_unmap(b, b->size + HEADER) < 0)
        list_insert(b);
}

static void give_back_spare(void)
{
    struct block *b = spare;
    list_remove(b);
    give_back(b);
}

/* A new area, with one free block that has room for size bytes. Returns 0, or -1 without memory. */
static int add_area(uint32_t size)
{
    uint32_t least = (size + HEADER + PAGE - 1) & ~(PAGE - 1);
    uint32_t bytes = least < AREA ? AREA : least;
    void *address;
    int result = sys_map(bytes, &address);
    if (result < 0 && bytes > least)
        result = sys_map(bytes = least, &address);
    if (result < 0 && spare) {                  /* which is too small, or it would be in use now */
        give_back_spare();
        result = sys_map(bytes, &address);
    }
    if (result < 0)
        return -1;
    struct block *b = address;
    b->before = 0;
    b->size = bytes - HEADER;
    after(b)->magic = USED;                     /* nothing can grow into it */
    after(b)->size = 0;
    after(b)->before = b->size;
    list_insert(b);
    return 0;
}

/* Makes a block free that is not in the list, together with free ones next to it. */
static void release(struct block *b)
{
    b->magic = FREE;                            /* also if it is a part of another one soon */
    if (after(b)->magic == FREE) {
        list_remove(after(b));
        resize(b, b->size + after(b)->size);
    }
    if (b->before && before(b)->magic == FREE) {
        uint32_t size = b->size;
        b = before(b);
        list_remove(b);
        resize(b, b->size + size);
    }
    int whole = !b->before && !after(b)->size;
    if (whole && (b->size + HEADER > AREA || (spare && spare->size >= b->size))) {
        give_back(b);
        return;
    }
    if (whole) {
        if (spare)
            give_back_spare();                  /* a smaller one, from when memory was short */
        spare = b;
    }
    list_insert(b);
}

/* A block that is free and has room for size bytes, or NULL. */
static struct block *find(uint32_t size)
{
    for (struct block *b = free_list; b; b = links(b)->next) {
        if ((uintptr_t)b % ALIGN || b->magic != FREE)
            stop("a write to memory that is free");
        if (b->size >= size)
            return b;
    }
    return NULL;
}

/* Cuts off what a block in use has more than size bytes, if that is enough for a block. A large
 * block, which has an area of its own, keeps the rest of its last page: a small block in there
 * would keep the whole area from going back. */
static void cut(struct block *b, uint32_t size)
{
    uint32_t rest = b->size - size;
    if (rest < SMALLEST || (size + HEADER > AREA && rest < PAGE))
        return;
    resize(b, size);
    resize(after(b), rest);
    release(after(b));
}

/* ---------- the functions of the C standard ---------- */

/* The size of a block with room for size bytes, or 0 if there can be none. */
static uint32_t block_size(size_t size)
{
    if (size > LARGEST - PAGE)
        return 0;
    uint32_t n = (HEADER + (uint32_t)size + ALIGN - 1) & ~(ALIGN - 1);
    return n < SMALLEST ? SMALLEST : n;
}

void *malloc(size_t size)
{
    uint32_t need = block_size(size);
    struct block *b = need ? find(need) : NULL;
    if (!b && need && add_area(need) == 0)
        b = find(need);
    if (!b) {
        errno = ENOMEM;
        return NULL;
    }
    list_remove(b);
    b->magic = USED;
    cut(b, need);
    return b + 1;
}

void free(void *p)
{
    if (p)
        release(used_block(p));
}

void *calloc(size_t count, size_t size)
{
    size_t bytes;
    if (__builtin_mul_overflow(count, size, &bytes))
        bytes = SIZE_MAX;                       /* malloc refuses it */
    void *p = malloc(bytes);
    if (p)
        memset(p, 0, bytes);
    return p;
}

void *realloc(void *p, size_t size)
{
    if (!p)
        return malloc(size);
    struct block *b = used_block(p);
    uint32_t need = block_size(size);
    if (need && need > b->size && after(b)->magic == FREE && b->size + after(b)->size >= need) {
        list_remove(after(b));
        resize(b, b->size + after(b)->size);
    }
    if (need && need <= b->size) {
        cut(b, need);
        return p;
    }
    void *q = malloc(size);
    if (q) {
        memcpy(q, p, b->size - HEADER);         /* it is larger, or there would be room here */
        release(b);
    }
    return q;
}
