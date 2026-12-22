#include "shell/files.h"
#include "fs/vfs.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "lib/kstring.h"
#include "lib/printf.h"
#include "shell/shell.h"

#include <stddef.h>
#include <stdint.h>

/* ---------- paths ---------- */

#define SHORT_PATH 256

/* A path that grows as needed. A short one needs no memory from the heap, so that rm works
 * when files have filled it. */
struct path {
    char *heap;                                 /* the text once it is long, or NULL */
    uint32_t len;
    uint32_t size;                              /* room for the text, with its NUL */
    char first[SHORT_PATH];                     /* the text while it is short */
};

static struct path cwd = { .len = 1, .size = SHORT_PATH, .first = "/" };

static char *path_text(struct path *p)
{
    return p->heap ? p->heap : p->first;
}

static void path_init(struct path *p)
{
    p->heap = NULL;
    p->len = 0;
    p->size = SHORT_PATH;
    p->first[0] = '\0';
}

static void path_free(struct path *p)
{
    kfree(p->heap);
    path_init(p);
}

/* Appends len bytes of s. If there is no memory for them, the path stays as it is. */
static int path_append(struct path *p, const char *s, uint32_t len)
{
    if (p->len + len + 1 > p->size) {
        uint32_t size = (p->len + len + 1) * 2;
        char *heap = kmalloc(size);
        if (!heap)
            return VFS_ERR_NO_MEMORY;
        memcpy(heap, path_text(p), p->len);
        kfree(p->heap);
        p->heap = heap;
        p->size = size;
    }
    memcpy(path_text(p) + p->len, s, len);
    p->len += len;
    path_text(p)[p->len] = '\0';
    return 0;
}

static int path_copy(struct path *p, struct path *from)
{
    path_init(p);
    return path_append(p, path_text(from), from->len);
}

/* Appends a name, after a slash unless there is one already. */
static int path_add(struct path *p, const char *name)
{
    uint32_t len = p->len;
    int r = 0;
    if (len == 0 || path_text(p)[len - 1] != '/')
        r = path_append(p, "/", 1);
    if (r == 0)
        r = path_append(p, name, strlen(name));
    if (r != 0)
        path_text(p)[p->len = len] = '\0';
    return r;
}

/* Takes off what path_add added. The name stays in the buffer, behind the end, until the next
 * change; it is returned. */
static const char *path_cut(struct path *p)
{
    char *s = path_text(p);
    while (s[--p->len] != '/')
        ;
    s[p->len] = '\0';
    return s + p->len + 1;
}

static void path_strip_slashes(struct path *p)
{
    while (p->len > 1 && path_text(p)[p->len - 1] == '/')
        path_text(p)[--p->len] = '\0';
}

/* Takes ".", ".." and slashes to spare out of the text. That is right only for a path that is
 * known to lead somewhere: the VFS follows "..", and finds that "/none/.." does not exist.
 * There are no links, so the directory above is the one before it in the text. */
static void path_normalize(struct path *p)
{
    char *s = path_text(p);
    uint32_t out = 0;                           /* s[0..out) is done; no slash at its end */
    for (uint32_t i = 0, len; s[i]; i += len) {
        while (s[i] == '/')
            i++;
        for (len = 0; s[i + len] && s[i + len] != '/';)
            len++;
        if (len == 0 || (len == 1 && s[i] == '.'))
            continue;
        if (len == 2 && s[i] == '.' && s[i + 1] == '.') {
            while (out > 0 && s[--out] != '/')
                ;
            continue;
        }
        s[out++] = '/';
        memmove(s + out, s + i, len);
        out += len;
    }
    if (out == 0)
        s[out++] = '/';
    s[out] = '\0';
    p->len = out;
}

/* The absolute path for one that was typed. */
static int path_resolve(struct path *p, const char *typed)
{
    path_init(p);
    if (!*typed)
        return VFS_ERR_NOT_FOUND;               /* not the current directory: think of rm "" */
    int r = 0;
    if (*typed != '/')
        r = path_append(p, path_text(&cwd), cwd.len);
    if (r == 0)
        r = *typed == '/' ? path_append(p, typed, strlen(typed)) : path_add(p, typed);
    return r;
}

/* Makes p the current directory and takes its memory over. */
static void path_set_cwd(struct path *p)
{
    path_normalize(p);
    path_free(&cwd);
    if (p->len < SHORT_PATH) {
        memcpy(cwd.first, path_text(p), p->len + 1);
        cwd.len = p->len;
        path_free(p);
    } else {
        cwd = *p;
        path_init(p);
    }
}

