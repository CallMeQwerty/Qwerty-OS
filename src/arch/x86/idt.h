#ifndef QWERTY_ARCH_X86_IDT_H
#define QWERTY_ARCH_X86_IDT_H

#include "arch/x86/cpu.h"

/* CPU exceptions that the kernel treats in a way of their own. */
#define VECTOR_DOUBLE_FAULT 8
#define VECTOR_PAGE_FAULT   14

typedef void (*irq_handler_t)(struct regs *r);

/* Points vectors 0-31 (CPU exceptions) and 32-47 (PIC IRQs) at the stubs in cpu.asm. */
void idt_init(void);
void irq_install(int irq, irq_handler_t handler);   /* registers and unmasks */
/* Stops the kernel because of the CPU exception r->int_no, and says what it was. */
void exception_panic(const struct regs *r) __attribute__((noreturn));

#endif
