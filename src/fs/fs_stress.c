#include "fs/fs_test.h"
#include "fs/cwd.h"
#include "fs/file.h"
#include "fs/filesystem.h"
#include "fs/path.h"
#include "fs/ramfs.h"
#include "fs/storage.h"
#include "fs/vfs.h"
#include "kernel/console.h"
#include "kernel/handles.h"
#include "kernel/heap.h"
#include "kernel/pmm.h"
#include "kernel/thread.h"
#include "kernel/vmm.h"
#include "lib/kstring.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* The file system tests behind the shell's fstest command. They run in a RAM file system
 * mounted at BASE, with a second one mounted at BASE/m, so unmounting both cleans up after a
 * failure too. Those that suit a disk also run there, in a directory of their own.
 *
 * The random test keeps a model next to the file systems: a flat list of full paths, each with
 * its type and a plain copy of its contents. It works out what every call must return, errors
 * included, from that list alone. The VFS walks a tree instead, so a mistake in one is not
 * repeated in the other. */

#define BASE        "/fstest"
#define INNER       BASE "/m"
#define DISK_BASE   STORAGE_PATH "/fstest"
#define SEED        0x51574552u                 /* "QWER": the same run every time */
#define MANY        1000                        /* files in one directory */
#define DEPTH       100                         /* directories inside each other */
#define APPENDS     4000

#define ENTRIES     40                          /* files and directories in the model */
#define HANDLES     12                          /* descriptors in the model */
#define FILE_LIMIT  20000u                      /* bytes in a file of the model: 5 blocks */
#define IO_LIMIT    6000u                       /* bytes in one call */
#define PATH_SIZE   160
#define TEXT_SIZE   320                         /* a path as passed, with its detours */
#define CHECK_EVERY 64
#define WATCHES     4                           /* directories in the model that stay open */

/* Prints why a test failed and returns -1 from it. */
#define FAIL(...)                                                                          \
    do {                                                                                   \
        kprintf("fstest: FAILED: " __VA_ARGS__);                                           \
        return -1;                                                                         \
    } while (0)

