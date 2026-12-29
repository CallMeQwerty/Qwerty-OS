/* Runs the keyboard driver, src/drivers/keyboard.c, on the host and plays the scan codes of a
 * PS/2 keyboard to it. QEMU sends only the simplest ones: a real keyboard puts Shift presses that
 * nobody made around the arrows, and has two Shift and two Ctrl keys that can be held together. */
#include "arch/x86/idt.h"
#include "arch/x86/io.h"
#include "drivers/input.h"
#include "drivers/keyboard.h"
#include "drivers/timer.h"

#include <stdint.h>
#include <stdio.h>

#define QUEUE 127                               /* keys that the driver keeps */

static irq_handler_t handler;
static uint8_t status, data;
static uint32_t now = 0u - TIMER_HZ;            /* the ticks start again from 0 on the way */

void irq_install(int irq, irq_handler_t h)
{
    if (irq == 1)
        handler = h;
}

uint8_t inb(uint16_t port)
{
    if (port == 0x64)
        return status;
    status = 0;
    return data;
}

uint32_t timer_ticks(void)
{
    return now;
}

static int woken;                               /* how often the driver woke the reader */

void input_arrived(void)
{
    woken++;
}

static void play(uint8_t byte, int from_mouse)
{
    data = byte;
    status = from_mouse ? 0x21 : 0x01;
    handler(NULL);
}

/* ---------- the sequences ---------- */

/* The bytes go up to a 0, which no key sends, and the codes to a -1. Every sequence lets go of
 * all its keys, so the next one starts afresh. */
