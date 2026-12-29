#include "arch/x86/context.h"
#include "arch/x86/cpu.h"
#include "drivers/timer.h"
#include "fs/vfs.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "kernel/mutex.h"
#include "kernel/pmm.h"
#include "kernel/request.h"
#include "kernel/space.h"
#include "kernel/thread.h"
#include "lib/kstring.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* The test behind the shell's threadtest command. Each part starts a few threads that would get
 * in each other's way without the scheduler's and the mutexes' help, and joins them. They write
 * down the first thing that went wrong and go on, so that all of them end. A lost wake-up shows
 * as a test that does not end. Without memory for a thread the test is over. */

#define WORKERS     4u
#define DIRECTORY   "/threadtest"
#define FILE_BYTES  3000u
#define BUFFER      5u
#define SHORT_LIVED 100u
#define LARGE       100000u                     /* bytes, more than the heap keeps free */

static const char *failure;                     /* the first one, or NULL */

static void expect(int ok, const char *what)
{
    if (!ok && !failure)
        failure = what;
}

struct worker {
    struct thread *thread;
    void (*entry)(void *arg);
    uint32_t number;                            /* 0, 1, 2 ... */
    uint32_t rounds;
    uint32_t rng;
};

/* xorshift32, as in heap_stress.c, with a sequence for each thread. */
static uint32_t random(struct worker *w)
{
    uint32_t x = w->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return w->rng = x;
}

/* The threads of a part need each other, so none begins before all of them exist. */
static struct wait_queue gate;
static enum { CLOSED, OPEN, CALLED_OFF } gate_state;

static void begin(void *arg)
{
    struct worker *w = arg;
    uint32_t flags = irq_save();
    while (gate_state == CLOSED)
        thread_wait(&gate);
    irq_restore(flags);
    if (gate_state == OPEN)
        w->entry(w);
}

/* Runs entry in count threads and waits until all have ended. Returns 0 if there was no memory for
 * one of them: then none ran entry. */
static int run_together(void (*entry)(void *arg), uint32_t count, uint32_t rounds)
{
    static struct worker workers[WORKERS];
    uint32_t made = 0;
    gate_state = CLOSED;
    for (; made < count; made++) {
        struct worker *w = &workers[made];
        char name[THREAD_NAME_MAX];
        ksnprintf(name, sizeof(name), "test %u", made);
        *w = (struct worker){ .entry = entry, .number = made, .rounds = rounds,
                              .rng = 0x51574552u + made };
        w->thread = thread_create(name, begin, w);
        if (!w->thread)
            break;
    }
    thread_yield();                             /* all wait at the gate now */
    gate_state = made == count ? OPEN : CALLED_OFF;
    thread_wake_all(&gate);
    for (uint32_t i = 0; i < made; i++)
        thread_join(workers[i].thread);
    return made == count;
}

static int over;                                /* no memory for a thread */

static void run(void (*entry)(void *arg), uint32_t count, uint32_t rounds)
{
    if (!over && !run_together(entry, count, rounds)) {
        over = 1;
        expect(0, "no memory for a thread");
    }
}

/* ---------- a mutex ---------- */

static struct mutex lock = MUTEX("thread test", MUTEX_TEST);
static volatile uint32_t counter;

/* Counts in two steps, with other threads in between. Without the mutex, most would be lost. */
static void count(void *arg)
{
    struct worker *w = arg;
    for (uint32_t i = 0; i < w->rounds; i++) {
        mutex_lock(&lock);
        uint32_t seen = counter;
        thread_yield();
        counter = seen + 1;
        mutex_unlock(&lock);
    }
}

/* ---------- wait and wake ---------- */

static uint32_t buffer[BUFFER], first, filled;
static struct wait_queue room, items;
static uint32_t sent, received;                 /* the sums of what went in and came out */

static void send(uint32_t value)
{
    uint32_t flags = irq_save();
    while (filled == BUFFER)
        thread_wait(&room);
    buffer[(first + filled++) % BUFFER] = value;
    sent += value;
    thread_wake_one(&items);
    irq_restore(flags);
}

static uint32_t receive(void)
{
    uint32_t flags = irq_save();
    while (filled == 0)
        thread_wait(&items);
    uint32_t value = buffer[first];
    first = (first + 1) % BUFFER;
    filled--;
    received += value;
    thread_wake_one(&room);
    irq_restore(flags);
    return value;
}

/* The threads with even numbers send as much as the others receive. */
static void pass_on(void *arg)
{
    struct worker *w = arg;
    for (uint32_t i = 0; i < w->rounds; i++) {
        if (w->number % 2)
            receive();
        else
            send(random(w));
        if (random(w) % 4 == 0)
            thread_yield();
    }
}

