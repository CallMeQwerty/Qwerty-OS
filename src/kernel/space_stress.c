#include "kernel/space.h"
#include "arch/x86/cpu.h"
#include "drivers/timer.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "kernel/thread.h"
#include "kernel/usercopy.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* A part of the shell's threadtest command: threads that have an address space each, as programs
 * will, with different contents at the same addresses. tests/host/space_test.c tries every case;
 * this one is here for what only a CPU has: its page faults, its TLB, and ticks in the middle of a
 * copy. */

#define PROGRAMS 4u
#define PAGES    16u
#define BYTES    (PAGES * VMM_PAGE_SIZE)
#define TICKS    20u
#define AT       (0x40000000u - 8 * VMM_PAGE_SIZE)  /* the pages need two page tables */

static const char *failure;                     /* the first one, or NULL */
static volatile int first_has_pages;            /* the first program does */

static void expect(int ok, const char *what)
{
    if (!ok && !failure)
        failure = what;
}

/* Copies all pages out and in again until some ticks have passed. */
static void copy_a_lot(uint32_t number, uint32_t *mine, uint32_t *found)
{
    const uint32_t begin = timer_ticks();
    for (uint32_t round = 0; timer_ticks() - begin < TICKS; round++) {
        for (uint32_t i = 0; i < BYTES / 4; i++)
            mine[i] = (number << 28) + (round << 16) + i;
        expect(copy_out(AT, mine, BYTES) == 0, "a program's pages could not be written");
        if (round % 4 == 0)
            thread_yield();
        expect(copy_in(found, AT, BYTES) == 0, "a program's pages could not be read");
        expect(memcmp(mine, found, BYTES) == 0, "a program's pages have other contents");
    }
}

/* What a program may name, and the kernel must refuse. */
static void name_bad_addresses(uint32_t *mine, uint32_t *found)
{
    static const uintptr_t bad[] = {
        0, SPACE_START - 1, SPACE_START, AT - 1, AT + BYTES, SPACE_END - 1, SPACE_END,
        KERNEL_OFFSET, (uintptr_t)name_bad_addresses, (uintptr_t)&failure, VMM_HEAP_START,
        0xFFFFFFFFu,
    };
    char text[4];
    for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        expect(copy_in(found, bad[i], 1) == -1 && copy_out(bad[i], mine, 1) == -1 &&
               copy_string(text, bad[i], sizeof(text)) == -1, "a bad address was no error");
    expect(copy_in(found, AT + BYTES - 6, 7) == -1 && copy_out(AT + BYTES - 6, mine, 7) == -1,
           "a byte behind the last page was no error");
    expect(copy_in(found, AT, 0xFFFFFFFFu) == -1 && copy_out(AT, mine, 0u - AT) == -1,
           "a size that overflows was no error");

    memcpy(mine, "abcd", 4);
    expect(copy_out(AT, mine, 4) == 0 && space_protect(AT, 1, 0) == 0 &&
           copy_out(AT, found, 4) == -1, "a read-only page was written");
    expect(copy_in(found, AT, 4) == 0 && found[0] == mine[0], "a read-only page changed");
    expect(copy_string(text, AT, sizeof(text)) == 4, "a string without its end was one");
    expect(space_unmap(AT, 1) == 0 && copy_in(found, AT, 4) == -1, "a page is still there");
    expect(irq_enabled(), "interrupts are off after a page fault");
}

static void use_pages(uint32_t number, uint32_t *mine, uint32_t *found)
{
    if (space_map(AT, PAGES, VMM_WRITE) != 0) {
        expect(0, "no memory for a program's pages");
        return;
    }
    memset(mine, 0, BYTES);
    expect(copy_in(found, AT, BYTES) == 0 && memcmp(mine, found, BYTES) == 0,
           "new pages are not zeros");
    if (number == 0)
        first_has_pages = 1;
    copy_a_lot(number, mine, found);
    if (number == 0)
        first_has_pages = 0;
    name_bad_addresses(mine, found);
}

static void be_a_program(void *arg)
{
    struct space space;
    uint32_t *mine = kmalloc(BYTES), *found = kmalloc(BYTES);
    if (mine && found && space_create(&space) == 0) {
        thread_use_space(&space);
        use_pages((uint32_t)(uintptr_t)arg, mine, found);
        thread_use_space(NULL);
        space_destroy(&space);
    } else {
        expect(0, "no memory for an address space");
    }
    kfree(found);
    kfree(mine);
}

const char *space_stress_test(void)
{
    struct thread *program[PROGRAMS];
    uint32_t made = 0, looks = 0, word;
    failure = NULL;
    first_has_pages = 0;
    for (; made < PROGRAMS; made++) {
        program[made] = thread_create("program", be_a_program, (void *)(uintptr_t)made);
        if (!program[made]) {
            expect(0, "no memory for a thread");
            break;
        }
    }
    /* This thread has no address space, so it must not see theirs. */
    const uint32_t begin = timer_ticks();
    while (timer_ticks() - begin < TICKS) {
        thread_yield();
        looks += first_has_pages;
        expect(copy_in(&word, AT, sizeof(word)) == -1, "a thread sees a program's page");
    }
    for (uint32_t i = 0; i < made; i++)
        thread_join(program[i]);
    expect(looks > 0, "no program ran beside a thread without an address space");
    if (!failure)
        kprintf("threadtest: %u threads used the same addresses, each with its own memory\n",
                PROGRAMS);
    return failure;
}
