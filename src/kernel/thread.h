#ifndef QWERTY_KERNEL_THREAD_H
#define QWERTY_KERNEL_THREAD_H

#include <stdint.h>

/* Kernel threads and the scheduler. All threads share the kernel's address space, and each has a
 * stack of its own. One CPU runs one of them at a time: in turn, for at most a tick of the timer
 * while others are ready.
 *
 * docs/architecture/threads.md says which thread owns what, and which lock protects what the
 * threads share. Most code needs kernel/mutex.h and not the wait queues here. */

struct mutex;
struct process;
struct space;
struct thread;

/* Threads that wait for the same thing, the first one first. All zeros is an empty queue. */
struct wait_queue {
    struct thread *first, *last;
};

enum thread_state {
    THREAD_READY,                               /* could run, and waits for its turn */
    THREAD_RUNNING,
    THREAD_WAITING,                             /* in a wait queue, or until a tick, or both */
    THREAD_EXITED,                              /* only thread_join is left to do */
};

/* What ended a wait. */
enum wait_end {
    WAIT_WOKEN = 0,
    WAIT_TIME_OVER = -1,
    WAIT_STOPPED = -2,                          /* thread_ask_stop */
};

#define THREAD_NAME_MAX 16

/* The fields belong to thread.c, held to mutex.c, and those with heap in their name to heap.c. */
struct thread {
    char name[THREAD_NAME_MAX];
    enum thread_state state;
    uintptr_t context;                          /* while it does not run: see context.h */
    uintptr_t stack, stack_end;
    void (*entry)(void *arg);
    void *arg;
    struct wait_queue *queue;                   /* where it waits; NULL: nowhere */
    struct thread *next;                        /* in that queue */
    int timed;                                  /* it waits until tick wake_at at the latest */
    uint32_t wake_at;
    int stoppable;                              /* thread_ask_stop ends this wait */
    enum wait_end wait_end;                     /* of the last one */
    int stop;                                   /* thread_ask_stop was here */
    struct mutex *held;                         /* the one that it locked last */
    struct space *space;                        /* a program's, or NULL */
    struct process *process;                    /* the program that it runs: kernel/process.c */
    /* Blocks and bytes that it took from the heap, less those that it gave back, and how often it
     * did either. Whoever joins it takes them over. */
    int32_t heap_blocks, heap_bytes;
    uint32_t heap_changes;
    struct wait_queue joiners;
    struct thread *all_next;
};

/* The code that runs before this is the thread "main", and stays it. Call it after heap_init and
 * before interrupts are on. Panics without memory. */
void thread_init(void);

/* Starts a thread that runs entry(arg) and ends when that returns. The name is copied, and cut
 * after 15 characters. Returns NULL without memory. One other thread must join it, once. */
struct thread *thread_create(const char *name, void (*entry)(void *arg), void *arg);
/* Waits until t has ended, and gives back its memory; t is gone then. The caller must not hold a
 * mutex, because t could need it to end. */
void thread_join(struct thread *t);
/* Ends the calling thread. */
__attribute__((noreturn)) void thread_exit(void);

/* From now on the calling thread runs in the address space of a program (kernel/space.h), or with
 * NULL in none, as at the start: then a program's addresses fault. It must be in none when it
 * ends. */
void thread_use_space(struct space *s);
struct space *thread_space(void);

struct thread *thread_current(void);
/* Is the calling thread "main"? */
int thread_is_main(void);

/* Lets the other threads that are ready run first. */
void thread_yield(void);
/* Waits for a number of ticks, less than 2^31. The first one can come at once. */
void thread_sleep(uint32_t ticks);

/* Waiting for something that another thread or an interrupt handler does:
 *
 *     uint32_t flags = irq_save();
 *     while (!there)
 *         thread_wait(&queue);
 *     irq_restore(flags);
 *
 * and on the other side, after there = 1, thread_wake_all(&queue). Between the look and the wait
 * interrupts must be off, or the wake-up could come in between and be lost: thread_wait panics if
 * they are on. While the thread waits, the others run with interrupts on. */
void thread_wait(struct wait_queue *q);
/* The same for at most that many ticks, less than 2^31. Returns WAIT_WOKEN or WAIT_TIME_OVER. */
enum wait_end thread_wait_ticks(struct wait_queue *q, uint32_t ticks);

/* Nobody ends a thread from outside, because it could hold a lock. thread_ask_stop asks it to stop
 * what it does: a program ends before its next instruction in ring 3 (kernel/process.c), and code
 * in the kernel has to look at thread_stopped() between two steps. For any thread or interrupt
 * handler, but nobody may have joined t. */
void thread_ask_stop(struct thread *t);
/* Was the calling thread asked? That stays so until it says that it goes on. */
int  thread_stopped(void);
void thread_forget_stop(void);
/* As thread_wait_ticks, for something that may never come: thread_ask_stop ends the wait, and there
 * is none if the thread was asked before. Then it returns WAIT_STOPPED. With THREAD_NO_LIMIT there
 * is no other limit, and q can be NULL to wait for the time only. */
#define THREAD_NO_LIMIT 0xFFFFFFFFu
enum wait_end thread_wait_or_stop(struct wait_queue *q, uint32_t ticks);

/* Make threads that wait in q ready, from any thread or interrupt handler. A handler that woke one
 * also ends the turn of the thread that it interrupted. thread_wake_one takes the one that waits
 * longest, and returns it, or NULL. */
struct thread *thread_wake_one(struct wait_queue *q);
void thread_wake_all(struct wait_queue *q);

/* For the timer's interrupt handler, once per tick, after it has counted the tick. */
void thread_tick(void);
/* For isr_handler, around each interrupt. The second one can switch to another thread, so the
 * interrupt must be acknowledged before it. */
void thread_enter_interrupt(void);
void thread_leave_interrupt(void);
int  thread_in_interrupt(void);

/* Is addr in the guard page or pages below the current thread's stack? */
int thread_stack_overflowed(uintptr_t addr);

/* For the shell: copies what there is to know about thread number index, 0 the oldest. Returns
 * 0, or -1 if there are not that many. */
struct thread_info {
    char name[THREAD_NAME_MAX];
    const char *state;                          /* "ready", "running", "waiting" ... */
    uint32_t stack_used, stack_size;            /* in bytes; used is the most it ever was */
};
int thread_get_info(unsigned index, struct thread_info *out);

/* The test behind the shell's threadtest command (kernel/thread_stress.c). Prints what it did and
 * "threadtest: passed", or what failed. Returns 0 if it passed. Not in `main`, which it needs to
 * answer requests. */
int thread_stress_test(uint32_t rounds);

#endif
