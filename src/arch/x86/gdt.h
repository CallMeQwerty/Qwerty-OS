#ifndef QWERTY_ARCH_X86_GDT_H
#define QWERTY_ARCH_X86_GDT_H

/* Selectors in the GDT. The first four are in the order that sysenter needs. */
#define GDT_KERNEL_CODE      0x08               /* ring 0, 0-4 GiB */
#define GDT_KERNEL_DATA      0x10               /* the same */
#define GDT_USER_CODE        0x18               /* ring 3, 0-4 GiB: pages protect the kernel */
#define GDT_USER_DATA        0x20               /* the same */
#define GDT_TSS              0x28               /* the task state segments of arch/x86/tss.c */
#define GDT_DOUBLE_FAULT_TSS 0x30

/* Loads the GDT and reloads the segment registers and the task register. */
void gdt_init(void);

#endif
