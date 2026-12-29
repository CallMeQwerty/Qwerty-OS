#include "kernel/bootinfo.h"
#include "kernel/multiboot.h"
#include "kernel/panic.h"
#include "kernel/phys.h"

#include <stddef.h>
#include <stdint.h>

static const char *loader_name;

static void check(const char *what, uint32_t phys, uint32_t size)
{
    if (size && (phys >= DIRECT_MAP_SIZE || size > DIRECT_MAP_SIZE - phys))
        panic("The boot loader put %s at %p,\nwhere the kernel cannot read it.", what,
              (void *)(uintptr_t)phys);
}

/* The kernel reads what the boot loader left in place, so all of it must be in the direct map. The
 * modules themselves need not be: see pmm_keeps_module(). */
const struct multiboot_info *bootinfo_init(uint32_t info)
{
    check("its information", info, sizeof(struct multiboot_info));
    const struct multiboot_info *mbi = phys_to_virt(info);
    if (mbi->flags & MB_INFO_MEM_MAP)
        check("the memory map", mbi->mmap_addr, mbi->mmap_length);
    if (mbi->flags & MB_INFO_CMDLINE)
        check("the command line", mbi->cmdline, 1);
    if (mbi->flags & MB_INFO_LOADER_NAME)
        check("its name", mbi->boot_loader_name, 1);
    /* Without modules the flag can be set all the same, and the list's address means nothing. */
    if ((mbi->flags & MB_INFO_MODS) && mbi->mods_count) {
        if (mbi->mods_count > DIRECT_MAP_SIZE / sizeof(struct multiboot_module))
            panic("The boot loader reports %u modules.", mbi->mods_count);
        check("the list of modules", mbi->mods_addr,
              mbi->mods_count * sizeof(struct multiboot_module));
        const struct multiboot_module *mods = phys_to_virt(mbi->mods_addr);
        for (uint32_t i = 0; i < mbi->mods_count; i++)
            check("a module's command line", mods[i].string, 1);
    }

    if ((mbi->flags & MB_INFO_LOADER_NAME) && mbi->boot_loader_name)
        loader_name = phys_to_virt(mbi->boot_loader_name);
    return mbi;
}

const char *bootinfo_loader_name(void)
{
    return loader_name;
}
