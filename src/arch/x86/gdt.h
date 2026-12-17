#ifndef QWERTY_ARCH_X86_GDT_H
#define QWERTY_ARCH_X86_GDT_H

/* Loads a flat GDT (ring 0 code 0x08 and data 0x10, both 0-4 GiB) and reloads
 * the segment registers. */
void gdt_init(void);

#endif
