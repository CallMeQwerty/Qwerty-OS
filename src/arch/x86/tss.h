#ifndef QWERTY_ARCH_X86_TSS_H
#define QWERTY_ARCH_X86_TSS_H

#include <stdint.h>

/* Task state segments (Intel SDM vol. 3, 8.2.1). The kernel switches no tasks in hardware, with
 * one exception: a double fault. It is what the CPU raises when it cannot push the frame of
 * another exception, and most often that is a page fault because the stack ran into its guard
 * page. Nothing can be pushed on that stack any more, so vector 8 is a task gate: the CPU saves
 * the registers in cpu_tss and loads those in double_fault_tss, which lead to the panic stack. */
struct tss {
    uint32_t link;
    uint32_t esp0, ss0, esp1, ss1, esp2, ss2;   /* the stacks for ring 0, 1 and 2 */
    uint32_t cr3, eip, eflags;
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
    uint32_t es, cs, ss, ds, fs, gs;
    uint32_t ldt;
    uint16_t trap, io_map;
};

_Static_assert(sizeof(struct tss) == 104, "the layout is the CPU's");

extern struct tss cpu_tss, double_fault_tss;

/* Fills both in. gdt_init calls it, and loads the task register. */
void tss_init(void);
/* The physical address of the page directory that the double fault's task runs with. Call it
 * before paging is turned on. */
void tss_set_page_directory(uint32_t phys);

/* Calls fn(arg), which must not return, on the panic stack. Whatever has gone wrong, that stack has
 * room, and the caller's need not have any. If the caller is on it already, fn goes on there. */
__attribute__((noreturn)) void run_on_panic_stack(void (*fn)(void *arg), void *arg);

#endif