/* ---------- time ---------- */

static struct wait_queue nobody, somebody;

static void sleep(void *arg)
{
    struct worker *w = arg;
    for (uint32_t i = 0; i < 5; i++) {
        uint32_t ticks = 1 + random(w) % 4, start = timer_ticks();
        thread_sleep(ticks);
        expect(timer_ticks() - start >= ticks, "a thread woke up too early");
    }
    uint32_t start = timer_ticks();             /* the first tick can come at once */
    timer_sleep_ms(1000 / TIMER_HZ);
    expect(timer_ticks() - start >= 2, "timer_sleep_ms can end too early");
    if (w->number == 0)
        thread_wake_all(&somebody);
}

static void wait_with_limit(void *arg)
{
    struct worker *w = arg;
    if (w->number == 0) {
        sleep(arg);                             /* and wakes the other */
        return;
    }
    uint32_t flags = irq_save();
    expect(thread_wait_ticks(&somebody, 60 * TIMER_HZ) == 0, "a wake-up did not end a wait");
    uint32_t start = timer_ticks();
    expect(thread_wait_ticks(&nobody, 3) == -1, "a wait did not end at its limit");
    expect(timer_ticks() - start >= 3, "a wait ended before its limit");
    irq_restore(flags);
}

/* ---------- threads that never wait ---------- */

static volatile int stop;

static void compute(void *arg)
{
    struct worker *w = arg;
    while (!stop)
        expect(registers_kept(random(w), 1000), "a register changed while other threads ran");
}

/* Runs beside them. Its turn must come although nobody gives way to it. */
static void compute_or_stop(void *arg)
{
    struct worker *w = arg;
    if (w->number + 1 < WORKERS) {
        compute(arg);
        return;
    }
    uint32_t start = timer_ticks();
    for (int i = 0; i < 10; i++)
        thread_sleep(1);
    expect(timer_ticks() - start <= 10 * (WORKERS + 1), "a thread waited too long for its turn");
    stop = 1;
}

/* ---------- requests to main ---------- */

static uint32_t answers;                        /* no lock: only `main` counts */

static void answer(void *arg)
{
    expect(thread_is_main(), "a request to main ran in another thread");
    answers++;
    *(uint32_t *)arg += 1;
}

static void ask_main(void *arg)
{
    struct worker *w = arg;
    uint32_t mine = 0;
    for (uint32_t i = 0; i < w->rounds; i++) {
        request_run(answer, &mine);
        expect(mine == i + 1, "a request to main was not done in time");
    }
}

/* ---------- what the kernel shares ---------- */

static uint8_t pattern(const struct worker *w, uint32_t i)
{
    return (uint8_t)(w->number * 64 + i % 61);
}

static int holds_pattern(const struct worker *w, const uint8_t *p, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++)
        if (p[i] != pattern(w, i))
            return 0;
    return 1;
}

/* Writes a file through the heap, reads it back, renames it and removes it. */
static void use_file(struct worker *w, uint8_t *data)
{
    char path[40], renamed[40];
    ksnprintf(path, sizeof(path), DIRECTORY "/%u", w->number);
    ksnprintf(renamed, sizeof(renamed), DIRECTORY "/%u again", w->number);
    int fd = vfs_open(path, VFS_READ | VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE);
    expect(fd >= 0, "a file could not be made");
    if (fd < 0)
        return;
    for (uint32_t done = 0; done < FILE_BYTES; done += 500)
        expect(vfs_write(fd, data + done, 500) == 500, "a file could not be written");
    vfs_seek(fd, 0, VFS_SEEK_START);
    memset(data, 0, FILE_BYTES);
    expect(vfs_read(fd, data, FILE_BYTES) == (int32_t)FILE_BYTES, "a file could not be read");
    expect(holds_pattern(w, data, FILE_BYTES), "a file has the contents of another one");
    expect(vfs_close(fd) == 0, "a file could not be closed");
    expect(vfs_rename(path, renamed) == 0, "a file could not be renamed");
    expect(vfs_unlink(renamed) == 0, "a file could not be removed");
}

static void share(void *arg)
{
    struct worker *w = arg;
    for (uint32_t i = 0; i < w->rounds; i++) {
        uint32_t size = FILE_BYTES + random(w) % 20000;
        uint8_t *p = kmalloc(size);
        expect(p != NULL, "kmalloc returned NULL");
        if (!p)
            return;
        for (uint32_t k = 0; k < size; k++)
            p[k] = pattern(w, k);
        if (random(w) % 2)
            thread_yield();
        expect(holds_pattern(w, p, size), "a block of the heap changed");
        use_file(w, p);
        kfree(p);
    }
}

