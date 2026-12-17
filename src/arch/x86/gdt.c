#include "arch/x86/gdt.h"

#include <stdint.h>

/* Flat memory model: code and data both cover 0-4 GiB, ring 0. */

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

static struct gdt_entry gdt[3];
static struct gdt_ptr gp;

extern void gdt_flush(struct gdt_ptr *p);

static void gdt_set(int i, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran)
{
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
    gdt_set(1, 0, 0xFFFFF, 0x9A, 0xC0);         /* 0x08: code, 4 KiB pages, 32-bit */
    gdt_set(2, 0, 0xFFFFF, 0x92, 0xC0);         /* 0x10: data */

    gp.limit = sizeof(gdt) - 1;
    gp.base  = (uint32_t)(uintptr_t)&gdt;
    gdt_flush(&gp);
}
