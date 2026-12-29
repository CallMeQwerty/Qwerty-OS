#ifndef QWERTY_ARCH_X86_CONTEXT_H
#define QWERTY_ARCH_X86_CONTEXT_H

#include <stdint.h>

/* What a thread that does not run needs to go on: its stack pointer. The rest is on the stack. */

/* Prepares a stack that ends at stack_end, 16-byte aligned, so that context_switch to what this
 * returns calls entry, which must not return. */
static inline uintptr_t context_new(uintptr_t stack_end, void (*entry)(void))
{
    uint32_t *sp = (uint32_t *)stack_end;
    *--sp = 0;                                  /* entry's return address: there is none */
    *--sp = (uint32_t)(uintptr_t)entry;
    for (int i = 0; i < 4; i++)
        *--sp = 0;                              /* ebp, ebx, esi, edi */
    return (uintptr_t)sp;
}

/* Leaves the current stack, with its pointer in *save, and goes on with the one at load. It
 * returns when something switches back. Call it with interrupts off: they stay as they are, and
 * whoever is switched to sets them for itself. */
void context_switch(uintptr_t *save, uintptr_t load);

/* For the thread test: see switch.asm. */
int registers_kept(uint32_t seed, uint32_t loops);

#endif
