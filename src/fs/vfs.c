#include "fs/vfs.h"
#include "fs/file.h"
#include "fs/filesystem.h"
#include "kernel/handles.h"
#include "kernel/heap.h"
#include "kernel/mutex.h"
#include "kernel/panic.h"
#include "kernel/thread.h"

#include <stddef.h>
#include <stdint.h>

/* The mount table. The first entry is the root; it alone covers no directory. */
struct mount {
    struct filesystem *fs;                      /* NULL: free */
    struct vnode *covered;                      /* the directory it is mounted on, held */
};

static struct mount mounts[VFS_MOUNT_MAX];

/* One for everything: open files, mounts, vnodes and the insides of every file system. Each vfs_
 * and file_ function that needs any of it holds it from the first line to the last, so file
 * systems always run with it held, and never have two calls at once. */
static struct mutex lock = MUTEX("file systems", MUTEX_VFS);

void vfs_lock(void)
{
    mutex_lock(&lock);
}

void vfs_unlock(void)
{
    mutex_unlock(&lock);
}

/* Goes up with each call that has a file system change something, whatever becomes of it: one
 * that fails can have done a part of it. */
static uint32_t changes;
/* Goes up when a directory is renamed, or a file system mounted or unmounted. */
static uint32_t moves;

/* These numbers are read without the lock. So changes goes up last: whoever sees the new one sees
 * the others too, and misses nothing by looking again only after the next change. */
static void count_change(void)
{
    __atomic_store_n(&changes, changes + 1, __ATOMIC_RELEASE);
}

/* Something changes what is in node: the bytes of a file, or what a directory lists. Also for a
 * directory that is removed, see vfs_moves. */
static void changing(struct vnode *node)
{
    __atomic_store_n(&node->changed, changes + 1, __ATOMIC_RELAXED);
    count_change();
}

/* Paths through a directory, or through a mount point, lead somewhere else. */
static void moving(void)
{
    __atomic_store_n(&moves, moves + 1, __ATOMIC_RELAXED);
    count_change();
}

uint32_t vfs_changes(void)
{
    return __atomic_load_n(&changes, __ATOMIC_ACQUIRE);
}

uint32_t vfs_moves(void)
{
    return __atomic_load_n(&moves, __ATOMIC_ACQUIRE);
}

const char *vfs_error_text(int error)
{
    /* No default: the compiler warns about a code without a text. */
    switch ((enum vfs_error)error) {
    case VFS_ERR_NOT_FOUND:
        return "no such file or directory";
    case VFS_ERR_EXISTS:
        return "already exists";
    case VFS_ERR_NOT_DIR:
        return "not a directory";
    case VFS_ERR_IS_DIR:
        return "is a directory";
    case VFS_ERR_NOT_EMPTY:
        return "the directory is not empty";
    case VFS_ERR_BUSY:
        return "in use by the system";
    case VFS_ERR_INTO_ITSELF:
        return "a directory cannot be moved into itself";
    case VFS_ERR_CROSS_FS:
        return "the new path is on another file system";
    case VFS_ERR_NAME:
        return "the name has characters that are not allowed";
    case VFS_ERR_NAME_TOO_LONG:
        return "the name is too long";
    case VFS_ERR_PATH:
        return "not an absolute path";
    case VFS_ERR_INVALID:
        return "invalid argument";
    case VFS_ERR_BAD_FD:
        return "not an open file";
    case VFS_ERR_ACCESS:
        return "not opened for this";
    case VFS_ERR_TOO_MANY_OPEN:
        return "too many open files";
    case VFS_ERR_TOO_MANY_MOUNTS:
        return "too many mounted file systems";
    case VFS_ERR_TOO_BIG:
        return "the file is too large";
    case VFS_ERR_NO_MEMORY:
        return "out of memory";
    case VFS_ERR_NO_SPACE:
        return "the disk is full";
    case VFS_ERR_READ_ONLY:
        return "read-only";
    case VFS_ERR_IO:
        return "the disk failed";
    case VFS_ERR_DAMAGED:
        return "the file system is damaged";
    case VFS_ERR_KEPT:
        return "a command is still using it";
    }
    return error >= 0 ? "no error" : "unknown error";
}

