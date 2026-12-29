#include "kernel/elf.h"
#include "lib/kstring.h"

#include <stdint.h>

/* The format is that of the System V ABI, "Object Files" and "Program Loading", with the names of
 * its fields in the comments. The CPU has the same byte order as the file. */
struct header {
    uint8_t magic[4];
    uint8_t class;                              /* 1: 32 bits */
    uint8_t order;                              /* 1: the lowest byte first */
    uint8_t ident_version;
    uint8_t unused[9];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint32_t entry;
    uint32_t parts;                             /* e_phoff: where the table of the parts is */
    uint32_t sections;
    uint32_t flags;
    uint16_t header_size;
    uint16_t part_size;                         /* e_phentsize */
    uint16_t part_count;                        /* e_phnum */
    uint16_t section_size, section_count, section_names;
};

struct part {                                   /* a program header */
    uint32_t type;
    uint32_t offset;
    uint32_t address;
    uint32_t physical;
    uint32_t bytes;                             /* p_filesz */
    uint32_t size;                              /* p_memsz */
    uint32_t flags;
    uint32_t align;
};

_Static_assert(sizeof(struct header) == 52 && sizeof(struct part) == 32, "the format says so");

enum { TYPE_PROGRAM = 2, TYPE_SHARED = 3 };     /* ET_EXEC, ET_DYN */
enum { MACHINE_386 = 3 };
enum { PART_LOAD = 1, PART_DYNAMIC = 2, PART_INTERPRETER = 3, PART_THREAD = 7 };   /* PT_TLS */
enum { FLAG_EXECUTE = 1, FLAG_WRITE = 2 };

#define PAGE 4096u

const char *elf_error_text(int error)
{
    /* No default: the compiler warns about a code without a text. */
    switch ((enum elf_error)error) {
    case ELF_ERR_NOT_PROGRAM:
        return "not a program";
    case ELF_ERR_OTHER_CPU:
        return "the program is for another processor";
    case ELF_ERR_DYNAMIC:
        return "the program needs a dynamic linker";
    case ELF_ERR_FOREIGN:
        return "the program was not built for Qwerty OS";
    case ELF_ERR_DAMAGED:
        return "the program is damaged";
    case ELF_ERR_TOO_LARGE:
        return "the program is too large";
    }
    return error >= 0 ? "no error" : "unknown error";
}

/* Are there len bytes from offset on in a file with size bytes? */
static int in_file(uint32_t offset, uint32_t len, uint32_t size)
{
    return offset <= size && len <= size - offset;
}

static int check_header(const struct header *h, uint32_t size)
{
    if (h->class != 1 || h->order != 1 || h->machine != MACHINE_386)
        return ELF_ERR_OTHER_CPU;
    if (h->type == TYPE_SHARED)                 /* also a program that can lie anywhere */
        return ELF_ERR_DYNAMIC;
    if (h->type != TYPE_PROGRAM)
        return ELF_ERR_NOT_PROGRAM;
    if (h->ident_version != 1 || h->version != 1 || h->header_size != sizeof(struct header) ||
        h->part_size != sizeof(struct part) || h->parts < sizeof(struct header) ||
        !in_file(h->parts, h->part_count * sizeof(struct part), size))
        return ELF_ERR_DAMAGED;
    return in_file(h->parts, h->part_count * sizeof(struct part), ELF_START) ? 0 : ELF_ERR_FOREIGN;
}

/* Adds a part that has to be loaded. size is that of the file. */
static int add_segment(struct elf_program *program, const struct part *p, uint32_t size)
{
    if (p->bytes > p->size || (p->bytes != 0 && !in_file(p->offset, p->bytes, size)))
        return ELF_ERR_DAMAGED;
    if (p->size == 0)
        return 0;
    /* Without PAE the CPU would run code in any page. But a program that is accepted has to work
     * for good, also once writable pages cannot be executed. ld makes such a segment only by
     * mistake, and then the program could overwrite its own code. There is one exception: C with
     * nested functions puts code on the stack, and only the mark for the stack tells. ld sets that
     * mark for assembly without a .note.GNU-stack too, so it is no reason to refuse a program. */
    if ((p->flags & FLAG_WRITE) && (p->flags & FLAG_EXECUTE))
        return ELF_ERR_FOREIGN;
    if (p->address < ELF_LOWEST || (program->count == 0 && p->address >= ELF_LIMIT))
        return ELF_ERR_FOREIGN;
    if (p->address >= ELF_LIMIT || p->size > ELF_LIMIT - p->address)
        return ELF_ERR_TOO_LARGE;
    if (program->count != 0) {
        const struct elf_segment *before = &program->segment[program->count - 1];
        uint32_t end = before->address + before->size;
        if (p->address < end)                   /* the format wants them in order */
            return ELF_ERR_DAMAGED;
        if (p->address / PAGE == (end - 1) / PAGE)
            return ELF_ERR_FOREIGN;
    }
    if (program->count == ELF_SEGMENTS)
        return ELF_ERR_FOREIGN;
    program->segment[program->count++] = (struct elf_segment){
        .address = p->address,
        .size = p->size,
        .offset = p->bytes != 0 ? p->offset : 0,    /* else it can be anything */
        .bytes = p->bytes,
        .writable = (p->flags & FLAG_WRITE) != 0,
        .executable = (p->flags & FLAG_EXECUTE) != 0,
    };
    return 0;
}

int elf_read(const void *start, uint32_t size, struct elf_program *program)
{
    static const uint8_t magic[4] = { 0x7F, 'E', 'L', 'F' };
    struct header h;
    if (size < sizeof(magic) || memcmp(start, magic, sizeof(magic)) != 0)
        return ELF_ERR_NOT_PROGRAM;
    if (size < sizeof(h))
        return ELF_ERR_DAMAGED;
    memcpy(&h, start, sizeof(h));
    int r = check_header(&h, size);
    if (r != 0)
        return r;

    program->entry = h.entry;
    program->count = 0;
    for (uint32_t i = 0; i < h.part_count; i++) {
        struct part p;
        memcpy(&p, (const uint8_t *)start + h.parts + i * sizeof(p), sizeof(p));
        if (p.type == PART_INTERPRETER || p.type == PART_DYNAMIC)
            return ELF_ERR_DYNAMIC;
        /* Variables that each thread has for itself. The code finds them through GS, which nobody
         * sets up. */
        if (p.type == PART_THREAD)
            return ELF_ERR_FOREIGN;
        /* The others are for debuggers and C libraries. The stack is the kernel's matter. */
        if (p.type == PART_LOAD && (r = add_segment(program, &p, size)) != 0)
            return r;
    }

    for (uint32_t i = 0; i < program->count; i++) {
        const struct elf_segment *s = &program->segment[i];
        if (!s->executable || h.entry < s->address || h.entry - s->address >= s->size)
            continue;
        if (h.entry - s->address < s->bytes)
            return 0;
        if (s->bytes == 0)                      /* only what a debugger wants to know */
            return ELF_ERR_NOT_PROGRAM;
    }
    return ELF_ERR_DAMAGED;
}
