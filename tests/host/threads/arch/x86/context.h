#ifndef QWERTY_TESTS_HOST_THREADS_CONTEXT_H
#define QWERTY_TESTS_HOST_THREADS_CONTEXT_H

#include <stdint.h>

/* Takes the place of src/arch/x86/context.h in thread_test.c, which has the functions. */

uintptr_t context_new(uintptr_t stack_end, void (*entry)(void));
void context_switch(uintptr_t *save, uintptr_t load);

#endif
