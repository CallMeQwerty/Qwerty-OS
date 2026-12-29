#include "shell/input.h"
#include "arch/x86/cpu.h"
#include "drivers/serial.h"
#include "drivers/timer.h"
#include "kernel/thread.h"

#include <stdint.h>

#define CTRL_C 3

/* Everything here is only touched with interrupts off. */
static char keys[SHELL_INPUT_MAX];
static unsigned first, count;                   /* the oldest key, and how many wait */
static struct wait_queue shell;
static char running[SHELL_NAME_MAX];            /* empty: no command */
static uint32_t running_since;
static struct thread *runner;                   /* of the command */

void shell_input(char c)
{
    uint32_t flags = irq_save();
    if (c == CTRL_C && running[0]) {
        count = 0;
        thread_ask_stop(runner);
    }
    if (count < SHELL_INPUT_MAX) {
        keys[(first + count) % SHELL_INPUT_MAX] = c;
        count++;
        thread_wake_all(&shell);
    }
    irq_restore(flags);
}

void shell_input_serial(void)
{
    int c;
    /* Only `main` adds keys, so there is still room after the look. */
    while (count < SHELL_INPUT_MAX && (c = serial_getkey()) >= 0)
        shell_input((char)c);
}

char shell_input_next(void)
{
    uint32_t flags = irq_save();
    while (count == 0)
        thread_wait(&shell);
    char c = keys[first];
    first = (first + 1) % SHELL_INPUT_MAX;
    count--;
    irq_restore(flags);
    return c;
}

void shell_command_starts(const char *name)
{
    uint32_t flags = irq_save();
    unsigned i = 0;
    for (; name[i] && i < SHELL_NAME_MAX - 1; i++)
        running[i] = name[i];
    running[i] = '\0';
    running_since = timer_ticks();
    runner = thread_current();
    irq_restore(flags);
}

void shell_command_ended(void)
{
    uint32_t flags = irq_save();
    running[0] = '\0';
    thread_forget_stop();                       /* it was for this command */
    irq_restore(flags);
}

int shell_running(char name[SHELL_NAME_MAX], uint32_t *since)
{
    uint32_t flags = irq_save();
    for (unsigned i = 0; i < SHELL_NAME_MAX; i++)
        name[i] = running[i];
    *since = running_since;
    irq_restore(flags);
    return name[0] != '\0';
}
