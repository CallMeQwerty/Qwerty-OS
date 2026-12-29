#include "kernel/vmm.h"
#include "arch/x86/boot.h"
#include "arch/x86/cpu.h"
#include "arch/x86/tss.h"
#include "kernel/console.h"
#include "kernel/mutex.h"
#include "kernel/panic.h"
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

static uint32_t page_directory[ENTRIES] __attribute__((aligned(VMM_PAGE_SIZE)));
/* The first 4 MiB in 4 KiB pages, so that the first page can stay unmapped. */
static uint32_t low_table[ENTRIES] __attribute__((aligned(VMM_PAGE_SIZE)));
/* Page directory entries of the RAM map, page 0's table included. */
static uint32_t ram_pdes;
/* Page directory entries in use for devices, from VMM_DEVICES_START on. */
static uint32_t device_pdes;
/* The functions that read or change the tables hold it. */
static struct mutex lock = MUTEX("page tables", MUTEX_PAGING);

/* These two are the only places in this file that turn a physical address into a
 * pointer or back. RAM and the kernel image are identity-mapped, so both are casts.
 * After the move to 0xC0000000, kernel_phys subtracts the offset, but table_at needs
 * another way to reach page tables: the kernel's 1 GiB cannot map all of RAM. */
static uint32_t *table_at(uint32_t phys)
{
    return (uint32_t *)(uintptr_t)phys;
}