/* Fails unless call returns want. */
#define EXPECT(want, call)                                                                 \
    do {                                                                                   \
        if (!returned(#call, (int)(call), (int)(want)))                                    \
            return -1;                                                                     \
    } while (0)

static __attribute__((noinline)) int returned(const char *call, int got, int want)
{
    if (got != want)
        kprintf("fstest: FAILED: %s returned %d, expected %d\n", call, got, want);
    return got == want;
}

static const char *base = BASE;                 /* where the tests run that suit a disk too */
static int on_disk;                             /* base is DISK_BASE */

/* The path of something in base. It is good until the next call but one. */
static const char *in_base(const char *rest)
{
    static char paths[2][64];
    static int next;
    next = !next;
    ksnprintf(paths[next], sizeof(paths[0]), "%s%s", base, rest);
    return paths[next];
}

static uint32_t rng_state;

/* xorshift32, as in kernel/heap_stress.c. */
static uint32_t rng(void)
{
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng_state = x;
}

/* ---------- the test file systems ---------- */

static uint8_t open_before[VFS_OPEN_MAX];       /* the descriptors that are not the test's */

static int mount_new(const char *path)
{
    int r = vfs_mkdir(path);
    if (r != 0)
        return r;
    struct filesystem *fs = ramfs_create();
    r = fs ? vfs_mount(path, fs) : VFS_ERR_NO_MEMORY;
    if (r != 0) {
        if (fs)
            fs->ops->destroy(fs);
        vfs_rmdir(path);
    }
    return r;
}

/* Mounts the empty file system at BASE, or makes the directory on the disk. */
static int set_up(int disk)
{
    struct vfs_stat st;
    on_disk = disk;
    base = disk ? DISK_BASE : BASE;
    for (int fd = 0; fd < VFS_OPEN_MAX; fd++)
        open_before[fd] = vfs_fstat(fd, &st) == 0;
    int r = disk ? vfs_mkdir(base) : mount_new(base);
    if (r != 0)
        FAIL("%s: %s\n", base, vfs_error_text(r));
    return 0;
}

/* Unmounts what is mounted at BASE and in it, with whatever a failed test left there. On a disk
 * that stays, to be looked at. */
static int clean_up(int failed)
{
    for (int fd = 0; failed && fd < VFS_OPEN_MAX; fd++)
        if (!open_before[fd])
            vfs_close(fd);
    if (on_disk && failed)
        FAIL("what the test left is in %s\n", base);
    if (on_disk) {
        EXPECT(0, vfs_rmdir(base));
        return 0;
    }
    vfs_unmount(INNER);
    EXPECT(0, vfs_unmount(BASE));
    EXPECT(0, vfs_rmdir(BASE));
    return failed ? -1 : 0;
}

/* ---------- directed tests ---------- */

/* Many files in one directory, each found, read, and removed while the directory is being
 * listed. listed has room for count bytes. */
static int test_many_files(uint8_t *listed, uint32_t count)
{
    char path[48];
    struct vfs_dirent e;
    uint32_t value;
    int fd, r;

    memset(listed, 0, count);
    EXPECT(0, vfs_mkdir(in_base("/many")));
    for (uint32_t i = 0; i < count; i++) {
        ksnprintf(path, sizeof(path), "%s/many/file%u", base, i);
        if ((fd = vfs_open(path, VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE)) < 0)
            FAIL("%s: %s\n", path, vfs_error_text(fd));
        value = i * 2654435761u;
        EXPECT(sizeof(value), vfs_write(fd, &value, sizeof(value)));
        EXPECT(0, vfs_close(fd));
    }
    for (uint32_t i = count; i-- > 0;) {
        ksnprintf(path, sizeof(path), "%s/many/file%u", base, i);
        if ((fd = vfs_open(path, VFS_READ)) < 0)
            FAIL("%s: %s\n", path, vfs_error_text(fd));
        EXPECT(sizeof(value), vfs_read(fd, &value, sizeof(value)));
        EXPECT(0, vfs_close(fd));
        if (value != i * 2654435761u)
            FAIL("%s has another file's contents\n", path);
    }
    int dir = vfs_open(in_base("/many"), VFS_READ);
    while ((r = vfs_readdir(dir, &e, 1)) == 1) {
        unsigned i;
        if (e.type != VFS_FILE || e.size != sizeof(value) || memcmp(e.name, "file", 4) != 0 ||
            parse_uint(e.name + 4, &i) != 0 || i >= count || listed[i]++)
            FAIL("%s listed wrongly or twice\n", e.name);
        ksnprintf(path, sizeof(path), "%s/many/%s", base, e.name);
        EXPECT(0, vfs_unlink(path));
    }
    EXPECT(0, r);
    for (uint32_t i = 0; i < count; i++)
        if (!listed[i])
            FAIL("file%u was not listed\n", i);
    /* The directory is open, and goes all the same. */
    EXPECT(0, vfs_rmdir(in_base("/many")));
    EXPECT(0, vfs_seek(dir, 0, VFS_SEEK_START));
    EXPECT(0, vfs_readdir(dir, &e, 1));
    EXPECT(0, vfs_close(dir));
    kprintf("fstest: %u files in one directory, listed and removed\n", count);
    return 0;
}

static const struct thread other;               /* never runs, but keeps files */

/* Every way to change what another thread keeps, and what is next to it. */
static int check_kept(void)
{
    struct vfs_stat st;
    char dir[48], file[48], sub[48], beside[48], above[48], new[48], copy[48], in_copy[48];
    ksnprintf(above, sizeof(above), "%s/above", base);
    ksnprintf(copy, sizeof(copy), "%s/copy", above);
    ksnprintf(in_copy, sizeof(in_copy), "%s/in", copy);
    ksnprintf(dir, sizeof(dir), "%s/dir", above);
    ksnprintf(sub, sizeof(sub), "%s/sub", dir);
    ksnprintf(file, sizeof(file), "%s/file", sub);
    ksnprintf(beside, sizeof(beside), "%s/beside", above);
    ksnprintf(new, sizeof(new), "%s/new", sub);
    int fd = -1;
    EXPECT(0, vfs_mkdir(above));
    EXPECT(0, vfs_mkdir(dir));
    EXPECT(0, vfs_mkdir(sub));
    EXPECT(1, (fd = vfs_open(file, VFS_WRITE | VFS_CREATE)) >= 0);
    EXPECT(0, vfs_close(fd));
    EXPECT(1, (fd = vfs_open(beside, VFS_WRITE | VFS_CREATE)) >= 0);
    EXPECT(0, vfs_close(fd));

    /* A directory: what is in it at any depth, itself, and the way to it. */
    EXPECT(0, vfs_keep(dir, &other));
    EXPECT(VFS_ERR_KEPT, vfs_keep(beside, thread_current()));   /* one thread at a time */
    EXPECT(VFS_ERR_KEPT, vfs_open(new, VFS_WRITE | VFS_CREATE));
    EXPECT(VFS_ERR_KEPT, vfs_open(new, VFS_READ | VFS_CREATE));
    EXPECT(VFS_ERR_KEPT, vfs_open(file, VFS_WRITE));
    EXPECT(VFS_ERR_KEPT, vfs_open(file, VFS_WRITE | VFS_TRUNCATE));
    EXPECT(VFS_ERR_KEPT, vfs_mkdir(new));
    EXPECT(VFS_ERR_KEPT, vfs_unlink(file));
    EXPECT(VFS_ERR_KEPT, vfs_rename(file, new));
    EXPECT(VFS_ERR_KEPT, vfs_rename(file, in_base("/new")));
    EXPECT(VFS_ERR_KEPT, vfs_rename(beside, new));
    EXPECT(VFS_ERR_KEPT, vfs_rename(beside, file));
    EXPECT(VFS_ERR_KEPT, vfs_rename(sub, in_base("/new")));
    EXPECT(VFS_ERR_KEPT, vfs_rename(dir, in_base("/new")));
    EXPECT(VFS_ERR_KEPT, vfs_rename(above, in_base("/new")));
    EXPECT(VFS_ERR_KEPT, vfs_rmdir(dir));
    EXPECT(VFS_ERR_KEPT, vfs_rmdir(above));     /* so tree_remove does not even begin */
    EXPECT(1, (fd = vfs_open(file, VFS_READ)) >= 0);
    EXPECT(0, vfs_close(fd));
    EXPECT(1, (fd = vfs_open(beside, VFS_WRITE | VFS_TRUNCATE)) >= 0);
    EXPECT(0, vfs_close(fd));
    vfs_let_go(thread_current());               /* keeps nothing */
    EXPECT(VFS_ERR_KEPT, vfs_unlink(file));
    vfs_let_go(&other);

    /* A file, but not the others in its directory. */
    EXPECT(0, vfs_keep(file, &other));
    EXPECT(VFS_ERR_KEPT, vfs_unlink(file));
    EXPECT(VFS_ERR_KEPT, vfs_open(file, VFS_WRITE));
    EXPECT(VFS_ERR_KEPT, vfs_rename(beside, file));
    EXPECT(VFS_ERR_KEPT, vfs_rename(sub, in_base("/new")));
    EXPECT(0, vfs_mkdir(new));
    EXPECT(0, vfs_rmdir(new));
    vfs_let_go(&other);

    /* Something new, which is kept from the start, and next to it what was there. */
    EXPECT(0, vfs_keep(dir, &other));
    EXPECT(VFS_ERR_EXISTS, vfs_keep_new(beside, VFS_FILE, &other));
    EXPECT(VFS_ERR_KEPT, vfs_keep_new(copy, VFS_DIR, thread_current()));
    EXPECT(VFS_ERR_NOT_FOUND, vfs_stat(copy, &st));
    EXPECT(0, vfs_keep_new(copy, VFS_DIR, &other));
    EXPECT(VFS_ERR_KEPT, vfs_keep(beside, &other));     /* there is no third place */
    EXPECT(VFS_ERR_KEPT, vfs_mkdir(in_copy));
    EXPECT(VFS_ERR_KEPT, vfs_rename(beside, in_copy));
    EXPECT(VFS_ERR_KEPT, vfs_rename(copy, in_base("/new")));
    EXPECT(VFS_ERR_KEPT, vfs_rmdir(copy));
    EXPECT(VFS_ERR_KEPT, vfs_unlink(file));
    vfs_let_go(&other);                         /* of both */
    EXPECT(0, vfs_mkdir(in_copy));
    EXPECT(0, vfs_rmdir(in_copy));
    EXPECT(0, vfs_rmdir(copy));
    EXPECT(0, vfs_keep_new(copy, VFS_FILE, &other));
    EXPECT(VFS_ERR_KEPT, vfs_open(copy, VFS_WRITE));
    EXPECT(VFS_ERR_KEPT, vfs_unlink(copy));
    EXPECT(VFS_ERR_KEPT, vfs_rename(copy, new));
    EXPECT(VFS_ERR_KEPT, vfs_rename(above, in_base("/new")));
    EXPECT(0, vfs_mkdir(new));
    EXPECT(0, vfs_rmdir(new));
    vfs_let_go(&other);
    EXPECT(0, vfs_unlink(copy));

    /* The one that keeps it can change all of it, and then it is over. */
    EXPECT(0, vfs_keep(dir, thread_current()));
    EXPECT(0, vfs_unlink(file));
    EXPECT(0, vfs_rmdir(sub));
    EXPECT(0, vfs_rmdir(dir));
    vfs_let_go(thread_current());
    EXPECT(0, vfs_unlink(beside));
    EXPECT(0, vfs_rmdir(above));
    EXPECT(VFS_ERR_NOT_FOUND, vfs_keep(dir, &other));
    EXPECT(VFS_ERR_NOT_FOUND, vfs_stat(above, &st));
    return 0;
}

static int test_kept(void)
{
    int r = check_kept();
    vfs_let_go(&other);                         /* after a failure, too */
    vfs_let_go(thread_current());
    return r;
}

/* Directories inside each other, reached from the top, back up with "..", and after the top
 * one was renamed. text has room for the longest path. */
static int test_nested(char *text)
{
    struct vfs_stat st;
    char *end = text + ksnprintf(text, 32, "%s/deep", base);
    EXPECT(0, vfs_mkdir(text));
    for (int i = 0; i < DEPTH; i++) {
        memcpy(end, "/d", 3);
        end += 2;
        EXPECT(0, vfs_mkdir(text));
    }
    EXPECT(VFS_ERR_INTO_ITSELF, vfs_rename(in_base("/deep"), text));
    char *up = end;
    for (int i = 0; i < DEPTH; i++, up += 3)
        memcpy(up, "/..", 4);
    memcpy(up, "/file", 6);
    int fd = vfs_open(text, VFS_WRITE | VFS_CREATE);
    EXPECT(3, vfs_write(fd, "top", 3));
    EXPECT(0, vfs_close(fd));
    EXPECT(0, vfs_stat(in_base("/deep/file"), &st));
    EXPECT(3, st.size);
    EXPECT(0, vfs_unlink(in_base("/deep/file")));

    EXPECT(0, vfs_rename(in_base("/deep"), in_base("/down")));
    *end = '\0';
    EXPECT(VFS_ERR_NOT_FOUND, vfs_stat(text, &st));
    memcpy(text + strlen(base) + 1, "down", 4);
    while (end > text + strlen(base) + 5) {
        *end = '\0';
        EXPECT(0, vfs_rmdir(text));
        end -= 2;
    }
    EXPECT(0, vfs_rmdir(in_base("/down")));
    kprintf("fstest: %u directories inside each other, renamed and removed\n", DEPTH);
    return 0;
}

/* A log file: many small appends through a descriptor of its own, read back at the end. */
static int test_appends(uint8_t *buf, uint32_t count)
{
    int out = vfs_open(in_base("/log"), VFS_WRITE | VFS_CREATE | VFS_APPEND);
    int in = vfs_open(in_base("/log"), VFS_READ);
    uint32_t total = 0, at = 0;
    int32_t n;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t len = 1 + rng() % 300;
        for (uint32_t k = 0; k < len; k++)
            buf[k] = (uint8_t)((total + k) % 253);
        EXPECT(0, vfs_seek(out, 0, VFS_SEEK_START));    /* must not matter */
        EXPECT(len, vfs_write(out, buf, len));
        total += len;
    }
    while ((n = vfs_read(in, buf, IO_LIMIT)) > 0)
        for (int32_t k = 0; k < n; k++, at++)
            if (buf[k] != (uint8_t)(at % 253))
                FAIL("byte %u of the appended file is wrong\n", at);
    EXPECT(total, at);
    EXPECT(0, vfs_close(in));
    EXPECT(0, vfs_close(out));
    EXPECT(0, vfs_unlink(in_base("/log")));
    kprintf("fstest: %u appends, %u KiB\n", count, total / 1024);
    return 0;
}

/* Mounts file systems until the mount table is full. How many fit depends on what else is
 * mounted. */
static int test_mount_table(void)
{
    char path[40];
    int count = 0, r;
    for (;; count++) {
        ksnprintf(path, sizeof(path), BASE "/mount%d", count);
        if ((r = mount_new(path)) != 0)
            break;
    }
    while (count-- > 0) {
        ksnprintf(path, sizeof(path), BASE "/mount%d", count);
        EXPECT(0, vfs_unmount(path));
        EXPECT(0, vfs_rmdir(path));
    }
    EXPECT(VFS_ERR_TOO_MANY_MOUNTS, r);
    return 0;
}

/* The limits of a file and of the tables, long names, and paths that name no entry. */
static int test_limits(void)
{
    static char path[sizeof(BASE) + 1 + VFS_NAME_MAX + 1];
    struct heap_stats before, after;
    struct vfs_stat st;
    int fds[VFS_OPEN_MAX], count = 0, fd, r;
    char c = 1;

    memset(path, 'n', sizeof(path));
    memcpy(path, BASE "/", sizeof(BASE));
    path[sizeof(path) - 1] = '\0';              /* VFS_NAME_MAX + 1 long */
    EXPECT(VFS_ERR_NAME_TOO_LONG, vfs_mkdir(path));
    path[sizeof(path) - 2] = '\0';
    EXPECT(0, vfs_mkdir(path));
    EXPECT(0, vfs_stat(path, &st));
    EXPECT(0, vfs_rmdir(path));

    if ((fd = vfs_open(BASE "/big", VFS_READ | VFS_WRITE | VFS_CREATE)) < 0)
        FAIL("%s\n", vfs_error_text(fd));
    EXPECT(0, vfs_truncate(fd, VFS_SIZE_MAX));  /* all of it a gap, which takes no memory */
    EXPECT(1, vfs_seek(fd, -1, VFS_SEEK_END) == (int64_t)VFS_SIZE_MAX - 1);
    EXPECT(1, vfs_read(fd, &c, 1));
    EXPECT(0, c);
    EXPECT(VFS_ERR_TOO_BIG, vfs_write(fd, "x", 1));
    EXPECT(VFS_ERR_INVALID, vfs_seek(fd, 1, VFS_SEEK_CURRENT));
    EXPECT(VFS_ERR_INVALID, vfs_seek(fd, -1, VFS_SEEK_START));
    /* A write far out makes a long table of blocks. It must go when the write fails, and when
     * the file is cut. */
    EXPECT(1000000, vfs_seek(fd, 1000000, VFS_SEEK_START));
    heap_get_stats(&before);
    heap_fail_after(1);
    r = vfs_write(fd, "x", 1);
    heap_fail_after(-1);
    heap_get_stats(&after);
    EXPECT(VFS_ERR_NO_MEMORY, r);
    EXPECT(before.own_bytes, after.own_bytes);
    EXPECT(1, vfs_write(fd, "x", 1));
    EXPECT(999999, vfs_seek(fd, 999999, VFS_SEEK_START));
    EXPECT(2, vfs_read(fd, path, 2));
    EXPECT(0, path[0]);
    EXPECT('x', path[1]);
    EXPECT(0, vfs_seek(fd, 0, VFS_SEEK_START));
    EXPECT(1, vfs_write(fd, "x", 1));
    EXPECT(0, vfs_truncate(fd, 1));
    heap_get_stats(&after);                     /* one block and a short table are left */
    EXPECT(1, after.own_bytes < before.own_bytes + 4096 + 100);
    EXPECT(0, vfs_truncate(fd, 0));
    heap_get_stats(&after);
    EXPECT(before.own_bytes, after.own_bytes);
    EXPECT(0, vfs_close(fd));
    EXPECT(0, vfs_unlink(BASE "/big"));

    /* With every descriptor taken, no file may be made for want of one. */
    while ((fd = vfs_open(BASE, VFS_READ)) >= 0 && count < VFS_OPEN_MAX)
        fds[count++] = fd;
    int made = vfs_open(BASE "/one", VFS_WRITE | VFS_CREATE), copied = vfs_dup(fds[0]);
    for (int i = 0; i < count; i++)
        vfs_close(fds[i]);
    EXPECT(VFS_ERR_TOO_MANY_OPEN, fd);
    EXPECT(VFS_ERR_TOO_MANY_OPEN, made);
    EXPECT(VFS_ERR_TOO_MANY_OPEN, copied);
    EXPECT(VFS_ERR_NOT_FOUND, vfs_stat(BASE "/one", &st));
    EXPECT(VFS_ERR_INVALID, vfs_open(BASE "/one", VFS_CREATE));
    EXPECT(VFS_ERR_INVALID, vfs_open(BASE "/one", VFS_READ | VFS_TRUNCATE));
    EXPECT(VFS_ERR_BAD_FD, vfs_close(VFS_OPEN_MAX));
    EXPECT(VFS_ERR_BAD_FD, vfs_close(-1));

    EXPECT(VFS_ERR_EXISTS, vfs_mkdir(BASE "/m/.."));
    EXPECT(VFS_ERR_IS_DIR, vfs_unlink(BASE "/."));
    EXPECT(VFS_ERR_INVALID, vfs_rmdir(BASE "/."));
    EXPECT(VFS_ERR_INVALID, vfs_rename(BASE "/m/.", BASE "/new"));
    EXPECT(VFS_ERR_BUSY, vfs_rename("/", BASE "/new"));
    EXPECT(0, vfs_mkdir(BASE "/old"));
    EXPECT(VFS_ERR_EXISTS, vfs_rename(BASE "/old", BASE "/m/.."));
    EXPECT(VFS_ERR_NAME, vfs_rename(BASE "/old", BASE "/\x7f"));
    EXPECT(0, vfs_rmdir(BASE "/old"));

    const char *unknown = vfs_error_text(VFS_ERR_KEPT - 1);     /* after the last one */
    for (int error = VFS_ERR_KEPT; error < 0; error++)
        if (vfs_error_text(error) == unknown)
            FAIL("error %d has no text\n", error);
    return test_mount_table();
}

static int32_t write_file(const char *path, const uint8_t *data, uint32_t len)
{
    int fd = vfs_open(path, VFS_WRITE | VFS_CREATE);
    if (fd < 0)
        return fd;
    int32_t n = vfs_write(fd, data, len);
    vfs_close(fd);
    return n;
}

/* Somebody with handles and a current directory of its own, as a process will be. */
struct owner {
    struct handle_table handles;
    struct path cwd;
};

/* Reads the next byte through a handle of o, which must be want. */
static int check_next(struct owner *o, int handle, char want)
{
    char c = 0;
    struct file *f = file_get(&o->handles, handle);
    if (!f)
        FAIL("handle %d is not open\n", handle);
    int32_t n = file_read(f, &c, 1);
    file_put(f);
    EXPECT(1, n);
    EXPECT(want, c);
    return 0;
}

/* Does path lead to want, for o? */
static int check_resolved(struct owner *o, const char *path, const char *want)
{
    struct path p;
    int r = cwd_resolve(&o->cwd, &p, path), same = strcmp(path_text(&p), want) == 0;
    path_free(&p);
    EXPECT(0, r);
    EXPECT(1, same);
    return 0;
}

static int check_owners(struct owner *a, struct owner *b)
{
    struct vfs_stat st;
    /* The same numbers in both, for different files, and none of them in the kernel's table. */
    EXPECT(0, vfs_mkdir(BASE "/own"));
    EXPECT(3, write_file(BASE "/own/f", (const uint8_t *)"abc", 3));
    EXPECT(3, write_file(BASE "/own/g", (const uint8_t *)"xyz", 3));
    int before = vfs_open(BASE, VFS_READ);
    EXPECT(0, vfs_close(before));
    EXPECT(0, file_open_in(&a->handles, BASE "/own/f", VFS_READ));
    EXPECT(0, file_open_in(&b->handles, BASE "/own/g", VFS_READ));
    int after = vfs_open(BASE, VFS_READ);
    EXPECT(0, vfs_close(after));
    EXPECT(before, after);
    if (check_next(a, 0, 'a') != 0 || check_next(b, 0, 'x') != 0)
        return -1;

    /* b gets what a has open, as a program does from who starts it: they share the position. The
     * file stays open for b when a closes it, also without a name. */
    struct object *shared = handle_get(&a->handles, 0, NULL);
    int handle = handle_reserve(&b->handles);
    handle_set(&b->handles, handle, shared);
    EXPECT(1, handle);
    if (check_next(b, 1, 'b') != 0 || check_next(b, 0, 'y') != 0)
        return -1;
    EXPECT(1, file_get(&a->handles, 1) == NULL);
    EXPECT(0, handle_close(&a->handles, 0));
    EXPECT(-1, handle_close(&a->handles, 0));
    EXPECT(0, vfs_unlink(BASE "/own/f"));
    if (check_next(b, 1, 'c') != 0)
        return -1;

    /* Without a free handle no file is made. */
    while (handle_reserve(&a->handles) >= 0)
        ;
    EXPECT(VFS_ERR_TOO_MANY_OPEN, file_open_in(&a->handles, BASE "/own/h", VFS_WRITE | VFS_CREATE));
    EXPECT(VFS_ERR_NOT_FOUND, vfs_stat(BASE "/own/h", &st));
    /* And without a file no handle is taken. */
    EXPECT(VFS_ERR_NOT_FOUND, file_open_in(&b->handles, BASE "/own/h", VFS_READ));
    EXPECT(2, handle_reserve(&b->handles));

    /* The current directories. */
    EXPECT(0, cwd_change(&a->cwd, BASE "/m/..//own/."));
    EXPECT(0, path_copy(&b->cwd, &a->cwd));
    EXPECT(0, cwd_change(&b->cwd, BASE));
    EXPECT(VFS_ERR_NOT_DIR, cwd_change(&b->cwd, BASE "/own/g"));
    EXPECT(VFS_ERR_NOT_FOUND, cwd_change(&b->cwd, BASE "/none"));
    if (check_resolved(a, "g", BASE "/own/g") != 0 || check_resolved(b, "g", BASE "/g") != 0 ||
        check_resolved(b, "/g", "/g") != 0)
        return -1;

    /* All that b still has goes at once. */
    handle_close_all(&b->handles);
    for (int i = 0; i < HANDLE_MAX; i++)
        EXPECT(1, handle_get(&b->handles, i, NULL) == NULL);
    EXPECT(0, vfs_unlink(BASE "/own/g"));
    EXPECT(0, vfs_rmdir(BASE "/own"));
    return 0;
}

static int test_owners(void)
{
    struct owner *o = kzalloc(2 * sizeof(*o));
    if (!o)
        FAIL("no memory for two owners\n");
    path_init(&o[0].cwd);
    path_init(&o[1].cwd);
    int r = check_owners(&o[0], &o[1]);
    for (int i = 0; i < 2; i++) {
        handle_close_all(&o[i].handles);        /* after a failure, too */
        path_free(&o[i].cwd);
    }
    kfree(o);
    return r;
}

static int make_directory(void)
{
    return vfs_mkdir(BASE "/no/new");
}

static int make_file(void)
{
    int fd = vfs_open(BASE "/no/new", VFS_WRITE | VFS_CREATE);
    return fd < 0 ? fd : vfs_close(fd);
}

static int empty_file(void)
{
    int fd = vfs_open(BASE "/no/file", VFS_WRITE | VFS_TRUNCATE);
    return fd < 0 ? fd : vfs_close(fd);
}

static int replace_file(void)
{
    return vfs_rename(BASE "/no/file", BASE "/no/other");
}

/* Lets the heap run out at the first allocation of each call, then at the second and so on,
 * until the call gets through. Every time it fails, the tree and the heap must be as they
 * were. A write may stop halfway instead: the file must then have just the bytes that
 * vfs_write counted. */
static int test_no_memory(uint8_t *data, uint8_t *buf)
{
    static int (*const calls[])(void) = { make_directory, make_file, empty_file, replace_file };
    struct heap_stats before, after;
    struct vfs_stat st;
    uint32_t failures = 0;

    for (uint32_t i = 0; i < FILE_LIMIT; i++)
        data[i] = (uint8_t)(1 + i % 251);
    EXPECT(0, vfs_mkdir(BASE "/no"));
    for (unsigned c = 0; c < sizeof(calls) / sizeof(calls[0]); c++) {
        EXPECT(100, write_file(BASE "/no/file", data, 100));
        EXPECT(200, write_file(BASE "/no/other", data, 200));
        int r = VFS_ERR_NO_MEMORY;
        for (int n = 0; r != 0; n++, failures++) {
            heap_get_stats(&before);
            heap_fail_after(n);
            r = calls[c]();
            heap_fail_after(-1);
            heap_get_stats(&after);
            if (r == 0)
                break;
            EXPECT(VFS_ERR_NO_MEMORY, r);
            EXPECT(before.own_bytes, after.own_bytes);
            EXPECT(VFS_ERR_NOT_FOUND, vfs_stat(BASE "/no/new", &st));
            EXPECT(0, vfs_stat(BASE "/no/file", &st));
            EXPECT(100, st.size);
            EXPECT(0, vfs_stat(BASE "/no/other", &st));
            EXPECT(200, st.size);
        }
        vfs_rmdir(BASE "/no/new");
        vfs_unlink(BASE "/no/new");
        vfs_unlink(BASE "/no/file");
        EXPECT(0, vfs_unlink(BASE "/no/other"));
    }

    int32_t written = 0;
    for (int n = 0; written != (int32_t)FILE_LIMIT; n++, failures++) {
        heap_fail_after(n);
        written = write_file(BASE "/no/file", data, FILE_LIMIT);
        heap_fail_after(-1);
        int found = vfs_stat(BASE "/no/file", &st);
        if (written < 0 && written != VFS_ERR_NO_MEMORY)
            FAIL("vfs_write without memory: %s\n", vfs_error_text(written));
        if (found != 0) {
            EXPECT(VFS_ERR_NOT_FOUND, found);
            EXPECT(VFS_ERR_NO_MEMORY, written);
            continue;
        }
        EXPECT(written < 0 ? 0 : written, st.size);
        int fd = vfs_open(BASE "/no/file", VFS_READ);
        EXPECT(st.size, vfs_read(fd, buf, FILE_LIMIT));
        EXPECT(0, vfs_close(fd));
        EXPECT(0, memcmp(buf, data, st.size));
        EXPECT(0, vfs_unlink(BASE "/no/file"));
    }
    EXPECT(0, vfs_rmdir(BASE "/no"));
    kprintf("fstest: %u calls failed without memory and changed nothing else\n", failures);
    return 0;
}

/* ---------- the model ---------- */

struct model_object {
    enum vfs_type type;
    uint32_t size;
    uint8_t *data;                              /* a file: FILE_LIMIT bytes, zero from size on */
    uint32_t users;                             /* its entry and its open files */
};

struct entry {
    struct model_object *object;                /* NULL: free */
    char path[PATH_SIZE];
};

struct opened {
    struct model_object *object;
    int flags;
    uint32_t pos;
    uint32_t handles;
};

struct handle {
    struct opened *opened;                      /* NULL: free */
    int fd;
};

/* A path for the VFS and what the model makes of it. */
struct target {
    char text[TEXT_SIZE];                       /* with detours */
    char dir[PATH_SIZE], path[PATH_SIZE];       /* the plain path up to its last name, and whole */
    int slash;                                  /* text ends in '/' */
    int error;                                  /* what following text up to its last name gives */
};

/* A directory that stays open, as the one that the Files app shows, and what was known about it
 * after the last call: that must be enough to notice every change of it. */
struct watch {
    struct file *file;                          /* NULL: free */
    struct model_object *object;
    char path[PATH_SIZE];
    uint32_t moves, changed;                    /* vfs_moves() and file_changes() */
    uint32_t print;                             /* of its listing */
};

struct model {
    struct entry entries[ENTRIES];
    struct handle handles[HANDLES];
    struct watch watches[WATCHES];
    struct target a, b;                         /* of this call, or with an empty dir and path */
    char resized[PATH_SIZE];                    /* the directory of a file with a new size, or "" */
    char other[PATH_SIZE];
    uint8_t buf[FILE_LIMIT], data[FILE_LIMIT];
    uint32_t done, refused;                     /* calls that succeeded, and that had to fail */
};

static char fold(char c)
{
    return c >= 'a' && c <= 'z' ? c - 32 : c;
}

/* Are the paths equal up to byte n? On a disk the case of letters does not count. */
static int same(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] && !(on_disk && fold(a[i]) == fold(b[i])))
            return 0;
        if (!a[i])
            return 1;
    }
    return 1;
}

