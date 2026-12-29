#include "fs/file.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "kernel/thread.h"
#include "lib/kstring.h"
#include "lib/printf.h"
#include "shell/files_internal.h"
#include "shell/path.h"
#include "shell/shell.h"

#include <stddef.h>
#include <stdint.h>

/* ---------- copying ---------- */

#define COPY_BUFFER 32768u                      /* bytes read and written at a time */

/* What the command knows about the target of one source: see look_at_targets. */
struct target {
    struct file *known;                         /* the file that was there at the start, open, or
                                                 * NULL */
    int error;                                  /* why nobody knows whether there was one, or 0 */
    int placed;                                 /* the source is there now */
};

/* One source of cp or mv, and where it goes. */
struct transfer {
    int moving;                                 /* mv */
    int alone;                                  /* the command has no other source */
    struct target *target;                      /* followed by those of the sources after it, */
    int later;                                  /* which are so many */
    const char *from_typed, *to_typed;
    struct path from, to;
    uint32_t to_top;                            /* in to, what follows the path as typed: the
                                                 * source's name, if that path is a directory */
    enum vfs_type type;                         /* of the source */
};

static void fail_to(struct transfer *t, int error)
{
    files_complain_inside(t->to_typed, path_text(&t->to) + t->to_top, vfs_error_text(error));
}

static void forget(struct target *target)
{
    if (target->known)
        file_put(target->known);
    target->known = NULL;
}

/* Gives what is at from the target's name, and lets go of the file that it replaced: the next copy
 * may need the space. A later source can have the same target, and the same file open. */
static int rename_to_target(struct transfer *t, struct path *from)
{
    struct target *own = t->target;
    int r = vfs_rename_onto(path_text(from), path_text(&t->to), own->known);
    if (r != 0)
        return r;
    own->placed = 1;
    for (struct target *other = own + t->later; own->known && other >= own; other--)
        if (other->known && file_same(other->known, own->known))
            forget(other);                      /* own is the last one */
    return 0;
}

/* Copies the contents of the file from to the file to, which it opens with flags. */
static int copy_file(const char *from, const char *to, int flags, uint8_t *buf)
{
    int in = vfs_open(from, VFS_READ);
    if (in < 0)
        return in;
    int out = vfs_open(to, flags);
    int32_t n = out;
    while (out >= 0 && (n = vfs_read(in, buf, COPY_BUFFER)) > 0) {
        /* A write that comes up short did not fail yet. The next one says why, or goes on. */
        int32_t written = 0, w = 0;
        while (written < n && (w = vfs_write(out, buf + written, (uint32_t)(n - written))) > 0)
            written += w;
        if (written < n) {
            n = w < 0 ? w : VFS_ERR_NO_MEMORY;
            break;
        }
    }
    if (out >= 0)
        vfs_close(out);
    vfs_close(in);
    return n;
}

/* Copies what is in the directory from, up to its first subdirectory, into the directory to.
 * It adds that subdirectory's name to both paths and makes the copy of it. after is NULL, or
 * the name of the entry to start after. Returns 1 if there is a subdirectory, 0 if everything
 * is copied, or an error, with from naming what it could not copy. */
static int copy_files(struct path *from, struct path *to, const char *after, uint8_t *buf)
{
    struct vfs_dirent e;
    int r, skipping = after != NULL, fd = vfs_open(path_text(from), VFS_READ);
    if (fd < 0)
        return fd;
    /* The order is the same every time, and nobody else changes from meanwhile: see files_keep. */
    while (skipping && (r = vfs_readdir(fd, &e, 1)) == 1)
        skipping = strcmp(e.name, after) != 0;
    if (skipping)
        r = r < 0 ? r : VFS_ERR_NOT_FOUND;      /* never take it for the end */
    while (!skipping && (r = vfs_readdir(fd, &e, 1)) == 1) {
        r = path_add(from, e.name);
        if (r == 0)
            r = path_add(to, e.name);
        /* A new file each time, because two names of the source can be the same one where the copy
         * goes, if letter case does not matter there. */
        if (r == 0)
            r = e.type == VFS_DIR ? vfs_mkdir(path_text(to))
                                  : copy_file(path_text(from), path_text(to),
                                              VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE, buf);
        if (r == 0 && e.type == VFS_DIR)
            r = 1;
        if (r != 0)
            break;
        path_cut(from);
        path_cut(to);
    }
    vfs_close(fd);
    return r;
}

