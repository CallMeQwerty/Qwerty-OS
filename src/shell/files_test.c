#include "shell/files.h"
#include "fs/file.h"
#include "fs/filesystem.h"
#include "fs/ramfs.h"
#include "fs/vfs.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "kernel/mutex.h"
#include "kernel/thread.h"
#include "lib/kstring.h"
#include "lib/printf.h"
#include "shell/path.h"

#include <stddef.h>
#include <stdint.h>

/* The test behind "fstest shell". It runs the commands in a RAM file system mounted at BASE,
 * its current directory, and one at BASE/m that behaves like a disk: letter case does not
 * matter in its names, and it can run full or fail. The smoke test checks what the commands
 * print; this checks what they leave behind. */

#define BASE  "/fstest"
#define SIZE  40000u                            /* bytes in a test file: more than cp's buffer */
#define DEPTH 300                               /* directories inside each other */

/* Prints why the test failed and returns -1 from it. */
#define CHECK(ok)                                                                          \
    do {                                                                                   \
        if (!(ok)) {                                                                       \
            kprintf("fstest: FAILED: files_test.c line %d: %s\n", __LINE__, #ok);          \
            return -1;                                                                     \
        }                                                                                  \
    } while (0)
#define WORKS(line) CHECK(run(line) == 1)
#define FAILS(line) CHECK(run(line) == -1)

static int run(const char *line)
{
    char name[8];
    uint32_t len = 0;
    while (line[len] && line[len] != ' ' && len < sizeof(name) - 1) {
        name[len] = line[len];
        len++;
    }
    name[len] = '\0';
    while (line[len] == ' ')
        len++;
    return files_run(name, line + len);
}

/* ---------- the file system at BASE/m ---------- */

#define NEVER 0xFFFFFFFFu

static const struct fs_ops *ramfs;
static struct fs_ops disk_ops;
static uint32_t disk_space = NEVER;             /* bytes that can still be written */
static uint32_t disk_part = NEVER;              /* bytes that one call writes at most */
static uint32_t disk_bad = NEVER;               /* reading the byte at this offset fails */
static int disk_keeps;                          /* removing fails */
static int disk_dies;                           /* a write that fails takes the names along: */
static int disk_dead;                           /* looking one up fails too from then on */
static uint32_t disk_finds = NEVER;             /* so often it finds copy0.tmp, and then no more */
static uint32_t disk_stumbles = NEVER;          /* looking up a name fails once, after so many */
static struct vnode *disk_replaced;             /* by another file, and still open */
static int disk_crowded;                        /* something was made while that was so */

static void disk_repair(void)
{
    disk_space = disk_part = disk_bad = disk_finds = disk_stumbles = NEVER;
    disk_keeps = disk_dies = disk_dead = 0;
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static int disk_lookup(struct vnode *dir, const struct vfs_name *name, struct vnode **out)
{
    static struct vfs_dirent e;
    uint64_t pos = 0;
    if (disk_dead || (disk_stumbles != NEVER && disk_stumbles-- == 0))     /* 0 becomes NEVER */
        return VFS_ERR_NO_MEMORY;
    while (ramfs->readdir(dir, &pos, &e) == 1) {
        uint32_t i = 0;
        while (i < name->len && e.name[i] && lower(e.name[i]) == lower(name->text[i]))
            i++;
        if (i != name->len || e.name[i])
            continue;
        if (disk_finds != NEVER && strcmp(e.name, "copy0.tmp") == 0 && disk_finds-- == 0) {
            disk_finds = 0;
            return VFS_ERR_NOT_FOUND;
        }
        return ramfs->lookup(dir, &(struct vfs_name){ e.name, i }, out);
    }
    return VFS_ERR_NOT_FOUND;
}

static int32_t disk_write(struct vnode *node, uint32_t offset, const void *buf, uint32_t len)
{
    if (len > disk_part)
        len = disk_part;
    if (len > disk_space)
        len = disk_space;
    if (len == 0) {
        disk_dead = disk_dies;
        return VFS_ERR_NO_MEMORY;
    }
    int32_t n = ramfs->write(node, offset, buf, len);
    if (n > 0 && disk_space != NEVER)
        disk_space -= (uint32_t)n;
    return n;
}

static int32_t disk_read(struct vnode *node, uint32_t offset, void *buf, uint32_t len)
{
    return disk_bad - offset < len ? VFS_ERR_NO_MEMORY : ramfs->read(node, offset, buf, len);
}

static int disk_remove(struct vnode *dir, struct vnode *node)
{
    return disk_keeps ? VFS_ERR_BUSY : ramfs->remove(dir, node);
}

static int disk_create(struct vnode *dir, const struct vfs_name *name, enum vfs_type type,
                       struct vnode **out)
{
    disk_crowded |= disk_replaced != NULL;
    return ramfs->create(dir, name, type, out);
}

static int disk_rename(struct vnode *node, struct vnode *from_dir, struct vnode *to_dir,
                       const struct vfs_name *name, struct vnode *replaced)
{
    int r = ramfs->rename(node, from_dir, to_dir, name, replaced);
    if (r == 0 && replaced)
        disk_replaced = replaced;
    return r;
}

static void disk_release(struct vnode *node)
{
    if (node == disk_replaced)
        disk_replaced = NULL;
    ramfs->release(node);
}

static int mount_new(const char *path, int disk)
{
    struct filesystem *fs = ramfs_create();
    if (!fs)
        return VFS_ERR_NO_MEMORY;
    if (disk) {
        ramfs = fs->ops;
        disk_ops = *ramfs;
        disk_ops.lookup = disk_lookup;
        disk_ops.write = disk_write;
        disk_ops.read = disk_read;
        disk_ops.remove = disk_remove;
        disk_ops.create = disk_create;
        disk_ops.rename = disk_rename;
        disk_ops.release = disk_release;
        fs->ops = &disk_ops;
    }
    int r = vfs_mkdir(path);
    if (r == 0)
        r = vfs_mount(path, fs);
    if (r != 0)
        fs->ops->destroy(fs);
    return r;
}

/* ---------- looking at files ---------- */

static uint8_t pattern(uint32_t i, uint32_t seed)
{
    return (uint8_t)((i + i / 4096 + seed) % 251);
}

/* Makes the file at path with SIZE bytes that depend on seed. */
static int make(const char *path, uint32_t seed)
{
    uint8_t buf[500];
    int fd = vfs_open(path, VFS_WRITE | VFS_CREATE | VFS_TRUNCATE);
    int32_t n = fd < 0 ? fd : 1;
    for (uint32_t at = 0; n > 0 && at < SIZE; at += sizeof(buf)) {
        for (uint32_t i = 0; i < sizeof(buf); i++)
            buf[i] = pattern(at + i, seed);
        n = vfs_write(fd, buf, sizeof(buf));
    }
    vfs_close(fd);
    return n == sizeof(buf);
}

/* Is that file at path, complete? */
static int is(const char *path, uint32_t seed)
{
    uint8_t buf[500];
    uint32_t at = 0;
    int32_t n;
    int fd = vfs_open(path, VFS_READ);
    while ((n = vfs_read(fd, buf, sizeof(buf))) > 0)
        for (int32_t i = 0; i < n; i++, at++)
            if (buf[i] != pattern(at, seed))
                n = -1;
    vfs_close(fd);
    return n == 0 && at == SIZE;
}

static int there(const char *path)
{
    struct vfs_stat st;
    return vfs_stat(path, &st) == 0;
}

/* How many entries the directory at path has, and whether one is spelled just like name. */
static int entries(const char *path, const char *name, int *found)
{
    struct vfs_dirent e;
    int count = 0, fd = vfs_open(path, VFS_READ);
    *found = 0;
    while (vfs_readdir(fd, &e, 1) == 1) {
        count++;
        *found |= strcmp(e.name, name) == 0;
    }
    vfs_close(fd);
    return count;
}

static int count(const char *path)
{
    int found;
    return entries(path, "", &found);
}

static int spelled(const char *path, const char *name)
{
    int found;
    entries(path, name, &found);
    return found;
}

/* ---------- the tests ---------- */

/* Nothing is lost when the source and the target are the same file, whatever they are called. */
static int test_same_file(void)
{
    CHECK(make("/fstest/f", 1) && make("/fstest/g", 2));
    FAILS("cp f ./f");
    FAILS("cp f f");
    FAILS("mv f /fstest/../fstest/f");
    FAILS("cp f g .");
    CHECK(is("/fstest/f", 1) && is("/fstest/g", 2));
    WORKS("cp g copy");
    WORKS("cp f copy");                         /* replaces it */
    CHECK(is("/fstest/copy", 1) && is("/fstest/f", 1));
    WORKS("mv copy g");
    CHECK(is("/fstest/g", 1) && !there("/fstest/copy"));

    WORKS("cp f m/Foo");
    FAILS("cp m/Foo m/foo");
    CHECK(is("/fstest/m/foo", 1) && spelled("/fstest/m", "Foo"));
    WORKS("mv m/foo m/fOO");
    CHECK(is("/fstest/m/foo", 1) && spelled("/fstest/m", "fOO"));
    WORKS("mkdir m/Docs m/Docs/in");
    WORKS("mv m/docs m/docS");
    CHECK(there("/fstest/m/docs/in") && spelled("/fstest/m", "docS"));
    FAILS("mv m/docs m/docs");
    WORKS("cd m/docs");
    FAILS("rm -r ../DOCS");
    WORKS("mv ../DOCS ../new");
    CHECK(strcmp(path_cwd(), "/fstest/m/new") == 0 && there("/fstest/m/new/in"));
    WORKS("cd /fstest");

    /* Two sources with the same name: the second must not replace the first. */
    WORKS("mkdir one two");
    CHECK(make("/fstest/one/x", 3) && make("/fstest/two/X", 4) && make("/fstest/two/x", 5));
    FAILS("cp one/x two/x .");
    CHECK(is("/fstest/x", 3));
    FAILS("mv one/x two/X m");
    CHECK(is("/fstest/m/x", 3) && is("/fstest/two/X", 4) && !there("/fstest/one/x"));
    FAILS("cp none/x two/x m");                 /* only the first of them fails */
    CHECK(is("/fstest/m/x", 5));

    /* Nor may the first replace the second, which is in the target already. */
    CHECK(make("/fstest/one/x", 6) && make("/fstest/one/y", 7));
    FAILS("cp one/x two/x one/y two");          /* only y goes there */
    CHECK(is("/fstest/two/x", 5) && is("/fstest/two/y", 7));
    FAILS("mv one/x two/x two");
    FAILS("mv one/x m/X m");
    CHECK(is("/fstest/one/x", 6) && is("/fstest/two/x", 5) && is("/fstest/m/x", 5));
    WORKS("rm -r one two x m/x");

    /* Two names here that are one there: neither file may take the other's place. */
    WORKS("mkdir two");
    CHECK(make("/fstest/two/a", 3) && make("/fstest/two/A", 4));
    FAILS("cp -r two m");
    FAILS("mv two m");
    CHECK(is("/fstest/two/a", 3) && is("/fstest/two/A", 4) && count("/fstest/m") == 2);
    WORKS("rm -r two m/new m/foo f g");
    CHECK(count("/fstest/m") == 0 && count("/fstest") == 1);
    return 0;
}

/* A copy that fails leaves the source, what the target was, and nothing else. */
static int test_failures(void)
{
    int r = -1, failures = 0;
    CHECK(make("/fstest/f", 1) && make("/fstest/m/old", 2));
    WORKS("mkdir d d/sub");
    CHECK(make("/fstest/d/sub/f", 3) && make("/fstest/d/g", 4));

    disk_part = 700;                            /* short writes that go on are no failure */
    WORKS("cp f m/parts");
    CHECK(is("/fstest/m/parts", 1));
    WORKS("rm m/parts");

    static const char *const full[] = { "cp f m/new", "cp f m/old", "mv f m/old", "mv f m",
                                        "cp -r d m",  "mv d m",     "mv d m/new" };
    for (uint32_t space = 0; space < 2 * SIZE; space += SIZE - 1) {
        for (unsigned i = 0; i < sizeof(full) / sizeof(full[0]); i++) {
            disk_space = space;
            if (space >= SIZE && full[i][3] == 'f')
                continue;                       /* there is room for f */
            FAILS(full[i]);
            CHECK(is("/fstest/f", 1) && is("/fstest/d/sub/f", 3) && is("/fstest/d/g", 4));
            CHECK(is("/fstest/m/old", 2) && count("/fstest/m") == 1);
        }
    }
    disk_repair();

    disk_bad = SIZE - 1;                        /* the last byte cannot be read */
    FAILS("mv m/old new");
    FAILS("cp m/old f");
    disk_repair();
    CHECK(is("/fstest/m/old", 2) && is("/fstest/f", 1) && count("/fstest") == 3);

    disk_keeps = 1;                             /* mv copies, and must say that this is all */
    FAILS("mv m/old new");
    CHECK(is("/fstest/m/old", 2) && is("/fstest/new", 2));
    disk_repair();
    WORKS("rm new");

    /* The disk fails for good: the unfinished copy stays, and cp has to say so. The smoke test
     * looks for the message. */
    static const char *const lost[] = { "cp f m/new", "cp -r d m/new" };
    for (int i = 0; i < 2; i++) {
        disk_space = SIZE / 2;
        disk_dies = 1;
        files_quiet(0);
        int failed = run(lost[i]);
        files_quiet(1);
        disk_repair();
        CHECK(failed == -1 && there("/fstest/m/copy0.tmp") && !there("/fstest/m/new"));
        WORKS("rm -r m/copy0.tmp");
    }

    /* The copy is not found any more, before or after its last byte: mv must say so, too, and
     * leave the source alone. */
    for (uint32_t i = 0; i < 2; i++) {
        disk_finds = i;
        files_quiet(0);
        int failed = run("mv f m/new");
        files_quiet(1);
        disk_repair();
        CHECK(failed == -1 && is("/fstest/f", 1) && !there("/fstest/m/new"));
        CHECK(is("/fstest/m/copy0.tmp", 1) == (int)i);
        WORKS("rm m/copy0.tmp");
    }

    /* Something of a user has the name for the copy already. */
    CHECK(make("/fstest/m/copy0.tmp", 5));
    disk_space = SIZE / 2;
    FAILS("cp f m/new");
    FAILS("cp -r d m/new");
    disk_repair();
    WORKS("cp f m/new");
    CHECK(is("/fstest/m/copy0.tmp", 5) && is("/fstest/m/new", 1) && count("/fstest/m") == 3);
    WORKS("rm m/copy0.tmp m/new");

    /* Memory runs out at each step on the way. With no memory at all, the unfinished copy of a
     * directory cannot be listed to remove it, so it may stay under its temporary name. */
    for (int n = 0; r != 1; n++, failures++) {
        heap_fail_after(n);
        r = run("mv f m/old");
        heap_fail_after(-1);
        CHECK(r == 1 || (is("/fstest/f", 1) && is("/fstest/m/old", 2)));
        CHECK(count("/fstest/m") == 1);
    }
    CHECK(is("/fstest/m/old", 1) && !there("/fstest/f"));
    r = -1;
    for (int n = 0; r != 1; n++, failures++) {
        heap_fail_after(n);
        r = run("mv d m/new");
        heap_fail_after(-1);
        if (there("/fstest/m/copy0.tmp"))
            WORKS("rm -r m/copy0.tmp");
        if (there("/fstest/m/new")) {
            CHECK(is("/fstest/m/new/sub/f", 3) && is("/fstest/m/new/g", 4));
            if (r != 1) {                       /* copied, but the source is still there */
                WORKS("rm -r d");
                WORKS("mv m/new d");
            }
        } else {
            CHECK(is("/fstest/d/sub/f", 3) && is("/fstest/d/g", 4));
        }
    }
    WORKS("rm -r m/old m/new");
    CHECK(count("/fstest/m") == 0 && count("/fstest") == 1);

    /* rm of a file needs no memory, because it is how to get some back. */
    CHECK(make("/fstest/f", 1));
    heap_fail_after(0);
    r = run("rm f");
    heap_fail_after(-1);
    CHECK(r == 1 && !there("/fstest/f"));
    kprintf("fstest: cp and mv failed %d times for want of memory and lost nothing\n", failures);
    return 0;
}

/* Directories stay out of themselves, and mounted file systems out of rm. */
static int test_directories(void)
{
    WORKS("mkdir a a/b other");
    CHECK(make("/fstest/a/b/f", 1));
    CHECK(mount_new("/fstest/a/m2", 0) == 0);
    CHECK(make("/fstest/a/m2/f", 2));
    FAILS("cp a other");                        /* not without -r */
    FAILS("rm a");
    FAILS("cp -r a a");
    FAILS("cp -r a a/b/c");
    FAILS("cp -r a a/m2/c");
    FAILS("mv a a/b");
    FAILS("mv a a/m2/c");
    FAILS("cp -r / other");
    CHECK(is("/fstest/a/b/f", 1) && count("/fstest/a/b") == 1 && count("/fstest/a/m2") == 1);
    FAILS("rm -r a");                           /* because of m2 */
    FAILS("rm -r a/m2");
    FAILS("mv a m");
    FAILS("rm -r other/.");
    FAILS("rm -r /");
    CHECK(is("/fstest/a/b/f", 1) && is("/fstest/a/m2/f", 2) && there("/fstest/other"));
    WORKS("cp -r a copy");                      /* with what is in m2 */
    CHECK(is("/fstest/copy/b/f", 1) && is("/fstest/copy/m2/f", 2));
    WORKS("rm -r copy");
    CHECK(vfs_unmount("/fstest/a/m2") == 0);
    WORKS("mkdir other/a");
    FAILS("cp -r a other");                     /* directories are not merged */
    FAILS("mv a other");
    CHECK(is("/fstest/a/b/f", 1) && count("/fstest/other/a") == 0);
    WORKS("rm -r a other");
    CHECK(count("/fstest") == 1);
    return 0;
}

/* The current directory moves with mv, stays with rm, and can be lost to others. */
static int test_cwd(void)
{
    WORKS("mkdir x x/y x/y/z");
    WORKS("cd x/./y//z/../z/");
    CHECK(strcmp(path_cwd(), "/fstest/x/y/z") == 0);
    WORKS("mv ../../../x/ /fstest/./w");
    CHECK(strcmp(path_cwd(), "/fstest/w/y/z") == 0);
    WORKS("mv ../../y ../../../y");
    CHECK(strcmp(path_cwd(), "/fstest/y/z") == 0);
    FAILS("rm -r .");
    FAILS("rm -r ../../y/");
    FAILS("mv /fstest/y /fstest/m");            /* another file system: no */
    CHECK(there("/fstest/y/z") && count("/fstest/m") == 0);
    FAILS("cd none");
    FAILS("cd ''");
    CHECK(strcmp(path_cwd(), "/fstest/y/z") == 0);

    /* With other sources it does not move, and nothing else does: after it had moved to
     * t/archive/docs, ../notes would be another file and ../archive another directory. */
    WORKS("mkdir ../../t ../../t/docs ../../t/docs/in ../../t/archive ../../t/archive/archive");
    CHECK(make("/fstest/t/notes", 1) && make("/fstest/t/archive/notes", 2) &&
          make("/fstest/t/archive/archive/notes", 3));
    static const char *const several[] = {
        "mv ../docs ../notes ../archive", "mv ../notes ../docs ../archive",
        "mv ../notes . ../archive",       "mv ../notes ../../t /fstest/m",
        "mv ../../t/docs/ none ../archive",
    };
    WORKS("cd /fstest/t/docs");
    for (unsigned i = 0; i < sizeof(several) / sizeof(several[0]); i++) {
        FAILS(several[i]);
        CHECK(strcmp(path_cwd(), "/fstest/t/docs") == 0 && there("/fstest/t/docs/in"));
        CHECK(is("/fstest/t/notes", 1) && is("/fstest/t/archive/notes", 2) &&
              is("/fstest/t/archive/archive/notes", 3));
        CHECK(count("/fstest/t") == 3 && count("/fstest/t/archive") == 2);
    }
    /* The second source leads to the current directory only once the first has moved. */
    WORKS("mkdir ../a");
    FAILS("mv ../a ../archive/a/../../docs ../notes ../archive");
    CHECK(strcmp(path_cwd(), "/fstest/t/docs") == 0 && there("/fstest/t/docs/in"));
    CHECK(there("/fstest/t/archive/a") && !there("/fstest/t/notes"));
    CHECK(is("/fstest/t/archive/notes", 1) && is("/fstest/t/archive/archive/notes", 3));
    /* The way to the target leads through the first source. */
    CHECK(make("/fstest/t/b", 4));
    WORKS("mv in ../b in/../../archive");
    CHECK(there("/fstest/t/archive/in") && is("/fstest/t/archive/b", 4));
    WORKS("mv ../docs ../archive");             /* alone it goes along */
    CHECK(strcmp(path_cwd(), "/fstest/t/archive/docs") == 0);
    WORKS("cd /fstest/y/z");
    WORKS("rm -r /fstest/t");

    CHECK(vfs_rmdir("/fstest/y/z") == 0);       /* as another program would */
    FAILS("pwd");
    FAILS("ls");
    FAILS("touch f");
    FAILS("cd ..");
    WORKS("ls /fstest/y");
    WORKS("rm -r /fstest/y /fstest/w");

    /* It can come back while a command runs: the first source of mv makes a new p/docs. Then b,
     * which led nowhere, would be the file in it, and replace p/b. */
    WORKS("mkdir /fstest/p /fstest/p/docs /fstest/q /fstest/q/docs");
    CHECK(make("/fstest/q/docs/b", 1) && make("/fstest/p/b", 2));
    WORKS("cd /fstest/p/docs");
    CHECK(vfs_rmdir("/fstest/p/docs") == 0);
    static const char *const gone[] = {
        "mv /fstest/q/docs b /fstest/p",       "mv b /fstest/q/docs /fstest/p",
        "cp -r /fstest/q/docs b /fstest/p",    "mv /fstest/q/docs ../docs/b /fstest/p",
        "cp -r /fstest/q/docs ./b /fstest/p/", "mv /fstest/q/docs .",
    };
    for (unsigned i = 0; i < sizeof(gone) / sizeof(gone[0]); i++) {
        files_quiet(i > 0);                     /* the smoke test looks for the message */
        int r = run(gone[i]);
        files_quiet(1);
        CHECK(r == -1);
        CHECK(is("/fstest/q/docs/b", 1) && is("/fstest/p/b", 2) && !there("/fstest/p/docs"));
    }
    WORKS("mv /fstest/q/docs /fstest/p/b /fstest");     /* absolute paths do not need it */
    CHECK(is("/fstest/docs/b", 1) && is("/fstest/b", 2));
    WORKS("rm -r /fstest/p /fstest/q /fstest/docs /fstest/b");
    WORKS("cd /fstest");
    CHECK(count("/fstest") == 1);
    return 0;
}

/* Trees far deeper than the stack could follow. Each directory holds a file before the next
 * directory and one after it, so that every listing has to go on where it stopped. path has
 * room for the deepest. */
static int test_deep(char *path)
{
    static const char *const roots[] = { "/fstest/copy", "/fstest/m/moved" };
    memcpy(path, "/fstest/deep", 13);
    CHECK(vfs_mkdir(path) == 0);
    char *end = path + 12;
    for (int i = 0; i < DEPTH; i++, end += 2) {
        int fd = -1;
        memcpy(end, "/a", 3);
        CHECK((fd = vfs_open(path, VFS_WRITE | VFS_CREATE)) >= 0 && vfs_close(fd) == 0);
        memcpy(end, "/d", 3);
        CHECK(vfs_mkdir(path) == 0);
        memcpy(end, "/z", 3);
        CHECK((fd = vfs_open(path, VFS_WRITE | VFS_CREATE)) >= 0 && vfs_close(fd) == 0);
        end[1] = 'd';
    }
    WORKS("cp -r deep copy");
    WORKS("mv deep m/moved");
    CHECK(!there("/fstest/deep"));
    for (int k = 0; k < 2; k++) {
        end = path + strlen(roots[k]);
        memcpy(path, roots[k], strlen(roots[k]) + 1);
        for (int i = 0; i < DEPTH; i++, end += 2) {
            int files = 0;
            memcpy(end, "/a", 3);
            files += there(path);
            memcpy(end, "/z", 3);
            files += there(path);
            end[1] = 'd';
            CHECK(files == 2 && there(path));
        }
    }
    WORKS("rm -r copy");
    CHECK(path_chdir(path) == 0 && strcmp(path_cwd(), path) == 0);
    WORKS("cd /fstest");
    WORKS("rm -r m/moved");
    CHECK(count("/fstest/m") == 0 && count("/fstest") == 1);
    kprintf("fstest: %d directories inside each other, copied, moved and removed\n", DEPTH);
    return 0;
}

/* ---------- somebody else at the same files ---------- */

#define THERE 10                                /* files that are there all the time */
#define ADDED 400                               /* that the other thread adds at most */

static int stop_changing;
static int added;                               /* so many attempts */
static uint8_t is_added[ADDED];                 /* those that worked */

static int make_empty(const char *format, int i)
{
    char path[48];
    ksnprintf(path, sizeof(path), format, i);
    int fd = vfs_open(path, VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE);
    return fd >= 0 && vfs_close(fd) == 0;
}

static int is_there(const char *format, int i)
{
    char path[48];
    ksnprintf(path, sizeof(path), format, i);
    return there(path);
}

/* Like a user in Files and the Text Editor, but quicker: adds files, and moves a directory away and
 * back, which puts it at the end of the listing. */
static void change_source(void *arg)
{
    (void)arg;
    while (!__atomic_load_n(&stop_changing, __ATOMIC_RELAXED)) {
        if (added < ADDED) {
            is_added[added] = (uint8_t)make_empty("/fstest/d/sub/%d", added);
            added++;
        }
        if (vfs_rename("/fstest/d/a", "/fstest/a") == 0)
            while (vfs_rename("/fstest/a", "/fstest/d/a") == VFS_ERR_KEPT)
                thread_yield();
        for (int i = 0; i < 20; i++)            /* quicker than this, a copy would never end */
            thread_yield();
    }
}

/* cp -r and mv to another file system take all that is there, or fail. mv must not remove a file
 * that somebody added after it had copied the directory. */
static int test_meanwhile(void)
{
    for (int round = 0; round < 20; round++) {
        int moving = round % 2, lost = 0;
        WORKS("mkdir d d/a d/sub");
        for (int i = 0; i < THERE; i++)
            CHECK(make_empty("/fstest/d/f%d", i) && make_empty("/fstest/d/a/f%d", i));
        stop_changing = added = 0;
        memset(is_added, 0, sizeof(is_added));
        mutex_yield_always(1);                  /* the other thread has a turn after every step */
        struct thread *t = thread_create("changes", change_source, NULL);
        for (int i = 0; t && i < 30 + round; i++)
            thread_yield();
        int before = added;
        int r = t ? run(moving ? "mv d m/new" : "cp -r d m/new") : -1;
        __atomic_store_n(&stop_changing, 1, __ATOMIC_RELAXED);
        mutex_yield_always(0);
        if (t)
            thread_join(t);
        CHECK(r == 1 && before > 0);
        for (int i = 0; i < THERE; i++)
            lost += !is_there("/fstest/m/new/f%d", i) ||
                    (!is_there("/fstest/m/new/a/f%d", i) && !is_there("/fstest/a/f%d", i) &&
                     !is_there("/fstest/d/a/f%d", i));
        for (int i = 0; i < (moving ? ADDED : before); i++)
            lost += is_added[i] && !is_there("/fstest/m/new/sub/%d", i);
        CHECK(lost == 0 && there("/fstest/d") == !moving);
        WORKS(moving ? "rm -r m/new" : "rm -r d m/new");
        if (there("/fstest/a"))                 /* it was away when d was moved */
            WORKS("rm -r a");
    }
    CHECK(count("/fstest/m") == 0 && count("/fstest") == 1);
    kprintf("fstest: cp and mv lost nothing while another thread changed the files\n");
    return 0;
}

/* What another thread tries with a copy that is not finished. Every time it must be refused. */
enum attempt { ADD, DELETE, RENAME_ABOVE, DELETE_PLACED, ATTEMPTS };

static struct {
    enum attempt what;
    const char *target;                         /* the directory that the copy is made in */
    enum vfs_type type;                         /* of the copy */
    int refused, done;
} user;

static int try_with_copy(void)
{
    char temp[48], path[64];
    struct vfs_stat st;
    int r;
    ksnprintf(temp, sizeof(temp), "%s/copy0.tmp", user.target);
    switch (user.what) {
    case ADD:                                   /* nothing else ever has that name, so no look */
        ksnprintf(path, sizeof(path), "%s/mine", temp);
        if (user.type == VFS_DIR)
            return vfs_mkdir(path);
        r = vfs_open(temp, VFS_WRITE | VFS_TRUNCATE);
        return r < 0 ? r : vfs_close(r);
    case DELETE:
        ksnprintf(path, sizeof(path), "%s/a/f0", temp);
        return vfs_unlink(user.type == VFS_DIR ? path : temp);
    case RENAME_ABOVE:                          /* only while the last file, or half, is missing */
        ksnprintf(path, sizeof(path), "%s/f%d", temp, THERE - 1);
        r = vfs_stat(temp, &st);
        if (r != 0 || (user.type == VFS_DIR ? there(path) : st.size == SIZE))
            return VFS_ERR_NOT_FOUND;
        ksnprintf(path, sizeof(path), "%s-away", user.target);
        return vfs_rename(user.target, path);
    default:                                    /* only while mv still has much to remove */
        ksnprintf(path, sizeof(path), "%s/new/a/f0", user.target);
        return is_there("/fstest/d/f%d", THERE / 2) ? vfs_unlink(path) : VFS_ERR_NOT_FOUND;
    }
}

static void change_copy(void *arg)
{
    (void)arg;
    while (!__atomic_load_n(&stop_changing, __ATOMIC_RELAXED)) {
        int r = try_with_copy();
        user.refused += r == VFS_ERR_KEPT;
        user.done += r == 0;
        thread_yield();
    }
}

/* The user sees the original for as long as the copy is made, and may think that nothing is lost by
 * changing the copy. But then the copy is not complete, and mv removes the original. */
static int test_copy_meanwhile(void)
{
    static const struct { const char *line, *target; enum vfs_type type; } copies[] = {
        { "cp -r d t/new", "/fstest/t", VFS_DIR },  { "cp -r d m/t/new", "/fstest/m/t", VFS_DIR },
        { "mv d m/t/new", "/fstest/m/t", VFS_DIR }, { "cp f t/new", "/fstest/t", VFS_FILE },
        { "cp f m/t/new", "/fstest/m/t", VFS_FILE }, { "mv f m/t/new", "/fstest/m/t", VFS_FILE },
    };
    for (unsigned i = 0; i < ATTEMPTS * sizeof(copies) / sizeof(copies[0]); i++) {
        const char *line = copies[i / ATTEMPTS].line, *target = copies[i / ATTEMPTS].target;
        enum vfs_type type = copies[i / ATTEMPTS].type;
        int lost = 0, moving = line[0] == 'm';
        char path[48];
        if (i % ATTEMPTS == DELETE_PLACED && (!moving || type == VFS_FILE))
            continue;
        WORKS("mkdir t m/t d d/a d/sub");
        for (int k = 0; k < THERE; k++)
            CHECK(make_empty("/fstest/d/f%d", k) && make_empty("/fstest/d/a/f%d", k));
        CHECK(make("/fstest/f", 1));
        user.what = (enum attempt)(i % ATTEMPTS);
        user.target = target;
        user.type = type;
        stop_changing = user.refused = user.done = 0;
        mutex_yield_always(1);
        struct thread *t = thread_create("user", change_copy, NULL);
        int r = t ? run(line) : -1;
        __atomic_store_n(&stop_changing, 1, __ATOMIC_RELAXED);
        mutex_yield_always(0);
        if (t)
            thread_join(t);
        if (user.done != 0 || user.refused == 0)
            kprintf("fstest: %s: attempt %d worked %d times and was refused %d times\n", line,
                    user.what, user.done, user.refused);
        CHECK(user.done == 0 && user.refused > 0);
        CHECK(r == 1 && count(target) == 1);
        ksnprintf(path, sizeof(path), "%s/new", target);
        if (type == VFS_FILE) {
            CHECK(is(path, 1) && there("/fstest/f") == !moving);
        } else {
            CHECK(count(path) == THERE + 2 && there("/fstest/d") == !moving);
            ksnprintf(path, sizeof(path), "%s/new/a", target);
            CHECK(count(path) == THERE);
        }
        for (int k = 0; k < THERE && !(type == VFS_DIR && moving); k++)
            lost += !is_there("/fstest/d/f%d", k) || !is_there("/fstest/d/a/f%d", k);
        CHECK(lost == 0);
        WORKS("rm -r t m/t");
        if (there("/fstest/d"))
            WORKS("rm -r d");
        if (there("/fstest/f"))
            WORKS("rm f");
    }
    CHECK(count("/fstest/m") == 0 && count("/fstest") == 1);
    kprintf("fstest: another thread could not change an unfinished copy\n");
    return 0;
}

/* cp stops if it cannot find out what is at the target. If it went on, it could say that something
 * is there although nothing is, or replace a file that it does not know of. */
static int test_look_fails(void)
{
    for (int old = 0; old < 2; old++) {
        int r = -1;
        for (uint32_t n = 0; r != 1; n++) {
            CHECK(make("/fstest/f", 1) && (!old || make("/fstest/m/new", 2)));
            disk_stumbles = n;
            r = run("cp f m/new");
            int failed = disk_stumbles == NEVER;
            disk_stumbles = NEVER;
            CHECK(r == (failed ? -1 : 1) && (r == 1 || count("/fstest/m") == old));
            CHECK(r == -1 ? !old || is("/fstest/m/new", 2) : is("/fstest/m/new", 1));
        }
        WORKS("rm f m/new");
    }
    return 0;
}

/* A file that was replaced is let go of before the next copy is made, which may need its space,
 * also if two sources have the same target. */
static int test_replaced_space(void)
{
    WORKS("mkdir d");
    CHECK(make("/fstest/f", 1) && make("/fstest/g", 1) && make("/fstest/d/f", 2));
    CHECK(make("/fstest/m/f", 3) && make("/fstest/m/g", 3));
    disk_crowded = 0;
    FAILS("cp f g d/f m");                      /* m/f was just put there */
    CHECK(!disk_crowded && is("/fstest/m/f", 1) && is("/fstest/m/g", 1));
    FAILS("cp none d/f m");                     /* the first one did not take the target */
    CHECK(is("/fstest/m/f", 2));
    WORKS("rm -r d f g m/f m/g");
    return 0;
}

/* A user who gives the file mine the name of a command's target while the command runs, so many
 * turns after it has begun, and before that removes what was there at the start. result is 0 if
 * mine has the name then. */
static struct {
    const char *kept;                           /* what mv keeps, or NULL for cp */
    char copy[24], mine[24], old[24];
    const char *target;
    enum { NOTHING, A_FILE, A_FOLDER } was;     /* at the target */
    int wait, result;
} taker;

/* Has the command looked at its targets? The first thing that mv does then is to keep its source,
 * and cp makes its copy. */
static int has_begun(void)
{
    if (!taker.kept)
        return there(taker.copy);
    int r = vfs_open(taker.kept, VFS_WRITE);
    if (r >= 0)
        vfs_close(r);
    return r == VFS_ERR_KEPT;
}

/* Removes what was at the target, an empty file or folder, but not what the command put there. */
static int make_way(void)
{
    struct vfs_stat st;
    if (taker.was == NOTHING)
        return 0;
    if (taker.was == A_FOLDER)                  /* the command cannot replace it */
        return __atomic_load_n(&stop_changing, __ATOMIC_RELAXED) ? VFS_ERR_EXISTS
                                                                 : vfs_rmdir(taker.target);
    int r = vfs_rename(taker.target, taker.old);
    if (r != 0)
        return r;
    if (vfs_stat(taker.old, &st) == 0 && st.size == 0)
        return vfs_unlink(taker.old);
    vfs_rename(taker.old, taker.target);
    return VFS_ERR_EXISTS;
}

static void take_name(void *arg)
{
    (void)arg;
    while (!__atomic_load_n(&stop_changing, __ATOMIC_RELAXED) && !has_begun())
        thread_yield();
    for (int i = 0; i < taker.wait && !__atomic_load_n(&stop_changing, __ATOMIC_RELAXED); i++)
        thread_yield();
    taker.result = make_way();
    if (taker.result == 0)
        taker.result = vfs_rename_onto(taker.mine, taker.target, NULL);
}

/* cp and mv replace the files that were there when they began, and no other. One that gets the name
 * later, at any moment until the command is over, stays: then the command fails, the source is
 * whole, and the copy goes. That is so whether the name was free at the start or not. */
static int test_name_taken(void)
{
    static const struct {
        const char *line, *kept, *source, *target;
        int was;
    } takes[] = {
        { "cp f m/new", NULL, "/fstest/f", "/fstest/m/NEW", NOTHING },
        { "mv f m/new", "/fstest/f", "/fstest/f", "/fstest/m/New", NOTHING },
        { "cp f t/new", NULL, "/fstest/f", "/fstest/t/new", NOTHING },
        { "mv f t/new", "/fstest/f", "/fstest/f", "/fstest/t/new", NOTHING },
        { "cp -r d m/new", "/fstest/d/f", "/fstest/d/f", "/fstest/m/neW", NOTHING },
        { "mv d t/new", "/fstest/d/f", "/fstest/d/f", "/fstest/t/new", NOTHING },
        { "cp g f m", NULL, "/fstest/f", "/fstest/m/F", NOTHING },  /* while it copies g, too */
        { "mv g f t", "/fstest/g", "/fstest/f", "/fstest/t/f", NOTHING },
        { "cp f m/new", NULL, "/fstest/f", "/fstest/m/New", A_FILE },
        { "mv f m/new", "/fstest/f", "/fstest/f", "/fstest/m/new", A_FILE },
        { "cp g f m", NULL, "/fstest/f", "/fstest/m/f", A_FILE },
        { "mv g f t", "/fstest/g", "/fstest/f", "/fstest/t/f", A_FILE },
        { "cp g f m", NULL, "/fstest/f", "/fstest/m/F", A_FOLDER },
        { "mv g f t", "/fstest/g", "/fstest/f", "/fstest/t/f", A_FOLDER },
    };
    int refused = 0, losses = 0;
    for (unsigned i = 0; i < sizeof(takes) / sizeof(takes[0]); i++) {
        const char *line = takes[i].line, *source = takes[i].source;
        int moving = line[0] == 'm', dir = strcmp(source, "/fstest/d/f") == 0, before = refused;
        taker.kept = takes[i].kept;
        taker.target = takes[i].target;
        taker.was = takes[i].was;
        ksnprintf(taker.copy, sizeof(taker.copy), "/fstest/%c/copy0.tmp", taker.target[8]);
        ksnprintf(taker.mine, sizeof(taker.mine), "/fstest/%c/mine", taker.target[8]);
        ksnprintf(taker.old, sizeof(taker.old), "/fstest/%c/old", taker.target[8]);
        /* Later by a turn each time, until the command is quicker. On a busy PC it can be that in
         * the first round already: then once more. */
        int late = 0;
        for (taker.wait = 0; refused == before || !late; ) {
            WORKS("mkdir d t");
            CHECK(make("/fstest/f", 1) && make("/fstest/g", 2) && make("/fstest/d/f", 1) &&
                  make(taker.mine, 3));
            CHECK(taker.was != A_FILE || make_empty(taker.target, 0));
            CHECK(taker.was != A_FOLDER || vfs_mkdir(taker.target) == 0);
            stop_changing = 0;
            files_quiet(refused > 0);           /* the smoke test looks for one message */
            mutex_yield_always(1);
            struct thread *t = thread_create("user", take_name, NULL);
            int r = t ? run(line) : 0;
            __atomic_store_n(&stop_changing, 1, __ATOMIC_RELAXED);
            mutex_yield_always(0);
            files_quiet(1);
            if (t)
                thread_join(t);
            late = taker.result != 0;
            CHECK(r != 0 && !there(taker.copy));
            if (!late) {
                CHECK(r == -1 && is(taker.target, 3) && is(source, 1));
                refused++;
                CHECK(++taker.wait < 1000);
            } else {
                CHECK(++losses < 200);
                CHECK(is(taker.mine, 3));
                CHECK(taker.result == VFS_ERR_EXISTS ||
                      (taker.result == VFS_ERR_KEPT && taker.was == A_FILE));
                if (r == -1 && taker.was == A_FOLDER) {
                    CHECK(count(taker.target) == 0 && there(taker.target) && is(source, 1));
                } else {
                    CHECK(r == 1 && there(source) == !moving);
                    CHECK(dir ? count(taker.target) == 1 : is(taker.target, 1));
                }
            }
            run("rm -r d f g t m/mine m/new m/f m/g");  /* some of them are there */
            CHECK(count("/fstest/m") == 0 && count("/fstest") == 1);
        }
    }
    kprintf("fstest: cp and mv left another file alone that took a target's name %d times\n",
            refused);
    return 0;
}

/* As soon as rm has begun, moves its directory away and another one to the same path. */
static void replace_directory(void *arg)
{
    int *moved = arg, left = THERE;
    while (left == THERE && !__atomic_load_n(&stop_changing, __ATOMIC_RELAXED)) {
        thread_yield();
        left = 0;
        for (int i = 0; i < THERE; i++)
            left += is_there("/fstest/d/f%d", i);
    }
    *moved = vfs_rename("/fstest/d", "/fstest/away");
    if (*moved == 0)
        vfs_rename("/fstest/other", "/fstest/d");
}

/* rm -r removes the directory that it was given, and not what gets its path in the middle. */
static int test_rm_meanwhile(void)
{
    int moved = 1, lost = 0;
    WORKS("mkdir d d/sub other");
    for (int i = 0; i < THERE; i++)
        CHECK(make_empty("/fstest/d/f%d", i) && make_empty("/fstest/d/sub/f%d", i) &&
              make_empty("/fstest/other/f%d", i));
    stop_changing = 0;
    mutex_yield_always(1);
    struct thread *t = thread_create("replaces", replace_directory, &moved);
    int r = t ? run("rm -r d") : -1;
    __atomic_store_n(&stop_changing, 1, __ATOMIC_RELAXED);
    mutex_yield_always(0);
    if (t)
        thread_join(t);
    for (int i = 0; i < THERE; i++)
        lost += !is_there("/fstest/other/f%d", i);
    CHECK(moved == VFS_ERR_KEPT && lost == 0);
    CHECK(r == 1 && !there("/fstest/d"));
    WORKS("rm -r other");
    kprintf("fstest: rm removed nothing else while another thread moved the directory\n");
    return 0;
}

/* cat of a file that would clear the screen and move the cursor. The smoke test checks what
 * comes out of it, with the messages on. */
static int test_cat(void)
{
    static const char data[] = "tab\there\r\nbytes \x1b[2J\a\b\x7f\x9b\r.\nno end";
    int fd = vfs_open("/fstest/binary", VFS_WRITE | VFS_CREATE);
    CHECK(vfs_write(fd, data, sizeof(data)) == sizeof(data) && vfs_close(fd) == 0);
    files_quiet(0);
    kprintf("fstest: cat of a binary file:\n");
    int r = run("cat binary");
    files_quiet(1);
    CHECK(r == 1);
    WORKS("rm binary");
    return 0;
}

int files_test(void)
{
    struct heap_stats before, after;
    uint32_t len = strlen(path_cwd()) + 1;
    char *old_cwd = kmalloc(len), *path = kmalloc(DEPTH * 2 + 40);
    int r = old_cwd && path ? mount_new(BASE, 0) : VFS_ERR_NO_MEMORY;
    if (r != 0) {
        kprintf("fstest: FAILED: " BASE ": %s\n", vfs_error_text(r));
        kfree(old_cwd);
        kfree(path);
        return -1;
    }
    memcpy(old_cwd, path_cwd(), len);
    files_quiet(1);
    r = path_chdir(BASE);
    if (r == 0)
        r = mount_new(BASE "/m", 1);
    heap_get_stats(&before);
    if (r != 0 || test_same_file() != 0 || test_failures() != 0 || test_directories() != 0 ||
        test_cwd() != 0 || test_deep(path) != 0 || test_look_fails() != 0 ||
        test_replaced_space() != 0 || test_meanwhile() != 0 || test_copy_meanwhile() != 0 ||
        test_name_taken() != 0 || test_rm_meanwhile() != 0 || test_cat() != 0)
        r = -1;
    heap_get_stats(&after);
    files_quiet(0);
    disk_repair();
    path_chdir("/");
    path_chdir(old_cwd);                        /* it may have been gone before */
    vfs_unmount(BASE "/a/m2");
    vfs_unmount(BASE "/m");
    if (vfs_unmount(BASE) != 0 || vfs_rmdir(BASE) != 0) {
        kprintf("fstest: FAILED: a file or directory was not let go of\n");
        r = -1;
    } else if (r == 0 &&
               (after.own_blocks != before.own_blocks || after.own_bytes != before.own_bytes)) {
        kprintf("fstest: FAILED: the commands did not give back all their memory\n");
        r = -1;
    }
    kfree(old_cwd);
    kfree(path);
    if (r == 0)
        kprintf("fstest: passed\n");
    return r;
}