/* ---------- vnodes and mounts ---------- */

/* Two threads may not count at once, and the last vfs_put has the file system give back what it
 * has. So a missing lock panics the first time, and not only when two threads meet. */
static void check_locked(void)
{
    if (lock.owner != thread_current())
        panic("VFS: a file or directory is held or put back without the lock");
}

struct vnode *vfs_hold(struct vnode *node)
{
    check_locked();
    node->holds++;
    node->fs->holds++;
    return node;
}

void vfs_put(struct vnode *node)
{
    check_locked();
    if (node->holds == 0)
        panic("VFS: a file or directory was put back more often than it was held");
    node->fs->holds--;
    if (--node->holds == 0)
        node->fs->ops->release(node);
}

/* The mount on the directory node, or NULL. */
static struct mount *mount_on(const struct vnode *node)
{
    for (int i = 1; i < VFS_MOUNT_MAX; i++)
        if (mounts[i].fs && mounts[i].covered == node)
            return &mounts[i];
    return NULL;
}

/* The mount of fs, or NULL. */
static struct mount *mount_of(const struct filesystem *fs)
{
    for (int i = 0; i < VFS_MOUNT_MAX; i++)
        if (mounts[i].fs == fs)
            return &mounts[i];
    return NULL;
}

/* ---------- paths ---------- */

/* Where a path leads: a directory and the last name in it. */
struct place {
    struct vnode *dir;                          /* held */
    struct vfs_name name;                       /* empty for "/"; can be "." or ".." */
    int slash;                                  /* a slash follows the name */
};

static int is_dot(const struct vfs_name *name)
{
    return name->len == 1 && name->text[0] == '.';
}

static int is_dot_dot(const struct vfs_name *name)
{
    return name->len == 2 && name->text[0] == '.' && name->text[1] == '.';
}

/* Is there no entry of that name to create, remove or rename: "/", "." or ".."? */
static int no_entry(const struct vfs_name *name)
{
    return name->len == 0 || is_dot(name) || is_dot_dot(name);
}

/* The directory above dir. From the root of a mounted file system that is the one above the
 * directory it is mounted on; above "/" is "/". */
static struct vnode *above(struct vnode *dir)
{
    if (dir == dir->fs->root) {
        struct vnode *covered = mount_of(dir->fs)->covered;
        if (!covered)
            return dir;
        dir = covered;                          /* never a root itself: see vfs_mount */
    }
    return dir->parent;
}

/* Goes from the directory *at to name in it, and from a mount point to the root of what is
 * mounted there. The hold moves along. If it fails, *at and its hold stay. */
static int step(struct vnode **at, const struct vfs_name *name)
{
    struct vnode *dir = *at, *next;
    if (name->len == 0 || is_dot(name))
        return 0;
    if (is_dot_dot(name)) {
        next = vfs_hold(above(dir));
    } else {
        int r = dir->fs->ops->lookup(dir, name, &next);
        if (r != 0)
            return r;
        struct mount *m = mount_on(next);
        if (m) {
            vfs_put(next);
            next = vfs_hold(m->fs->root);
        }
    }
    vfs_put(dir);
    *at = next;
    return 0;
}

/* Follows path up to its last name. */
static int find_place(const char *path, struct place *place)
{
    if (path[0] != '/')
        return VFS_ERR_PATH;
    if (!mounts[0].fs)
        return VFS_ERR_NOT_FOUND;
    place->dir = vfs_hold(mounts[0].fs->root);
    for (const char *p = path;;) {
        while (*p == '/')
            p++;
        const char *end = p;
        while (*end && *end != '/')
            end++;
        const char *next = end;
        while (*next == '/')
            next++;
        place->name.text = p;
        place->name.len = (uint32_t)(end - p);
        place->slash = next != end;

        int r = place->name.len > VFS_NAME_MAX ? VFS_ERR_NAME_TOO_LONG : 0;
        if (r == 0 && !*next)
            return 0;
        if (r == 0)
            r = step(&place->dir, &place->name);
        if (r == 0 && place->dir->type != VFS_DIR)
            r = VFS_ERR_NOT_DIR;
        if (r != 0) {
            vfs_put(place->dir);
            return r;
        }
        p = next;
    }
}

