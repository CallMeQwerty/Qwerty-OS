#ifndef QWERTY_KERNEL_PMM_H
#define QWERTY_KERNEL_PMM_H

#include "kernel/multiboot.h"

#include <stdint.h>

/* Physical page frame allocator: hands out 4 KiB frames of RAM.
 *
 * Addresses are physical and 32-bit: without PAE the CPU cannot reach RAM above
 * 4 GiB, so the allocator ignores it. Frame 0 is always reserved, so 0 never names
 * a frame and pmm_alloc_frame() returns it when memory runs out.
 *
 * The counts cover usable RAM only: frames the memory map marks available. Holes,
 * ROM and memory-mapped devices are not counted at all. */

#define PMM_FRAME_SIZE 4096u

/* Builds the frame bitmap from the Multiboot memory map and reserves low memory,
 * the kernel image and the Multiboot data. Call once at boot, before anything
 * allocates. */
void pmm_init(const struct multiboot_info *mbi);

/* Marks a free frame used and returns its address, or 0 if no frame is free. The frame's contents
 * are whatever was there before. It comes from above the direct map (kernel/phys.h) as long as
 * there is one, so the caller has to map it. */
uint32_t pmm_alloc_frame(void);

/* The same for a frame inside the direct map, so that phys_to_virt() reaches it: for page tables
 * and page directories, and for whatever else cannot be mapped first. Returns 0 if none of those
 * is free, also when there are others. */
uint32_t pmm_alloc_low_frame(void);

/* From now on these two leave this many frames free, for something that needs them later: they
 * return 0 when no more than these are left. pmm_keep_free(0) ends that. */
void pmm_keep_free(uint32_t frames);

/* The first two for what programs have, so that they cannot take all of the memory: these return 0
 * when no more frames are left than pmm_keep_from_programs() said, or none at all before that. */
uint32_t pmm_alloc_program_frame(void);
uint32_t pmm_alloc_program_low_frame(void);
/* How many they could give now. */
uint32_t pmm_free_program_frames(void);
void pmm_keep_from_programs(uint32_t frames);

/* Gives back a frame from any of these. Returns 0, or -1 if addr is not an
 * allocated frame (not 4 KiB aligned, reserved, not RAM, or already free); then
 * the bitmap stays as it was and the error is printed. */
int pmm_free_frame(uint32_t addr);

/* Did pmm_init() keep the module where the boot loader put it? Not if it is empty, nor if it ends
 * above the direct map, where nobody can read it: then its frames are free RAM from the start, and
 * something else can be in them by now. */
int pmm_keeps_module(const struct multiboot_module *m);

/* How many frames pmm_init() reserved for the modules that it keeps. */
uint32_t pmm_kept_module_frames(void);

/* How many frames pmm_release_module(index) would free. 0 if the module is not kept, or was
 * released already, or if the boot loader did not put every module that is kept in RAM and in
 * frames of its own. */
uint32_t pmm_module_frames(uint32_t index);

/* Makes the frames of boot module number index free RAM, once nobody needs the module any more,
 * and returns how many: pmm_module_frames(index). */
uint32_t pmm_release_module(uint32_t index);

/* Frames of usable RAM below 4 GiB. */
uint32_t pmm_total_frames(void);
/* Frames of usable RAM that are reserved or allocated. */
uint32_t pmm_used_frames(void);
/* Of the used frames, those reserved at boot: low memory, the kernel image and the
 * Multiboot data, without a module that was released. The rest of pmm_used_frames() is
 * allocated. */
uint32_t pmm_reserved_frames(void);
/* pmm_total_frames() - pmm_used_frames(). */
uint32_t pmm_free_frames(void);
/* One past the highest frame of usable RAM below 4 GiB (frame n starts at
 * n * PMM_FRAME_SIZE). Every frame pmm_alloc_frame() hands out lies below it. */
uint32_t pmm_ram_end_frame(void);

/* Allocates every free frame, frees them all again and checks the counts and the
 * checks in pmm_free_frame(). Call it right after pmm_init(), while nothing else
 * holds a frame. Returns NULL if every check passed, and then the allocator is as
 * it found it. Otherwise returns a description of the first check that failed, and
 * the allocator may be left in any state: do not carry on. */
const char *pmm_self_test(void);

#endif
