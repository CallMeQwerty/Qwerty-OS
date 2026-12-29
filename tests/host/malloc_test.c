/* Tests malloc for programs, sdk/lib/malloc.c, with a simulated kernel: sys_map and sys_unmap are
 * below. Memory that was given back, and what lies next to an area, cannot be used, so that a use
 * ends the test. libc_names.h gives the functions other names, such as q_malloc. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

void *q_malloc(size_t);
void *q_calloc(size_t, size_t);
void *q_realloc(void *, size_t);
void q_free(void *);
char *q_strdup(const char *);
extern int q_errno;

#define CHECK(ok, ...) do { \
        if (!(ok)) { \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #ok); \
            printf(__VA_ARGS__); \
            printf("\n"); \
            exit(1); \
        } \
    } while (0)

/* The same numbers on every machine (xorshift32). */
static uint32_t rnd(void)
{
    static uint32_t x = 0x51574552;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

/* ---------- the kernel ---------- */

#define PAGE      4096u
#define KEPT      65536u                        /* what malloc may keep without a block in use */
#define MAX_AREAS 4096

static struct { char *at; uint32_t size; } areas[MAX_AREAS];
static uint32_t mapped, limit = UINT32_MAX;     /* bytes */
static int maps, unmaps, refuse_unmap;

int sys_map(uint32_t size, void **address)
{
    CHECK(size && size % PAGE == 0, "sys_map with %u bytes", size);
    if (size > limit || mapped > limit - size)
        return -18;
    int i = 0;
    while (areas[i].at)
        CHECK(++i < MAX_AREAS, "too many areas");
    char *p = mmap(NULL, size + 2 * PAGE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED && mprotect(p + PAGE, size, PROT_READ | PROT_WRITE) == 0, "mmap");
    memset(p + PAGE, 0xA5, size);               /* malloc must not count on zeros */
    areas[i].at = p + PAGE;
    areas[i].size = size;
    mapped += size;
    maps++;
    *address = p + PAGE;
    return 0;
}

int sys_unmap(void *address, uint32_t size)
{
    int i = 0;
    if (refuse_unmap)
        return -12;
    while (areas[i].at != address)
        CHECK(++i < MAX_AREAS, "%p is not an area", address);
    CHECK(areas[i].size == size, "%u of %u bytes", size, areas[i].size);
    munmap(areas[i].at - PAGE, size + 2 * PAGE);
    areas[i].at = NULL;
    mapped -= size;
    unmaps++;
    return 0;
}

static char said[200];
static const char *expected;

int32_t sys_write(int handle, const void *buf, uint32_t len)
{
    CHECK(handle == 2 && strlen(said) + len < sizeof(said), "written to %d: %u", handle, len);
    strncat(said, buf, len);
    return (int32_t)len;
}

_Noreturn void q_abort(void)
{
    char want[sizeof(said)];
    snprintf(want, sizeof(want), "The program has to end: %s\n", expected ? expected : "-");
    CHECK(strcmp(said, want) == 0, "%s", said);
    _exit(0);
}

/* ---------- random use ---------- */

#define SLOTS 200

static struct slot { unsigned char *p; uint32_t size, seed; } slots[SLOTS];

static unsigned char pattern(uint32_t seed, uint32_t i)
{
    return (unsigned char)((seed >> (8 * (i % 4))) ^ (i / 4) ^ (i >> 10));
}

static void fill(struct slot *s, uint32_t from)
{
    for (uint32_t i = from; i < s->size; i++)
        s->p[i] = pattern(s->seed, i);
}

static void verify(const struct slot *s, uint32_t size)
{
    for (uint32_t i = 0; i < size; i++)
        CHECK(s->p[i] == pattern(s->seed, i), "byte %u of %u at %p", i, s->size, (void *)s->p);
}

static uint32_t random_size(void)
{
    uint32_t r = rnd() % 1000;
    if (r < 700)
        return rnd() % 128;                     /* 0 too */
    if (r < 950)
        return rnd() % 4100;
    if (r < 995)
        return rnd() % 70000;                   /* around the size of an area */
    return rnd() % 400000;
}

/* A result with memory has to be aligned. One without is right only if the kernel had none. */
static int got(const void *p)
{
    CHECK((uintptr_t)p % 16 == 0, "%p is not aligned", p);
    CHECK(p ? q_errno == 0 : q_errno == 18 && limit != UINT32_MAX, "%p, errno %d", p, q_errno);
    q_errno = 0;
    return p != NULL;
}

static void step(struct slot *s)
{
    uint32_t size = random_size();
    if (!s->p) {
        int clear = rnd() % 4 == 0;
        s->p = clear ? q_calloc(size / 4, 4) : q_malloc(size);
        if (!got(s->p))
            return;
        s->size = clear ? size / 4 * 4 : size;
        for (uint32_t i = 0; clear && i < s->size; i++)
            CHECK(s->p[i] == 0, "calloc(%u) left byte %u", size, i);
        s->seed = rnd();
        fill(s, 0);
        return;
    }
    if (rnd() % 2) {
        verify(s, s->size);
        q_free(s->p);
        s->p = NULL;
        return;
    }
    void *p = q_realloc(s->p, size);
    if (!got(p)) {
        verify(s, s->size);                     /* the old one is still there */
        return;
    }
    s->p = p;
    uint32_t old = s->size;
    verify(s, size < old ? size : old);
    s->size = size;
    fill(s, size < old ? size : old);
}

static void free_all(void)
{
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].p)
            verify(&slots[i], slots[i].size);
        q_free(slots[i].p);
        slots[i].p = NULL;
    }
    CHECK(mapped <= KEPT, "%u bytes are left", mapped);
}

