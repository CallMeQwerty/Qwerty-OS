#include "kernel/request.h"
#include "arch/x86/cpu.h"
#include "drivers/input.h"
#include "kernel/mutex.h"
#include "kernel/panic.h"
#include "kernel/thread.h"

#include <stddef.h>
#include <stdint.h>

/* On the stack of the thread that waits for it. */
struct request {
    void (*fn)(void *arg);
    void *arg;
    int done;
    struct wait_queue asker;
    struct request *next;
};

/* Only touched with interrupts off. */
static struct request *first, *last;

void request_run(void (*fn)(void *arg), void *arg)
{
    const struct thread *t = thread_current();
    if (thread_is_main()) {
        fn(arg);
        return;
    }
    if (t->held)
        panic("A thread waits for \"main\" with a lock\n\"%s\" holds the lock \"%s\".", t->name,
              t->held->name);
    struct request r = { .fn = fn, .arg = arg };
    uint32_t flags = irq_save();
    if (first)
        last->next = &r;
    else
        first = &r;
    last = &r;
    input_arrived();
    while (!r.done)
        thread_wait(&r.asker);
    irq_restore(flags);
}

static struct request *take(void)
{
    uint32_t flags = irq_save();
    struct request *r = first;
    if (r)
        first = r->next;
    irq_restore(flags);
    return r;
}

void request_serve(void)
{
    struct request *r;
    while ((r = take())) {
        r->fn(r->arg);
        uint32_t flags = irq_save();            /* r is gone as soon as its thread runs */
        r->done = 1;
        thread_wake_all(&r->asker);
        irq_restore(flags);
    }
}

int request_pending(void)
{
    return first != NULL;
}
