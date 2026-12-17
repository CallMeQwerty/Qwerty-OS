#ifndef QWERTY_ARCH_X86_IDT_H
#define QWERTY_ARCH_X86_IDT_H

#include "arch/x86/cpu.h"

typedef void (*irq_handler_t)(struct regs *r);

void idt_init(void);                    /* also remaps the PIC, all IRQs masked */
void irq_install(int irq, irq_handler_t handler);   /* registers and unmasks */

#endif
