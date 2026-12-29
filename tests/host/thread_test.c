/* Runs the scheduler and the mutexes, src/kernel/thread.c and mutex.c, on the host, and with them
 * code that several threads use: the handles, the descriptors, the page frames, the page tables,
 * the disks, the clock, the console, and what is between `main` and the shell. What the boot
 * loader left in memory is here, too. The threads are contexts of the C library. Interrupts come
 * at random, at any branch and before any access to memory in the kernel's code while it has them
 * on. That is far more often than in QEMU, in places that a tick hardly ever finds there, and in
 * another order with every seed.
 *
 * Each test runs in a process of its own, because the scheduler has no way to start over. */
#include "arch/x86/boot.h"
#include "arch/x86/context.h"
#include "arch/x86/cpu.h"
#include "arch/x86/io.h"
#include "drivers/block.h"
#include "drivers/input.h"
#include "drivers/rtc.h"
#include "drivers/serial.h"
#include "drivers/timer.h"
#include "drivers/vga.h"
#include "fs/file.h"
#include "fs/initrd.h"
#include "fs/ramfs.h"
#include "fs/ustar.h"
#include "fs/vfs.h"
#include "kernel/bootinfo.h"
#include "kernel/console.h"
#include "kernel/handles.h"
#include "kernel/heap.h"
#include "kernel/kstack.h"
#include "kernel/mutex.h"
#include "kernel/panic.h"
#include "kernel/phys.h"
#include "kernel/pmm.h"
#include "kernel/request.h"
#include "kernel/thread.h"
#include "kernel/vmm.h"
#include "shell/input.h"
#include "mmu.h"
#include "thread_test.h"

#include <malloc.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

#define SEEDS      60
#define ROUNDS     300
#define HOST_STACK (256 * 1024)                 /* the C library needs more than the kernel */

unsigned seed;

unsigned rnd(unsigned n)
{
    return (unsigned)rand() % n;
}

/* ---------- the machine ---------- */

const char boot_stack[KSTACK_SIZE], boot_stack_end[1];

static int interrupts_on;
static int quiet;                               /* no interrupts but those that a test asks for */
static uint32_t ticks;
static unsigned halts;                          /* in a row, with nothing else to run */
static void (*device)(void);                    /* its interrupt handler, or NULL */

uint32_t timer_ticks(void)
{
    return ticks;
}

void timer_sleep_ms(uint32_t ms)
{
    thread_sleep(timer_ticks_for(ms));
}

/* What isr_handler does. */
static void interrupt(int from_device)
{
    CHECK(interrupts_on, "an interrupt while they are off");
    interrupts_on = 0;
    thread_enter_interrupt();
    if (from_device) {
        device();
    } else {
        ticks++;
        thread_tick();
    }
    thread_leave_interrupt();
    CHECK(!interrupts_on, "interrupts are on at the end of a handler");
    interrupts_on = 1;
}

static void tick(void)
{
    interrupt(0);
}

/* Interrupts can come here: often, or with every second seed so rarely that a thread also does a lot
 * before the next switch, which would repair a flush that is missing. */
static void anything(void)
{
    if (!quiet && rnd(seed % 2 ? 8 : 1000) == 0)
        interrupt(device && rnd(2));
}

/* The compiler puts a call to this at every branch and at the start of every function of the
 * kernel's code: see the Makefile. */
void __sanitizer_cov_trace_pc(void)
{
    if (interrupts_on)
        anything();
}

/* And a call to one of these before every read and every write. */
#define ACCESS(name, ...)           \
    void name(__VA_ARGS__);         \
    void name(__VA_ARGS__)          \
    {                               \
        __sanitizer_cov_trace_pc(); \
    }
ACCESS(__tsan_read1, void *)
ACCESS(__tsan_read2, void *)
ACCESS(__tsan_read4, void *)
ACCESS(__tsan_read8, void *)
ACCESS(__tsan_read_range, void *, long)
ACCESS(__tsan_write1, void *)
ACCESS(__tsan_write2, void *)
ACCESS(__tsan_write4, void *)
ACCESS(__tsan_write8, void *)
ACCESS(__tsan_write_range, void *, long)
ACCESS(__tsan_func_entry, void *)
ACCESS(__tsan_func_exit, void *)
ACCESS(__tsan_init, void)

int irq_enabled(void)
{
    return interrupts_on;
}

void irq_disable(void)
{
    interrupts_on = 0;
}

void irq_enable(void)
{
    interrupts_on = 1;
    anything();
}

uint32_t irq_save(void)
{
    uint32_t eflags = interrupts_on ? EFLAGS_IF : 0;
    interrupts_on = 0;
    return eflags;
}

void irq_restore(uint32_t eflags)
{
    if (eflags & EFLAGS_IF)
        irq_enable();
}

void irq_enable_and_halt(void)
{
    CHECK(++halts < 100000, "nobody can go on: a wake-up was lost, or an unlock is missing");
    interrupts_on = 1;
    interrupt(device && rnd(4) == 0);
}

/* ---------- contexts ---------- */

struct context {
    ucontext_t uc;
    char *stack;
    uintptr_t kernel_stack_end;                 /* the key: 0 for the thread main */
};

static struct context contexts[64];

static struct context *free_context(void)
{
    for (unsigned i = 0; i < sizeof(contexts) / sizeof(contexts[0]); i++)
        if (!contexts[i].stack)
            return &contexts[i];
    CHECK(0, "too many threads for the test");
    return NULL;
}

