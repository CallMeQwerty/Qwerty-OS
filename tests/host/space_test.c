/* The address spaces of programs, src/kernel/space.c, and the copies from and to them, usercopy.c,
 * on the machine of thread_test.c. The kernel's pointers must be above KERNEL_OFFSET, as they are
 * in the kernel. Here that holds for local variables, but not for static ones. */
#include "thread_test.h"
#include "arch/x86/boot.h"
#include "arch/x86/cpu.h"
#include "arch/x86/paging.h"
#include "kernel/mutex.h"
#include "kernel/phys.h"
#include "kernel/pmm.h"
#include "kernel/space.h"
#include "kernel/thread.h"
#include "kernel/usercopy.h"
#include "kernel/vmm.h"
#include "mmu.h"

#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>

#define PAGE  VMM_PAGE_SIZE
#define FRAMES 200u                             /* enough RAM for most tests */

static void start(uint32_t frames)
{
    make_ram(frames);
    vmm_init();
}

static struct space space;                      /* for the tests with one thread */

static void start_in_space(uint32_t frames)
{
    start(frames);
    CHECK(space_create(&space) == 0, "no address space");
    thread_use_space(&space);
}

static uint32_t *entry_of(const struct space *s, uintptr_t page)
{
    uint32_t pde = ((uint32_t *)phys_to_virt(s->directory))[pde_index(page)];
    return pde & PG_PRESENT ? (uint32_t *)phys_to_virt(pde & PG_ADDR) + pte_index(page) : NULL;
}

static int is_mapped(uintptr_t page)
{
    const uint32_t *pte = entry_of(&space, page);
    return pte && (*pte & PG_PRESENT);
}

/* ---------- the simulated CPU ---------- */

/* The other tests rely on it: a flush that is missing must show. */
void test_mmu(void)
{
    start(FRAMES);
    const uint32_t directory = pmm_alloc_low_frame(), table = pmm_alloc_low_frame();
    const uint32_t frame[2] = { pmm_alloc_frame(), pmm_alloc_frame() };
    uint32_t *pte = (uint32_t *)phys_to_virt(table) + pte_index(SPACE_START);
    volatile uint32_t *p = (volatile uint32_t *)SPACE_START;
    memset(phys_to_virt(directory), 0, PAGE);
    memset(phys_to_virt(table), 0, PAGE);
    ((uint32_t *)phys_to_virt(directory))[pde_index(SPACE_START)] =
        table | PG_PRESENT | PG_WRITE | PG_USER;
    for (uint32_t i = 0; i < 2; i++)
        *(uint32_t *)phys_to_virt(frame[i]) = 100 + i;

    *pte = frame[0] | PG_PRESENT | PG_WRITE | PG_USER;
    irq_disable();
    write_cr3(directory);
    irq_enable();
    CHECK(*p == 100 && (*pte & PG_ACCESSED), "the page is not there");
    *pte = frame[1] | PG_PRESENT | PG_USER;
    CHECK(*p == 100, "a page changed without a flush");
    *p = 102;
    CHECK(*(uint32_t *)phys_to_virt(frame[0]) == 102, "a write went somewhere else");
    invlpg(SPACE_START + 5);
    CHECK(*p == 101, "the flush did nothing");
    *pte = frame[0] | PG_PRESENT | PG_USER;
    write_cr3(read_cr3());
    CHECK(*p == 102, "a new CR3 did not flush");
    expected = "Page fault\nAddress 0x400000: write";
    *p = 103;
    CHECK(0, "a write to a read-only page");
}

/* vmm_init takes pages away that boot.asm mapped, and makes others read-only. The CPU may have used
 * all of them before. */
