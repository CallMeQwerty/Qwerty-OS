#include "kernel/memory.h"
#include "kernel/multiboot.h"

#include <stdint.h>

uint32_t memory_usable_mib(const struct multiboot_info *mbi)
{
    if (mbi->flags & MB_INFO_MEM_MAP) {
        uint64_t total = 0;
        uintptr_t p   = mbi->mmap_addr;
        uintptr_t end = mbi->mmap_addr + mbi->mmap_length;
        while (p < end) {
            const struct multiboot_mmap_entry *e = (const struct multiboot_mmap_entry *)p;
            if (e->type == 1)
                total += e->len;
            p += e->size + sizeof(e->size);
        }
        return (uint32_t)(total >> 20);         /* shift, not divide: no libgcc needed */
    }
    if (mbi->flags & MB_INFO_MEMORY)
        return (mbi->mem_lower + mbi->mem_upper) / 1024;
    return 0;
}