static struct entry *find(struct model *m, const char *path)
{
    for (int i = 0; i < ENTRIES; i++)
        if (m->entries[i].object && same(m->entries[i].path, path, PATH_SIZE))
            return &m->entries[i];
    return NULL;
}

/* The entry that leads to an object, or NULL if it was removed. */
static struct entry *entry_of(struct model *m, const struct model_object *o)
{
    for (int i = 0; i < ENTRIES; i++)
        if (m->entries[i].object == o)
            return &m->entries[i];
    return NULL;
}

static char *last_slash(char *path)
{
    char *end = path + strlen(path);
    while (*end != '/')
        end--;
    return end;
}

/* Is path in dir or anywhere below it? */
static int is_below(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    return same(path, dir, n) && path[n] == '/';
}

static int is_child(const char *path, const char *dir)
{
    if (!is_below(path, dir))
        return 0;
    for (path += strlen(dir) + 1; *path; path++)
        if (*path == '/')
            return 0;
    return 1;
}

static int has_children(struct model *m, const char *dir)
{
    for (int i = 0; i < ENTRIES; i++)
        if (m->entries[i].object && is_child(m->entries[i].path, dir))
            return 1;
    return 0;
}

/* Is the directory in the file system mounted at INNER? */
static int in_inner(const char *dir)
{
    return strcmp(dir, INNER) == 0 || is_below(dir, INNER);
}

