#ifndef QWERTY_KERNEL_KSTACK_H
#define QWERTY_KERNEL_KSTACK_H

#include "kernel/vmm.h"

#include <stdint.h>

/* The stacks of the threads, in a part of the address space of their own (VMM_STACKS_START).
 * The addresses below each are never mapped, so a stack that grows too far faults. */

#define KSTACK_SIZE  (16u * 1024)
#define KSTACK_GUARD 4096u                      /* not mapped below each stack, at least */
/* From one stack to the next. Each has as many addresses below it that are not mapped. */
#define KSTACK_SLOT  (2 * KSTACK_SIZE)

/* Is virt one of those addresses below a stack? */
static inline int kstack_is_guard(uintptr_t virt)
{
    return virt >= VMM_STACKS_START && virt < VMM_STACKS_END &&
           (virt - VMM_STACKS_START) % KSTACK_SLOT < KSTACK_SIZE;
}

/* Returns the lowest address of a new stack, all zeros, or 0 without memory for it. */
uintptr_t kstack_alloc(void);
/* Gives back a stack that nothing runs on any more. */
void kstack_free(uintptr_t stack);

#endif
