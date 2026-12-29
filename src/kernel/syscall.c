#include "kernel/syscall.h"
#include "drivers/timer.h"
#include "kernel/console.h"
#include "kernel/process.h"
#include "kernel/thread.h"
#include "kernel/usercopy.h"
#include "qwerty/abi.h"

#include <stddef.h>
#include <stdint.h>

/* The system calls. What a program passes can be anything, and its memory can change at any time:
 * copy an argument once, check the copy, and use nothing else. An address goes to kernel/usercopy.h
 * and nowhere else.
 *
 * When somebody asks the program to stop, a call that waits for something that may never come, or
 * that has much to do, returns SYS_ERR_STOPPED early. The program never sees it: isr_handler ends
 * it instead. */

static uint32_t min(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

static int32_t sys_exit(struct process *p, const struct regs *r)
{
    (void)p;
    process_exit((int32_t)r->ebx);
}

/* Prints len bytes. Returns how many before an address that the program cannot use, or the error if
 * that is the first one. Somebody who asks for a stop does not have to wait for all of them. */
static int32_t print(struct process *p, uintptr_t from, uint32_t len)
{
    uint32_t done = 0;
    while (done < len && !thread_stopped()) {
        const uint32_t n = min(len - done, PROCESS_BUFFER);
        if (copy_in(p->buffer, from + done, n) != 0)
            return done ? (int32_t)done : SYS_ERR_BAD_POINTER;
        console_write_bytes((const char *)p->buffer, n);
        done += n;
    }
    return (int32_t)done;
}

static int32_t sys_write(struct process *p, const struct regs *r)
{
    struct object *o = handle_get(&p->handles, (int)r->ebx, process_console.type);
    if (!o)
        return SYS_ERR_BAD_HANDLE;
    /* The result has to fit. No program has that much memory in one piece anyway. */
    const int32_t written = print(p, r->ecx, min(r->edx, INT32_MAX));
    object_put(o);
    return written;
}

static int32_t sys_sleep(struct process *p, const struct regs *r)
{
    (void)p;
    const uint32_t ticks = timer_ticks_for(r->ebx);
    if (ticks == 0)
        return 0;
    uint32_t flags = irq_save();
    const enum wait_end end = thread_wait_or_stop(NULL, ticks);
    irq_restore(flags);
    return end == WAIT_STOPPED ? SYS_ERR_STOPPED : 0;
}

static int32_t sys_time(struct process *p, const struct regs *r)
{
    (void)p;
    const uint64_t milliseconds = (uint64_t)timer_ticks() * (1000 / TIMER_HZ);
    return copy_out(r->ebx, &milliseconds, sizeof(milliseconds)) == 0 ? 0 : SYS_ERR_BAD_POINTER;
}

static int32_t sys_wait(struct process *p, const struct regs *r)
{
    const int handle = (int)r->ebx;
    const uintptr_t status = r->ecx;
    struct process *other = (struct process *)handle_get(&p->handles, handle, &process_type);
    if (!other)
        return SYS_ERR_BAD_HANDLE;
    int32_t result = process_wait(other, r->edx);
    if (result != SYS_ENDED_NOT_YET && result != SYS_ERR_STOPPED) {
        const int32_t its = other->status;
        if (status && copy_out(status, &its, sizeof(its)) != 0)
            result = SYS_ERR_BAD_POINTER;       /* the handle stays, to ask again */
        else
            handle_close(&p->handles, handle);
    }
    object_put(&other->object);
    return result;
}

typedef int32_t (*call_fn)(struct process *p, const struct regs *r);

static const call_fn calls[] = {
    [SYS_EXIT] = sys_exit,
    [SYS_WRITE] = sys_write,
    [SYS_SLEEP] = sys_sleep,
    [SYS_TIME] = sys_time,
    [SYS_WAIT] = sys_wait,
};

int32_t system_call(const struct regs *r)
{
    const uint32_t number = r->eax;
    if (number >= sizeof(calls) / sizeof(calls[0]) || !calls[number])
        return SYS_ERR_BAD_CALL;
    return calls[number](process_current(), r);
}
