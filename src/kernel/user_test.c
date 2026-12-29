#include "arch/x86/idt.h"
#include "drivers/timer.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "kernel/pmm.h"
#include "kernel/process.h"
#include "kernel/thread.h"
#include "kernel/usercopy.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* The test behind the shell's usertest command. The programs are in user_programs.asm: most of
 * them make one mistake each, which must end them and nothing else. After all of them everything
 * that they had must be back. */

/* The same as in user_programs.asm. */
#define CODE        0x00400000u
#define DATA        0x00500000u
#define STACK_PAGES 2u

struct user_program {
    const char *what;                           /* it does */
    uint32_t entry;
    int32_t vector;                             /* the exception that must end it, or -1 */
    uint32_t address;                           /* of a page fault */
    uint32_t wrong;                             /* the instruction that is the mistake */
};
extern const struct user_program user_program_table[], user_program_table_end[];
extern const char user_programs[], user_programs_end[];
/* The entries of those that need something from the test. */
extern const uint32_t user_program_wait, user_program_child, user_program_busy, user_program_alone,
    user_program_endless;

#define PATIENCE 40000u                         /* milliseconds until a program counts as stuck */

static char failure[160];                       /* the first one, or empty */
static int stopped;                             /* Ctrl+C: then failures mean nothing */

/* Writes down what failed first. */
#define FAIL(...)                                                                          \
    do {                                                                                   \
        if (!failure[0])                                                                   \
            ksnprintf(failure, sizeof(failure), __VA_ARGS__);                              \
    } while (0)

static void report(void)
{
    if (stopped)
        kprintf("usertest: stopped\n");
    else if (failure[0])
        kprintf("usertest: FAILED: %s\n", failure);
    else
        kprintf("usertest: passed\n");
}

/* ---------- starting them ---------- */

struct start {
    uint32_t entry;
    uint32_t argument;
    uint32_t pages;                             /* to ask for in addition */
    int error;                                  /* to return after all is mapped */
};

