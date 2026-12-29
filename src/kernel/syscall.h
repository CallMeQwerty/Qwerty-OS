#ifndef QWERTY_KERNEL_SYSCALL_H
#define QWERTY_KERNEL_SYSCALL_H

#include "arch/x86/cpu.h"

#include <stdint.h>

/* Does what a program asks for with int 0x80, whose registers are in r, and returns what the
 * program gets in eax. qwerty/abi.h has the calls. It runs in the program's thread with interrupts
 * on, and can wait. SYS_EXIT does not return. */
int32_t system_call(const struct regs *r);

#endif
