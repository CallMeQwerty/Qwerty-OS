#include "kernel/panic.h"
#include "arch/x86/cpu.h"
#include "arch/x86/tss.h"
#include "drivers/serial.h"
#include "kernel/console.h"
#include "kernel/thread.h"
#include "lib/printf.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

static int panicking;

int panic_active(void)
{
    return panicking > 0;
}

/* Where a panic prints: the console, which mirrors to the serial port, or the serial
 * port alone. */
struct out {
    void (*put)(char c);
    int in_header;                              /* the header still needs its " ***" */
};

static void out_write(struct out *o, const char *s)
{
    while (*s)
        o->put(*s++);
}

/* Prints the message, closing the header with " ***" at its first newline. */
static void emit(char c, void *ctx)
{
    struct out *o = ctx;
    if (c == '\n' && o->in_header) {
        out_write(o, " ***");
        o->in_header = 0;
    }
    o->put(c);
}

static __attribute__((format(printf, 2, 3))) void out_printf(struct out *o, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vformat(emit, o, fmt, ap);
    va_end(ap);
}

struct message {
    const struct regs *r;                       /* or NULL */
    const char *fmt;
    va_list ap;
};

static void show(void *arg)
{
    struct message *m = arg;
    const struct regs *r = m->r;
    int nested = panicking++;

    /* A third level means the nested panic faulted too, while it wrote to the serial
     * port. Trying again would fault again, one level deeper each time, without an end.
     * Stop here; what was printed stays. */
    if (nested > 1)
        halt_forever();

    /* A nested panic means the first one faulted while it printed or painted the
     * screen, so it goes around the console and the screen: it writes to the serial
     * port only, and leaves the screen as it is. */
    struct out o = { nested ? serial_putchar : console_putchar, 1 };
    if (!nested)
        console_set_color(VGA_WHITE, VGA_RED);
    out_write(&o, "\n*** KERNEL PANIC: ");
    vformat(emit, &o, m->fmt, m->ap);
    emit('\n', &o);

    if (r) {
        out_printf(&o, "err=%08x  eip=%08x  cs=%04x  eflags=%08x\n", r->err_code, r->eip, r->cs,
                   r->eflags);
        out_printf(&o, "eax=%08x  ebx=%08x  ecx=%08x  edx=%08x\n", r->eax, r->ebx, r->ecx,
                   r->edx);
        out_printf(&o, "esi=%08x  edi=%08x  ebp=%08x  esp=%08x  cr2=%08x\n", r->esi, r->edi,
                   r->ebp, r->esp, read_cr2());
    }
    out_printf(&o, "System halted. Thread: %s", thread_current()->name);

    /* In graphics mode the flush paints the screen. */
    if (!nested)
        console_flush();
    halt_forever();
}

/* Printing and painting takes more than a kilobyte of stack. If the caller has less, that would
 * run into the guard page, and the panic would end before it is on the screen. */
static __attribute__((noreturn)) void vpanic(const struct regs *r, const char *fmt, va_list ap)
{
    /* Nothing else runs from here on: no interrupt can switch to another thread, and mutexes
     * let the panic through. */
    irq_disable();
    struct message m = { .r = r, .fmt = fmt };
    va_copy(m.ap, ap);
    run_on_panic_stack(show, &m);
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
