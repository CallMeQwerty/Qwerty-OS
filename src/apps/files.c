#include "apps/files.h"
#include "drivers/keyboard.h"
#include "fs/file.h"
#include "fs/path.h"
#include "fs/tree.h"
#include "fs/vfs.h"
#include "gui/app.h"
#include "gui/gfx.h"
#include "gui/icons.h"
#include "gui/widget.h"
#include "gui/wm.h"
#include "kernel/heap.h"
#include "lib/kstring.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* The layout, on the 4 px grid. The list and the fields grow with the window. */
#define PAD       12
#define GAP       8
#define CONTROL_H 24
#define TEXT_Y    4                             /* a label next to a 24 px control */
#define BUTTON_W  80
#define PATH_Y    12                            /* the way up and the path */
#define TOOLS_Y   44                            /* what to do with the chosen entry */
#define LIST_Y    76
#define WIN_W     520
#define WIN_H     356                           /* 12 rows */
#define MIN_W     440
#define MIN_H     176                           /* 3 rows */

#define ESC 0x1B

static struct window *window;
static struct widget_panel panel;

static struct widget up, path_field;
static struct widget new_folder, rename, delete;
static struct widget list, status;
/* The question that takes the place of the buttons, or of the path as well. */
static struct widget prompt, name_field, yes, no, warning;

/* What the window waits for: a choice in the list, or the answer to a question. */
static enum { BROWSE, NEW_FOLDER, RENAME, DELETE } mode;

/* ---------- lines of text ---------- */

/* The message in the status line: what it is about, and what is wrong with it. While there is
 * none (message is NULL), the line shows how many entries the folder has. */
static char about[WIDGET_LINE_MAX + 1];
static const char *message;
static int about_list;                          /* it says that the list is an old one */

static uint32_t entry_count(void);

static void show_status(void)
{
    static char text[WIDGET_LINE_MAX + 1], tail[64];
    uint32_t n = entry_count();
    if (message) {
        ksnprintf(tail, sizeof(tail), ": %s", message);
        widget_compose(text, status.r.w, "", about, tail);
    } else {
        ksnprintf(text, sizeof(text), "%u %s", n, n == 1 ? "item" : "items");
    }
    widget_set_style(&status, message ? WIDGET_NORMAL : WIDGET_MUTED);
    widget_set_text(&status, text);
}

static void say(const char *name, const char *what)
{
    widget_shorten(about, name, WIDGET_LINE_MAX);
    message = what;
    about_list = 0;
    show_status();
}

static void say_error(const char *name, int error)
{
    say(name, vfs_error_text(error));
}

static void say_nothing(void)
{
    message = NULL;
    show_status();
}

/* ---------- the folder ---------- */

struct entry {
    uint32_t name;                              /* where it starts in the listing's names */
    uint32_t size;
    enum vfs_type type;
};

/* What is in a folder. The names are one after the other in one block, each with its NUL,
 * because a folder can have thousands and the names can be long. */
struct listing {
    struct entry *entries;
    uint32_t count, room;
    char *names;
    uint32_t names_len, names_room;
};

static struct path folder;                      /* the one that is shown */
static struct listing shown;
static uint32_t seen;                           /* vfs_changes() before it was read */
static int old;                                 /* no memory to read it again: try later */

/* A folder that stays open, so that is_unchanged can tell whether it is still the same. If it is
 * removed meanwhile, its space on the disk only comes free after let_go. */
struct held {
    struct file *file;                          /* NULL: none */
    uint32_t moves, changed;                    /* vfs_moves() and file_changes() from before its
                                                 * path was followed and it was read */
};

/* The folder, from before it was read. None if there was no memory for it, or while the window is
 * hidden or asks something. */
static struct held held;
/* The path field's text. The end of a path that is too long for it. */
static char path_buf[1024];

static uint32_t entry_count(void)
{
    return shown.count;
}

static const char *name_at(int item)
{
    return shown.names + shown.entries[item].name;
}

/* The block p with room for need elements of unit bytes, moved if it has to be, or NULL if
 * there is no memory; then p stays. */
static void *reserve(void *p, uint32_t *room, uint32_t need, uint32_t unit)
{
    if (need <= *room)
        return p;
    uint32_t more = need < 32 ? 64 : need * 2;
    p = krealloc(p, more * unit);
    if (p)
        *room = more;
    return p;
}