/* Copies everything in the directory from into the empty directory to. Like tree_remove, it needs
 * no more stack or descriptors for a deep tree. */
static int copy_tree(struct path *from, struct path *to, uint8_t *buf)
{
    uint32_t top = from->len;
    const char *after = NULL;
    int r = 0;
    while (r == 0) {
        r = copy_files(from, to, after, buf);
        after = NULL;
        if (r == 1) {
            r = 0;                              /* on in the subdirectory */
        } else if (r == 0) {
            if (from->len == top)
                break;
            path_cut(to);
            after = path_cut(from);             /* back up, and on after this one */
        }
    }
    return r;
}

/* The directory that the last name of path is in. */
static int parent_of(struct path *parent, struct path *path)
{
    int r = path_copy(parent, path);
    if (r != 0)
        return r;
    path_strip_slashes(parent);
    if (parent->len > 1)
        path_cut(parent);
    return parent->len == 0 ? path_append(parent, "/", 1) : 0;
}

/* Makes the file or directory for the copy, empty, in the directory where to will be, under a name
 * that is free there. The name is one that FAT32 allows, in the short form too. Nobody else can
 * change the copy, or what is in it, until transfer is done. */
static int make_temporary(struct path *temp, struct path *to, enum vfs_type type)
{
    struct vfs_stat st;
    char name[16];
    int r = parent_of(temp, to);
    if (r == 0)
        r = vfs_stat(path_text(temp), &st);
    if (r != 0 || st.type != VFS_DIR)
        return r != 0 ? r : VFS_ERR_NOT_DIR;
    for (unsigned i = 0;; i++) {
        ksnprintf(name, sizeof(name), "copy%u.tmp", i);
        r = path_add(temp, name);
        if (r == 0)
            r = vfs_keep_new(path_text(temp), type, thread_current());
        if (r != VFS_ERR_EXISTS)
            return r;
        path_cut(temp);
    }
}

/* Is the directory where the target will be in the source, itself a directory? */
static int target_in_source(struct transfer *t)
{
    struct path parent;
    int r = parent_of(&parent, &t->to);
    if (r == 0)
        r = vfs_is_inside(path_text(&parent), path_text(&t->from));
    path_free(&parent);
    return r;
}

/* Copies the source to its new place, where there is nothing or, for a file, another file. The
 * copy is made under a temporary name next to it and renamed when it is complete. So what was
 * there stays until then, and a copy that fails, or that ends because QEMU is closed, never
 * looks like a whole one. If something new has the target's name by then, that is a failure too.
 * Returns 0, or -1 after a message. */
static int copy(struct transfer *t)
{
    struct vfs_stat st;
    struct path temp;
    uint32_t top = t->from.len, temp_top;
    int r = t->type == VFS_DIR ? target_in_source(t) : 0;
    if (r > 0) {
        files_complain(t->from_typed, t->moving ? vfs_error_text(VFS_ERR_INTO_ITSELF)
                                                : "a directory cannot be copied into itself");
        return -1;
    }
    path_init(&temp);
    uint8_t *buf = kmalloc(COPY_BUFFER);        /* first: without it nothing is made */
    if (r == 0)
        r = buf ? make_temporary(&temp, &t->to, t->type) : VFS_ERR_NO_MEMORY;
    if (r != 0) {
        fail_to(t, r);
        kfree(buf);
        path_free(&temp);
        return -1;
    }
    temp_top = temp.len;
    if (t->type == VFS_DIR)
        r = copy_tree(&t->from, &temp, buf);
    else
        r = copy_file(path_text(&t->from), path_text(&temp), VFS_WRITE, buf);
    kfree(buf);                                 /* now: cleaning up may need a little memory */
    if (r != 0)
        files_complain_inside(t->from_typed, path_text(&t->from) + top, vfs_error_text(r));
    path_text(&t->from)[t->from.len = top] = '\0';
    path_text(&temp)[temp.len = temp_top] = '\0';
    if (r == 0) {
        r = rename_to_target(t, &temp);
        if (r != 0)
            fail_to(t, r);
    }
    if (r != 0) {
        /* The unfinished copy has to be there. If it is not found, something is wrong with the file
         * system, and it can still be somewhere. */
        int found = vfs_stat(path_text(&temp), &st);
        if (found == VFS_ERR_NOT_FOUND || files_remove_tree(&temp, NULL, t->type) != 0)
            files_complain(path_text(&temp), found == 0 ? "this unfinished copy is left"
                                                        : "an unfinished copy may be left");
    }
    path_free(&temp);
    return r != 0 ? -1 : 0;
}

