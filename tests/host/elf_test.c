/* Gives the kernel's reader of programs, src/kernel/elf.c, files that gcc made and files that are
 * wrong. wrong_with() below has the rules a second time, written in another way: whatever the
 * file, both must agree on whether it can be loaded, and why not. */
#include "kernel/elf.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RANDOM_FILES 1000000

static const char *now = "";                    /* the case, for a message */
static uint32_t seed = 1;

#define CHECK(ok)                                                                                  \
    do {                                                                                           \
        if (!(ok)) {                                                                               \
            printf("FAIL  line %d, %s, seed %u: %s\n", __LINE__, now, seed, #ok);                  \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static uint32_t rnd(uint32_t below)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % below;
}

/* ---------- the fields of the file ---------- */

enum { CLASS = 4, ORDER = 5, IDENT_VERSION = 6, TYPE = 16, MACHINE = 18, VERSION = 20, ENTRY = 24,
       PHOFF = 28, EHSIZE = 40, PHENTSIZE = 42, PHNUM = 44, HEADER = 52 };
enum { P_TYPE = 0, P_OFFSET = 4, P_VADDR = 8, P_FILESZ = 16, P_MEMSZ = 20, P_FLAGS = 24,
       PART = 32 };
#define P(i, field) (HEADER + (i) * PART + P_##field)
enum { X = 1, W = 2, R = 4 };

static uint64_t get(const uint8_t *file, uint32_t at, int width)
{
    uint64_t value = 0;
    for (int i = 0; i < width; i++)
        value |= (uint64_t)file[at + i] << 8 * i;
    return value;
}

static void put(uint8_t *file, uint32_t at, int width, uint32_t value)
{
    for (int i = 0; i < width; i++)
        file[at + i] = value >> 8 * i;
}

static int width_of(uint32_t at)
{
    if (at < TYPE)
        return 1;
    return at < VERSION || (at >= EHSIZE && at < HEADER) ? 2 : 4;
}

/* ---------- the rules, a second time ---------- */

/* 0 for no error, then the errors in their order. */
static int number_of(int error)
{
    return error == 0 ? 0 : ELF_ERR_NOT_PROGRAM - error + 1;
}

#define BIT(error) (1u << number_of(error))

/* Everything that is wrong with a file, as bits; 0 if it can be loaded. In 64 bits no sum
 * overflows. start has its first 4096 bytes. */
static unsigned wrong_with(const uint8_t *start, uint64_t size)
{
    if (size < 4 || memcmp(start, "\177ELF", 4) != 0)
        return BIT(ELF_ERR_NOT_PROGRAM);
    if (size < HEADER)
        return BIT(ELF_ERR_DAMAGED);

    unsigned wrong = 0;
    if (start[CLASS] != 1 || start[ORDER] != 1 || get(start, MACHINE, 2) != 3)
        wrong |= BIT(ELF_ERR_OTHER_CPU);
    if (get(start, TYPE, 2) == 3)
        wrong |= BIT(ELF_ERR_DYNAMIC);
    else if (get(start, TYPE, 2) != 2)
        wrong |= BIT(ELF_ERR_NOT_PROGRAM);
    uint64_t table = get(start, PHOFF, 4), count = get(start, PHNUM, 2);
    if (start[IDENT_VERSION] != 1 || get(start, VERSION, 4) != 1 || get(start, EHSIZE, 2) != 52 ||
        get(start, PHENTSIZE, 2) != 32 || table < 52 || table + count * 32 > size)
        wrong |= BIT(ELF_ERR_DAMAGED);
    if (table + count * 32 > 4096)
        wrong |= BIT(ELF_ERR_FOREIGN);
    if (wrong)
        return wrong;                           /* the table makes no sense */

    uint64_t entry = get(start, ENTRY, 4);
    int entry_found = 0, code_missing = 0;
    static struct { uint64_t from, to; } had[128];
    int loaded = 0;
    for (uint64_t i = 0; i < count; i++) {
        uint32_t at = table + i * 32;
        uint64_t type = get(start, at + P_TYPE, 4), flags = get(start, at + P_FLAGS, 4);
        uint64_t offset = get(start, at + P_OFFSET, 4), bytes = get(start, at + P_FILESZ, 4);
        uint64_t from = get(start, at + P_VADDR, 4), to = from + get(start, at + P_MEMSZ, 4);
        if (type == 2 || type == 3)
            wrong |= BIT(ELF_ERR_DYNAMIC);
        if (type == 7)
            wrong |= BIT(ELF_ERR_FOREIGN);
        if (type != 1)
            continue;
        if (from + bytes > to || (bytes && offset + bytes > size))
            wrong |= BIT(ELF_ERR_DAMAGED);
        if (from == to)
            continue;
        if ((flags & (W | X)) == (W | X) || from < 0x00400000 || (!loaded && from >= 0xBFFBE000))
            wrong |= BIT(ELF_ERR_FOREIGN);
        if (to > 0xBFFBE000)
            wrong |= BIT(ELF_ERR_TOO_LARGE);
        for (int k = 0; k < loaded; k++) {
            if (from < had[k].to)
                wrong |= BIT(ELF_ERR_DAMAGED);
            else if (from >> 12 == (had[k].to - 1) >> 12)
                wrong |= BIT(ELF_ERR_FOREIGN);
        }
        had[loaded].from = from;
        had[loaded++].to = to;
        if ((flags & X) && entry >= from && entry < from + bytes)
            entry_found = 1;
        if ((flags & X) && entry >= from && entry < to && bytes == 0)
            code_missing = 1;
    }
    if (loaded > 8)
        wrong |= BIT(ELF_ERR_FOREIGN);
    if (!entry_found)
        wrong |= BIT(code_missing ? ELF_ERR_NOT_PROGRAM : ELF_ERR_DAMAGED);
    return wrong;
}

/* What was read must be what the table says, and in the right place. */
static void check_program(const uint8_t *start, uint64_t size, const struct elf_program *program)
{
    uint32_t n = 0;
    uint64_t free_from = 0x00400000;
    CHECK(program->entry == get(start, ENTRY, 4));
    for (uint32_t i = 0; i < get(start, PHNUM, 2); i++) {
        uint32_t at = get(start, PHOFF, 4) + i * 32;
        if (get(start, at + P_TYPE, 4) != 1 || get(start, at + P_MEMSZ, 4) == 0)
            continue;
        CHECK(n < program->count);
        const struct elf_segment *s = &program->segment[n++];
        CHECK(s->address == get(start, at + P_VADDR, 4) && s->size == get(start, at + P_MEMSZ, 4));
        CHECK(s->bytes == get(start, at + P_FILESZ, 4) && s->bytes <= s->size);
        CHECK(s->offset == (s->bytes ? get(start, at + P_OFFSET, 4) : 0));
        CHECK((uint64_t)s->offset + s->bytes <= size);
        CHECK(s->writable == !!(get(start, at + P_FLAGS, 4) & W));
        CHECK(s->executable == !!(get(start, at + P_FLAGS, 4) & X));
        CHECK(s->address >= free_from && (uint64_t)s->address + s->size <= 0xBFFBE000);
        free_from = ((uint64_t)s->address + s->size + 4095) & ~4095ull;
    }
    CHECK(n == program->count);
}

/* Reads the file and compares with the rules above. start has room for 4096 bytes, but the reader
 * gets a copy that ends where the file does, so that AddressSanitizer sees every step beyond. */
static int read_file(const uint8_t *start, uint64_t size, struct elf_program *program)
{
    size_t len = size < ELF_START ? size : ELF_START;
    uint8_t *copy = malloc(len);
    memcpy(copy, start, len);
    memset(program, 0xA5, sizeof(*program));
    int r = elf_read(copy, size, program);
    CHECK(memcmp(copy, start, len) == 0);
    free(copy);

    unsigned wrong = wrong_with(start, size);
    CHECK(r == 0 || (r <= ELF_ERR_NOT_PROGRAM && r >= ELF_ERR_TOO_LARGE));
    CHECK(r == 0 ? wrong == 0 : (wrong & BIT(r)) != 0);
    if (r == 0)
        check_program(start, size, program);
    return r;
}

/* ---------- files that gcc made ---------- */

/* With room for at least 4096 bytes. */
static uint8_t *load_file(const char *folder, const char *name, uint32_t *size)
{
    static char path[4096];
    snprintf(path, sizeof(path), "%s/%s", folder, name);
    now = path;
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL && fseek(f, 0, SEEK_END) == 0);
    *size = ftell(f);
    CHECK(*size > 0 && fseek(f, 0, SEEK_SET) == 0);
    uint8_t *data = calloc(*size + ELF_START, 1);
    CHECK(fread(data, 1, *size, f) == *size);
    fclose(f);
    return data;
}

/* The memory of a program, as the kernel has to set it up. */
struct memory {
    const struct elf_program *program;
    uint8_t *pages[ELF_SEGMENTS];               /* those of each segment */
};

static void set_up(struct memory *m, const struct elf_program *program, const uint8_t *file)
{
    m->program = program;
    for (uint32_t i = 0; i < program->count; i++) {
        const struct elf_segment *s = &program->segment[i];
        uint32_t before = s->address % 4096;
        m->pages[i] = calloc((before + s->size + 4095) / 4096, 4096);
        memcpy(m->pages[i] + before, file + s->offset, s->bytes);
    }
}

/* Where len bytes at address are, and in which segment. */
static const uint8_t *at(const struct memory *m, uint32_t address, uint32_t len,
                         const struct elf_segment **segment)
{
    for (uint32_t i = 0; i < m->program->count; i++) {
        const struct elf_segment *s = &m->program->segment[i];
        if (address >= s->address && (uint64_t)address + len <= (uint64_t)s->address + s->size) {
            *segment = s;
            return m->pages[i] + s->address % 4096 + (address - s->address);
        }
    }
    CHECK(!"an address that is not in the program");
    return NULL;
}

/* elf_program.c, linked as `gcc -m32 -static -nostdlib` does it. */
static void test_real_program(const char *folder)
{
    static const char name[16] = "about elf_test";
    uint32_t size, about[5];
    uint8_t *file = load_file(folder, "static", &size);
    struct elf_program program;
    CHECK(read_file(file, size, &program) == 0);
    struct memory m;
    set_up(&m, &program, file);

    const uint8_t *found = NULL;
    const struct elf_segment *s;
    for (uint32_t i = 0; i < program.count; i++)
        for (uint32_t k = 0; k + sizeof(name) + sizeof(about) <= program.segment[i].size; k++) {
            const uint8_t *p = at(&m, program.segment[i].address + k, sizeof(name), &s);
            if (memcmp(p, name, sizeof(name)) == 0)
                found = p;
        }
    CHECK(found != NULL);
    for (int i = 0; i < 5; i++)
        about[i] = get(found + sizeof(name), i * 4, 4);

    CHECK(program.entry == about[0] && at(&m, about[0], 1, &s) && s->executable && !s->writable);
    CHECK(strcmp((const char *)at(&m, about[1], 11, &s), "a constant") == 0 && !s->writable);
    CHECK(get(at(&m, about[2], 4, &s), 0, 4) == 0x12345678 && s->writable && !s->executable);
    CHECK(about[4] - about[3] == 10000);
    const uint8_t *zeros = at(&m, about[3], 10000, &s);
    CHECK(s->writable && s->bytes < s->size && zeros[0] == 0 && !memcmp(zeros, zeros + 1, 9999));

    for (uint32_t i = 0; i < program.count; i++)
        free(m.pages[i]);
    /* Cut off anywhere: it must be refused until the last byte that is loaded is there. */
    uint32_t needed = 0;
    for (uint32_t i = 0; i < program.count; i++)
        if (program.segment[i].offset + program.segment[i].bytes > needed)
            needed = program.segment[i].offset + program.segment[i].bytes;
    CHECK(needed > ELF_START && needed <= size);
    for (uint32_t cut = 0; cut <= size; cut++)
        CHECK(read_file(file, cut, &program) ==
              (cut < 4 ? ELF_ERR_NOT_PROGRAM : cut < needed ? ELF_ERR_DAMAGED : 0));
    free(file);
}

static void test_other_files(const char *folder)
{
    static const struct { const char *name; int error; } files[] = {
        { "pie", ELF_ERR_DYNAMIC },
        { "object", ELF_ERR_NOT_PROGRAM },
        { "debug", ELF_ERR_NOT_PROGRAM },
        { "64-bit", ELF_ERR_OTHER_CPU },
    };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        uint32_t size;
        uint8_t *file = load_file(folder, files[i].name, &size);
        struct elf_program program;
        CHECK(read_file(file, size, &program) == files[i].error);
        free(file);
    }
}

