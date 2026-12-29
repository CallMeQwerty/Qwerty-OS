#ifndef QWERTY_KERNEL_VMM_H
#define QWERTY_KERNEL_VMM_H

#include <stdint.h>

/* Virtual memory: 32-bit x86 paging with one page directory, the kernel's.
 *
 * vmm_init() identity-maps all usable RAM below 4 GiB (the virtual address is the
 * physical address), except the first 4 KiB page, which stays unmapped so that a
 * null pointer faults, and the guard page below the boot stack; vmm_map() refuses to
 * map the first one. Devices get mapped with
 * vmm_map_device(). Everything else is not present, and an access there is a page
 * fault.
 *
 * Virtual addresses are uintptr_t, physical addresses uint32_t. Today they are equal
 * for everything vmm_init() maps, but code should not rely on that: the kernel moves to
 * 0xC0000000 in v0.5.0. */

#define VMM_PAGE_SIZE 4096u

/* 64 MiB for device memory (vmm_map_device). The heap never gets here, so there is room for a
 * device however much the heap has grown. */
#define VMM_DEVICES_START 0xFB800000u
#define VMM_DEVICES_END   0xFF800000u

/* 4 MiB for the threads' stacks (kernel/kstack.c), right below the last 4 MiB. */
#define VMM_STACKS_START 0xFF800000u
#define VMM_STACKS_END   0xFFC00000u

/* Flags for vmm_map(). Without VMM_WRITE the page is read-only, also for the kernel
 * (CR0.WP is on). */
#define VMM_WRITE (1u << 1)

/* Builds the page directory and turns paging on. Call after pmm_init(): it maps RAM
 * up to pmm_ram_end_frame(). Panics if the CPU has no 4 MiB pages (PSE). */
void vmm_init(void);

/* Maps the 4 KiB page at virt to the frame at phys. Both must be 4 KiB aligned. A
 * page table for virt's 4 MiB comes from pmm_alloc_frame() when there is none yet.
 * Returns 0, or -1 if an address is unaligned, virt is in the first page (the null
 * guard), is mapped already or lies in a 4 MiB page (such as the RAM map), or no
 * frame is left for the page table. */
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
 * uncached in 4 MiB pages between VMM_DEVICES_START and VMM_DEVICES_END, and returns the
 * virtual address of phys. Memory that is mapped already keeps its address. It can be mapped
 * again with a larger size: if another device was mapped after it, that gives it a new address,
 * so use the one returned last. The old one stays valid, too, because a mapping stays for good.
 * Returns 0 if there is no room left, or if the range is empty, goes past 4 GiB or begins below
 * the end of RAM, where no device is. */
uintptr_t vmm_map_device(uint32_t phys, uint32_t size);

/* The free window of the address space: from the first 4 MiB boundary above the RAM map up
 * to VMM_DEVICES_START. It belongs to the kernel heap, which grows up from its start.
 * Anything else that vmm_map()s pages must use the last 4 MiB instead, or the heap would
 * stop growing at them without a word.
 * Returns 0 and sets [*start, *end), or -1 if the window is empty. */
int vmm_free_window(uintptr_t *start, uintptr_t *end);

/* Prints whether paging is on and the address space as ranges mapped alike. */
void vmm_print_map(void);

/* Maps a page at a second address in an empty 4 MiB, checks that both addresses reach
 * the same frame, checks the refusals of vmm_map() and vmm_unmap(), and unmaps it
 * again. Leaves the address space and the frame counts as they were. Returns NULL if
 * every check passed, else a description of the first one that failed. */
const char *vmm_self_test(void);

#endif