static void let_go(struct model_object *o)
{
    if (--o->users == 0) {
        kfree(o->data);
        kfree(o);
    }
}

static void remove_entry(struct entry *e)
{
    let_go(e->object);
    e->object = NULL;
}

static struct entry *add_entry(struct model *m, const char *path, enum vfs_type type)
{
    struct entry *e = m->entries;
    while (e < m->entries + ENTRIES && e->object)
        e++;
    struct model_object *o = e < m->entries + ENTRIES ? kzalloc(sizeof(*o)) : NULL;
    if (o && type == VFS_FILE && !(o->data = kzalloc(FILE_LIMIT))) {
        kfree(o);
        o = NULL;
    }
    if (!o)
        return NULL;
    o->type = type;
    o->users = 1;
    e->object = o;
    ksnprintf(e->path, sizeof(e->path), "%s", path);
    return e;
}

/* Can the model take another entry? Directories get a third of it, or they would crowd out
 * the files. */
static int has_room(struct model *m, enum vfs_type type)
{
    int all = 0, dirs = 0;
    for (int i = 0; i < ENTRIES; i++) {
        const struct model_object *o = m->entries[i].object;
        all += o != NULL;
        dirs += o && o->type == VFS_DIR;
    }
    return all < ENTRIES && (type == VFS_FILE || dirs < ENTRIES / 3);
}

