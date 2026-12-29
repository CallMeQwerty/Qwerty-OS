#include "kernel/vmm.h"
#include "arch/x86/boot.h"
#include "arch/x86/cpu.h"
#include "kernel/console.h"
#include "kernel/kstack.h"
#include "kernel/mutex.h"
#include "kernel/panic.h"
#include "kernel/phys.h"
#include "kernel/pmm.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* Page directory and page table entries, 32-bit paging (Intel SDM vol. 3, 4.3). */
#define PG_PRESENT    (1u << 0)
#define PG_WRITE      (1u << 1)                 /* the same bit as VMM_WRITE */
#define PG_PCD        (1u << 4)                 /* cache disabled: UC- with the default PAT */
#define PG_LARGE      (1u << 7)                 /* PDE only: a 4 MiB page, no page table */
#define PG_ADDR       0xFFFFF000u               /* frame of a page or page table */
#define PG_LARGE_ADDR 0xFFC00000u               /* frame of a 4 MiB page */

#define ENTRIES         1024
#define LARGE_PAGE_SIZE 0x400000u               /* 4 MiB: what one PDE covers */

uint32_t page_directory[ENTRIES] __attribute__((aligned(VMM_PAGE_SIZE)));
/* The first 4 MiB of RAM in 4 KiB pages, so that single pages can stay unmapped. */
uint32_t low_table[ENTRIES] __attribute__((aligned(VMM_PAGE_SIZE)));
/* Page directory entries of the direct map, low_table's included. */
static uint32_t direct_pdes;
/* The heap's part of the address space has page tables up to here. */
static uintptr_t heap_limit;
/* Pages in use for devices, from VMM_DEVICES_START on. */
static uint32_t device_pages;
_Static_assert(VMM_HEAP_START == KERNEL_OFFSET + DIRECT_MAP_SIZE &&
               VMM_HEAP_END == VMM_DEVICES_START && VMM_DEVICES_END == VMM_STACKS_START &&
               VMM_STACKS_END == VMM_TEMP_START, "one part follows the other");
extern const char kernel_start[], kernel_data[];  /* linker.ld */
/* The functions that read or change the tables hold it. */
static struct mutex lock = MUTEX("page tables", MUTEX_PAGING);

void phys_panic(const char *function, uintptr_t address)
{
    /* One less than the return address: the call is the last thing in there, so what comes after it
     * can be another function. */
    panic("%s: %p is not in the direct map,\ncalled from %p.", function, (void *)address,
          (void *)((uintptr_t)__builtin_return_address(0) - 1));
}

static uint32_t pde_index(uintptr_t virt)
{
    return (uint32_t)(virt >> 22);
}

static uint32_t pte_index(uintptr_t virt)
{
    return (uint32_t)(virt >> 12) % ENTRIES;
}

static int is_large(uint32_t pde)
{
    return (pde & (PG_PRESENT | PG_LARGE)) == (PG_PRESENT | PG_LARGE);
}

/* The page table entry of a page. Its 4 MiB must have a page table. */
static uint32_t *entry_of(uintptr_t virt)
{
    uint32_t *table = phys_to_virt(page_directory[pde_index(virt)] & PG_ADDR);
    return &table[pte_index(virt)];
}

/* A frame in the direct map, without which the kernel cannot start. Modules can take that much of
 * it, if they end right below its end. */
static uint32_t low_frame(void)
{
    uint32_t frame = pmm_alloc_low_frame();
    if (!frame)
        panic("No RAM left below 256 MiB for the kernel's page tables.\n"
              "Boot modules, such as the initial files, take %u KiB of it.",
              pmm_kept_module_frames() * (VMM_PAGE_SIZE / 1024));
    return frame;
}

/* Gives count times 4 MiB of addresses, from start on, an empty page table each. */
static void add_tables(uintptr_t start, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        uint32_t table = low_frame();
        memset(phys_to_virt(table), 0, VMM_PAGE_SIZE);
        /* Read/write here; each page's own entry decides. */
        page_directory[pde_index(start) + i] = table | PG_PRESENT | PG_WRITE;
    }
}