void test_first_flush(void)
{
    make_ram(FRAMES);
    for (uint32_t i = 0; i < PG_ENTRIES; i++)
        low_table[i] = i * PAGE | PG_PRESENT | PG_WRITE;
    for (uint32_t i = 0; i < DIRECT_MAP_SIZE / PG_LARGE_SIZE; i++)
        page_directory[pde_index(KERNEL_OFFSET) + i] =
            i * PG_LARGE_SIZE | PG_PRESENT | PG_WRITE | (i ? PG_LARGE : 0);
    write_cr3(read_cr3());
    vmm_init();
    CHECK(!low_table[0] && !page_directory[pde_index(KERNEL_OFFSET) + 1], "nothing was taken away");
    /* thread_test.c has one page of the kernel's code, right below the guard page. */
    CHECK(!(low_table[pte_index((uintptr_t)boot_stack_guard) - 1] & PG_WRITE),
          "the kernel can be written");
    CHECK(mmu_kernel_is_flushed(), "the CPU may still use pages as they were before");
}

/* ---------- several spaces ---------- */

/* At the start, over a boundary between two page tables, and at the end. */
static const struct { uintptr_t start; uint32_t pages; } parts[] = {
    { SPACE_START, 2 }, { 0x40000000u - PAGE, 2 }, { SPACE_END - 2 * PAGE, 2 },
};
#define PARTS (sizeof(parts) / sizeof(parts[0]))

static void fill(uint8_t *buffer, uint32_t size, uint32_t with)
{
    for (uint32_t i = 0; i < size; i++)
        buffer[i] = (uint8_t)(with * 31 + i * 7 + i / 256);
}

/* Every thread has other contents at the same addresses, and gets the frames of others. */
static void live_in_a_space(void *arg)
{
    const uint32_t number = (uint32_t)(intptr_t)arg;
    uint8_t mine[2 * PAGE], found[2 * PAGE];
    for (uint32_t round = 0; round < 2; round++) {
        struct space s;
        CHECK(space_create(&s) == 0, "no address space");
        thread_use_space(&s);
        for (uint32_t i = 0; i < PARTS; i++) {
            const uint32_t size = parts[i].pages * PAGE;
            CHECK(space_map(parts[i].start, parts[i].pages, i % 2 ? 0 : VMM_WRITE) == 0,
                  "part %u is not mapped", i);
            CHECK(copy_in(found, parts[i].start, size) == 0, "part %u cannot be read", i);
            for (uint32_t j = 0; j < size; j++)
                CHECK(!found[j], "byte %u of part %u is not 0", j, i);
            CHECK(space_protect(parts[i].start, parts[i].pages, VMM_WRITE) == 0,
                  "part %u is not writable", i);
            fill(mine, size, number * 16 + round * 4 + i);
            CHECK(copy_out(parts[i].start, mine, size) == 0, "part %u cannot be written", i);
        }
        CHECK(s.frames == 1 + 4 + 6, "the space has %u page frames", s.frames);
        for (uint32_t i = 0; i < PARTS; i++) {
            const uint32_t size = parts[i].pages * PAGE;
            thread_yield();
            fill(mine, size, number * 16 + round * 4 + i);
            CHECK(copy_in(found, parts[i].start, size) == 0 && memcmp(mine, found, size) == 0,
                  "part %u has other contents", i);
            if (rnd(2))
                CHECK(space_unmap(parts[i].start, parts[i].pages) == 0, "part %u stays", i);
        }
        CHECK(thread_space() == &s, "the thread has another space");
        thread_use_space(NULL);
        CHECK(read_cr3() == vmm_directory(), "a page directory without a space");
        space_destroy(&s);
    }
}

void test_spaces(void)
{
    start(seed % 4 ? FRAMES : MUCH_RAM);
    const uint32_t free = pmm_free_frames();
    run(live_in_a_space, 3);
    CHECK(pmm_free_frames() == free, "%d page frames are lost", (int)(free - pmm_free_frames()));
}

/* ---------- when CR3 changes ---------- */

static int stop;

static void just_run(void *arg)
{
    (void)arg;
    CHECK(!thread_space(), "a new thread has a space");
    for (int i = 0; i < 200; i++) {
        CHECK(read_cr3() == vmm_directory(), "a thread has another one's page directory");
        thread_yield();
    }
}