/* A random entry of dir, or only of its directories, or NULL. */
static const char *random_child(struct model *m, const char *dir, int only_dirs)
{
    uint32_t first = rng() % ENTRIES;
    for (uint32_t i = 0; i < ENTRIES; i++) {
        const struct entry *e = &m->entries[(first + i) % ENTRIES];
        if (e->object && is_child(e->path, dir) && (!only_dirs || e->object->type == VFS_DIR))
            return e->path + strlen(dir) + 1;
    }
    return NULL;
}

/* One of a few names, so that calls often meet something that exists. */
static const char *random_name(void)
{
    static const char *const names[] = {
        "a",    "b",        "c",        "m",
        "A",    "..a",      "file.txt", "a name with spaces that is longer than others",
        "FILE", "File.Txt",
    };
    return names[rng() % (sizeof(names) / sizeof(names[0]))];
}

/* Makes a random path: up to five directories, most of which exist, with detours through ".",
 * ".." and extra slashes, then a name, which in at least old out of 8 paths exists if there is
 * anything in the directory. Returns 0 if it does not fit. */
static int random_target(struct model *m, struct target *t, uint32_t old)
{
    int n = ksnprintf(t->text, sizeof(t->text), "%s", base), below = 0;
    const char *name;
    ksnprintf(t->dir, sizeof(t->dir), "%s", base);
    t->error = 0;
    for (uint32_t steps = rng() % 6; steps > 0; steps--) {
        const char *slash = rng() % 8 ? "/" : "//";
        uint32_t kind = rng() % 10;
        if (n > TEXT_SIZE - 110)
            return 0;
        if (kind == 0) {
            n += ksnprintf(t->text + n, sizeof(t->text) - n, "%s.", slash);
        } else if (kind == 1 && below > 0) {
            n += ksnprintf(t->text + n, sizeof(t->text) - n, "%s..", slash);
            *last_slash(t->dir) = '\0';
            below--;
        } else {
            name = random_child(m, t->dir, rng() % 20 != 0);
            if (!name && rng() % 10)
                break;
            if (!name)
                name = random_name();
            n += ksnprintf(t->text + n, sizeof(t->text) - n, "%s%s", slash, name);
            if (ksnprintf(m->other, PATH_SIZE, "%s/%s", t->dir, name) >= PATH_SIZE)
                return 0;
            memcpy(t->dir, m->other, PATH_SIZE);
            below++;
            const struct entry *e = find(m, t->dir);
            if (!t->error && !e)
                t->error = VFS_ERR_NOT_FOUND;
            else if (!t->error && e->object->type != VFS_DIR)
                t->error = VFS_ERR_NOT_DIR;
        }
    }
    name = rng() % 8 < old ? random_child(m, t->dir, 0) : NULL;
    if (!name)
        name = random_name();
    t->slash = rng() % 20 == 0;
    ksnprintf(t->text + n, sizeof(t->text) - n, "/%s%s", name, t->slash ? "/" : "");
    return ksnprintf(t->path, PATH_SIZE, "%s/%s", t->dir, name) < PATH_SIZE;
}

/* Compares what a call returned with the model, and counts it. */
static int expect(struct model *m, const char *call, const struct target *t, int got, int want)
{
    if (got != want)
        FAIL("%s(%s) returned %d (%s), expected %d (%s)\n", call, t->text, got, vfs_error_text(got),
             want, vfs_error_text(want));
    if (want < 0)
        m->refused++;
    else
        m->done++;
    return 0;
}

/* ---------- random calls ---------- */

static int random_open(struct model *m)
{
    struct target *t = &m->a;
    struct handle *h = &m->handles[rng() % HANDLES];
    if (h->opened || !random_target(m, t, 5))
        return 0;
    int flags = 1 + (int)(rng() % 3);           /* VFS_READ, VFS_WRITE or both */
    if (rng() % 2)
        flags |= VFS_CREATE | (rng() % 4 ? 0 : VFS_EXCLUSIVE);
    if (flags & VFS_WRITE)
        flags |= (rng() % 4 ? 0 : VFS_TRUNCATE) | (rng() % 4 ? 0 : VFS_APPEND);

    struct entry *e = find(m, t->path);
    int want = t->error;
    if (!want && !e && (!(flags & VFS_CREATE) || t->slash))
        want = flags & VFS_CREATE ? VFS_ERR_IS_DIR : VFS_ERR_NOT_FOUND;
    else if (!want && e && (flags & VFS_EXCLUSIVE))
        want = VFS_ERR_EXISTS;
    else if (!want && e && t->slash && e->object->type == VFS_FILE)
        want = VFS_ERR_NOT_DIR;
    else if (!want && e && e->object->type == VFS_DIR && flags != VFS_READ)
        want = VFS_ERR_IS_DIR;
    if (!want && !e && !has_room(m, VFS_FILE))
        return 0;

    int fd = vfs_open(t->text, flags);
    if (fd >= 0)
        h->fd = fd;
    if (expect(m, "vfs_open", t, fd < 0 ? fd : 0, want) != 0)
        return -1;
    if (want)
        return 0;
    if (!e)
        e = add_entry(m, t->path, VFS_FILE);
    struct opened *o = kzalloc(sizeof(*o));
    if (!e || !o)
        FAIL("no memory for the model\n");
    if (flags & VFS_TRUNCATE) {
        memset(e->object->data, 0, e->object->size);
        e->object->size = 0;
    }
    o->object = e->object;
    o->object->users++;
    o->flags = flags;
    o->handles = 1;
    h->opened = o;
    return 0;
}