/* What somebody gets who builds a program with the SDK. */
static void test_sdk(const char *folder)
{
    uint32_t size;
    uint8_t *file = load_file(folder, "hello", &size);
    struct elf_program program;
    CHECK(read_file(file, size, &program) == 0);
    CHECK(program.segment[0].address == ELF_LOWEST);
    free(file);
}

/* ---------- files with one thing wrong ---------- */

#define SIZE 0x3100u

static void set_part(uint8_t *file, int i, uint32_t offset, uint32_t address, uint32_t bytes,
                     uint32_t size, uint32_t flags)
{
    put(file, P(i, TYPE), 4, 1);
    put(file, P(i, OFFSET), 4, offset);
    put(file, P(i, VADDR), 4, address);
    put(file, P(i, FILESZ), 4, bytes);
    put(file, P(i, MEMSZ), 4, size);
    put(file, P(i, FLAGS), 4, flags);
}

/* Code, constants, variables and the mark for the stack, as the linker script of the SDK makes
 * them. A file of SIZE bytes; start gets the first 4096. */
static void good_file(uint8_t *start)
{
    memset(start, 0, ELF_START);
    memcpy(start, "\177ELF\1\1\1", 7);
    put(start, TYPE, 2, 2);
    put(start, MACHINE, 2, 3);
    put(start, VERSION, 4, 1);
    put(start, ENTRY, 4, 0x00400010);
    put(start, PHOFF, 4, HEADER);
    put(start, EHSIZE, 2, HEADER);
    put(start, PHENTSIZE, 2, PART);
    put(start, PHNUM, 2, 4);
    set_part(start, 0, 0x1000, 0x00400000, 0x173, 0x173, R | X);
    set_part(start, 1, 0x2000, 0x00401000, 0x17, 0x17, R);
    set_part(start, 2, 0x3000, 0x00402000, 0x100, 0x2000, R | W);
    set_part(start, 3, 0, 0, 0, 0, R | W);
    put(start, P(3, TYPE), 4, 0x6474E551);
}

