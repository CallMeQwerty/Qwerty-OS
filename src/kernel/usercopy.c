#include "kernel/usercopy.h"
#include "arch/x86/user.h"
#include "kernel/mutex.h"
#include "kernel/panic.h"
#include "kernel/space.h"
#include "kernel/thread.h"

#include <stddef.h>
#include <stdint.h>

/* The instructions that may fault at an address of the program's, and where each goes on then.
 * linker.ld puts the list together. */
struct may_fault {
    uint32_t eip, next;
};
extern const struct may_fault __start_may_fault[], __stop_may_fault[];

/* Between the labels 1 and 2 of an asm statement is such an instruction. */
#define MAY_FAULT                                                                          \
    ".pushsection may_fault, \"a\"\n"                                                      \
    ".balign 4\n"                                                                          \
    ".long 1b, 2b\n"                                                                       \
    ".popsection\n"

uintptr_t usercopy_fault(uintptr_t eip, uintptr_t address)
{
    if (address < SPACE_START || address >= SPACE_END)
        return 0;
    for (const struct may_fault *m = __start_may_fault; m < __stop_may_fault; m++)
        if (m->eip == eip)
            return m->next;
    return 0;
}

/* Returns 0, or -1 if the copy faulted: then ecx still counts what is left. */
static int copy(void *to, const void *from, uint32_t size)
{
    size_t words = size / 4, bytes = size % 4;
    user_memory_open();
    __asm__ volatile ("1: rep movsl\n2:\n" MAY_FAULT
                      : "+D"(to), "+S"(from), "+c"(words) : : "memory");
    if (!words)
        __asm__ volatile ("1: rep movsb\n2:\n" MAY_FAULT
                          : "+D"(to), "+S"(from), "+c"(bytes) : : "memory");
    user_memory_close();
    return words || bytes ? -1 : 0;
}

void usercopy_check(const char *function)
{
    const struct thread *t = thread_current();
    if (thread_in_interrupt())
        panic("%s in an interrupt handler", function);
    if (t->held)
        panic("%s with a lock\n\"%s\" holds the lock \"%s\".", function, t->name, t->held->name);
    if (!t->space)
        panic("%s: the thread \"%s\" has no address space", function, t->name);
}

/* A null pointer or a physical address on the kernel's side would look like the program's mistake,
 * or lead into the program. */
static void check_pointer(const char *function, const void *p)
{
    if ((uintptr_t)p < KERNEL_OFFSET)
        panic("%s: %p is no pointer of the kernel's", function, p);
}

static int in_range(uintptr_t start, uint32_t size)
{
    return start >= SPACE_START && start <= SPACE_END && size <= SPACE_END - start;
}

int copy_in(void *to, uintptr_t from, uint32_t size)
{
    usercopy_check("copy_in");
    if (size == 0)
        return 0;
    check_pointer("copy_in", to);
    return in_range(from, size) ? copy(to, (const void *)from, size) : -1;
}

int copy_out(uintptr_t to, const void *from, uint32_t size)
{
    usercopy_check("copy_out");
    if (size == 0)
        return 0;
    check_pointer("copy_out", from);
    return in_range(to, size) ? copy((void *)to, from, size) : -1;
}

static uint32_t min(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

#define PIECE 64u                               /* of a string; a page is a multiple of it */

int32_t copy_string(char *to, uintptr_t from, uint32_t room)
{
    usercopy_check("copy_string");
    if (room == 0)
        return 0;
    check_pointer("copy_string", to);
    if (!in_range(from, 0))
        return -1;
    const uint32_t most = min(room, (uint32_t)(SPACE_END - from));
    for (uint32_t done = 0; done < most;) {
        /* Up to a multiple of PIECE, so that no piece goes on in the page after the NUL. */
        const uint32_t n = min(most - done, PIECE - (uint32_t)((from + done) % PIECE));
        if (copy(to + done, (const void *)(from + done), n) != 0)
            return -1;
        for (uint32_t end = done + n; done < end; done++)
            if (!to[done])
                return (int32_t)done;
    }
    return most == room ? (int32_t)room : -1;
}

void zero_out(uintptr_t to, uint32_t size)
{
    size_t words = size / 4;
    void *p = (void *)to;
    user_memory_open();
    __asm__ volatile ("rep stosl" : "+D"(p), "+c"(words) : "a"(0) : "memory");
    user_memory_close();
}
