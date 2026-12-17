#ifndef QWERTY_ARCH_X86_CPU_H
#define QWERTY_ARCH_X86_CPU_H

#include <stdint.h>

/* Stack layout built by isr_common in cpu.asm, lowest address first. */
struct regs {
    uint32_t gs, fs, es, ds;
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;   /* pusha */
    uint32_t int_no, err_code;
    uint32_t eip, cs, eflags;                           /* pushed by the CPU */
};

/* The interrupt flag helpers keep cli, sti and hlt inside arch/x86. Their "memory"
 * clobber makes each one a compiler barrier, so no load or store moves across it. */
static inline void irq_disable(void)
{
    __asm__ volatile ("cli" : : : "memory");
}

static inline void irq_enable(void)
{
    __asm__ volatile ("sti" : : : "memory");
}

/* Enables interrupts and sleeps until the next one. sti takes effect only after the
 * next instruction, so no IRQ can arrive before hlt: called with interrupts off after
 * finding nothing to do, it cannot miss the wakeup. Keep both in one asm statement, so
 * the compiler cannot put an instruction between them. */
static inline void irq_enable_and_halt(void)
{
    __asm__ volatile ("sti; hlt" : : : "memory");
}

static inline __attribute__((noreturn)) void halt_forever(void)
{
    for (;;)
        __asm__ volatile ("cli; hlt");
    __builtin_unreachable();
}

#endif
