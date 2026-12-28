#include "arch/x86/tss.h"
#include "arch/x86/cpu.h"
#include "arch/x86/gdt.h"
#include "arch/x86/idt.h"

#include <stdint.h>

/* Aligned so that neither crosses a page: the CPU may not translate the addresses after a page
 * boundary when it switches tasks. */
struct tss cpu_tss __attribute__((aligned(128)));
struct tss double_fault_tss __attribute__((aligned(128)));

/* The panic prints and paints the screen on it, with less than 2 KiB. */
static uint8_t double_fault_stack[8192] __attribute__((aligned(16)));

/* Entered through the task gate, with interrupts off and the error code, always 0, in the place
 * of a return address. It does not return: the stack is of no use any more. */
static void __attribute__((noreturn)) double_fault(void)
{
    const struct tss *t = &cpu_tss;             /* what the CPU was doing */
    const struct regs r = {
        .gs = t->gs, .fs = t->fs, .es = t->es, .ds = t->ds,
        .edi = t->edi, .esi = t->esi, .ebp = t->ebp, .esp = t->esp,
        .ebx = t->ebx, .edx = t->edx, .ecx = t->ecx, .eax = t->eax,
        .int_no = VECTOR_DOUBLE_FAULT, .err_code = 0,
        .eip = t->eip, .cs = t->cs, .eflags = t->eflags,
    };
    exception_panic(&r);
}

void tss_init(void)
{
    /* User mode will need esp0, the stack for interrupts there. An I/O map past the end of the
     * segment is none. */
    cpu_tss.ss0 = GDT_KERNEL_DATA;
    cpu_tss.io_map = sizeof(cpu_tss);

    struct tss *t = &double_fault_tss;
    t->eip = (uint32_t)(uintptr_t)double_fault;
    t->esp = (uint32_t)(uintptr_t)(double_fault_stack + sizeof(double_fault_stack));
    t->eflags = 1u << 1;                        /* always set; interrupts are off */
    t->cs = GDT_KERNEL_CODE;
    t->ss = t->ds = t->es = t->fs = t->gs = GDT_KERNEL_DATA;
    t->io_map = sizeof(*t);
}

void tss_set_page_directory(uint32_t phys)
{
    double_fault_tss.cr3 = phys;
}
