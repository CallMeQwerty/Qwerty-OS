#ifndef QWERTY_TESTS_HOST_THREADS_CPU_H
#define QWERTY_TESTS_HOST_THREADS_CPU_H

#include <stdint.h>

/* Takes the place of src/arch/x86/cpu.h in thread_test.c, which has the functions about interrupts.
 * The page directory that CR3 names counts only for the addresses of programs: see mmu.h. The CPU
 * has 4 MiB pages. */

/* What the kernel's C code uses of it. */
struct regs {
    uint32_t ebx, edx, ecx, eax;
    uint32_t int_no, err_code;
    uint32_t eip, cs;
};

#define EFLAGS_IF (1u << 9)
#define EFLAGS_AC (1u << 18)

uint32_t read_eflags(void);

int irq_enabled(void);
void irq_disable(void);
void irq_enable(void);
uint32_t irq_save(void);
void irq_restore(uint32_t eflags);
void irq_enable_and_halt(void);

#define CR0_PG        0u
#define CR4_PSE       0u
#define CPUID_EDX_PSE (1u << 3)

static inline uint32_t read_cr0(void)
{
    return 0;
}

uint32_t read_cr2(void);
uint32_t read_cr3(void);
void write_cr3(uint32_t v);
void invlpg(uintptr_t addr);

static inline uint32_t read_cr4(void)
{
    return 0;
}

static inline void cpuid(uint32_t leaf, uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx)
{
    *eax = *ebx = *ecx = 0 * leaf;
    *edx = CPUID_EDX_PSE;
}

#endif