/* A slash after the name of a file is an error. */
static int check_slash(const struct place *place, const struct vnode *node)
{
    return place->slash && node->type != VFS_DIR ? VFS_ERR_NOT_DIR : 0;
}

/* Follows the whole path and holds what it names. */
static int find(const char *path, struct vnode **out)
{
    struct place place;
    int r = find_place(path, &place);
    if (r != 0)
        return r;
    r = step(&place.dir, &place.name);
    if (r == 0)
        r = check_slash(&place, place.dir);
    if (r != 0) {
        vfs_put(place.dir);
        return r;
    }
    *out = place.dir;
    return 0;
}

/* Holds the entry at place itself, not the root of what is mounted on it. */
static int find_entry(const struct place *place, struct vnode **out)
{
    int r = place->dir->fs->ops->lookup(place->dir, &place->name, out);
    if (r != 0)
        return r;
    r = check_slash(place, *out);
    if (r != 0)
        vfs_put(*out);
    return r;
}

/* Is dir the directory node, or somewhere below it, across mount points? */
static int is_inside(struct vnode *dir, const struct vnode *node)
{
    while (dir != node) {
        struct vnode *up = above(dir);
        if (!up || up == dir)                   /* removed, or "/" */
            return 0;
        dir = up;
    }
    return 1;
}

/* ---------- what a command keeps ---------- */

#define KEPT_MAX 2

/* See vfs_keep. */
static struct kept {
    struct vnode *node;                         /* held; NULL: nothing is kept here */
    struct vnode *dir;                          /* held: node, or the directory a file is in */
    const struct thread *owner;                 /* the same one in all places in use */
} kept[KEPT_MAX];

/* May this thread change the entry node in the directory dir, or with NULL add one there? Returns 0
 * or VFS_ERR_KEPT. */
static int may_change(struct vnode *dir, const struct vnode *node)
{
    for (const struct kept *k = kept; k < kept + KEPT_MAX; k++) {
        if (!k->node || k->owner == thread_current())
            continue;
        if (k->node->type == VFS_DIR && is_inside(dir, k->node))
            return VFS_ERR_KEPT;
        /* Above it: another directory could get its path then. */
        if (node && (node == k->node || (node->type == VFS_DIR && is_inside(k->dir, node))))
            return VFS_ERR_KEPT;
    }
    return 0;
}

/* A place where owner can keep something, or NULL. */
static struct kept *free_kept(const struct thread *owner)
{
    struct kept *place = NULL;
    for (struct kept *k = kept; k < kept + KEPT_MAX; k++) {
        if (!k->node)
            place = k;
        else if (k->owner != owner)
            return NULL;
    }
    return place;
}

int vfs_keep(const char *path, const struct thread *owner)
{
    MUTEX_HOLD(&lock);
    struct place place;
    struct vnode *node;
    struct kept *k = free_kept(owner);
    if (!k)
        return VFS_ERR_KEPT;
    int r = find(path, &node);
    if (r != 0)
        return r;
    if (node->type == VFS_DIR) {
        place.dir = vfs_hold(node);
    } else if ((r = find_place(path, &place)) != 0) {
        vfs_put(node);
        return r;
    }
    *k = (struct kept){ .node = node, .dir = place.dir, .owner = owner };
    return 0;
}

void vfs_let_go(const struct thread *owner)
{
    MUTEX_HOLD(&lock);
    for (struct kept *k = kept; k < kept + KEPT_MAX; k++) {
        if (!k->node || k->owner != owner)
            continue;
        vfs_put(k->node);
        vfs_put(k->dir);
        k->node = NULL;
    }
}

/* ---------- open files ---------- */

/* Nobody has the file open any more. */
static void end_file(struct object *o)
{
    MUTEX_HOLD(&lock);
    struct file *f = (struct file *)o;
    vfs_put(f->node);
    kfree(f);
}

const struct object_type file_type = { end_file };

/* Is f a file, and open for access: VFS_READ or VFS_WRITE? Returns 0 or an error. */
static int check_access(const struct file *f, int access)
{
    if (f->node->type == VFS_DIR)
        return VFS_ERR_IS_DIR;
    return f->flags & access ? 0 : VFS_ERR_ACCESS;
}

