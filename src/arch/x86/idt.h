#ifndef QWERTY_ARCH_X86_IDT_H
#define QWERTY_ARCH_X86_IDT_H

#include "arch/x86/cpu.h"

typedef void (*irq_handler_t)(struct regs *r);

/* Points vectors 0-31 (CPU exceptions) and 32-47 (PIC IRQs) at the stubs in cpu.asm. */
void idt_init(void);
void irq_install(int irq, irq_handler_t handler);   /* registers and unmasks */

#endif
