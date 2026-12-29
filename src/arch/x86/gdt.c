#include "arch/x86/gdt.h"
#include "arch/x86/cpu.h"
#include "arch/x86/tss.h"

#include <stdint.h>

/* Flat memory model: code and data cover 0-4 GiB, for ring 0 and for ring 3. Then the task state
 * segments. */

struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
} __attribute__((packed));

struct gdt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

static struct gdt_entry gdt[7];
static struct gdt_ptr gp;

extern void gdt_flush(struct gdt_ptr *p);

static void gdt_set(int selector, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran)
{
    int i = selector / 8;
    gdt[i].base_low    = base & 0xFFFF;
    gdt[i].base_mid    = (base >> 16) & 0xFF;
    gdt[i].base_high   = (base >> 24) & 0xFF;
    gdt[i].limit_low   = limit & 0xFFFF;
    gdt[i].granularity = (uint8_t)(((limit >> 16) & 0x0F) | (gran & 0xF0));
    gdt[i].access      = access;
}

void gdt_init(void)
{
    gdt_set(0, 0, 0, 0, 0);                     /* null descriptor */
    gdt_set(GDT_KERNEL_CODE, 0, 0xFFFFF, 0x9A, 0xC0);   /* 4 KiB pages, 32-bit */
    gdt_set(GDT_KERNEL_DATA, 0, 0xFFFFF, 0x92, 0xC0);
    gdt_set(GDT_USER_CODE, 0, 0xFFFFF, 0xFA, 0xC0);
    gdt_set(GDT_USER_DATA, 0, 0xFFFFF, 0xF2, 0xC0);
    tss_init();
    /* 0x89: present, ring 0, a 32-bit TSS that no task uses. The limit is in bytes. */
    gdt_set(GDT_TSS, (uint32_t)(uintptr_t)&cpu_tss, sizeof(cpu_tss) - 1, 0x89, 0);
    gdt_set(GDT_DOUBLE_FAULT_TSS, (uint32_t)(uintptr_t)&double_fault_tss,
            sizeof(double_fault_tss) - 1, 0x89, 0);

    gp.limit = sizeof(gdt) - 1;
    gp.base  = (uint32_t)(uintptr_t)&gdt;
    gdt_flush(&gp);
    load_task_register(GDT_TSS);
}
