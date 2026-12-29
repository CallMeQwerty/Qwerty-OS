#include "fs/fs_test.h"
#include "fs/filesystem.h"
#include "fs/ramfs.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "lib/kstring.h"

#include <stdint.h>

#define DATA 10000u                             /* bytes in the test file: three blocks */

#define CHECK(ok, what)                                                                    \
    do {                                                                                   \
        if (!(ok))                                                                         \
            return what;                                                                   \
    } while (0)

/* Never 0, and different in every block. */
static uint8_t pattern(uint32_t i)
{
    return (uint8_t)(1 + (i + i / 4096) % 251);
}

static int make_file(const char *path)
{
    int fd = vfs_open(path, VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE);
    return fd < 0 ? fd : vfs_close(fd);
}

static int stat_error(const char *path)
{
    struct vfs_stat st;
    return vfs_stat(path, &st);
}

static const char *test_contents(void)
{
    uint8_t buf[600];
    int fd = vfs_open("/dir/file", VFS_READ | VFS_WRITE | VFS_CREATE);
    CHECK(fd >= 0, "vfs_open did not create a file");
    for (uint32_t at = 0, n; at < DATA; at += n) {
        n = DATA - at < sizeof(buf) ? DATA - at : sizeof(buf);
        for (uint32_t i = 0; i < n; i++)
            buf[i] = pattern(at + i);
        CHECK(vfs_write(fd, buf, n) == (int32_t)n, "vfs_write did not write everything");
    }
    /* A gap after the end, which must read as zeros, and the last byte. */
    CHECK(vfs_seek(fd, 100, VFS_SEEK_END) == DATA + 100 && vfs_write(fd, "x", 1) == 1,
          "vfs_write past the end of a file failed");
    CHECK(vfs_seek(fd, 0, VFS_SEEK_START) == 0, "vfs_seek did not go back to the start");
    for (uint32_t at = 0; at < DATA + 101;) {
        int32_t n = vfs_read(fd, buf, sizeof(buf));
        CHECK(n > 0, "vfs_read stopped before the end of the file");
        for (int32_t i = 0; i < n; i++, at++)
            CHECK(buf[i] == (at < DATA         ? pattern(at)
                             : at < DATA + 100 ? 0
                                               : 'x'),
                  "vfs_read did not return what was written");
    }
    CHECK(vfs_read(fd, buf, 1) == 0, "vfs_read went on after the end of the file");
    /* What a truncate cut off must not come back. */
    CHECK(vfs_truncate(fd, 5000) == 0 && vfs_truncate(fd, 5002) == 0 &&
              vfs_seek(fd, 4999, VFS_SEEK_START) == 4999 && vfs_read(fd, buf, 10) == 3 &&
              buf[0] == pattern(4999) && buf[1] == 0 && buf[2] == 0,
          "vfs_truncate did not cut and extend a file");
    CHECK(vfs_close(fd) == 0 && vfs_close(fd) == VFS_ERR_BAD_FD, "vfs_close failed");
    return NULL;
}