static void run_in_space(void *arg)
{
    const uint32_t mine = (uint32_t)(intptr_t)arg;
    uint32_t found;
    thread_use_space(&space);
    while (!stop) {
        CHECK(copy_in(&found, SPACE_START, 4) == 0 && found == mine, "the page has %u", found);
        thread_yield();
    }
    thread_use_space(NULL);
}

/* Threads without a space never see one, and do not pay for a new CR3 among themselves. */
void test_space_loads(void)
{
    start_in_space(FRAMES);
    const uint32_t value = 77;
    CHECK(space_map(SPACE_START, 1, VMM_WRITE) == 0 && copy_out(SPACE_START, &value, 4) == 0,
          "no page");
    run(just_run, 1);                           /* started by a thread that has one */
    CHECK(space.threads == 1, "%u threads use the space", space.threads);
    thread_use_space(NULL);
    const unsigned before = mmu_loads;
    run(just_run, WORKERS);
    CHECK(mmu_loads == before, "CR3 was written %u times for nothing", mmu_loads - before);
    struct thread *t = thread_create("program", run_in_space, (void *)(intptr_t)value);
    run(just_run, WORKERS);
    stop = 1;
    thread_join(t);
    CHECK(mmu_loads > before + 100, "CR3 was written %u times", mmu_loads - before);
    CHECK(space.threads == 0, "%u threads use the space", space.threads);
    space_destroy(&space);
}

/* ---------- ranges ---------- */

void test_space_ranges(void)
{
    static const struct { uintptr_t start; uint32_t pages; } bad[] = {
        { SPACE_START + 1, 1 }, { SPACE_START - PAGE, 1 }, { SPACE_START - PAGE, 2 }, { 0, 1 },
        { SPACE_END, 1 }, { SPACE_END - PAGE, 2 }, { KERNEL_OFFSET, 1 }, { KERNEL_OFFSET + PAGE, 0 },
        { 0xFFFFF000u, 1 }, { 0xFFFFF000u, 2 }, { SPACE_START, 0xBFBFFu + 1 },
        { SPACE_START, 0x100000u }, { SPACE_START, UINT32_MAX }, { SPACE_START + PAGE, 0xFFFFFu },
    };
    start_in_space(FRAMES);
    const uint32_t frames = pmm_free_frames();
    for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(space_map(bad[i].start, bad[i].pages, VMM_WRITE) == -1 &&
              space_unmap(bad[i].start, bad[i].pages) == -1 &&
              space_protect(bad[i].start, bad[i].pages, VMM_WRITE) == -1,
              "range %u is allowed", i);
    CHECK(space_map(SPACE_START, 0, 0) == 0 && space_unmap(SPACE_END, 0) == 0 &&
          space_protect(SPACE_START, 0, 0) == 0, "no pages are a mistake");
    CHECK(pmm_free_frames() == frames && space.frames == 1, "a refused range took page frames");

    /* The first and the last page there are, and all or nothing. */
    CHECK(space_map(SPACE_START, 1, 0) == 0 && space_map(SPACE_END - PAGE, 1, VMM_WRITE) == 0 &&
          space_map(SPACE_START + 3 * PAGE, 1, VMM_WRITE) == 0, "a page is not mapped");
    const uint32_t some = pmm_free_frames();
    CHECK(space_map(SPACE_START + PAGE, 3, VMM_WRITE) == -1 && !is_mapped(SPACE_START + PAGE) &&
          !is_mapped(SPACE_START + 2 * PAGE), "pages before one that was there are mapped");
    CHECK(space_unmap(SPACE_START, 2) == -1 && is_mapped(SPACE_START),
          "a page before one that was missing is gone");
    CHECK(space_protect(SPACE_START, 2, VMM_WRITE) == -1 &&
          !(*entry_of(&space, SPACE_START) & PG_WRITE),
          "a page before one that was missing is writable");
    CHECK(pmm_free_frames() == some && space.frames == 1 + 2 + 3, "a refused range changed something");

    /* Read-only and back, each time after the page was used. */
    uint32_t value = 5;
    CHECK(copy_out(SPACE_START, &value, 4) == -1, "a read-only page was written");
    CHECK(copy_in(&value, SPACE_START, 4) == 0 && value == 0, "a read-only page is not zeros");
    value = 5;
    CHECK(space_protect(SPACE_START, 1, VMM_WRITE) == 0 && copy_out(SPACE_START, &value, 4) == 0,
          "a page did not become writable");
    CHECK(space_protect(SPACE_START, 1, 0) == 0 && copy_out(SPACE_START, &value, 4) == -1 &&
          copy_in(&value, SPACE_START, 4) == 0 && value == 5, "a page did not become read-only");
    CHECK(space_unmap(SPACE_START, 1) == 0 && copy_in(&value, SPACE_START, 4) == -1,
          "a page is still there");
    thread_use_space(NULL);
    space_destroy(&space);
    CHECK(pmm_free_frames() == frames + 1, "page frames are lost");
}

