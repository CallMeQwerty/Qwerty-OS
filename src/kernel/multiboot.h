#ifndef QWERTY_KERNEL_MULTIBOOT_H
#define QWERTY_KERNEL_MULTIBOOT_H

#include <stdint.h>

#define MULTIBOOT_BOOTLOADER_MAGIC 0x2BADB002

#define MB_INFO_MEMORY      (1u << 0)
#define MB_INFO_CMDLINE     (1u << 2)
#define MB_INFO_MODS        (1u << 3)
#define MB_INFO_MEM_MAP     (1u << 6)
#define MB_INFO_LOADER_NAME (1u << 9)

/* Multiboot 0.6.96 info structure, up to the fields we use. */
struct multiboot_info {
    uint32_t flags;
    uint32_t mem_lower;                 /* KiB below 1 MiB */
    uint32_t mem_upper;                 /* KiB above 1 MiB (up to the first hole) */
    uint32_t boot_device;
    uint32_t cmdline;
    uint32_t mods_count;
    uint32_t mods_addr;
    uint32_t syms[4];
    uint32_t mmap_length;
    uint32_t mmap_addr;
    uint32_t drives_length;
    uint32_t drives_addr;
    uint32_t config_table;
    uint32_t boot_loader_name;
} __attribute__((packed));

struct multiboot_mmap_entry {
    uint32_t size;                      /* size of the rest of this entry */
    uint64_t addr;
    uint64_t len;
    uint32_t type;                      /* 1 = usable RAM */
} __attribute__((packed));

/* One entry of the module list at mods_addr. */
struct multiboot_module {
    uint32_t mod_start;
    uint32_t mod_end;                   /* first byte after the module */
    uint32_t string;                    /* the module's command line */
    uint32_t reserved;
} __attribute__((packed));

_Static_assert(__builtin_offsetof(struct multiboot_info, boot_loader_name) == 64,
               "multiboot_info layout");

#endif
