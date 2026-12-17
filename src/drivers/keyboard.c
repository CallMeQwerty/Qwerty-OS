#include "drivers/keyboard.h"
#include "arch/x86/idt.h"
#include "arch/x86/io.h"
#include "kernel/console.h"

#include <stdint.h>

/* PS/2 keyboard, scan code set 1 (what the controller hands us by default), US layout. */

#define SC_LSHIFT 0x2A
#define SC_RSHIFT 0x36
#define SC_CTRL   0x1D
#define SC_CAPS   0x3A
#define SC_EXT    0xE0

/* Indexed by scan code 0x00-0x39. Split literals keep \x1b and \0 from eating the next char. */
static const char keymap[] =
    "\0" "\x1b" "1234567890-=" "\b" "\t"
    "qwertyuiop[]" "\n" "\0"
    "asdfghjkl;'`" "\0"
    "\\zxcvbnm,./" "\0"
    "*" "\0" " ";

static const char keymap_shift[] =
    "\0" "\x1b" "!@#$%^&*()_+" "\b" "\t"
    "QWERTYUIOP{}" "\n" "\0"
    "ASDFGHJKL:\"~" "\0"
    "|ZXCVBNM<>?" "\0"
    "*" "\0" " ";

_Static_assert(sizeof(keymap) - 1 == 0x3A, "keymap must cover scan codes 0x00-0x39");
_Static_assert(sizeof(keymap_shift) - 1 == 0x3A, "shift keymap must cover scan codes 0x00-0x39");

#define BUF_SIZE 128
static volatile char buf[BUF_SIZE];
static volatile unsigned head, tail;            /* head: write (IRQ), tail: read */

static int shift, ctrl, caps, extended;

static void push(char c)
{
    unsigned next = (head + 1) % BUF_SIZE;
    if (next != tail) {                         /* drop keys when full */
        buf[head] = c;
        head = next;
    }
}

static void keyboard_irq(struct regs *r)
{
    (void)r;
    uint8_t status = inb(0x64);
    if (!(status & 0x01) || (status & 0x20))    /* nothing there, or it is a mouse byte (IRQ 12's) */
        return;
    uint8_t sc = inb(0x60);

    if (sc == SC_EXT) {                         /* arrows, keypad /, right ctrl... ignored */
        extended = 1;
        return;
    }
    if (extended) {
        extended = 0;
        return;
    }

    int released = sc & 0x80;
    sc &= 0x7F;

    switch (sc) {
    case SC_LSHIFT:
    case SC_RSHIFT:
        shift = !released;
        return;
    case SC_CTRL:
        ctrl = !released;
        return;
    case SC_CAPS:
        if (!released)
            caps = !caps;
        return;
    }

    if (released || sc >= sizeof(keymap) - 1)
        return;

    char c = shift ? keymap_shift[sc] : keymap[sc];
    if (!c)
        return;

    int is_alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    if (caps && is_alpha)
        c ^= 0x20;                              /* flip case */
    if (ctrl && is_alpha)
        c &= 0x1F;                              /* Ctrl+A = 1 ... Ctrl+Z = 26 */

    push(c);
}

void keyboard_init(void)
{
    if (inb(0x64) == 0xFF)                      /* no PS/2 controller: nothing to set up */
        return;
    for (int i = 0; i < 64 && (inb(0x64) & 0x01); i++)
        inb(0x60);                              /* drain anything left by the firmware */
    irq_install(1, keyboard_irq);
}

/* Single producer (IRQ) / single consumer: the IRQ only moves head, we only move tail. */
int keyboard_poll(void)
{
    if (head == tail)
        return -1;
    unsigned char c = (unsigned char)buf[tail];
    tail = (tail + 1) % BUF_SIZE;
    return c;
}

int keyboard_pending(void)
{
    return head != tail;
}

int serial_getkey(void)
{
    int s = serial_read();
    if (s == '\r')
        return '\n';
    if (s == 0x7F)
        return '\b';                            /* terminals send DEL for backspace */
    return s;
}

char keyboard_getchar(void)
{
    for (;;) {
        int c = keyboard_poll();
        if (c < 0)
            c = serial_getkey();
        if (c >= 0)
            return (char)c;

        /* sti takes effect after the next instruction, so no IRQ can slip in
         * between the check and hlt. The 100 Hz timer wakes us to poll serial. */
        __asm__ volatile ("cli");
        if (head == tail)
            __asm__ volatile ("sti; hlt");
        else
            __asm__ volatile ("sti");
    }
}
