#include "apps/text_file.h"
#include "fs/path.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

#define CHUNK 4096                              /* bytes to read at a time */

/* ---------- prints ---------- */

/* FNV-1a with 64 bits. Two texts with the same print are so unlikely that it never happens. */
#define HASH_START 0xCBF29CE484222325u
#define HASH_PRIME 0x100000001B3u

static uint64_t hash_on(uint64_t hash, const char *bytes, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++)
        hash = (hash ^ (uint8_t)bytes[i]) * HASH_PRIME;
    return hash;
}

/* The print of a file with t's text in it. seen is vfs_changes() from before the file was read or
 * put in its place: with a later one, a change that another thread made in between would never be
 * noticed. */
static struct text_print print_of(const struct text *t, uint32_t seen)
{
    return (struct text_print){ t->len, hash_on(HASH_START, t->bytes, t->len), seen,
                                TEXT_FILE_THERE };
}

int text_print_file(const char *path, struct text_print *print)
{
    static char chunk[CHUNK];                   /* not on the stack: it is large */
    uint32_t seen = vfs_changes();
    struct text_print now = { 0, HASH_START, seen, TEXT_FILE_THERE };
    struct vfs_stat st;
    int32_t n = 0;
    int fd = vfs_open(path, VFS_READ);
    if (fd < 0)
        return fd;
    int r = vfs_fstat(fd, &st);
    if (r == 0 && st.type != VFS_FILE)
        r = VFS_ERR_IS_DIR;
    now.len = st.size;
    if (r == 0 && st.size > TEXT_MAX) {
        now.hash = now.seen;                    /* reading it takes long: any change counts */
    } else if (r == 0) {
        while ((n = vfs_read(fd, chunk, CHUNK)) > 0)
            now.hash = hash_on(now.hash, chunk, (uint32_t)n);
        r = n;
    }
    vfs_close(fd);
    if (r == 0)
        *print = now;
    return r;
}

int text_file_differs(const char *path, struct text_print *print)
{
    struct text_print now;
    if (vfs_changes() == print->seen)
        return 0;
    int r = text_print_file(path, &now);
    if (r != 0)
        return r == VFS_ERR_IS_DIR ? 1 : r;
    if (now.len != print->len || now.hash != print->hash)
        return 1;
    print->seen = now.seen;                     /* what changed was something else */
    return 0;
}

int text_file_gone(const char *path, struct text_print *print)
{
    struct vfs_stat st;
    int state = TEXT_FILE_THERE;
    int r = vfs_stat(path, &st);
    if (r == 0 && st.type != VFS_FILE)
        r = VFS_ERR_NOT_FOUND;
    if (r == 0 && print->gone != TEXT_FILE_THERE) {
        /* Another size is enough to know. Reading the file each time would take longer. */
        r = st.size != print->len ? 1 : text_file_differs(path, print);
        if (r == 1) {
            state = TEXT_FILE_OTHER;
            r = 0;
        }
    }
    if (r == VFS_ERR_NOT_FOUND || r == VFS_ERR_NOT_DIR)
        state = TEXT_FILE_GONE;
    else if (r != 0)
        return r;
    print->gone = state;
    return state;
}

/* ---------- loading ---------- */

static int has_zero(const char *bytes, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++)
        if (bytes[i] == '\0')
            return 1;
    return 0;
}

/* Reads size bytes from fd, and stops at the first part that is not text. */
static int read_text(int fd, char *bytes, uint32_t size)
{
    for (uint32_t len = 0; len < size;) {
        uint32_t want = size - len < CHUNK ? size - len : CHUNK;
        int32_t n = vfs_read(fd, bytes + len, want);
        if (n < 0)
            return n;
        if ((uint32_t)n != want)
            return VFS_ERR_INVALID;             /* it was as long as size a moment ago */
        if (has_zero(bytes + len, want))
            return TEXT_ERR_NOT_TEXT;
        len += want;
    }
    return 0;
}

int text_load(struct text *t, const char *path, struct text_print *print)
{
    struct vfs_stat st;
    char *bytes = NULL;
    uint32_t seen = vfs_changes();
    int fd = vfs_open(path, VFS_READ);
    if (fd < 0)
        return fd;
    int r = vfs_fstat(fd, &st);
    if (r == 0 && st.type != VFS_FILE)
        r = VFS_ERR_IS_DIR;
    if (r == 0 && st.size > TEXT_MAX)
        r = TEXT_ERR_TOO_LARGE;
    if (r == 0 && !(bytes = kmalloc(st.size + 1)))      /* a block, also for an empty file */
        r = VFS_ERR_NO_MEMORY;
    if (r == 0)
        r = read_text(fd, bytes, st.size);
    vfs_close(fd);
    if (r != 0) {
        kfree(bytes);
        return r;
    }
    text_take(t, bytes, st.size, st.size + 1);
    *print = print_of(t, seen);
    return 0;
}

/* ---------- saving ---------- */

/* Makes a new file in the folder of the one at path, with a name that nothing there has. Its path
 * goes into *temp and its descriptor into *fd. */
static int create_beside(const char *path, struct path *temp, int *fd)
{
    char name[] = "~save00.tmp";
    int r = path_append(temp, path, strlen(path));
    for (int i = 0; r == 0 && i < 100; i++) {
        path_cut(temp);
        name[5] = (char)('0' + i / 10);
        name[6] = (char)('0' + i % 10);
        r = path_add(temp, name);
        if (r != 0)
            return r;
        *fd = vfs_open(path_text(temp), VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE);
        if (*fd != VFS_ERR_EXISTS)
            return *fd < 0 ? *fd : 0;
    }
    return r != 0 ? r : TEXT_ERR_NOT_WRITTEN;
}

/* A write can stop short; the next one goes on, or says what is wrong. */
static int write_all(int fd, const char *bytes, uint32_t len)
{
    while (len > 0) {
        int32_t n = vfs_write(fd, bytes, len);
        if (n <= 0)
            return n < 0 ? n : TEXT_ERR_NOT_WRITTEN;
        bytes += n;
        len -= (uint32_t)n;
    }
    return 0;
}

static int save_once(const struct text *t, const char *path, struct text_print *print)
{
    struct path temp;
    int fd;
    path_init(&temp);
    int r = create_beside(path, &temp, &fd);
    if (r == 0) {
        r = write_all(fd, t->bytes, t->len);
        vfs_close(fd);
        uint32_t seen = vfs_changes();
        if (r == 0)
            r = vfs_rename(path_text(&temp), path);
        if (r == 0)
            *print = print_of(t, seen);
        else
            vfs_unlink(path_text(&temp));
    }
    path_free(&temp);
    return r;
}

int text_save(struct text *t, const char *path, struct text_print *print)
{
    int r = save_once(t, path, print);
    if (r == VFS_ERR_NO_MEMORY && text_forget(t))
        r = save_once(t, path, print);
    return r;
}