static void listing_free(struct listing *l)
{
    kfree(l->entries);
    kfree(l->names);
    memset(l, 0, sizeof(*l));
}

static int listing_add(const struct vfs_dirent *e, void *arg)
{
    struct listing *l = arg;
    uint32_t len = strlen(e->name) + 1;
    struct entry *entries = reserve(l->entries, &l->room, l->count + 1, sizeof(*entries));
    if (!entries)
        return VFS_ERR_NO_MEMORY;
    l->entries = entries;
    char *names = reserve(l->names, &l->names_room, l->names_len + len, 1);
    if (!names)
        return VFS_ERR_NO_MEMORY;
    l->names = names;
    memcpy(names + l->names_len, e->name, len);
    entries[l->count++] = (struct entry){ l->names_len, e->size, e->type };
    l->names_len += len;
    return 0;
}

/* Does a belong before b? Folders come first, then the names decide, whatever their letter
 * case. Names that differ only in that are in the order of their characters. */
static int before(const struct listing *l, const struct entry *a, const struct entry *b)
{
    if (a->type != b->type)
        return a->type == VFS_DIR;
    int d = strcasecmp(l->names + a->name, l->names + b->name);
    return (d ? d : strcmp(l->names + a->name, l->names + b->name)) < 0;
}

/* Lets entry i sink in the heap of the first n, below the ones that belong after it. */
static void sink(struct listing *l, uint32_t i, uint32_t n)
{
    struct entry *e = l->entries, moving = e[i];
    for (uint32_t child; (child = 2 * i + 1) < n; i = child) {
        if (child + 1 < n && before(l, &e[child], &e[child + 1]))
            child++;
        if (!before(l, &moving, &e[child]))
            break;
        e[i] = e[child];
    }
    e[i] = moving;
}

/* A heapsort: quick for any order, without recursion and without memory of its own. */
static void listing_sort(struct listing *l)
{
    for (uint32_t i = l->count / 2; i-- > 0;)
        sink(l, i, l->count);
    for (uint32_t n = l->count; n-- > 1;) {
        struct entry last = l->entries[n];
        l->entries[n] = l->entries[0];
        l->entries[0] = last;
        sink(l, 0, n);
    }
}

/* Reads the folder at path into *l. After an error, *l is empty. */
static int listing_read(struct listing *l, const char *path)
{
    memset(l, 0, sizeof(*l));
    int r = tree_list(path, listing_add, l);
    if (r != 0)
        listing_free(l);
    else
        listing_sort(l);
    return r;
}

/* Do both have the same entries? Only the sizes can differ. */
static int same_entries(const struct listing *a, const struct listing *b)
{
    int same = a->count == b->count;
    for (uint32_t i = 0; same && i < a->count; i++)
        same = a->entries[i].type == b->entries[i].type &&
               strcmp(a->names + a->entries[i].name, b->names + b->entries[i].name) == 0;
    return same;
}

/* The item called name, or else the first with that name in other letter case, as in a path
 * that was typed for a file system where case does not matter, or fallback if there is none. */
static int find_item(const char *name, int fallback)
{
    int similar = -1;
    for (int i = 0; name && i < (int)shown.count; i++) {
        if (strcmp(name_at(i), name) == 0)
            return i;
        if (similar < 0 && strcasecmp(name_at(i), name) == 0)
            similar = i;
    }
    return similar >= 0 ? similar : fallback;
}

static void show_path(void)
{
    uint32_t len = folder.len, max = sizeof(path_buf) - 1;
    widget_set_text(&path_field, path_text(&folder) + (len > max ? len - max : 0));
}

/* Shows a listing of the folder and takes it over, with the entry called name chosen, or else
 * the one at item fallback. With same it is the same folder with the same entries, and what the
 * user does in the list goes on: a double click would get lost with new items. */
static void show_listing(struct listing *l, const char *name, int fallback, int same)
{
    static char chosen[VFS_NAME_MAX + 1];       /* name can be in the listing that goes */
    if (name)
        memcpy(chosen, name, strlen(name) + 1);
    listing_free(&shown);
    shown = *l;
    int item = find_item(name ? chosen : NULL, fallback);
    if (same && item == list.value)
        widget_repaint(&list);
    else
        widget_set_items(&list, NULL, (int)shown.count, item);
    widget_set_enabled(&up, mode == BROWSE && folder.len > 1);
    widget_set_enabled(&rename, mode == BROWSE && shown.count > 0);
    widget_set_enabled(&delete, mode == BROWSE && shown.count > 0);
    show_status();
}

