#include "kernel/kstack.h"
#include "arch/x86/cpu.h"
#include "kernel/pmm.h"
#include "kernel/vmm.h"
#include "lib/kstring.h"

#include <stdint.h>

/* Each slot has the guard first and then the stack. */
#define SLOT_SIZE (2 * KSTACK_SIZE)
#define SLOTS     ((VMM_STACKS_END - VMM_STACKS_START) / SLOT_SIZE)

static uint8_t taken[SLOTS];

/* Unmaps the first bytes of a stack and gives back the frames behind them. */
static void unmap(uintptr_t stack, uint32_t bytes)
{
    for (uint32_t i = 0; i < bytes; i += VMM_PAGE_SIZE) {
        uint32_t frame;
        if (vmm_translate(stack + i, &frame) == 0 && vmm_unmap(stack + i) == 0)
            pmm_free_frame(frame);
    }
}

static int map(uintptr_t stack)
{
    for (uint32_t i = 0; i < KSTACK_SIZE; i += VMM_PAGE_SIZE) {
        uint32_t frame = pmm_alloc_frame();
        if (frame && vmm_map(stack + i, frame, VMM_WRITE) == 0)
            continue;
        if (frame)
            pmm_free_frame(frame);
        unmap(stack, i);
        return -1;
    }
    return 0;
}

uintptr_t kstack_alloc(void)
{
    uint32_t slot = 0;
    uint32_t flags = irq_save();
    while (slot < SLOTS && taken[slot])
        slot++;
    if (slot < SLOTS)
        taken[slot] = 1;
    irq_restore(flags);
    if (slot == SLOTS)
        return 0;

    uintptr_t stack = VMM_STACKS_START + slot * SLOT_SIZE + KSTACK_SIZE;
    if (map(stack) != 0) {
        taken[slot] = 0;
        return 0;
    }
    memset((void *)stack, 0, KSTACK_SIZE);
    return stack;
}

void kstack_free(uintptr_t stack)
{
    unmap(stack, KSTACK_SIZE);
    taken[(stack - VMM_STACKS_START) / SLOT_SIZE] = 0;
}