static const char *test_paths(void)
{
    struct vfs_stat st;
    CHECK(vfs_stat("//dir/./sub/..//file", &st) == 0 && st.type == VFS_FILE && st.size == 5002,
          "a path with '.', '..' and '//' did not lead to its file");
    CHECK(vfs_stat("/../dir/sub/", &st) == 0 && st.type == VFS_DIR, "'..' left the root");
    CHECK(stat_error("/DIR") == VFS_ERR_NOT_FOUND && stat_error("/no/file") == VFS_ERR_NOT_FOUND,
          "a missing name was found");
    CHECK(stat_error("/dir/file/") == VFS_ERR_NOT_DIR &&
              stat_error("/dir/file/..") == VFS_ERR_NOT_DIR,
          "a file was taken for a directory");
    CHECK(stat_error("dir") == VFS_ERR_PATH && stat_error("") == VFS_ERR_PATH,
          "a relative path was accepted");
    CHECK(vfs_open("/dir", VFS_WRITE) == VFS_ERR_IS_DIR && vfs_unlink("/dir") == VFS_ERR_IS_DIR,
          "a directory was taken for a file");
    CHECK(vfs_mkdir("/dir") == VFS_ERR_EXISTS && make_file("/dir/file") == VFS_ERR_EXISTS,
          "a name was given out twice");
    CHECK(make_file("/a\nb") == VFS_ERR_NAME, "a control character was accepted in a name");
    CHECK(vfs_rmdir("/dir") == VFS_ERR_NOT_EMPTY && vfs_rmdir("/") == VFS_ERR_BUSY,
          "vfs_rmdir removed a directory in use");
    CHECK(vfs_same("/dir/file", "//dir/sub/../file") == 1 && vfs_same("/dir", "/dir/sub") == 0 &&
              vfs_same("/dir/file", "/dir/none") == VFS_ERR_NOT_FOUND,
          "vfs_same did not tell files apart");
    CHECK(vfs_is_inside("/dir/sub", "/dir") == 1 && vfs_is_inside("/dir", "/dir/.") == 1 &&
              vfs_is_inside("/dir", "/dir/sub") == 0 && vfs_is_inside("/", "/dir") == 0 &&
              vfs_is_inside("/dir/file", "/dir") == VFS_ERR_NOT_DIR,
          "vfs_is_inside did not know what a directory is in");
    return NULL;
}

/* Lists /dir and checks that it holds just the names "file" and "sub". */
static const char *test_listing(void)
{
    struct vfs_dirent e;
    int seen = 0, r;
    int fd = vfs_open("/dir", VFS_READ);
    CHECK(fd >= 0 && vfs_read(fd, &e, 1) == VFS_ERR_IS_DIR, "a directory did not open");
    while ((r = vfs_readdir(fd, &e, 1)) == 1) {
        int bit = strcmp(e.name, "file") == 0 && e.type == VFS_FILE && e.size == 5002 ? 1
                  : strcmp(e.name, "sub") == 0 && e.type == VFS_DIR                   ? 2
                                                                                      : 0;
        CHECK(bit && !(seen & bit), "vfs_readdir listed a wrong entry");
        seen |= bit;
    }
    CHECK(r == 0 && seen == 3, "vfs_readdir missed an entry");
    CHECK(vfs_close(fd) == 0, "vfs_close failed");
    return NULL;
}

/* An open file outlives its name, and its copies share the position. */
static const char *test_open_files(void)
{
    char c[2];
    int fd = vfs_open("/dir/open", VFS_READ | VFS_WRITE | VFS_CREATE);
    int copy = vfs_dup(fd);
    CHECK(fd >= 0 && copy >= 0 && vfs_write(fd, "abcd", 4) == 4, "vfs_dup failed");
    CHECK(vfs_seek(copy, 1, VFS_SEEK_START) == 1 && vfs_read(fd, c, 1) == 1 && c[0] == 'b',
          "two descriptors of one open file have different positions");
    CHECK(make_file("/new") == 0 && vfs_rename("/new", "/dir/open") == 0 &&
              vfs_unlink("/dir/open") == 0 && vfs_close(fd) == 0,
          "an open file could not be replaced");
    CHECK(vfs_read(copy, c, 2) == 2 && c[0] == 'c' && c[1] == 'd' && vfs_close(copy) == 0,
          "a replaced file lost its contents while it was open");
    return NULL;
}

