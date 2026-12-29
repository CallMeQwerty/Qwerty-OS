#include "kernel/pmm.h"
#include "kernel/console.h"
#include "kernel/multiboot.h"
#include "kernel/mutex.h"
#include "kernel/phys.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

#define FRAME_SHIFT  12
#define MAX_FRAMES   (1u << 20)                 /* 4 GiB / 4 KiB: all a 32-bit address reaches */
#define BITMAP_WORDS (MAX_FRAMES / 32)
#define LOW_MEMORY   0x100000u                  /* IVT, BIOS data, EBDA, VGA memory, ROMs */

/* Two bits per frame, in two bitmaps of 128 KiB each. They are in .bss, inside the
 * kernel image, so reserving the image reserves them too.
 *   used      set: the frame cannot be handed out now (allocated, reserved or not RAM)
 *   reserved  set: the frame can never be handed out (not RAM, or holds low memory,
 *             the kernel or Multiboot data); a subset of used. Only pmm_release_module()
 *             clears it
 * The second bitmap lets pmm_free_frame() tell a double free (used clear) from a free
 * of a frame that was never handed out (reserved set). */
static uint32_t used[BITMAP_WORDS];
static uint32_t reserved[BITMAP_WORDS];

static uint32_t total_frames;                   /* frames of usable RAM */
static uint32_t used_frames;                    /* of those: reserved or allocated */
static uint32_t reserved_frames;                /* of those: reserved at boot */
static uint32_t ram_end_frame;                  /* one past the highest frame of RAM */
/* RAM in two parts: phys_to_virt() reaches only the low one. */
static struct part {
    uint32_t search;                            /* no free frame in the words below it */
    uint32_t end;                               /* both count words of the bitmaps */
} low, high;
static uint32_t kept_frames;                    /* pmm_keep_free() */
static uint32_t kept_from_programs;             /* pmm_keep_from_programs() */
static uint32_t module_frames;                  /* reserved for modules at boot */
static int modules_apart;                       /* the modules share no frame with anything */

static const struct multiboot_info *boot_info;

/* The functions that change the bitmaps hold it. The counts are single words, which can be read
 * at any time. */
static struct mutex lock = MUTEX("page frames", MUTEX_FRAMES);

/* Set by linker.ld around the whole kernel image. */
extern const char kernel_start[], kernel_end[];

static int test_bit(const uint32_t *map, uint32_t frame)
{
    return (map[frame / 32] >> (frame % 32)) & 1;
}

static void set_bit(uint32_t *map, uint32_t frame)
{
    map[frame / 32] |= 1u << (frame % 32);
}

static void clear_bit(uint32_t *map, uint32_t frame)
{
    map[frame / 32] &= ~(1u << (frame % 32));
}

/* The frame that addr falls in, or MAX_FRAMES at and above 4 GiB. */
static uint32_t frame_down(uint64_t addr)
{
    uint64_t frame = addr >> FRAME_SHIFT;
    return frame < MAX_FRAMES ? (uint32_t)frame : MAX_FRAMES;
}

/* The first frame that starts at or above addr, or MAX_FRAMES at and above 4 GiB. */
static uint32_t frame_up(uint64_t addr)
{
    if (addr >= (uint64_t)MAX_FRAMES << FRAME_SHIFT)
        return MAX_FRAMES;                      /* and addr + 4095 cannot wrap around */
    return frame_down(addr + PMM_FRAME_SIZE - 1);
}

/* The end of [addr, addr + len), saturated instead of wrapping around. */
static uint64_t range_end(uint64_t addr, uint64_t len)
{
    uint64_t end = addr + len;
    return end < addr ? UINT64_MAX : end;
}

/* Frames [first, end) are RAM: makes those not yet known as RAM free. Returns how
 * many it changed. */