static int flags_ok(int flags)
{
    int all = VFS_READ | VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE | VFS_TRUNCATE | VFS_APPEND;
    return !(flags & ~all) && (flags & (VFS_READ | VFS_WRITE)) &&
           (!(flags & (VFS_TRUNCATE | VFS_APPEND)) || (flags & VFS_WRITE)) &&
           (!(flags & VFS_EXCLUSIVE) || (flags & VFS_CREATE));
}

/* A write or truncate is over, before which the file had that size. A new one is a change in the
 * directory, too. */
static void size_was(struct vnode *file, uint32_t size)
{
    struct vnode *dir = file->size != size ? file->fs->ops->directory(file) : NULL;
    if (dir)
        changing(dir);
}

static int resize(struct vnode *file, uint32_t size)
{
    uint32_t before = file->size;
    changing(file);
    int r = file->fs->ops->truncate(file, size);
    size_was(file, before);
    return r;
}

/* Finds or makes the file for file_open, and holds it. */
static int open_node(const char *path, int flags, struct vnode **out)
{
    struct place place;
    int r = find_place(path, &place);
    if (r != 0)
        return r;
    struct vnode *dir = vfs_hold(place.dir);
    r = step(&place.dir, &place.name);
    struct vnode *node = place.dir;             /* still the directory if r is not 0 */
    int create = r == VFS_ERR_NOT_FOUND && (flags & VFS_CREATE);
    if (create || (r == 0 && (flags & VFS_WRITE)))
        r = may_change(dir, create ? NULL : node);
    vfs_put(dir);
    if (create && r == 0) {
        changing(node);
        r = place.slash ? VFS_ERR_IS_DIR : node->fs->ops->create(node, &place.name, VFS_FILE, out);
        vfs_put(node);
        return r;
    }
    if (r == 0 && (flags & VFS_EXCLUSIVE))
        r = VFS_ERR_EXISTS;
    if (r == 0)
        r = check_slash(&place, node);
    if (r == 0 && node->type == VFS_DIR && flags != VFS_READ)
        r = VFS_ERR_IS_DIR;
    if (r == 0 && (flags & VFS_TRUNCATE))
        r = resize(node, 0);
    if (r != 0) {
        vfs_put(node);
        return r;
    }
    *out = node;
    return 0;
}

int file_open(const char *path, int flags, struct file **out)
{
    MUTEX_HOLD(&lock);
    if (!flags_ok(flags))
        return VFS_ERR_INVALID;
    /* The memory first: without it no file is made or emptied. */
    struct file *f = kmalloc(sizeof(*f));
    if (!f)
        return VFS_ERR_NO_MEMORY;
    int r = open_node(path, flags, &f->node);
    if (r != 0) {
        kfree(f);
        return r;
    }
    object_init(&f->object, &file_type);
    f->flags = flags;
    f->pos = 0;
    *out = f;
    return 0;
}

int32_t file_read(struct file *f, void *buf, uint32_t len)
{
    MUTEX_HOLD(&lock);
    int r = check_access(f, VFS_READ);
    if (r != 0)
        return r;
    if (f->pos >= f->node->size)
        return 0;
    uint32_t left = f->node->size - (uint32_t)f->pos;
    if (len > left)
        len = left;
    if (len > INT32_MAX)
        len = INT32_MAX;
    int32_t n = f->node->fs->ops->read(f->node, (uint32_t)f->pos, buf, len);
    if (n > 0)
        f->pos += (uint32_t)n;
    return n;
}

int32_t file_write(struct file *f, const void *buf, uint32_t len)
{
    MUTEX_HOLD(&lock);
    int r = check_access(f, VFS_WRITE);
    if (r != 0)
        return r;
    if (len == 0)
        return 0;
    uint32_t pos = f->flags & VFS_APPEND ? f->node->size : (uint32_t)f->pos;
    if (pos == VFS_SIZE_MAX)
        return VFS_ERR_TOO_BIG;
    if (len > VFS_SIZE_MAX - pos)
        len = VFS_SIZE_MAX - pos;
    if (len > INT32_MAX)
        len = INT32_MAX;
    uint32_t before = f->node->size;
    changing(f->node);
    int32_t n = f->node->fs->ops->write(f->node, pos, buf, len);
    size_was(f->node, before);
    if (n > 0)
        f->pos = pos + (uint32_t)n;
    return n;
}