const char *path_cwd(void)
{
    return path_text(&cwd);
}

int path_chdir(const char *path)
{
    struct path p;
    struct vfs_stat st;
    path_init(&p);
    int r = path_append(&p, path, strlen(path));
    if (r == 0)
        r = vfs_stat(path, &st);
    if (r == 0 && st.type != VFS_DIR)
        r = VFS_ERR_NOT_DIR;
    if (r == 0)
        path_set_cwd(&p);
    path_free(&p);
    return r;
}

/* ---------- output ---------- */

static const char *command;                     /* the one that runs, for its messages */
static int errors;                              /* how many it has printed */
static int quiet;

void files_quiet(int on)
{
    quiet = on;
}

/* Prints a byte from a file or a name as the character it is, or as '?' if it is a control
 * character or not ASCII: those could move the cursor, or start an escape sequence in the
 * terminal at the other end of the serial port. */
static void put_byte(char c)
{
    console_putchar(c >= 32 && c < 127 ? c : '?');
}

static void put_name(const char *name)
{
    while (*name)
        put_byte(*name++);
}

/* Prints "<command>: <path>: <reason>". The path is the one that was typed and, for something
 * inside that directory, the rest of the way to it. */
static void files_complain_inside(const char *typed, const char *rest, const char *reason)
{
    errors++;
    if (quiet)
        return;
    size_t len = strlen(typed);
    if (len > 0 && typed[len - 1] == '/' && *rest == '/')
        rest++;
    kprintf("%s: ", command);
    put_name(len > 0 || *rest ? typed : "\"\"");
    put_name(rest);
    kprintf(": %s\n", reason);
}

static void files_complain(const char *typed, const char *reason)
{
    files_complain_inside(typed, "", reason);
}

static void files_fail(const char *typed, int error)
{
    files_complain(typed, vfs_error_text(error));
}

/* ---------- arguments ---------- */

struct args {
    int count;
    int recursive;                              /* -r was among them */
    const char *word[SHELL_LINE_MAX / 2];
    char text[SHELL_LINE_MAX];
};

/* Splits line into words at the spaces that are not in quotes, '...' or "...". Returns what is
 * wrong with it, or NULL. */
static const char *split(struct args *a, const char *line)
{
    char *out = a->text;
    a->count = a->recursive = 0;
    if (strlen(line) >= sizeof(a->text))
        return "the line is too long";
    for (;;) {
        while (*line == ' ')
            line++;
        if (!*line)
            return NULL;
        a->word[a->count++] = out;
        char quote = '\0';
        for (; *line && (quote || *line != ' '); line++) {
            if (quote ? *line == quote : *line == '"' || *line == '\'')
                quote = quote ? '\0' : *line;
            else
                *out++ = *line;
        }
        if (quote)
            return "a quote is not closed";
        *out++ = '\0';
    }
}

/* Takes the options out of the words, up to a "--". Returns 0 if there is one that is not
 * allowed. */
static int take_options(struct args *a, int allow_recursive)
{
    int kept = 0, options = 1;
    for (int i = 0; i < a->count; i++) {
        const char *word = a->word[i];
        if (!options || word[0] != '-' || !word[1])
            a->word[kept++] = word;
        else if (strcmp(word, "--") == 0)
            options = 0;
        else if (strcmp(word, "-r") == 0 && allow_recursive)
            a->recursive = 1;
        else
            return 0;
    }
    a->count = kept;
    return 1;
}

/* ---------- ls, cd, pwd, cat, touch, mkdir ---------- */

static void list_entry(const char *name, enum vfs_type type, uint32_t size)
{
    if (type == VFS_DIR)
        kprintf("         -  ");
    else
        kprintf("%10u  ", size);
    put_name(name);
    kprintf(type == VFS_DIR ? "/\n" : "\n");
}

static void list_directory(const char *typed, const char *path)
{
    struct vfs_dirent e;
    int r, fd = vfs_open(path, VFS_READ);
    if (fd < 0) {
        files_fail(typed, fd);
        return;
    }
    while ((r = vfs_readdir(fd, &e)) == 1)
        list_entry(e.name, e.type, e.size);
    vfs_close(fd);
    if (r < 0)
        files_fail(typed, r);
}