uintptr_t context_new(uintptr_t stack_end, void (*entry)(void))
{
    struct context *c = free_context();
    /* Far above 0xC0000000, where the kernel's are too. malloc could put it behind the program. */
    c->stack = mmap(NULL, HOST_STACK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(c->stack != MAP_FAILED, "no memory for a stack");
    c->kernel_stack_end = stack_end;
    getcontext(&c->uc);
    c->uc.uc_stack.ss_sp = c->stack;
    c->uc.uc_stack.ss_size = HOST_STACK;
    c->uc.uc_link = NULL;
    makecontext(&c->uc, entry, 0);
    return (uintptr_t)c;
}

void context_switch(uintptr_t *save, uintptr_t load)
{
    CHECK(!interrupts_on, "a switch with interrupts on");
    if (!*save) {                               /* main's first one */
        struct context *c = free_context();
        c->stack = malloc(1);
        *save = (uintptr_t)c;
    }
    halts = 0;
    swapcontext(&((struct context *)*save)->uc, &((struct context *)load)->uc);
    CHECK(!interrupts_on, "a switch came back with interrupts on");
}

/* ---------- memory ---------- */

int allocations, stacks;

void *kzalloc(size_t size)
{
    allocations++;
    return calloc(1, size);
}

void *kmalloc(size_t size)
{
    allocations++;
    return malloc(size);
}

void *krealloc(void *p, size_t size)
{
    allocations += !p;
    return realloc(p, size);
}

/* Overwrites the block: whoever still uses it must not get away with that. */
void kfree(void *p)
{
    if (!p)
        return;
    allocations--;
    memset(p, 0xDD, malloc_usable_size(p));
    __asm__ volatile ("" : : "r"(p) : "memory");    /* or gcc leaves the memset out */
    free(p);
}

uintptr_t kstack_alloc(void)
{
    stacks++;
    return (uintptr_t)calloc(1, KSTACK_SIZE);
}

void kstack_free(uintptr_t stack)
{
    CHECK(stack != thread_current()->stack, "a thread frees the stack that it runs on");
    stacks--;
    for (unsigned i = 0; i < sizeof(contexts) / sizeof(contexts[0]); i++) {
        if (contexts[i].stack && contexts[i].kernel_stack_end == stack + KSTACK_SIZE) {
            munmap(contexts[i].stack, HOST_STACK);
            contexts[i].stack = NULL;
        }
    }
    free((void *)stack);
}

/* ---------- panics ---------- */

const char *expected;
static int panicking;

int panic_active(void)
{
    return panicking;
}

void panic(const char *fmt, ...)
{
    char text[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    CHECK(expected, "panic: %s", text);
    CHECK(strncmp(text, expected, strlen(expected)) == 0, "panic: %s\n      expected: %s", text,
          expected);
    fflush(stdout);
    _exit(0);
}

/* ---------- tests ---------- */

void run(void (*entry)(void *arg), int count)
{
    struct thread *t[WORKERS];
    for (int i = 0; i < count; i++) {
        t[i] = thread_create("worker", entry, (void *)(intptr_t)i);
        CHECK(t[i], "no thread");
    }
    for (int i = 0; i < count; i++)
        thread_join(t[i]);
}

static struct mutex outer = MUTEX("outer", MUTEX_VFS);
static struct mutex inner = MUTEX("inner", MUTEX_HEAP);

static int inside, counted;

static void count(void *arg)
{
    (void)arg;
    for (int i = 0; i < ROUNDS; i++) {
        mutex_lock(&outer);
        CHECK(++inside == 1, "two threads hold a mutex");
        int seen = counted;
        anything();
        if (rnd(4) == 0) {
            MUTEX_HOLD(&inner);
            if (rnd(4) == 0)
                thread_sleep(rnd(3));
            thread_yield();
        }
        counted = seen + 1;
        inside--;
        mutex_unlock(&outer);
        anything();
    }
}

static void test_mutex(void)
{
    run(count, WORKERS);
    CHECK(counted == WORKERS * ROUNDS, "counted to %d", counted);
}

/* A thread that locks over and over must let one in that waits, each time. */
static int turns, greedy_done;

static void greedy(void *arg)
{
    (void)arg;
    while (turns < ROUNDS) {
        MUTEX_HOLD(&outer);
        CHECK(++greedy_done < 3, "a thread got a mutex %d times while another waited", greedy_done);
        tick();                                 /* the others get to their mutex_lock */
    }
}

static void modest(void *arg)
{
    (void)arg;
    while (turns < ROUNDS) {
        MUTEX_HOLD(&outer);
        greedy_done = 0;
        turns++;
    }
}

static void test_mutex_is_handed_on(void)
{
    quiet = 1;
    struct thread *a = thread_create("greedy", greedy, NULL);
    struct thread *b = thread_create("modest", modest, NULL);
    thread_join(a);
    thread_join(b);
}

/* A device that has a byte now and then, as the keyboard. A handler that wakes nobody, or a
 * reader that looks before it turns interrupts off, stops the test for good: no tick helps. */
static struct wait_queue arrival;
static int bytes_sent, bytes_waiting;

static void device_handler(void)
{
    if (bytes_sent == ROUNDS)
        return;
    bytes_sent++;
    bytes_waiting++;
    thread_wake_all(&arrival);
}

static void test_device(void)
{
    device = device_handler;
    for (int i = 0; i < ROUNDS; i++) {
        uint32_t flags = irq_save();
        while (!bytes_waiting)
            thread_wait(&arrival);
        bytes_waiting--;
        irq_restore(flags);
        anything();
    }
    CHECK(bytes_sent == ROUNDS && !bytes_waiting, "a byte was lost");
}

/* A thread that waits for a device goes on at once, not at the next tick, although another thread
 * is busy and never gives way. */
static int reacted;

static void react(void *arg)
{
    (void)arg;
    uint32_t flags = irq_save();
    while (!bytes_waiting)
        thread_wait(&arrival);
    irq_restore(flags);
    reacted = 1;
}

static void test_device_ends_turn(void)
{
    quiet = 1;
    device = device_handler;
    struct thread *t = thread_create("reader", react, NULL);
    thread_yield();                             /* it waits now, and this thread is the busy one */
    CHECK(!reacted, "it did not wait");
    interrupt(1);
    CHECK(reacted, "the interrupt came, and the busy thread went on");
    thread_join(t);
}

/* With mutex_yield_always the turn ends at each unlock, but not with interrupts off. */
static int others_ran;

static void run_beside(void *arg)
{
    (void)arg;
    for (int i = 0; i < 2; i++) {
        others_ran++;
        thread_yield();
    }
}

static void test_yield_always(void)
{
    quiet = 1;
    struct thread *t = thread_create("other", run_beside, NULL);
    mutex_yield_always(1);
    mutex_lock(&outer);
    CHECK(others_ran == 0, "a mutex_lock ended the turn");
    mutex_unlock(&outer);
    CHECK(others_ran == 1, "the turn did not end at the unlock");
    irq_disable();
    mutex_lock(&outer);
    mutex_unlock(&outer);
    CHECK(others_ran == 1, "another thread ran although interrupts were off");
    irq_enable();
    mutex_yield_always(0);
    mutex_lock(&outer);
    mutex_unlock(&outer);
    CHECK(others_ran == 1, "the turn ended although it is off again");
    thread_join(t);
}

/* One wake-up is for all threads that wait, and for each of them once, although it can wait again
 * before the last one is woken. */
#define WAITERS 3

static int waiting, woken[WAITERS];

static void wait_again(void *arg)
{
    uint32_t flags = irq_save();
    for (int i = 0; i < ROUNDS; i++) {
        waiting++;
        thread_wait(&arrival);
        woken[(intptr_t)arg]++;
    }
    waiting++;
    irq_restore(flags);
}

static void test_wake_all(void)
{
    struct thread *t[WAITERS];
    for (int i = 0; i < WAITERS; i++)
        t[i] = thread_create("waiter", wait_again, (void *)(intptr_t)i);
    for (int round = 0; round <= ROUNDS; round++) {
        for (int tries = 0; waiting < WAITERS; tries++) {
            CHECK(tries < 1000, "%d of %d threads were woken", waiting, WAITERS);
            thread_yield();
        }
        for (int i = 0; i < WAITERS; i++)
            CHECK(woken[i] == round, "%d wake-ups woke thread %d %d times", round, i, woken[i]);
        waiting = 0;
        thread_wake_all(&arrival);
    }
    for (int i = 0; i < WAITERS; i++)
        thread_join(t[i]);
}

static struct wait_queue room, items;
static int stored, put_in, taken_out;

static void pass_on(void *arg)
{
    int sends = (intptr_t)arg % 2;
    for (int i = 0; i < ROUNDS; i++) {
        uint32_t flags = irq_save();
        while (stored == (sends ? 3 : 0))
            thread_wait(sends ? &room : &items);
        stored += sends ? 1 : -1;
        *(sends ? &put_in : &taken_out) += 1;
        thread_wake_one(sends ? &items : &room);
        irq_restore(flags);
    }
}

static void test_wait_and_wake(void)
{
    run(pass_on, 4);
    CHECK(put_in == 2 * ROUNDS && taken_out == put_in && !stored, "%d in, %d out", put_in,
          taken_out);
}

static void sleep_at_random(void *arg)
{
    (void)arg;
    for (int i = 0; i < 20; i++) {
        uint32_t wait = rnd(6), start = ticks;
        thread_sleep(wait);
        CHECK(ticks - start >= wait, "%u ticks instead of %u", ticks - start, wait);
    }
}

/* The ticks start again from 0 on the way. */
static void test_sleep(void)
{
    ticks = 0u - 20;
    run(sleep_at_random, WORKERS);
    CHECK(ticks < 1000000, "the ticks did not start again");

    quiet = 1;
    for (uint32_t wait = 1; wait < 10; wait++) {
        uint32_t start = ticks;
        thread_sleep(wait);                     /* only ticks here, and nobody else */
        CHECK(ticks - start == wait, "%u ticks instead of %u", ticks - start, wait);
    }
}

static void wake_later(void *arg)
{
    thread_sleep((uint32_t)(intptr_t)arg);
    thread_wake_all(&arrival);
}

static void test_limits(void)
{
    quiet = 1;
    for (int after = 1; after < 6; after++) {
        for (uint32_t limit = 1; limit < 6; limit++) {
            struct thread *t = thread_create("waker", wake_later, (void *)(intptr_t)after);
            thread_yield();                     /* it sleeps now */
            uint32_t flags = irq_save(), start = ticks;
            int r = after % 2 ? thread_wait_ticks(&arrival, limit)
                              : thread_wait_or_stop(&arrival, limit);
            irq_restore(flags);
            uint32_t passed = ticks - start;
            if (limit != (uint32_t)after)       /* both at once can go either way */
                CHECK(r == (limit < (uint32_t)after ? -1 : 0), "%d, limit %u, woken after %d", r,
                      limit, after);
            CHECK(passed == (limit < (uint32_t)after ? limit : (uint32_t)after), "%u ticks",
                  passed);
            CHECK(!arrival.first && !arrival.last, "a thread is still in the queue");
            thread_join(t);
        }
    }
}

struct stop_plan {
    struct thread *who;
    uint32_t after;
    int wake;                                   /* just before, in the same tick */
};

static void stop_later(void *arg)
{
    const struct stop_plan *plan = arg;
    thread_sleep(plan->after);
    uint32_t flags = irq_save();
    if (plan->wake)
        thread_wake_all(&arrival);
    thread_ask_stop(plan->who);
    irq_restore(flags);
}

/* Somebody asks the thread to stop while it waits: in a queue or only for time, with a limit or
 * without one. A wait that cannot be stopped goes on. */
static void test_stop(void)
{
    quiet = 1;
    for (int way = 0; way < 5; way++) {
        struct stop_plan plan = { thread_current(), 3, way == 3 };
        struct wait_queue *const q = way == 1 ? NULL : &arrival;
        struct thread *t = thread_create("stop", stop_later, &plan);
        thread_yield();                         /* it sleeps now */
        CHECK(!thread_stopped(), "stopped before anybody asked");
        const uint32_t flags = irq_save(), start = ticks;
        if (way == 4) {
            CHECK(thread_wait_ticks(q, 5) == WAIT_TIME_OVER && ticks - start == 5,
                  "a wait for %u ticks was stopped", ticks - start);
        } else {
            const int r = thread_wait_or_stop(q, way == 0 ? THREAD_NO_LIMIT : 5);
            CHECK(r == (way == 3 ? WAIT_WOKEN : WAIT_STOPPED), "way %d: %d", way, r);
            CHECK(ticks - start == 3, "%u ticks", ticks - start);
        }
        CHECK(thread_stopped(), "nobody asked");
        CHECK(thread_wait_or_stop(q, 5) == WAIT_STOPPED, "a thread that should stop waits");
        CHECK(!arrival.first && !arrival.last, "a thread is still in the queue");
        irq_restore(flags);
        thread_forget_stop();
        CHECK(!thread_stopped(), "stopped after it was forgotten");
        thread_join(t);
    }
}

/* Threads that never wait get one tick each, in turn. */
static int order[60], order_length;

static void take_turns(void *arg)
{
    while (order_length < 60) {
        order[order_length++] = (int)(intptr_t)arg;
        tick();
    }
}

static void test_turns(void)
{
    quiet = 1;
    run(take_turns, 3);
    for (int i = 0; i < 60; i++)
        CHECK(order[i] == i % 3, "turn %d went to thread %d", i, order[i]);
}

static void nothing(void *arg)
{
    (void)arg;
}

static void test_exit(void)
{
    int before = allocations, stacks_before = stacks;
    for (int i = 0; i < 100; i++)
        run(rnd(2) ? nothing : sleep_at_random, 1 + (int)rnd(WORKERS));
    CHECK(allocations == before && stacks == stacks_before, "%d blocks and %d stacks are left",
          allocations - before, stacks - stacks_before);
    struct thread_info info;
    CHECK(thread_get_info(0, &info) == 0 && strcmp(info.name, "main") == 0 &&
          strcmp(info.state, "running") == 0, "the first thread is %s, %s", info.name, info.state);
    CHECK(thread_get_info(1, &info) == 0 && strcmp(info.name, "idle") == 0, "no idle thread");
    CHECK(thread_get_info(2, &info) == -1, "a thread is left: %s", info.name);
    struct thread *t = thread_create("a name that is too long", nothing, NULL);
    CHECK(strcmp(t->name, "a name that is ") == 0, "the name became %s", t->name);
    thread_join(t);
}

/* ---------- the locks of other code ---------- */

#define RAM_FRAMES (WORKERS * 32u)              /* what most tests need */
/* What the boot loader left is below 1 MiB, where no RAM is free. */
#define BOOT_DATA  0x90000u

/* A kernel image of no bytes, in the direct map like the real one, but with one page to make
 * read-only, and the boot stack's guard. */
__asm__(".globl kernel_start, kernel_data, kernel_end, boot_stack_guard\n"
        ".set kernel_start, 0xC0080000\n"
        ".set kernel_data, 0xC0081000\n"
        ".set kernel_end, 0xC0080000\n"
        ".set boot_stack_guard, 0xC0081000\n");

void make_ram(uint32_t frames)
{
    struct multiboot_info *info = phys_to_virt(BOOT_DATA);
    CHECK(mmap(info, RAM_START - BOOT_DATA + REAL_FRAMES * PMM_FRAME_SIZE, PROT_READ | PROT_WRITE,
               MAP_SHARED | MAP_FIXED_NOREPLACE, mmu_ram(), BOOT_DATA) == info,
          "this process has something else at %p", (void *)info);
    info->flags = MB_INFO_MEMORY;
    info->mem_upper = frames * (PMM_FRAME_SIZE / 1024);
    pmm_init(info);
    CHECK(pmm_free_frames() == frames, "%u page frames", pmm_free_frames());
}

static int frame_taken[RAM_FRAMES];

static void take_frame(void)
{
    uint32_t frame = pmm_alloc_frame();
    CHECK(frame, "no page frame, with %u free", pmm_free_frames());
    CHECK(!frame_taken[(frame - RAM_START) / PMM_FRAME_SIZE]++, "two threads got the page frame %x",
          frame);
}

static void take_frames(void *arg)
{
    (void)arg;
    for (unsigned i = 0; i < RAM_FRAMES / WORKERS; i++)
        take_frame();
}

/* Each thread frees a frame in another word of the bitmap, where nothing else is free, so each
 * changes where the next search has to begin. */
static void give_a_frame(void *arg)
{
    uint32_t i = (uint32_t)(intptr_t)arg * 32;
    frame_taken[i] = 0;
    CHECK(pmm_free_frame(RAM_START + i * PMM_FRAME_SIZE) == 0, "a page frame could not be freed");
}

static void take_a_frame(void *arg)
{
    (void)arg;
    take_frame();
}

static void test_page_frames(void)
{
    make_ram(RAM_FRAMES);
    run(take_frames, WORKERS);
    for (int i = 0; i < 20; i++) {
        CHECK(pmm_free_frames() == 0, "%u page frames are free", pmm_free_frames());
        run(give_a_frame, WORKERS);
        run(take_a_frame, WORKERS);
    }
}

static void take_what_there_is(void *arg)
{
    int low = (int)(intptr_t)arg % 2;
    while (low ? pmm_alloc_low_frame() : pmm_alloc_frame())
        ;
}

/* However many threads want frames, those to keep stay free, and no more than those. */
static void test_kept_frames(void)
{
    make_ram(RAM_FRAMES);
    pmm_keep_free(7);
    run(take_what_there_is, WORKERS);
    CHECK(pmm_free_frames() == 7, "%u page frames are free, not 7", pmm_free_frames());
    pmm_keep_free(0);
    run(take_what_there_is, WORKERS);
    CHECK(pmm_free_frames() == 0, "%u page frames are still kept", pmm_free_frames());
}

/* All threads open, use, copy and close the same few handles. */
#define HANDLES 4                               /* so few that the threads always meet */
#define THINGS  (WORKERS * ROUNDS)

static struct handle_table handles;
static struct thing {
    struct object object;
    int ended;
} things[THINGS];
static int made;

static void end_thing(struct object *o)
{
    struct thing *t = (struct thing *)o;
    CHECK(o->holds == 0 && !t->ended, "an object ended twice, or while it is held");
    t->ended = 1;
}

static const struct object_type thing_type = { end_thing }, other_type = { end_thing };

static void use_handles(void *arg)
{
    (void)arg;
    for (int i = 0; i < ROUNDS; i++) {
        int handle = handle_reserve(&handles);
        if (handle >= 0) {
            struct thing *new = &things[made++];
            object_init(&new->object, &thing_type);
            handle_set(&handles, handle, &new->object);
        }

        struct object *o = handle_get(&handles, (int)rnd(HANDLES), rnd(2) ? &thing_type : NULL);
        if (o) {
            thread_yield();                     /* others may close it, and it must stay */
            CHECK(!((struct thing *)o)->ended, "an object ended while a thread used it");
            handle = handle_reserve(&handles);
            if (handle >= 0) {                  /* a second handle for the same */
                object_hold(o);
                handle_set(&handles, handle, o);
            }
            object_put(o);
        }
        handle_close(&handles, (int)rnd(HANDLES));
    }
}

static void test_handles(void)
{
    struct object filler;
    object_init(&filler, &other_type);
    for (int i = 0; i < HANDLE_MAX; i++)
        CHECK(handle_reserve(&handles) == i, "handle %d is not free", i);
    CHECK(handle_reserve(&handles) == -1, "a full table has a free handle");
    CHECK(!handle_get(&handles, 0, NULL) && handle_close(&handles, 0) == -1,
          "a handle that is only reserved is open");
    for (int i = 0; i < HANDLES; i++)
        handle_cancel(&handles, i);
    for (int i = HANDLES; i < HANDLE_MAX; i++) {
        object_hold(&filler);
        handle_set(&handles, i, &filler);
    }
    CHECK(!handle_get(&handles, HANDLES, &thing_type), "a handle leads to another type");
    CHECK(!handle_get(&handles, -1, NULL) && !handle_get(&handles, HANDLE_MAX, NULL) &&
          handle_close(&handles, -1) == -1 && handle_close(&handles, HANDLE_MAX) == -1,
          "a number outside the table is a handle");

    run(use_handles, WORKERS);
    CHECK(filler.holds == HANDLE_MAX - HANDLES + 1, "%u holds on what nobody used", filler.holds);
    handle_close_all(&handles);
    CHECK(filler.holds == 1, "%u holds after all handles were closed", filler.holds);
    for (int i = 0; i < made; i++)
        CHECK(things[i].ended, "an object is left, held %u times", things[i].object.holds);
    CHECK(made > ROUNDS, "only %d objects", made);
}

/* All threads use the same few descriptors. Each file is removed as soon as it is open, so with the
 * last hold on it everything goes, also while another thread is in the middle of a call. */
#define SHARED    3                             /* descriptors */
#define FILE_SIZE 5000                          /* more than a block of the RAM file system */

static int files_read;

/* Opens a new file that is full of one letter, and removes it. */
static int open_letter(int worker, char letter)
{
    char path[] = { '/', 'm', '/', (char)('0' + worker), 0 }, data[FILE_SIZE];
    struct file *f;
    memset(data, letter, sizeof(data));
    CHECK(file_open(path, VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE, &f) == 0, "no new file");
    CHECK(file_write(f, data, sizeof(data)) == FILE_SIZE, "a file is not written");
    file_put(f);
    int fd = vfs_open(path, VFS_READ);
    CHECK(fd >= 0 && vfs_unlink(path) == 0, "a file is not there");
    return fd;
}

static void use_descriptors(void *arg)
{
    char data[FILE_SIZE];
    for (int i = 0; i < ROUNDS / 2; i++) {
        int fd = (int)rnd(SHARED), mine = -1;
        if (rnd(2))
            mine = open_letter((int)(intptr_t)arg, (char)('a' + rnd(26)));
        else if (rnd(2))
            mine = vfs_dup(fd);
        if (mine >= SHARED)                     /* the others leave it alone */
            CHECK(vfs_close(mine) == 0, "a descriptor of one thread is closed");
        vfs_seek(fd, 0, VFS_SEEK_START);
        int32_t n = vfs_read(fd, data, sizeof(data));
        CHECK(n >= 0 || n == VFS_ERR_BAD_FD, "a read returns %d", n);
        for (int32_t k = 0; k < n; k++)
            CHECK(data[k] == data[0] && data[k] >= 'a' && data[k] <= 'z', "a read gets nonsense");
        files_read += n > 0;
        if (rnd(2))
            vfs_close((int)rnd(SHARED));
    }
}

static void test_descriptors(void)
{
    quiet = 1;
    CHECK(vfs_mount("/", ramfs_create()) == 0 && vfs_mkdir("/m") == 0, "no file system");
    int before = allocations;
    CHECK(vfs_mount("/m", ramfs_create()) == 0, "no second file system");
    quiet = 0;
    run(use_descriptors, WORKERS);
    CHECK(files_read > ROUNDS / 2, "only %d reads", files_read);
    for (int fd = 0; fd < VFS_OPEN_MAX; fd++)
        CHECK(vfs_close(fd) == VFS_ERR_BAD_FD || fd < SHARED, "descriptor %d is left", fd);
    CHECK(vfs_unmount("/m") == 0, "a file is still open");
    CHECK(allocations == before, "%d blocks of memory are left", allocations - before);
}

/* With 3 GiB of RAM the heap has all of its addresses, up to the devices. Frames come from above
 * the direct map first, but the page tables must be in it. */
static void test_much_ram(void)
{
    uintptr_t start, end;
    make_ram(MUCH_RAM);
    vmm_init();
    const uint32_t tables = pmm_used_frames() - pmm_reserved_frames();
    CHECK(tables == (VMM_DEVICES_END - VMM_HEAP_START) / (4 * MIB) + 2, "%u page tables", tables);
    vmm_heap_window(&start, &end);
    CHECK(start == KERNEL_OFFSET + DIRECT_MAP_SIZE && end == VMM_DEVICES_START,
          "the heap has %lx to %lx", (unsigned long)start, (unsigned long)end);
    uint32_t frame = pmm_alloc_frame(), low = pmm_alloc_low_frame();
    CHECK(frame == DIRECT_MAP_SIZE && low && low < DIRECT_MAP_SIZE, "the frames are %x and %x",
          frame, low);
    /* More than there are in a word of the bitmap, so that the search has left the first one. */
    for (uint32_t i = 1; i <= 40; i++)
        CHECK(pmm_alloc_frame() == frame + i * PMM_FRAME_SIZE, "frame %u is another one", i);
    CHECK(pmm_free_frame(frame) == 0 && pmm_alloc_frame() == frame,
          "a free frame is not found again");

    /* When the direct map has no free frame left, there is none for page tables, but for others. */
    while ((low = pmm_alloc_low_frame()) != 0)
        CHECK(low < DIRECT_MAP_SIZE, "the frame %x is not in the direct map", low);
    CHECK(pmm_alloc_frame() == frame + 41 * PMM_FRAME_SIZE, "the other frames are gone, too");

    /* RAM above the direct map is no device either. */
    const uint32_t ram_end = pmm_ram_end_frame() * PMM_FRAME_SIZE;
    CHECK(vmm_map_device(DIRECT_MAP_SIZE, 4096) == 0 && vmm_map_device(ram_end - 1, 4096) == 0 &&
          vmm_map_device(ram_end, 4096) != 0, "RAM ends somewhere else for devices");
}

/* Every process will have a copy of the kernel's entries in the page directory, so nothing may
 * change them after vmm_init. The CPU sets two bits by itself: accessed and dirty. */
#define KERNEL_ENTRIES (1024 - (KERNEL_OFFSET >> 22))
static uint32_t entries[KERNEL_ENTRIES];

static void start_paging(void)
{
    vmm_init();
    memcpy(entries, &page_directory[KERNEL_OFFSET >> 22], sizeof(entries));
}

static void check_kernel_entries(void)
{
    for (uint32_t i = 0; i < KERNEL_ENTRIES; i++) {
        uint32_t now = page_directory[(KERNEL_OFFSET >> 22) + i];
        CHECK(!((now ^ entries[i]) & ~0x60u), "page directory entry %u was %x and is %x",
              (KERNEL_OFFSET >> 22) + i, entries[i], now);
    }
}

/* All threads want the same pages, and only one may get each. */
#define PAGES 50
static int page_taken[PAGES];

static void map_pages(void *arg)
{
    uint32_t number = (uint32_t)(intptr_t)arg;
    for (uint32_t i = 0; i < PAGES; i++) {
        uintptr_t page = VMM_HEAP_START + i * VMM_PAGE_SIZE;
        uint32_t frame = DIRECT_MAP_SIZE + (i * WORKERS + number) * PMM_FRAME_SIZE, found = 0;
        if (vmm_map(page, frame, VMM_WRITE) != 0)
            continue;
        CHECK(!page_taken[i]++, "two threads mapped the same page");
        thread_yield();
        CHECK(vmm_translate(page, &found) == 0 && found == frame, "a page is mapped to %x, not %x",
              found, frame);
    }
}

static void test_page_tables(void)
{
    make_ram(RAM_FRAMES);
    start_paging();
    const uint32_t used = pmm_used_frames();
    run(map_pages, WORKERS);
    for (uint32_t i = 0; i < PAGES; i++)
        CHECK(page_taken[i] == 1 && vmm_unmap(VMM_HEAP_START + i * VMM_PAGE_SIZE) == 0,
              "page %u was not mapped", i);

    /* The addresses for programs stay empty. */
    CHECK(vmm_map(0, RAM_START, VMM_WRITE) == -1 &&
          vmm_map(0x40000000u, RAM_START, VMM_WRITE) == -1 &&
          vmm_map(KERNEL_OFFSET - VMM_PAGE_SIZE, RAM_START, VMM_WRITE) == -1,
          "a page below the kernel's addresses is mapped");
    for (uint32_t i = 0; i < KERNEL_OFFSET >> 22; i++)
        CHECK(!page_directory[i], "page directory entry %u is in use", i);

    /* So do the pages that are left out of the direct map, and the guards below the stacks. */
    CHECK(vmm_map(KERNEL_OFFSET, RAM_START, VMM_WRITE) == -1 &&
          vmm_map((uintptr_t)boot_stack_guard, RAM_START, VMM_WRITE) == -1 &&
          vmm_map(VMM_HEAP_START - VMM_PAGE_SIZE, RAM_START, VMM_WRITE) == -1,
          "a page is mapped into the direct map");
    for (uintptr_t slot = VMM_STACKS_START; slot < VMM_STACKS_END; slot += 2 * KSTACK_SIZE)
        CHECK(vmm_map(slot, RAM_START, VMM_WRITE) == -1 &&
              vmm_map(slot + KSTACK_SIZE - VMM_PAGE_SIZE, RAM_START, VMM_WRITE) == -1 &&
              vmm_map(slot + KSTACK_SIZE, RAM_START, VMM_WRITE) == 0 &&
              vmm_map(slot + 2 * KSTACK_SIZE - VMM_PAGE_SIZE, RAM_START, VMM_WRITE) == 0,
              "the stack at %lx has no guard, or is one", (unsigned long)slot);
    CHECK(vmm_map(VMM_STACKS_START - 2 * KSTACK_SIZE, RAM_START, VMM_WRITE) == 0 &&
          vmm_map(VMM_STACKS_END, RAM_START, VMM_WRITE) == 0,
          "a page beside the stacks' part counts as a guard");
    CHECK(pmm_used_frames() == used, "the page tables changed");
    check_kernel_entries();
}

static void check_leads_to(uintptr_t virt, uint32_t phys)
{
    uint32_t found = 0;
    CHECK(vmm_translate(virt, &found) == 0 && found == phys, "%lx leads to %x, not to %x",
          (unsigned long)virt, found, phys);
}

/* Maps size bytes of device memory at phys, and looks at every MiB of it and the last byte. */
static uintptr_t map_device(uint32_t phys, uint32_t size)
{
    uintptr_t virt = vmm_map_device(phys, size);
    CHECK(virt >= VMM_DEVICES_START && virt + size <= VMM_DEVICES_END,
          "%u bytes of a device at %x are mapped at %lx", size, phys, (unsigned long)virt);
    for (uint32_t i = 0; i < size; i += MIB)
        check_leads_to(virt + i, phys + i);
    check_leads_to(virt + size - 1, phys + size - 1);
    return virt;
}

/* Each thread has a device of its own. */
static void map_own_device(void *arg)
{
    uint32_t phys = 0xE0000000u + (uint32_t)(intptr_t)arg * 16 * MIB;
    uintptr_t virt = map_device(phys, MIB);
    thread_yield();
    CHECK(map_device(phys, MIB) == virt, "a device moved");
}

static void test_devices(void)
{
    const uint32_t room = VMM_DEVICES_END - VMM_DEVICES_START;
    const uint32_t ram_end = RAM_START + RAM_FRAMES * PMM_FRAME_SIZE;
    make_ram(RAM_FRAMES);
    start_paging();
    const uint32_t used = pmm_used_frames();
    run(map_own_device, WORKERS);

    /* Memory in the middle of a page, and a part of what is mapped. */
    uintptr_t first = map_device(0xE0000000u, MIB);
    CHECK(map_device(0xE0012345u, 100) == first + 0x12345, "a part of a device is somewhere else");

    /* A few bytes on both sides of a page boundary take two pages, also where the next page table
     * begins. */
    map_device(0xB0000FF0u, 32);
    map_device(0xB0200000u, 4 * MIB);

    /* RAM is no device, not even its last byte. What comes right after it can be one. */
    CHECK(vmm_map_device(0, 4 * MIB) == 0 && vmm_map_device(RAM_START, 4096) == 0 &&
          vmm_map_device(ram_end - 1, 4096) == 0, "RAM is mapped as a device");
    map_device(ram_end, 4096);

    /* The last device can grow where it is, like the framebuffer with a higher resolution. The
     * others move, and what was there before stays. */
    uintptr_t last = map_device(0xD0000000u, MIB);
    CHECK(map_device(0xD0000000u, 3 * MIB) == last, "the last device moved when it grew");
    CHECK(map_device(0xE0000000u, 2 * MIB) != first, "a device grew over the next one");
    CHECK(map_device(0xE0000000u, MIB) == first, "a device moved");

    /* No more than there is room for, which must change nothing, and then all of it. */
    const uint32_t left = room - (WORKERS + 4 + 3 + 2) * MIB - 3 * VMM_PAGE_SIZE;
    CHECK(vmm_map_device(0xC0000000u, left + 1) == 0, "a device is larger than the room for it");
    CHECK(vmm_map_device(0xC0000000u, 0) == 0, "no bytes of a device are mapped");
    CHECK(vmm_map_device(0xFFFFF000u, 4097) == 0 && vmm_map_device(0xE0000000u, UINT32_MAX) == 0,
          "a device goes past 4 GiB");
    map_device(0xC0000000u, left);
    CHECK(vmm_map_device(0xFFFFF000u, 4096) == 0, "there is room for one more device");
    CHECK(map_device(0xE0000000u, MIB) == first, "a device is gone");
    CHECK(pmm_used_frames() == used, "devices took page frames");
    check_kernel_entries();
}

/* A disk whose driver would not notice a second caller. */
static int in_driver;

static int use_driver(struct block_device *dev)
{
    (void)dev;
    CHECK(++in_driver == 1, "two threads are in a disk driver");
    thread_yield();
    in_driver--;
    return 0;
}

static int disk_read(struct block_device *dev, uint32_t sector, uint32_t count, void *buf)
{
    memset(buf, (int)sector, count * BLOCK_SECTOR_SIZE);
    return use_driver(dev);
}

static int disk_write(struct block_device *dev, uint32_t sector, uint32_t count, const void *buf)
{
    (void)sector;
    (void)count;
    (void)buf;
    return use_driver(dev);
}

static void use_disk(void *arg)
{
    static uint8_t sector[BLOCK_SECTOR_SIZE];
    struct block_device *disk = block_get((unsigned)(intptr_t)arg % 2);
    for (int i = 0; i < ROUNDS; i++) {
        unsigned what = rnd(3);
        int error = what == 0   ? block_read(disk, 1, 1, sector)
                    : what == 1 ? block_write(disk, 1, 1, sector)
                                : block_flush(disk);
        CHECK(!error, "%s", block_error_text(error));
    }
}

static void test_disks(void)
{
    static const struct block_ops ops = { .read = disk_read, .write = disk_write,
                                          .flush = use_driver };
    static struct block_device disks[2] = { { .ops = &ops, .sectors = 8 },
                                            { .ops = &ops, .sectors = 8 } };
    block_register(&disks[0]);
    block_register(&disks[1]);
    run(use_disk, WORKERS);
}

/* The clock has one port for the number of a register and one for what is in it. */
static uint8_t clock_register;

void outb(uint16_t port, uint8_t val)
{
    if (port == 0x70)
        clock_register = val;
    __sanitizer_cov_trace_pc();
}

uint8_t inb(uint16_t port)
{
    static const uint8_t cmos[] = { [0] = 50, [2] = 40, [4] = 20, [7] = 30, [8] = 11, [9] = 26,
                                    [0x0A] = 0, [0x0B] = 0x06 };
    CHECK(port == 0x71 && clock_register < sizeof(cmos), "port %x, register %x", port,
          clock_register);
    return cmos[clock_register];
}

static void read_the_clock(void *arg)
{
    (void)arg;
    for (int i = 0; i < 100; i++) {
        struct rtc_date_time t;
        rtc_now(&t);
        CHECK(t.year == 2026 && t.month == 11 && t.day == 30 && t.hour == 20 && t.minute == 40 &&
              t.second == 50, "the clock says %d-%d-%d %d:%d:%d", t.year, t.month, t.day, t.hour,
              t.minute, t.second);
    }
}

static void test_clock(void)
{
    run(read_the_clock, WORKERS);
}

/* ---------- requests to main ---------- */

struct question {
    int number, answer;
};

static int asking, serving;                     /* threads; functions that run in main */
static int answered;

static void add_one(void *arg)
{
    ((struct question *)arg)->answer++;
}

static void answer(void *arg)
{
    struct question *q = arg;
    CHECK(thread_is_main(), "a request ran in another thread");
    CHECK(++serving == 1, "a request ran inside another one");
    CHECK(irq_enabled(), "a request ran with interrupts off");
    if (quiet && answered < WORKERS)            /* they all ask before main has its first turn */
        CHECK(q->number / ROUNDS == answered, "request %d came first", q->number / ROUNDS);
    answered++;
    if (rnd(4) == 0)
        thread_sleep(rnd(3));
    q->answer = q->number;
    request_run(add_one, q);                    /* in main this is only a call */
    serving--;
}

static void ask(void *arg)
{
    for (int i = 0; i < ROUNDS / 10; i++) {
        struct question q = { (int)(intptr_t)arg * ROUNDS + i, 0 };
        request_run(answer, &q);
        CHECK(!thread_is_main() && q.answer == q.number + 1, "a request was not done in time");
        if (rnd(2))
            thread_yield();
    }
    asking--;
    input_arrived();
}

/* What the event loop of the desktop does. */
static void serve(void)
{
    struct thread *t[WORKERS];
    asking = WORKERS;
    for (int i = 0; i < WORKERS; i++)
        t[i] = thread_create("asker", ask, (void *)(intptr_t)i);
    while (asking) {
        request_serve();
        uint32_t flags = irq_save();
        if (!request_pending() && asking) {
            input_wait();
            /* A tick only comes here when all threads wait, also those that ask. */
            CHECK(!quiet || thread_current()->wait_end != WAIT_TIME_OVER,
                  "a request did not wake main");
        }
        irq_restore(flags);
    }
    for (int i = 0; i < WORKERS; i++)
        thread_join(t[i]);
}

static void test_requests(void)
{
    serve();
}

static void test_requests_wake_main(void)
{
    quiet = 1;
    serve();
}

static int turns_wanted, served;

/* Takes long enough for the next request to come. */
static void take_a_tick(void *arg)
{
    (void)arg;
    CHECK(++served == 1, "main did not get back to its events between two requests");
    thread_sleep(1);
}

static void keep_asking(void *arg)
{
    (void)arg;
    while (turns_wanted > 0)
        request_run(take_a_tick, NULL);
    asking--;
    input_arrived();
}

static void test_endless_requests(void)
{
    struct thread *t[WORKERS];
    asking = WORKERS;
    turns_wanted = 20;
    for (int i = 0; i < WORKERS; i++)
        t[i] = thread_create("asker", keep_asking, NULL);
    while (asking) {
        served = 0;
        request_serve();
        turns_wanted--;
        uint32_t flags = irq_save();
        if (!request_pending() && asking)
            input_wait();
        irq_restore(flags);
    }
    for (int i = 0; i < WORKERS; i++)
        thread_join(t[i]);
}

static void ask_with_lock(void *arg)
{
    (void)arg;
    mutex_lock(&outer);
    request_run(answer, NULL);
}

static void test_request_with_lock(void)
{
    expected = "A thread waits for \"main\" with a lock\n\"worker\" holds the lock \"outer\".";
    run(ask_with_lock, 1);
}

/* ---------- the console ---------- */

volatile uint16_t vga_text[VGA_TEXT_ROWS * VGA_TEXT_COLS];

void vga_set_cursor(int row, int col)
{
    (void)row;
    (void)col;
}

void serial_init(void)
{
}

static int printing;                            /* threads */
static const char *to_print;                    /* what the kernel has to print, once, or NULL */

void serial_putchar(char c)
{
    if (to_print) {
        CHECK(c == *to_print, "the kernel printed '%c', not \"%s\"", c, to_print);
        if (*++to_print == 0)
            to_print = NULL;
        return;
    }
    CHECK(printing, "the kernel printed '%c'", c);
}

#define LINES 60                                /* that each thread prints */

/* What the Terminal has on the screen: only the rows that console_take_dirty names are painted. */
static uint16_t painted[CONSOLE_ROWS][CONSOLE_COLS];
static int painted_cursor[CONSOLE_ROWS];        /* its column, or -1 */

static void print_lines(void *arg)
{
    for (int i = 0; i < LINES; i++) {
        kprintf("%d %d %d\n", (int)(intptr_t)arg, i, (int)(intptr_t)arg);
        if (rnd(4) == 0)
            thread_sleep(rnd(2));
    }
    printing--;
}

static void paint(void)
{
    int first, last, row, col;
    if (!console_take_dirty(&first, &last))
        return;
    CHECK(first >= 0 && first <= last && last < CONSOLE_ROWS, "rows %d to %d", first, last);
    for (int r = first; r <= last; r++) {
        console_view_row(r, painted[r]);
        console_cursor(&row, &col);
        painted_cursor[r] = r == row ? col : -1;
    }
}

/* Paints what is left, and then the painted rows must be what the console has. */
static void check_painted(void)
{
    int row, col;
    paint();
    console_cursor(&row, &col);
    for (int r = 0; r < CONSOLE_ROWS; r++) {
        uint16_t cells[CONSOLE_COLS];
        console_view_row(r, cells);
        CHECK(memcmp(painted[r], cells, sizeof(cells)) == 0, "row %d was not painted again", r);
        CHECK(painted_cursor[r] == (r == row ? col : -1), "the cursor in row %d", r);
    }
}

/* Every line that was printed is there once, in one piece. */
static void check_lines(void)
{
    int next[2] = { 0, 0 };
    for (int i = 0; i < 2 * LINES; i++) {
        uint16_t cells[CONSOLE_COLS];
        char text[CONSOLE_COLS + 1] = "";
        int before, line, after, end = 0;
        int back = console_kept() - i;          /* so that line i is in the view's first row */
        console_set_view(back);
        console_view_row(back < 0 ? -back : 0, cells);
        for (int c = 0; c < CONSOLE_COLS; c++)
            text[c] = (char)cells[c];
        CHECK(sscanf(text, "%d %d %d %n", &before, &line, &after, &end) == 3 &&
                  end == CONSOLE_COLS && before == after && (before == 0 || before == 1) &&
                  line == next[before],
              "line %d is \"%s\"", i, text);
        next[before]++;
    }
}

/* Two threads print while main paints and scrolls. */
static void test_console(void)
{
    struct thread *t[2];
    printing = 2;
    console_init();
    console_use_memory();
    for (int i = 0; i < 2; i++)
        t[i] = thread_create("printer", print_lines, (void *)(intptr_t)i);
    while (printing) {
        paint();
        if (rnd(4) == 0)
            console_move_view((int)rnd(21) - 10);
        if (rnd(4) == 0)
            thread_sleep(1);
    }
    for (int i = 0; i < 2; i++)
        thread_join(t[i]);
    check_painted();
    check_lines();
}

static int compared;                            /* characters */

static void print_characters(void *arg)
{
    (void)arg;
    for (int i = 0; i < 100; i++) {
        kprintf(i % 10 == 9 ? "\n" : "x");
        printing++;
        while (compared <= i)
            thread_yield();
    }
}

/* Row by row, as the text comes. A row that is lost shows at once here, and not only until the
 * next line scrolls all of them. */
static void test_each_character(void)
{
    printing = 1;
    console_init();
    console_use_memory();
    struct thread *t = thread_create("printer", print_characters, NULL);
    for (; compared < 100; compared++) {
        while (printing == compared + 1)
            paint();
        check_painted();
    }
    thread_join(t);
}

static void print_numbers(void *arg)
{
    (void)arg;
    for (int i = 0; i < 300; i++)
        kprintf("%d\n", i);
    printing--;
}

static int first_number(void)
{
    uint16_t cells[CONSOLE_COLS];
    char text[CONSOLE_COLS + 1] = "";
    console_view_row(0, cells);
    for (int c = 0; c < CONSOLE_COLS; c++)
        text[c] = (char)cells[c];
    return atoi(text);
}

/* Who has scrolled back stays at the same text while more is printed. */
static void test_scrolled_back(void)
{
    printing = 1;
    console_init();
    console_use_memory();
    struct thread *t = thread_create("printer", print_numbers, NULL);
    while (console_kept() < 20)
        thread_yield();
    console_move_view(10);
    int first = first_number();
    while (printing) {
        int up = first < 2 || (console_view() > 2 && rnd(2)) ? -1 : 1;
        for (unsigned i = rnd(100); i > 0; i--)
            thread_yield();                     /* the printer can be anywhere in its line */
        console_move_view(up);
        int now = first_number();
        CHECK(now == first - up, "%d came first, and after one line %s %d", first,
              up > 0 ? "up" : "down", now);
        first = now;
    }
    thread_join(t);
}

/* ---------- keys for the shell ---------- */

#define KEYS (5 * SHELL_INPUT_MAX)

static int typed, taken;                        /* keys */

static char key(int i)
{
    return (char)('!' + i % 90);
}

/* The serial port has all of the keys, but not at once. */
int serial_getkey(void)
{
    return typed < KEYS && rnd(20) ? key(typed++) : -1;
}

static void take_keys(void *arg)
{
    (void)arg;
    for (; taken < KEYS; taken++) {
        char c = shell_input_next();
        CHECK(c == key(taken), "key %d is '%c'", taken, c);
        if (!quiet && rnd(100) == 0)
            thread_sleep(rnd(1000));            /* a command runs */
    }
}

/* Whether the queue is full or empty, all that comes from the serial port gets through. */
static void test_keys(void)
{
    struct thread *t = thread_create("shell", take_keys, NULL);
    int full = 0;
    while (typed < KEYS) {
        shell_input_serial();
        full |= typed - taken >= SHELL_INPUT_MAX;
        if (rnd(4) == 0)
            thread_yield();
    }
    CHECK(full, "the queue was never full");
    thread_join(t);
}

static void test_key_wakes_shell(void)
{
    quiet = 1;
    struct thread *t = thread_create("shell", take_keys, NULL);
    while (typed < KEYS) {
        thread_yield();
        CHECK(taken == typed, "a key did not wake the shell");
        shell_input(key(typed++));
    }
    thread_join(t);
}

static void expect_keys(const char *expected_keys)
{
    for (const char *k = expected_keys; *k; k++) {
        char c = shell_input_next();
        CHECK(c == *k, "key %d is %d instead of %d", (int)(k - expected_keys), c, *k);
    }
}

static void type(const char *text)
{
    while (*text)
        shell_input(*text++);
}

/* Ctrl+C is 3. The line editor sees it either way. */
static void test_ctrl_c(void)
{
    char name[SHELL_NAME_MAX];
    uint32_t since;
    type("ab\3c");
    expect_keys("ab\3c");                       /* no command runs */
    CHECK(!shell_running(name, &since), "a command runs");
    ticks += 100;
    uint32_t start = ticks;
    quiet = 1;
    shell_command_starts("a-very-long-name");
    CHECK(shell_running(name, &since) && since >= start && strcmp(name, "a-very-long-nam") == 0,
          "\"%s\" runs", name);
    CHECK(!thread_stopped(), "the command should stop before Ctrl+C");
    type("ab\3c");
    CHECK(thread_stopped(), "Ctrl+C does not ask the command to stop");
    shell_command_ended();
    CHECK(!thread_stopped(), "Ctrl+C is still there after the command");
    expect_keys("\3c");
    CHECK(!shell_running(name, &since), "a command still runs");
    for (int i = 0; i < SHELL_INPUT_MAX + 10; i++)
        shell_input(key(i));                    /* the last ones have no room */
    for (int i = 0; i < SHELL_INPUT_MAX; i++)
        CHECK(shell_input_next() == key(i), "key %d of a full queue", i);
    type("z");
    expect_keys("z");
}

/* ---------- mistakes that must panic ---------- */

static void test_wrong_order(void)
{
    expected = "Locks in the wrong order\n"
               "The thread \"main\" holds \"inner\" and asked for \"outer\".";
    mutex_lock(&inner);
    mutex_lock(&outer);
}

static void test_locked_twice(void)
{
    expected = "Locks in the wrong order\n"
               "The thread \"main\" holds \"outer\" and asked for \"outer\".";
    mutex_lock(&outer);
    mutex_lock(&outer);
}

static void hold_and_sleep(void *arg)
{
    (void)arg;
    MUTEX_HOLD(&outer);
    thread_sleep(5);
}

/* When this returns, another thread holds outer and sleeps. */
static void let_another_hold(void)
{
    quiet = 1;                                  /* or it could be over already */
    thread_create("holder", hold_and_sleep, NULL);
    thread_sleep(2);
}

static void test_unlocked_by_another(void)
{
    expected = "A thread unlocked a lock that is not its last one\n"
               "\"main\" unlocked \"outer\" and holds \"none\".";
    let_another_hold();
    mutex_unlock(&outer);
}

static void test_unlocked_in_wrong_order(void)
{
    expected = "A thread unlocked a lock that is not its last one\n"
               "\"main\" unlocked \"outer\" and holds \"inner\".";
    mutex_lock(&outer);
    mutex_lock(&inner);
    mutex_unlock(&outer);
}

static void test_put_too_often(void)
{
    expected = "An object was put back more often than it was held";
    struct thing *t = &things[0];
    object_init(&t->object, &thing_type);
    object_put(&t->object);
    object_put(&t->object);
}

static void test_set_without_reserve(void)
{
    expected = "A handle is set that is not reserved";
    object_init(&things[0].object, &thing_type);
    handle_set(&handles, 0, &things[0].object);
}

static void test_close_all_with_interrupts_off(void)
{
    expected = "The handles of a table are closed with interrupts off";
    irq_disable();
    handle_close_all(&handles);
}

static void end_with_lock(void *arg)
{
    (void)arg;
    mutex_lock(&outer);
}

static void test_exit_with_lock(void)
{
    expected = "A thread ended with a lock\n\"careless\" holds the lock \"outer\".";
    thread_join(thread_create("careless", end_with_lock, NULL));
}

static void test_join_with_lock(void)
{
    expected = "A thread waits for another with a lock\n"
               "\"main\" holds the lock \"outer\" and joins \"other\".";
    struct thread *t = thread_create("other", nothing, NULL);
    mutex_lock(&outer);
    thread_join(t);
}

static void join_itself(void *arg)
{
    (void)arg;
    thread_join(thread_current());
}

static void test_join_itself(void)
{
    expected = "A thread waits for its own end\n\"worker\" joins itself.";
    run(join_itself, 1);
}

static void locking_handler(void)
{
    mutex_lock(&outer);
}

static void test_lock_in_handler(void)
{
    expected = "An interrupt handler asked for a lock\n"
               "It interrupted \"main\" and asked for \"outer\".";
    quiet = 1;
    device = locking_handler;
    interrupt(1);
}

static void test_lock_with_interrupts_off(void)
{
    expected = "A thread waits for a lock with interrupts off\n\"main\" asked for \"outer\".";
    let_another_hold();
    irq_disable();
    mutex_lock(&outer);
}

static void test_wait_with_interrupts_on(void)
{
    expected = "A thread waits with interrupts on\n\"main\" could miss its wake-up.";
    thread_wait(&arrival);
}

/* The kernel's page tables are all there from the start: the heap's end where RAM does, 4 MiB for
 * this little RAM. */
static void test_no_new_kernel_table(void)
{
    uintptr_t start, end;
    make_ram(RAM_FRAMES);
    vmm_init();
    vmm_heap_window(&start, &end);
    CHECK(start == 0xD0000000u && end == 0xD0400000u, "the heap has %lx to %lx",
          (unsigned long)start, (unsigned long)end);
    CHECK(vmm_map(end - VMM_PAGE_SIZE, RAM_START, VMM_WRITE) == 0,
          "the heap's last page is missing");
    expected = "vmm_map: 0xd0400000 is in no part of the kernel's address space";
    vmm_map(end, RAM_START, VMM_WRITE);
}

/* What the boot loader left is read in place, so it must be in the direct map. */
static void test_boot_info_out_of_reach(void)
{
    expected = "The boot loader put its information at 0x10000000,\n"
               "where the kernel cannot read it.";
    bootinfo_init(DIRECT_MAP_SIZE);
}

static void test_boot_data_out_of_reach(void)
{
    make_ram(RAM_FRAMES);
    struct multiboot_info *info = phys_to_virt(BOOT_DATA);
    info->flags = MB_INFO_CMDLINE;
    info->cmdline = DIRECT_MAP_SIZE - 1;
    CHECK(bootinfo_init(BOOT_DATA) == info, "the information is somewhere else");
    info->cmdline = DIRECT_MAP_SIZE;
    expected = "The boot loader put the command line at 0x10000000,\n"
               "where the kernel cannot read it.";
    bootinfo_init(BOOT_DATA);
}

/* The first of these ends with the direct map, and the second one byte later. */
static void test_memory_map_out_of_reach(void)
{
    make_ram(RAM_FRAMES);
    struct multiboot_info *info = phys_to_virt(BOOT_DATA);
    info->flags = MB_INFO_MEM_MAP;
    info->mmap_addr = DIRECT_MAP_SIZE - 64;
    info->mmap_length = 64;
    bootinfo_init(BOOT_DATA);
    info->mmap_length = 65;
    expected = "The boot loader put the memory map at 0xfffffc0,\n"
               "where the kernel cannot read it.";
    bootinfo_init(BOOT_DATA);
}

static void test_module_list_out_of_reach(void)
{
    make_ram(RAM_FRAMES);
    struct multiboot_info *info = phys_to_virt(BOOT_DATA);
    info->flags = MB_INFO_MODS;
    info->mods_count = 1;
    info->mods_addr = DIRECT_MAP_SIZE;
    expected = "The boot loader put the list of modules at 0x10000000,\n"
               "where the kernel cannot read it.";
    bootinfo_init(BOOT_DATA);
}

/* One more than fit into the direct map. With a few more the size of the list would overflow. */
static void test_too_many_modules(void)
{
    make_ram(RAM_FRAMES);
    struct multiboot_info *info = phys_to_virt(BOOT_DATA);
    info->flags = MB_INFO_MODS;
    info->mods_count = DIRECT_MAP_SIZE / sizeof(struct multiboot_module) + 1;
    expected = "The boot loader reports 16777217 modules.";
    bootinfo_init(BOOT_DATA);
}

static void test_loader_name_out_of_reach(void)
{
    make_ram(RAM_FRAMES);
    struct multiboot_info *info = phys_to_virt(BOOT_DATA);
    info->flags = MB_INFO_LOADER_NAME;
    info->boot_loader_name = DIRECT_MAP_SIZE;
    expected = "The boot loader put its name at 0x10000000,\n"
               "where the kernel cannot read it.";
    bootinfo_init(BOOT_DATA);
}

static void test_module_out_of_reach(void)
{
    make_ram(RAM_FRAMES);
    struct multiboot_info *info = phys_to_virt(BOOT_DATA);
    struct multiboot_module *mods = phys_to_virt(BOOT_DATA + PMM_FRAME_SIZE);
    info->flags = MB_INFO_MODS;
    info->mods_count = 2;
    info->mods_addr = BOOT_DATA + PMM_FRAME_SIZE;
    mods[0].mod_start = 0x20000000u;            /* a module itself can be anywhere */
    mods[0].mod_end = 0x20001000u;
    bootinfo_init(BOOT_DATA);
    mods[1].string = 0x20001000u;
    expected = "The boot loader put a module's command line at 0x20001000,\n"
               "where the kernel cannot read it.";
    bootinfo_init(BOOT_DATA);
}

/* The flag for modules can be set without any, and then the list can have any address. */
static void test_no_modules(void)
{
    make_ram(RAM_FRAMES);
    struct multiboot_info *info = phys_to_virt(BOOT_DATA);
    info->flags = MB_INFO_MEMORY | MB_INFO_MODS;
    info->mods_addr = 0xFFFFFFF0u;
    bootinfo_init(BOOT_DATA);
    pmm_init(info);
    const char *error = pmm_self_test();
    CHECK(!error, "%s", error);
    CHECK(pmm_free_frames() == RAM_FRAMES, "%u page frames", pmm_free_frames());
}

/* Archives are what begins with a u here. */
static const uint8_t *unpacked;

int ustar_detect(const uint8_t *data, uint32_t size)
{
    return size && *data == 'u';
}

void ustar_unpack(const uint8_t *archive, uint32_t size)
{
    CHECK(!unpacked && ustar_detect(archive, size), "something else was unpacked");
    unpacked = archive;
}

void heap_trim(void)
{
}

/* 3 GiB of RAM and two modules, which the caller places. */
static struct multiboot_info *make_modules(struct multiboot_module **mods)
{
    make_ram(MUCH_RAM);
    struct multiboot_info *info = phys_to_virt(BOOT_DATA);
    info->flags = MB_INFO_MEMORY | MB_INFO_MODS;
    info->mods_count = 2;
    info->mods_addr = BOOT_DATA + PMM_FRAME_SIZE;
    *mods = phys_to_virt(info->mods_addr);
    return info;
}

/* A module that ends above the direct map is as good as not there: it takes no RAM, and nobody
 * reads it. Most of its memory does not exist here, so that would end the test. */
static void test_module_too_large(void)
{
    struct multiboot_module *mods;
    struct multiboot_info *info = make_modules(&mods);
    mods[0].mod_start = DIRECT_MAP_SIZE - 16 * MIB;
    mods[0].mod_end = DIRECT_MAP_SIZE + 1;
    mods[1].mod_start = RAM_START + 5 * PMM_FRAME_SIZE;
    mods[1].mod_end = mods[1].mod_start + 2 * PMM_FRAME_SIZE + 1;
    *(char *)phys_to_virt(mods[1].mod_start) = 'u';
    pmm_init(info);
    CHECK(pmm_free_frames() == MUCH_RAM - 3 && pmm_kept_module_frames() == 3,
          "%u page frames are free, %u have modules", pmm_free_frames(), pmm_kept_module_frames());
    const char *error = pmm_self_test();
    CHECK(!error, "%s", error);
    CHECK(pmm_module_frames(0) == 0 && pmm_release_module(0) == 0 && pmm_module_frames(1) == 3,
          "the modules have %u and %u page frames", pmm_module_frames(0), pmm_module_frames(1));

    /* The archive after it is unpacked all the same, and gives its memory back. */
    initrd_unpack(info, 0);
    CHECK(unpacked == phys_to_virt(mods[1].mod_start), "the archive was not unpacked");
    CHECK(pmm_free_frames() == MUCH_RAM, "%u page frames are free", pmm_free_frames());
    CHECK(pmm_release_module(1) == 0 && pmm_free_frames() == MUCH_RAM,
          "a module's memory was given back twice");

    /* If the other one is no archive, the message is about the one that is out of reach. */
    *(char *)phys_to_virt(mods[1].mod_start) = 'x';
    to_print = "Initial files: a boot module ends above 256 MiB, out of reach\n";
    initrd_unpack(info, 0);
    CHECK(!to_print, "no message about the first of two modules");

    /* Alone it gets a message. It begins in reserved memory here, which must stay reserved. */
    info->mods_count = 1;
    mods[0].mod_start = BOOT_DATA;
    pmm_init(info);
    CHECK(pmm_free_frames() == MUCH_RAM && pmm_release_module(0) == 0 &&
          pmm_free_frames() == MUCH_RAM, "%u page frames are free", pmm_free_frames());
    to_print = "Initial files: a boot module ends above 256 MiB, out of reach\n";
    initrd_unpack(info, 0);
    CHECK(!to_print, "no message about the module");
}

/* A module that ends with the direct map is kept, and the page tables get what is left. */
static void end_with_direct_map(uint32_t frames_left)
{
    struct multiboot_module *mods;
    struct multiboot_info *info = make_modules(&mods);
    info->mods_count = 1;
    mods[0].mod_start = RAM_START + frames_left * PMM_FRAME_SIZE;
    mods[0].mod_end = DIRECT_MAP_SIZE;
    pmm_init(info);
    CHECK(pmm_free_frames() == MUCH_RAM - (DIRECT_MAP_SIZE - mods[0].mod_start) / PMM_FRAME_SIZE,
          "%u page frames are free", pmm_free_frames());
    vmm_init();
}

#define TABLES ((VMM_DEVICES_END - VMM_HEAP_START) / (4 * MIB) + 2)

static void test_module_leaves_too_little(void)
{
    expected = "No RAM left below 256 MiB for the kernel's page tables.\n"
               "Boot modules, such as the initial files, take 260356 KiB of it.";
    end_with_direct_map(TABLES - 1);
}

/* Without modules it is the machine that has too little. */
static void test_too_little_ram(void)
{
    make_ram(4);
    expected = "The machine has too little RAM for the kernel's page tables.";
    vmm_init();
}

/* The self-test needs one more. */
static void test_module_leaves_no_test_page(void)
{
    end_with_direct_map(TABLES);
    expected = "No RAM left below 256 MiB for the kernel's page tables.\n"
               "Boot modules, such as the initial files, take 260352 KiB of it.";
    vmm_self_test();
}

/* A name at address 0 is none, although that address has a pointer. */
static void test_loader_name(void)
{
    make_ram(RAM_FRAMES);
    struct multiboot_info *info = phys_to_virt(BOOT_DATA);
    info->flags = MB_INFO_LOADER_NAME;
    bootinfo_init(BOOT_DATA);
    CHECK(!bootinfo_loader_name(), "a boot loader without a name has one");
    info->boot_loader_name = BOOT_DATA + sizeof(*info);
    strcpy(phys_to_virt(info->boot_loader_name), "loader");
    bootinfo_init(BOOT_DATA);
    CHECK(strcmp(bootinfo_loader_name(), "loader") == 0, "the boot loader's name is %s",
          bootinfo_loader_name());
}

/* Beyond the direct map is the heap, and below it are the programs. */
static void test_phys_to_virt_out_of_range(void)
{
    CHECK(phys_to_virt(DIRECT_MAP_SIZE - 1) == (void *)(uintptr_t)(VMM_HEAP_START - 1),
          "the direct map ends somewhere else");
    expected = "phys_to_virt: 0x10000000 is not in the direct map,\ncalled from 0x";
    phys_to_virt(DIRECT_MAP_SIZE);
}

static void test_virt_to_phys_out_of_range(void)
{
    CHECK(virt_to_phys((void *)(uintptr_t)(VMM_HEAP_START - 1)) == DIRECT_MAP_SIZE - 1,
          "the direct map ends somewhere else");
    expected = "virt_to_phys: 0xd0000000 is not in the direct map,\ncalled from 0x";
    virt_to_phys((void *)(uintptr_t)VMM_HEAP_START);
}

static void test_virt_to_phys_below(void)
{
    CHECK(virt_to_phys((void *)(uintptr_t)KERNEL_OFFSET) == 0, "the direct map begins elsewhere");
    expected = "virt_to_phys: 0xbfffffff is not in the direct map,\ncalled from 0x";
    virt_to_phys((void *)(uintptr_t)(KERNEL_OFFSET - 1));
}

/* Once the kernel panics, a mutex lets the panic through, whoever holds it, and stays as it is. */
static void test_panic_with_locks(void)
{
    let_another_hold();
    CHECK(outer.owner && outer.owner != thread_current(), "nobody holds it");
    mutex_lock(&inner);
    irq_disable();
    panicking = 1;
    mutex_lock(&outer);
    mutex_lock(&inner);
    mutex_unlock(&inner);
    mutex_unlock(&outer);
    CHECK(outer.owner != thread_current() && inner.owner == thread_current(), "a mutex changed");
}

/* seeds: how often. A mistake must panic, so its test may not come to its end. */
static const struct {
    const char *name;
    void (*run)(void);
    int seeds, must_panic;
} tests[] = {
    { "a mutex keeps threads apart", test_mutex, SEEDS, 0 },
    { "a mutex is handed to the one that waits", test_mutex_is_handed_on, 1, 0 },
    { "a device wakes a thread every time", test_device, SEEDS, 0 },
    { "a device ends the turn of a busy thread", test_device_ends_turn, 1, 0 },
    { "a turn that ends at each unlock, for tests", test_yield_always, 1, 0 },
    { "one wake-up for all that wait", test_wake_all, SEEDS, 0 },
    { "wait and wake between threads", test_wait_and_wake, SEEDS, 0 },
    { "sleep, never too short", test_sleep, SEEDS, 0 },
    { "a wait with a limit", test_limits, 1, 0 },
    { "a wait that somebody stops", test_stop, 1, 0 },
    { "one tick each, in turn", test_turns, 1, 0 },
    { "threads end and leave nothing", test_exit, 10, 0 },
    { "handles for several threads", test_handles, SEEDS, 0 },
    { "descriptors for several threads", test_descriptors, SEEDS, 0 },
    { "page frames for several threads", test_page_frames, SEEDS, 0 },
    { "page frames that are kept free", test_kept_frames, SEEDS, 0 },
    { "page tables for several threads", test_page_tables, SEEDS, 0 },
    { "device memory for several threads", test_devices, SEEDS, 0 },
    { "addresses and page frames with 3 GiB of RAM", test_much_ram, 1, 0 },
    { "the simulated paging", test_mmu, 1, 1 },
    { "a flush after the kernel's page tables changed", test_first_flush, 1, 0 },
    { "address spaces for several threads", test_spaces, 5, 0 },
    { "a new CR3 only for another address space", test_space_loads, 3, 0 },
    { "ranges in an address space", test_space_ranges, 1, 0 },
    { "an address space without memory", test_space_memory, 1, 0 },
    { "an address space while memory runs out", test_space_memory_goes, 1, 0 },
    { "memory that programs leave to the kernel", test_space_reserve, 1, 0 },
    { "an address space without low memory", test_space_low_memory, 1, 0 },
    { "copies from and to a program", test_copies, 10, 0 },
    { "strings of a program", test_strings, 1, 0 },
    { "mistakes with address spaces that panic", test_space_mistakes, 1, 0 },
    { "programs that start and end", test_programs, SEEDS, 0 },
    { "programs that nobody waits for", test_programs_left_alone, SEEDS, 0 },
    { "programs that are stopped", test_programs_stopped, SEEDS, 0 },
    { "a program that does not start", test_program_fails_to_start, SEEDS, 0 },
    { "disks for several threads", test_disks, 10, 0 },
    { "the clock for several threads", test_clock, 10, 0 },
    { "requests to main", test_requests, SEEDS, 0 },
    { "a request wakes main", test_requests_wake_main, 10, 0 },
    { "requests without an end", test_endless_requests, 10, 0 },
    { "the console, printed to and painted", test_console, SEEDS, 0 },
    { "the console, painted after each character", test_each_character, 10, 0 },
    { "the console, scrolled back", test_scrolled_back, 10, 0 },
    { "keys for the shell", test_keys, SEEDS, 0 },
    { "a key wakes the shell", test_key_wakes_shell, 1, 0 },
    { "Ctrl+C, and more keys than fit", test_ctrl_c, 1, 0 },
    { "panic: locks in the wrong order", test_wrong_order, 1, 1 },
    { "panic: a lock taken twice", test_locked_twice, 1, 1 },
    { "panic: a lock that another holds unlocked", test_unlocked_by_another, 1, 1 },
    { "panic: locks unlocked in the wrong order", test_unlocked_in_wrong_order, 1, 1 },
    { "panic: an object put back too often", test_put_too_often, 1, 1 },
    { "panic: the console put back too often", test_console_put_too_often, 1, 1 },
    { "panic: a handle set that is not reserved", test_set_without_reserve, 1, 1 },
    { "panic: a table closed with interrupts off", test_close_all_with_interrupts_off, 1, 1 },
    { "panic: a thread ends with a lock", test_exit_with_lock, 1, 1 },
    { "panic: a join with a lock", test_join_with_lock, 1, 1 },
    { "panic: a thread joins itself", test_join_itself, 1, 1 },
    { "panic: a request to main with a lock", test_request_with_lock, 1, 1 },
    { "panic: a lock in an interrupt handler", test_lock_in_handler, 1, 1 },
    { "panic: waiting for a lock with interrupts off", test_lock_with_interrupts_off, 1, 1 },
    { "panic: waiting with interrupts on", test_wait_with_interrupts_on, 1, 1 },
    { "panic: a new page table for the kernel", test_no_new_kernel_table, 1, 1 },
    { "a list of no modules", test_no_modules, 1, 0 },
    { "a module that is too large", test_module_too_large, 1, 0 },
    { "panic: a module takes the page tables' memory", test_module_leaves_too_little, 1, 1 },
    { "panic: a module leaves one page too little", test_module_leaves_no_test_page, 1, 1 },
    { "panic: too little RAM for the page tables", test_too_little_ram, 1, 1 },
    { "the boot loader's name", test_loader_name, 1, 0 },
    { "panic: the boot information out of reach", test_boot_info_out_of_reach, 1, 1 },
    { "panic: boot data out of the kernel's reach", test_boot_data_out_of_reach, 1, 1 },
    { "panic: the memory map out of reach", test_memory_map_out_of_reach, 1, 1 },
    { "panic: the list of modules out of reach", test_module_list_out_of_reach, 1, 1 },
    { "panic: too many modules", test_too_many_modules, 1, 1 },
    { "panic: the boot loader's name out of reach", test_loader_name_out_of_reach, 1, 1 },
    { "panic: a module's command line out of reach", test_module_out_of_reach, 1, 1 },
    { "panic: a pointer for RAM above the direct map", test_phys_to_virt_out_of_range, 1, 1 },
    { "panic: a physical address for the heap", test_virt_to_phys_out_of_range, 1, 1 },
    { "panic: a physical address for a program", test_virt_to_phys_below, 1, 1 },
    { "a panic gets through locks", test_panic_with_locks, 1, 0 },
};

/* Returns 1 if the test passed with this seed. */
static int passes(unsigned i)
{
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        alarm(60);
        srand(seed);
        thread_init();
        interrupts_on = 1;
        tests[i].run();
        CHECK(!tests[i].must_panic, "no panic");
        fflush(stdout);
        _exit(0);
    }
    int status;
    waitpid(pid, &status, 0);
    if (WIFSIGNALED(status))
        printf("      seed %u: ended by signal %d\n", seed, WTERMSIG(status));
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int main(void)
{
    int failed = 0;
    for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        int ok = 1;
        for (seed = 1; ok && seed <= (unsigned)tests[i].seeds; seed++)
            ok = passes(i);
        printf("%s threads: %s\n", ok ? "ok  " : "FAIL", tests[i].name);
        failed |= !ok;
    }
    printf(failed ? "threads: FAILED\n" : "threads: all tests passed\n");
    return failed;
}
