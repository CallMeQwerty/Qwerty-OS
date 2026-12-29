#ifndef QWERTY_ARCH_X86_BOOT_H
#define QWERTY_ARCH_X86_BOOT_H

#include <stdint.h>

/* The stack that boot.asm sets up, which kernel_main runs on, and the page below it. vmm_init
 * leaves that page unmapped. Both start on a page boundary. */
extern const char boot_stack_guard[], boot_stack[], boot_stack_end[];

/* The kernel's page directory and the page table of the first 4 MiB of RAM. They are in vmm.c;
 * boot.asm fills in the direct map (kernel/phys.h) before anything else runs. */
extern uint32_t page_directory[1024], low_table[1024];

#endif
