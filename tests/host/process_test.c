/* The start and the end of programs, src/kernel/process.c, and their system calls, syscall.c, on
 * the machine of thread_test.c. The programs are functions of this file: user_enter() calls one,
 * and call() and fault() do what the CPU and isr_handler do for a program. */
#include "thread_test.h"
#include "arch/x86/cpu.h"
#include "arch/x86/idt.h"
#include "arch/x86/tss.h"
#include "arch/x86/user.h"
#include "kernel/pmm.h"
#include "kernel/process.h"
#include "kernel/space.h"
#include "kernel/syscall.h"
#include "kernel/thread.h"
#include "kernel/usercopy.h"
#include "kernel/vmm.h"

#include <stdlib.h>
#include <string.h>

#define FRAMES 200u                             /* enough RAM */
#define ROUNDS 12
#define DATA   0x00500000u                      /* a page of each program */

/* ---------- ring 3 ---------- */

uint8_t user_smap;
uintptr_t interrupt_stack;
static uint32_t cr2;

uint32_t read_cr2(void)
{
    return cr2;
}

static void check_program(void)
{
    CHECK(irq_enabled(), "a program runs with interrupts off");
    CHECK(process_current() && thread_space() == &process_current()->space,
          "a program runs in another's address space");
    /* The next interrupt would put its frame there. */
    CHECK(interrupt_stack == thread_current()->stack_end, "a program has another thread's stack");
}

void user_enter(uintptr_t eip, uintptr_t esp)
{
    irq_enable();
    CHECK(esp == SPACE_END, "a program begins with the stack pointer %lx", (unsigned long)esp);
    check_program();
    ((void (*)(void))eip)();
    CHECK(0, "a program returned");
    abort();
}

/* What isr_handler does before it goes back to the program. */
static void go_back(void)
{
    irq_disable();
    process_end_if_stopped();
    irq_enable();
}

static int32_t call(uint32_t number, uint32_t ebx, uint32_t ecx, uint32_t edx)
{
    const struct regs r = {
        .int_no = VECTOR_SYSTEM_CALL, .cs = 3, .eax = number, .ebx = ebx, .ecx = ecx, .edx = edx,
    };
    check_program();
    irq_disable();
    irq_enable();
    const int32_t result = system_call(&r);
    go_back();
    check_program();
    CHECK(result != SYS_ERR_STOPPED, "a program sees that it has to stop");
    return result;
}

static __attribute__((noreturn)) void fault(uint32_t vector, uint32_t address)
{
    const struct regs r = { .int_no = vector, .err_code = 6, .cs = 3, .eip = 0x1234 };
    check_program();
    irq_disable();
    cr2 = address;
    process_fault(&r);
}

/* ---------- programs ---------- */

static uint32_t data(uint32_t i)
{
    uint32_t word;
    CHECK(copy_in(&word, DATA + i * 4, 4) == 0, "a program's memory is gone");
    return word;
}

static void leave(void)
{
    call(SYS_EXIT, data(0), 0, 0);
    CHECK(0, "a program is there after its end");
}

static void sleep_and_leave(void)
{
    CHECK(call(SYS_SLEEP, rnd(40), 0, 0) == 0, "no sleep");
    leave();
}

/* Until somebody stops it. */
static void compute(void)
{
    for (;;)
        go_back();                              /* from an interrupt */
}

static void sleep_long(void)
{
    call(SYS_SLEEP, 1u << 30, 0, 0);
    CHECK(0, "a program slept for twelve days");
}

static void make_mistake(void)
{
    fault(VECTOR_PAGE_FAULT, data(0));
}

/* Its handle 0 is a program that ends with data(0) + 1. */
static void wait_for_child(void)
{
    const uint32_t limit = rnd(2) ? rnd(30) : SYS_WAIT_FOREVER;
    int32_t ended;
    while ((ended = call(SYS_WAIT, 0, DATA + 4, limit)) == SYS_ENDED_NOT_YET) {
        CHECK(limit != SYS_WAIT_FOREVER, "a wait for ever ended");
        CHECK(data(1) == 0, "there is a status before the end");
    }
    CHECK(ended == SYS_ENDED_EXIT && data(1) == data(0) + 1, "ended %d, status %u", ended, data(1));
    CHECK(call(SYS_WAIT, 0, 0, 0) == SYS_ERR_BAD_HANDLE, "the handle is still open");
    leave();
}

