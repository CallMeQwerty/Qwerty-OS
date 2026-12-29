#include "arch/x86/idt.h"
#include "arch/x86/cpu.h"
#include "arch/x86/gdt.h"
#include "arch/x86/pic.h"
#include "arch/x86/user.h"
#include "kernel/panic.h"
#include "kernel/process.h"
#include "kernel/syscall.h"
#include "kernel/thread.h"
#include "kernel/usercopy.h"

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
extern void isr_stub_128(void);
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

/* A program can use only the gate that ring 3 may: int with another number is a general protection
 * fault. All of them turn interrupts off. */
#define GATE_INTERRUPT 0x8E                     /* present, ring 0, 32-bit interrupt gate */
#define GATE_USER      0xEE                     /* the same for ring 3 */
#define GATE_TASK      0x85                     /* present, ring 0; the handler is not used */

static void idt_set(int i, uint32_t handler, uint16_t selector, uint8_t flags)
{
    idt[i].base_low  = handler & 0xFFFF;
    idt[i].base_high = (handler >> 16) & 0xFFFF;
    idt[i].selector  = selector;
    idt[i].zero      = 0;
    idt[i].flags     = flags;
}

void idt_init(void)
{
    for (int i = 0; i < 48; i++)
        idt_set(i, isr_stub_table[i], GDT_KERNEL_CODE, GATE_INTERRUPT);
    idt_set(VECTOR_DOUBLE_FAULT, 0, GDT_DOUBLE_FAULT_TSS, GATE_TASK);   /* see tss.h */
    idt_set(VECTOR_SYSTEM_CALL, (uint32_t)(uintptr_t)isr_stub_128, GDT_KERNEL_CODE, GATE_USER);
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

/* Page fault error code bits (Intel SDM vol. 3, 4.7). */
#define PF_PROTECTION (1u << 0)                 /* clear: the page was not present */
#define PF_WRITE      (1u << 1)
#define PF_USER       (1u << 2)
#define PF_RESERVED   (1u << 3)                 /* a reserved bit was set in a page entry */
/* Instruction fetch. Only a CPU with SMEP sets it here (arch/x86/user.c). Without that, a fetch
 * from an unmapped page reports a read. */
#define PF_FETCH      (1u << 4)

const char *exception_name(uint32_t vector)
{
    return exception_names[vector];
}

void exception_panic(const struct regs *r)
{
    /* A page fault below the stack that does not become a double fault is a stray pointer: the
     * CPU could still push its frame on the stack. */
    if (r->int_no == VECTOR_DOUBLE_FAULT && thread_stack_overflowed(read_cr2()))
        panic_regs(r, "Stack overflow\nThe thread \"%s\" ran into the guard page below its stack.",
                   thread_current()->name);
    if (r->int_no == VECTOR_PAGE_FAULT) {
        uint32_t e = r->err_code;
        const char *access = "read";
        if (e & PF_FETCH)
            access = "instruction fetch";
        else if (e & PF_WRITE)
            access = "write";
        panic_regs(r, "Page fault (exception 14)\nAddress %p: %s, %s, %s mode%s",
                   (void *)(uintptr_t)read_cr2(),
                   e & PF_PROTECTION ? "protection violation" : "page not present", access,
                   e & PF_USER ? "user" : "kernel", e & PF_RESERVED ? ", reserved bit set" : "");
    }
    panic_regs(r, "%s (exception %u)", exception_names[r->int_no], r->int_no);
}

/* Does this exception say that the program did something wrong? The other three come from the
 * hardware or from a mistake in the kernel, and would hit whatever runs. */
static int is_programs_fault(const struct regs *r)
{
    return came_from_user(r) && r->int_no != VECTOR_NMI && r->int_no != VECTOR_DOUBLE_FAULT &&
           r->int_no != VECTOR_MACHINE_CHECK;
}

/* The stack pointer before the interrupt. In ring 0 the frame is all that was pushed since. */
static uint32_t old_esp(const struct regs *r)
{
    return came_from_user(r) ? ((const struct user_regs *)r)->esp : (uint32_t)(uintptr_t)(r + 1);
}

static void handle(struct regs *r)
{
    if (r->int_no == VECTOR_SYSTEM_CALL) {
        if (!came_from_user(r)) {
            r->esp = old_esp(r);
            panic_regs(r, "The kernel made a system call");
        }
        irq_enable();                           /* the frame is safe on the thread's own stack */
        r->eax = (uint32_t)system_call(r);
        if (user_memory_is_open())
            panic_regs(r, "A system call left the program's memory open");
        return;
    }

    if (r->int_no < 32) {
        if (is_programs_fault(r))
            process_fault(r);                   /* does not return */
        /* A copy from or to a program that named a bad address goes on, and returns an error. */
        uintptr_t next = r->int_no == VECTOR_PAGE_FAULT ? usercopy_fault(r->eip, read_cr2()) : 0;
        if (next) {
            r->eip = next;
            return;
        }
        r->esp = old_esp(r);
        exception_panic(r);
    }

    if (r->int_no >= PIC_IRQ_BASE + 16)
        return;

    int irq = (int)r->int_no - PIC_IRQ_BASE;
    if (pic_spurious(irq))
        return;

    thread_enter_interrupt();
    if (irq_handlers[irq])
        irq_handlers[irq](r);

    pic_eoi(irq);
    /* This can go on with another thread. The interrupted one returns from here once it has the
     * CPU again. */
    thread_leave_interrupt();
}

void isr_handler(struct regs *r)
{
    if (came_from_user(r))
        user_check_entry(r);
    handle(r);
    if (came_from_user(r)) {
        irq_disable();                          /* until the program goes on */
        process_end_if_stopped();
    }
}
