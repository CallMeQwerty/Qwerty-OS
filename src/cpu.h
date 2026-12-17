#ifndef CPU_H
#define CPU_H

#include <stdint.h>

/* Stack layout built by isr_common in cpu.asm, lowest address first. */
struct regs {
    uint32_t gs, fs, es, ds;
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;   /* pusha */
    uint32_t int_no, err_code;
    uint32_t eip, cs, eflags;                           /* pushed by the CPU */
};

typedef void (*irq_handler_t)(struct regs *r);

void gdt_init(void);
void idt_init(void);                    /* also remaps the PIC, all IRQs masked */
void irq_install(int irq, irq_handler_t handler);   /* registers and unmasks */

#endif