static void test_random(void)
{
    for (int round = 0; round < 40; round++) {
        /* In every other round there is no memory from time to time. */
        for (int i = 0; i < 10000; i++) {
            if (round % 2 && i % 100 == 0)
                limit = mapped + rnd() % 3 * PAGE * (rnd() % 20);
            step(&slots[rnd() % SLOTS]);
        }
        limit = UINT32_MAX;
        free_all();
    }
    CHECK(maps > 1000 && unmaps > 1000, "only %d and %d calls", maps, unmaps);
}

/* ---------- what it promises ---------- */

static void test_limits(void)
{
    static const size_t too_large[] = { SIZE_MAX, SIZE_MAX - 15, 0x100000000u, 0xFFFFFFF0u,
                                        0x80000000u, 0x7FFFFFFFu };
    int before = maps;
    char *p = q_malloc(10);
    CHECK(p, "malloc(10)");
    for (size_t i = 0; i < sizeof(too_large) / sizeof(too_large[0]); i++) {
        q_errno = 0;
        CHECK(!q_malloc(too_large[i]) && q_errno == 18, "malloc(%zx)", too_large[i]);
        q_errno = 0;
        CHECK(!q_realloc(p, too_large[i]) && q_errno == 18, "realloc(%zx)", too_large[i]);
    }
    q_errno = 0;
    CHECK(!q_calloc(SIZE_MAX / 2, 3) && q_errno == 18, "calloc with an overflow");
    CHECK(maps <= before + 1, "it asked the kernel for the impossible");
    q_errno = 5;
    q_free(p);
    q_free(NULL);
    CHECK(q_errno == 5, "free changed errno to %d", q_errno);
    q_errno = 0;

    void *a = q_malloc(0), *b = q_malloc(0), *c = q_realloc(NULL, 0), *d = q_calloc(0, 5);
    CHECK(a && b && c && d && a != b && b != c && c != d, "no address for 0 bytes");
    a = q_realloc(a, 0);
    CHECK(a, "realloc(a, 0)");
    q_free(a), q_free(b), q_free(c), q_free(d);
}