/* ---------- too little memory ---------- */

/* What the mappings below cost: two page tables and four pages. */
#define COST 6u

static void take_all_but(uint32_t frames)
{
    while (pmm_free_frames() > frames)
        CHECK(pmm_alloc_frame(), "no page frame");
}

void test_space_memory(void)
{
    /* As many frames as it takes, fewer, and none. */
    start_in_space(FRAMES);
    const uintptr_t at = 0x40000000u - 2 * PAGE;
    for (uint32_t left = 2 * COST; left-- > 0;) {
        take_all_but(left);
        const uint32_t frames = space.frames;
        const int result = space_map(at, 4, VMM_WRITE);
        CHECK(result == (left >= COST ? 0 : -1), "with %u page frames: %d", left, result);
        if (result == 0)
            CHECK(space_unmap(at, 4) == 0, "the pages stay");
        else
            CHECK(pmm_free_frames() == left && space.frames == frames, "a page frame is lost");
        thread_use_space(NULL);                 /* without the page tables of this round */
        space_destroy(&space);
        CHECK(space_create(&space) == 0, "no address space");
        thread_use_space(&space);
    }
    take_all_but(0);
    struct space none;
    CHECK(space_create(&none) == -1, "an address space from nothing");
}

/* Another thread can take frames after the look at how many are free. pmm_keep_free is as good:
 * those that it keeps count as free. */
void test_space_memory_goes(void)
{
    start_in_space(FRAMES);
    const uintptr_t at = 0x40000000u - 2 * PAGE;
    const uint32_t free = pmm_free_frames();
    for (uint32_t left = 0; left < COST; left++) {
        pmm_keep_free(free - left);
        CHECK(space_map(at, 4, VMM_WRITE) == -1, "mapped with %u page frames", left);
        pmm_keep_free(0);
        for (uint32_t i = 0; i < 4; i++)
            CHECK(!is_mapped(at + i * PAGE), "page %u is mapped", i);
        CHECK(free - pmm_free_frames() == space.frames - 1 && space.frames <= 3,
              "the space has %u page frames", space.frames);
        thread_use_space(NULL);
        space_destroy(&space);
        CHECK(space_create(&space) == 0 && pmm_free_frames() == free, "a page frame is lost");
        thread_use_space(&space);
    }
}

