#ifndef QWERTY_TESTS_HOST_MMU_H
#define QWERTY_TESTS_HOST_MMU_H

#include <stdint.h>

/* The CPU's paging for thread_test.c, for the addresses of programs, below KERNEL_OFFSET. Whatever
 * reads or writes there, kernel or test, gets the page that the page tables in the simulated RAM
 * name, once CR3 holds a page directory. As in a real CPU,
 *
 * - a page that was used stays mapped as it was until invlpg or a new CR3, so a flush that is
 *   missing shows;
 * - an interrupt can come before the first access to a page, also in the middle of a copy;
 * - the CPU sets the accessed and dirty bits of the entries that it uses.
 *
 * Another page directory in CR3 while interrupts are on fails the test: a switch could come before
 * the scheduler knows of it.
 *
 * Any other access that faults goes to usercopy_fault(), as in the kernel's page fault handler,
 * and panics if that does not know it. With 0 in CR3, as at the start, the kernel's directory is
 * loaded, which has nothing there. */

/* Makes RAM, a file with the physical addresses as offsets, and returns it for mmap. */
int mmu_ram(void);

/* How often CR3 was written. */
extern unsigned mmu_loads;

/* The kernel's own pages are not simulated, but every write to CR3 remembers their entries in the
 * page directory and in low_table (vmm.c). Returns 0 if one that was present has changed since: the
 * CPU may still use it as it was. */
int mmu_kernel_is_flushed(void);

#endif
