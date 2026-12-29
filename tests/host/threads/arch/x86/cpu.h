#ifndef QWERTY_TESTS_HOST_THREADS_CPU_H
#define QWERTY_TESTS_HOST_THREADS_CPU_H

#include <stdint.h>

/* Takes the place of src/arch/x86/cpu.h in thread_test.c, which has the functions about interrupts.
 * Paging is never on there, so the rest does nothing. */

struct regs;

#define EFLAGS_IF (1u << 9)

int irq_enabled(void);
void irq_disable(void);
void irq_enable(void);
uint32_t irq_save(void);
void irq_restore(uint32_t eflags);
void irq_enable_and_halt(void);

#define CR0_WP        0u
#define CR0_PG        0u
#define CR4_PSE       0u
#define CPUID_EDX_PSE 0u

static inline uint32_t read_cr0(void)
{
    return 0;
}

static inline void write_cr0(uint32_t v)
{
    (void)v;
}

static inline uint32_t read_cr3(void)
{
    return 0;
}

static inline void write_cr3(uint32_t v)
{
    (void)v;
}

static inline uint32_t read_cr4(void)
{
    return 0;
}

static inline void write_cr4(uint32_t v)
{
    (void)v;
}

static inline void invlpg(uintptr_t addr)
{
    (void)addr;
}

static inline void cpuid(uint32_t leaf, uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx)
{
    *eax = *ebx = *ecx = *edx = 0 * leaf;
}

#endif