/* Programs leave some memory to the kernel, with the page tables that stay behind. */
void test_space_reserve(void)
{
    const uint32_t kept = 20;
    const uintptr_t at = 0x40000000u - 2 * PAGE;
    struct space none;
    start_in_space(FRAMES);
    pmm_keep_from_programs(kept);
    take_all_but(kept + COST);
    CHECK(pmm_free_program_frames() == COST, "%u page frames", pmm_free_program_frames());
    CHECK(space_map(at, 5, VMM_WRITE) == -1 && pmm_free_program_frames() == COST,
          "a program has more than its part");
    CHECK(space_map(at, 4, VMM_WRITE) == 0 && pmm_free_frames() == kept, "less than its part");
    CHECK(space_map(SPACE_START, 1, VMM_WRITE) == -1 && space_create(&none) == -1 &&
          pmm_free_frames() == kept, "a program has a part of the kernel's memory");
    CHECK(space_unmap(at, 4) == 0 && space_map(0x60000000u, 3, VMM_WRITE) == 0 &&
          space_map(0x70000000u, 1, VMM_WRITE) == -1 && pmm_free_frames() == kept,
          "page tables do not count");
    for (uint32_t i = 0; i < kept; i++)
        CHECK(i % 2 ? pmm_alloc_frame() : pmm_alloc_low_frame(), "the kernel gets no page frame");
    CHECK(pmm_free_frames() == 0 && pmm_free_program_frames() == 0, "page frames from nowhere");
}

/* Page tables and directories have to be in the direct map. That can be full while there is a lot
 * of other RAM. */
void test_space_low_memory(void)
{
    start_in_space(MUCH_RAM);
    struct space none;
    CHECK(space_map(SPACE_START, 1, VMM_WRITE) == 0, "no page");
    CHECK((*entry_of(&space, SPACE_START) & PG_ADDR) >= DIRECT_MAP_SIZE, "a page from low RAM");
    const uint32_t frame = pmm_alloc_low_frame();
    while (pmm_alloc_low_frame())
        ;
    const uint32_t free = pmm_free_frames();
    CHECK(space_create(&none) == -1, "a page directory above the direct map");
    CHECK(space_map(0x40000000u, 1, VMM_WRITE) == -1 && pmm_free_frames() == free &&
          space.frames == 3, "a page table above the direct map");
    CHECK(space_map(SPACE_START + PAGE, 1, VMM_WRITE) == 0, "no page where there is a page table");
    CHECK(pmm_free_frame(frame) == 0 && space_map(0x40000000u, 1, VMM_WRITE) == 0,
          "no page table from the last low frame");

    /* Far more than there is must fail before anything is taken and cleared. */
    const uint32_t before = pmm_free_frames();
    CHECK(space_map(0x50000000u, before + 1, 0) == -1 && pmm_free_frames() == before,
          "a mapping of more than all RAM took some");
}

/* ---------- copies ---------- */

/* Pages of the test's own behind the end of a program's addresses, and at the start of the
 * kernel's: a copy that does not check them would work, as it does in ring 0. */
static void map_forbidden(void)
{
    void *p = (void *)SPACE_END;
    CHECK(mmap(p, 2 * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
               -1, 0) == p, "this process has something else at %p", p);
    memset(p, 'k', 2 * PAGE);
}

static void check_forbidden(void)
{
    for (const char *p = (const char *)SPACE_END; p < (const char *)SPACE_END + 2 * PAGE; p++)
        CHECK(*p == 'k', "a copy wrote to %p", (const void *)p);
}

