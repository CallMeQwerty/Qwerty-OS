#ifndef QWERTY_TESTS_HOST_CPU_H
#define QWERTY_TESTS_HOST_CPU_H

/* Takes the place of src/arch/x86/cpu.h in the host tests. */

struct regs;

static inline int irq_enabled(void)
{
    return 1;
}

#endif