/* The files among the arguments first, then what is in each of the directories. */
static void ls(struct args *a)
{
    int listed = 0;
    if (a->count == 0)
        a->word[a->count++] = ".";
    for (int directories = 0; directories < 2; directories++) {
        for (int i = 0; i < a->count; i++) {
            const char *typed = a->word[i];
            struct vfs_stat st;
            struct path p;
            int r = path_resolve(&p, typed);
            if (r == 0)
                r = vfs_stat(path_text(&p), &st);
            if (r != 0 && !directories) {
                files_fail(typed, r);
            } else if (r == 0 && !directories && st.type == VFS_FILE) {
                list_entry(typed, st.type, st.size);
                listed = 1;
            } else if (r == 0 && directories && st.type == VFS_DIR) {
                if (listed)
                    kprintf("\n");
                if (a->count > 1) {
                    put_name(typed);
                    kprintf(":\n");
                }
                list_directory(typed, path_text(&p));
                listed = 1;
            }
            path_free(&p);
        }
    }
}

static void cd(struct args *a)
{
    const char *typed = a->count ? a->word[0] : "/";
    struct path p;
    int r = path_resolve(&p, typed);
    if (r == 0)
        r = path_chdir(path_text(&p));
    if (r != 0)
        files_fail(typed, r);
    path_free(&p);
}

static void pwd(struct args *a)
{
    (void)a;
    struct vfs_stat st;
    int r = vfs_stat(path_cwd(), &st);
    if (r == 0 && st.type != VFS_DIR)
        r = VFS_ERR_NOT_DIR;
    if (r != 0) {
        files_fail(path_cwd(), r);
        return;
    }
    put_name(path_cwd());
    kprintf("\n");
}

/* Prints a file as text. A line can end with "\n" or, as in files from Windows, "\r\n". If the
 * last one does not end, cat ends it, so that the prompt starts on a line of its own. */
static void cat_file(const char *typed, const char *path)
{
    char buf[512], last = '\n';
    int32_t n = vfs_open(path, VFS_READ);
    if (n < 0) {
        files_fail(typed, n);
        return;
    }
    int fd = n;
    int cr = 0;                                 /* a '\r' waits for what comes after it */
    while ((n = vfs_read(fd, buf, sizeof(buf))) > 0) {
        for (int32_t i = 0; i < n; i++) {
            last = buf[i];
            if (cr && last != '\n')
                put_byte('\r');
            cr = last == '\r';
            if (last == '\n' || last == '\t')
                console_putchar(last);
            else if (!cr)
                put_byte(last);
        }
    }
    vfs_close(fd);
    if (cr)
        put_byte('\r');
    if (last != '\n')
        console_putchar('\n');
    if (n < 0)
        files_fail(typed, n);
}

static void cat(struct args *a)
{
    for (int i = 0; i < a->count; i++) {
        struct path p;
        int r = path_resolve(&p, a->word[i]);
        if (r == 0)
            cat_file(a->word[i], path_text(&p));
        else
            files_fail(a->word[i], r);
        path_free(&p);
    }
}

/* Makes the files that are not there. The VFS keeps no times, so there is nothing to change
 * about the others. */
static void touch(struct args *a)
{
    for (int i = 0; i < a->count; i++) {
        struct vfs_stat st;
        struct path p;
        int r = path_resolve(&p, a->word[i]);
        if (r == 0)
            r = vfs_stat(path_text(&p), &st);
        if (r == VFS_ERR_NOT_FOUND && p.len > 0) {
            r = vfs_open(path_text(&p), VFS_WRITE | VFS_CREATE);
            if (r >= 0)
                r = vfs_close(r);
            else if (r == VFS_ERR_IS_DIR)
                r = VFS_ERR_NOT_FOUND;          /* "touch new/": there is no such directory */
        }
        if (r != 0)
            files_fail(a->word[i], r);
        path_free(&p);
    }
}

static void mkdir(struct args *a)
{
    for (int i = 0; i < a->count; i++) {
        struct path p;
        int r = path_resolve(&p, a->word[i]);
        if (r == 0)
            r = vfs_mkdir(path_text(&p));
        if (r != 0)
            files_fail(a->word[i], r);
        path_free(&p);
    }
}

/* ---------- rm ---------- */

#define HAS_CWD   "is the current directory or contains it"
#define HAS_MOUNT "another file system is mounted in it"
#define MOVE_CWD_ALONE HAS_CWD ", so move it on its own"

/* Does this result say that a path leads nowhere? After any other error it may lead somewhere:
 * the file system could not tell. */