static const char *test_rename(void)
{
    CHECK(vfs_rename("/dir", "/dir/sub/dir") == VFS_ERR_INTO_ITSELF,
          "a directory was moved into itself");
    CHECK(vfs_rename("/dir/file", "/dir/sub") == VFS_ERR_EXISTS, "a file replaced a directory");
    CHECK(vfs_rename("/dir/sub", "/sub") == 0 && vfs_rename("/dir/file", "/sub/f") == 0 &&
              stat_error("/dir/file") == VFS_ERR_NOT_FOUND && stat_error("/sub/f") == 0 &&
              vfs_rename("/sub/f", "/dir/file") == 0 && vfs_rename("/sub", "/dir/sub") == 0,
          "vfs_rename did not move a file and a directory");
    return NULL;
}

static const char *test_mounts(void)
{
    struct filesystem *fs = ramfs_create();
    CHECK(fs, "ramfs_create returned NULL");
    CHECK(vfs_mount("/dir/file", fs) == VFS_ERR_NOT_DIR && vfs_mount("/", fs) == VFS_ERR_BUSY,
          "a file system was mounted on a file or on the root");
    uint32_t moves = vfs_moves();
    CHECK(vfs_mount("/dir/sub", fs) == 0, "vfs_mount failed");
    CHECK(vfs_moves() != moves, "a mount was no move");
    CHECK(make_file("/dir/sub/inner") == 0 && stat_error("/dir/sub/../sub/inner") == 0 &&
              stat_error("/dir/sub/../file") == 0,
          "a path did not cross a mount point both ways");
    CHECK(vfs_is_inside("/dir/sub", "/dir") == 1 && vfs_is_inside("/dir", "/dir/sub") == 0,
          "vfs_is_inside did not cross a mount point");
    CHECK(vfs_has_mount("/") == 1 && vfs_has_mount("/dir") == 1 &&
              vfs_has_mount("/dir/sub") == 1 && vfs_has_mount("/dir/sub/inner") == 0,
          "vfs_has_mount did not find a mount point");
    CHECK(vfs_rename("/dir/sub/inner", "/inner") == VFS_ERR_CROSS_FS &&
              vfs_rmdir("/dir/sub") == VFS_ERR_BUSY &&
              vfs_rename("/dir/sub", "/sub") == VFS_ERR_BUSY,
          "a mount point was moved or removed");
    CHECK(vfs_rename("/dir", "/moved") == 0 && stat_error("/moved/sub/../sub/inner") == 0 &&
              vfs_rename("/moved", "/dir") == 0,
          "a mounted file system did not move with its directory");
    int fd = vfs_open("/dir/sub/inner", VFS_READ);
    CHECK(fd >= 0 && vfs_unmount("/dir/sub") == VFS_ERR_BUSY && vfs_unmount("/") == VFS_ERR_BUSY,
          "a file system in use was unmounted");
    moves = vfs_moves();
    CHECK(vfs_close(fd) == 0 && vfs_unmount("/dir/sub") == 0 && vfs_moves() != moves &&
              stat_error("/dir/sub/inner") == VFS_ERR_NOT_FOUND &&
              vfs_unmount("/dir/sub") == VFS_ERR_INVALID,
          "vfs_unmount failed");
    return NULL;
}

/* Makes a file with one byte in it while the heap fails after n more blocks. */
static int make_byte_after(int n, const char *path)
{
    heap_fail_after(n);
    int fd = vfs_open(path, VFS_WRITE | VFS_CREATE);
    int r = fd < 0 ? fd : vfs_write(fd, "x", 1);
    heap_fail_after(-1);
    if (fd >= 0)
        vfs_close(fd);
    return r;
}

/* Memory runs out at every step on the way to a new file: it is there or it is not, and what
 * it holds matches its size. */
static const char *test_no_memory(void)
{
    struct vfs_stat st;
    int r = 0;
    for (int n = 0; n < 20 && r != 1; n++) {
        r = make_byte_after(n, "/dir/short");
        CHECK(r == 1 || r == VFS_ERR_NO_MEMORY, "a call without memory did not say so");
        int found = vfs_stat("/dir/short", &st);
        CHECK(found == 0 ? st.size == (r == 1) : found == VFS_ERR_NOT_FOUND && r != 1,
              "a call without memory left something behind");
        if (found == 0)
            CHECK(vfs_unlink("/dir/short") == 0, "vfs_unlink failed");
    }
    CHECK(r == 1, "a file could not be written after memory came back");
    return NULL;
}