int64_t file_seek(struct file *f, int64_t offset, enum vfs_whence whence)
{
    MUTEX_HOLD(&lock);
    int64_t base;
    if (whence == VFS_SEEK_START)
        base = 0;
    else if (whence == VFS_SEEK_CURRENT)
        base = (int64_t)f->pos;
    else if (whence == VFS_SEEK_END)
        base = f->node->size;
    else
        return VFS_ERR_INVALID;
    if (f->node->type == VFS_DIR ? offset != 0 || whence != VFS_SEEK_START
                                 : offset < -base || offset > (int64_t)VFS_SIZE_MAX - base)
        return VFS_ERR_INVALID;
    f->pos = (uint64_t)(base + offset);
    return base + offset;
}

int file_truncate(struct file *f, uint32_t size)
{
    MUTEX_HOLD(&lock);
    int r = check_access(f, VFS_WRITE);
    return r ? r : resize(f->node, size);
}

static void fill_stat(const struct vnode *node, struct vfs_stat *out)
{
    out->type = node->type;
    out->size = node->type == VFS_FILE ? node->size : 0;
}

int file_same(const struct file *a, const struct file *b)
{
    return a->node == b->node;                  /* neither changes while the file is open */
}

void file_stat(const struct file *f, struct vfs_stat *out)
{
    MUTEX_HOLD(&lock);
    fill_stat(f->node, out);
}

uint32_t file_changes(const struct file *f)
{
    return __atomic_load_n(&f->node->changed, __ATOMIC_ACQUIRE);
}

int file_is_at(const struct file *f, const char *path)
{
    MUTEX_HOLD(&lock);
    struct vnode *node;
    int r = find(path, &node);
    if (r != 0)
        return r;
    r = node == f->node;                        /* one vnode per file, while it is held */
    vfs_put(node);
    return r;
}

int file_readdir(struct file *f, struct vfs_dirent *out, uint32_t max)
{
    MUTEX_HOLD(&lock);
    uint32_t n = 0;
    int r = 1;
    if (f->node->type != VFS_DIR)
        return VFS_ERR_NOT_DIR;
    if (max == 0)
        return VFS_ERR_INVALID;                 /* 0 would say that this is the end */
    while (n < max && (r = f->node->fs->ops->readdir(f->node, &f->pos, &out[n])) == 1)
        n++;
    return n > 0 ? (int)n : r;                  /* the position is still before an error */
}

/* ---------- the tree ---------- */

int vfs_stat(const char *path, struct vfs_stat *out)
{
    MUTEX_HOLD(&lock);
    struct vnode *node;
    int r = find(path, &node);
    if (r != 0)
        return r;
    fill_stat(node, out);
    vfs_put(node);
    return 0;
}

/* Makes a file or directory at path, where there must be none. Holds it and the directory that it
 * is in. */
static int make_new(const char *path, enum vfs_type type, struct vnode **out, struct vnode **dir)
{
    struct place place;
    struct vnode *there = NULL;
    int r = find_place(path, &place);
    if (r != 0)
        return r;
    changing(place.dir);
    const struct fs_ops *ops = place.dir->fs->ops;
    r = no_entry(&place.name) ? 0 : ops->lookup(place.dir, &place.name, &there);
    if (there)
        vfs_put(there);
    if (r == 0)
        r = VFS_ERR_EXISTS;
    else if (r == VFS_ERR_NOT_FOUND)
        r = place.slash && type != VFS_DIR ? VFS_ERR_IS_DIR : may_change(place.dir, NULL);
    if (r == 0)
        r = ops->create(place.dir, &place.name, type, out);
    if (r == 0)
        *dir = place.dir;
    else
        vfs_put(place.dir);
    return r;
}

int vfs_mkdir(const char *path)
{
    MUTEX_HOLD(&lock);
    struct vnode *node, *dir;
    int r = make_new(path, VFS_DIR, &node, &dir);
    if (r != 0)
        return r;
    vfs_put(node);
    vfs_put(dir);
    return 0;
}