/* ---------- those who start them ---------- */

struct plan {
    void (*program)(void);
    uint32_t number;
    int error;
};

static int load(void *arg, struct process_entry *entry)
{
    const struct plan *plan = arg;
    const uint32_t number = plan->number;
    if (space_map(DATA, 1, VMM_WRITE) != 0)
        return SYS_ERR_NO_MEMORY;
    CHECK(copy_out(DATA, &number, 4) == 0, "a new page cannot be written");
    *entry = (struct process_entry){ .eip = (uintptr_t)plan->program, .esp = SPACE_END };
    return plan->error;
}

static struct process *start(void (*program)(void), uint32_t number, struct object *handle_0)
{
    struct plan plan = { program, number, 0 };
    struct object *const io[3] = { handle_0, &process_console, NULL };
    struct process *p;
    const int r = process_start("program", load, &plan, io, &p);
    CHECK(r == 0, "a program did not start: %d", r);
    return p;
}

static void check_end(struct process *p, enum sys_ended how, int32_t status)
{
    const uint32_t limit = rnd(3) ? SYS_WAIT_FOREVER : rnd(50);
    enum sys_ended ended;
    while ((ended = (enum sys_ended)process_wait(p, limit)) == SYS_ENDED_NOT_YET)
        CHECK(limit != SYS_WAIT_FOREVER, "a wait for ever ended");
    CHECK(ended == how && p->status == status, "ended %d, status %d", ended, p->status);
}

static int working;

static void start_programs(void *arg)
{
    for (int i = 0; i < ROUNDS; i++) {
        const uint32_t number = (uint32_t)(intptr_t)arg * 1000 + (uint32_t)i * 2;
        struct process *p, *child;
        switch (rnd(4)) {
        case 0:
            p = start(rnd(2) ? leave : sleep_and_leave, number, NULL);
            if (rnd(2))
                check_end(p, SYS_ENDED_EXIT, (int32_t)number);
            break;
        case 1:
            p = start(make_mistake, number, NULL);
            check_end(p, SYS_ENDED_FAULT, VECTOR_PAGE_FAULT);
            CHECK(p->fault.address == number && p->fault.eip == 0x1234 && p->fault.error == 6,
                  "it is said to have failed at %x", p->fault.address);
            break;
        case 2:
            child = start(sleep_and_leave, number + 1, NULL);
            p = start(wait_for_child, number, &child->object);
            object_put(&child->object);
            if (rnd(2))
                check_end(p, SYS_ENDED_EXIT, (int32_t)number);
            break;
        default:                                /* a handle that its owner never uses */
            child = start(sleep_and_leave, number + 1, NULL);
            p = start(leave, number, &child->object);
            object_put(&child->object);
            break;
        }
        object_put(&p->object);
    }
    working--;
}

/* What Ctrl+C does with the shell's thread, at any time. */
static void stop_thread(void *arg)
{
    thread_sleep(rnd(4));
    for (int i = rnd(200); i > 0; i--)
        thread_yield();
    thread_ask_stop(arg);
}

