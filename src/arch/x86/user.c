#include "arch/x86/user.h"
#include "arch/x86/gdt.h"
#include "kernel/panic.h"

#include <stdint.h>

uint8_t user_smap;

/* Goes on with what the frame says, as at the end of an interrupt (cpu.asm). */
extern __attribute__((noreturn)) void regs_load(const struct regs *r);

void user_init(void)
{
    uint32_t eax, ebx, ecx, edx;
    /* All threads have the same FPU registers, so a program could read what another one calculated.
     * With EM each FPU instruction is an exception. */
    write_cr0(read_cr0() | CR0_EM);

    cpuid(0, &eax, &ebx, &ecx, &edx);
    if (eax < 7)
        return;
    cpuid(7, &eax, &ebx, &ecx, &edx);
    if (ebx & CPUID_7_EBX_SMEP)
        write_cr4(read_cr4() | CR4_SMEP);
    if (ebx & CPUID_7_EBX_SMAP) {
        write_cr4(read_cr4() | CR4_SMAP);
        user_smap = 1;
    }
}

void user_check_entry(const struct regs *r)
{
    uint32_t ds, es;
    __asm__ volatile ("mov %%ds, %0; mov %%es, %1" : "=r"(ds), "=r"(es));
    if (ds != GDT_KERNEL_DATA || es != GDT_KERNEL_DATA)
        panic_regs(r, "The kernel runs with a program's segments\nDS %x, ES %x", ds, es);
    const uint32_t eflags = read_eflags();
    if ((eflags & EFLAGS_DF) || user_memory_is_open()) {
        __asm__ volatile ("cld");               /* the panic copies, too */
        panic_regs(r, "The kernel runs with a program's flags\nEFLAGS %08x", eflags);
    }
}

void user_enter(uintptr_t eip, uintptr_t esp)
{
    const uint32_t data = GDT_USER_DATA | 3;
    const struct user_regs u = {
        .r = {
            .gs = data, .fs = data, .es = data, .ds = data,
            .eip = eip, .cs = GDT_USER_CODE | 3,
            .eflags = EFLAGS_ALWAYS | EFLAGS_IF,
        },
        .esp = esp, .ss = data,
    };
    regs_load(&u.r);
}
