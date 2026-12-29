#define _GNU_SOURCE                             /* memfd_create, and the names of the registers */
#include "mmu.h"
#include "arch/x86/boot.h"
#include "arch/x86/cpu.h"
#include "arch/x86/paging.h"
#include "kernel/panic.h"
#include "kernel/phys.h"
#include "kernel/usercopy.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#define PAGE 4096u

unsigned mmu_loads;

static int ram;
static uint32_t cr3;

static uint32_t used_directory[PG_ENTRIES], used_table[PG_ENTRIES];     /* at the last CR3 */

/* The pages that are mapped in this process: the simulated CPU's TLB. */
static uintptr_t tlb[4096];
static unsigned tlb_size;

static void broken(const char *what, uintptr_t address)
{
    printf("      mmu: %s at %lx\n", what, (unsigned long)address);
    fflush(stdout);
    _exit(1);
}

/* Takes the page out of the TLB. Returns 0 if it was not there. */
static int drop(uintptr_t page)
{
    for (unsigned i = 0; i < tlb_size; i++) {
        if (tlb[i] == page) {
            munmap((void *)page, PAGE);
            tlb[i] = tlb[--tlb_size];
            return 1;
        }
    }
    return 0;
}

uint32_t read_cr3(void)
{
    return cr3;
}

void write_cr3(uint32_t v)
{
    if (v != cr3 && irq_enabled())
        broken("another page directory with interrupts on", v);
    while (tlb_size)
        munmap((void *)tlb[--tlb_size], PAGE);
    cr3 = v;
    mmu_loads++;
    memcpy(used_directory, page_directory, sizeof(used_directory));
    memcpy(used_table, low_table, sizeof(used_table));
    if (v) {                                    /* some address of the kernel's is used */
        uint32_t *pde = (uint32_t *)phys_to_virt(v) + pde_index(KERNEL_OFFSET) + rand() % 256;
        if (*pde & PG_PRESENT)
            *pde |= PG_ACCESSED;
    }
}

int mmu_kernel_is_flushed(void)
{
    for (uint32_t i = 0; i < PG_ENTRIES; i++)
        if (((used_directory[i] & PG_PRESENT) && used_directory[i] != page_directory[i]) ||
            ((used_table[i] & PG_PRESENT) && used_table[i] != low_table[i]))
            return 0;
    return 1;
}

void invlpg(uintptr_t addr)
{
    drop(addr & ~(uintptr_t)(PAGE - 1));
}

/* Puts the page into the TLB. Returns 0 if the page tables do not allow the access. */
static int load(uintptr_t page, int write)
{
    /* If it is there, it does not allow the access, whatever the tables say by now. */
    if (page >= KERNEL_OFFSET || !cr3 || drop(page))
        return 0;
    uint32_t *pde = (uint32_t *)phys_to_virt(cr3) + pde_index(page);
    if (!(*pde & PG_PRESENT))
        return 0;
    uint32_t *pte = (uint32_t *)phys_to_virt(*pde & PG_ADDR) + pte_index(page);
    const uint32_t both = *pde & *pte;
    if (!(both & PG_PRESENT) || (write && !(both & PG_WRITE)))
        return 0;
    if (!(both & PG_USER) || ((*pde | *pte) & (PG_PCD | PG_LARGE)))
        broken("a page that is not a program's", page);
    *pde |= PG_ACCESSED;
    *pte |= PG_ACCESSED | (write ? PG_DIRTY : 0);
    if (tlb_size == sizeof(tlb) / sizeof(tlb[0]) ||
        mmap((void *)page, PAGE, PROT_READ | (both & PG_WRITE ? PROT_WRITE : 0),
             MAP_SHARED | MAP_FIXED_NOREPLACE, ram, *pte & PG_ADDR) != (void *)page)
        broken("no room", page);
    tlb[tlb_size++] = page;
    return 1;
}

void __sanitizer_cov_trace_pc(void);            /* an interrupt can come: see thread_test.c */

static void on_fault(int signal, siginfo_t *info, void *context)
{
    greg_t *regs = ((ucontext_t *)context)->uc_mcontext.gregs;
    const uintptr_t address = (uintptr_t)info->si_addr;
    const int write = (regs[REG_ERR] & 2) != 0;
    (void)signal;
    __sanitizer_cov_trace_pc();
    if (load(address & ~(uintptr_t)(PAGE - 1), write))
        return;
    uintptr_t next = usercopy_fault((uintptr_t)regs[REG_RIP], address);
    if (!next)
        panic("Page fault\nAddress %p: %s", (void *)address, write ? "write" : "read");
    regs[REG_RIP] = (greg_t)next;
}

int mmu_ram(void)
{
    struct sigaction act = { .sa_sigaction = on_fault, .sa_flags = SA_SIGINFO | SA_NODEFER };
    ram = memfd_create("ram", 0);
    if (ram < 0 || ftruncate(ram, 1LL << 32) != 0 || sigaction(SIGSEGV, &act, NULL) != 0)
        broken("no RAM", 0);
    return ram;
}
