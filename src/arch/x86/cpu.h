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

static inline __attribute__((noreturn)) void halt_forever(void)
{
    for (;;)
        __asm__ volatile ("cli; hlt");
    __builtin_unreachable();
}

#endif
