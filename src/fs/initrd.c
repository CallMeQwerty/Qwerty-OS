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

/* Takes n frames, so that nobody else can, and returns the first one. Each holds the address of
 * the next, because RAM is mapped at its own addresses. Takes none if there are fewer. */
static uint32_t hold_frames(uint32_t n)
{
    uint32_t first = 0;
    if (n > pmm_free_frames())
        return 0;
    while (n--) {
        uint32_t frame = pmm_alloc_frame();
        *(uint32_t *)(uintptr_t)frame = first;
        first = frame;
    }
    return first;
}

static void free_held_frames(uint32_t frame)
{
    while (frame) {
        uint32_t next = *(const uint32_t *)(uintptr_t)frame;
        pmm_free_frame(frame);
        frame = next;
    }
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

    /* The archive's own frames come back in the end. Hold as many as are missing to keep_free
     * while the files take theirs. Frames, not a block of the heap: the files would end up
     * behind it, and leave a hole that is too small for a larger block. The heap's free end
     * becomes free frames first, so that it counts. If there are too few frames, whatever comes
     * next cannot start anyway, and the files may have them. */
    heap_trim();
    uint32_t keep = (keep_free + PMM_FRAME_SIZE - 1) / PMM_FRAME_SIZE;
    uint32_t own = pmm_module_frames(i);
    uint32_t held = hold_frames(keep > own ? keep - own : 0);
    ustar_unpack((const uint8_t *)(uintptr_t)mods[i].mod_start,
                 mods[i].mod_end - mods[i].mod_start);
    free_held_frames(held);
    pmm_release_module(i);
}
