#include "kernel/process.h"
#include "arch/x86/idt.h"
#include "arch/x86/user.h"
#include "drivers/timer.h"
#include "kernel/heap.h"
#include "kernel/panic.h"
#include "kernel/pmm.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

void process_init(void)
{
    /* Enough for the desktop to go on, and to change its resolution, while programs have all of the
     * other memory: 4 MiB, or less if there is little. */
    const uint32_t some = pmm_free_frames() / 8;
    pmm_keep_from_programs(some < 1024 ? some : 1024);
}

static uint32_t count;

/* Counts a new process, if there may be one more. */
static int count_up(void)
{
    uint32_t flags = irq_save();
    int room = count < PROCESS_MAX;
    count += room;
    irq_restore(flags);
    return room;
}

static void count_down(void)
{
    uint32_t flags = irq_save();
    count--;
    irq_restore(flags);
}

/* Processes that nobody holds any more. `main` joins their threads, which cannot do that for
 * themselves. */
static struct process *orphans;

/* ---------- the console ---------- */

static void console_ended(struct object *o)
{
    (void)o;
    panic("The console was put back more often than it was held");
}

static const struct object_type console_type = { .destroy = console_ended };
struct object process_console = { .type = &console_type, .holds = 1 };

/* ---------- the end ---------- */

/* Its thread has ended, or is about to. Not in that thread. */
static void give_back(struct process *p)
{
    thread_join(p->thread);
    kfree(p);
    count_down();
}

static void process_unheld(struct object *o)
{
    struct process *p = (struct process *)o;
    if (p != process_current()) {
        give_back(p);
        return;
    }
    uint32_t flags = irq_save();
    p->next_orphan = orphans;
    orphans = p;
    irq_restore(flags);
}

const struct object_type process_type = { .destroy = process_unheld };

void process_reap(void)
{
    for (;;) {
        uint32_t flags = irq_save();
        struct process *p = orphans;
        if (p)
            orphans = p->next_orphan;
        irq_restore(flags);
        if (!p)
            return;
        give_back(p);
    }
}

static void set_state(struct process *p, int state)
{
    uint32_t flags = irq_save();
    p->state = state;
    thread_wake_all(&p->waiters);
    irq_restore(flags);
}

/* Gives back all that the program had, in its own thread, and ends that. The rest goes with
 * give_back(). */
static __attribute__((noreturn)) void end(struct process *p, enum sys_ended ended, int32_t status)
{
    handle_close_all(&p->handles);
    thread_use_space(NULL);
    space_destroy(&p->space);
    kfree(p->buffer);
    p->ended = ended;
    p->status = status;
    set_state(p, PROCESS_ENDED);
    object_put(&p->object);                     /* frees p after the end of this thread */
    thread_exit();
}

void process_exit(int32_t status)
{
    end(process_current(), SYS_ENDED_EXIT, status);
}

void process_fault(const struct regs *r)
{
    struct process *p = process_current();
    p->fault = (struct process_fault){
        .vector = r->int_no,
        .error = r->err_code,
        .address = r->int_no == VECTOR_PAGE_FAULT ? read_cr2() : 0,
        .eip = r->eip,
    };
    irq_enable();                               /* what it had can need the disk to go */
    end(p, SYS_ENDED_FAULT, (int32_t)r->int_no);
}

void process_end_if_stopped(void)
{
    if (!thread_stopped())
        return;
    irq_enable();
    end(process_current(), SYS_ENDED_STOPPED, 0);
}

/* ---------- the start ---------- */

/* The thread of a process. */
static void run(void *arg)
{
    struct process *p = arg;
    struct process_entry entry;
    thread_current()->process = p;
    thread_use_space(&p->space);
    p->error = p->load(p->load_arg, &entry);
    if (p->error == 0 && thread_stopped())
        p->error = SYS_ERR_STOPPED;
    if (p->error != 0)
        end(p, SYS_ENDED_EXIT, 0);
    set_state(p, PROCESS_RUNNING);
    irq_disable();
    process_end_if_stopped();
    user_enter(entry.eip, entry.esp);
}

/* A process that its thread will run, held once. Returns NULL without memory. */
static struct process *new_process(const char *name, struct object *const io[3])
{
    struct process *p = kzalloc(sizeof(*p));
    if (!p)
        return NULL;
    /* The space first: only that says no when programs have had their part of the memory. */
    if (space_create(&p->space) != 0) {
        kfree(p);
        return NULL;
    }
    p->buffer = kmalloc(PROCESS_BUFFER);
    if (!p->buffer) {
        space_destroy(&p->space);
        kfree(p);
        return NULL;
    }
    object_init(&p->object, &process_type);
    const size_t len = strlen(name);
    memcpy(p->name, name, len < THREAD_NAME_MAX ? len : THREAD_NAME_MAX - 1);
    for (int i = 0; i < 3; i++) {
        if (io[i])
            object_hold(io[i]);
        p->handles.object[i] = io[i];
    }
    return p;
}

/* Takes a new process apart that got no thread. */
static void call_off(struct process *p)
{
    handle_close_all(&p->handles);
    space_destroy(&p->space);
    kfree(p->buffer);
    kfree(p);
}

int process_start(const char *name, process_load_fn load, void *arg, struct object *const io[3],
                  struct process **out)
{
    if (!count_up())
        return SYS_ERR_TOO_MANY;
    struct process *p = new_process(name, io);
    if (!p) {
        count_down();
        return SYS_ERR_NO_MEMORY;
    }
    p->load = load;
    p->load_arg = arg;
    object_hold(&p->object);                    /* by the process itself; the other is *out */
    p->thread = thread_create(p->name, run, p);
    if (!p->thread) {
        call_off(p);
        count_down();
        return SYS_ERR_NO_MEMORY;
    }

    uint32_t flags = irq_save();
    int stopped = 0;                            /* then p should stop, too, and say so in p->error */
    while (p->state == PROCESS_LOADING) {
        if (stopped)
            thread_wait(&p->waiters);
        else if (thread_wait_or_stop(&p->waiters, THREAD_NO_LIMIT) == WAIT_STOPPED)
            stopped = 1, thread_ask_stop(p->thread);
    }
    irq_restore(flags);
    const int error = p->error;
    if (error != 0) {
        object_put(&p->object);
        return error;
    }
    *out = p;
    return 0;
}

/* ---------- the time in between ---------- */

struct process *process_current(void)
{
    return thread_current()->process;
}

uint32_t process_count(void)
{
    return count;
}

int process_wait(struct process *p, uint32_t milliseconds)
{
    const uint32_t ticks = timer_ticks_for(milliseconds), begin = timer_ticks();
    int result = SYS_ENDED_NOT_YET;
    uint32_t flags = irq_save();
    while (p->state != PROCESS_ENDED && result != SYS_ERR_STOPPED) {
        const uint32_t gone = timer_ticks() - begin;
        uint32_t limit = THREAD_NO_LIMIT;
        if (milliseconds != SYS_WAIT_FOREVER) {
            if (gone >= ticks)
                break;
            limit = ticks - gone;
        }
        if (thread_wait_or_stop(&p->waiters, limit) == WAIT_STOPPED)
            result = SYS_ERR_STOPPED;
    }
    if (p->state == PROCESS_ENDED)
        result = p->ended;
    irq_restore(flags);
    return result;
}

void process_ask_stop(struct process *p)
{
    thread_ask_stop(p->thread);
}

void process_stop(struct process *p)
{
    process_ask_stop(p);
    uint32_t flags = irq_save();
    while (p->state != PROCESS_ENDED)
        thread_wait(&p->waiters);
    irq_restore(flags);
}