/* ---------- cp and mv ---------- */

#define MOVE_CWD_ALONE HAS_CWD ", so move it on its own"

/* The last name of a path that leads somewhere, without "." and ".."; empty for "/". Returns
 * VFS_ERR_NO_MEMORY if there is none for the copy that the name is in. */
static int real_name(struct path *copy, struct path *path, const char **name)
{
    int r = path_copy(copy, path);
    if (r != 0)
        return r;
    path_normalize(copy);
    *name = path_cut(copy);
    return 0;
}

/* Do both paths of t lead to the same file or directory, but with different last names? Then
 * letter case does not matter in its file system, and mv changes the spelling: "mv docs Docs". */
static int respells(struct transfer *t)
{
    struct path from, to;
    const char *old_name = "", *new_name = "";
    int r = vfs_same(path_text(&t->from), path_text(&t->to));
    if (r != 1)
        return 0;
    r = real_name(&from, &t->from, &old_name);
    int s = real_name(&to, &t->to, &new_name);
    r = r == 0 && s == 0 && strcmp(old_name, new_name) != 0;
    path_free(&from);
    path_free(&to);
    return r;
}

/* Where the current directory will be once the source, which it is in, has moved. */
static int moved_cwd(struct path *moved, struct transfer *t)
{
    struct path from;
    int r = path_copy(&from, &t->from);
    if (r == 0) {
        /* The names in front are the source's, though they may be spelled in another way, so
         * they are counted and not compared. */
        path_normalize(&from);
        const char *rest = path_cwd();
        for (const char *s = path_text(&from); *s; s++)
            if (*s == '/')
                while (*++rest && *rest != '/')
                    ;
        r = path_copy(moved, &t->to);
        if (r == 0)
            r = path_append(moved, rest, strlen(rest));
    }
    path_free(&from);
    return r;
}

/* mv to another file system: copies the source, and removes it only when the copy is there. The
 * copy cannot be changed until then: a user who sees both could think that one is too many. */
static void move_across(struct transfer *t)
{
    int r = t->type == VFS_DIR ? vfs_has_mount(path_text(&t->from)) : 0;
    if (r < 0)
        files_fail(t->from_typed, r);
    else if (r > 0)
        files_complain(t->from_typed, HAS_MOUNT);
    else if (copy(t) == 0 && files_remove_tree(&t->from, t->from_typed, t->type) != 0)
        files_complain(t->from_typed, "copied, but the original could not be removed completely");
}

static void move(struct transfer *t)
{
    struct path moved;
    int with_cwd = t->type == VFS_DIR ? files_has_cwd(path_text(&t->from)) : 0;
    int r = with_cwd < 0 ? with_cwd : 0;
    /* keeps_cwd saw to this before the first source moved, but a path can lead to another
     * place since. */
    if (with_cwd > 0 && !t->alone) {
        files_complain(t->from_typed, MOVE_CWD_ALONE);
        return;
    }
    path_init(&moved);
    if (with_cwd > 0)
        r = moved_cwd(&moved, t);
    if (r == 0)
        r = rename_to_target(t, &t->from);
    if (r == 0 && with_cwd)
        path_set_cwd(&moved);                   /* it goes along */
    else if (r == VFS_ERR_CROSS_FS && with_cwd)
        files_complain(t->from_typed, HAS_CWD);
    else if (r == VFS_ERR_CROSS_FS)
        move_across(t);
    else if (r == VFS_ERR_BUSY || r == VFS_ERR_INVALID || r == VFS_ERR_INTO_ITSELF ||
             r == VFS_ERR_NO_MEMORY)
        files_fail(t->from_typed, r);
    else if (r != 0)
        fail_to(t, r);
    path_free(&moved);
}

/* Adds the last name of from to the directory to. */
static int add_name(struct path *to, struct path *from)
{
    struct path copy;
    const char *name;
    int r = real_name(&copy, from, &name);
    if (r == 0)
        r = path_add(to, name);
    path_free(&copy);
    return r;
}

