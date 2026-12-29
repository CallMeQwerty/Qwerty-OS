#include "kernel/mutex.h"
#include "arch/x86/cpu.h"
#include "kernel/panic.h"
#include "kernel/thread.h"

#include <stddef.h>
#include <stdint.h>

static int yield_always;

void mutex_yield_always(int on)
{
    yield_always = on;
}

void mutex_lock(struct mutex *m)
{
    if (panic_active())
        return;
    struct thread *t = thread_current();
    if (thread_in_interrupt())
        panic("An interrupt handler asked for a lock\nIt interrupted \"%s\" and asked for \"%s\".",
              t->name, m->name);
    if (t->held && t->held->order >= m->order)
        panic("Locks in the wrong order\nThe thread \"%s\" holds \"%s\" and asked for \"%s\".",
              t->name, t->held->name, m->name);

    uint32_t flags = irq_save();
    if (!m->owner) {
        m->owner = t;
    } else {
        if (!(flags & EFLAGS_IF))
            panic("A thread waits for a lock with interrupts off\n\"%s\" asked for \"%s\".",
                  t->name, m->name);
        thread_wait(&m->waiters);               /* mutex_unlock has made it the owner */
    }
    m->outer = t->held;
    t->held = m;
    irq_restore(flags);
}

void mutex_unlock(struct mutex *m)
{
    if (panic_active())
        return;
    uint32_t flags = irq_save();
    struct thread *t = thread_current();
    if (t->held != m)
        panic("A thread unlocked a lock that is not its last one\n\"%s\" unlocked \"%s\" and "
              "holds \"%s\".", t->name, m->name, t->held ? t->held->name : "none");
    t->held = m->outer;
    m->owner = thread_wake_one(&m->waiters);
    irq_restore(flags);
    if (yield_always && (flags & EFLAGS_IF))    /* off: the caller counts on being alone */
        thread_yield();
}