/* ---------- other threads at the worst moment ---------- */

/* These two run with mutex_yield_always. The heap has to map pages for each of these blocks and to
 * unmap them again, and takes the locks of the page tables and the page frames for every page. */
static void grow_heap(void *arg)
{
    struct worker *w = arg;
    struct heap_stats before, after;
    heap_get_stats(&before);
    for (uint32_t i = 0; i < 5; i++) {
        uint32_t size = LARGE + random(w) % LARGE;
        uint8_t *p = kmalloc(size);
        expect(p != NULL, "kmalloc returned NULL while other threads used the heap");
        if (!p)
            return;
        for (uint32_t k = 0; k < size; k++)
            p[k] = pattern(w, k);
        thread_yield();
        expect(holds_pattern(w, p, size), "a large block of the heap changed");
        kfree(p);
    }
    heap_get_stats(&after);
    expect(after.own_blocks == before.own_blocks && after.own_bytes == before.own_bytes,
           "the heap counts what other threads allocate as this one's");
    expect(after.others - before.others >= 10, "the heap does not count what other threads do");
}

/* What a thread leaves behind belongs to the one that joins it. */
static void *left;

static void leave_block(void *arg)
{
    (void)arg;
    left = kmalloc(1000);
}

static void take_over_block(void)
{
    struct heap_stats before, after;
    heap_get_stats(&before);
    run(leave_block, 1, 0);
    heap_get_stats(&after);
    expect(over || (left && after.own_blocks == before.own_blocks + 1 &&
                    after.own_bytes >= before.own_bytes + 1000 && after.others == before.others),
           "the heap lost count of what a thread had when it ended");
    kfree(left);
    left = NULL;
}

/* The console takes a lock for every character. The smoke test looks if the lines are whole. */
static void print(void *arg)
{
    struct worker *w = arg;
    kprintf("threadtest: thread %u of %u wrote and read %u files, %u bytes each\n", w->number + 1,
            WORKERS, w->rounds, FILE_BYTES);
}

/* ---------- the test ---------- */

static void end_at_once(void *arg)
{
    (void)arg;
}

/* Without memory for the last thread, which receives, one that sends would wait for ever. */
static void run_out_of_memory(uint32_t rounds)
{
    heap_fail_after(WORKERS - 1);               /* a thread takes one block */
    int ran = run_together(pass_on, WORKERS, rounds);
    heap_fail_after(-1);
    expect(!ran, "a thread started without memory");
}

int thread_stress_test(uint32_t rounds)
{
    struct heap_stats before, after;
    heap_check();
    heap_trim();
    heap_get_stats(&before);
    uint32_t frames = pmm_free_frames();
    failure = NULL;
    over = 0;

    counter = 0;
    run(count, WORKERS, rounds);
    expect(counter == WORKERS * rounds, "a lock did not keep the threads apart");
    if (!over)
        kprintf("threadtest: %u threads counted to %u\n", WORKERS, counter);

    sent = received = 0;
    run_out_of_memory(rounds);
    run(pass_on, WORKERS, rounds);
    expect(sent == received && filled == 0, "something was lost on the way to another thread");
    run(sleep, WORKERS, 0);
    run(wait_with_limit, 2, 0);

    stop = 0;
    run(compute_or_stop, WORKERS, 0);

    answers = 0;
    run(ask_main, WORKERS, rounds);
    expect(answers == WORKERS * rounds, "a request to main was lost");

    const char *space_failure = space_stress_test();
    expect(!space_failure, space_failure);

    int made = vfs_mkdir(DIRECTORY);
    expect(made == 0, "the directory " DIRECTORY " could not be made");
    if (made == 0) {
        run(share, WORKERS, rounds);
        mutex_yield_always(1);
        run(grow_heap, WORKERS, rounds);
        run(print, WORKERS, rounds);
        mutex_yield_always(0);
        expect(vfs_rmdir(DIRECTORY) == 0, "the directory " DIRECTORY " is not empty");
    }

    for (uint32_t i = 0; i < SHORT_LIVED; i++)
        run(end_at_once, 1, 0);
    take_over_block();

    heap_check();
    heap_trim();
    uint32_t frames_now = pmm_free_frames();
    heap_get_stats(&after);
    expect(after.own_bytes == before.own_bytes && after.own_blocks == before.own_blocks,
           "the heap holds more than before");
    expect(after.others != before.others ||
               frames_now + after.size / PMM_FRAME_SIZE == frames + before.size / PMM_FRAME_SIZE,
           "page frames are missing");
    if (failure) {
        kprintf("threadtest: FAILED: %s\n", failure);
        return -1;
    }
    kprintf("threadtest: passed\n");
    return 0;
}
