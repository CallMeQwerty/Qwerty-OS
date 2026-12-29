#include "kernel/bootinfo.h"
#include "kernel/multiboot.h"
#include "kernel/phys.h"

#include <stddef.h>

static const char *loader_name;

void bootinfo_save(const struct multiboot_info *mbi)
{
    if (mbi->flags & MB_INFO_LOADER_NAME)
        loader_name = phys_to_virt(mbi->boot_loader_name);
}

const char *bootinfo_loader_name(void)
{
    return loader_name;
}
