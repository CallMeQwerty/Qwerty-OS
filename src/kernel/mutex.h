#ifndef QWERTY_KERNEL_MUTEX_H
#define QWERTY_KERNEL_MUTEX_H

#include "kernel/thread.h"

/* A lock that one thread holds at a time; the others wait, in the order they came. While a
 * thread holds it, it may be interrupted, take its turns and wait. Interrupt handlers must not
 * use one.
 *
 * Deadlocks are kept out by order: a thread that holds a mutex may only lock those further down
 * in this list. mutex_lock checks that each time, also when nobody else wants the mutex, so a
 * mistake panics the first time the code runs and not only when two threads meet. */
enum mutex_order {
    MUTEX_TEST,                                 /* threadtest's own */
    MUTEX_VFS,                                  /* the file systems (fs/vfs.c) */
    MUTEX_DISKS,                                /* all disks (drivers/block.c) */
    MUTEX_HEAP,
    MUTEX_PAGING,                               /* the page tables (kernel/vmm.c) */
    MUTEX_FRAMES,                               /* the page frame allocator (kernel/pmm.c) */
    MUTEX_OUTPUT,                               /* one kprintf at a time (kernel/console.c) */
    MUTEX_GRID,                                 /* the console's lines (kernel/console.c) */
};

struct mutex {
    const char *name;                           /* for panics */
    enum mutex_order order;
    struct thread *owner;                       /* NULL: free */
    struct wait_queue waiters;
    struct mutex *outer;                        /* what the owner locked before this one */
};

/* For struct mutex m = MUTEX("name", MUTEX_...). */
#define MUTEX(mutex_name, mutex_order) { .name = (mutex_name), .order = (mutex_order) }

/* mutex_unlock hands a mutex that somebody waits for to the first of them, so a thread that locks
 * it over and over cannot keep the others out. Unlock in the reverse order of locking.
 *
 * Once the kernel panics, neither does anything: only the panic runs then, and it must get
 * through whatever is locked. */
void mutex_lock(struct mutex *m);
void mutex_unlock(struct mutex *m);

/* For tests: while it is on, every mutex_unlock also ends the thread's turn. Code that takes one
 * lock after the other then has other threads in the middle of it each time, and not only when a
 * tick happens to fall there, so a missing lock around it shows at once. */
void mutex_yield_always(int on);

static inline struct mutex *mutex_locked(struct mutex *m)
{
    mutex_lock(m);
    return m;
}

static inline void mutex_leave(struct mutex **m)
{
    mutex_unlock(*m);
}

/* Holds a mutex until the block that this stands in is left, by return as well. */
#define MUTEX_HOLD(m)                                                                      \
    __attribute__((cleanup(mutex_leave), unused)) struct mutex *mutex_held = mutex_locked(m)

#endif