void test_copies(void)
{
    start_in_space(FRAMES);
    map_forbidden();
    const uintptr_t at = SPACE_START + 8 * PAGE, last = SPACE_END - PAGE;
    uint8_t data[2 * PAGE + 16], found[2 * PAGE + 16];
    CHECK(space_map(at, 2, VMM_WRITE) == 0 && space_map(at + 3 * PAGE, 1, 0) == 0 &&
          space_map(last, 1, VMM_WRITE) == 0, "no pages");

    /* Every alignment of both sides, and every rest of a word. */
    for (uint32_t i = 0; i < 300; i++) {
        const uint32_t size = i < 64 ? i % 16 : rnd(PAGE + 8), to = rnd(PAGE - 8), side = i % 8;
        fill(data, sizeof(data), i);
        memset(found, 0xEE, sizeof(found));
        CHECK(copy_out(at + to, data + side, size) == 0 &&
              copy_in(found + 8 - side, at + to, size) == 0, "a copy of %u bytes failed", size);
        CHECK(memcmp(found + 8 - side, data + side, size) == 0, "%u bytes changed", size);
        CHECK(found[7 - side] == 0xEE && found[8 - side + size] == 0xEE, "a copy went too far");
    }

    /* A page that is missing or read-only, from its first byte to its last. */
    for (uint32_t i = 1; i < 40; i++) {
        CHECK(copy_in(found, at + 2 * PAGE - i, i) == 0 &&
              copy_out(at + 2 * PAGE - i, data, i) == 0, "the last %u bytes", i);
        CHECK(copy_in(found, at + 2 * PAGE - i, i + 1) == -1 &&
              copy_out(at + 2 * PAGE - i, data, i + 1) == -1, "a byte of the missing page after %u", i);
        CHECK(copy_in(found, at - i, i + 1) == -1 && copy_out(at - i, data, i + 1) == -1,
              "bytes of the missing page before");
        CHECK(copy_in(found, at + 3 * PAGE + i, i) == 0 &&
              copy_out(at + 3 * PAGE + i, data, i) == -1, "%u bytes of a read-only page", i);
        CHECK(copy_in(found, SPACE_END - i, i) == 0 && copy_out(SPACE_END - i, data, i) == 0 &&
              copy_in(found, SPACE_END - i, i + 1) == -1 &&
              copy_out(SPACE_END - i, data, i + 1) == -1, "%u bytes before the end", i);
    }

    /* Nothing is copied before the range is known to be right. */
    fill(data, sizeof(data), 1);
    memset((void *)last, 0, PAGE);
    CHECK(copy_out(last, data, PAGE + 1) == -1 && !*(volatile char *)last,
          "a range that goes too far was begun");

    static const uintptr_t bad[] = { 0, 1, PAGE, SPACE_START - 1, SPACE_END, SPACE_END + 5,
                                     KERNEL_OFFSET - 1, KERNEL_OFFSET, KERNEL_OFFSET + 100,
                                     0xFFFFFFFFu };
    static const uint32_t sizes[] = { 1, 4, 100, 0x40000000u, 0x7FFFFFFFu, 0xFFFFFFFFu };
    for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        for (uint32_t j = 0; j < sizeof(sizes) / sizeof(sizes[0]); j++)
            CHECK(copy_in(found, bad[i], sizes[j]) == -1 && copy_out(bad[i], data, sizes[j]) == -1,
                  "%u bytes at %lx", sizes[j], (unsigned long)bad[i]);
        CHECK(copy_in(NULL, bad[i], 0) == 0 && copy_out(bad[i], NULL, 0) == 0,
              "no bytes at %lx are a mistake", (unsigned long)bad[i]);
    }
    CHECK(copy_in(found, at, 0xFFFFFFFFu) == -1 && copy_out(at, data, 0xFFFFFFFFu - 4) == -1,
          "a size that overflows");
    check_forbidden();
}