/* Was there a change since *seen? Moves *seen on. */
static int changed(uint32_t *seen)
{
    uint32_t now = vfs_changes();
    int r = now != *seen;
    *seen = now;
    return r;
}

/* Everything that a listing can show is counted as a change, and looking is not one. Only a
 * directory with another name and a mount are moves. */
static const char *test_changes(void)
{
    struct vfs_stat st;
    struct vfs_dirent e;
    uint32_t seen = vfs_changes(), moves = vfs_moves();
    int fd = vfs_open("/dir/seen", VFS_WRITE | VFS_CREATE);
    CHECK(fd >= 0 && changed(&seen), "a new file was no change");
    CHECK(vfs_write(fd, "abc", 3) == 3 && changed(&seen), "a write was no change");
    CHECK(vfs_truncate(fd, 1) == 0 && changed(&seen), "a truncate was no change");
    CHECK(vfs_close(fd) == 0 && vfs_rename("/dir/seen", "/seen") == 0 && changed(&seen),
          "a new name was no change");
    CHECK((fd = vfs_open("/seen", VFS_WRITE | VFS_TRUNCATE)) >= 0 && changed(&seen),
          "an emptied file was no change");
    CHECK(vfs_close(fd) == 0 && vfs_unlink("/seen") == 0 && changed(&seen),
          "a removed file was no change");
    CHECK(vfs_mkdir("/seen") == 0 && changed(&seen), "a new directory was no change");
    CHECK(vfs_rmdir("/seen") == 0 && changed(&seen), "a removed directory was no change");
    CHECK((fd = vfs_open("/dir", VFS_READ)) >= 0 && vfs_readdir(fd, &e, 1) == 1 &&
              vfs_close(fd) == 0 && vfs_stat("/dir/file", &st) == 0 && !changed(&seen),
          "a listing was a change");
    CHECK(vfs_moves() == moves, "a path to a directory counts as moved, but none was");
    CHECK(vfs_rename("/dir/sub", "/dir/other") == 0 && vfs_moves() != moves,
          "a directory with a new name was no move");
    moves = vfs_moves();
    CHECK(vfs_rename("/dir/other", "/dir/sub") == 0 && vfs_moves() != moves,
          "a directory with its old name was no move");
    return NULL;
}

const char *fs_self_test(void)
{
    static const char *(*const tests[])(void) = {
        test_contents, test_paths,  test_listing,   test_open_files,
        test_rename,   test_mounts, test_no_memory, test_changes,
    };
    struct heap_stats before, after;
    heap_trim();
    heap_get_stats(&before);

    struct filesystem *root = ramfs_create();
    CHECK(root, "ramfs_create returned NULL");
    CHECK(vfs_mkdir("/dir") == VFS_ERR_NOT_FOUND, "there is a tree before the root is mounted");
    CHECK(vfs_mount("/", root) == 0, "vfs_mount failed at the root");
    CHECK(vfs_mkdir("/dir") == 0 && vfs_mkdir("/dir/sub/") == 0, "vfs_mkdir failed");
    for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        const char *what = tests[i]();
        if (what)
            return what;
    }
    CHECK(vfs_unlink("/dir/file") == 0 && vfs_rmdir("/dir/sub") == 0 && vfs_rmdir("/dir") == 0,
          "the test's files could not be removed");
    CHECK(vfs_unmount("/") == 0, "a file or directory was not let go of");

    heap_trim();
    heap_get_stats(&after);
    CHECK(after.allocations == before.allocations && after.used_bytes == before.used_bytes &&
              after.size == before.size,
          "the file systems did not give back all their memory");
    return NULL;
}
