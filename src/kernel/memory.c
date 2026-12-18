#include "kernel/memory.h"
#include "kernel/multiboot.h"

#include <stdint.h>

#define FOUR_GIB ((uint64_t)1 << 32)

static uint32_t to_kib(uint64_t bytes)
{
    uint64_t kib = bytes >> 10;                 /* shift, not divide: no libgcc needed */
    return kib > UINT32_MAX ? UINT32_MAX : (uint32_t)kib;
}

void memory_usable(const struct multiboot_info *mbi, struct memory_usable *u)
{
    uint64_t below = 0, above = 0;

    if (mbi->flags & MB_INFO_MEM_MAP) {
        uintptr_t p = mbi->mmap_addr;
        uintptr_t end = mbi->mmap_addr + mbi->mmap_length;
        while (p < end) {
            const struct multiboot_mmap_entry *e = (const struct multiboot_mmap_entry *)p;
            p += e->size + sizeof(e->size);
            if (e->type != 1)
                continue;
            uint64_t start = e->addr, stop = e->addr + e->len;
            if (stop < start)
                stop = UINT64_MAX;              /* saturate instead of wrapping around */
            if (start < FOUR_GIB)
                below += (stop < FOUR_GIB ? stop : FOUR_GIB) - start;
            if (stop > FOUR_GIB)
                above += stop - (start > FOUR_GIB ? start : FOUR_GIB);
        }
    } else if (mbi->flags & MB_INFO_MEMORY) {
        below = ((uint64_t)mbi->mem_lower + mbi->mem_upper) << 10;
    }
    u->below_4g_kib = to_kib(below);
    u->above_4g_kib = to_kib(above);
}

uint32_t memory_mib_tenths(uint32_t kib)
{
    return (uint32_t)(((uint64_t)kib * 10) >> 10);
}
