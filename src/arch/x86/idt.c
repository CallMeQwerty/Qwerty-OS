#include "arch/x86/idt.h"
#include "arch/x86/cpu.h"
#include "arch/x86/pic.h"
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

void idt_init(void)
{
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
    pic_unmask(irq);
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

    if (r->int_no >= PIC_IRQ_BASE + 16)
        return;

    int irq = (int)r->int_no - PIC_IRQ_BASE;
    if (pic_spurious(irq))
        return;

    if (irq_handlers[irq])
        irq_handlers[irq](r);

    pic_eoi(irq);
}