static int load(void *arg, struct process_entry *entry)
{
    const struct start *s = arg;
    const uint32_t size = (uint32_t)(user_programs_end - user_programs);
    const uint32_t pages = (size + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE;
    if (space_map(CODE, pages, VMM_WRITE) != 0 || space_map(DATA, 1, VMM_WRITE) != 0 ||
        space_map(SPACE_END - STACK_PAGES * VMM_PAGE_SIZE, STACK_PAGES, VMM_WRITE) != 0 ||
        space_map(DATA + VMM_PAGE_SIZE, s->pages, VMM_WRITE) != 0)
        return SYS_ERR_NO_MEMORY;
    if (copy_out(CODE, user_programs, size) != 0 ||
        copy_out(DATA, &s->argument, sizeof(s->argument)) != 0 ||
        space_protect(CODE, pages, 0) != 0)
        return SYS_ERR_BAD_POINTER;
    entry->eip = s->entry;
    entry->esp = SPACE_END;
    return s->error;
}

/* The process, held, or NULL if it could not be started. handle_0 can be NULL. */
static struct process *start(uint32_t entry, uint32_t argument, struct object *handle_0)
{
    struct start s = { .entry = entry, .argument = argument };
    struct object *const io[3] = { handle_0, &process_console, &process_console };
    struct process *p;
    const int r = process_start("usertest", load, &s, io, &p);
    if (r == 0)
        return p;
    if (r == SYS_ERR_STOPPED)
        stopped = 1;
    FAIL("a program could not be started (error %d)", r);
    return NULL;
}

/* As process_wait, but nothing that has to end is still there after Ctrl+C. */
static int wait_for(struct process *p)
{
    const int ended = process_wait(p, PATIENCE);
    if (ended != SYS_ERR_STOPPED)
        return ended;
    stopped = 1;
    process_stop(p);
    return SYS_ENDED_STOPPED;
}

/* Waits for a program that has to end by itself, and puts it back. */
static void finish(struct process *p, int32_t status, const char *what)
{
    if (!p)
        return;
    const int ended = wait_for(p);
    if (ended == SYS_ENDED_NOT_YET)
        FAIL("the program that should %s does not end", what);
    else if (ended == SYS_ENDED_FAULT)
        FAIL("the program that should %s ended with exception %u at %x, address %x", what,
             p->fault.vector, p->fault.eip, p->fault.address);
    else if (ended != SYS_ENDED_EXIT)
        FAIL("the program that should %s was stopped", what);
    else if (p->status != status)
        FAIL("the program that should %s says %d and not %d", what, p->status, status);
    object_put(&p->object);
}

/* ---------- one at a time ---------- */

static void run_program(const struct user_program *u)
{
    struct process *p = start(u->entry, 0, NULL);
    if (!p || u->vector < 0) {
        finish(p, 0, u->what);
        return;
    }
    const int ended = wait_for(p);
    const struct process_fault *f = &p->fault;
    if (ended != SYS_ENDED_FAULT)
        FAIL("the program that tried to %s went on (%d, status %d)", u->what, ended, p->status);
    else if (f->vector != (uint32_t)u->vector || p->status != u->vector)
        FAIL("the program that tried to %s got exception %u and not %d", u->what, f->vector,
             u->vector);
    else if (f->eip != u->wrong)
        FAIL("the program that tried to %s was ended at %x and not at %x", u->what, f->eip,
             u->wrong);
    else if (f->vector == VECTOR_PAGE_FAULT && f->address != u->address)
        FAIL("the program that tried to %s got a page fault at %x and not at %x", u->what,
             f->address, u->address);
    object_put(&p->object);
}

/* ---------- several ---------- */

/* A program that makes no calls must not keep this thread from its turns. */
static void run_beside(void)
{
    struct process *p = start(user_program_busy, 200, NULL);
    uint32_t turns = 0;
    while (p && turns < 1000 && process_wait(p, 10) == SYS_ENDED_NOT_YET)
        turns++;
    if (p && turns < 3)
        FAIL("nothing else ran beside a program that computes");
    finish(p, 0, "compute");
}

static void wait_for_another(void)
{
    struct process *child = start(user_program_child, 200, NULL);
    if (!child)
        return;
    struct process *p = start(user_program_wait, 0, &child->object);
    object_put(&child->object);                 /* its other hold is the handle, until the wait */
    finish(p, 0, "wait for another program");
}

#define TOGETHER 8u

static void run_together(void)
{
    struct process *p[TOGETHER];
    for (uint32_t i = 0; i < TOGETHER; i++)
        p[i] = start(user_program_alone, 0x01010101u * (i + 1), NULL);
    for (uint32_t i = 0; i < TOGETHER; i++)
        finish(p[i], 0, "keep its memory for itself");
}

/* ---------- stopping them ---------- */

static void stop(struct process *p, const char *what)
{
    if (!p)
        return;
    const uint32_t begin = timer_ticks();
    process_stop(p);
    if (p->ended != SYS_ENDED_STOPPED)
        FAIL("a program that should %s was stopped, but ended with %d", what, p->ended);
    if (timer_ticks() - begin > TIMER_HZ)
        FAIL("a program that should %s took %u ticks to stop", what, timer_ticks() - begin);
    object_put(&p->object);
}

#define LONG 60000u                             /* milliseconds */

static void stop_some(void)
{
    stop(start(user_program_endless, 0, NULL), "go on for ever");
    stop(start(user_program_busy, LONG, NULL), "compute");
    struct process *child = start(user_program_child, LONG, NULL);
    if (!child)
        return;
    stop(start(user_program_wait, 0, &child->object), "wait for another program");
    if (process_wait(child, 0) != SYS_ENDED_NOT_YET)
        FAIL("a program ended with the one that waited for it");
    stop(child, "sleep");

    struct process *p = start(user_program_child, 0, NULL);
    if (!p)
        return;
    wait_for(p);
    process_stop(p);                            /* too late, which is no mistake */
    finish(p, 7, "sleep");
}

/* Whoever starts a program, or waits for one, can be asked to stop as well. */
static void stop_in_a_wait(void)
{
    const struct start s = { .entry = user_program_child, .argument = LONG };
    struct object *const io[3] = { NULL, NULL, NULL };
    struct process *p = start(user_program_child, LONG, NULL), *other;
    if (!p)
        return;
    thread_ask_stop(thread_current());
    const int waited = process_wait(p, LONG);
    const int started = process_start("usertest", load, (void *)(uintptr_t)&s, io, &other);
    thread_forget_stop();
    if (waited != SYS_ERR_STOPPED)
        FAIL("a wait that should stop returned %d", waited);
    if (started != SYS_ERR_STOPPED)
        FAIL("a start that should stop returned %d", started);
    if (started == 0)
        stop(other, "sleep");
    stop(p, "sleep");
}

/* ---------- starts that fail ---------- */

static void expect_error(const struct start *s, int error, const char *what)
{
    struct object *const io[3] = { NULL, &process_console, NULL };
    struct process *p;
    const int r = process_start("usertest", load, (void *)(uintptr_t)s, io, &p);
    if (r == 0) {
        FAIL("a program was started %s", what);
        object_put(&p->object);
    } else if (r != error) {
        FAIL("a program that was started %s got the error %d and not %d", what, r, error);
    }
}

static void fail_to_start(void)
{
    const struct start refused = { .entry = CODE, .error = SYS_ERR_NOT_PROGRAM };
    const struct start greedy = { .entry = CODE, .pages = pmm_free_frames() };
    expect_error(&refused, SYS_ERR_NOT_PROGRAM, "though it could not be loaded");
    expect_error(&greedy, SYS_ERR_NO_MEMORY, "though it wants all of the memory");
    /* The process, its buffer and its thread are blocks of the heap. */
    for (int blocks = 0; blocks < 3; blocks++) {
        heap_fail_after(blocks);
        expect_error(&refused, SYS_ERR_NO_MEMORY, "though the heap was full");
    }
    heap_fail_after(-1);
}

/* One program takes all that it can get. The kernel must still have some, and no other program may
 * start. Only with little memory, because all of it is cleared. */
static void take_all_memory(void)
{
    const struct start small = { .entry = CODE };
    struct object *const io[3] = { NULL, NULL, NULL };
    struct start s = { .entry = user_program_child, .argument = LONG };
    struct process *p = NULL;
    const uint32_t kept = pmm_free_frames() - pmm_free_program_frames();
    if (pmm_free_frames() > 4096)
        return;
    int r = SYS_ERR_NO_MEMORY;
    for (s.pages = pmm_free_program_frames(); r == SYS_ERR_NO_MEMORY && s.pages > 0; s.pages--)
        r = process_start("usertest", load, &s, io, &p);
    if (r != 0) {
        FAIL("no program gets most of the memory (error %d)", r);
        return;
    }
    /* What the kernel has for the process itself can come from its part. */
    if (pmm_free_frames() + 16 < kept || pmm_free_program_frames() > 1)
        FAIL("a program left %u page frames, of which %u are for programs", pmm_free_frames(),
             pmm_free_program_frames());
    expect_error(&small, SYS_ERR_NO_MEMORY, "though another has all of the memory");
    void *block = kmalloc(kept * PMM_FRAME_SIZE / 2);
    if (!block)
        FAIL("the kernel has no memory beside a program that took all");
    kfree(block);
    stop(p, "sleep");
}

/* As many as there can be, and one more. With little memory that ends the row earlier. */
static void start_too_many(void)
{
    static struct process *p[PROCESS_MAX + 1];
    struct object *const io[3] = { NULL, NULL, NULL };
    const struct start s = { .entry = user_program_child, .argument = 300 };
    const uint32_t before = process_count();
    uint32_t made = 0;
    int r = 0;
    while (made <= PROCESS_MAX &&
           (r = process_start("usertest", load, (void *)(uintptr_t)&s, io, &p[made])) == 0)
        made++;
    if (r != SYS_ERR_NO_MEMORY && (r != SYS_ERR_TOO_MANY || before + made != PROCESS_MAX))
        FAIL("%u programs could be started, and then the error was %d", before + made, r);
    while (made > 0)
        finish(p[--made], 7, "sleep");
}

/* ---------- all of it ---------- */

/* Nobody waits for this one, so `main` has to clean up. */
static void leave_alone(void)
{
    const uint32_t before = process_count(), begin = timer_ticks();
    struct process *p = start(user_program_child, 50, NULL);
    if (!p)
        return;
    object_put(&p->object);
    if (process_count() == before)
        FAIL("a program was gone when nobody held it, though it still ran");
    while (process_count() != before && timer_ticks() - begin < 5 * TIMER_HZ)
        timer_sleep_ms(10);
    if (process_count() != before)
        FAIL("a program that nobody waited for is still there");
}

static void run_all(void)
{
    uint32_t count = 0;
    for (const struct user_program *u = user_program_table; u < user_program_table_end; u++) {
        run_program(u);
        count++;
    }
    run_beside();
    wait_for_another();
    run_together();
    stop_some();
    stop_in_a_wait();
    fail_to_start();
    take_all_memory();
    start_too_many();
    if (!failure[0])
        kprintf("usertest: %u programs ended as they had to\n", count);
}

void process_test(void)
{
    struct heap_stats before, after;
    failure[0] = '\0';
    stopped = 0;
    finish(start(user_program_child, 0, NULL), 7, "sleep");     /* so that the heap has its size */
    heap_trim();
    const uint32_t frames = pmm_free_frames(), holds = process_console.holds;
    const uint32_t processes = process_count();
    heap_get_stats(&before);

    run_all();

    heap_trim();
    heap_get_stats(&after);
    if (after.own_blocks != before.own_blocks || after.own_bytes != before.own_bytes)
        FAIL("%d bytes in %d blocks of the heap are missing", after.own_bytes - before.own_bytes,
             after.own_blocks - before.own_blocks);
    if (after.others == before.others && pmm_free_frames() != frames)
        FAIL("%d page frames are missing", (int)(frames - pmm_free_frames()));
    if (process_console.holds != holds || process_count() != processes)
        FAIL("a handle or a process is still there");
    leave_alone();

    report();
}

/* ---------- other commands ---------- */

#define BUSY_SECONDS 20u

void process_busy_test(uint32_t programs)
{
    struct process *p[PROCESS_MAX] = { NULL };
    failure[0] = '\0';
    stopped = 0;
    kprintf("usertest: %u programs compute for %u seconds\n", programs, BUSY_SECONDS);
    for (uint32_t i = 0; i < programs; i++)
        p[i] = start(user_program_busy, BUSY_SECONDS * 1000, NULL);
    for (uint32_t i = 0; i < programs; i++) {
        if (thread_stopped())                   /* all of them, or each would wait for its turn */
            for (uint32_t j = i; j < programs; j++)
                if (p[j])
                    process_ask_stop(p[j]);
        finish(p[i], 0, "compute");
    }
    report();
}

static int load_and_touch(void *arg, struct process_entry *entry)
{
    (void)arg;
    (void)entry;
    if (space_map(DATA, 1, VMM_WRITE) == 0)
        (void)*(const volatile uint32_t *)DATA;
    return SYS_ERR_NOT_PROGRAM;                 /* there is none */
}

void process_touch_test(void)
{
    struct object *const io[3] = { NULL, NULL, NULL };
    struct process *p;
    process_start("touched", load_and_touch, NULL, io, &p);
    kprintf("Read a program's memory, and nobody noticed: this CPU has no SMAP.\n");
}
