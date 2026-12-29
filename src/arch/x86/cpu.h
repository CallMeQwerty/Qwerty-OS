#ifndef QWERTY_ARCH_X86_CPU_H
#define QWERTY_ARCH_X86_CPU_H

#include <stdint.h>

/* Stack layout built by isr_common in cpu.asm, lowest address first. In a panic, esp is what it was
 * before the exception; otherwise it is only what pusha stores there. */
struct regs {
    uint32_t gs, fs, es, ds;
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;   /* pusha */
    uint32_t int_no, err_code;
    uint32_t eip, cs, eflags;                           /* pushed by the CPU */
};

/* The interrupt flag helpers keep cli, sti and hlt inside arch/x86. Their "memory"
 * clobber makes each one a compiler barrier, so no load or store moves across it. */
static inline void irq_disable(void)
{
    __asm__ volatile ("cli" : : : "memory");
}

static inline void irq_enable(void)
{
    __asm__ volatile ("sti" : : : "memory");
}

#define EFLAGS_ALWAYS (1u << 1)                 /* a bit that is never 0 */
#define EFLAGS_IF     (1u << 9)                 /* interrupts on */
#define EFLAGS_DF     (1u << 10)                /* string instructions go down */
#define EFLAGS_AC     (1u << 18)                /* with SMAP: ring 0 can touch ring 3's memory */

static inline uint32_t read_eflags(void)
{
    uint32_t eflags;
    __asm__ volatile ("pushfl; popl %0" : "=r"(eflags) : : "memory");
    return eflags;
}

static inline int irq_enabled(void)
{
    return (read_eflags() & EFLAGS_IF) != 0;
}

/* Turns interrupts off for a few instructions, whether they are on or not: irq_restore, with
 * what irq_save returned, puts them back as they were. */
static inline uint32_t irq_save(void)
{
    uint32_t eflags;
    __asm__ volatile ("pushfl; popl %0; cli" : "=r"(eflags) : : "memory");
    return eflags;
}

static inline void irq_restore(uint32_t eflags)
{
    if (eflags & EFLAGS_IF)
        irq_enable();
}

/* Enables interrupts and sleeps until the next one. sti takes effect only after the
 * next instruction, so no IRQ can arrive before hlt: called with interrupts off after
 * finding nothing to do, it cannot miss the wakeup. Keep both in one asm statement, so
 * the compiler cannot put an instruction between them. */
static inline void irq_enable_and_halt(void)
{
    __asm__ volatile ("sti; hlt" : : : "memory");
}

static inline __attribute__((noreturn)) void halt_forever(void)
{
    for (;;)
        __asm__ volatile ("cli; hlt");
    __builtin_unreachable();
}

/* ---------- control registers and the TLB ---------- */

#define CR0_PG   (1u << 31)                     /* paging on */
#define CR0_EM   (1u << 2)                      /* an FPU instruction is an exception */
#define CR4_PSE  (1u << 4)                      /* 4 MiB pages in the page directory */
#define CR4_SMEP (1u << 20)                     /* ring 0 cannot run the code of ring 3 */
#define CR4_SMAP (1u << 21)                     /* ring 0 cannot touch the memory of ring 3 */

/* The "memory" clobbers keep the compiler from moving loads and stores across a
 * change of the address space. */
static inline uint32_t read_cr0(void)
{
    uint32_t v;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(v));
    return v;
}

static inline void write_cr0(uint32_t v)
{
    __asm__ volatile ("mov %0, %%cr0" : : "r"(v) : "memory");
}

/* The linear address of the last page fault. */
static inline uint32_t read_cr2(void)
{
    uint32_t v;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(v));
    return v;
}

static inline uint32_t read_cr3(void)
{
    uint32_t v;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(v));
    return v;
}

/* Loads a page directory, which also flushes the whole TLB. */
static inline void write_cr3(uint32_t v)
{
    __asm__ volatile ("mov %0, %%cr3" : : "r"(v) : "memory");
}

static inline uint32_t read_cr4(void)
{
    uint32_t v;
    __asm__ volatile ("mov %%cr4, %0" : "=r"(v));
    return v;
}

static inline void write_cr4(uint32_t v)
{
    __asm__ volatile ("mov %0, %%cr4" : : "r"(v) : "memory");
}

/* Drops the TLB entry for the page that holds addr. */
static inline void invlpg(uintptr_t addr)
{
    __asm__ volatile ("invlpg (%0)" : : "r"(addr) : "memory");
}

/* The TSS that the CPU uses, by its selector in the GDT. */
static inline void load_task_register(uint16_t selector)
{
    __asm__ volatile ("ltr %0" : : "r"(selector));
}

#define CPUID_EDX_PSE    (1u << 3)              /* leaf 1: 4 MiB pages */
#define CPUID_7_EBX_SMEP (1u << 7)              /* leaf 7 */
#define CPUID_7_EBX_SMAP (1u << 20)

static inline void cpuid(uint32_t leaf, uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx)
{
    __asm__ volatile ("cpuid" : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx) : "a"(leaf), "c"(0));
}

#endif
