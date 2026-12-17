#include "kernel/panic.h"
#include "arch/x86/cpu.h"
#include "kernel/console.h"
#include "lib/printf.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

static int panicking;

/* Prints the message, closing the header with " ***" at its first newline. */
static void emit(char c, void *ctx)
{
    int *in_header = ctx;
    if (c == '\n' && *in_header) {
        console_write(" ***");
        *in_header = 0;
    }
    console_putchar(c);
}

static __attribute__((noreturn)) void vpanic(const struct regs *r, const char *fmt, va_list ap)
{
    irq_disable();                              /* nothing else runs from here on */
    int nested = panicking++;

    console_set_color(VGA_WHITE, VGA_RED);
    console_write("\n*** KERNEL PANIC: ");
    int in_header = 1;
    vformat(emit, &in_header, fmt, ap);
    if (in_header)
        console_write(" ***");
    console_putchar('\n');

    if (r) {
        kprintf("err=%08x  eip=%08x  cs=%04x  eflags=%08x\n", r->err_code, r->eip, r->cs,
                r->eflags);
        kprintf("eax=%08x  ebx=%08x  ecx=%08x  edx=%08x\n", r->eax, r->ebx, r->ecx, r->edx);
        kprintf("esi=%08x  edi=%08x  ebp=%08x  cr2=%08x\n", r->esi, r->edi, r->ebp, read_cr2());
    }
    console_write("System halted.");

    /* In graphics mode the flush paints the screen. A panic inside the flush would
     * come back here, so a nested panic leaves the screen as it is. */
    if (!nested)
        console_flush();
    halt_forever();
}

void panic(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vpanic(NULL, fmt, ap);
}

void panic_regs(const struct regs *r, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vpanic(r, fmt, ap);
}