int vfs_keep_new(const char *path, enum vfs_type type, const struct thread *owner)
{
    MUTEX_HOLD(&lock);
    struct vnode *node, *dir;
    struct kept *k = free_kept(owner);
    if (!k)
        return VFS_ERR_KEPT;
    int r = make_new(path, type, &node, &dir);
    if (r != 0)
        return r;
    if (type == VFS_DIR) {
        vfs_put(dir);
        dir = vfs_hold(node);
    }
    *k = (struct kept){ .node = node, .dir = dir, .owner = owner };
    return 0;
}

int vfs_unlink(const char *path)
{
    MUTEX_HOLD(&lock);
    struct place place;
    struct vnode *node;
    int r = find_place(path, &place);
    if (r != 0)
        return r;
    r = no_entry(&place.name) ? VFS_ERR_IS_DIR : find_entry(&place, &node);
    if (r == 0) {
        changing(place.dir);
        r = node->type == VFS_DIR ? VFS_ERR_IS_DIR : may_change(place.dir, node);
        if (r == 0)
            r = node->fs->ops->remove(place.dir, node);
        vfs_put(node);
    }
    vfs_put(place.dir);
    return r;
}

int vfs_rmdir(const char *path)
{
    MUTEX_HOLD(&lock);
    struct place place;
    struct vnode *node;
    int r = find_place(path, &place);
    if (r != 0)
        return r;
    if (no_entry(&place.name))
        r = place.name.len == 0 ? VFS_ERR_BUSY : VFS_ERR_INVALID;
    else
        r = find_entry(&place, &node);
    if (r == 0) {
        if (node->type != VFS_DIR)
            r = VFS_ERR_NOT_DIR;
        else
            r = mount_on(node) ? VFS_ERR_BUSY : may_change(place.dir, node);
        if (r == 0) {
            changing(node);
            r = node->fs->ops->remove(place.dir, node);
        }
        changing(place.dir);
        vfs_put(node);
    }
    vfs_put(place.dir);
    return r;
}

/* vfs_rename of the entry node at from, once both places are known. With any it replaces whatever
 * file is there, otherwise only known, which can be NULL. */
static int move_entry(struct vnode *node, const struct place *from, const struct place *to, int any,
                      const struct vnode *known)
{
    if (no_entry(&to->name))
        return VFS_ERR_EXISTS;                  /* a directory, whichever it is */
    if (check_slash(to, node) != 0)
        return VFS_ERR_NOT_DIR;
    if (from->dir->fs != to->dir->fs)
        return VFS_ERR_CROSS_FS;
    if (is_inside(to->dir, node))
        return VFS_ERR_INTO_ITSELF;
    changing(from->dir);
    changing(to->dir);
    const struct fs_ops *ops = node->fs->ops;
    struct vnode *there = NULL;
    int r = ops->lookup(to->dir, &to->name, &there);
    if (r != 0 && r != VFS_ERR_NOT_FOUND)
        return r;
    /* there can be node itself, under a name that its file system finds equal. */
    int replaces = there && (any || there == known) && there->type != VFS_DIR &&
                   node->type != VFS_DIR;
    if (there && there != node && !replaces)
        r = VFS_ERR_EXISTS;
    else if ((r = may_change(from->dir, node)) == 0 && (r = may_change(to->dir, there)) == 0) {
        if (node->type == VFS_DIR)
            moving();
        r = ops->rename(node, from->dir, to->dir, &to->name, there != node ? there : NULL);
    }
    if (there)
        vfs_put(there);
    return r;
}

static int rename_path(const char *from, const char *to, int any, const struct vnode *known)
{
    MUTEX_HOLD(&lock);
    struct place old, new;
    struct vnode *node;
    int r = find_place(from, &old);
    if (r != 0)
        return r;
    if (no_entry(&old.name))
        r = old.name.len == 0 ? VFS_ERR_BUSY : VFS_ERR_INVALID;
    else
        r = find_entry(&old, &node);
    if (r == 0) {
        r = mount_on(node) ? VFS_ERR_BUSY : find_place(to, &new);
        if (r == 0) {
            r = move_entry(node, &old, &new, any, known);
            vfs_put(new.dir);
        }
        vfs_put(node);
    }
    vfs_put(old.dir);
    return r;
}