static uint32_t add_ram(uint32_t first, uint32_t end)
{
    uint32_t n = 0;
    for (uint32_t frame = first; frame < end; frame++) {
        if (test_bit(reserved, frame)) {
            clear_bit(reserved, frame);
            clear_bit(used, frame);
            n++;
            if (frame >= ram_end_frame)
                ram_end_frame = frame + 1;
        }
    }
    return n;
}

/* Frames [first, end) must never be handed out: reserves those that are free RAM.
 * Returns how many it changed. */
static uint32_t claim(uint32_t first, uint32_t end)
{
    uint32_t n = 0;
    for (uint32_t frame = first; frame < end; frame++) {
        if (!test_bit(reserved, frame)) {
            set_bit(reserved, frame);
            set_bit(used, frame);
            n++;
        }
    }
    return n;
}

/* Reserves every frame that overlaps [addr, addr + len). */
static void reserve_bytes(uint64_t addr, uint64_t len)
{
    if (len == 0)
        return;
    uint32_t n = claim(frame_down(addr), frame_up(range_end(addr, len)));
    reserved_frames += n;
    used_frames += n;
}

static void reserve_string(uint32_t addr)
{
    if (addr)
        reserve_bytes(addr, strlen(phys_to_virt(addr)) + 1);
}

/* Available entries make whole frames free; every other type then takes back each
 * frame it touches. Entries that overlap (buggy firmware does that) cannot turn
 * reserved memory into RAM, and RAM counted twice is still counted once. */
static void load_memory_map(const struct multiboot_info *mbi)
{
    uint32_t map_end = mbi->mmap_addr + mbi->mmap_length;

    for (int pass = 0; pass < 2; pass++) {
        uint32_t p = mbi->mmap_addr;
        while (p < map_end) {
            const struct multiboot_mmap_entry *e = phys_to_virt(p);
            p += e->size + sizeof(e->size);
            if (e->len == 0)
                continue;                       /* else rounding outward would claim a frame */
            uint64_t end = range_end(e->addr, e->len);
            if (pass == 0 && e->type == 1)
                total_frames += add_ram(frame_up(e->addr), frame_down(end));
            else if (pass == 1 && e->type != 1)
                total_frames -= claim(frame_down(e->addr), frame_up(end));
        }
    }
}

void pmm_init(const struct multiboot_info *mbi)
{
    boot_info = mbi;

    /* Every frame starts out as not RAM, until the boot loader says otherwise. */
    memset(used, 0xFF, sizeof(used));
    memset(reserved, 0xFF, sizeof(reserved));
    total_frames = 0;
    used_frames = 0;
    reserved_frames = 0;
    ram_end_frame = 0;
    low = (struct part){ 0, DIRECT_MAP_SIZE / PMM_FRAME_SIZE / 32 };
    high = (struct part){ low.end, BITMAP_WORDS };
    module_frames = 0;
    modules_apart = 0;

    if (mbi->flags & MB_INFO_MEM_MAP) {
        load_memory_map(mbi);
    } else if (mbi->flags & MB_INFO_MEMORY) {
        /* No map: mem_lower KiB from 0 and mem_upper KiB from 1 MiB. */
        total_frames += add_ram(0, frame_down((uint64_t)mbi->mem_lower << 10));
        total_frames += add_ram(frame_up(LOW_MEMORY),
                                frame_down(LOW_MEMORY + ((uint64_t)mbi->mem_upper << 10)));
    }

    /* Low memory holds the BIOS's data, and the boot loader may have put its own data
     * there; nothing in it is ours to hand out. */
    reserve_bytes(0, LOW_MEMORY);
    reserve_bytes(virt_to_phys(kernel_start), (uintptr_t)kernel_end - (uintptr_t)kernel_start);

    /* The kernel keeps reading the Multiboot data in place, wherever the boot loader
     * put it: the memory map (mem), the command line and the boot loader's name
     * (about, the System window). */
    reserve_bytes(virt_to_phys(mbi), sizeof(*mbi));
    if (mbi->flags & MB_INFO_MEM_MAP)
        reserve_bytes(mbi->mmap_addr, mbi->mmap_length);
    if (mbi->flags & MB_INFO_CMDLINE)
        reserve_string(mbi->cmdline);
    if (mbi->flags & MB_INFO_LOADER_NAME)
        reserve_string(mbi->boot_loader_name);
    if ((mbi->flags & MB_INFO_MODS) && mbi->mods_count) {
        const struct multiboot_module *mods = phys_to_virt(mbi->mods_addr);
        reserve_bytes(mbi->mods_addr, (uint64_t)mbi->mods_count * sizeof(*mods));
        for (uint32_t i = 0; i < mbi->mods_count; i++)
            reserve_string(mods[i].string);
        /* The modules come last. If they reserve as many frames as they touch, each of those
         * was free RAM that nothing else is in. Those that are not kept reserve none: an archive
         * that ends above the direct map can cover all of it, and the kernel's page tables need
         * frames there. */
        uint32_t before = reserved_frames, touched = 0;
        for (uint32_t i = 0; i < mbi->mods_count; i++) {
            uint32_t start = mods[i].mod_start, end = mods[i].mod_end;
            if (pmm_keeps_module(&mods[i])) {
                reserve_bytes(start, end - start);
                touched += frame_up(end) - frame_down(start);
            }
        }
        module_frames = reserved_frames - before;
        modules_apart = module_frames == touched;
    }
}

