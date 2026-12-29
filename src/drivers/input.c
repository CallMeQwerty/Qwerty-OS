#include "drivers/input.h"
#include "kernel/thread.h"

static struct wait_queue waiting;

void input_arrived(void)
{
    thread_wake_all(&waiting);
}

void input_wait(void)
{
    thread_wait_ticks(&waiting, 1);
}