int vfs_rename(const char *from, const char *to)
{
    return rename_path(from, to, 1, NULL);
}

int vfs_rename_onto(const char *from, const char *to, const struct file *known)
{
    return rename_path(from, to, 0, known ? known->node : NULL);
}

/* Finds the nodes of both paths and holds them. */
static int find_both(const char *a, const char *b, struct vnode **node_a, struct vnode **node_b)
{
    int r = find(a, node_a);
    if (r != 0)
        return r;
    r = find(b, node_b);
    if (r != 0)
        vfs_put(*node_a);
    return r;
}

int vfs_same(const char *a, const char *b)
{
    MUTEX_HOLD(&lock);
    struct vnode *node_a, *node_b;
    int r = find_both(a, b, &node_a, &node_b);
    if (r != 0)
        return r;
    r = node_a == node_b;                       /* one vnode per file, while it is held */
    vfs_put(node_a);
    vfs_put(node_b);
    return r;
}

int vfs_is_inside(const char *path, const char *dir)
{
    MUTEX_HOLD(&lock);
    struct vnode *inner, *outer;
    int r = find_both(path, dir, &inner, &outer);
    if (r != 0)
        return r;
    if (inner->type != VFS_DIR || outer->type != VFS_DIR)
        r = VFS_ERR_NOT_DIR;
    else
        r = is_inside(inner, outer);
    vfs_put(inner);
    vfs_put(outer);
    return r;
}

int vfs_has_mount(const char *path)
{
    MUTEX_HOLD(&lock);
    struct vnode *node;
    int r = find(path, &node);
    if (r != 0)
        return r;
    for (int i = 1; i < VFS_MOUNT_MAX && r == 0; i++)
        r = mounts[i].fs && (node == mounts[i].fs->root || is_inside(mounts[i].covered, node));
    vfs_put(node);
    return r;
}

/* ---------- mounting ---------- */

int vfs_mount(const char *path, struct filesystem *fs)
{
    MUTEX_HOLD(&lock);
    if (fs->holds != 0)
        return VFS_ERR_BUSY;                    /* mounted already */
    struct mount *m = &mounts[0];
    struct vnode *covered = NULL;
    if (!m->fs) {
        if (path[0] != '/' || path[1])
            return VFS_ERR_NOT_FOUND;           /* the root comes first */
    } else {
        int r = find(path, &covered);
        if (r != 0)
            return r;
        m = mount_of(NULL);                     /* a free entry */
        if (covered->type != VFS_DIR)
            r = VFS_ERR_NOT_DIR;
        else if (covered == covered->fs->root)
            r = VFS_ERR_BUSY;                   /* a mount point already, or "/" */
        else if (!m)
            r = VFS_ERR_TOO_MANY_MOUNTS;
        if (r != 0) {
            vfs_put(covered);
            return r;
        }
    }
    vfs_hold(fs->root);
    m->fs = fs;
    m->covered = covered;                       /* keeps the hold */
    moving();
    return 0;
}

int vfs_unmount(const char *path)
{
    MUTEX_HOLD(&lock);
    struct vnode *node;
    int r = find(path, &node);
    if (r != 0)
        return r;
    struct filesystem *fs = node->fs;
    int is_root = node == fs->root;
    vfs_put(node);
    if (!is_root)
        return VFS_ERR_INVALID;
    if (fs->holds != 1)                         /* more than the mount's own */
        return VFS_ERR_BUSY;
    struct mount *m = mount_of(fs);
    if (m->covered)
        vfs_put(m->covered);
    m->fs = NULL;
    m->covered = NULL;
    vfs_put(fs->root);
    fs->ops->destroy(fs);
    moving();
    return 0;
}

/* The caller holds lock. */
static int sync_all(void)
{
    int result = 0;
    for (int i = 0; i < VFS_MOUNT_MAX; i++) {
        struct filesystem *fs = mounts[i].fs;
        int r = fs && fs->ops->sync ? fs->ops->sync(fs) : 0;
        if (result == 0)
            result = r;
    }
    return result;
}

int vfs_sync(void)
{
    MUTEX_HOLD(&lock);
    return sync_all();
}

int vfs_stop(void)
{
    mutex_lock(&lock);                          /* for good */
    return sync_all();
}
