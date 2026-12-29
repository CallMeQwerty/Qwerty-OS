#ifndef QWERTY_TESTS_HOST_THREADS_TSS_H
#define QWERTY_TESTS_HOST_THREADS_TSS_H

#include <stdint.h>

/* Takes the place of src/arch/x86/tss.h in thread_test.c. process_test.c looks at the stack
 * whenever a program makes a call. */

extern uintptr_t interrupt_stack;

static inline void tss_set_stack(uintptr_t end)
{
    interrupt_stack = end;
}

#endif