static void let_go(struct held *h)
{
    if (h->file)
        file_put(h->file);
    h->file = NULL;
}

/* Holds what is at path. It is no harm if that fails: then nothing can be told about it. */
static struct held hold(const char *path)
{
    struct held h = { .moves = vfs_moves() };
    if (file_open(path, VFS_READ, &h.file) != 0)
        return h;
    h.changed = file_changes(h.file);
    if (file_is_at(h.file, path) != 1)          /* removed before its number was read */
        let_go(&h);
    return h;
}

/* Is the folder at path, which has no "..", still the one in h, and unchanged? Only after a
 * directory was renamed somewhere does this wait for the command that uses the file systems. */
static int is_unchanged(struct held *h, const char *path)
{
    uint32_t moves = vfs_moves();
    if (!h->file || file_changes(h->file) != h->changed)
        return 0;
    if (moves != h->moves && file_is_at(h->file, path) != 1)
        return 0;
    h->moves = moves;
    return 1;
}

/* Goes to the folder at p, with the entry called name chosen, or the first one. Takes p over.
 * After an error everything stays as it was. */
static int go_to(struct path *p, const char *name)
{
    struct listing l;
    uint32_t now = vfs_changes();
    struct held h = hold(path_text(p));
    int r = listing_read(&l, path_text(p));
    if (r != 0) {
        let_go(&h);
        path_free(p);
        return r;
    }
    let_go(&held);
    held = h;
    path_free(&folder);
    folder = *p;
    seen = now;
    old = 0;
    message = NULL;
    show_path();
    show_listing(&l, name, 0, 0);
    widget_set_value(&list, list.value);        /* scrolls it into view */
    widget_focus(&list);
    return 0;
}

/* Takes the last name off p, which is not "/", and copies it to name. */
static void path_up(struct path *p, char name[VFS_NAME_MAX + 1])
{
    const char *last = path_cut(p);
    memcpy(name, last, strlen(last) + 1);
    if (p->len == 0)
        path_append(p, "/", 1);                 /* there is room: something was cut off */
}

/* Reads the folder again, with the entry called name chosen or, if it is NULL or gone, the one
 * in the same place. If the folder itself is gone, it shows the nearest one above that is
 * there, and says so. */
static void refresh(const char *name)
{
    static char gone[VFS_NAME_MAX + 1];
    struct listing l;
    int climbed = 0, r;
    seen = vfs_changes();
    for (;;) {
        let_go(&held);
        held = hold(path_text(&folder));
        r = listing_read(&l, path_text(&folder));
        if (r != VFS_ERR_NOT_FOUND && r != VFS_ERR_NOT_DIR)
            break;
        if (folder.len == 1)
            break;                              /* no file system: there is always a "/" */
        if (!climbed)
            say_error(path_text(&folder), r);
        climbed = 1;
        path_up(&folder, gone);
    }
    if (climbed)
        show_path();
    /* After an error, what was read before is better than nothing, but not in another folder:
     * a name must never stand for something else than it did in the list. */
    if (r == 0 && about_list)
        message = NULL;
    old = r == VFS_ERR_NO_MEMORY;               /* a disk that failed can take seconds each time */
    if (r == 0 || climbed)
        show_listing(&l, climbed ? NULL : name, climbed ? 0 : list.value,
                     !climbed && same_entries(&l, &shown));
    if (r != 0) {
        let_go(&held);                          /* the list does not show what is in it */
        say_error(path_text(&folder), r);
        about_list = 1;
    }
}

/* Reads the folder again if it has changed since the last time, if its path leads to another one
 * now, or if there was no memory for it then. It must not do that for a change anywhere else: a
 * command can write all the time, and the desktop stands still while a large folder is read. */
static void follow_changes(void)
{
    uint32_t now = vfs_changes();
    if (!old && (now == seen || is_unchanged(&held, path_text(&folder))))
        seen = now;
    else
        refresh(shown.count ? name_at(list.value) : NULL);
}

/* Says what went wrong with name. The folder may have changed: that can be the reason. */
static void fail(const char *name, int error)
{
    say_error(name, error);
    follow_changes();
}

/* Makes p the path of the entry called name in the folder. */
static int path_of(struct path *p, const char *name)
{
    int r = path_copy(p, &folder);
    return r != 0 ? r : path_add(p, name);
}

