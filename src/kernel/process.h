#ifndef QWERTY_KERNEL_PROCESS_H
#define QWERTY_KERNEL_PROCESS_H

#include "arch/x86/cpu.h"
#include "kernel/handles.h"
#include "kernel/space.h"
#include "kernel/thread.h"
#include "qwerty/abi.h"

#include <stdint.h>

/* Programs that run in ring 3. Each has a thread, an address space and a table of handles of its
 * own. docs/architecture/processes.md describes them.
 *
 * A process is an object (kernel/handles.h), so a program can have a handle for one that it
 * started. While it runs it also holds itself: whoever started it may put it back at any time, and
 * it runs on. */

#define PROCESS_MAX    64
#define PROCESS_BUFFER 16384u

/* What an exception in a program was about. */
struct process_fault {
    uint32_t vector, error;                     /* what the CPU reported */
    uint32_t address;                           /* of a page fault (CR2) */
    uint32_t eip;
};

/* Where a program begins. */
struct process_entry {
    uintptr_t eip, esp;
};

/* Puts a program into its address space, which is empty, with space_map() and copy_out(). It runs
 * in the program's own thread. Returns 0, or a SYS_ERR_ code. */
typedef int (*process_load_fn)(void *arg, struct process_entry *entry);

struct process {
    struct object object;                       /* of process_type */
    char name[THREAD_NAME_MAX];
    struct space space;
    struct handle_table handles;
    uint8_t *buffer;                            /* PROCESS_BUFFER bytes for the system calls */
    /* The rest belongs to process.c. */
    struct thread *thread;                      /* set by process_start, before anybody needs it */
    process_load_fn load;
    void *load_arg;
    enum { PROCESS_LOADING, PROCESS_RUNNING, PROCESS_ENDED } state;
    struct wait_queue waiters;                  /* for a change of state */
    int error;                                  /* of load */
    /* Once it has ended. */
    enum sys_ended ended;
    int32_t status;
    struct process_fault fault;                 /* after SYS_ENDED_FAULT */
    struct process *next_orphan;
};

extern const struct object_type process_type;

/* What a program writes to through a handle: the Terminal and the serial port. It is always there.
 * Nobody can read from it yet. */
extern struct object process_console;

/* Call it once, before the first program. */
void process_init(void);

/* Starts a program and waits until it is loaded. It gets io[0] to io[2] as its handles 0 to 2; one
 * that is NULL stays closed. Returns 0, and in *out the process, which the caller holds. Otherwise
 * returns a SYS_ERR_ code, and everything is as before. SYS_ERR_STOPPED is for a caller that
 * somebody asked to stop. Not in `main`, and not with a lock held. */
int process_start(const char *name, process_load_fn load, void *arg, struct object *const io[3],
                  struct process **out);

/* Waits until p has ended, but not longer than so many milliseconds, unless they are
 * SYS_WAIT_FOREVER. Returns how it ended, and p->status and p->fault are final then, or
 * SYS_ENDED_NOT_YET. Returns SYS_ERR_STOPPED if somebody asked the calling thread to stop, and p
 * runs on. */
int process_wait(struct process *p, uint32_t milliseconds);

/* Ask p to stop. It ends before its next instruction in ring 3, with SYS_ENDED_STOPPED, unless it
 * ends in another way before. The second one waits for that, even if the calling thread should
 * stop, too: at most for the system call that p is in, and for p's next turn. Not for the calling
 * thread's own process. */
void process_ask_stop(struct process *p);
void process_stop(struct process *p);

/* The process that the calling thread belongs to, or NULL. */
struct process *process_current(void);
/* Ends it. Nothing of the kernel's may be locked. */
__attribute__((noreturn)) void process_exit(int32_t status);
/* For the exception handler, with interrupts off: the program made a mistake, and ends. */
__attribute__((noreturn)) void process_fault(const struct regs *r);
/* Before each return to ring 3, with interrupts off, so that nobody can ask for a stop after the
 * look: ends the process if somebody has. */
void process_end_if_stopped(void);

/* For `main`: gives back the memory of the processes that ended while nobody held them. */
void process_reap(void);
/* How many there are, with those that have ended and are still held. */
uint32_t process_count(void);

/* In kernel/user_test.c, for the shell. Not in `main`. */

/* The usertest command: prints what it did and "usertest: passed", or what failed. */
void process_test(void);
/* usertest n: so many programs, at most PROCESS_MAX, compute for some seconds. Ctrl+C ends both. */
void process_busy_test(uint32_t programs);
/* crash program: the kernel reads a program's memory without kernel/usercopy.h. That is a panic if
 * the CPU has SMAP. */
void process_touch_test(void);

#endif