struct change {
    uint32_t at, value;
};

static const struct {
    const char *name;
    int error;
    uint32_t size;                              /* of the file; 0: SIZE */
    struct change change[5];                    /* up to one at 0 */
} cases[] = {
    { "a good file", 0, 0, {} },

    { "one byte", ELF_ERR_NOT_PROGRAM, 1, {} },
    { "another first byte", ELF_ERR_NOT_PROGRAM, 0, { { 1, 'e' } } },
    { "another last byte of the mark", ELF_ERR_NOT_PROGRAM, 0, { { 3, 'G' } } },
    { "no type", ELF_ERR_NOT_PROGRAM, 0, { { TYPE, 0 } } },
    { "an object file", ELF_ERR_NOT_PROGRAM, 0, { { TYPE, 1 } } },
    { "a core dump", ELF_ERR_NOT_PROGRAM, 0, { { TYPE, 4 } } },
    { "code that is not in the file", ELF_ERR_NOT_PROGRAM, 0, { { P(0, FILESZ), 0 } } },

    { "64 bits", ELF_ERR_OTHER_CPU, 0, { { CLASS, 2 } } },
    { "the highest byte first", ELF_ERR_OTHER_CPU, 0, { { ORDER, 2 } } },
    { "for ARM", ELF_ERR_OTHER_CPU, 0, { { MACHINE, 40 } } },

    { "a shared library", ELF_ERR_DYNAMIC, 0, { { TYPE, 3 } } },
    { "with an interpreter", ELF_ERR_DYNAMIC, 0, { { P(3, TYPE), 3 } } },
    { "with a dynamic section", ELF_ERR_DYNAMIC, 0, { { P(3, TYPE), 2 } } },

    { "only the mark", ELF_ERR_DAMAGED, 4, {} },
    { "a header without its last byte", ELF_ERR_DAMAGED, HEADER - 1, {} },
    { "only the header", ELF_ERR_DAMAGED, HEADER, {} },
    { "another version of the format", ELF_ERR_DAMAGED, 0, { { VERSION, 2 } } },
    { "another version of the mark", ELF_ERR_DAMAGED, 0, { { IDENT_VERSION, 0 } } },
    { "a header of another size", ELF_ERR_DAMAGED, 0, { { EHSIZE, 64 } } },
    { "parts of another size", ELF_ERR_DAMAGED, 0, { { PHENTSIZE, 56 } } },
    { "parts of size 0", ELF_ERR_DAMAGED, 0, { { PHENTSIZE, 0 } } },
    { "no parts", ELF_ERR_DAMAGED, 0, { { PHNUM, 0 } } },
    { "parts in the header", ELF_ERR_DAMAGED, 0, { { PHOFF, HEADER - 4 } } },
    { "parts behind the file", ELF_ERR_DAMAGED, 0, { { PHOFF, SIZE } } },
    { "parts at the end of the numbers", ELF_ERR_DAMAGED, 0, { { PHOFF, 0xFFFFFFE0 } } },
    { "more parts than the file has room for", ELF_ERR_DAMAGED, 0, { { PHNUM, 0xFFFF } } },
    { "a part without its last byte", ELF_ERR_DAMAGED, HEADER + 4 * PART - 1, {} },
    { "variables without their last byte", ELF_ERR_DAMAGED, SIZE - 1, {} },
    { "more in the file than in memory", ELF_ERR_DAMAGED, 0, { { P(1, MEMSZ), 0x16 } } },
    { "in the file but not in memory", ELF_ERR_DAMAGED, 0, { { P(1, MEMSZ), 0 } } },
    { "bytes behind the file", ELF_ERR_DAMAGED, 0, { { P(1, OFFSET), SIZE } } },
    { "an offset that overflows", ELF_ERR_DAMAGED, 0, { { P(1, OFFSET), 0xFFFFFFF0 } } },
    { "bytes that overflow", ELF_ERR_DAMAGED, 0,
      { { P(2, FILESZ), 0xFFFFF000 }, { P(2, MEMSZ), 0xFFFFF000 } } },
    { "segments that overlap by a byte", ELF_ERR_DAMAGED, 0, { { P(0, MEMSZ), 0x1001 } } },
    { "the same address twice", ELF_ERR_DAMAGED, 0, { { P(1, VADDR), 0x00400000 } } },
    { "segments in the wrong order", ELF_ERR_DAMAGED, 0, { { P(1, VADDR), 0x00500000 } } },
    { "an entry at 0", ELF_ERR_DAMAGED, 0, { { ENTRY, 0 } } },
    { "an entry behind the code", ELF_ERR_DAMAGED, 0, { { ENTRY, 0x00400173 } } },
    { "an entry behind code that is not in the file", ELF_ERR_DAMAGED, 0,
      { { P(0, FILESZ), 0 }, { ENTRY, 0x00400173 } } },
    { "an entry in the constants", ELF_ERR_DAMAGED, 0, { { ENTRY, 0x00401000 } } },
    { "an entry in the variables", ELF_ERR_DAMAGED, 0, { { ENTRY, 0x00402000 } } },
    { "an entry in zeros", ELF_ERR_DAMAGED, 0, { { P(0, MEMSZ), 0x200 }, { ENTRY, 0x00400180 } } },
    { "an entry in the kernel", ELF_ERR_DAMAGED, 0, { { ENTRY, 0xC0100000 } } },

    { "with variables for each thread", ELF_ERR_FOREIGN, 0, { { P(3, TYPE), 7 } } },
    { "below the lowest address", ELF_ERR_FOREIGN, 0,
      { { P(0, VADDR), 0x003FFFFF }, { ENTRY, 0x00400000 } } },
    { "at the address of a kernel", ELF_ERR_FOREIGN, 0,
      { { P(0, VADDR), 0x00100000 }, { ENTRY, 0x00100000 } } },
    { "in the upper half", ELF_ERR_FOREIGN, 0,
      { { P(0, VADDR), 0xC0100000 }, { ENTRY, 0xC0100000 } } },
    { "in the stack", ELF_ERR_FOREIGN, 0,
      { { P(0, VADDR), 0xBFFC0000 }, { ENTRY, 0xBFFC0000 } } },
    { "code that is writable", ELF_ERR_FOREIGN, 0, { { P(0, FLAGS), R | W | X } } },
    { "variables that are executable", ELF_ERR_FOREIGN, 0, { { P(2, FLAGS), R | W | X } } },
    { "variables in a page of the constants", ELF_ERR_FOREIGN, 0,
      { { P(2, VADDR), 0x00401800 } } },
    { "two segments with the same rights in a page", ELF_ERR_FOREIGN, 0,
      { { P(2, VADDR), 0x00401800 }, { P(2, FLAGS), R } } },
    { "parts behind the first 4096 bytes", ELF_ERR_FOREIGN, 0,
      { { PHOFF, 4096 - 4 * PART + 1 } } },

    { "one byte into the page below the stack", ELF_ERR_TOO_LARGE, 0,
      { { P(2, MEMSZ), 0xBFFBE000 - 0x00402000 + 1 } } },
    { "variables in the stack", ELF_ERR_TOO_LARGE, 0, { { P(2, VADDR), 0xBFFC0000 } } },
    { "a size that overflows", ELF_ERR_TOO_LARGE, 0, { { P(2, MEMSZ), 0xFFBFE001 } } },
    { "the largest size", ELF_ERR_TOO_LARGE, 0, { { P(2, MEMSZ), 0xFFFFFFFF } } },

    { "up to the page below the stack", 0, 0, { { P(2, MEMSZ), 0xBFFBE000 - 0x00402000 } } },
    { "code that fills its page", 0, 0, { { P(0, MEMSZ), 0x1000 } } },
    { "the last byte of a page", 0, 0, { { P(1, VADDR), 0x00401FE9 } } },
    { "an entry at the first byte", 0, 0, { { ENTRY, 0x00400000 } } },
    { "an entry at the last byte", 0, 0, { { ENTRY, 0x00400172 } } },
    { "no bytes, and an offset behind the file", 0, 0,
      { { P(2, FILESZ), 0 }, { P(2, OFFSET), 0xFFFFFFF0 } } },
    { "a part of size 0 at an impossible place", 0, 0,
      { { P(1, FILESZ), 0 }, { P(1, MEMSZ), 0 }, { P(1, VADDR), 0xFFFFFFFF },
        { P(1, FLAGS), R | W | X } } },
    { "rights that only another system knows", 0, 0, { { P(1, FLAGS), 0xFFF00004 } } },
    { "a stack that wants to be executable", 0, 0, { { P(3, FLAGS), R | W | X } } },
};

