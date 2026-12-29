#include "kernel/thread.h"
#include "arch/x86/boot.h"
#include "arch/x86/context.h"
#include "arch/x86/cpu.h"
#include "arch/x86/tss.h"
#include "drivers/timer.h"
#include "kernel/heap.h"
#include "kernel/kstack.h"
#include "kernel/mutex.h"
#include "kernel/panic.h"
#include "kernel/space.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* Everything here is only touched with interrupts off, which on one CPU keeps everybody else
 * out. */

/* Whatever runs before thread_init is this thread already, so that mutexes have an owner. */
static struct thread main_thread = {
    .name = "main",
    .state = THREAD_RUNNING,
    .stack = (uintptr_t)boot_stack,
    .stack_end = (uintptr_t)boot_stack_end,
};
static struct thread *current = &main_thread;
static struct thread *all = &main_thread;       /* the oldest first, linked by all_next */

/* Runs when no other thread is ready. It is never in the ready queue and never waits. */
static struct thread *idle;

static struct wait_queue ready;
static int switch_due;                          /* once the interrupt handler is done */
static int in_interrupt;

/* ---------- queues ---------- */

static void push(struct wait_queue *q, struct thread *t)
{
    t->queue = q;
    t->next = NULL;
    if (q->last)
        q->last->next = t;
    else
        q->first = t;
    q->last = t;
}

static void remove(struct thread *t)
{
    struct wait_queue *q = t->queue;
    struct thread *prev = NULL;
    if (!q)
        return;
    for (struct thread *i = q->first; i != t; i = i->next)
        prev = i;
    if (prev)
        prev->next = t->next;
    else
        q->first = t->next;
    if (q->last == t)
        q->last = prev;
    t->queue = NULL;
}

static struct thread *pop(struct wait_queue *q)
{
    struct thread *t = q->first;
    if (t)
        remove(t);
    return t;
}

/* ---------- switching ---------- */

/* Gives the CPU to the thread that is ready longest, or to idle. The caller has put the current
 * one where it belongs, and gets the CPU back when somebody made it ready. */
static void run_next(void)
{
    if (irq_enabled())
        panic("The scheduler was called with interrupts on\nThread: %s", current->name);
    struct thread *from = current, *to = pop(&ready);
    if (!to)
        to = idle;
    to->state = THREAD_RUNNING;
    current = to;
    /* Both stacks are in the kernel's part, which is the same in every space. */
    space_load(to->space);
    tss_set_stack(to->stack_end);
    context_switch(&from->context, to->context);
}

static void make_ready(struct thread *t)
{
    t->state = THREAD_READY;
    push(&ready, t);
    if (in_interrupt)
        switch_due = 1;
}

/* Ends the current thread's turn. */
static void give_way(void)
{
    if (!ready.first)
        return;
    current->state = THREAD_READY;
    if (current != idle)
        push(&ready, current);
    run_next();
}

void thread_yield(void)
{
    uint32_t flags = irq_save();
    give_way();
    irq_restore(flags);
}

/* ---------- waiting ---------- */

/* Waits in q, or in none, and until that many ticks have passed unless they are THREAD_NO_LIMIT. */
static enum wait_end wait(struct wait_queue *q, uint32_t ticks, int stoppable)
{
    struct thread *t = current;
    if (irq_enabled())
        panic("A thread waits with interrupts on\n\"%s\" could miss its wake-up.", t->name);
    if (in_interrupt || t == idle)
        panic("%s cannot wait", in_interrupt ? "An interrupt handler" : "The idle thread");
    if (stoppable && t->stop)
        return WAIT_STOPPED;
    t->state = THREAD_WAITING;
    t->stoppable = stoppable;
    t->timed = ticks != THREAD_NO_LIMIT;
    t->wake_at = timer_ticks() + ticks;
    if (q)
        push(q, t);
    run_next();
    return t->wait_end;
}

void thread_wait(struct wait_queue *q)
{
    wait(q, THREAD_NO_LIMIT, 0);
}

enum wait_end thread_wait_ticks(struct wait_queue *q, uint32_t ticks)
{
    return wait(q, ticks, 0);
}

enum wait_end thread_wait_or_stop(struct wait_queue *q, uint32_t ticks)
{
    return wait(q, ticks, 1);
}

void thread_sleep(uint32_t ticks)
{
    if (ticks == 0)
        return;
    uint32_t flags = irq_save();
    wait(NULL, ticks, 0);
    irq_restore(flags);
}

/* Ends the wait of a thread that is in q, or in no queue. */
static void end_wait(struct thread *t, enum wait_end how)
{
    t->wait_end = how;
    remove(t);
    make_ready(t);
}

struct thread *thread_wake_one(struct wait_queue *q)
{
    uint32_t flags = irq_save();
    struct thread *t = q->first;
    if (t)
        end_wait(t, WAIT_WOKEN);
    irq_restore(flags);
    return t;
}

void thread_wake_all(struct wait_queue *q)
{
    uint32_t flags = irq_save();                /* none runs, and waits again, before the last */
    while (thread_wake_one(q))
        ;
    irq_restore(flags);
}

void thread_ask_stop(struct thread *t)
{
    uint32_t flags = irq_save();
    t->stop = 1;
    if (t->state == THREAD_WAITING && t->stoppable)
        end_wait(t, WAIT_STOPPED);
    irq_restore(flags);
}

int thread_stopped(void)
{
    return current->stop;
}

void thread_forget_stop(void)
{
    current->stop = 0;
}