/* Without the lock and pmm_keep_free(), for the self-test: it takes every frame of the machine. */
static uint32_t take_frame(struct part *part)
{
    for (uint32_t w = part->search; w < part->end; w++) {
        if (used[w] == 0xFFFFFFFFu)
            continue;
        uint32_t frame = w * 32 + (uint32_t)__builtin_ctz(~used[w]);
        set_bit(used, frame);
        used_frames++;
        part->search = w;
        return frame << FRAME_SHIFT;
    }
    part->search = part->end;
    return 0;
}

static struct part *part_of(uint32_t frame)
{
    return frame / 32 < low.end ? &low : &high;
}

/* For a frame that the bitmaps show as free again. */
static void find_again(uint32_t frame)
{
    struct part *part = part_of(frame);
    if (frame / 32 < part->search)
        part->search = frame / 32;
}

/* A frame if more than kept are free, and only from the direct map if low_only is not 0. */
static uint32_t alloc_frame(uint32_t kept, int low_only)
{
    MUTEX_HOLD(&lock);
    if (pmm_free_frames() <= (kept > kept_frames ? kept : kept_frames))
        return 0;
    uint32_t addr = low_only ? 0 : take_frame(&high);
    return addr ? addr : take_frame(&low);
}

uint32_t pmm_alloc_frame(void)
{
    return alloc_frame(0, 0);
}

uint32_t pmm_alloc_low_frame(void)
{
    return alloc_frame(0, 1);
}

uint32_t pmm_alloc_program_frame(void)
{
    return alloc_frame(kept_from_programs, 0);
}

uint32_t pmm_alloc_program_low_frame(void)
{
    return alloc_frame(kept_from_programs, 1);
}

uint32_t pmm_free_program_frames(void)
{
    const uint32_t free = pmm_free_frames();
    return free > kept_from_programs ? free - kept_from_programs : 0;
}

void pmm_keep_from_programs(uint32_t frames)
{
    kept_from_programs = frames;
}

void pmm_keep_free(uint32_t frames)
{
    MUTEX_HOLD(&lock);
    kept_frames = frames;
}

/* Why addr cannot be freed, or NULL if it can. Changes nothing. */
static const char *free_error(uint32_t addr)
{
    if (addr % PMM_FRAME_SIZE)
        return "not 4 KiB aligned";
    if (test_bit(reserved, addr >> FRAME_SHIFT))
        return "reserved or not RAM";
    if (!test_bit(used, addr >> FRAME_SHIFT))
        return "already free";
    return NULL;
}