static const struct {
    const char *name;
    uint8_t bytes[40];
    int codes[12];
} sequences[] = {
    { "letters", { 0x1E, 0x9E, 0x2A, 0x1E, 0x9E, 0xAA, 0x1E, 0x9E }, { 'a', 'A', 'a', -1 } },
    { "Caps Lock", { 0x3A, 0xBA, 0x1E, 0x9E, 0x02, 0x82, 0x2A, 0x1E, 0x9E, 0xAA, 0x3A, 0xBA },
      { 'A', '1', 'a', -1 } },
    { "Ctrl with letters", { 0x1D, 0x1E, 0x9E, 0x2E, 0xAE, 0x9D, 0x2E, 0xAE },
      { 1, 3, 'c', -1 } },
    { "right Ctrl with letters", { 0xE0, 0x1D, 0x2E, 0xAE, 0xE0, 0x9D, 0x2E, 0xAE },
      { 3, 'c', -1 } },
    { "Ctrl+Shift with a letter", { 0x1D, 0x2A, 0x1F, 0x9F, 0xAA, 0x9D }, { 19, -1 } },
    { "the keys that move",
      { 0xE0, 0x48, 0xE0, 0xC8, 0xE0, 0x50, 0xE0, 0xD0, 0xE0, 0x4B, 0xE0, 0xCB, 0xE0, 0x4D,
        0xE0, 0xCD, 0xE0, 0x47, 0xE0, 0xC7, 0xE0, 0x4F, 0xE0, 0xCF, 0xE0, 0x49, 0xE0, 0xC9,
        0xE0, 0x51, 0xE0, 0xD1 },
      { KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_END, KEY_PAGE_UP, KEY_PAGE_DOWN,
        -1 } },
    { "Shift with the keys that move",
      { 0x2A, 0xE0, 0x48, 0xE0, 0xC8, 0xE0, 0x51, 0xE0, 0xD1, 0xAA, 0xE0, 0x48, 0xE0, 0xC8 },
      { KEY_SHIFT | KEY_UP, KEY_SHIFT | KEY_PAGE_DOWN, KEY_UP, -1 } },
    { "Ctrl with the keys that move",
      { 0x1D, 0xE0, 0x47, 0xE0, 0xC7, 0x9D, 0xE0, 0x1D, 0xE0, 0x4F, 0xE0, 0xCF, 0xE0, 0x9D,
        0xE0, 0x4F, 0xE0, 0xCF },
      { KEY_CTRL | KEY_HOME, KEY_CTRL | KEY_END, KEY_END, -1 } },
    { "Ctrl+Shift with the keys that move",
      { 0x1D, 0x36, 0xE0, 0x4F, 0xE0, 0xCF, 0x9D, 0xE0, 0x4F, 0xE0, 0xCF, 0xB6 },
      { KEY_CTRL | KEY_SHIFT | KEY_END, KEY_SHIFT | KEY_END, -1 } },
    { "a key that is held down", { 0x2A, 0xE0, 0x4D, 0xE0, 0x4D, 0xAA, 0xE0, 0x4D, 0xE0, 0xCD },
      { KEY_SHIFT | KEY_RIGHT, KEY_SHIFT | KEY_RIGHT, KEY_RIGHT, -1 } },
    /* With both of a pair down, letting go of one leaves the other. */
    { "two Shift keys", { 0x2A, 0x36, 0xAA, 0x1E, 0x9E, 0xE0, 0x4B, 0xE0, 0xCB, 0xB6, 0x1E, 0x9E },
      { 'A', KEY_SHIFT | KEY_LEFT, 'a', -1 } },
    { "two Ctrl keys", { 0x1D, 0xE0, 0x1D, 0x9D, 0x2F, 0xAF, 0xE0, 0x9D, 0x2F, 0xAF },
      { 22, 'v', -1 } },
    /* With Num Lock on, the keyboard presses a Shift around the key. With it off and a real Shift
     * held, it lets that go and presses it again. Neither may count. */
    { "Num Lock", { 0xE0, 0x2A, 0xE0, 0x48, 0xE0, 0xC8, 0xE0, 0xAA, 0x1E, 0x9E },
      { KEY_UP, 'a', -1 } },
    { "Shift without Num Lock",
      { 0x2A, 0xE0, 0xAA, 0xE0, 0x4B, 0xE0, 0xCB, 0xE0, 0x2A, 0x1E, 0x9E, 0xAA, 0x36, 0xE0, 0xB6,
        0xE0, 0x49, 0xE0, 0xC9, 0xE0, 0x36, 0xB6 },
      { KEY_SHIFT | KEY_LEFT, 'A', KEY_SHIFT | KEY_PAGE_UP, -1 } },
    { "Delete, Tab and Backspace",
      { 0xE0, 0x53, 0xE0, 0xD3, 0x2A, 0xE0, 0x53, 0xE0, 0xD3, 0x0F, 0x8F, 0xAA, 0x0F, 0x8F, 0x0E,
        0x8E },
      { KEY_DELETE, KEY_DELETE, KEY_BACKTAB, '\t', '\b', -1 } },
    { "keypad / and Enter, which do nothing", { 0xE0, 0x35, 0xE0, 0xB5, 0xE0, 0x1C, 0xE0, 0x9C },
      { -1 } },
    { "the number pad's digits, which do nothing",
      { 0x47, 0xC7, 0x48, 0xC8, 0x49, 0xC9, 0x4B, 0xCB, 0x4C, 0xCC, 0x4D, 0xCD, 0x4F, 0xCF, 0x50,
        0xD0, 0x51, 0xD1, 0x52, 0xD2, 0x53, 0xD3 },
      { -1 } },
    { "a Windows key", { 0xE0, 0x5B, 0xE0, 0xDB, 0xE0, 0x5C, 0xE0, 0xDC },
      { KEY_START, KEY_START, -1 } },
    { "a Windows key with another", { 0xE0, 0x5B, 0xE0, 0x49, 0xE0, 0xC9, 0xE0, 0xDB },
      { KEY_PAGE_UP, -1 } },
    { "a Windows key with right Ctrl", { 0xE0, 0x5B, 0xE0, 0x1D, 0xE0, 0x9D, 0xE0, 0xDB },
      { -1 } },
    /* The left arrow is let go meanwhile, and the keyboard presses the held Shift again. */
    { "a Windows key with a Shift that nobody pressed",
      { 0x2A, 0xE0, 0xAA, 0xE0, 0x4B, 0xE0, 0x5B, 0xE0, 0xCB, 0xE0, 0x2A, 0xE0, 0xDB, 0xAA },
      { KEY_SHIFT | KEY_LEFT, KEY_START, -1 } },
    { "Ctrl+Esc", { 0x1D, 0x01, 0x01, 0x9D, 0x01, 0x81, 0x01, 0x81 }, { KEY_START, 0x1B, -1 } },
    { "right Ctrl+Esc", { 0xE0, 0x1D, 0x01, 0x81, 0xE0, 0x9D }, { KEY_START, -1 } },
    { "Ctrl+Shift+Esc", { 0x1D, 0x2A, 0x01, 0x81, 0xAA, 0x9D }, { 0x1B, -1 } },
};

