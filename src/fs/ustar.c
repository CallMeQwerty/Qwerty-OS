#include "fs/ustar.h"
#include "fs/vfs.h"
#include "kernel/console.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* An archive is a row of 512-byte blocks: for each entry a header, then the contents, filled up
 * to a whole block. Two blocks of zeros end it. Nothing in it can be trusted: it may be cut
 * short, damaged, or made to do harm. */
#define BLOCK      512u
#define MAX_LINES  5                            /* entries named on the screen, at most */
#define SHOWN_NAME 32                           /* bytes of a name on the screen, at most */

struct header {
    char name[100];                             /* the texts end with a NUL if there is room */
    char mode[8], uid[8], gid[8];
    char size[12];                              /* numbers are octal text */
    char mtime[12];
    char checksum[8];
    char type;
    char link[100];
    char magic[6];
    char version[2];
    char user[32], group[32];
    char dev_major[8], dev_minor[8];
    char prefix[155];                           /* what comes before name and a '/' */
    char unused[12];
};

_Static_assert(sizeof(struct header) == BLOCK, "ustar header layout");

/* "/", the prefix, "/", the name and a NUL. */
#define PATH_SIZE (1 + 155 + 1 + 100 + 1)
/* "/", a name one byte longer than any that fits in a header, and a NUL. */
#define PART_SIZE (1 + 155 + 1 + 1)

int ustar_detect(const uint8_t *data, uint32_t size)
{
    return size >= BLOCK && memcmp(((const struct header *)data)->magic, "ustar", 6) == 0;
}

/* Reads an octal number, which ends at a space, a NUL or the end of its field. Returns 0, or -1
 * if there is anything else in it. */
static int read_octal(const char *field, uint32_t len, uint64_t *out)
{
    uint32_t i = 0;
    *out = 0;
    while (i < len && field[i] == ' ')
        i++;
    for (; i < len && field[i] && field[i] != ' '; i++) {
        if (field[i] < '0' || field[i] > '7')
            return -1;
        *out = *out << 3 | (uint32_t)(field[i] - '0');
    }
    return 0;
}

/* The checksum is the sum of the header's bytes, with spaces in the place of the checksum. */
static int checksum_matches(const struct header *h)
{
    const uint8_t *bytes = (const uint8_t *)h;
    uint32_t first = offsetof(struct header, checksum), sum = 0;
    uint64_t want;
    for (uint32_t i = 0; i < BLOCK; i++)
        sum += i >= first && i < first + sizeof(h->checksum) ? ' ' : bytes[i];
    return read_octal(h->checksum, sizeof(h->checksum), &want) == 0 && want == sum;
}

static int is_zero(const uint8_t *block)
{
    for (uint32_t i = 0; i < BLOCK; i++)
        if (block[i])
            return 0;
    return 1;
}

/* Puts the entry's path together. Returns NULL, or what is wrong with the name. */
static const char *read_path(const struct header *h, char path[PATH_SIZE])
{
    uint32_t n = 0;
    path[n++] = '/';
    for (uint32_t i = 0; i < sizeof(h->prefix) && h->prefix[i]; i++)
        path[n++] = h->prefix[i];
    if (n > 1)
        path[n++] = '/';
    for (uint32_t i = 0; i < sizeof(h->name) && h->name[i]; i++)
        path[n++] = h->name[i];
    path[n] = '\0';

    if (path[1] == '/')
        return "the name starts with /";
    for (const char *p = path; *p; p++)
        if (p[0] == '/' && p[1] == '.' && p[2] == '.' && (p[3] == '/' || !p[3]))
            return "the name has .. in it";
    return NULL;
}

/* Makes the directories above path that are missing: an archive need not list them. If one
 * cannot be made, the entry itself fails and says why. */
static void make_parents(char *path)
{
    for (char *p = path + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            vfs_mkdir(path);
            *p = '/';
        }
    }
}

static int unpack_directory(const char *path)
{
    struct vfs_stat st;
    int r = vfs_mkdir(path);
    if (r == VFS_ERR_EXISTS && vfs_stat(path, &st) == 0 && st.type == VFS_DIR)
        return 0;
    return r;
}

