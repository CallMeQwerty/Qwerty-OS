#include "fs/initrd.h"
#include "fs/ustar.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "kernel/multiboot.h"
#include "kernel/phys.h"
#include "kernel/pmm.h"

#include <stdint.h>

/* Is the module in the direct map, and an archive? The direct map ends where RAM ends, or after
 * 256 MiB. */
static int is_archive(const struct multiboot_module *m)
{
    return m->mod_end > m->mod_start && m->mod_end <= DIRECT_MAP_SIZE &&
           (m->mod_end - 1) / PMM_FRAME_SIZE < pmm_ram_end_frame() &&
           ustar_detect(phys_to_virt(m->mod_start), m->mod_end - m->mod_start);
}

void initrd_unpack(const struct multiboot_info *mbi, uint32_t keep_free)
{
    if (!(mbi->flags & MB_INFO_MODS) || mbi->mods_count == 0)
        return;
    const struct multiboot_module *mods = phys_to_virt(mbi->mods_addr);
    uint32_t i = 0;
    int out_of_reach = 0;
    while (i < mbi->mods_count && !is_archive(&mods[i]))
        out_of_reach |= mods[i++].mod_end > DIRECT_MAP_SIZE;
    if (i == mbi->mods_count) {
        kprintf(out_of_reach ? "Initial files: a boot module is above 256 MiB, out of reach\n"
                             : "Initial files: the boot module is not a ustar archive\n");
        return;
    }

    /* The archive's own frames come back in the end. Keep as many free as are missing to
     * keep_free while the files take theirs. The heap's free end becomes free frames first, so
     * that it counts. If there are too few frames, whatever comes next cannot start anyway, and
     * the files may have them. */
    heap_trim();
    uint32_t keep = (keep_free + PMM_FRAME_SIZE - 1) / PMM_FRAME_SIZE;
    uint32_t own = pmm_module_frames(i);
    uint32_t missing = keep > own ? keep - own : 0;
    pmm_keep_free(missing <= pmm_free_frames() ? missing : 0);
    ustar_unpack(phys_to_virt(mods[i].mod_start), mods[i].mod_end - mods[i].mod_start);
    pmm_keep_free(0);
    pmm_release_module(i);
}