/* ---------- going around ---------- */

/* Goes into the folder at p, or opens the file there in its app. Takes p over. name is what to
 * call it in a message. */
static void open_path(struct path *p, const char *name)
{
    struct vfs_stat st;
    int r = vfs_stat(path_text(p), &st);
    if (r == 0)
        path_normalize(p);                      /* one that was typed can have ".." in it */
    if (r == 0 && st.type == VFS_DIR) {
        r = go_to(p, NULL);
    } else {
        const struct app *app = r == 0 ? app_for_file(path_text(p)) : NULL;
        say_nothing();
        if (r == 0 && !app)
            say(name, "no app opens this kind of file yet");
        else if (r == 0 && !app_open_file(app, path_text(p)))
            r = VFS_ERR_NO_MEMORY;
        path_free(p);
    }
    if (r != 0)
        fail(name, r);
}

/* Enter or a double click in the list. */
static void entry_opened(struct widget *wd, void *user)
{
    static char name[VFS_NAME_MAX + 1];         /* the listing goes with a new folder */
    struct path p;
    (void)user;
    memcpy(name, name_at(wd->value), strlen(name_at(wd->value)) + 1);
    int r = path_of(&p, name);
    if (r == 0) {
        open_path(&p, name);
    } else {
        path_free(&p);
        fail(name, r);
    }
}

static void entry_chosen(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    say_nothing();
}

/* Goes to the folder above, with this one chosen in it. */
static void go_up(void)
{
    static char name[VFS_NAME_MAX + 1];
    struct path p;
    if (folder.len == 1)
        return;
    int r = path_copy(&p, &folder);
    if (r == 0) {
        path_up(&p, name);
        r = go_to(&p, name);
    }
    if (r != 0)
        fail(path_text(&folder), r);
}

static void up_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    go_up();
}

/* Enter in the path field. */
static void path_typed(struct widget *wd, void *user)
{
    struct path p;
    (void)user;
    path_init(&p);
    int r = path_append(&p, wd->buf, strlen(wd->buf));
    if (r == 0)
        open_path(&p, wd->buf);
    else
        fail(wd->buf, r);
}

/* ---------- questions ---------- */

/* What the question is about: the entry's name, which can leave the list while it is asked, and
 * for DELETE what there is to delete, and vfs_changes() before that was looked at. target_print is
 * tree_count's for a folder, and the size of a file. */
static char target[VFS_NAME_MAX + 1];
static uint32_t target_seen;
static enum vfs_type target_type;
static int target_counted;                      /* 0: no memory to count what is in it */
static uint32_t target_items, target_print;
/* The name field's text. */
static char name_buf[VFS_NAME_MAX + 1];

static void show_prompt(void)
{
    static char text[WIDGET_LINE_MAX + 1], tail[48];
    const char *start = "Delete \"";
    if (mode == NEW_FOLDER) {
        widget_set_text(&prompt, "New folder:");
        return;
    }
    if (mode == RENAME) {
        widget_set_text(&prompt, "Rename to:");
        return;
    }
    if (target_type == VFS_FILE) {
        ksnprintf(tail, sizeof(tail), "\"?");
    } else if (!target_counted) {
        ksnprintf(tail, sizeof(tail), "\" and everything in it?");
    } else if (target_items == 0) {
        start = "Delete the empty folder \"";
        ksnprintf(tail, sizeof(tail), "\"?");
    } else {
        ksnprintf(tail, sizeof(tail), "\" and the %u %s in it?", target_items,
                  target_items == 1 ? "item" : "items");
    }
    widget_compose(text, prompt.r.w, start, target, tail);
    widget_set_text(&prompt, text);
}

