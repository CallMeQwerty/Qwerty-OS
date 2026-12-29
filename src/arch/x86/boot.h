#ifndef QWERTY_ARCH_X86_BOOT_H
#define QWERTY_ARCH_X86_BOOT_H

/* The stack that _start in boot.asm sets up, which kernel_main runs on, and the page below it.
 * vmm_init leaves that page unmapped. Both start on a page boundary. */
extern const char boot_stack_guard[], boot_stack[], boot_stack_end[];

#endif