static int close_handle(struct handle *h)
{
    EXPECT(0, vfs_close(h->fd));
    if (--h->opened->handles == 0) {
        let_go(h->opened->object);
        kfree(h->opened);
    }
    h->opened = NULL;
    return 0;
}

static int random_dup(struct model *m, struct handle *h)
{
    struct handle *copy = &m->handles[rng() % HANDLES];
    if (copy->opened)
        return 0;
    if ((copy->fd = vfs_dup(h->fd)) < 0)
        FAIL("vfs_dup: %s\n", vfs_error_text(copy->fd));
    copy->opened = h->opened;
    h->opened->handles++;
    return 0;
}

/* Reads, writes, seeks or cuts through a random descriptor. */
static int random_io(struct model *m, struct handle *h)
{
    struct opened *o = h->opened;
    struct model_object *f = o->object;
    uint32_t len = rng() % (rng() % 2 ? 100 : IO_LIMIT);
    struct vfs_stat st;

    if (f->type == VFS_DIR) {
        EXPECT(VFS_ERR_IS_DIR, vfs_read(h->fd, m->buf, 1));
        EXPECT(VFS_ERR_IS_DIR, vfs_write(h->fd, m->buf, 1));
        EXPECT(VFS_ERR_IS_DIR, vfs_truncate(h->fd, 0));
        return 0;
    }
    switch (rng() % 7) {
    case 0:
    case 1:
        if (!(o->flags & VFS_READ)) {
            EXPECT(VFS_ERR_ACCESS, vfs_read(h->fd, m->buf, len));
            break;
        }
        uint32_t left = o->pos < f->size ? f->size - o->pos : 0, n = len < left ? len : left;
        EXPECT(n, vfs_read(h->fd, m->buf, len));
        if (memcmp(m->buf, f->data + o->pos, n) != 0)
            FAIL("%u bytes read at %u are wrong\n", n, o->pos);
        o->pos += n;
        break;
    case 2:
    case 3:
    case 4:
        if (!(o->flags & VFS_WRITE)) {
            EXPECT(VFS_ERR_ACCESS, vfs_write(h->fd, m->buf, len));
            break;
        }
        uint32_t pos = o->flags & VFS_APPEND ? f->size : o->pos;
        if (len > FILE_LIMIT - pos)
            len = FILE_LIMIT - pos;
        if (len == 0)
            break;
        for (uint32_t i = 0; i < len; i++)
            m->buf[i] = (uint8_t)(rng() >> 8);
        EXPECT(len, vfs_write(h->fd, m->buf, len));
        memcpy(f->data + pos, m->buf, len);
        o->pos = pos + len;
        if (o->pos > f->size)
            f->size = o->pos;
        break;
    case 5: {
        enum vfs_whence whence = (enum vfs_whence)(rng() % 3);
        uint32_t to = rng() % (rng() % 4 ? f->size + 1 : FILE_LIMIT);
        uint32_t base = whence == VFS_SEEK_START ? 0 : whence == VFS_SEEK_END ? f->size : o->pos;
        EXPECT(to, vfs_seek(h->fd, (int64_t)to - base, whence));
        o->pos = to;
        break;
    }
    default:
        len = rng() % (rng() % 4 ? f->size + 1 : FILE_LIMIT);
        EXPECT(o->flags & VFS_WRITE ? 0 : VFS_ERR_ACCESS, vfs_truncate(h->fd, len));
        if (!(o->flags & VFS_WRITE))
            break;
        if (len < f->size)
            memset(f->data + len, 0, f->size - len);
        f->size = len;
    }
    EXPECT(0, vfs_fstat(h->fd, &st));
    EXPECT(f->size, st.size);
    m->done++;
    return 0;
}

static int random_mkdir(struct model *m)
{
    struct target *t = &m->a;
    if (!random_target(m, t, 1))
        return 0;
    int want = t->error ? t->error : find(m, t->path) ? VFS_ERR_EXISTS : 0;
    if (!want && !has_room(m, VFS_DIR))
        return 0;
    if (expect(m, "vfs_mkdir", t, vfs_mkdir(t->text), want) != 0)
        return -1;
    if (!want && !add_entry(m, t->path, VFS_DIR))
        FAIL("no memory for the model\n");
    return 0;
}

static int random_remove(struct model *m)
{
    struct target *t = &m->a;
    if (!random_target(m, t, 7))
        return 0;
    struct entry *e = find(m, t->path);
    int is_dir = e && e->object->type == VFS_DIR, want, got;
    if (rng() % 2) {
        want = t->error   ? t->error
               : !e       ? VFS_ERR_NOT_FOUND
               : is_dir   ? VFS_ERR_IS_DIR
               : t->slash ? VFS_ERR_NOT_DIR
                          : 0;
        got = expect(m, "vfs_unlink", t, vfs_unlink(t->text), want);
    } else {
        want = t->error                      ? t->error
               : !e                          ? VFS_ERR_NOT_FOUND
               : !is_dir                     ? VFS_ERR_NOT_DIR
               : strcmp(t->path, INNER) == 0 ? VFS_ERR_BUSY
               : has_children(m, t->path)    ? VFS_ERR_NOT_EMPTY
                                             : 0;
        got = expect(m, "vfs_rmdir", t, vfs_rmdir(t->text), want);
    }
    if (got == 0 && want == 0)
        remove_entry(e);
    return got;
}

static int random_rename(struct model *m)
{
    struct target *from = &m->a, *to = &m->b;
    if (!random_target(m, from, 7) || !random_target(m, to, 2))
        return 0;
    struct entry *e = find(m, from->path), *there = find(m, to->path), *known = NULL;
    int is_dir = e && e->object->type == VFS_DIR, onto = rng() % 3, want;
    if (onto == 2)                              /* vfs_rename_onto with a file, or none */
        known = rng() % 2 ? there : &m->entries[rng() % ENTRIES];
    if (known && !known->object)
        known = NULL;
    int replaces = there && !is_dir && there->object->type == VFS_FILE && (!onto || there == known);
    if (from->error)
        want = from->error;
    else if (!e)
        want = VFS_ERR_NOT_FOUND;
    else if (from->slash && !is_dir)
        want = VFS_ERR_NOT_DIR;
    else if (strcmp(from->path, INNER) == 0)
        want = VFS_ERR_BUSY;
    else if (to->error)
        want = to->error;
    else if (to->slash && !is_dir)
        want = VFS_ERR_NOT_DIR;
    else if (in_inner(from->dir) != in_inner(to->dir))
        want = VFS_ERR_CROSS_FS;
    else if (same(to->dir, from->path, PATH_SIZE) || is_below(to->dir, from->path))
        want = VFS_ERR_INTO_ITSELF;
    else if (there && there != e && !replaces)
        want = VFS_ERR_EXISTS;
    else
        want = 0;

    size_t from_len = strlen(from->path), to_len = strlen(to->path);
    for (int i = 0; !want && i < ENTRIES; i++)  /* the paths below it must still fit */
        if (m->entries[i].object && is_below(m->entries[i].path, from->path) &&
            strlen(m->entries[i].path) - from_len + to_len >= PATH_SIZE)
            return 0;
    struct file *open = NULL;
    if (known)
        EXPECT(0, file_open(known->path, VFS_READ, &open));
    int got = onto ? vfs_rename_onto(from->text, to->text, open) : vfs_rename(from->text, to->text);
    if (open)
        file_put(open);
    if (got != want)
        kprintf("fstest: renaming to %s\n", to->text);
    if (expect(m, onto ? "vfs_rename_onto" : "vfs_rename", from, got, want) != 0)
        return -1;
    if (want || there == e)
        return 0;
    if (there)
        remove_entry(there);
    for (int i = 0; i < ENTRIES; i++) {
        struct entry *x = &m->entries[i];
        if (x->object && (x == e || is_below(x->path, from->path))) {
            ksnprintf(m->other, PATH_SIZE, "%s%s", to->path, x->path + from_len);
            memcpy(x->path, m->other, PATH_SIZE);
        }
    }
    return 0;
}

