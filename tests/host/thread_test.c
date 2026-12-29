/* Runs the scheduler and the mutexes, src/kernel/thread.c and mutex.c, on the host. The threads
 * are contexts of the C library, and interrupts come at random wherever the kernel turns them on,
 * which is far more often than in QEMU, and in another order with every seed.
 *
 * Each test runs in a process of its own, because the scheduler has no way to start over. */
#include "arch/x86/boot.h"
#include "arch/x86/context.h"
#include "arch/x86/cpu.h"
#include "drivers/timer.h"
#include "kernel/heap.h"
#include "kernel/kstack.h"
#include "kernel/mutex.h"
#include "kernel/panic.h"
#include "kernel/thread.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

#define SEEDS      60
#define WORKERS    5
#define ROUNDS     300
#define HOST_STACK (256 * 1024)                 /* the C library needs more than the kernel */

static unsigned seed;

#define CHECK(ok, ...)                                          \
    do {                                                        \
        if (!(ok)) {                                            \
            printf("      seed %u, line %d: ", seed, __LINE__); \
            printf(__VA_ARGS__);                                \
            printf("\n");                                       \
            fflush(stdout);                                     \
            _exit(1);                                           \
        }                                                       \
    } while (0)

static unsigned rnd(unsigned n)
{
    return (unsigned)rand() % n;
}

/* ---------- the machine ---------- */

const char boot_stack_guard[1], boot_stack[KSTACK_SIZE], boot_stack_end[1];

static int interrupts_on;
static int quiet;                               /* no interrupts but those that a test asks for */
static uint32_t ticks;
static unsigned halts;                          /* in a row, with nothing else to run */
static void (*device)(void);                    /* its interrupt handler, or NULL */

uint32_t timer_ticks(void)
{
    return ticks;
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

/* Interrupts can come here. */
static void anything(void)
{
    if (!quiet && rnd(8) == 0)
        interrupt(device && rnd(2));
}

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
    c->stack = malloc(HOST_STACK);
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

static int allocations, stacks;

void *kzalloc(size_t size)
{
    allocations++;
    return calloc(1, size);
}

void kfree(void *p)
{
    if (p)
        allocations--;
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
            free(contexts[i].stack);
            contexts[i].stack = NULL;
        }
    }
    free((void *)stack);
}

/* ---------- panics ---------- */

static const char *expected;                    /* how the panic that has to come begins */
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
    CHECK(strcmp(text, expected) == 0, "panic: %s\n      expected: %s", text, expected);
    fflush(stdout);
    _exit(0);
}

/* ---------- tests ---------- */

static void run(void (*entry)(void *arg), int count)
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
            int r = thread_wait_ticks(&arrival, limit);
            irq_restore(flags);
            uint32_t passed = ticks - start;
            if (limit != (uint32_t)after)       /* both at once can go either way */
                CHECK(r == (limit < (uint32_t)after ? -1 : 0), "%d, limit %u, woken after %d", r,
                      limit, after);
            CHECK(passed == (limit < (uint32_t)after ? limit : (uint32_t)after), "%u ticks", passed);
            CHECK(!arrival.first && !arrival.last, "a thread is still in the queue");
            thread_join(t);
        }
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

static void test_unlocked_by_another(void)
{
    expected = "A thread unlocked a lock that is not its last one\n"
               "\"main\" unlocked \"outer\" and holds \"none\".";
    thread_create("holder", hold_and_sleep, NULL);
    thread_sleep(2);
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
    thread_create("holder", hold_and_sleep, NULL);
    thread_sleep(2);
    irq_disable();
    mutex_lock(&outer);
}

static void test_wait_with_interrupts_on(void)
{
    expected = "A thread waits with interrupts on\n\"main\" could miss its wake-up.";
    thread_wait(&arrival);
}

/* Once the kernel panics, a mutex lets the panic through, whoever holds it, and stays as it is. */
static void test_panic_with_locks(void)
{
    thread_create("holder", hold_and_sleep, NULL);
    thread_sleep(2);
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
    { "wait and wake between threads", test_wait_and_wake, SEEDS, 0 },
    { "sleep, never too short", test_sleep, SEEDS, 0 },
    { "a wait with a limit", test_limits, 1, 0 },
    { "one tick each, in turn", test_turns, 1, 0 },
    { "threads end and leave nothing", test_exit, 10, 0 },
    { "panic: locks in the wrong order", test_wrong_order, 1, 1 },
    { "panic: a lock taken twice", test_locked_twice, 1, 1 },
    { "panic: a lock that another holds unlocked", test_unlocked_by_another, 1, 1 },
    { "panic: locks unlocked in the wrong order", test_unlocked_in_wrong_order, 1, 1 },
    { "panic: a thread ends with a lock", test_exit_with_lock, 1, 1 },
    { "panic: a join with a lock", test_join_with_lock, 1, 1 },
    { "panic: a lock in an interrupt handler", test_lock_in_handler, 1, 1 },
    { "panic: waiting for a lock with interrupts off", test_lock_with_interrupts_off, 1, 1 },
    { "panic: waiting with interrupts on", test_wait_with_interrupts_on, 1, 1 },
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