static int files_nowhere(int r)
{
    return r == VFS_ERR_NOT_FOUND || r == VFS_ERR_NOT_DIR;
}

/* Is the current directory the directory at path, or below it? One that is gone is nowhere. */
static int files_has_cwd(const char *path)
{
    int r = vfs_is_inside(path_cwd(), path);
    return files_nowhere(r) ? 0 : r;
}

/* Removes the files in the directory p up to its first subdirectory, whose name it adds to p.
 * If something cannot be removed, p names it. */
static int remove_files(struct path *p)
{
    struct vfs_dirent e;
    int r, progress = 0, fd = vfs_open(path_text(p), VFS_READ);
    if (fd < 0)
        return fd;
    while ((r = vfs_readdir(fd, &e)) == 1) {
        r = path_add(p, e.name);
        progress = 1;
        if (r != 0 || e.type == VFS_DIR)
            break;
        r = vfs_unlink(path_text(p));
        if (r != 0)
            break;
        path_cut(p);
    }
    vfs_close(fd);
    return r != 0 || progress ? r : VFS_ERR_NOT_EMPTY;
}

/* Removes the file or directory p, which typed leads to, with everything in it. It goes down
 * by adding names to p and up by cutting them off, and starts each directory's listing again
 * when it comes back to it, so the stack and the descriptors it uses do not depend on the depth
 * of the tree. It stops at the first thing that does not go, says what it is and returns -1.
 * typed is NULL if nobody typed the path. */
static int files_remove_tree(struct path *p, const char *typed, enum vfs_type type)
{
    uint32_t top = p->len;
    int r = type == VFS_FILE ? vfs_unlink(path_text(p)) : VFS_ERR_NOT_EMPTY;
    while (type == VFS_DIR) {
        r = vfs_rmdir(path_text(p));
        if (r == 0 && p->len == top)
            break;
        if (r == 0)
            path_cut(p);
        else if (r != VFS_ERR_NOT_EMPTY || (r = remove_files(p)) != 0)
            break;
    }
    if (r != 0)
        files_complain_inside(typed ? typed : "", path_text(p) + (typed ? top : 0),
                              vfs_error_text(r));
    path_text(p)[p->len = top] = '\0';
    return r != 0 ? -1 : 0;
}

static void rm(struct args *a)
{
    for (int i = 0; i < a->count; i++) {
        const char *typed = a->word[i];
        struct vfs_stat st;
        struct path p;
        int r = path_resolve(&p, typed);
        if (r == 0)
            r = vfs_stat(path_text(&p), &st);
        int with_cwd = 0;
        if (r == 0 && st.type == VFS_DIR) {
            r = with_cwd = a->recursive ? files_has_cwd(path_text(&p)) : VFS_ERR_IS_DIR;
            if (r == 0)
                r = vfs_has_mount(path_text(&p));
        }
        if (r < 0) {
            files_fail(typed, r);
        } else if (r > 0) {
            files_complain(typed, with_cwd ? HAS_CWD : HAS_MOUNT);
        } else {
            path_strip_slashes(&p);
            files_remove_tree(&p, typed, st.type);
        }
        path_free(&p);
    }
}

/* ---------- copying ---------- */

#define COPY_BUFFER 32768u                      /* bytes read and written at a time */