static int random_stat(struct model *m)
{
    struct target *t = &m->a;
    struct vfs_stat st;
    if (!random_target(m, t, 7))
        return 0;
    const struct entry *e = find(m, t->path);
    int want = t->error                                  ? t->error
               : !e                                      ? VFS_ERR_NOT_FOUND
               : t->slash && e->object->type == VFS_FILE ? VFS_ERR_NOT_DIR
                                                         : 0;
    if (expect(m, "vfs_stat", t, vfs_stat(t->text, &st), want) != 0)
        return -1;
    if (!want && (st.type != e->object->type || st.size != e->object->size))
        FAIL("vfs_stat(%s) has the wrong type or size\n", t->text);
    return 0;
}

/* Lists dir and compares it with the model: every entry there once, and nothing else. */
static int check_listing(struct model *m, const char *dir)
{
    uint8_t seen[ENTRIES] = { 0 };
    struct vfs_dirent d;
    int fd = vfs_open(dir, VFS_READ), r;
    if (fd < 0)
        FAIL("%s: %s\n", dir, vfs_error_text(fd));
    while ((r = vfs_readdir(fd, &d, 1)) == 1) {
        ksnprintf(m->other, PATH_SIZE, "%s/%s", dir, d.name);
        struct entry *e = find(m, m->other);
        if (!e || seen[e - m->entries]++ || e->object->type != d.type || e->object->size != d.size)
            FAIL("%s should not be listed, or not like this\n", m->other);
    }
    EXPECT(0, r);
    EXPECT(0, vfs_close(fd));
    for (int i = 0; i < ENTRIES; i++)
        if (m->entries[i].object && !seen[i] && is_child(m->entries[i].path, dir))
            FAIL("%s is not listed\n", m->entries[i].path);
    return 0;
}

/* Compares every directory and every byte of every file with the model. */
static int check_all(struct model *m)
{
    if (check_listing(m, base) != 0)
        return -1;
    for (int i = 0; i < ENTRIES; i++) {
        const struct entry *e = &m->entries[i];
        if (!e->object)
            continue;
        if (e->object->type == VFS_DIR) {
            if (check_listing(m, e->path) != 0)
                return -1;
            continue;
        }
        int fd = vfs_open(e->path, VFS_READ);
        if (fd < 0)
            FAIL("%s: %s\n", e->path, vfs_error_text(fd));
        EXPECT(e->object->size, vfs_read(fd, m->buf, FILE_LIMIT));
        EXPECT(0, vfs_close(fd));
        if (memcmp(m->buf, e->object->data, e->object->size) != 0)
            FAIL("%s has the wrong contents\n", e->path);
    }
    return 0;
}

static int random_call(struct model *m)
{
    struct handle *h = &m->handles[rng() % HANDLES];
    uint32_t kind = rng() % 20;
    if (kind < 3)
        return random_open(m);
    if (kind < 5)
        return random_mkdir(m);
    if (kind < 7)
        return random_remove(m);
    if (kind < 10)
        return random_rename(m);
    if (kind < 11)
        return random_stat(m);
    if (!h->opened)
        return 0;
    if (kind < 12)
        return random_dup(m, h);
    if (kind < 13)
        return close_handle(h);
    struct model_object *f = h->opened->object;
    uint32_t size = f->size;
    int r = random_io(m, h);
    const struct entry *e = f->size != size ? entry_of(m, f) : NULL;
    if (e) {
        ksnprintf(m->resized, PATH_SIZE, "%s", e->path);
        *last_slash(m->resized) = '\0';
    }
    return r;
}

/* ---------- open directories ---------- */

/* A number for what the listing of dir shows, in any order. */
static uint32_t listing_print(struct model *m, const char *dir)
{
    uint32_t all = 0;
    for (int i = 0; i < ENTRIES; i++) {
        const struct entry *e = &m->entries[i];
        if (!e->object || !is_child(e->path, dir))
            continue;
        uint32_t print = e->object->size * 2 + (e->object->type == VFS_DIR);
        for (const char *c = e->path + strlen(dir); *c; c++)
            print = (print ^ (uint8_t)*c) * 0x01000193;
        all += print * print;
    }
    return all;
}

static void end_watch(struct watch *w)
{
    if (w->file) {
        file_put(w->file);
        let_go(w->object);
    }
    w->file = NULL;
}

/* Now and then another directory. */
static int random_watch(struct model *m)
{
    struct watch *w = &m->watches[rng() % WATCHES];
    const struct entry *e = &m->entries[rng() % ENTRIES];
    if (rng() % 16 || !e->object || e->object->type != VFS_DIR)
        return 0;
    end_watch(w);
    EXPECT(0, file_open(e->path, VFS_READ, &w->file));
    w->object = e->object;
    w->object->users++;
    memcpy(w->path, e->path, PATH_SIZE);
    w->moves = vfs_moves();
    w->changed = file_changes(w->file);
    w->print = listing_print(m, w->path);
    return 0;
}

/* After a call: do the numbers of the open directories tell what it changed, and nothing more? */
static int check_watches(struct model *m)
{
    for (struct watch *w = m->watches; w < m->watches + WATCHES; w++) {
        if (!w->file)
            continue;
        const struct entry *e = entry_of(m, w->object), *any = &m->entries[rng() % ENTRIES];
        uint32_t changed = file_changes(w->file), moves = vfs_moves();
        int here = e && same(e->path, w->path, PATH_SIZE);
        if (!here || rng() % 16 == 0) {
            int r = file_is_at(w->file, w->path);
            if (here ? r != 1 : r >= 0)
                FAIL("file_is_at(%s) returned %d\n", w->path, r);
            if (any->object && file_is_at(w->file, any->path) != (any->object == w->object))
                FAIL("file_is_at(%s) is wrong for %s\n", any->path, w->path);
        }
        if (!here && moves == w->moves && changed == w->changed)
            FAIL("%s is gone or has another name, and no number tells it\n", w->path);
        uint32_t print = e ? listing_print(m, e->path) : w->print;
        if (print != w->print && changed == w->changed)
            FAIL("%s has changed, but not its number\n", w->path);
        if (changed != w->changed && !same(w->path, m->a.dir, PATH_SIZE) &&
            !same(w->path, m->b.dir, PATH_SIZE) && !same(w->path, m->a.path, PATH_SIZE) &&
            !same(w->path, m->resized, PATH_SIZE))
            FAIL("the number of %s has changed, but nothing in it\n", w->path);
        if (!e) {
            end_watch(w);
            continue;
        }
        memcpy(w->path, e->path, PATH_SIZE);
        w->moves = moves;
        w->changed = changed;
        w->print = print;
    }
    return 0;
}

/* A random call, and then what must be right after each. */
static int random_step(struct model *m)
{
    m->a.dir[0] = m->a.path[0] = m->b.dir[0] = m->resized[0] = '\0';
    if (random_call(m) != 0 || check_watches(m) != 0)
        return -1;
    return random_watch(m);
}

static int test_random(struct model *m, uint32_t operations)
{
    if (!on_disk && !add_entry(m, INNER, VFS_DIR))
        FAIL("no memory for the model\n");
    for (uint32_t op = 0; op < operations; op++)
        if (random_step(m) != 0 || (op % CHECK_EVERY == CHECK_EVERY - 1 && check_all(m) != 0))
            FAIL("in random call %u\n", op);
    if (check_all(m) != 0)
        return -1;
    kprintf("fstest: %u random calls: %u done, %u refused as they must be\n", operations, m->done,
            m->refused);

    for (int i = 0; i < WATCHES; i++)
        end_watch(&m->watches[i]);
    /* Remove everything through the VFS while some files are still open, leaves first. */
    for (int left = 1; left;) {
        left = 0;
        for (int i = 0; i < ENTRIES; i++) {
            struct entry *e = &m->entries[i];
            if (!e->object || strcmp(e->path, INNER) == 0)
                continue;
            if (has_children(m, e->path)) {
                left = 1;
                continue;
            }
            EXPECT(0, e->object->type == VFS_DIR ? vfs_rmdir(e->path) : vfs_unlink(e->path));
            remove_entry(e);
        }
    }
    for (int i = 0; i < HANDLES; i++)
        if (m->handles[i].opened && close_handle(&m->handles[i]) != 0)
            return -1;
    if (check_all(m) != 0)
        return -1;
    if (!on_disk)
        remove_entry(find(m, INNER));
    return 0;
}

