#ifndef QWERTY_ARCH_X86_IDT_H
#define QWERTY_ARCH_X86_IDT_H

#include "arch/x86/cpu.h"

/* CPU exceptions that the kernel treats in a way of their own. */
#define VECTOR_NMI           2
#define VECTOR_DOUBLE_FAULT  8
#define VECTOR_PAGE_FAULT    14
#define VECTOR_MACHINE_CHECK 18
/* What a program executes for a system call. */
#define VECTOR_SYSTEM_CALL   0x80

typedef void (*irq_handler_t)(struct regs *r);

/* Points vectors 0-31 (CPU exceptions) and 32-47 (PIC IRQs) at the stubs in cpu.asm. */
void idt_init(void);
void irq_install(int irq, irq_handler_t handler);   /* registers and unmasks */
/* Stops the kernel because of the CPU exception r->int_no, and says what it was. */
void exception_panic(const struct regs *r) __attribute__((noreturn));
/* The name of an exception, 0 to 31, such as "Page fault". */
const char *exception_name(uint32_t vector);

#endif
