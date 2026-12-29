#include "kernel/space.h"
#include "arch/x86/boot.h"
#include "arch/x86/cpu.h"
#include "arch/x86/paging.h"
#include "kernel/panic.h"
#include "kernel/pmm.h"
#include "kernel/thread.h"
#include "kernel/usercopy.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* The entries of the page directory from here on are the kernel's. They never change after
 * vmm_init, so a copy stays right. */
#define KERNEL_PDE (KERNEL_OFFSET / PG_LARGE_SIZE)

int space_create(struct space *s)
{
    uint32_t frame = pmm_alloc_program_low_frame();
    if (!frame)
        return -1;
    uint32_t *directory = phys_to_virt(frame);
    memset(directory, 0, KERNEL_PDE * sizeof(*directory));
    memcpy(&directory[KERNEL_PDE], &page_directory[KERNEL_PDE],
           (PG_ENTRIES - KERNEL_PDE) * sizeof(*directory));
    *s = (struct space){ .directory = frame, .frames = 1 };
    return 0;
}

static void give_back(struct space *s, uint32_t frame)
{
    if (pmm_free_frame(frame) != 0)
        panic("An address space has the page frame %x, which is not its own", frame);
    s->frames--;
}

void space_destroy(struct space *s)
{
    if (s->threads)
        panic("An address space goes while a thread uses it");
    const uint32_t *directory = phys_to_virt(s->directory);
    /* With a change that reached only some of the directories, the kernel would work in one thread
     * and fail in another. */
    for (uint32_t i = KERNEL_PDE; i < PG_ENTRIES; i++)
        if ((directory[i] ^ page_directory[i]) & ~(PG_ACCESSED | PG_DIRTY))
            panic("The kernel's part of an address space is not the kernel's\n"
                  "Entry %u of the page directory is %x, and here %x.", i, page_directory[i],
                  directory[i]);
    for (uint32_t i = 0; i < KERNEL_PDE; i++) {
        if (!(directory[i] & PG_PRESENT))
            continue;
        const uint32_t *table = phys_to_virt(directory[i] & PG_ADDR);
        for (uint32_t j = 0; j < PG_ENTRIES; j++)
            if (table[j] & PG_PRESENT)
                give_back(s, table[j] & PG_ADDR);
        give_back(s, directory[i] & PG_ADDR);
    }
    give_back(s, s->directory);
    if (s->frames)
        panic("An address space lost %u page frames", s->frames);
    s->directory = 0;
}

/* The calling thread's, to change it. */
static struct space *own(const char *function)
{
    usercopy_check(function);
    struct space *s = thread_space();
    if (s->threads > 1)
        panic("%s: %u threads use the address space", function, s->threads);
    return s;
}

static int in_range(uintptr_t start, uint32_t pages)
{
    return start % VMM_PAGE_SIZE == 0 && start >= SPACE_START && start <= SPACE_END &&
           pages <= (SPACE_END - start) / VMM_PAGE_SIZE;
}

/* The page table entry of a page, or NULL if its 4 MiB have no page table. */
static uint32_t *entry_of(const struct space *s, uintptr_t page)
{
    const uint32_t *directory = phys_to_virt(s->directory);
    uint32_t pde = directory[pde_index(page)];
    if (!(pde & PG_PRESENT))
        return NULL;
    return (uint32_t *)phys_to_virt(pde & PG_ADDR) + pte_index(page);
}

static uint32_t count_mapped(const struct space *s, uintptr_t start, uint32_t pages)
{
    uint32_t mapped = 0;
    for (uint32_t i = 0; i < pages; i++) {
        const uint32_t *pte = entry_of(s, start + i * VMM_PAGE_SIZE);
        mapped += pte && (*pte & PG_PRESENT);
    }
    return mapped;
}

/* Makes the page tables that the pages need and do not have, if there is memory for them and for
 * the pages. */
static int add_tables(struct space *s, uintptr_t start, uint32_t pages)
{
    uint32_t *directory = phys_to_virt(s->directory);
    const uint32_t first = pde_index(start), end = pde_index(start + pages * VMM_PAGE_SIZE - 1) + 1;
    uint32_t missing = 0;
    for (uint32_t i = first; i < end; i++)
        missing += !(directory[i] & PG_PRESENT);
    /* A program can ask for far more than there is. That must not take, and clear, all of the
     * memory first. */
    if (pages + missing > pmm_free_program_frames())
        return -1;
    for (uint32_t i = first; i < end; i++) {
        if (directory[i] & PG_PRESENT)
            continue;
        uint32_t frame = pmm_alloc_program_low_frame();
        if (!frame)
            return -1;
        memset(phys_to_virt(frame), 0, VMM_PAGE_SIZE);
        /* Everything is allowed here; each page's own entry decides. */
        directory[i] = frame | PG_PRESENT | PG_WRITE | PG_USER;
        s->frames++;
    }
    return 0;
}

/* The pages are mapped. */
static void take_away(struct space *s, uintptr_t start, uint32_t pages)
{
    for (uint32_t i = 0; i < pages; i++) {
        const uintptr_t page = start + i * VMM_PAGE_SIZE;
        uint32_t *pte = entry_of(s, page);
        const uint32_t frame = *pte & PG_ADDR;
        /* The frame last: once it is free, it can be somebody else's with the next tick. */
        *pte = 0;
        invlpg(page);
        give_back(s, frame);
    }
}

int space_map(uintptr_t start, uint32_t pages, uint32_t flags)
{
    struct space *s = own("space_map");
    if (!in_range(start, pages) || count_mapped(s, start, pages))
        return -1;
    if (pages == 0)
        return 0;
    if (add_tables(s, start, pages) != 0)
        return -1;
    for (uint32_t i = 0; i < pages; i++) {
        const uintptr_t page = start + i * VMM_PAGE_SIZE;
        const uint32_t frame = pmm_alloc_program_frame();
        if (!frame) {                           /* another thread was faster */
            take_away(s, start, i);
            return -1;
        }
        uint32_t *pte = entry_of(s, page);
        *pte = frame | PG_PRESENT | PG_WRITE | PG_USER;
        s->frames++;
        /* Most frames have no address but this one. Read-only comes after it, because that holds
         * for the kernel too. */
        zero_out(page, VMM_PAGE_SIZE);
        if (!(flags & VMM_WRITE)) {
            *pte &= ~PG_WRITE;
            invlpg(page);
        }
    }
    return 0;
}

int space_unmap(uintptr_t start, uint32_t pages)
{
    struct space *s = own("space_unmap");
    if (!in_range(start, pages) || count_mapped(s, start, pages) != pages)
        return -1;
    take_away(s, start, pages);
    return 0;
}

int space_protect(uintptr_t start, uint32_t pages, uint32_t flags)
{
    struct space *s = own("space_protect");
    if (!in_range(start, pages) || count_mapped(s, start, pages) != pages)
        return -1;
    for (uint32_t i = 0; i < pages; i++) {
        const uintptr_t page = start + i * VMM_PAGE_SIZE;
        uint32_t *pte = entry_of(s, page);
        *pte = flags & VMM_WRITE ? *pte | PG_WRITE : *pte & ~PG_WRITE;
        invlpg(page);
    }
    return 0;
}

void space_load(const struct space *s)
{
    const uint32_t directory = s ? s->directory : vmm_directory();
    /* A new CR3 empties the TLB, which most switches between threads can do without. */
    if (directory != read_cr3())
        write_cr3(directory);
}