/* Puts every widget where it belongs in a window of this size. */
static void arrange(void)
{
    int right = window->content_w - PAD, bottom = window->content_h - PAD;
    int width = right - PAD, status_y = bottom - GFX_GLYPH_H;
    int second_x = PAD + BUTTON_W + GAP;
    int no_x = right - BUTTON_W, yes_x = no_x - GAP - BUTTON_W;

    widget_set_rect(&path_field, rect_make(second_x, PATH_Y, right - second_x, CONTROL_H));
    widget_set_rect(&list, rect_make(PAD, LIST_Y, width, status_y - GAP - LIST_Y));
    widget_set_rect(&status, rect_make(PAD, status_y, width, GFX_GLYPH_H));
    if (mode == DELETE) {
        /* The question is a whole line, in place of the path, with its answers below. */
        widget_set_rect(&prompt, rect_make(PAD, PATH_Y + TEXT_Y, width, GFX_GLYPH_H));
        yes_x = PAD;
        no_x = second_x;
    } else {
        int text_w = (int)strlen(prompt.text) * GFX_GLYPH_W, field_x = PAD + text_w + GAP;
        widget_set_rect(&prompt, rect_make(PAD, TOOLS_Y + TEXT_Y, text_w, GFX_GLYPH_H));
        widget_set_rect(&name_field, rect_make(field_x, TOOLS_Y, yes_x - GAP - field_x, CONTROL_H));
    }
    widget_set_rect(&yes, rect_make(yes_x, TOOLS_Y, BUTTON_W, CONTROL_H));
    widget_set_rect(&no, rect_make(no_x, TOOLS_Y, BUTTON_W, CONTROL_H));
    show_prompt();
    show_status();
}

/* Shows the widgets of a mode, and turns off the others while a question waits. */
static void set_mode(int new_mode)
{
    int browse = new_mode == BROWSE, delete_it = new_mode == DELETE;
    mode = new_mode;
    widget_set_visible(&up, !delete_it);
    widget_set_visible(&path_field, !delete_it);
    widget_set_visible(&new_folder, browse);
    widget_set_visible(&rename, browse);
    widget_set_visible(&delete, browse);
    widget_set_visible(&prompt, !browse);
    widget_set_visible(&name_field, !browse && !delete_it);
    widget_set_visible(&yes, !browse);
    widget_set_visible(&no, !browse);
    widget_set_visible(&warning, delete_it);

    widget_set_enabled(&up, browse && folder.len > 1);
    widget_set_enabled(&path_field, browse);
    widget_set_enabled(&rename, browse && shown.count > 0);
    widget_set_enabled(&delete, browse && shown.count > 0);
    widget_set_enabled(&list, browse);
    show_prompt();                              /* arrange measures it */
    arrange();
}

/* Back to the list, which has not followed any changes while the question waited. */
static void end_question(void)
{
    widget_panel_ask(&panel, NULL);
    set_mode(BROWSE);
    follow_changes();
    widget_focus(&list);
}

static void question_cancelled(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    message = NULL;
    end_question();
}

/* Only a name can be given: the button for it is off while there is none. */
static void name_changed(struct widget *wd, void *user)
{
    (void)user;
    widget_set_enabled(&yes, wd->buf[0] != '\0');
    say_nothing();
}

/* Asks for a name, with text to start from. */
static void ask_name(int new_mode, const char *text)
{
    message = NULL;
    widget_set_text(&yes, new_mode == RENAME ? "Rename" : "Create");
    widget_set_style(&yes, WIDGET_PRIMARY);
    set_mode(new_mode);
    widget_set_text(&name_field, text);
    widget_set_enabled(&yes, text[0] != '\0');
    widget_focus(&name_field);
}

static void new_folder_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    ask_name(NEW_FOLDER, "");
}

/* Remembers the chosen entry for a question. Returns 0 if there is none. */
static int take_target(void)
{
    if (shown.count == 0)
        return 0;
    memcpy(target, name_at(list.value), strlen(name_at(list.value)) + 1);
    return 1;
}

static void rename_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    if (take_target())
        ask_name(RENAME, target);
}

/* Finds out what there is to delete at p. Returns 0, 1 if another file system is mounted there,
 * or a VFS_ERR_ code. */
static int look_at_target(struct path *p)
{
    struct vfs_stat st;
    target_seen = vfs_changes();
    int r = vfs_stat(path_text(p), &st);
    if (r == 0)
        r = vfs_has_mount(path_text(p));
    if (r != 0)
        return r;
    target_type = st.type;
    target_items = 0;
    target_print = st.size;
    target_counted = 1;
    if (st.type == VFS_DIR) {
        r = tree_count(path_text(p), &target_items, &target_print);
        target_counted = r == 0;
        /* Without the memory to count it can still be deleted, which gives some back. */
        if (r == VFS_ERR_NO_MEMORY)
            r = 0;
    }
    return r;
}

/* Asks whether to delete the target, also when it was asked before. Returns 0 if it cannot be
 * deleted: then the status line says why. */