void test_strings(void)
{
    start_in_space(FRAMES);
    map_forbidden();
    const uintptr_t at = SPACE_START, end = at + PAGE, last = SPACE_END - PAGE;
    char text[256], found[300];
    CHECK(space_map(at, 1, VMM_WRITE) == 0 && space_map(last, 1, VMM_WRITE) == 0, "no pages");
    memset((void *)at, 'x', PAGE);
    memset((void *)last, 'x', PAGE);
    for (uint32_t length = 0; length < 200; length++) {
        for (uint32_t i = 0; i < length; i++)
            text[i] = (char)('a' + i % 26);
        text[length] = 0;
        /* It ends right before a page that is missing, and before the end of all. */
        const uintptr_t place = (length % 2 ? SPACE_END : end) - length - 1;
        CHECK(copy_out(place, text, length + 1) == 0, "no string");
        memset(found, '#', sizeof(found));
        CHECK(copy_string(found, place, 256) == (int32_t)length && strcmp(found, text) == 0,
              "a string of %u bytes", length);
        CHECK(copy_string(found, place, length + 1) == (int32_t)length, "it fits exactly");
        memset(found, '#', sizeof(found));
        CHECK(copy_string(found, place, length) == (int32_t)length &&
              memcmp(found, text, length) == 0 && found[length] == '#',
              "a string of %u bytes in as many", length);
        /* Without its NUL it goes on where nothing is allowed. */
        *(char *)(place + length) = 'x';
        CHECK(copy_string(found, place, 256) == -1, "a string without an end, %u bytes", length);
        CHECK(copy_string(found, place, length + 1) == (int32_t)length + 1, "it ends too late");
    }
    static const uintptr_t bad[] = { 0, SPACE_START - 1, SPACE_START + PAGE, SPACE_END,
                                     KERNEL_OFFSET, 0xFFFFFFFFu };
    for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(copy_string(found, bad[i], 10) == -1, "a string at %lx", (unsigned long)bad[i]);
    CHECK(copy_string(found, 0, 0) == 0, "no room is a mistake");
}

/* ---------- mistakes in the kernel ---------- */

static struct mutex lock = MUTEX("some lock", MUTEX_TEST);

#define TEXT SPACE_START                        /* where the tests below have a page */

static void destroy_used(void) { space_destroy(&space); }
static void end_in_space(void) { thread_exit(); }
static void map_without(void) { thread_use_space(NULL); space_map(SPACE_START, 1, 0); }
static void unmap_without(void) { thread_use_space(NULL); space_unmap(SPACE_START, 1); }
static void protect_without(void) { thread_use_space(NULL); space_protect(SPACE_START, 1, 0); }

static void in_without(void) { char c; thread_use_space(NULL); copy_in(&c, SPACE_START, 1); }
static void out_without(void) { char c = 0; thread_use_space(NULL); copy_out(SPACE_START, &c, 1); }
static void string_without(void) { char c; thread_use_space(NULL); copy_string(&c, SPACE_START, 1); }

static void map_too(void *arg)
{
    (void)arg;
    thread_use_space(&space);
    space_map(SPACE_START + PAGE, 1, 0);
}
static void map_together(void) { run(map_too, 1); }

static void use_destroyed(void)
{
    thread_use_space(NULL);
    space_destroy(&space);
    thread_use_space(&space);
}

static void other_kernel(void)
{
    ((uint32_t *)phys_to_virt(space.directory))[pde_index(VMM_HEAP_START)] ^= PG_USER;
    thread_use_space(NULL);
    space_destroy(&space);
}

static void in_with_lock(void) { char c; mutex_lock(&lock); copy_in(&c, TEXT, 1); }
static void out_with_lock(void) { char c = 0; mutex_lock(&lock); copy_out(TEXT, &c, 1); }
static void string_with_lock(void) { char c; mutex_lock(&lock); copy_string(&c, TEXT, 1); }
static void nothing_with_lock(void) { char c; mutex_lock(&lock); copy_in(&c, TEXT, 0); }
static void in_handler(void) { char c; irq_disable(); thread_enter_interrupt(); copy_in(&c, TEXT, 1); }
static void map_with_lock(void) { mutex_lock(&lock); space_map(SPACE_START + PAGE, 1, 0); }
static void unmap_with_lock(void) { mutex_lock(&lock); space_unmap(TEXT, 1); }
static void protect_with_lock(void) { mutex_lock(&lock); space_protect(TEXT, 1, 0); }