static void test_cases(void)
{
    uint8_t start[ELF_START];
    struct elf_program program;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        now = cases[i].name;
        good_file(start);
        for (const struct change *c = cases[i].change; c->at != 0; c++)
            put(start, c->at, width_of(c->at), c->value);
        CHECK(read_file(start, cases[i].size ? cases[i].size : SIZE, &program) == cases[i].error);
    }

    now = "an empty file";
    CHECK(read_file(start, 0, &program) == ELF_ERR_NOT_PROGRAM);
    now = "a file with text";
    memset(start, 'a', sizeof(start));
    CHECK(read_file(start, SIZE, &program) == ELF_ERR_NOT_PROGRAM);

    now = "as many segments as fit, and one more";
    for (int n = ELF_SEGMENTS; n <= ELF_SEGMENTS + 1; n++) {
        good_file(start);
        put(start, PHNUM, 2, n);
        for (int i = 1; i < n; i++)
            set_part(start, i, 0x2000, 0x00400000 + i * 0x1000, 0x10, 0x10, R);
        CHECK(read_file(start, SIZE, &program) ==
              (n <= ELF_SEGMENTS ? 0 : ELF_ERR_FOREIGN));
    }

    now = "parts at the end of the first 4096 bytes";
    good_file(start);
    memmove(start + ELF_START - 4 * PART, start + HEADER, 4 * PART);
    put(start, PHOFF, 4, ELF_START - 4 * PART);
    CHECK(read_file(start, SIZE, &program) == 0 && program.count == 3);
}

