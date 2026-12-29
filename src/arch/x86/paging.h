#ifndef QWERTY_ARCH_X86_PAGING_H
#define QWERTY_ARCH_X86_PAGING_H

#include <stdint.h>

/* Page directory and page table entries, 32-bit paging (Intel SDM vol. 3, 4.3). An entry of the
 * directory covers 4 MiB and leads to a page table, or is a 4 MiB page itself. */
#define PG_PRESENT    (1u << 0)
#define PG_WRITE      (1u << 1)                 /* the same bit as VMM_WRITE */
#define PG_USER       (1u << 2)                 /* for ring 3 as well; needed in both entries */
#define PG_PCD        (1u << 4)                 /* cache disabled: UC- with the default PAT */
#define PG_ACCESSED   (1u << 5)                 /* the CPU sets these two by itself */
#define PG_DIRTY      (1u << 6)
#define PG_LARGE      (1u << 7)                 /* directory only: a 4 MiB page, no page table */
/* The CPU ignores bits 9 to 11. Bit 9 is to be kept for pages whose frame does not belong to the
 * address space, such as the picture of a window (#24). */
#define PG_ADDR       0xFFFFF000u               /* frame of a page or page table */
#define PG_LARGE_ADDR 0xFFC00000u               /* frame of a 4 MiB page */

#define PG_ENTRIES    1024u                     /* in a page directory and in a page table */
#define PG_LARGE_SIZE 0x400000u                 /* 4 MiB: what one entry of the directory covers */

static inline uint32_t pde_index(uintptr_t virt)
{
    return (uint32_t)(virt >> 22);
}

static inline uint32_t pte_index(uintptr_t virt)
{
    return (uint32_t)(virt >> 12) % PG_ENTRIES;
}

#endif
