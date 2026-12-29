#ifndef QWERTY_KERNEL_SPACE_H
#define QWERTY_KERNEL_SPACE_H

#include "kernel/phys.h"
#include "kernel/vmm.h"
#include "qwerty/abi.h"

#include <stdint.h>

/* Address spaces for programs. Each has a page directory of its own: what is below KERNEL_OFFSET
 * belongs to the program, and the kernel's part is the same in all of them.
 *
 * A space is changed only by the thread that uses it (thread_use_space), so it needs no lock, and
 * its pages have addresses while they are changed. The kernel reads and writes them only with
 * kernel/usercopy.h. Nothing here is for interrupt handlers but space_load(). */

/* What a program can have. Below it null pointers fault, also with an offset, and the page above
 * it is never mapped, so that nothing runs over into the kernel's part. */
#define SPACE_START ((uintptr_t)SYS_PROGRAM_START)
#define SPACE_END   ((uintptr_t)SYS_PROGRAM_END)
_Static_assert(SYS_PROGRAM_START % VMM_PAGE_SIZE == 0 &&
               SYS_PROGRAM_END == KERNEL_OFFSET - VMM_PAGE_SIZE,
               "a program has whole pages, up to one page below the kernel");

struct space {
    uint32_t directory;                         /* its frame, in the direct map */
    uint32_t frames;                            /* all that it costs: the pages, their page tables
                                                 * and the directory */
    /* How many use it. A thread can enter the space of another one for a copy, while that one
     * waits, as main will for the windows of a program. But whoever changes it must be alone. */
    uint32_t threads;
};

/* An empty space. Returns 0, or -1 without memory. Here and below that is so while there still is
 * some for the kernel (pmm_keep_from_programs in kernel/pmm.h). */
int space_create(struct space *s);
/* Gives back everything that it has. Panics if a thread still uses it. */
void space_destroy(struct space *s);

/* These change the calling thread's space. They panic if it has none, if another thread uses it,
 * too, and with a lock held. start and pages may come from a program: they return -1, and nothing
 * has changed, if start is not on a page boundary or the range is not all between SPACE_START and
 * SPACE_END. No pages are no mistake. */

/* Maps new pages, all zeros, for ring 3 too, and read-only unless flags has VMM_WRITE. Also returns
 * -1 if one of them is mapped already, or without memory for all of them. In that case page tables
 * can stay behind, which the space keeps until its end. */
int space_map(uintptr_t start, uint32_t pages, uint32_t flags);
/* Gives pages back. Also returns -1 if one of them is not mapped. */
int space_unmap(uintptr_t start, uint32_t pages);
/* Makes pages read-only, or with VMM_WRITE writable. Also returns -1 if one is not mapped. */
int space_protect(uintptr_t start, uint32_t pages, uint32_t flags);

/* For the scheduler, with interrupts off: has the CPU use the space, or with NULL the kernel's
 * directory, where a program's addresses fault. */
void space_load(const struct space *s);

/* A part of the shell's threadtest command (kernel/space_stress.c). Returns NULL, or what failed. */
const char *space_stress_test(void);

#endif