static int ask_about_target(void)
{
    struct path p;
    int r = path_of(&p, target);
    if (r == 0)
        r = look_at_target(&p);
    path_free(&p);
    if (r != 0) {
        if (r == 1)
            say(target, "another file system is mounted there");
        else
            say_error(target, r);
        return 0;
    }
    message = NULL;
    widget_set_text(&yes, "Delete");
    widget_set_style(&yes, WIDGET_NORMAL);      /* Enter must not delete by default */
    set_mode(DELETE);
    widget_set_enabled(&yes, 1);
    widget_panel_ask(&panel, &no);
    return 1;
}

static void ask_delete(void)
{
    if (take_target() && !ask_about_target())
        follow_changes();                       /* they can be the reason */
}

static void delete_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    ask_delete();
}

/* The path of the name that was typed. It must be a name, not a way to another folder. */
static int path_of_new_name(struct path *p)
{
    path_init(p);
    for (const char *s = name_buf; *s; s++)
        if (*s == '/')
            return VFS_ERR_NAME;
    return path_of(p, name_buf);
}

/* Gives the target the name that was typed, if nothing else has it. */
static int rename_target(void)
{
    struct path from, to;
    int r = path_of(&from, target);
    if (r == 0) {
        r = path_of_new_name(&to);
        if (r == 0)
            r = vfs_rename_onto(path_text(&from), path_text(&to), NULL);
        path_free(&to);
    }
    path_free(&from);
    return r;
}

static int make_folder(void)
{
    struct path p;
    int r = path_of_new_name(&p);
    if (r == 0)
        r = vfs_mkdir(path_text(&p));
    path_free(&p);
    return r;
}

/* Create or Rename. A name that cannot be used stays in the field, to be changed. */
static void name_given(void)
{
    static char name[VFS_NAME_MAX + 1];
    int renaming = mode == RENAME;
    int r = renaming ? rename_target() : make_folder();
    if (r == 0) {
        memcpy(name, name_buf, strlen(name_buf) + 1);
        message = NULL;
        set_mode(BROWSE);
        refresh(name);
        widget_set_value(&list, list.value);    /* it can be anywhere in the list */
        widget_focus(&list);
        return;
    }
    /* A name that was found is not there any more: the target, or the folder itself. */
    int gone = r == VFS_ERR_NOT_FOUND || r == VFS_ERR_NOT_DIR;
    say_error(gone && renaming ? target : name_buf, r);
    if (gone)
        end_question();
}

/* Is the target not what the question was about any more? A command that writes somewhere else all
 * the time does not count. */
static int target_changed(void)
{
    enum vfs_type type = target_type;
    uint32_t print = target_print;
    struct path p;
    if (vfs_changes() == target_seen)
        return 0;
    int counted = target_counted, r = path_of(&p, target);
    if (r == 0)
        r = look_at_target(&p);
    path_free(&p);
    return r != 0 || !counted || !target_counted || target_type != type || target_print != print;
}

/* Deletes the target, but only what the question was about: if that changed since then, it asks
 * again. */
static void delete_target(void)
{
    struct path p;
    if (target_changed()) {
        if (ask_about_target())
            say(target, "files have changed since, look again");
        else
            end_question();
        return;
    }
    message = NULL;
    int r = path_of(&p, target);
    if (r != 0) {
        say_error(target, r);
    } else {
        r = tree_remove(&p, target_type);
        if (r != 0)                             /* p names what did not go */
            say_error(path_text(&p), r);
    }
    path_free(&p);
    end_question();
}

static void question_answered(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    if (mode == DELETE)
        delete_target();
    else
        name_given();
}

/* ---------- the window ---------- */

/* A size to read at a glance, rounded down: "17 B", "1.5 KiB". */
static void size_text(char *out, size_t room, uint32_t size)
{
    static const char *const units[] = { "KiB", "MiB", "GiB" };
    uint32_t tenth = 0;
    int unit = -1;
    for (; size >= 1024; size /= 1024, unit++)
        tenth = size % 1024 * 10 / 1024;
    if (unit < 0)
        ksnprintf(out, room, "%u B", size);
    else
        ksnprintf(out, room, "%u.%u %s", size, tenth, units[unit]);
}

static void show_row(int item, struct widget_row *row, void *user)
{
    const struct entry *e = &shown.entries[item];
    (void)user;
    row->icon = e->type == VFS_DIR ? icon_folder : icon_file;
    row->text = name_at(item);
    if (e->type == VFS_FILE)
        size_text(row->detail, sizeof(row->detail), e->size);
}