/* ---------- interrupts ---------- */

void thread_tick(void)
{
    for (struct thread *t = all; t; t = t->all_next) {
        /* The signed difference survives the wraparound of the ticks. */
        if (t->state == THREAD_WAITING && t->timed && (int32_t)(timer_ticks() - t->wake_at) >= 0)
            end_wait(t, WAIT_TIME_OVER);
    }
    if (ready.first)
        switch_due = 1;                         /* the current thread has had its turn */
}

void thread_enter_interrupt(void)
{
    in_interrupt = 1;
}

void thread_leave_interrupt(void)
{
    in_interrupt = 0;
    if (switch_due) {
        switch_due = 0;
        give_way();
    }
}

int thread_in_interrupt(void)
{
    return in_interrupt;
}

/* ---------- threads ---------- */

/* Where a new thread starts, on its own stack, with interrupts off as after every switch. */
static void start(void)
{
    irq_enable();
    current->entry(current->arg);
    thread_exit();
}

static void idle_loop(void *arg)
{
    (void)arg;
    for (;;)
        irq_enable_and_halt();
}

/* A thread that is in no queue yet, or NULL. */
static struct thread *new_thread(const char *name, void (*entry)(void *arg), void *arg)
{
    struct thread *t = kzalloc(sizeof(*t));
    uintptr_t stack = t ? kstack_alloc() : 0;
    if (!stack) {
        kfree(t);
        return NULL;
    }
    size_t len = strlen(name);
    memcpy(t->name, name, len < THREAD_NAME_MAX ? len : THREAD_NAME_MAX - 1);
    t->state = THREAD_READY;
    t->entry = entry;
    t->arg = arg;
    t->stack = stack;
    t->stack_end = stack + KSTACK_SIZE;
    t->context = context_new(t->stack_end, start);

    uint32_t flags = irq_save();
    struct thread *last = all;
    while (last->all_next)
        last = last->all_next;
    last->all_next = t;
    irq_restore(flags);
    return t;
}

void thread_init(void)
{
    idle = new_thread("idle", idle_loop, NULL);
    if (!idle)
        panic("No memory for the idle thread");
}

struct thread *thread_create(const char *name, void (*entry)(void *arg), void *arg)
{
    struct thread *t = new_thread(name, entry, arg);
    if (t) {
        uint32_t flags = irq_save();
        make_ready(t);
        irq_restore(flags);
    }
    return t;
}

void thread_exit(void)
{
    irq_disable();
    if (current->held)
        panic("A thread ended with a lock\n\"%s\" holds the lock \"%s\".", current->name,
              current->held->name);
    if (current->space)
        panic("A thread ended in an address space\n\"%s\" still uses one.", current->name);
    current->state = THREAD_EXITED;
    thread_wake_all(&current->joiners);
    run_next();
    __builtin_unreachable();                    /* nobody makes it ready again */
}

void thread_join(struct thread *t)
{
    if (t == current)
        panic("A thread waits for its own end\n\"%s\" joins itself.", t->name);
    if (current->held)
        panic("A thread waits for another with a lock\n\"%s\" holds the lock \"%s\" and joins "
              "\"%s\".", current->name, current->held->name, t->name);
    uint32_t flags = irq_save();
    while (t->state != THREAD_EXITED)
        thread_wait(&t->joiners);
    struct thread *before = all;                /* never t: the first one is main */
    while (before->all_next != t)
        before = before->all_next;
    before->all_next = t->all_next;
    irq_restore(flags);
    current->heap_blocks += t->heap_blocks;
    current->heap_bytes += t->heap_bytes;
    current->heap_changes += t->heap_changes;
    kstack_free(t->stack);
    kfree(t);
}

void thread_use_space(struct space *s)
{
    if (s && !s->directory)
        panic("\"%s\" cannot use an address space that is gone", current->name);
    uint32_t flags = irq_save();
    if (current->space)
        current->space->threads--;
    if (s)
        s->threads++;
    current->space = s;
    space_load(s);
    irq_restore(flags);
}

struct space *thread_space(void)
{
    return current->space;
}

struct thread *thread_current(void)
{
    return current;
}

int thread_is_main(void)
{
    return current == &main_thread;
}

/* ---------- what is known about them ---------- */

int thread_stack_overflowed(uintptr_t addr)
{
    /* At least a page below every stack is not mapped, and no function takes more at once. */
    return addr < current->stack && addr >= current->stack - KSTACK_GUARD;
}

/* Stacks start as zeros and grow down: the lowest byte that is not zero shows how far one got. */
static uint32_t stack_used(const struct thread *t)
{
    const uint32_t *word = (const uint32_t *)t->stack, *end = (const uint32_t *)t->stack_end;
    while (word < end && *word == 0)
        word++;
    return (uint32_t)((uintptr_t)end - (uintptr_t)word);
}

int thread_get_info(unsigned index, struct thread_info *out)
{
    static const char *const states[] = {
        [THREAD_READY] = "ready",
        [THREAD_RUNNING] = "running",
        [THREAD_WAITING] = "waiting",
        [THREAD_EXITED] = "ended",
    };
    uint32_t flags = irq_save();
    const struct thread *t = all;
    while (t && index--)
        t = t->all_next;
    if (t) {
        memcpy(out->name, t->name, sizeof(out->name));
        out->state = states[t->state];
        out->stack_used = stack_used(t);
        out->stack_size = (uint32_t)(t->stack_end - t->stack);
    }
    irq_restore(flags);
    return t ? 0 : -1;
}
