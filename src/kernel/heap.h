#ifndef QWERTY_KERNEL_HEAP_H
#define QWERTY_KERNEL_HEAP_H

#include <stddef.h>
#include <stdint.h>

/* The kernel heap: a first-fit free-list allocator in the free window of the address
 * space above the RAM map (vmm_free_window). It grows by mapping new frames from the
 * page frame allocator and gives pages at its end back when enough of them are free.
 *
 * Every block starts with a 16-byte header and every pointer handed out is 16-byte
 * aligned. The heap checks itself as it goes: a header magic tells blocks in use from
 * free ones, a canary after each allocation catches writes past its end, and kfree and
 * krealloc check a block's neighbours before they touch it. Anything wrong (a double
 * free, a pointer the heap did not hand out, an overwritten header or canary) panics
 * with what was wrong and where.
 *
 * Any thread may use the heap. A mutex protects it, so interrupt handlers must not. */

#define HEAP_ALIGN 16

/* Finds the heap's place in the address space. Call once, after vmm_init(). Panics if
 * the address space has no free window. The heap maps nothing until it is used. */
void heap_init(void);

/* Returns size bytes, 16-byte aligned and not cleared, or NULL if size is 0 or no
 * memory or address space is left. */
void *kmalloc(size_t size);
/* kmalloc, with the bytes cleared. */
void *kzalloc(size_t size);
/* Resizes the allocation at p, in place if it can, and returns where it is now. The
 * first min(old size, size) bytes stay as they were. krealloc(NULL, size) is
 * kmalloc(size); krealloc(p, 0) frees p and returns NULL. If memory runs out it returns
 * NULL and p stays allocated. */
void *krealloc(void *p, size_t size);
/* Gives back an allocation. kfree(NULL) does nothing. */
void kfree(void *p);

struct heap_stats {
    uintptr_t start;                            /* first address of the heap */
    uint32_t size;                              /* bytes mapped: used_bytes + free_bytes */
    uint32_t used_bytes;                        /* in blocks in use, headers included */
    uint32_t free_bytes;                        /* in free blocks inside the heap */
    uint32_t allocations;                       /* blocks in use */
    /* What the calling thread, and those that it joined, took less what they gave back. That can
     * be less than nothing, if they freed what others allocated. */
    int32_t own_blocks, own_bytes;
    uint32_t others;                            /* how often the other threads did either */
};

/* A test that something gives back all its memory compares own_blocks and own_bytes before and
 * after: another thread can use the heap in between. The size of the heap, and the number of free
 * page frames, can only be compared if others is still the same. */
void heap_get_stats(struct heap_stats *s);

/* Unmaps the pages of a free block at the end of the heap, however few, apart from the
 * page or two that its first 32 bytes (its header and free list links) sit in; kfree and
 * krealloc do that only once 64 KiB can go. A free last block that starts on a page goes
 * completely. Afterwards the heap's size depends only on where its last block in use
 * ends, so a test can compare it before and after a run. */
void heap_trim(void);

/* Walks every block and the free list and checks headers, canaries, neighbours and the
 * counts. Panics on the first problem. */
void heap_check(void);

/* For tests of what a caller does when memory runs out: the heap hands out n more blocks to the
 * calling thread and then none, until heap_fail_after(-1). A krealloc that need not move its
 * block still works. The other threads notice nothing; one thread at a time can use this. */
void heap_fail_after(int n);

/* A quick check of the heap at boot: allocates, resizes and frees a few blocks, checks
 * that a damaged canary and a double free are detected, and that the heap ends up as it
 * started. Returns NULL if every check passed, else what failed. */
const char *heap_self_test(void);

/* The long test behind the shell's heaptest command (kernel/heap_stress.c): the given
 * number of random kmalloc, kzalloc, krealloc and kfree calls of 1 byte to 64 KiB,
 * every byte checked against a pattern and the whole heap checked as it goes. Prints
 * what it did and "heaptest: passed", or what failed. Returns 0 if it passed. */
int heap_stress_test(uint32_t operations);

/* heaptest oom: runs the heap out of memory. A kmalloc and a krealloc larger than the
 * free RAM must return NULL and give back every frame they mapped, apart from page
 * tables; then 64 KiB blocks fill the heap until kmalloc returns NULL, and freeing them
 * must leave the heap and the free frames as they were. Meant for a small -m: with
 * plenty of RAM the address space runs out first. Returns 0 if it passed. */
int heap_oom_test(void);

#endif
