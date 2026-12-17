#ifndef QWERTY_ARCH_X86_PIC_H
#define QWERTY_ARCH_X86_PIC_H

/* The two cascaded 8259 interrupt controllers. IRQ n arrives on vector
 * PIC_IRQ_BASE + n, clear of the CPU exceptions (vectors 0-31). */
#define PIC_IRQ_BASE 32

/* Remaps IRQ 0-15 to vectors 32-47 and masks all of them. */
void pic_init(void);
void pic_unmask(int irq);
/* Ends the interrupt: required before the PIC delivers this IRQ or lower priority ones again. */
void pic_eoi(int irq);
/* Returns 1 if a raised IRQ 7 or 15 was spurious. It must not be handled or
 * acknowledged with pic_eoi then (the cascade is already taken care of). */
int  pic_spurious(int irq);

#endif
