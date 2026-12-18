#ifndef QWERTY_KERNEL_PANIC_H
#define QWERTY_KERNEL_PANIC_H

#include "arch/x86/cpu.h"

/* Stops the kernel for good. Prints, in white on red,
 *
 *   *** KERNEL PANIC: <first line of the message> ***
 *   <further lines of the message, if any>
 *   System halted.
 *
 * paints it on the screen (console_flush) and halts the CPU. The message is a
 * kprintf format.
 *
 * If that faults, the nested panic prints the same way to the serial port only, without
 * touching the console or the screen, and halts. A fault in the nested panic halts at
 * once, so a panic never ends in a reset. */
__attribute__((noreturn, format(printf, 1, 2))) void panic(const char *fmt, ...);

/* The same, with the registers of an interrupt frame and CR2 printed before
 * "System halted.". */
__attribute__((noreturn, format(printf, 2, 3))) void panic_regs(const struct regs *r,
                                                                const char *fmt, ...);

#endif
