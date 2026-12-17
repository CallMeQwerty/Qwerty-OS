#include "arch/x86/idt.h"
#include "arch/x86/cpu.h"
#include "arch/x86/io.h"
#include "kernel/console.h"

#include <stdint.h>

struct idt_entry {
    uint16_t base_low;
    uint16_t selector;
    uint8_t  zero;
    uint8_t  flags;
    uint16_t base_high;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
static struct idt_ptr ip;
static irq_handler_t irq_handlers[16];

extern const uint32_t isr_stub_table[48];
extern void idt_load(struct idt_ptr *p);

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1
#define PIC_EOI   0x20

static const char *const exception_names[32] = {
    "Divide by zero", "Debug", "Non-maskable interrupt", "Breakpoint",
    "Overflow", "Bound range exceeded", "Invalid opcode", "Device not available",
    "Double fault", "Coprocessor segment overrun", "Invalid TSS", "Segment not present",
    "Stack-segment fault", "General protection fault", "Page fault", "Reserved",
    "x87 floating-point exception", "Alignment check", "Machine check", "SIMD floating-point exception",
    "Virtualization exception", "Control protection exception", "Reserved", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved",
    "Hypervisor injection exception", "VMM communication exception", "Security exception", "Reserved",
};

static void idt_set(int i, uint32_t handler)
{
    idt[i].base_low  = handler & 0xFFFF;
    idt[i].base_high = (handler >> 16) & 0xFFFF;
    idt[i].selector  = 0x08;
    idt[i].zero      = 0;
    idt[i].flags     = 0x8E;                    /* present, ring 0, 32-bit interrupt gate */
}

/* Move IRQ 0-15 from vectors 8-15/0x70-0x77 (clashing with CPU exceptions) to 32-47. */
static void pic_remap(void)
{
    outb(PIC1_CMD, 0x11);  io_wait();           /* ICW1: init, expect ICW4 */
    outb(PIC2_CMD, 0x11);  io_wait();
    outb(PIC1_DATA, 0x20); io_wait();           /* ICW2: master offset 32 */
    outb(PIC2_DATA, 0x28); io_wait();           /* ICW2: slave offset 40 */
    outb(PIC1_DATA, 0x04); io_wait();           /* ICW3: slave on IRQ2 */
    outb(PIC2_DATA, 0x02); io_wait();           /* ICW3: slave cascade id */
    outb(PIC1_DATA, 0x01); io_wait();           /* ICW4: 8086 mode */
    outb(PIC2_DATA, 0x01); io_wait();
    outb(PIC1_DATA, 0xFF);                      /* mask everything for now */
    outb(PIC2_DATA, 0xFF);
}

static uint8_t pic_in_service(uint16_t cmd_port)
{
    outb(cmd_port, 0x0B);                       /* OCW3: read ISR */
    return inb(cmd_port);
}

void idt_init(void)
{
    pic_remap();
    for (int i = 0; i < 48; i++)
        idt_set(i, isr_stub_table[i]);
    ip.limit = sizeof(idt) - 1;
    ip.base  = (uint32_t)(uintptr_t)&idt;
    idt_load(&ip);
}

void irq_install(int irq, irq_handler_t handler)
{
    if (irq < 0 || irq > 15)
        return;
    irq_handlers[irq] = handler;
    if (irq < 8) {
        outb(PIC1_DATA, inb(PIC1_DATA) & (uint8_t)~(1u << irq));
    } else {
        outb(PIC2_DATA, inb(PIC2_DATA) & (uint8_t)~(1u << (irq - 8)));
        outb(PIC1_DATA, inb(PIC1_DATA) & (uint8_t)~(1u << 2));   /* cascade line */
    }
}

static void __attribute__((noreturn)) exception_panic(struct regs *r)
{
    uint32_t cr2;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));

    console_set_color(VGA_WHITE, VGA_RED);
    kprintf("\n*** KERNEL PANIC: %s (exception %u) ***\n", exception_names[r->int_no], r->int_no);
    kprintf("err=%08x  eip=%08x  cs=%04x  eflags=%08x\n", r->err_code, r->eip, r->cs, r->eflags);
    kprintf("eax=%08x  ebx=%08x  ecx=%08x  edx=%08x\n", r->eax, r->ebx, r->ecx, r->edx);
    kprintf("esi=%08x  edi=%08x  ebp=%08x  cr2=%08x\n", r->esi, r->edi, r->ebp, cr2);
    kprintf("System halted.");
    console_flush();                            /* in graphics mode: paint it on screen */
    halt_forever();
}

void isr_handler(struct regs *r)
{
    if (r->int_no < 32)
        exception_panic(r);

    if (r->int_no >= 48)
        return;

    int irq = (int)r->int_no - 32;

    /* Spurious IRQs: the PIC raised 7/15 but nothing is actually in service. */
    if (irq == 7 && !(pic_in_service(PIC1_CMD) & 0x80))
        return;
    if (irq == 15 && !(pic_in_service(PIC2_CMD) & 0x80)) {
        outb(PIC1_CMD, PIC_EOI);                /* master did see the cascade */
        return;
    }

    if (irq_handlers[irq])
        irq_handlers[irq](r);

    if (irq >= 8)
        outb(PIC2_CMD, PIC_EOI);
    outb(PIC1_CMD, PIC_EOI);
}
