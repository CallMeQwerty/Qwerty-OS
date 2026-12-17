#include "arch/x86/pic.h"
#include "arch/x86/io.h"

#include <stdint.h>

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1
#define PIC_EOI   0x20

/* Moves IRQ 0-15 from vectors 8-15/0x70-0x77 (clashing with CPU exceptions) to 32-47. */
void pic_init(void)
{
    outb(PIC1_CMD, 0x11);              io_wait();   /* ICW1: init, expect ICW4 */
    outb(PIC2_CMD, 0x11);              io_wait();
    outb(PIC1_DATA, PIC_IRQ_BASE);     io_wait();   /* ICW2: master offset 32 */
    outb(PIC2_DATA, PIC_IRQ_BASE + 8); io_wait();   /* ICW2: slave offset 40 */
    outb(PIC1_DATA, 0x04);             io_wait();   /* ICW3: slave on IRQ2 */
    outb(PIC2_DATA, 0x02);             io_wait();   /* ICW3: slave cascade id */
    outb(PIC1_DATA, 0x01);             io_wait();   /* ICW4: 8086 mode */
    outb(PIC2_DATA, 0x01);             io_wait();
    outb(PIC1_DATA, 0xFF);                          /* mask everything for now */
    outb(PIC2_DATA, 0xFF);
}

void pic_unmask(int irq)
{
    if (irq < 8) {
        outb(PIC1_DATA, inb(PIC1_DATA) & (uint8_t)~(1u << irq));
    } else {
        outb(PIC2_DATA, inb(PIC2_DATA) & (uint8_t)~(1u << (irq - 8)));
        outb(PIC1_DATA, inb(PIC1_DATA) & (uint8_t)~(1u << 2));   /* cascade line */
    }
}

void pic_eoi(int irq)
{
    if (irq >= 8)
        outb(PIC2_CMD, PIC_EOI);
    outb(PIC1_CMD, PIC_EOI);
}

static uint8_t pic_in_service(uint16_t cmd_port)
{
    outb(cmd_port, 0x0B);                       /* OCW3: read ISR */
    return inb(cmd_port);
}

/* The PIC raised IRQ 7/15 but nothing is actually in service. */
int pic_spurious(int irq)
{
    if (irq == 7 && !(pic_in_service(PIC1_CMD) & 0x80))
        return 1;
    if (irq == 15 && !(pic_in_service(PIC2_CMD) & 0x80)) {
        outb(PIC1_CMD, PIC_EOI);                /* master did see the cascade */
        return 1;
    }
    return 0;
}