static void test_kernel_calls(void)
{
    /* The same block again and again, and a few in between, need no new area. */
    q_free(q_malloc(100));
    int before = maps;
    for (int i = 0; i < 1000; i++) {
        void *p = q_malloc(100), *q = q_malloc(20000);
        q_free(p);
        q_free(q);
    }
    CHECK(maps == before, "%d calls", maps - before);

    /* A large one goes back at once. */
    uint32_t kept = mapped;
    void *p = q_malloc(1000000);
    CHECK(p && mapped >= kept + 1000000 && mapped < kept + 1000000 + 2 * PAGE, "%u bytes", mapped);
    q_free(p);
    CHECK(mapped == kept, "%u bytes, not %u", mapped, kept);

    /* When it shrinks, whole pages of it can be used again. */
    p = q_malloc(1000000);
    CHECK(q_realloc(p, 100000) == p, "it moves to shrink");
    before = maps;
    void *in_the_rest = q_malloc(800000);
    CHECK(in_the_rest && maps == before, "%d calls", maps - before);
    q_free(in_the_rest);
    q_free(p);
    CHECK(mapped == kept, "%u bytes, not %u", mapped, kept);

    /* Sizes that just fit into whole pages, or just do not. */
    for (uint32_t size = 2 * KEPT - 64; size <= 2 * KEPT + 16; size++) {
        char *q = q_malloc(size);
        CHECK(q, "malloc(%u), errno %d", size, q_errno);
        memset(q, 1, size);
        q_free(q);
    }

    /* If the kernel does not take it back, it stays in use. */
    p = q_malloc(1000000);
    refuse_unmap = 1;
    q_free(p);
    refuse_unmap = 0;
    before = maps;
    p = q_malloc(900000);
    CHECK(p && maps == before && q_errno == 0, "%d calls, errno %d", maps - before, q_errno);
    q_free(p);
    CHECK(mapped == kept, "%u bytes, not %u", mapped, kept);
}

static void test_little_memory(void)
{
    /* All that is kept is in use, and the kernel has only one more page. */
    void *all = q_malloc(KEPT - 32);
    limit = mapped + PAGE;
    void *p = q_malloc(PAGE - 32), *q = q_malloc(1);
    CHECK(all && p && !q && q_errno == 18, "%p, %p, %p", all, p, q);
    q_errno = 0;
    limit = UINT32_MAX;

    /* A page is all that is kept now. Three pages would be less than malloc likes to ask for, but
     * enough, so there is no need to give it back. */
    q_free(p);
    limit = mapped + 3 * PAGE;
    p = q_malloc(2 * PAGE);
    CHECK(p && mapped == KEPT + 4 * PAGE, "%p, %u bytes", p, mapped);
    q_free(p);
    limit = UINT32_MAX;

    /* It must not stay so when there is memory again. */
    int before = maps;
    for (int i = 0; i < 1000; i++)
        q_free(q_malloc(20000));
    CHECK(maps == before + 1, "%d calls", maps - before);

    /* The other way round: a page does not take the place of more. */
    void *rest = q_malloc(KEPT - 32);
    limit = mapped + PAGE;
    p = q_malloc(100);
    limit = UINT32_MAX;
    CHECK(rest && p && mapped == 2 * KEPT + PAGE, "%u bytes", mapped);
    q_free(all);
    q_free(rest);
    q_free(p);
    before = maps;
    q_free(q_malloc(KEPT - 32));
    CHECK(mapped == KEPT && maps == before, "%u bytes, %d calls", mapped, maps - before);

    /* What is kept goes back if that makes room for something else, and stays in use if not. */
    limit = KEPT + 8 * PAGE;
    refuse_unmap = 1;
    CHECK(!q_malloc(90000) && q_errno == 18, "errno %d", q_errno);
    q_errno = 0;
    refuse_unmap = 0;
    before = maps;
    q_free(q_malloc(KEPT - 32));
    CHECK(maps == before, "what is kept is lost");
    p = q_malloc(90000);
    CHECK(p && q_errno == 0 && mapped < 90000 + PAGE, "%u bytes, errno %d", mapped, q_errno);
    limit = UINT32_MAX;
    q_free(p);
}

