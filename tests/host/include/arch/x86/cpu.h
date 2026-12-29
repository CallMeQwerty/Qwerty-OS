#ifndef QWERTY_TESTS_HOST_CPU_H
#define QWERTY_TESTS_HOST_CPU_H

/* Takes the place of src/arch/x86/cpu.h in the host tests. */

#include <stdint.h>

struct regs;

#define EFLAGS_IF (1u << 9)

static inline int irq_enabled(void)
{
    return 1;
}

static inline void irq_disable(void)
{
}

static inline void irq_enable(void)
{
}

static inline uint32_t irq_save(void)
{
    return EFLAGS_IF;
}

static inline void irq_restore(uint32_t eflags)
{
    (void)eflags;
}

static inline void irq_enable_and_halt(void)
{
}

#endif
