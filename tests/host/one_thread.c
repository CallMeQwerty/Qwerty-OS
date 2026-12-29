/* The scheduler for the host tests that have a single thread. The mutexes are the kernel's own,
 * src/kernel/mutex.c, so a lock that is taken twice or in the wrong order panics here too, and so
 * does the next lock after a missing unlock. One that is still held at the end fails the test. */
#include "kernel/mutex.h"
#include "kernel/panic.h"
#include "kernel/thread.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static struct thread only = { .name = "the host test", .state = THREAD_RUNNING };

struct thread *thread_current(void)
{
    return &only;
}

int thread_in_interrupt(void)
{
    return 0;
}

void thread_wait(struct wait_queue *q)
{
    (void)q;
    panic("The only thread waits");
}

/* A test can have one of its own, for what other threads would do then. */
__attribute__((weak)) void thread_yield(void)
{
}

struct thread *thread_wake_one(struct wait_queue *q)
{
    (void)q;
    return NULL;
}

int panic_active(void)
{
    return 0;
}

/* Some tests have one of their own. */
__attribute__((weak)) void panic(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("      panic: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    fflush(stdout);
    abort();
}

__attribute__((destructor)) static void check_locks(void)
{
    if (only.held) {
        printf("      the lock \"%s\" is still held at the end\n", only.held->name);
        fflush(stdout);
        _exit(1);
    }
}