/* A small block must not keep the area of a large one from going back. */
static void test_growing(void)
{
    static const uint32_t start[] = { KEPT - 16, 100000 };
    for (size_t i = 0; i < sizeof(start) / sizeof(start[0]); i++) {
        void *small[20], *p = NULL;
        uint32_t size = start[i];
        for (int n = 0; n < 20; n++, size += size / 4) {
            p = q_realloc(p, size);
            small[n] = q_malloc(40);
            CHECK(p && small[n], "%u bytes", size);
        }
        CHECK(mapped < size + 2 * KEPT, "%u bytes for %u", mapped, size);
        q_free(p);
        CHECK(mapped == KEPT, "%u bytes for 20 small blocks", mapped);
        for (int n = 0; n < 20; n++)
            q_free(small[n]);
    }
}

static void test_in_place(void)
{
    char *p = q_malloc(1000), *end = q_malloc(1);
    CHECK(q_realloc(p, 300) == p, "smaller");
    CHECK(q_malloc(600) == p + 320, "the rest is not free");
    q_free(p + 320);
    CHECK(q_realloc(p, 500) == p, "larger, with more room behind it than it needs");
    CHECK(q_malloc(400) == p + 528, "what it does not need is not free");
    q_free(p + 528);
    CHECK(q_realloc(p, 1000) == p, "larger, with room behind it");
    CHECK(q_realloc(p, 1000) == p, "the same");
    char *q = q_realloc(p, 2000);
    CHECK(q && q != p, "larger, without room");
    q_free(q);
    q_free(end);
}

static void test_strdup(void)
{
    char text[200];
    memset(text, 'x', sizeof(text));
    for (size_t len = 0; len < sizeof(text); len++) {
        text[len] = '\0';
        char *copy = q_strdup(text), *next = q_malloc(1);
        CHECK(copy && copy != text && strcmp(copy, text) == 0, "%zu characters", len);
        q_free(next);                           /* notices a write past the end of the copy */
        q_free(copy);
        text[len] = 'x';
    }
    static char large[KEPT + 1];                /* more than malloc keeps */
    memset(large, 'x', KEPT);
    limit = mapped;
    CHECK(!q_strdup(large) && q_errno == 18, "errno %d without memory", q_errno);
    q_errno = 0;
    limit = UINT32_MAX;
}

/* ---------- mistakes ---------- */

/* The header in front of p, as malloc.c has it. */
enum { MAGIC, SIZE, BEFORE };

static uint32_t *header(void *p)
{
    return (uint32_t *)p - 4;
}

static void twice(void)
{
    char *p = q_malloc(100);
    q_malloc(100);
    q_free(p);
    q_free(p);
}

static void twice_merged(void)                  /* it is a part of the block before by then */
{
    char *p = q_malloc(100), *q = q_malloc(100);
    q_malloc(100);
    q_free(p);
    q_free(q);
    q_free(q);
}

static void realloc_freed(void)
{
    char *p = q_malloc(100);
    q_malloc(100);
    q_free(p);
    q_realloc(p, 10);
}

static void not_aligned(void)
{
    q_free((char *)q_malloc(100) + 1);
}

static void inside(void)
{
    q_free((char *)q_calloc(100, 1) + 48);
}

static void past_the_end(void)
{
    char *p = q_malloc(96);
    q_malloc(100);
    p[96] = 0;
    q_free(p);
}

static void past_the_end_unseen(void)           /* the magic number is still there */
{
    char *p = q_malloc(100);
    header(q_malloc(100))[BEFORE] += 16;
    q_free(p);
}

static void before_the_start(void)
{
    q_malloc(100);
    char *q = q_malloc(100);
    header(q)[BEFORE] -= 16;
    q_free(q);
}

static void before_the_start_text(void)         /* so far away that nothing can be read there */
{
    q_malloc(100);
    char *q = q_malloc(100);
    memset(&header(q)[BEFORE], 'x', 4);
    q_free(q);
}