static void stop_programs(void *arg)
{
    static void (*const programs[])(void) = { compute, sleep_long, wait_for_child };
    for (int i = 0; i < ROUNDS; i++) {
        struct plan plan = { programs[rnd(3)], 1, 0 };
        struct process *child = start(rnd(2) ? sleep_long : compute, 2, NULL), *p = NULL;
        struct object *const io[3] = { &child->object, &process_console, NULL };
        struct thread *t = thread_create("stop", stop_thread, thread_current());
        const int r = process_start("program", load, &plan, io, &p);
        CHECK(r == 0 ? p != NULL : r == SYS_ERR_STOPPED && !p, "a start that stops: %d", r);
        if (r == 0) {
            const int waited = process_wait(p, SYS_WAIT_FOREVER);
            CHECK(waited == (p->state == PROCESS_ENDED ? SYS_ENDED_STOPPED : SYS_ERR_STOPPED),
                  "a wait that stops: %d", waited);
            process_stop(p);
            CHECK(process_wait(p, 0) == SYS_ENDED_STOPPED && p->status == 0, "ended %d", p->ended);
            process_stop(p);                    /* once more is no mistake */
            object_put(&p->object);
        }
        thread_join(t);
        CHECK(thread_stopped(), "nobody asked");
        CHECK(process_wait(child, 0) == SYS_ENDED_NOT_YET, "a program stopped with another");
        process_stop(child);
        object_put(&child->object);
        thread_forget_stop();
        CHECK(!thread_stopped(), "still asked");
    }
    working--;
    (void)arg;
}

/* Most of them end when nobody holds them any more. */
static void start_and_forget(void *arg)
{
    (void)arg;
    for (int i = 0; i < ROUNDS; i++)
        object_put(&start(leave, 0, NULL)->object);
    working--;
}

/* Runs entry in so many threads. Then everything must be back, for which `main` has to do its part,
 * as in its loop in the kernel. */
static void run_starters(void (*entry)(void *arg), int threads)
{
    const int blocks = allocations, stacks_before = stacks;
    struct thread *t[WORKERS];
    make_ram(FRAMES);
    vmm_init();
    const uint32_t frames = pmm_free_frames();
    working = threads;
    for (int i = 0; i < threads; i++)
        t[i] = thread_create("starter", entry, (void *)(intptr_t)i);
    while (working || process_count()) {
        process_reap();
        thread_yield();
    }
    for (int i = 0; i < threads; i++)
        thread_join(t[i]);
    CHECK(allocations == blocks && stacks == stacks_before, "%d blocks and %d stacks are left",
          allocations - blocks, stacks - stacks_before);
    CHECK(pmm_free_frames() == frames, "%u page frames are missing", frames - pmm_free_frames());
    CHECK(process_console.holds == 1, "the console is held %u times", process_console.holds);
}

void test_programs(void)
{
    run_starters(start_programs, WORKERS);
}

void test_programs_stopped(void)
{
    run_starters(stop_programs, WORKERS);
}

void test_programs_left_alone(void)
{
    run_starters(start_and_forget, WORKERS);
}

/* A program that cannot be loaded, and then starts with no page frame at all, with one more each
 * time until there are enough. */
static void fail_to_start(void *arg)
{
    struct plan plan = { leave, 1, SYS_ERR_NOT_PROGRAM };
    struct object *const io[3] = { &process_console, NULL, NULL };
    struct process *p = NULL;
    uint32_t taken[FRAMES], n = 0, given = 0;
    int r;
    (void)arg;
    r = process_start("program", load, &plan, io, &p);
    CHECK(r == SYS_ERR_NOT_PROGRAM && !p, "a program that cannot be loaded starts with %d", r);
    plan.error = 0;
    while ((taken[n] = pmm_alloc_frame()) != 0)
        n++;
    while ((r = process_start("program", load, &plan, io, &p)) != 0) {
        CHECK(r == SYS_ERR_NO_MEMORY && !p, "without memory a program starts with %d", r);
        CHECK(pmm_free_frames() == given, "page frames are missing after a start that failed");
        pmm_free_frame(taken[--n]);
        given++;
    }
    CHECK(given == 3, "a program with a page needs %u page frames", given);
    check_end(p, SYS_ENDED_EXIT, 1);
    object_put(&p->object);
    while (n > 0)
        pmm_free_frame(taken[--n]);
    working--;
}

void test_program_fails_to_start(void)
{
    run_starters(fail_to_start, 1);
}

void test_console_put_too_often(void)
{
    expected = "The console was put back more often than it was held";
    object_put(&process_console);
}