static void files_key(struct window *w, int c)
{
    (void)w;
    if (mode != BROWSE) {
        if (c == ESC)
            question_cancelled(NULL, NULL);
        else
            widget_panel_key(&panel, c);
        return;
    }
    if (widget_panel_key(&panel, c))
        return;
    if (c == '\b') {
        go_up();
    } else if (c == KEY_DELETE) {
        ask_delete();
    } else if (c == ESC) {                      /* forgets what was typed as the path */
        show_path();
        say_nothing();
        widget_focus(&list);
    }
}

/* The shell and other apps change files too. A question keeps what it is about on the screen,
 * so the list waits for the answer. Nobody may need the folder for long then, and somebody can
 * remove it. */
static void files_every_second(struct window *w)
{
    if (w->visible && mode == BROWSE)
        follow_changes();
    else
        let_go(&held);
}

void files_let_go(void)
{
    let_go(&held);
}

static void files_resize(struct window *w)
{
    (void)w;
    arrange();
}

static void files_destroy(struct window *w)
{
    (void)w;
    window = NULL;
    widget_panel_init(&panel, NULL);            /* forget the window and the widgets */
    listing_free(&shown);
    let_go(&held);
    path_free(&folder);
}

static const struct window_class files_class = {
    .draw = widget_window_draw,
    .mouse = widget_window_mouse,
    .key = files_key,
    .every_second = files_every_second,
    .resize = files_resize,
    .destroy = files_destroy,
};

/* arrange puts them in their places. */
static void add_widgets(void)
{
    struct widget_panel *p = &panel;

    widget_button(p, &up, PAD, PATH_Y, BUTTON_W, "Up");
    widget_on_click(&up, up_clicked, NULL);
    path_buf[0] = '\0';
    widget_textfield(p, &path_field, 0, PATH_Y, BUTTON_W, path_buf, sizeof(path_buf) - 1);
    widget_on_submit(&path_field, path_typed, NULL);

    widget_button(p, &new_folder, PAD, TOOLS_Y, 0, "New folder");
    widget_on_click(&new_folder, new_folder_clicked, NULL);
    widget_button(p, &rename, new_folder.r.x + new_folder.r.w + GAP, TOOLS_Y, BUTTON_W, "Rename");
    widget_on_click(&rename, rename_clicked, NULL);
    widget_button(p, &delete, rename.r.x + BUTTON_W + GAP, TOOLS_Y, BUTTON_W, "Delete");
    widget_on_click(&delete, delete_clicked, NULL);

    widget_label(p, &prompt, 0, 0, 0, "");
    name_buf[0] = '\0';
    widget_textfield(p, &name_field, 0, TOOLS_Y, BUTTON_W, name_buf, VFS_NAME_MAX);
    widget_on_change(&name_field, name_changed, NULL);
    widget_button(p, &yes, 0, TOOLS_Y, BUTTON_W, "");
    widget_on_click(&yes, question_answered, NULL);
    widget_button(p, &no, 0, TOOLS_Y, BUTTON_W, "Cancel");
    widget_on_click(&no, question_cancelled, NULL);
    widget_label(p, &warning, PAD + 2 * (BUTTON_W + GAP) + GAP, TOOLS_Y + TEXT_Y, 0,
                 "This cannot be undone.");

    widget_list(p, &list, PAD, LIST_Y, BUTTON_W, 1, NULL, 0, 0);
    widget_on_row(&list, show_row, NULL);
    widget_on_change(&list, entry_chosen, NULL);
    widget_on_submit(&list, entry_opened, NULL);
    widget_label(p, &status, 0, 0, 0, "");
}

struct window *files_open(void)
{
    if (window) {
        if (mode == BROWSE)
            follow_changes();                   /* it did not while it was hidden */
        return window;
    }
    window = wm_create(&files_class, "Files", 252, 132, WIN_W, WIN_H, &panel);
    if (!window)
        return NULL;
    window->min_w = MIN_W;
    window->min_h = MIN_H;
    path_init(&folder);
    path_append(&folder, "/", 1);
    widget_panel_init(&panel, window);
    add_widgets();
    message = NULL;
    set_mode(BROWSE);
    show_path();
    refresh(NULL);
    widget_focus(&list);
    return window;
}

const struct app files_app = { .name = "Files", .icon = icon_folder, .open = files_open };
