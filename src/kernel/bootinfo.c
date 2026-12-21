#include "kernel/bootinfo.h"
#include "kernel/multiboot.h"

#include <stddef.h>
#include <stdint.h>

static const char *loader_name;

void bootinfo_save(const struct multiboot_info *mbi)
{
    if (mbi->flags & MB_INFO_LOADER_NAME)
        loader_name = (const char *)(uintptr_t)mbi->boot_loader_name;
}

const char *bootinfo_loader_name(void)
{
    return loader_name;
}