static uint32_t kernel_phys(const void *p)
{
    return (uint32_t)(uintptr_t)p;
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

void vmm_init(void)
{
    uint32_t eax, ebx, ecx, edx;
    cpuid(1, &eax, &ebx, &ecx, &edx);
    if (!(edx & CPUID_EDX_PSE))
        panic("This CPU has no 4 MiB pages (PSE), which paging needs");

    /* The first 4 MiB in 4 KiB pages: low memory with the EBDA, the VGA memory and the
     * ROMs, and the start of the kernel. Page 0 holds the real-mode IVT and the BIOS
     * data area (0x400-0x4FF). Nothing reads them after boot, so the page stays
     * unmapped and a null pointer faults. Code that needs the BIOS data area, such as
     * an ACPI table search reading the EBDA segment at 0x40E, must map frame 0 at
     * another address for as long as it reads it. */
    low_table[0] = 0;
    for (uint32_t i = 1; i < ENTRIES; i++)
        low_table[i] = (i * VMM_PAGE_SIZE) | PG_PRESENT | PG_WRITE;
    /* The guard page below the boot stack stays unmapped, too: see boot.asm. */
    if (pde_index((uintptr_t)boot_stack_guard) != 0)
        panic("The boot stack is not in the first 4 MiB");
    low_table[pte_index((uintptr_t)boot_stack_guard)] = 0;
    page_directory[0] = kernel_phys(low_table) | PG_PRESENT | PG_WRITE;

    /* The rest of RAM in 4 MiB pages: the kernel, the frames pmm hands out (page
     * tables, later the heap) and the Multiboot data stay reachable through the same
     * addresses as before. 1024 frames make 4 MiB. Firmware areas at the end of RAM
     * that share a 4 MiB page with it are mapped too; everything above is not. */
    ram_pdes = (pmm_ram_end_frame() + ENTRIES - 1) / ENTRIES;
    for (uint32_t i = 1; i < ram_pdes; i++)
        page_directory[i] = (i * LARGE_PAGE_SIZE) | PG_PRESENT | PG_WRITE | PG_LARGE;

    write_cr4(read_cr4() | CR4_PSE);
    write_cr3(kernel_phys(page_directory));
    tss_set_page_directory(kernel_phys(page_directory));
    write_cr0(read_cr0() | CR0_PG | CR0_WP);
}

int vmm_map(uintptr_t virt, uint32_t phys, uint32_t flags)
{
    MUTEX_HOLD(&lock);
    /* Page 0 stays unmapped: mapping it would turn off the null pointer check. */
    if (virt < VMM_PAGE_SIZE || virt % VMM_PAGE_SIZE || phys % VMM_PAGE_SIZE)
        return -1;

    uint32_t *pde = &page_directory[pde_index(virt)];
    if (is_large(*pde))
        return -1;
    if (!(*pde & PG_PRESENT)) {
        uint32_t table = pmm_alloc_frame();
        if (!table)
            return -1;
        memset(table_at(table), 0, VMM_PAGE_SIZE);
        /* Read/write here; each page's own entry decides. */
        *pde = table | PG_PRESENT | PG_WRITE;
    }

    uint32_t *pte = &table_at(*pde & PG_ADDR)[pte_index(virt)];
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

    uint32_t *pte = &table_at(pde & PG_ADDR)[pte_index(virt)];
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
    uint32_t pte = table_at(pde & PG_ADDR)[pte_index(virt)];
    if (!(pte & PG_PRESENT))
        return -1;
    *phys = (pte & PG_ADDR) | (uint32_t)(virt % VMM_PAGE_SIZE);
    return 0;
}

void vmm_flush_tlb(void)
{
    write_cr3(read_cr3());
}

/* Do the device mappings from pdes[at] on, as many as there are, hold the count 4 MiB pages
 * that start at phys? */
static int device_mapped_at(const uint32_t *pdes, uint32_t at, uint32_t phys, uint32_t count)
{
    for (uint32_t i = 0; i < count && at + i < device_pdes; i++)
        if ((pdes[at + i] & PG_LARGE_ADDR) != phys + i * LARGE_PAGE_SIZE)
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
    const uint32_t first = phys & PG_LARGE_ADDR, offset = phys - first;
    const uint32_t count = pde_index(phys + (size - 1)) - pde_index(first) + 1;
    uint32_t *pdes = &page_directory[pde_index(VMM_DEVICES_START)];

    /* The first place that has all of it, or its beginning with nothing after it, or nothing:
     * the end of the mappings. */
    uint32_t at = 0;
    while (!device_mapped_at(pdes, at, first, count))
        at++;
    if (count > pde_index(VMM_DEVICES_END) - pde_index(VMM_DEVICES_START) - at)
        return 0;

    /* Uncached: PCD with PWT clear selects UC- with the default PAT. Reads and writes go
     * straight to the device, but an MTRR can still make the range write-combining, as
     * firmware may do for a framebuffer. Nothing was mapped here before, so nothing is in
     * the TLB. */
    for (; device_pdes < at + count; device_pdes++)
        pdes[device_pdes] = (first + (device_pdes - at) * LARGE_PAGE_SIZE) | PG_PRESENT |
                            PG_WRITE | PG_PCD | PG_LARGE;
    return VMM_DEVICES_START + at * LARGE_PAGE_SIZE + offset;
}

int vmm_free_window(uintptr_t *start, uintptr_t *end)
{
    if (ram_pdes >= pde_index(VMM_DEVICES_START))
        return -1;
    *start = ram_pdes * LARGE_PAGE_SIZE;
    *end = VMM_DEVICES_START;
    return 0;
}

/* ---------- self-test ---------- */

/* Maps a frame at a second address, checks both addresses reach the same memory and
 * the refusals of vmm_map() and vmm_unmap(), then undoes everything. */
static const char *map_test(uint32_t pde_slot, uint32_t frame)
{
    const uintptr_t virt = pde_slot * LARGE_PAGE_SIZE + 5 * VMM_PAGE_SIZE;
    volatile uint32_t *direct = (volatile uint32_t *)table_at(frame);
    volatile uint32_t *alias = (volatile uint32_t *)virt;
    uint32_t phys;

    if (vmm_translate(virt, &phys) == 0)
        return "an address in an empty 4 MiB is mapped";
    if (vmm_map(0, frame, VMM_WRITE) == 0) {
        vmm_unmap(0);
        return "page 0 was mapped";
    }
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
    /* An address inside the RAM map's highest 4 MiB page. RAM up to 4 MiB has none:
     * low_table maps it in 4 KiB pages, which vmm_map refuses as mapped already, like
     * the page above. */
    if (ram_pdes > 1 && vmm_map((ram_pdes - 1) * LARGE_PAGE_SIZE, frame, VMM_WRITE) == 0)
        return "a page was mapped inside the RAM map";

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
    /* The highest 4 MiB with nothing mapped; vmm_map() gives it a page table. */
    uint32_t slot = ENTRIES - 1;
    while (slot > 0 && (page_directory[slot] & PG_PRESENT))
        slot--;
    if (slot == 0)
        return "no 4 MiB of the address space is free";

    const uint32_t free_before = pmm_free_frames();
    uint32_t frame = pmm_alloc_frame();
    if (!frame)
        return "no frame for the test page";
    const char *error = map_test(slot, frame);

    /* Give back the page table and the frame, so the address space and the frame
     * counts are as before. */
    uint32_t pde = page_directory[slot];
    page_directory[slot] = 0;
    vmm_flush_tlb();
    if ((pde & PG_PRESENT) && pmm_free_frame(pde & PG_ADDR) != 0 && !error)
        error = "the test's page table could not be freed";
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
        const uint32_t *table = table_at(pde & PG_ADDR);
        for (uint32_t j = 0; j < ENTRIES; j++)
            add_page(&r, &have_run, virt + j * VMM_PAGE_SIZE, table[j], VMM_PAGE_SIZE);
    }
    print_run(&r);
}
