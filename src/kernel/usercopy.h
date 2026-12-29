#ifndef QWERTY_KERNEL_USERCOPY_H
#define QWERTY_KERNEL_USERCOPY_H

#include <stdint.h>

/* Copies between the kernel and a program: the one whose address space the calling thread uses.
 * Nothing else in the kernel touches a program's memory. Addresses that a program names are
 * uintptr_t, so that nobody follows one by mistake.
 *
 * Whatever address and size a program names, these hold:
 *
 * - Only addresses from SPACE_START up to SPACE_END (kernel/space.h) are touched. That is checked
 *   before the first access. In ring 0 an address of the kernel's would not fault, and the program
 *   would get what is there.
 * - If a page is not mapped, or is read-only and would be written, they return -1. What comes
 *   before that page can have been copied.
 * - 0 bytes are no mistake, at any address.
 *
 * The caller has to copy an argument once and check the copy, because the program's memory can
 * change at any time. The kernel's side is the caller's: a pointer there that is wrong panics, and
 * one below KERNEL_OFFSET always. So does a call with a lock held, in an interrupt handler, or in a
 * thread without an address space. */

/* Return 0, or -1 for an address that the program cannot use. */
int copy_in(void *to, uintptr_t from, uint32_t size);
int copy_out(uintptr_t to, const void *from, uint32_t size);

/* Copies a string with its NUL, and returns its length. Returns room if there is no NUL in the
 * first room bytes, less than 2^31, or -1 as above. What is in to after the NUL can change. */
int32_t copy_string(char *to, uintptr_t from, uint32_t room);

/* Panics with a lock held, in an interrupt handler, or in a thread without an address space. What
 * needs a program's memory or changes its address space calls this first. */
void usercopy_check(const char *function);

/* For space_map(): fills whole pages that it has just mapped with zeros. If that faults, the kernel
 * has made a mistake, and panics. */
void zero_out(uintptr_t to, uint32_t size);

/* For the page fault handler: if the instruction at eip is one of those above that copy, and
 * address is a program's, returns where it goes on, to return -1. Otherwise returns 0, and the
 * fault is a mistake in the kernel. */
uintptr_t usercopy_fault(uintptr_t eip, uintptr_t address);

#endif