static uint32_t min(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

void vmm_init(void)
{
    uint32_t eax, ebx, ecx, edx;
    cpuid(1, &eax, &ebx, &ecx, &edx);
    if (!(edx & CPUID_EDX_PSE))
        panic("This CPU has no 4 MiB pages (PSE), which paging needs");

    /* boot.asm mapped all of the direct map. Page 0 holds the real-mode IVT and the BIOS data
     * area (0x400-0x4FF). Nothing reads them after boot, so the page is left out, and a
     * physical address of 0 that became a pointer faults. Code that needs the BIOS data area,
     * such as an ACPI table search reading the EBDA segment at 0x40E, must map frame 0 at
     * another address for as long as it reads it. The guard page below the boot stack is left
     * out, too: see boot.asm. */
    low_table[0] = 0;
    low_table[pte_index((uintptr_t)boot_stack_guard)] = 0;

    /* So is what is above the end of RAM. Firmware areas there that share a 4 MiB page with RAM
     * stay mapped. 1024 frames make 4 MiB. */
    const uint32_t ram_pdes = (pmm_ram_end_frame() + ENTRIES - 1) / ENTRIES;
    direct_pdes = min(ram_pdes, DIRECT_MAP_SIZE / LARGE_PAGE_SIZE);
    for (uint32_t i = direct_pdes; i < DIRECT_MAP_SIZE / LARGE_PAGE_SIZE; i++)
        page_directory[pde_index(KERNEL_OFFSET) + i] = 0;

    /* The kernel's code and constants are read-only, also for the kernel (CR0.WP). */
    const uint32_t data = pte_index((uintptr_t)kernel_data);
    for (uint32_t i = pte_index((uintptr_t)kernel_start); i < data; i++)
        low_table[i] &= ~PG_WRITE;

    /* All page tables that the kernel will ever have, so that its part of the page directory
     * never changes again. The heap needs no more addresses than there is RAM. */
    const uint32_t heap_pdes = min(ram_pdes, pde_index(VMM_HEAP_END - VMM_HEAP_START));
    heap_limit = VMM_HEAP_START + heap_pdes * LARGE_PAGE_SIZE;
    add_tables(VMM_HEAP_START, heap_pdes);
    add_tables(VMM_DEVICES_START, ENTRIES - pde_index(VMM_DEVICES_START));
    vmm_flush_tlb();
}

int vmm_map(uintptr_t virt, uint32_t phys, uint32_t flags)
{
    MUTEX_HOLD(&lock);
    /* The first addresses are for programs, which will have page directories of their own. In this
     * one they stay empty, also so that a null pointer faults. Then comes the direct map: what is
     * not mapped there is left out for good. A guard page that got mapped would guard nothing. */
    if (virt < VMM_HEAP_START || kstack_is_guard(virt) || virt % VMM_PAGE_SIZE ||
        phys % VMM_PAGE_SIZE)
        return -1;

    uint32_t pde = page_directory[pde_index(virt)];
    /* Every page directory will have a copy of the kernel's entries, so there are no new ones. */
    if (!(pde & PG_PRESENT))
        panic("vmm_map: %p is in no part of the kernel's address space", (void *)virt);

    uint32_t *pte = entry_of(virt);
    if (*pte & PG_PRESENT)
        return -1;
    *pte = phys | PG_PRESENT | (flags & VMM_WRITE);
    invlpg(virt);
    return 0;
}

int vmm_unmap(uintptr_t virt)
{
    MUTEX_HOLD(&lock);
    uint32_t pde = page_directory[pde_index(virt)];
    if (virt % VMM_PAGE_SIZE || !(pde & PG_PRESENT) || is_large(pde))
        return -1;

    uint32_t *pte = entry_of(virt);
    if (!(*pte & PG_PRESENT))
        return -1;
    *pte = 0;
    invlpg(virt);
    return 0;
}

int vmm_translate(uintptr_t virt, uint32_t *phys)
{
    MUTEX_HOLD(&lock);
    uint32_t pde = page_directory[pde_index(virt)];
    if (!(pde & PG_PRESENT))
        return -1;
    if (is_large(pde)) {
        *phys = (pde & PG_LARGE_ADDR) | (uint32_t)(virt % LARGE_PAGE_SIZE);
        return 0;
    }
    uint32_t pte = *entry_of(virt);
    if (!(pte & PG_PRESENT))
        return -1;
    *phys = (pte & PG_ADDR) | (uint32_t)(virt % VMM_PAGE_SIZE);
    return 0;
}

void vmm_flush_tlb(void)
{
    write_cr3(read_cr3());
}

/* Do the device's pages from number at on, as many as there are, lead to the count pages that start
 * at phys? */
static int device_mapped_at(uint32_t at, uint32_t phys, uint32_t count)
{
    for (uint32_t i = 0; i < count && at + i < device_pages; i++)
        if ((*entry_of(VMM_DEVICES_START + (at + i) * VMM_PAGE_SIZE) & PG_ADDR) !=
            phys + i * VMM_PAGE_SIZE)
            return 0;
    return 1;
}

uintptr_t vmm_map_device(uint32_t phys, uint32_t size)
{
    MUTEX_HOLD(&lock);
    if (size == 0 || size - 1 > UINT32_MAX - phys)
        return 0;
    /* No device is in RAM. An address there, such as 0, is one that the firmware never set, and
     * whoever wrote to it would overwrite the kernel or free frames. */
    if (phys / VMM_PAGE_SIZE < pmm_ram_end_frame())
        return 0;
    const uint32_t first = phys & PG_ADDR, offset = phys - first;
    const uint32_t count = (phys + (size - 1)) / VMM_PAGE_SIZE - first / VMM_PAGE_SIZE + 1;

    /* The first place that has all of it, or its beginning with nothing after it, or nothing:
     * the end of the mappings. */
    uint32_t at = 0;
    while (!device_mapped_at(at, first, count))
        at++;
    if (count > (VMM_DEVICES_END - VMM_DEVICES_START) / VMM_PAGE_SIZE - at)
        return 0;

    /* Uncached: PCD with PWT clear selects UC- with the default PAT. Reads and writes go
     * straight to the device, but an MTRR can still make the range write-combining, as
     * firmware may do for a framebuffer. Nothing was mapped here before, so nothing is in
     * the TLB. */
    for (; device_pages < at + count; device_pages++)
        *entry_of(VMM_DEVICES_START + device_pages * VMM_PAGE_SIZE) =
            (first + (device_pages - at) * VMM_PAGE_SIZE) | PG_PRESENT | PG_WRITE | PG_PCD;
    return VMM_DEVICES_START + at * VMM_PAGE_SIZE + offset;
}

void vmm_heap_window(uintptr_t *start, uintptr_t *end)
{
    *start = VMM_HEAP_START;
    *end = heap_limit;
}

/* ---------- self-test ---------- */

/* Maps a frame at a second address, checks both addresses reach the same memory and
 * the refusals of vmm_map() and vmm_unmap(), then undoes everything. */
static const char *map_test(uint32_t frame)
{
    const uintptr_t virt = VMM_TEMP_START + 5 * VMM_PAGE_SIZE;
    volatile uint32_t *direct = phys_to_virt(frame);
    volatile uint32_t *alias = (volatile uint32_t *)virt;
    uint32_t phys;

    if (vmm_translate(virt, &phys) == 0)
        return "a free address is mapped";
    if (vmm_map(0, frame, VMM_WRITE) == 0 ||
        vmm_map(KERNEL_OFFSET - VMM_PAGE_SIZE, frame, VMM_WRITE) == 0)
        return "a page below the kernel's addresses was mapped";
    if (vmm_map(KERNEL_OFFSET, frame, VMM_WRITE) == 0 ||
        vmm_map((uintptr_t)boot_stack_guard, frame, VMM_WRITE) == 0 ||
        vmm_map(VMM_STACKS_START, frame, VMM_WRITE) == 0)
        return "a page that has to fault was mapped";
    /* While virt is free, so that only the alignment checks can refuse these. */
    if (vmm_map(virt + 1, frame, VMM_WRITE) == 0 || vmm_map(virt, frame + 1, VMM_WRITE) == 0)
        return "an unaligned address was mapped";
    if (vmm_map(virt, frame, VMM_WRITE) != 0)
        return "a page could not be mapped";
    if (vmm_translate(virt + 0x123, &phys) != 0 || phys != frame + 0x123)
        return "a mapped page translates to the wrong address";

    direct[0] = 0x51574552;                     /* "QWER" */
    if (alias[0] != 0x51574552)
        return "a mapped page does not show its frame's contents";
    alias[1] = 0x54590000;
    if (direct[1] != 0x54590000)
        return "a write through a mapped page did not reach its frame";

    if (vmm_map(virt, frame, VMM_WRITE) == 0)
        return "a page was mapped twice";
    /* An address inside the direct map's highest 4 MiB page. RAM up to 4 MiB has none:
     * low_table maps it in 4 KiB pages, which vmm_map refuses as mapped already, like
     * the page above. */
    if (direct_pdes > 1 &&
        vmm_map(KERNEL_OFFSET + (direct_pdes - 1) * LARGE_PAGE_SIZE, frame, VMM_WRITE) == 0)
        return "a page was mapped inside the direct map";

    if (vmm_unmap(virt) != 0)
        return "a mapped page could not be unmapped";
    if (vmm_translate(virt, &phys) == 0)
        return "an unmapped page still translates";
    if (vmm_unmap(virt) == 0)
        return "a page was unmapped twice";
    return NULL;
}

const char *vmm_self_test(void)
{
    const uint32_t free_before = pmm_free_frames();
    uint32_t frame = low_frame();               /* the test writes to it through the direct map */
    const char *error = map_test(frame);
    if (pmm_free_frame(frame) != 0 && !error)
        error = "the test frame could not be freed";
    if (!error && pmm_free_frames() != free_before)
        error = "the test leaked frames";
    return error;
}

/* ---------- vmm_print_map ---------- */

/* A range of virtual addresses mapped alike: all unmapped, or all mapped with the
 * same page size, access and caching to consecutive physical addresses. */
struct run {
    uint32_t start, last;                       /* virtual, inclusive */
    uint32_t phys;                              /* behind start, if mapped */
    uint32_t page_size;                         /* 0: not mapped */
    uint32_t write;
    uint32_t uncached;
};

static void print_run(const struct run *r)
{
    if (r->page_size == 0)
        kprintf("  %08x-%08x  not mapped\n", r->start, r->last);
    else
        kprintf("  %08x-%08x -> %08x  %s pages, %s%s\n", r->start, r->last, r->phys,
                r->page_size == LARGE_PAGE_SIZE ? "4 MiB" : "4 KiB",
                r->write ? "read/write" : "read-only", r->uncached ? ", uncached" : "");
}

/* Adds the page at virt to the current run, or prints the run and starts a new one. */
static void add_page(struct run *r, int *have_run, uint32_t virt, uint32_t entry,
                     uint32_t page_size)
{
    struct run page = { .start = virt, .last = virt + (page_size - 1) };
    if (entry & PG_PRESENT) {
        page.phys = entry & (page_size == LARGE_PAGE_SIZE ? PG_LARGE_ADDR : PG_ADDR);
        page.page_size = page_size;
        page.write = entry & PG_WRITE;
        page.uncached = entry & PG_PCD;
    }

    if (*have_run && r->page_size == page.page_size && r->write == page.write &&
        r->uncached == page.uncached &&
        (page.page_size == 0 || r->phys + (virt - r->start) == page.phys)) {
        r->last = page.last;
        return;
    }
    if (*have_run)
        print_run(r);
    *r = page;
    *have_run = 1;
}

/* Without the lock, so that nobody waits while it prints. A page table is never given back, so
 * all that can happen is that a page changes between two lines. */
void vmm_print_map(void)
{
    uint32_t cr0 = read_cr0();
    uint32_t pg = (cr0 & CR0_PG) ? 1 : 0, pse = (read_cr4() & CR4_PSE) ? 1 : 0;
    kprintf("Paging: %s (CR0.PG = %u, CR4.PSE = %u), page directory at %p\n", pg ? "on" : "off", pg,
            pse, (void *)(uintptr_t)read_cr3());

    struct run r = { 0 };
    int have_run = 0;
    for (uint32_t i = 0; i < ENTRIES; i++) {
        uint32_t pde = page_directory[i];
        uint32_t virt = i * LARGE_PAGE_SIZE;
        if (!(pde & PG_PRESENT) || is_large(pde)) {
            add_page(&r, &have_run, virt, pde, LARGE_PAGE_SIZE);
            continue;
        }
        const uint32_t *table = phys_to_virt(pde & PG_ADDR);
        for (uint32_t j = 0; j < ENTRIES; j++)
            add_page(&r, &have_run, virt + j * VMM_PAGE_SIZE, table[j], VMM_PAGE_SIZE);
    }
    print_run(&r);
}
