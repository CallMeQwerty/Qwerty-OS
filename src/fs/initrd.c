#include "fs/initrd.h"
#include "fs/ustar.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "kernel/multiboot.h"
#include "kernel/pmm.h"

#include <stdint.h>

/* Is the module in mapped memory, and an archive? Paging maps RAM up to its last frame. */
static int is_archive(const struct multiboot_module *m)
{
    return m->mod_end > m->mod_start &&
           (m->mod_end - 1) / PMM_FRAME_SIZE < pmm_ram_end_frame() &&
           ustar_detect((const uint8_t *)(uintptr_t)m->mod_start, m->mod_end - m->mod_start);
}

void initrd_unpack(const struct multiboot_info *mbi, uint32_t keep_free)
{
    if (!(mbi->flags & MB_INFO_MODS) || mbi->mods_count == 0)
        return;
    const struct multiboot_module *mods =
        (const struct multiboot_module *)(uintptr_t)mbi->mods_addr;
    uint32_t i = 0;
    while (i < mbi->mods_count && !is_archive(&mods[i]))
        i++;
    if (i == mbi->mods_count) {
        kprintf("Initial files: the boot module is not a ustar archive\n");
        return;
    }

    /* Hold the memory to keep free while the files take theirs. If there is not that much, the
     * archive's own memory, which comes back in the end, can stand in for a part of it. */
    uint32_t size = mods[i].mod_end - mods[i].mod_start;
    void *kept = kmalloc(keep_free);
    if (!kept && size < keep_free)
        kept = kmalloc(keep_free - size);
    ustar_unpack((const uint8_t *)(uintptr_t)mods[i].mod_start, size);
    kfree(kept);
    pmm_release_module(i);
}
