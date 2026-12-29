#ifndef QWERTY_ARCH_X86_USER_H
#define QWERTY_ARCH_X86_USER_H

#include "arch/x86/cpu.h"

#include <stdint.h>

/* Ring 3, where programs run: how the CPU gets there, and what it does not let them do. */

/* The frame of an interrupt or exception in ring 3. The CPU pushes two registers more than in
 * ring 0, so only came_from_user() says whether there are any behind a struct regs. */
struct user_regs {
    struct regs r;
    uint32_t esp, ss;
};

static inline int came_from_user(const struct regs *r)
{
    return (r->cs & 3) != 0;
}

/* Prepares the CPU: an FPU instruction faults, and where the CPU can do that, the kernel faults if
 * it runs a program's code (SMEP) or touches its memory by mistake (SMAP). Call it before the
 * first program starts. */
void user_init(void);

/* Panics if isr_common left something of the program's that the kernel's C code does not expect: a
 * segment, DF, or with SMAP the right to touch the program's memory. r is a frame from ring 3. */
void user_check_entry(const struct regs *r);

/* Goes on in ring 3 at eip, with the stack pointer esp, all other registers 0 and interrupts on.
 * The kernel's stack is empty from then on: the next interrupt starts at its end. */
__attribute__((noreturn)) void user_enter(uintptr_t eip, uintptr_t esp);

/* Not 0 if the CPU has SMAP. Then the kernel can touch a program's memory only between these two,
 * which are for kernel/usercopy.c. An interrupt in between starts without that right, and gives it
 * back at its end. */
extern uint8_t user_smap;

static inline void user_memory_open(void)
{
    if (user_smap)
        __asm__ volatile ("stac" : : : "memory", "cc");
}

static inline void user_memory_close(void)
{
    if (user_smap)
        __asm__ volatile ("clac" : : : "memory", "cc");
}

static inline int user_memory_is_open(void)
{
    return user_smap && (read_eflags() & EFLAGS_AC) != 0;
}

#endif
