#include "drivers/keyboard.h"
#include "arch/x86/idt.h"
#include "arch/x86/io.h"
#include "drivers/input.h"
#include "drivers/timer.h"

#include <stdint.h>

/* PS/2 keyboard, scan code set 1 (what the controller hands us by default), US layout. */

#define SC_LSHIFT 0x2A
#define SC_RSHIFT 0x36
#define SC_CTRL   0x1D
#define SC_CAPS   0x3A
#define SC_ESC    0x01
#define SC_EXT    0xE0

/* A key behind the 0xE0 prefix, told apart from the one with the same scan code without it. */
#define EXTENDED  0x100
#define SC_LWIN   (EXTENDED | 0x5B)
#define SC_RWIN   (EXTENDED | 0x5C)
#define SC_RCTRL  (EXTENDED | SC_CTRL)
/* Nobody presses these: keyboards send them around the arrows and the keys near them, depending
 * on Num Lock and the real Shift. */
#define SC_FAKE_LSHIFT (EXTENDED | SC_LSHIFT)
#define SC_FAKE_RSHIFT (EXTENDED | SC_RSHIFT)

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
static volatile uint16_t buf[BUF_SIZE];
static volatile char repeats[BUF_SIZE];         /* 1: that key repeats, it was held down */
static volatile uint32_t came[BUF_SIZE];        /* and the tick when it did */
static volatile unsigned head, tail;            /* head: write (IRQ), tail: read */

/* A keyboard waits at most 1 second before it repeats a key, and less from then on. A press that
 * comes later than this after the key's last code is a new one: the release was lost. */
#define REPEAT_TICKS (TIMER_HZ * 5 / 4)

#define LEFT  1
#define RIGHT 2
static int shift, ctrl;                         /* which of the two are held: LEFT, RIGHT, both */
static int caps, extended;
static char down[2 * EXTENDED];                 /* 1 for each key that is held */
static uint32_t code_tick[2 * EXTENDED];        /* and when its last code came */
static int last_pressed;                        /* the key pressed last, or 0 once it is let go */
static int esc_starts;                          /* Esc went down as Ctrl+Esc */
static int repeating;                           /* what is handled now is a repeat */
static int polled_repeat;                       /* so was the key polled last */

static void push(int c)
{
    unsigned next = (head + 1) % BUF_SIZE;
    if (next != tail) {                         /* drop keys when full */
        buf[head] = (uint16_t)c;
        repeats[head] = (char)repeating;
        came[head] = timer_ticks();
        head = next;
        input_arrived();
    }
}

/* A Shift or Ctrl key went down or was let go; the other one of the pair can still be held. */
static void hold(int *held, int side, int released)
{
    *held = released ? *held & ~side : *held | side;
}

/* The keys after an 0xE0 prefix byte that arrive as KEY_ codes, by scan code. The others are
 * ignored, such as keypad / and Enter. The Windows keys act on the release instead. */
static const uint8_t extended_keys[][2] = {
    { 0x48, KEY_UP },      { 0x50, KEY_DOWN },      { 0x4B, KEY_LEFT },
    { 0x4D, KEY_RIGHT },   { 0x47, KEY_HOME },      { 0x4F, KEY_END },
    { 0x49, KEY_PAGE_UP }, { 0x51, KEY_PAGE_DOWN }, { 0x53, KEY_DELETE },
};

static void extended_key(uint8_t sc)
{
    for (unsigned i = 0; i < sizeof(extended_keys) / sizeof(extended_keys[0]); i++) {
        if (extended_keys[i][0] == sc) {
            int c = extended_keys[i][1];
            if (c != KEY_DELETE)                /* the others move */
                c |= (shift ? KEY_SHIFT : 0) | (ctrl ? KEY_CTRL : 0);
            push(c);
            return;
        }
    }
}

static void keyboard_irq(struct regs *r)
{
    (void)r;
    uint8_t status = inb(0x64);
    if (!(status & 0x01) || (status & 0x20))    /* nothing there, or it is a mouse byte (IRQ 12's) */
        return;
    uint8_t sc = inb(0x60);

    if (sc == SC_EXT) {                         /* arrows, Page Up, right Ctrl, keypad / ... */
        extended = EXTENDED;
        return;
    }
    int released = sc & 0x80;
    sc &= 0x7F;
    int key = extended | sc;
    extended = 0;
    if (key == SC_FAKE_LSHIFT || key == SC_FAKE_RSHIFT)
        return;

    int last = last_pressed;                    /* before this one */
    uint32_t now = timer_ticks();
    repeating = !released && down[key] && now - code_tick[key] <= REPEAT_TICKS;
    down[key] = !released;
    code_tick[key] = now;
    if (!released && !repeating)
        last_pressed = key;
    else if (released && key == last)
        last_pressed = 0;

    if (key & EXTENDED) {
        if (key == SC_RCTRL)
            hold(&ctrl, RIGHT, released);
        else if (!released)
            extended_key(sc);
        else if (key == last && (key == SC_LWIN || key == SC_RWIN))
            push(KEY_START);                    /* let go with no other key pressed since */
        return;
    }

    switch (sc) {
    case SC_LSHIFT:
    case SC_RSHIFT:
        hold(&shift, sc == SC_LSHIFT ? LEFT : RIGHT, released);
        return;
    case SC_CTRL:
        hold(&ctrl, LEFT, released);
        return;
    case SC_CAPS:
        if (!released)
            caps = !caps;
        return;
    }

    if (released || sc >= sizeof(keymap) - 1)
        return;

    if (sc == SC_ESC) {
        if (!repeating) {
            esc_starts = ctrl && !shift;
            if (esc_starts)
                push(KEY_START);
        }
        if (esc_starts)                         /* its repeats do nothing, even without Ctrl */
            return;
    }

    char c = shift ? keymap_shift[sc] : keymap[sc];
    if (!c)
        return;
    if (c == '\t' && shift) {
        push(KEY_BACKTAB);
        return;
    }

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
    int c = buf[tail];
    polled_repeat = repeats[tail];
    tail = (tail + 1) % BUF_SIZE;
    return c;
}

int keyboard_repeated(void)
{
    return polled_repeat;
}

int keyboard_pending(void)
{
    return head != tail;
}

uint32_t keyboard_next_tick(void)
{
    return came[tail];
}