/* pmm_free_frame without the lock. */
static int give_frame(uint32_t addr)
{
    const char *error = free_error(addr);
    if (error) {
        kprintf("pmm_free_frame: %p is %s\n", (void *)(uintptr_t)addr, error);
        return -1;
    }

    uint32_t frame = addr >> FRAME_SHIFT;
    clear_bit(used, frame);
    used_frames--;
    find_again(frame);
    return 0;
}

int pmm_free_frame(uint32_t addr)
{
    MUTEX_HOLD(&lock);
    return give_frame(addr);
}

int pmm_keeps_module(const struct multiboot_module *m)
{
    return m->mod_end > m->mod_start && m->mod_end <= DIRECT_MAP_SIZE;
}

uint32_t pmm_kept_module_frames(void)
{
    return module_frames;
}

/* The frames that pmm_release_module(index) can free: returns how many, and the first in *first. */
static uint32_t frames_of_module(uint32_t index, uint32_t *first)
{
    if (!modules_apart || index >= boot_info->mods_count)
        return 0;
    const struct multiboot_module *mods = phys_to_virt(boot_info->mods_addr), *m = &mods[index];
    *first = frame_down(m->mod_start);
    if (!pmm_keeps_module(m) || !test_bit(reserved, *first))
        return 0;                               /* never reserved, or released before */
    return frame_up(m->mod_end) - *first;
}

uint32_t pmm_module_frames(uint32_t index)
{
    uint32_t first;
    return frames_of_module(index, &first);
}

uint32_t pmm_release_module(uint32_t index)
{
    MUTEX_HOLD(&lock);
    uint32_t first, n = frames_of_module(index, &first);
    for (uint32_t i = 0; i < n; i++) {
        clear_bit(reserved, first + i);
        clear_bit(used, first + i);
        find_again(first + i);
    }
    reserved_frames -= n;
    used_frames -= n;
    return n;
}

uint32_t pmm_total_frames(void)
{
    return total_frames;
}

uint32_t pmm_used_frames(void)
{
    return used_frames;
}

uint32_t pmm_reserved_frames(void)
{
    return reserved_frames;
}

uint32_t pmm_ram_end_frame(void)
{
    return ram_end_frame;
}

uint32_t pmm_free_frames(void)
{
    return total_frames - used_frames;
}

/* ---------- self-test ---------- */

/* Is every frame that holds a byte of [start, start + len) reserved? Steps from byte
 * to frame directly, not through the rounding helpers that pmm_init() used. */
static int bytes_reserved(uint64_t start, uint64_t len)
{
    uint64_t end = range_end(start, len);
    for (uint64_t addr = start; addr < end && (addr >> FRAME_SHIFT) < MAX_FRAMES;
         addr = (addr | (PMM_FRAME_SIZE - 1)) + 1) {
        if (!test_bit(reserved, (uint32_t)(addr >> FRAME_SHIFT)))
            return 0;
    }
    return 1;
}

static int string_reserved(uint32_t addr)
{
    return !addr || bytes_reserved(addr, strlen(phys_to_virt(addr)) + 1);
}

/* Are the module list, every module that is kept and every module's command line reserved? */
static int modules_reserved(const struct multiboot_info *mbi)
{
    const struct multiboot_module *mods = phys_to_virt(mbi->mods_addr);
    if (!bytes_reserved(mbi->mods_addr, (uint64_t)mbi->mods_count * sizeof(*mods)))
        return 0;
    for (uint32_t i = 0; i < mbi->mods_count; i++) {
        if ((pmm_keeps_module(&mods[i]) &&
             !bytes_reserved(mods[i].mod_start, mods[i].mod_end - mods[i].mod_start)) ||
            !string_reserved(mods[i].string))
            return 0;
    }
    return 1;
}