static void before_the_start_other(void)        /* there is a block, but of another size */
{
    char *p = q_malloc(100);
    q_malloc(100);
    char *q = q_malloc(100);
    header(q)[BEFORE] = (uint32_t)(q - p);
    q_free(q);
}

static void before_the_start_no_block(void)     /* there is the right size, but no block */
{
    q_calloc(100, 1);
    char *q = q_malloc(100);
    header(q)[BEFORE] = 64;
    header(q - 64)[SIZE] = 64;
    q_free(q);
}

static void size_overwritten(void)
{
    char *p = q_malloc(100);
    header(p)[SIZE] = 0;
    q_free(p);
}

static void write_after_free(void)
{
    char *p = q_malloc(100);
    q_malloc(100);
    char *q = q_malloc(100);
    q_malloc(100);
    q_free(p);
    q_free(q);                                  /* is in the list in front of p now */
    memset(p, 0, 100);
    q_malloc(100);
}

static void text_after_free(void)               /* the next block is at no address of a block */
{
    char *p = q_malloc(100);
    q_malloc(100);
    q_free(p);
    memset(p, 'x', sizeof(void *));
    q_malloc(200);
}

static void link_after_free(void)               /* only the way back in the list */
{
    char *p = q_malloc(1000);
    q_malloc(100);
    char *q = q_malloc(100);
    q_malloc(100);
    q_free(p);
    q_free(q);
    ((void **)(void *)p)[1] = NULL;
    q_malloc(1000);
}

static void header_after_free(void)
{
    char *p = q_malloc(100);
    q_malloc(100);
    q_free(p);
    header(p)[MAGIC] = 0;
    q_malloc(200);
}

static void size_after_free(void)               /* the next block would reach into the one behind */
{
    char *p = q_malloc(96);
    q_calloc(1000, 1);
    q_free(p);
    header(p)[SIZE] = 1008;
    q_malloc(500);
}

static void size_text_after_free(void)
{
    char *p = q_malloc(96);
    q_malloc(100);
    q_free(p);
    memset(&header(p)[SIZE], 'x', 4);
    q_malloc(500);
}

static void test_mistakes(void)
{
    static const struct { void (*make)(void); const char *text; } mistakes[] = {
        { twice, "free or realloc with memory that is free already" },
        { twice_merged, "free or realloc with memory that is free already" },
        { realloc_freed, "free or realloc with memory that is free already" },
        { not_aligned, "free or realloc with an address that is not from malloc" },
        { inside, "free or realloc with an address that is not from malloc, or a write before it" },
        { past_the_end, "a write behind the end of memory from malloc" },
        { past_the_end_unseen, "a write behind the end of memory from malloc" },
        { before_the_start, "a write before the start of memory from malloc" },
        { before_the_start_text, "a write before the start of memory from malloc" },
        { before_the_start_other, "a write before the start of memory from malloc" },
        { before_the_start_no_block, "a write before the start of memory from malloc" },
        { size_overwritten, "a write behind the end of memory from malloc" },
        { write_after_free, "a write to memory that is free" },
        { text_after_free, "a write to memory that is free" },
        { link_after_free, "a write to memory that is free" },
        { size_after_free, "a write to memory that is free" },
        { size_text_after_free, "a write to memory that is free" },
        { header_after_free, "a write to memory that is free" },
    };
    for (size_t i = 0; i < sizeof(mistakes) / sizeof(mistakes[0]); i++) {
        fflush(stdout);
        pid_t child = fork();                   /* it cannot go on after a mistake */
        CHECK(child >= 0, "fork");
        if (child == 0) {
            expected = mistakes[i].text;
            mistakes[i].make();
            printf("mistake %zu was not noticed\n", i);
            fflush(stdout);
            _exit(1);
        }
        int status;
        CHECK(waitpid(child, &status, 0) == child && status == 0, "mistake %zu: %x", i, status);
    }
}

int main(void)
{
    test_limits();
    test_in_place();
    test_kernel_calls();
    test_little_memory();
    test_growing();
    test_strdup();
    test_mistakes();
    test_random();
    printf("All tests of malloc passed.\n");
    return 0;
}
