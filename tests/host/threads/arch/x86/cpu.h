#ifndef QWERTY_TESTS_HOST_THREADS_CPU_H
#define QWERTY_TESTS_HOST_THREADS_CPU_H

#include <stdint.h>

/* Takes the place of src/arch/x86/cpu.h in thread_test.c, which has the functions. */

struct regs;

#define EFLAGS_IF (1u << 9)

int irq_enabled(void);
void irq_disable(void);
void irq_enable(void);
uint32_t irq_save(void);
void irq_restore(uint32_t eflags);
void irq_enable_and_halt(void);

#endif