static int test_sequence(int i)
{
    int ok = 1, n = 0;
    for (const uint8_t *b = sequences[i].bytes; *b; b++)
        play(*b, 0);
    for (const int *want = sequences[i].codes;; want++, n++) {
        int got = keyboard_poll();
        if (got != *want) {
            printf("      key %d: got %#x, not %#x\n", n, (unsigned)got, (unsigned)*want);
            ok = 0;
        }
        if (got < 0 || *want < 0)
            break;
    }
    while (keyboard_poll() >= 0)
        ;
    return ok;
}

/* A full queue drops new keys and keeps the ones it has, whole and in order. Each key that it takes
 * wakes the reader. */
static int test_full(void)
{
    woken = 0;
    play(0x2A, 0);
    for (int i = 0; i < QUEUE + 50; i++) {
        play(0xE0, 0);
        play(i % 2 ? 0x49 : 0x48, 0);
    }
    play(0xAA, 0);
    if (woken != QUEUE)
        return 0;
    for (int i = 0; i < QUEUE; i++)
        if (!keyboard_pending() ||
            keyboard_poll() != (KEY_SHIFT | (i % 2 ? KEY_PAGE_UP : KEY_UP)))
            return 0;
    return !keyboard_pending() && keyboard_poll() == -1;
}

/* A key has the time when it came, however late it is polled. */
static int test_times(void)
{
    uint32_t start = now;
    play(0x1E, 0);
    now += 7;
    play(0x9E, 0);
    play(0x02, 0);
    play(0x82, 0);
    now += 1000;
    int ok = keyboard_next_tick() == start && keyboard_poll() == 'a' &&
             keyboard_next_tick() == start + 7 && keyboard_poll() == '1';
    return ok && !keyboard_pending();
}

/* The mouse shares the port. Its bytes are not keys, also between a prefix and its key. */
static int test_mouse(void)
{
    play(0x1E, 1);
    play(0xE0, 0);
    play(0x1E, 1);
    play(0x49, 0);
    return keyboard_poll() == KEY_PAGE_UP && keyboard_poll() == -1;
}

