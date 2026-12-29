#ifndef QWERTY_KERNEL_ELF_H
#define QWERTY_KERNEL_ELF_H

#include "qwerty/abi.h"

#include <stdint.h>

/* Reads the headers of a program: an ELF file for the i386 that is linked statically, to a fixed
 * address. Nothing in the file is trusted. This only says what to load. It allocates and maps
 * nothing and does not read the file itself. */

/* The headers have to be within that many bytes from the start of the file. */
#define ELF_START 4096u
/* A program lies between these two. Above are a page that stays free and its stack. */
#define ELF_LOWEST SYS_PROGRAM_START
#define ELF_LIMIT  (SYS_PROGRAM_END - SYS_STACK_SIZE - 4096u)
/* ld makes up to four: headers, code, constants and variables. */
#define ELF_SEGMENTS 8

/* SYS_SPAWN returns these numbers, so qwerty/abi.h has the same ones. They begin far below those of
 * fs/vfs.h, which the same call returns and which can get more. */
enum elf_error {
    ELF_ERR_NOT_PROGRAM = -200,                 /* no ELF file, or one that nobody can start */
    ELF_ERR_OTHER_CPU = -201,
    ELF_ERR_DYNAMIC = -202,                     /* has to be linked or moved when it starts */
    ELF_ERR_FOREIGN = -203,                     /* correct, but needs what we do not have */
    ELF_ERR_DAMAGED = -204,                     /* against the format, or cut off */
    ELF_ERR_TOO_LARGE = -205,                   /* would reach its stack */
};

/* A part of the program with rights of its own. Everything can be read. No two segments have bytes
 * in the same page, so each page belongs to one of them. Whoever loads it fills the rest of its
 * pages with 0, before and after the bytes from the file. */
struct elf_segment {
    uint32_t address;                           /* need not be the start of a page */
    uint32_t size;                              /* in memory, never 0 */
    uint32_t offset;                            /* where its bytes are in the file */
    uint32_t bytes;                             /* that the file has for it; at most size, or 0 */
    int writable, executable;                   /* never both */
};

struct elf_program {
    uint32_t entry;                             /* in the bytes of a segment that is executable */
    uint32_t count;
    struct elf_segment segment[ELF_SEGMENTS];   /* from the lowest address to the highest */
};

/* start has the first ELF_START bytes of a file with size bytes, or all of it if it is shorter.
 * Returns 0, or a negative elf_error; what is in *program is of no use then. */
int elf_read(const void *start, uint32_t size, struct elf_program *program);

/* Words for a person, to put after the path, as those of vfs_error_text. Never NULL. */
const char *elf_error_text(int error);

#endif
