#ifndef QWERTY_KERNEL_PHYS_H
#define QWERTY_KERNEL_PHYS_H

#include <stdint.h>

/* The direct map: the first DIRECT_MAP_SIZE bytes of RAM, or all of it if there is less, are
 * mapped at KERNEL_OFFSET. The kernel image is in them, and so are the VGA memory and what the boot
 * loader left for the kernel.
 *
 * These two functions turn physical addresses into pointers and back, for the direct map only, and
 * panic for anything else: behind it is the heap, which a wrong pointer would overwrite. RAM above
 * the direct map has no address of its own: whoever needs one maps it (vmm_map) or takes a frame
 * from pmm_alloc_low_frame(). For everything that is mapped elsewhere, such as the heap, the
 * threads' stacks and devices, vmm_translate() finds the physical address.
 *
 * Physical addresses are uint32_t everywhere, so that the compiler finds one that is used as a
 * pointer. A physical address of 0 can mean "none", but phys_to_virt(0) is not NULL. */
#define KERNEL_OFFSET   0xC0000000u             /* the same as in boot.asm and linker.ld */
#define DIRECT_MAP_SIZE 0x10000000u             /* 256 MiB; the same as in boot.asm */

/* Panics with the name of the function, what it was given and who called it. In vmm.c. */
void phys_panic(const char *function, uintptr_t address) __attribute__((noreturn, noinline, cold));

/* Always inline, so that phys_panic() sees their caller. */
#define PHYS_INLINE static inline __attribute__((always_inline))

PHYS_INLINE void *phys_to_virt(uint32_t phys)
{
    if (phys >= DIRECT_MAP_SIZE)
        phys_panic("phys_to_virt", phys);
    return (void *)((uintptr_t)phys + KERNEL_OFFSET);
}

PHYS_INLINE uint32_t virt_to_phys(const void *virt)
{
    /* An address below the direct map wraps around to a large one. */
    uintptr_t phys = (uintptr_t)virt - KERNEL_OFFSET;
    if (phys >= DIRECT_MAP_SIZE)
        phys_panic("virt_to_phys", (uintptr_t)virt);
    return (uint32_t)phys;
}

#endif