/* keyboard_repeated goes with the key polled last, however many are in the queue behind it. */
static int test_repeats(void)
{
    static const struct {
        uint8_t byte;                           /* 0: an 0xE0 prefix, for the next one */
        int repeated;                           /* -1: no key comes from it */
    } steps[] = {
        { 0x1C, 0 }, { 0x1C, 1 }, { 0x1C, 1 }, { 0x9C, -1 },    /* Enter, held down */
        { 0x1C, 0 }, { 0x39, 0 }, { 0x39, 1 },  /* pressed again, and Space while it is held */
        { 0xB9, -1 }, { 0x9C, -1 }, { 0x39, 0 }, { 0xB9, -1 },
        { 0x1C, 0 }, { 0x2A, -1 }, { 0xAA, -1 }, { 0x1C, 1 },   /* Shift, and then Space, */
        { 0x39, 0 }, { 0xB9, -1 }, { 0x1C, 1 }, { 0x9C, -1 },   /* while Enter is held */
        /* Up with Num Lock on, from a keyboard that repeats the Shift that nobody pressed too */
        { 0, -1 }, { 0x2A, -1 }, { 0, -1 }, { 0x48, 0 }, { 0, -1 }, { 0x2A, -1 }, { 0, -1 },
        { 0x48, 1 }, { 0, -1 }, { 0xC8, -1 }, { 0, -1 }, { 0xAA, -1 },
        { 0, -1 }, { 0x49, 0 }, { 0, -1 }, { 0x49, 1 }, { 0, -1 }, { 0xC9, -1 },    /* Page Up */
        { 0, -1 }, { 0x5B, -1 }, { 0, -1 }, { 0x5B, -1 }, { 0, -1 }, { 0xDB, 0 },   /* Windows */
    };
    int ok = 1, count = (int)(sizeof(steps) / sizeof(steps[0]));
    for (int i = 0; i < count; i++)
        play(steps[i].byte ? steps[i].byte : 0xE0, 0);
    for (int i = 0; i < count; i++)
        if (steps[i].repeated >= 0 &&
            (keyboard_poll() < 0 || keyboard_repeated() != steps[i].repeated))
            ok = 0;
    return ok && keyboard_poll() == -1;
}

/* A key whose release got lost is not held for ever: a press that comes later than any keyboard
 * would repeat the key is a new one. */
static int test_lost_releases(void)
{
    static const struct {
        uint32_t ticks;                         /* since the byte before */
        uint8_t byte;
        int repeated;                           /* -1: no key comes from it */
    } steps[] = {
        { 0, 0x1C, 0 }, { TIMER_HZ, 0x1C, 1 },  /* Enter repeats, after the longest delay */
        { TIMER_HZ / 2, 0x1C, 1 }, { 3, 0x1C, 1 }, { 3, 0x1C, 1 },
        { TIMER_HZ * 3 / 2, 0x1C, 0 },          /* and is pressed again: its release was lost */
        { TIMER_HZ / 2, 0x1C, 1 },              /* this one is held as well, and lost again */
        { TIMER_HZ, 0x1E, 0 }, { 5, 0x9E, -1 }, /* another key meanwhile makes no difference */
        { TIMER_HZ / 2, 0x1C, 0 }, { 5, 0x9C, -1 }, { 5, 0x1C, 0 }, { 5, 0x9C, -1 },
        { 5, 0x1D, -1 }, { 5, 0x01, 0 },        /* Ctrl+Esc, without the release of Esc, */
        { 5, 0x9D, -1 }, { 2 * TIMER_HZ, 0x01, 0 }, { 5, 0x81, -1 },    /* and then Esc */
    };
    int ok = 1, c = -1;
    for (int i = 0; i < (int)(sizeof(steps) / sizeof(steps[0])); i++) {
        now += steps[i].ticks;
        play(steps[i].byte, 0);
        int got = keyboard_poll();
        if ((got >= 0 ? keyboard_repeated() : -1) != steps[i].repeated) {
            printf("      step %d is wrong\n", i);
            ok = 0;
        }
        c = got >= 0 ? got : c;
    }
    return ok && c == 0x1B;                     /* not KEY_START, as before */
}

static int report(const char *name, int ok)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", name);
    return !ok;
}

int main(void)
{
    int failed = 0;
    keyboard_init();
    if (!handler)
        return report("keyboard_init", 0);
    for (int i = 0; i < (int)(sizeof(sequences) / sizeof(sequences[0])); i++)
        failed += report(sequences[i].name, test_sequence(i));
    failed += report("presses and repeats", test_repeats());
    failed += report("lost releases", test_lost_releases());
    failed += report("a full queue", test_full());
    failed += report("bytes of the mouse", test_mouse());
    failed += report("the time of a key", test_times());
    if (failed)
        printf("%d keyboard tests failed.\n", failed);
    else
        printf("All keyboard tests passed.\n");
    return failed != 0;
}