/* Would the source with that index land on another one? "mv a/x b/x dir" must not lose a/x, and
 * "mv a/x dir/x dir" not dir/x. A source that was placed is in the directory to now, and the
 * others are where they were. Returns 1 with the reason in *why, 0, or an error. */
static int lands_on_source(const struct args *a, const struct target *targets, int index,
                           struct path *to, struct transfer *t, const char **why)
{
    int r = 0;
    for (int i = 0; i < a->count - 1 && r == 0; i++) {
        struct path source, went;
        int placed = targets[i].placed;
        if (i == index)
            continue;
        r = path_resolve(&source, a->word[i]);
        path_init(&went);
        if (r == 0 && placed) {
            r = path_copy(&went, to);
            if (r == 0)
                r = add_name(&went, &source);
        }
        if (r == 0)
            r = vfs_same(path_text(&t->to), path_text(placed ? &went : &source));
        if (files_nowhere(r))
            r = 0;
        *why = placed ? "was just put there" : "is another source of this command";
        path_free(&source);
        path_free(&went);
    }
    return r;
}

/* May the source go to t->to? Checks what cp and mv have in common, and says what is wrong. */
static int target_ok(struct transfer *t)
{
    struct file *there;
    int same = 0, r = t->target->error;
    if (r == 0)
        r = file_open(path_text(&t->to), VFS_READ, &there);
    if (r == 0) {
        int known = t->target->known && file_same(there, t->target->known);
        file_put(there);
        same = vfs_same(path_text(&t->from), path_text(&t->to));
        if (same < 0)
            r = same;
        else if (!same && (t->type == VFS_DIR || !known))
            r = VFS_ERR_EXISTS;                 /* only a file replaces a file */
    } else if (r == VFS_ERR_NOT_FOUND && t->to.len > 0) {
        /* A new name. With a slash at its end it asks for a directory. */
        r = t->type == VFS_FILE && path_text(&t->to)[t->to.len - 1] == '/' ? VFS_ERR_NOT_DIR : 0;
    }
    if (r != 0)
        fail_to(t, r);
    else if (same && !(t->moving && respells(t)))
        files_complain_inside(t->to_typed, path_text(&t->to) + t->to_top, "is the source itself");
    else
        return 1;
    return 0;
}

/* cp or mv of the source with that index, to the path to or, with into, to its own name in that
 * directory. */
static void transfer(const struct args *a, struct target *targets, int index, struct path *to,
                     int into, int moving)
{
    const char *from_typed = a->word[index], *why = "";
    struct transfer t = {
        .moving = moving,
        .alone = a->count == 2,
        .target = &targets[index],
        .later = a->count - 2 - index,
        .from_typed = from_typed,
        .to_typed = a->word[a->count - 1],
        .to_top = to->len,
    };
    struct vfs_stat st;
    int r = path_resolve(&t.from, from_typed);
    if (r == 0 && (moving || a->recursive))
        r = files_keep(path_text(&t.from));     /* a copy has all of it, and mv removes no more */
    if (r == 0)
        r = vfs_stat(path_text(&t.from), &st);
    if (r == 0 && st.type == VFS_DIR && !moving && !a->recursive)
        r = VFS_ERR_IS_DIR;
    if (r != 0) {
        files_fail(from_typed, r);
        vfs_let_go(thread_current());
        path_free(&t.from);
        return;
    }
    t.type = st.type;
    path_strip_slashes(&t.from);
    r = path_copy(&t.to, to);
    if (r == 0 && into && !(moving && respells(&t)))
        r = add_name(&t.to, &t.from);
    if (to->len == 1 && t.to.len > 1)
        t.to_top = 0;                           /* to is "/": the name follows it without another */
    if (r == 0)
        r = lands_on_source(a, targets, index, to, &t, &why);
    if (r < 0)
        fail_to(&t, r);
    else if (r > 0)
        files_complain_inside(t.to_typed, path_text(&t.to) + t.to_top, why);
    else if (target_ok(&t))
        moving ? move(&t) : (void)copy(&t);
    vfs_let_go(thread_current());
    path_free(&t.from);
    path_free(&t.to);
}