/* Is everything the kernel still reads reserved: low memory, its own image and the
 * Multiboot data? Worked out from the boot data again, not from pmm_init()'s code. */
static int boot_data_reserved(void)
{
    const struct multiboot_info *mbi = boot_info;
    return bytes_reserved(0, LOW_MEMORY) &&
           bytes_reserved(virt_to_phys(kernel_start),
                          (uintptr_t)kernel_end - (uintptr_t)kernel_start) &&
           bytes_reserved(virt_to_phys(mbi), sizeof(*mbi)) &&
           (!(mbi->flags & MB_INFO_MEM_MAP) || bytes_reserved(mbi->mmap_addr, mbi->mmap_length)) &&
           (!(mbi->flags & MB_INFO_CMDLINE) || string_reserved(mbi->cmdline)) &&
           (!(mbi->flags & MB_INFO_LOADER_NAME) || string_reserved(mbi->boot_loader_name)) &&
           (!(mbi->flags & MB_INFO_MODS) || !mbi->mods_count || modules_reserved(mbi));
}

const char *pmm_self_test(void)
{
    const uint32_t free_before = pmm_free_frames();

    if (memcmp(used, reserved, sizeof(used)) != 0 || used_frames != reserved_frames)
        return "a frame was allocated before the self-test";
    if (!boot_data_reserved())
        return "low memory, the kernel or the Multiboot data is not reserved";
    if (free_before == 0)
        return "there is no free frame";

    /* Allocate every free frame. They come lowest first in both parts, so each address must be
     * above the one before; that also shows that no frame is handed out twice. */
    uint32_t count = 0, first = 0, prev = 0, addr;
    while ((addr = take_frame(&low)) != 0 || (addr = take_frame(&high)) != 0) {
        if (addr % PMM_FRAME_SIZE)
            return "a frame is not 4 KiB aligned";
        if (count > 0 && addr <= prev)
            return "frames were not handed out lowest first";
        if (test_bit(reserved, addr >> FRAME_SHIFT))
            return "a reserved frame was handed out";
        if (count == 0)
            first = addr;
        prev = addr;
        if (++count > free_before)
            return "more frames were handed out than were free";
    }
    if (count != free_before)
        return "not every free frame could be allocated";
    if (pmm_free_frames() != 0 || pmm_used_frames() != pmm_total_frames())
        return "the counts are wrong with every frame allocated";

    /* Nothing else allocates yet, so the frames to free are all that are not reserved. */
    for (uint32_t frame = 0; frame < MAX_FRAMES; frame++) {
        if (!test_bit(reserved, frame) && give_frame(frame << FRAME_SHIFT) != 0)
            return "an allocated frame could not be freed";
    }
    if (pmm_free_frames() != free_before || memcmp(used, reserved, sizeof(used)) != 0)
        return "frames leaked after freeing every frame";

    /* The lowest frame is handed out again, and frees that would corrupt the bitmap
     * are refused. free_error() is what give_frame() checks, without the message.
     * The unaligned address points into an allocated frame, so that only the alignment
     * check can refuse it. */
    addr = take_frame(part_of(first >> FRAME_SHIFT));
    if (addr != first)
        return "the lowest free frame was not handed out again";
    if (!free_error(addr + 1))
        return "a free of an unaligned address was not caught";
    if (give_frame(addr) != 0)
        return "an allocated frame could not be freed";
    if (!free_error(addr))
        return "a double free was not caught";
    if (!free_error(0))
        return "a free of frame 0 was not caught";
    if (!free_error(virt_to_phys(kernel_start)))
        return "a free of a kernel frame was not caught";
    if (!free_error(0xFFFFF000u))                /* the BIOS ROM below 4 GiB */
        return "a free of a frame that is not RAM was not caught";
    if (pmm_free_frames() != free_before)
        return "a refused free changed the counts";
    return NULL;
}
