#ifndef QWERTY_KERNEL_VMM_H
#define QWERTY_KERNEL_VMM_H

#include <stdint.h>

/* Virtual memory: 32-bit x86 paging with one page directory, the kernel's.
 * Programs have others: see kernel/space.h.
 *
 * The kernel has the addresses from KERNEL_OFFSET (0xC0000000) on. Below it nothing is mapped, so
 * a null pointer faults, and so does a physical address that is used as a pointer. First comes the
 * direct map of RAM (kernel/phys.h), without the first 4 KiB page and the guard page below the boot
 * stack, and then the parts below. All page tables for them are there from the start: the kernel's
 * entries in the page directory never change again. An access to anything that is not mapped is a
 * page fault.
 *
 * Virtual addresses are uintptr_t, physical addresses uint32_t. */

#define VMM_PAGE_SIZE 4096u

/* 744 MiB for the kernel heap (vmm_heap_window), right above the direct map. */
#define VMM_HEAP_START 0xD0000000u
#define VMM_HEAP_END   0xFE800000u

/* 16 MiB for device memory (vmm_map_device). The heap never gets here, so there is room for a
 * device however much the heap has grown. It must hold the largest framebuffer twice, 8 MiB each
 * with 1920x1080: once another device is mapped after it, a higher resolution gives it a new place.
 * A driver that needs more gets 0 from vmm_map_device(). Then make the area larger: lower
 * VMM_DEVICES_START and VMM_HEAP_END. Each 4 MiB cost every machine a page table, 4 KiB. */
#define VMM_DEVICES_START 0xFE800000u
#define VMM_DEVICES_END   0xFF800000u

/* 4 MiB for the threads' stacks (kernel/kstack.c). */
#define VMM_STACKS_START 0xFF800000u
#define VMM_STACKS_END   0xFFC00000u

/* The last 4 MiB, for mappings that are soon gone again, such as the self-test's. */
#define VMM_TEMP_START 0xFFC00000u

/* Flags for vmm_map(). Without VMM_WRITE the page is read-only, also for the kernel
 * (CR0.WP is on). */
#define VMM_WRITE (1u << 1)

/* Completes the page directory that boot.asm turned paging on with, and makes the kernel's code and
 * constants read-only. Call after pmm_init(): what is mapped depends on pmm_ram_end_frame(). Panics
 * if the CPU has no 4 MiB pages (PSE). */
void vmm_init(void);

/* The physical address of the kernel's page directory. Programs have others: see kernel/space.h. */
uint32_t vmm_directory(void);

/* Maps the 4 KiB page at virt to the frame at phys. Returns 0, or -1 if an address is not 4 KiB
 * aligned, or if virt is mapped already, is below VMM_HEAP_START, where programs and the direct map
 * are, or is in the guard below a thread's stack. An address above that but outside the parts named
 * here has no page table and never gets one: that is a panic. */
int vmm_map(uintptr_t virt, uint32_t phys, uint32_t flags);

/* Unmaps the 4 KiB page at virt (4 KiB aligned). The frame behind it is the
 * caller's to free. Returns 0, or -1 if no 4 KiB page is mapped there. */
int vmm_unmap(uintptr_t virt);

/* Looks up the physical address behind virt. Returns 0 and sets *phys, or -1 if
 * virt is not mapped. */
int vmm_translate(uintptr_t virt, uint32_t *phys);

/* Flushes the whole TLB. vmm_map() and vmm_unmap() already flush their own page;
 * this is for changes made some other way. */
void vmm_flush_tlb(void);

/* Maps size bytes of device memory at phys, such as a framebuffer, read/write and
 * uncached in 4 KiB pages between VMM_DEVICES_START and VMM_DEVICES_END, and returns the
 * virtual address of phys. Memory that is mapped already keeps its address. It can be mapped
 * again with a larger size: if another device was mapped after it, that gives it a new address,
 * so use the one returned last. The old one stays valid, too, because a mapping stays for good.
 * Returns 0 if there is no room left, or if the range is empty, goes past 4 GiB or begins below
 * the end of RAM, where no device is. */
uintptr_t vmm_map_device(uint32_t phys, uint32_t size);

/* The kernel heap's part of the address space, [*start, *end). It grows up from the start. The
 * end is VMM_HEAP_END, or less on a machine with less RAM than that. */
void vmm_heap_window(uintptr_t *start, uintptr_t *end);

/* Prints whether paging is on and the address space as ranges mapped alike. */
void vmm_print_map(void);

/* Maps a page at a second address in the last 4 MiB, checks that both addresses reach
 * the same frame, checks the refusals of vmm_map() and vmm_unmap(), and unmaps it
 * again. Leaves the address space and the frame counts as they were. Returns NULL if
 * every check passed, else a description of the first one that failed. */
const char *vmm_self_test(void);

#endif