/* One source of cp or mv, and where it goes. */
struct transfer {
    int moving;                                 /* mv */
    int alone;                                  /* the command has no other source */
    int placed;                                 /* it is there now */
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

/* Copies the file from into a new file at to. */
static int copy_file(const char *from, const char *to, uint8_t *buf)
{
    int in = vfs_open(from, VFS_READ);
    if (in < 0)
        return in;
    /* VFS_EXCLUSIVE, because two names of the source can be the same one where the copy goes,
     * if letter case does not matter there. */
    int out = vfs_open(to, VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE);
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
    /* The order is the same every time, because nothing changes from meanwhile. */
    while (skipping && (r = vfs_readdir(fd, &e)) == 1)
        skipping = strcmp(e.name, after) != 0;
    if (skipping)
        r = r < 0 ? r : VFS_ERR_NOT_FOUND;      /* never take it for the end */
    while (!skipping && (r = vfs_readdir(fd, &e)) == 1) {
        r = path_add(from, e.name);
        if (r == 0)
            r = path_add(to, e.name);
        if (r == 0)
            r = e.type == VFS_DIR ? vfs_mkdir(path_text(to))
                                  : copy_file(path_text(from), path_text(to), buf);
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

/* Copies the directory from, with everything in it, to the new directory to. Like remove_tree,
 * it needs no more stack or descriptors for a deep tree. */
static int copy_tree(struct path *from, struct path *to, uint8_t *buf)
{
    uint32_t top = from->len;
    const char *after = NULL;
    int r = vfs_mkdir(path_text(to));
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

/* Finds a name that is free in the directory where to will be. The name is one that FAT32
 * allows, in the short form too. */
static int temporary_path(struct path *temp, struct path *to)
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
            r = vfs_stat(path_text(temp), &st);
        if (r != 0)
            return r == VFS_ERR_NOT_FOUND ? 0 : r;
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
 * looks like a whole one. Returns 0, or -1 after a message. */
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
    if (r == 0)
        r = temporary_path(&temp, &t->to);
    if (r != 0) {
        fail_to(t, r);
        path_free(&temp);
        return -1;
    }
    temp_top = temp.len;
    uint8_t *buf = kmalloc(COPY_BUFFER);
    if (!buf)
        r = VFS_ERR_NO_MEMORY;
    else if (t->type == VFS_DIR)
        r = copy_tree(&t->from, &temp, buf);
    else
        r = copy_file(path_text(&t->from), path_text(&temp), buf);
    kfree(buf);                                 /* now: cleaning up may need a little memory */
    if (r != 0)
        files_complain_inside(t->from_typed, path_text(&t->from) + top, vfs_error_text(r));
    path_text(&t->from)[t->from.len = top] = '\0';
    path_text(&temp)[temp.len = temp_top] = '\0';
    if (r == 0) {
        r = vfs_rename(path_text(&temp), path_text(&t->to));
        if (r != 0)
            fail_to(t, r);
        t->placed = r == 0;
    }
    if (r != 0) {
        /* If the file system cannot tell whether the unfinished copy is there, say so. */
        int found = vfs_stat(path_text(&temp), &st);
        if (found != VFS_ERR_NOT_FOUND && files_remove_tree(&temp, NULL, t->type) != 0)
            files_complain(path_text(&temp), found == 0 ? "this unfinished copy is left"
                                                        : "an unfinished copy may be left");
    }
    path_free(&temp);
    return r != 0 ? -1 : 0;
}

/* ---------- cp and mv ---------- */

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

/* mv to another file system: copies the source, and removes it only when the copy is there. */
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
    if (r == 0) {
        r = vfs_rename(path_text(&t->from), path_text(&t->to));
        t->placed = r == 0;
    }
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
static int lands_on_source(const struct args *a, const char *placed, int index, struct path *to,
                           struct transfer *t, const char **why)
{
    int r = 0;
    for (int i = 0; i < a->count - 1 && r == 0; i++) {
        struct path source, went;
        if (i == index)
            continue;
        r = path_resolve(&source, a->word[i]);
        path_init(&went);
        if (r == 0 && placed[i]) {
            r = path_copy(&went, to);
            if (r == 0)
                r = add_name(&went, &source);
        }
        if (r == 0)
            r = vfs_same(path_text(&t->to), path_text(placed[i] ? &went : &source));
        if (files_nowhere(r))
            r = 0;
        *why = placed[i] ? "was just put there" : "is another source of this command";
        path_free(&source);
        path_free(&went);
    }
    return r;
}

/* May the source go to t->to? Checks what cp and mv have in common, and says what is wrong. */
static int target_ok(struct transfer *t)
{
    struct vfs_stat st;
    int same = 0, r = vfs_stat(path_text(&t->to), &st);
    if (r == 0) {
        same = vfs_same(path_text(&t->from), path_text(&t->to));
        if (same < 0)
            r = same;
        else if (!same && (t->type == VFS_DIR || st.type == VFS_DIR))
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
 * directory. Sets placed[index] if it is there afterwards. */
static void transfer(const struct args *a, char *placed, int index, struct path *to, int into,
                     int moving)
{
    const char *from_typed = a->word[index], *why = "";
    struct transfer t = {
        .moving = moving,
        .alone = a->count == 2,
        .from_typed = from_typed,
        .to_typed = a->word[a->count - 1],
        .to_top = to->len,
    };
    struct vfs_stat st;
    int r = path_resolve(&t.from, from_typed);
    if (r == 0)
        r = vfs_stat(path_text(&t.from), &st);
    if (r == 0 && st.type == VFS_DIR && !moving && !a->recursive)
        r = VFS_ERR_IS_DIR;
    if (r != 0) {
        files_fail(from_typed, r);
        path_free(&t.from);
        return;
    }
    t.type = st.type;
    path_strip_slashes(&t.from);
    r = path_copy(&t.to, to);
    if (r == 0 && into && !(moving && respells(&t)))
        r = add_name(&t.to, &t.from);
    if (r == 0)
        r = lands_on_source(a, placed, index, to, &t, &why);
    if (r < 0)
        fail_to(&t, r);
    else if (r > 0)
        files_complain_inside(t.to_typed, path_text(&t.to) + t.to_top, why);
    else if (target_ok(&t))
        moving ? move(&t) : (void)copy(&t);
    placed[index] = (char)t.placed;
    path_free(&t.from);
    path_free(&t.to);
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

/* The target's path is worked out once, before anything changes. What the paths of the sources
 * depend on stays as well: the current directory is the same until the last one is done. */
static void transfer_all(const struct args *a, int moving)
{
    const char *typed = a->word[a->count - 1];
    char placed[SHELL_LINE_MAX / 2] = { 0 };
    struct vfs_stat st;
    struct path to;
    int r = path_resolve(&to, typed);
    if (r == 0)
        r = vfs_stat(path_text(&to), &st);
    int into = r == 0 && st.type == VFS_DIR;
    if (r == VFS_ERR_NOT_FOUND && a->count == 2 && *typed)
        r = 0;                                  /* a new name */
    if (r == 0 && a->count > 2 && !into)
        r = VFS_ERR_NOT_DIR;
    if (r != 0) {
        files_fail(typed, r);
    } else if (!moving || a->count == 2 || keeps_cwd(a)) {
        if (into)
            path_normalize(&to);                /* "mv a b a/../dir" takes a away */
        for (int i = 0; i < a->count - 1; i++)
            transfer(a, placed, i, &to, into, moving);
    }
    path_free(&to);
}

static void files_cp(struct args *a)
{
    transfer_all(a, 0);
}

static void files_mv(struct args *a)
{
    transfer_all(a, 1);
}

/* ---------- the table ---------- */

struct file_command {
    const char *name, *usage, *help;
    int min, max;                               /* how many paths it takes */
    int recursive;                              /* does it know -r? */
    void (*fn)(struct args *a);
};

#define ANY SHELL_LINE_MAX

/* clang-format off */
static const struct file_command commands[] = {
    { "ls",    "ls [path]...",           "list directories, with file sizes",    0, ANY, 0, ls       },
    { "cd",    "cd [directory]",         "change the current directory",         0, 1,   0, cd       },
    { "pwd",   "pwd",                    "print the current directory",          0, 0,   0, pwd      },
    { "cat",   "cat <file>...",          "print files as text",                  1, ANY, 0, cat      },
    { "touch", "touch <file>...",        "make empty files",                     1, ANY, 0, touch    },
    { "mkdir", "mkdir <directory>...",   "make directories",                     1, ANY, 0, mkdir    },
    { "rm",    "rm [-r] <path>...",      "remove files, or directories with -r", 1, ANY, 1, rm       },
    { "cp",    "cp [-r] <from>... <to>", "copy files, or directories with -r",   2, ANY, 1, files_cp },
    { "mv",    "mv <from>... <to>",      "move or rename files and directories", 2, ANY, 0, files_mv },
};
/* clang-format on */

#define NUM_COMMANDS (sizeof(commands) / sizeof(commands[0]))

int files_run(const char *name, const char *args)
{
    struct args a;
    for (unsigned i = 0; i < NUM_COMMANDS; i++) {
        const struct file_command *c = &commands[i];
        if (strcmp(name, c->name) != 0)
            continue;
        command = name;
        errors = 0;
        const char *wrong = split(&a, args);
        if (!wrong && take_options(&a, c->recursive) && a.count >= c->min && a.count <= c->max) {
            c->fn(&a);
        } else {
            errors++;
            if (!quiet && wrong)
                kprintf("%s: %s\n", name, wrong);
            else if (!quiet)
                kprintf("usage: %s\n", c->usage);
        }
        return errors ? -1 : 1;
    }
    return 0;
}

void files_help(void)
{
    for (unsigned i = 0; i < NUM_COMMANDS; i++)
        kprintf("  %s%s- %s\n", commands[i].usage,
                "                        " + strlen(commands[i].usage), commands[i].help);
    kprintf("Paths are relative to the current directory. Put quotes around spaces.\n");
}