/* Only the model and its open directories; the test's descriptors are clean_up's. */
static void free_model(struct model *m)
{
    for (int i = 0; i < WATCHES; i++)
        end_watch(&m->watches[i]);
    for (int i = 0; i < HANDLES; i++)
        if (m->handles[i].opened && --m->handles[i].opened->handles == 0) {
            let_go(m->handles[i].opened->object);
            kfree(m->handles[i].opened);
        }
    for (int i = 0; i < ENTRIES; i++)
        if (m->entries[i].object)
            remove_entry(&m->entries[i]);
    kfree(m);
}

/* ---------- the commands ---------- */

/* Checks that the heap is as it was at start, trimmed as in heap_stress_test. */
static int check_heap(const struct heap_stats *start)
{
    struct heap_stats now;
    heap_check();
    heap_trim();
    heap_get_stats(&now);
    if (now.own_blocks != start->own_blocks || now.own_bytes != start->own_bytes ||
        (now.others == start->others && now.size != start->size))
        FAIL("%d bytes in %d blocks were not given back, or the heap grew from %u to %u bytes\n",
             now.own_bytes - start->own_bytes, now.own_blocks - start->own_blocks, start->size,
             now.size);
    return 0;
}

static int run_tests(struct model *m, uint32_t operations)
{
    /* On a disk every call goes through the whole directory, and writes several sectors. */
    uint32_t part = on_disk ? 4 : 1;
    struct heap_stats before, after;
    if (!on_disk)
        EXPECT(0, mount_new(INNER));
    heap_get_stats(&before);
    if (test_many_files(m->buf, MANY / part) != 0 || test_nested((char *)m->buf) != 0 ||
        test_kept() != 0 || test_appends(m->buf, APPENDS / part) != 0)
        return -1;
    if (!on_disk && (test_owners() != 0 || test_limits() != 0 ||
                     test_no_memory(m->data, m->buf) != 0))
        return -1;
    if (test_random(m, operations) != 0)
        return -1;
    /* Everything was removed: only the empty file systems may be left. */
    heap_get_stats(&after);
    if (after.own_blocks != before.own_blocks || after.own_bytes != before.own_bytes)
        FAIL("removed files kept %d bytes in %d blocks\n", after.own_bytes - before.own_bytes,
             after.own_blocks - before.own_blocks);
    return 0;
}

static int stress_test(int disk, uint32_t operations)
{
    struct heap_stats start;
    heap_check();
    heap_trim();
    heap_get_stats(&start);
    rng_state = SEED;

    struct model *m = kzalloc(sizeof(*m));
    if (!m)
        FAIL("no memory for the model\n");
    if (set_up(disk) != 0) {
        kfree(m);
        return -1;
    }
    int failed = run_tests(m, operations) != 0;
    free_model(m);
    if (clean_up(failed) != 0 || check_heap(&start) != 0)
        return -1;
    kprintf("fstest: passed\n");
    return 0;
}

int fs_stress_test(uint32_t operations)
{
    return stress_test(0, operations);
}

int fs_disk_test(uint32_t operations)
{
    return stress_test(1, operations);
}

/* ---------- out of memory ---------- */

#define CHUNK 1000u                             /* bytes in each append of the fill */

static uint8_t fill_byte(int file, uint32_t i)
{
    return (uint8_t)((i + i / 4096 + (uint32_t)file * 7) % 251);
}

/* Reads the first size bytes of the file and checks them. */
static int check_fill(int fd, int file, uint32_t size, uint8_t *buf)
{
    struct vfs_stat st;
    EXPECT(0, vfs_fstat(fd, &st));
    EXPECT(size, st.size);
    EXPECT(0, vfs_seek(fd, 0, VFS_SEEK_START));
    for (uint32_t at = 0; at < size;) {
        int32_t n = vfs_read(fd, buf, CHUNK);
        if (n <= 0)
            FAIL("reading stopped at byte %u of %u\n", at, size);
        for (int32_t k = 0; k < n; k++, at++)
            if (buf[k] != fill_byte(file, at))
                FAIL("byte %u is wrong in a file that filled the memory\n", at);
    }
    return 0;
}

/* The memory that the heap can still map: the free frames, or with much RAM the free addresses
 * above the heap, which run out first. */
static uint32_t free_memory_kib(void)
{
    struct heap_stats heap;
    uintptr_t start, end;
    uint32_t frames = pmm_free_frames() * 4;
    heap_get_stats(&heap);
    vmm_heap_window(&start, &end);
    uint32_t addresses = (end - heap.start - heap.size) / 1024;
    return addresses < frames ? addresses : frames;
}

/* Appends to two files in turn until memory runs out. A file that had to move to grow would
 * need as much memory again, so together they must hold nearly all there was. Then takes the
 * last small blocks too, linked through *chain, and checks what works without memory. */
static int fill_memory(const int *fd, uint8_t *buf, void **chain)
{
    struct vfs_stat st;
    uint32_t size[2] = { 0, 0 }, free_kib = free_memory_kib();
    int32_t n = CHUNK;
    for (int file = 0; n == (int32_t)CHUNK; file = !file) {
        for (uint32_t k = 0; k < CHUNK; k++)
            buf[k] = fill_byte(file, size[file] + k);
        n = vfs_write(fd[file], buf, CHUNK);
        if (n > 0)
            size[file] += (uint32_t)n;
        else
            EXPECT(VFS_ERR_NO_MEMORY, n);
    }
    uint32_t kib = (size[0] + size[1]) / 1024;
    kprintf("fstest: two files hold %u KiB of the %u KiB that were free\n", kib, free_kib);
    if (kib < free_kib / 10 * 9)
        FAIL("that is less than nine tenths\n");

    for (uint32_t bytes = 1024; bytes >= sizeof(void *); bytes /= 2) {
        for (void **p; (p = kmalloc(bytes));) {
            *p = *chain;
            *chain = p;
        }
    }
    EXPECT(VFS_ERR_NO_MEMORY, vfs_mkdir(BASE "/new"));
    EXPECT(VFS_ERR_NO_MEMORY, vfs_open(BASE "/new", VFS_WRITE | VFS_CREATE));
    EXPECT(VFS_ERR_NOT_FOUND, vfs_stat(BASE "/new", &st));
    EXPECT(VFS_ERR_NO_MEMORY, vfs_rename(BASE "/0", BASE "/1"));
    if (check_fill(fd[0], 0, size[0], buf) != 0 || check_fill(fd[1], 1, size[1], buf) != 0)
        return -1;
    /* Writing over what is there, cutting and removing need no memory. */
    EXPECT(100, vfs_seek(fd[0], 100, VFS_SEEK_START));
    buf[0] = fill_byte(0, 100);
    EXPECT(1, vfs_write(fd[0], buf, 1));
    EXPECT(0, vfs_truncate(fd[0], size[0] / 2));
    if (check_fill(fd[0], 0, size[0] / 2, buf) != 0)
        return -1;
    EXPECT(0, vfs_unlink(BASE "/0"));
    EXPECT(0, vfs_unlink(BASE "/1"));
    kprintf("fstest: with no memory left, both files could be read, cut and removed\n");
    return 0;
}

int fs_oom_test(void)
{
    struct heap_stats start;
    void *chain = NULL;
    heap_check();
    heap_trim();
    heap_get_stats(&start);

    if (set_up(0) != 0)
        return -1;
    uint8_t *buf = kmalloc(CHUNK);
    int fd[2] = { vfs_open(BASE "/0", VFS_READ | VFS_WRITE | VFS_CREATE),
                  vfs_open(BASE "/1", VFS_READ | VFS_WRITE | VFS_CREATE) };
    int failed = !buf || fd[0] < 0 || fd[1] < 0;
    if (failed)
        kprintf("fstest: FAILED: no memory to start with\n");
    else
        failed = fill_memory(fd, buf, &chain) != 0;
    vfs_close(fd[0]);
    vfs_close(fd[1]);
    kfree(buf);
    while (chain) {
        void *next = *(void **)chain;
        kfree(chain);
        chain = next;
    }
    if (clean_up(failed) != 0 || check_heap(&start) != 0)
        return -1;
    kprintf("fstest: passed\n");
    return 0;
}
