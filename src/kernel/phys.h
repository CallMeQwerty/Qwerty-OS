#ifndef QWERTY_KERNEL_PHYS_H
#define QWERTY_KERNEL_PHYS_H

#include <stdint.h>

/* From physical addresses to pointers and back, for RAM, the kernel image and the VGA memory:
 * vmm_init() maps them all at the same distance from their physical addresses. The boot loader
 * and the CPU's page tables use physical addresses, which are uint32_t everywhere, so that the
 * compiler finds one that is used as a pointer. Everything goes through here.
 *
 * It is not for what is mapped page by page, the heap and the threads' stacks, nor for devices:
 * vmm_translate() finds the physical address of those. */
#define KERNEL_OFFSET 0u

static inline void *phys_to_virt(uint32_t phys)
{
    return (void *)((uintptr_t)phys + KERNEL_OFFSET);
}

static inline uint32_t virt_to_phys(const void *virt)
{
    return (uint32_t)((uintptr_t)virt - KERNEL_OFFSET);
}

#endif