/* As with tar, a later entry with the same name replaces an earlier file. The file gets its name
 * only when it is complete, so no part of one is left, and the earlier file stays if there is no
 * room for the later one. Until then it has a name that no entry can have. */
static int unpack_file(const char *path, const uint8_t *contents, uint32_t size)
{
    char part[PART_SIZE];
    memset(part, '~', sizeof(part));
    part[0] = '/';
    part[PART_SIZE - 1] = '\0';

    int fd = vfs_open(part, VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE);
    if (fd < 0)
        return fd;
    int32_t n = vfs_write(fd, contents, size);
    vfs_close(fd);
    int r = n < 0 ? n : (uint32_t)n < size ? VFS_ERR_NO_MEMORY : vfs_rename(part, path);
    if (r != 0)
        vfs_unlink(part);
    return r;
}

/* Unpacks one entry, adding to *files if that makes one more file. Returns NULL, or why it was
 * left out. A pax header describes the entry after it, which may then come out with a shortened
 * name, so it is a problem too. */
static const char *unpack_entry(const struct header *h, char path[PATH_SIZE],
                                const uint8_t *contents, uint32_t size, uint32_t *files)
{
    int is_file = h->type == '0' || !h->type, is_directory = h->type == '5';
    const char *problem = read_path(h, path);
    if (h->type == 'x' || h->type == 'g')
        return "pax headers are not read";
    if (!is_file && !is_directory)
        return "not a file or directory";
    if (problem)
        return problem;
    make_parents(path);
    struct vfs_stat old;
    int is_new = vfs_stat(path, &old) != 0;
    int r = is_file ? unpack_file(path, contents, size) : unpack_directory(path);
    if (r != 0)
        return vfs_error_text(r);
    *files += (uint32_t)(is_file && is_new);
    return NULL;
}

/* Prints why an entry was left out. Its name may be long, or upset the terminal. */
static void print_problem(const char *path, const char *problem)
{
    char name[SHOWN_NAME + 1];
    uint32_t n = 0;
    for (path++; *path && n < SHOWN_NAME; path++)
        name[n++] = *path >= ' ' && *path < 127 ? *path : '?';
    name[n] = '\0';
    kprintf("Initial files: %s%s: %s\n", name, *path ? "..." : "", problem);
}

void ustar_unpack(const uint8_t *archive, uint32_t size)
{
    char path[PATH_SIZE];
    const char *damage = NULL;
    uint32_t at = 0, files = 0, left_out = 0;

    for (;;) {
        const struct header *h = (const struct header *)(archive + at);
        uint32_t rest = size - at;
        uint64_t len = 0;
        if (rest < BLOCK)
            damage = "it ends too early";
        else if (is_zero(archive + at) && (rest < 2 * BLOCK || is_zero(archive + at + BLOCK)))
            break;                              /* the end */
        else if (!checksum_matches(h))
            damage = "wrong checksum";
        else if (memcmp(h->magic, "ustar", 6) != 0)
            damage = "not a ustar header";
        else if (read_octal(h->size, sizeof(h->size), &len) != 0)
            damage = "the size is not a number";
        if (damage)
            break;

        rest -= BLOCK;
        if (h->type >= '1' && h->type <= '6')
            len = 0;                            /* these never have contents, whatever size says */
        if (len > rest) {
            damage = "a file runs past the end";
            break;
        }
        const char *problem =
            unpack_entry(h, path, archive + at + BLOCK, (uint32_t)len, &files);
        if (problem && ++left_out <= MAX_LINES)
            print_problem(path, problem);
        len = (len + BLOCK - 1) / BLOCK * BLOCK;
        at = len < rest ? at + BLOCK + (uint32_t)len : size;
    }

    if (left_out > MAX_LINES)
        kprintf("Initial files: and %u more\n", left_out - MAX_LINES);
    if (damage)
        kprintf("Initial files: the archive is damaged at byte %u: %s\n", at, damage);
    if (damage || left_out)
        kprintf("Initial files: %u unpacked, %u left out%s\n", files, left_out,
                damage ? ", the rest not read" : "");
}