/* ---------- random changes ---------- */

static uint32_t new_value(const uint8_t *start, uint32_t old, uint32_t parts)
{
    static const uint32_t edges[] = {
        0, 1, 2, 3, 4, 5, 6, 7, 31, 32, 33, 51, 52, 53, 64, 4095, 4096, 4097, SIZE - 1, SIZE,
        SIZE + 1, 0x003FF000, 0x003FFFFF, 0x00400000, 0x00401000, 0x00402000, 0xBFFBD000,
        0xBFFBDFFF, 0xBFFBE000, 0xBFFBE001, 0xBFFFF000, 0xC0000000, 0x7FFFFFFF, 0x80000000,
        0xFFFFF000, 0xFFFFFFFF,
    };
    switch (rnd(6)) {
    case 0:
        return edges[rnd(sizeof(edges) / sizeof(edges[0]))];
    case 1:
        return old + rnd(5) - 2;
    case 2:
        return old + (rnd(9) - 4) * 0x800;
    case 3:
        return old ^ 1u << rnd(32);
    case 4:                                     /* what another field has */
        return get(start, HEADER + rnd(parts * PART / 4) * 4, 4);
    default:
        return rnd(0xFFFFFFFF);
    }
}

static void test_random_changes(void)
{
    static uint8_t start[ELF_START];
    static uint32_t results[ELF_ERR_NOT_PROGRAM - ELF_ERR_TOO_LARGE + 2];
    struct elf_program program;
    now = "random changes";
    for (int n = 0; n < RANDOM_FILES; n++) {
        good_file(start);
        uint32_t parts = 4 + rnd(7), size = rnd(16) ? SIZE : rnd(SIZE + 1);
        put(start, PHNUM, 2, parts);
        for (uint32_t i = 4; i < parts; i++)    /* more variables */
            set_part(start, i, 0x3000, 0x00400000 + i * 0x1000, rnd(2) * 0x80, 0x800, R | W);
        for (uint32_t changes = rnd(5); changes > 0; changes--) {
            /* Rarely in the header: there nearly every change makes the file useless. */
            uint32_t field = rnd(8) ? HEADER + rnd(parts * PART / 4) * 4
                                    : rnd(2) ? ENTRY : rnd(HEADER / 2) * 2;
            int width = width_of(field);
            put(start, field, width, new_value(start, get(start, field, width), parts));
        }
        results[number_of(read_file(start, size, &program))]++;
    }
    /* Otherwise the test would only seem to look at all of the rules. */
    for (size_t i = 0; i < sizeof(results) / sizeof(results[0]); i++) {
        printf("      %7u  %s\n", results[i],
               elf_error_text(i == 0 ? 0 : ELF_ERR_NOT_PROGRAM - (int)i + 1));
        CHECK(results[i] > RANDOM_FILES / 1000);
    }
}

static void test_texts(void)
{
    now = "the texts";
    const char *unknown = elf_error_text(ELF_ERR_TOO_LARGE - 1);
    for (int error = ELF_ERR_TOO_LARGE; error <= ELF_ERR_NOT_PROGRAM; error++)
        CHECK(strcmp(elf_error_text(error), unknown) != 0);
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        printf("Usage: elf_test <folder with the programs> <folder with those of the SDK>\n");
        return 2;
    }
    test_real_program(argv[1]);
    printf("ok    a program that gcc made, whole and cut off after each byte\n");
    test_other_files(argv[1]);
    printf("ok    one that has to be moved, one for 64 bits, an object file, and debug data\n");
    test_sdk(argv[2]);
    printf("ok    the template of the SDK\n");
    test_cases();
    test_texts();
    printf("ok    files with one thing wrong, and files that only just fit\n");
    test_random_changes();
    printf("ok    %d files with random changes\n", RANDOM_FILES);
    printf("All ELF tests passed.\n");
    return 0;
}