/* Relative paths need a current directory that is there from the start. If something else has
 * removed it, "mv /q/docs b /p" could bring it back as /p/docs, and b, which led nowhere, would
 * be a file that nobody named. Returns 0 after a message for each path that needs it. */
static int cwd_is_there(const struct args *a)
{
    struct vfs_stat st;
    int there = 1, r = vfs_stat(path_cwd(), &st);
    if (r == 0 && st.type != VFS_DIR)
        r = VFS_ERR_NOT_DIR;
    for (int i = 0; i < a->count && r != 0; i++) {
        if (*a->word[i] == '/')
            continue;
        files_complain(a->word[i],
                       files_nowhere(r) ? "the current directory is gone" : vfs_error_text(r));
        there = 0;
    }
    return there;
}

/* mv of several sources cannot take the current directory along, because the paths after it
 * would lead somewhere else. Returns 0 after a message for each source that would. */
static int keeps_cwd(const struct args *a)
{
    int keeps = 1;
    for (int i = 0; i < a->count - 1; i++) {
        struct path from;
        int r = path_resolve(&from, a->word[i]);
        if (r == 0)
            r = files_has_cwd(path_text(&from));
        if (r < 0 && !files_nowhere(r))
            files_fail(a->word[i], r);
        else if (r > 0)
            files_complain(a->word[i], MOVE_CWD_ALONE);
        else
            r = 0;
        keeps = keeps && r == 0;
        path_free(&from);
    }
    return keeps;
}

/* Opens the files that are at the targets before the command changes anything. cp and mv replace
 * those, but not one that gets a target's name while they run, even if another file had it at the
 * start: the user may have put it there, and did not know when typing the command that it would go.
 * An open file shows which one it is, also when it was removed or renamed. Each source lets go of
 * its own when its turn is over. */
static void look_at_targets(const struct args *a, struct target *targets, struct path *to, int into)
{
    for (int i = 0; i < a->count - 1; i++) {
        struct target *t = &targets[i];
        struct vfs_stat st;
        struct path from, target;
        *t = (struct target){ 0 };
        path_init(&target);
        int r = path_resolve(&from, a->word[i]);
        if (r == 0)
            r = path_copy(&target, to);
        if (r == 0 && into)
            r = add_name(&target, &from);
        if (r == 0)
            r = file_open(path_text(&target), VFS_READ, &t->known);
        if (r == 0) {
            file_stat(t->known, &st);
            if (st.type == VFS_DIR)
                forget(t);                      /* it is never replaced */
        }
        t->error = files_nowhere(r) ? 0 : r;
        path_free(&from);
        path_free(&target);
    }
}

/* The target's path is worked out once, before anything changes. The current directory is there at
 * the start, if the sources need it, and this command does not move it before the last of them. But
 * Files can rename or delete it, or the target, between two sources. Then the paths of the others
 * lead nowhere, and each of them gets a message. */
static void transfer_all(const struct args *a, int moving)
{
    const char *typed = a->word[a->count - 1];
    struct target *targets = NULL;              /* on the heap: they are large for the stack */
    struct vfs_stat st;
    struct path to;
    if (!cwd_is_there(a))
        return;
    int r = path_resolve(&to, typed);
    if (r == 0)
        r = vfs_stat(path_text(&to), &st);
    int into = r == 0 && st.type == VFS_DIR;
    if (r == VFS_ERR_NOT_FOUND && a->count == 2 && *typed)
        r = 0;                                  /* a new name */
    if (r == 0 && a->count > 2 && !into)
        r = VFS_ERR_NOT_DIR;
    if (r == 0 && !(targets = kmalloc((uint32_t)a->count * sizeof(*targets))))
        r = VFS_ERR_NO_MEMORY;
    if (r != 0) {
        files_fail(typed, r);
    } else if (!moving || a->count == 2 || keeps_cwd(a)) {
        if (into)
            path_normalize(&to);                /* "mv a b a/../dir" takes a away */
        look_at_targets(a, targets, &to, into);
        for (int i = 0; i < a->count - 1; i++) {
            transfer(a, targets, i, &to, into, moving);
            forget(&targets[i]);
        }
    }
    kfree(targets);
    path_free(&to);
}

void files_cp(struct args *a)
{
    transfer_all(a, 0);
}

void files_mv(struct args *a)
{
    transfer_all(a, 1);
}