static void in_to_null(void) { copy_in(NULL, TEXT, 1); }
static void in_to_low(void) { copy_in((void *)0x1000, TEXT, 8); }
static void in_to_program(void) { copy_in((void *)(TEXT + 100), TEXT, 8); }
static void in_to_hole(void) { copy_in((void *)0xCF000000u, TEXT, 8); }
static void out_of_null(void) { copy_out(TEXT, NULL, 1); }
static void out_of_low(void) { copy_out(TEXT, (void *)0x1000, 8); }
static void out_of_program(void) { copy_out(TEXT, (void *)(TEXT + 100), 8); }
static void out_of_hole(void) { copy_out(TEXT, (void *)0xCF000000u, 8); }
static void string_to_null(void) { copy_string(NULL, TEXT, 1); }
static void string_to_low(void) { copy_string((void *)0x1000, TEXT, 8); }
static void string_to_hole(void) { copy_string((void *)0xCF000000u, TEXT, 8); }

static void zero_missing(void) { zero_out(SPACE_START + PAGE, PAGE); }
static void zero_read_only(void) { space_protect(TEXT, 1, 0); zero_out(TEXT, PAGE); }
static void follow_pointer(void) { *(volatile char *)(SPACE_START + PAGE) = 1; }

/* Each in a process of its own, because the first panic is the end. */
void test_space_mistakes(void)
{
    static const struct { void (*make)(void); const char *panic; } mistakes[] = {
        { destroy_used, "An address space goes while a thread uses it" },
        { end_in_space, "A thread ended in an address space\n\"main\"" },
        { map_without, "space_map: the thread \"main\" has no address space" },
        { unmap_without, "space_unmap: the thread \"main\" has no address space" },
        { protect_without, "space_protect: the thread \"main\" has no address space" },
        { in_without, "copy_in: the thread \"main\" has no address space" },
        { out_without, "copy_out: the thread \"main\" has no address space" },
        { string_without, "copy_string: the thread \"main\" has no address space" },
        { map_together, "space_map: 2 threads use the address space" },
        { use_destroyed, "\"main\" cannot use an address space that is gone" },
        { other_kernel, "The kernel's part of an address space is not the kernel's\nEntry 832 " },
        { in_with_lock, "copy_in with a lock\n\"main\" holds the lock \"some lock\"." },
        { out_with_lock, "copy_out with a lock" },
        { string_with_lock, "copy_string with a lock" },
        { nothing_with_lock, "copy_in with a lock" },
        { map_with_lock, "space_map with a lock" },
        { unmap_with_lock, "space_unmap with a lock" },
        { protect_with_lock, "space_protect with a lock" },
        { in_handler, "copy_in in an interrupt handler" },
        { in_to_null, "copy_in: (nil) is no pointer" },
        { in_to_low, "copy_in: 0x1000 is no pointer" },
        { in_to_program, "copy_in: 0x400064 is no pointer" },
        { in_to_hole, "Page fault\nAddress 0xcf000000: write" },
        { out_of_null, "copy_out: (nil) is no pointer" },
        { out_of_low, "copy_out: 0x1000 is no pointer" },
        { out_of_program, "copy_out: 0x400064 is no pointer" },
        { out_of_hole, "Page fault\nAddress 0xcf000000: read" },
        { string_to_null, "copy_string: (nil) is no pointer" },
        { string_to_low, "copy_string: 0x1000 is no pointer" },
        { string_to_hole, "Page fault\nAddress 0xcf000000: write" },
        { zero_missing, "Page fault\nAddress 0x401000: write" },
        { zero_read_only, "Page fault\nAddress 0x400000: write" },
        { follow_pointer, "Page fault\nAddress 0x401000: write" },
    };
    for (uint32_t i = 0; i < sizeof(mistakes) / sizeof(mistakes[0]); i++) {
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {
            alarm(20);
            start_in_space(FRAMES);
            CHECK(space_map(TEXT, 1, VMM_WRITE) == 0, "no page");
            expected = mistakes[i].panic;
            mistakes[i].make();
            CHECK(0, "no panic, but: %s", mistakes[i].panic);
        }
        int status;
        waitpid(pid, &status, 0);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "mistake %u, status %x", i, status);
    }
}
