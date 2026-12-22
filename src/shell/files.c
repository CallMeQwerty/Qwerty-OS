#include "shell/files.h"
#include "fs/vfs.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "lib/kstring.h"
#include "lib/printf.h"
#include "shell/files_internal.h"
#include "shell/path.h"
#include "shell/shell.h"

#include <stddef.h>
#include <stdint.h>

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

void files_complain_inside(const char *typed, const char *rest, const char *reason)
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

void files_complain(const char *typed, const char *reason)
{
    files_complain_inside(typed, "", reason);
}

void files_fail(const char *typed, int error)
{
    files_complain(typed, vfs_error_text(error));
}

/* ---------- arguments ---------- */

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

int files_nowhere(int r)
{
    return r == VFS_ERR_NOT_FOUND || r == VFS_ERR_NOT_DIR;
}

int files_has_cwd(const char *path)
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

int files_remove_tree(struct path *p, const char *typed, enum vfs_type type)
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
