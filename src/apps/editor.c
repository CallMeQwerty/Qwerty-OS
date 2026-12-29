#include "apps/editor.h"
#include "apps/text.h"
#include "apps/text_file.h"
#include "drivers/keyboard.h"
#include "fs/path.h"
#include "fs/vfs.h"
#include "gui/app.h"
#include "gui/gfx.h"
#include "gui/icons.h"
#include "gui/theme.h"
#include "gui/widget.h"
#include "gui/wm.h"
#include "lib/kstring.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* The layout, on the 4 px grid. The text and the name field grow with the window. */
#define PAD       12
#define GAP       8
#define CONTROL_H 24
#define TEXT_Y    4                             /* a label next to a 24 px control */
#define BUTTON_W  80
#define PATH_Y    12                            /* the file's path */
#define TOOLS_Y   44                            /* what to do with it */
#define VIEW_Y    76
#define WIN_W     692                           /* 80 columns */
#define WIN_H     440                           /* 20 lines */
#define MIN_W     440
#define MIN_H     168                           /* 3 lines */

#define ESC     0x1B
#define CTRL(c) ((c) - '@')

static struct window *window;
static struct widget_panel panel;

static struct widget path_label, save, save_as;
static struct widget view, status;
/* The question that takes the place of the buttons, or of the path as well. */
static struct widget prompt, name_field, yes, other, no;

/* What the window waits for: an edit, or the answer to a question. */
static enum {
    EDIT,
    NAME,                                       /* save it as what? */
    UNSAVED,                                    /* save the changes, before what comes next? */
    CHANGED,                                    /* overwrite the file, which has changed? */
    REPLACE,                                    /* replace the file that has the new name? */
} mode;

static struct text text;
static struct path file;                        /* where the text is from; empty: a new one */
static struct text_print print;                 /* what is in the file, as far as we know */
static uint32_t first_column;                   /* the first one in view */
static uint32_t caret_line, caret_column;       /* found by show_text: a long line takes a while */
static struct clip clip;                        /* what was copied: it outlives the window */

/* Where to save, while that is going on, and what was there when the question was asked. */
static struct path target;
static struct text_print asked;
/* What to do once the text is saved, or need not be. */
static enum { NOTHING, CLOSE, OPEN } then;
static struct path next;                        /* the file to open */

/* Whether the file is gone is known from the last look at it, because every key asks unsaved(). The
 * editor looks once a second, and before it lets go of the text. If a look fails, as on a disk with
 * an error, what was known still counts. */
static uint32_t looked;                         /* vfs_changes() at the last look of a second */
static int shown_unsaved;                       /* does the path say "(not saved)"? */
static int asked_found;                         /* what the look before the question has found */

/* Returns a text_file_state, or the error of a look that failed. */
static int look_for_file(void)
{
    return file.len > 0 ? text_file_gone(path_text(&file), &print) : TEXT_FILE_THERE;
}

/* Would the text be lost if it were gone now? Without its file, it is the only copy. */
static int unsaved(void)
{
    if (text_changed(&text))
        return file.len > 0 || text.len > 0;
    return file.len > 0 && print.gone != TEXT_FILE_THERE && text.len > 0;
}

/* The same, right before the editor lets go of the text. found is from the look for that. If it has
 * failed, nobody knows whether the text is the only copy, so it counts as one. */
static int could_be_lost(int found)
{
    return unsaved() || (found < 0 && text.len > 0);
}

/* ---------- lines of text ---------- */

/* The message in the status line: what it is about, and what there is to say. While there is
 * none (message is NULL), the line shows where the caret is. */
static char about[WIDGET_LINE_MAX + 1];
static const char *message;

/* The last name in a path. */
static const char *name_of(struct path *p)
{
    const char *name = path_text(p);
    for (const char *s = name; *s; s++)
        if (*s == '/')
            name = s + 1;
    return p->len ? name : "New file";
}

static void show_status(void)
{
    static char line[WIDGET_LINE_MAX + 1], tail[80];
    if (message) {
        ksnprintf(tail, sizeof(tail), ": %s", message);
        widget_compose(line, status.r.w, "", about, tail);
    } else {
        ksnprintf(line, sizeof(line), "Line %u, column %u", caret_line + 1, caret_column + 1);
    }
    widget_set_style(&status, message ? WIDGET_NORMAL : WIDGET_MUTED);
    widget_set_text(&status, line);
}

static void say(struct path *p, const char *what)
{
    widget_shorten(about, name_of(p), WIDGET_LINE_MAX);
    message = what;
    show_status();
}

static void show_path(void)
{
    static char line[WIDGET_LINE_MAX + 1];
    shown_unsaved = unsaved();
    widget_compose(line, path_label.r.w, "", file.len ? path_text(&file) : "New file",
                   shown_unsaved ? " (not saved)" : "");
    widget_set_text(&path_label, line);
}

/* ---------- the text ---------- */

/* Shows what was done to the text: every key and press that the view takes ends here. */
static void show_text(void)
{
    text_where(&text, text.caret, &caret_line, &caret_column);
    widget_set_lines(&view, (int)text.lines);
    widget_show_line(&view, (int)caret_line);
    uint32_t columns = (uint32_t)widget_view_area(&view).w / GFX_GLYPH_W;
    if (caret_column < first_column)
        first_column = caret_column;
    else if (caret_column >= first_column + columns)
        first_column = caret_column - columns + 1;
    widget_repaint(&view);
    show_path();
    show_status();
}

/* Stands for a byte that the font has no character for: a small box. */
static void draw_unknown(int x, int y, uint32_t color)
{
    gfx_fill(x + 1, y + 4, 5, 1, color);
    gfx_fill(x + 1, y + 11, 5, 1, color);
    gfx_fill(x + 1, y + 5, 1, 6, color);
    gfx_fill(x + 5, y + 5, 1, 6, color);
}

/* The line that starts at at, with its first column in view at (x, y). A cell after its end
 * stands for the line end, so that a selected one shows. */
static void draw_line(uint32_t at, int x, int y, uint32_t columns, int enabled, int focused)
{
    const struct theme *t = theme_current();
    uint32_t end = text_line_end(&text, at), from = text_from(&text), to = text_to(&text);
    for (uint32_t column = 0; at <= end && column < first_column + columns; at++) {
        char c = at < end ? text.bytes[at] : ' ';
        uint32_t width = text_width(c, column);
        int left = x + ((int)column - (int)first_column) * GFX_GLYPH_W;
        uint32_t fg = enabled ? t->surface_text : t->text_disabled;
        column += width;
        if (column <= first_column)
            continue;
        if (at >= from && at < to) {
            gfx_fill(left, y, (int)width * GFX_GLYPH_W, GFX_GLYPH_H,
                     enabled ? t->surface_accent : t->text_disabled);
            fg = t->field;
        }
        if (c >= ' ' && c <= '~')
            gfx_char(left, y, (unsigned char)c, fg, 0, 0);
        else if (c != '\t')
            draw_unknown(left, y, fg);
        /* In the last pixel column before the character, which the font leaves empty. */
        if (focused && at == text.caret)
            gfx_fill(left - 1, y, 1, GFX_GLYPH_H, t->surface_text);
    }
}

static void view_draw(struct widget *wd, struct rect area, int focused)
{
    for (int i = 0; i < wd->rows && wd->scroll + i < (int)text.lines; i++)
        draw_line(text_line_start(&text, (uint32_t)(wd->scroll + i)), area.x,
                  area.y + i * GFX_GLYPH_H, (uint32_t)area.w / GFX_GLYPH_W, wd->enabled, focused);
}

/* A press puts the caret at the character nearest to the pointer, and a drag selects. Past an
 * edge, each move goes on by as many lines or columns as the pointer is away. */
static void view_mouse(struct widget *wd, struct rect area, const struct wm_mouse_event *e)
{
    int y = e->y - area.y, x = e->x - area.x + GFX_GLYPH_W / 2;
    int row = wd->scroll + (y < 0 ? (y + 1) / GFX_GLYPH_H - 1 : y / GFX_GLYPH_H);
    int column = (int)first_column + (x < 0 ? (x + 1) / GFX_GLYPH_W - 1 : x / GFX_GLYPH_W);
    uint32_t at = text_at(&text, row > 0 ? (uint32_t)row : 0, column > 0 ? (uint32_t)column : 0);
    text_put_caret(&text, at, e->action == WM_MOUSE_MOVE);
    message = NULL;
    show_text();
}

static int view_key(struct widget *wd, int c)
{
    int select = (c & KEY_SHIFT) != 0, ctrl = (c & KEY_CTRL) != 0, r = 0;
    switch (KEY_PLAIN(c)) {
    case KEY_LEFT:
        text_move(&text, TEXT_LEFT, 1, select);
        break;
    case KEY_RIGHT:
        text_move(&text, TEXT_RIGHT, 1, select);
        break;
    case KEY_UP:
        text_move(&text, TEXT_UP, 1, select);
        break;
    case KEY_DOWN:
        text_move(&text, TEXT_DOWN, 1, select);
        break;
    case KEY_HOME:
        text_move(&text, ctrl ? TEXT_START : TEXT_LINE_START, 1, select);
        break;
    case KEY_END:
        text_move(&text, ctrl ? TEXT_END : TEXT_LINE_END, 1, select);
        break;
    case KEY_PAGE_UP:                           /* the caret stays in the same row of the view */
        widget_scroll_to(wd, wd->scroll - wd->rows);
        text_move(&text, TEXT_UP, (uint32_t)wd->rows, select);
        break;
    case KEY_PAGE_DOWN:
        widget_scroll_to(wd, wd->scroll + wd->rows);
        text_move(&text, TEXT_DOWN, (uint32_t)wd->rows, select);
        break;
    case '\b':
        text_erase(&text, 0);
        break;
    case KEY_DELETE:
        text_erase(&text, 1);
        break;
    case '\n':
        r = text_enter(&text);
        break;
    case CTRL('A'):
        text_select_all(&text);
        break;
    case CTRL('C'):
        r = text_copy(&text, &clip);
        break;
    case CTRL('X'):
        r = text_cut(&text, &clip);
        break;
    case CTRL('V'):
        r = text_paste(&text, &clip);
        break;
    case CTRL('Z'):
        r = text_undo(&text);
        break;
    case CTRL('Y'):
        r = text_redo(&text);
        break;
    default:
        if (c != '\t' && (c < ' ' || c > '~'))
            return 0;
        r = text_type(&text, (char)c);
    }
    message = NULL;
    show_text();
    if (r != 0)
        say(&file, text_error_text(r));
    return 1;
}

static const struct widget_view_class view_class = {
    .draw = view_draw,
    .mouse = view_mouse,
    .key = view_key,
};

/* ---------- questions ---------- */

/* The name field's text: a path, or a name in the folder of the file. */
static char name_buf[1024];

static void show_prompt(void)
{
    static char line[WIDGET_LINE_MAX + 1];
    const char *before = "\"", *after = "", *name = name_of(&target);
    switch (mode) {
    case EDIT:
    case NAME:
        widget_set_text(&prompt, "Save as:");
        return;
    case UNSAVED:
        name = file.len ? name_of(&file) : "";
        if (asked_found == TEXT_FILE_GONE) {
            after = "\" is no longer there. Save it again?";
        } else if (asked_found == TEXT_FILE_OTHER) {
            after = "\" is another file now. Save this text?";
        } else if (asked_found < 0) {
            after = "\" cannot be read. Save this text?";
        } else {
            before = file.len ? "Save the changes to \"" : "Save the new file?";
            after = file.len ? "\"?" : "";
        }
        break;
    case CHANGED:
        after = "\" has changed on the disk. Overwrite it?";
        break;
    case REPLACE:
        after = "\" exists already. Replace it?";
        break;
    }
    widget_compose(line, prompt.r.w, before, name, after);
    widget_set_text(&prompt, line);
}

/* Puts every widget where it belongs in a window of this size. */
static void arrange(void)
{
    int right = window->content_w - PAD, bottom = window->content_h - PAD;
    int width = right - PAD, status_y = bottom - GFX_GLYPH_H;
    int other_w = (int)strlen(other.text) * GFX_GLYPH_W + 2 * PAD;
    int other_x = PAD + BUTTON_W + GAP + GAP + GAP, no_x = right - BUTTON_W;
    int yes_x = no_x - GAP - BUTTON_W, yes_w = BUTTON_W;

    if (other_w < BUTTON_W)
        other_w = BUTTON_W;
    widget_set_rect(&path_label, rect_make(PAD, PATH_Y + TEXT_Y, width, GFX_GLYPH_H));
    widget_set_rect(&view, rect_make(PAD, VIEW_Y, width, status_y - GAP - VIEW_Y));
    widget_set_rect(&status, rect_make(PAD, status_y, width, GFX_GLYPH_H));
    if (mode == NAME) {
        int text_w = (int)strlen("Save as:") * GFX_GLYPH_W, field_x = PAD + text_w + GAP;
        widget_set_rect(&prompt, rect_make(PAD, TOOLS_Y + TEXT_Y, text_w, GFX_GLYPH_H));
        widget_set_rect(&name_field, rect_make(field_x, TOOLS_Y, yes_x - GAP - field_x, CONTROL_H));
    } else {
        /* The question is a whole line, in place of the path, with its answers below. */
        widget_set_rect(&prompt, rect_make(PAD, PATH_Y + TEXT_Y, width, GFX_GLYPH_H));
        yes_x = PAD;
        yes_w = BUTTON_W + 2 * GAP;             /* "Overwrite" needs more than the others */
        no_x = other_x + (other.visible ? other_w + GAP : 0);
    }
    widget_set_rect(&yes, rect_make(yes_x, TOOLS_Y, yes_w, CONTROL_H));
    widget_set_rect(&other, rect_make(other_x, TOOLS_Y, other_w, CONTROL_H));
    widget_set_rect(&no, rect_make(no_x, TOOLS_Y, BUTTON_W, CONTROL_H));
    show_prompt();
    show_text();
}

/* Shows the widgets of a mode, and turns off the others while a question waits. */
static void set_mode(int new_mode)
{
    static const struct {
        const char *yes, *other;
    } answers[] = {
        [EDIT] = { "", "" },
        [NAME] = { "Save", "" },
        [UNSAVED] = { "Save", "Don't save" },
        [CHANGED] = { "Overwrite", "Save as" },
        [REPLACE] = { "Replace", "" },
    };
    mode = new_mode;
    widget_set_text(&yes, answers[mode].yes);
    widget_set_text(&other, answers[mode].other);
    widget_set_style(&yes, mode == NAME ? WIDGET_PRIMARY : WIDGET_NORMAL);
    widget_set_enabled(&yes, 1);
    widget_set_visible(&path_label, mode == EDIT || mode == NAME);
    widget_set_visible(&save, mode == EDIT);
    widget_set_visible(&save_as, mode == EDIT);
    widget_set_visible(&prompt, mode != EDIT);
    widget_set_visible(&name_field, mode == NAME);
    widget_set_visible(&yes, mode != EDIT);
    widget_set_visible(&other, answers[mode].other[0] != '\0');
    widget_set_visible(&no, mode != EDIT);
    widget_set_enabled(&view, mode == EDIT);
    arrange();
}

/* Asks one of the questions that can cost something: only Cancel is safe. */
static void ask(int question)
{
    message = NULL;
    set_mode(question);
    widget_panel_ask(&panel, &no);
}

/* Asks about the text before the editor lets go of it, and says what is wrong with the file. */
static void ask_unsaved(int found)
{
    asked_found = found;
    ask(UNSAVED);
}

/* Back to the text. */
static void end_question(void)
{
    widget_panel_ask(&panel, NULL);
    set_mode(EDIT);
    widget_focus(&view);
}

/* A name that ends in a slash is a folder's. */
static void name_changed(struct widget *wd, void *user)
{
    uint32_t len = strlen(wd->buf);
    (void)user;
    widget_set_enabled(&yes, len > 0 && wd->buf[len - 1] != '/');
    message = NULL;
    show_status();
}

/* Asks for a name, with the one that was typed last, or with that of the file. */
static void ask_name(int keep)
{
    message = NULL;
    widget_panel_ask(&panel, NULL);
    set_mode(NAME);
    if (!keep && file.len == 0)
        widget_set_text(&name_field, "/");
    else if (!keep)
        widget_set_text(&name_field,
                        file.len < sizeof(name_buf) ? path_text(&file) : name_of(&file));
    name_changed(&name_field, NULL);
    widget_focus(&name_field);
}

/* ---------- opening and saving ---------- */

/* Opens the file at next in place of the text. If that does not work, the text stays. */
static void open_next(void)
{
    int r = text_load(&text, path_text(&next), &print);
    then = NOTHING;
    if (r == 0) {
        path_free(&file);
        file = next;
        path_init(&next);
        first_column = 0;
    }
    message = NULL;
    end_question();
    if (r != 0) {
        say(&next, text_error_text(r));
        path_free(&next);
    }
}

/* Does what waited until the text is saved or need not be. The window can be gone after it. */
static void go_on(void)
{
    if (then == CLOSE)
        wm_destroy(window);
    else if (then == OPEN)
        open_next();
}

/* What tried to save has failed. Without memory it tries again if the history can give some back.
 * A name that cannot be used stays in the field, to be changed. */
static void save_failed(int error, void (*again)(void))
{
    if (error == VFS_ERR_NO_MEMORY && text_forget(&text)) {
        again();
        return;
    }
    if (error == VFS_ERR_NOT_FOUND || error == VFS_ERR_NOT_DIR)
        path_cut(&target);                      /* it is the folder that is wrong */
    if (mode == REPLACE) {
        ask_name(1);
    } else if (mode != NAME) {
        then = NOTHING;
        end_question();
    }
    say(&target, text_error_text(error));
}

static void write_target(void)
{
    int r = text_save(&text, path_text(&target), &print);
    if (r != 0) {
        save_failed(r, write_target);
        return;
    }
    path_normalize(&target);                    /* it leads somewhere now */
    path_free(&file);
    file = target;
    path_init(&target);
    text_mark_saved(&text);
    end_question();
    say(&file, "saved");
    go_on();
}

/* Saves to the target, but asks before it writes over anything that this window has not shown:
 * a file of another name, or the text's own if somebody else has changed it. */
static void save_to_target(void)
{
    const char *path = path_text(&target);
    int own = file.len > 0 && vfs_same(path, path_text(&file)) == 1, r;
    if (own) {
        r = text_file_differs(path, &print);
    } else {
        struct vfs_stat st;
        r = vfs_stat(path, &st);
        if (r == 0)
            r = 1;
    }
    if (r == 1) {
        r = text_print_file(path, &asked);
        if (r == 0) {
            ask(own ? CHANGED : REPLACE);
            return;
        }
    }
    if (r == 0 || r == VFS_ERR_NOT_FOUND)
        write_target();
    else
        save_failed(r, save_to_target);
}

/* Overwrite and Replace: only what the question was about. */
static void overwrite_target(void)
{
    const char *path = path_text(&target);
    int r = text_file_differs(path, &asked);
    if (r == 1) {
        r = text_print_file(path, &asked);
        if (r == 0) {
            ask(mode);
            say(&target, "it has changed again since");
            return;
        }
    }
    if (r == 0 || r == VFS_ERR_NOT_FOUND)
        write_target();
    else
        save_failed(r, overwrite_target);
}

/* Save, wherever it was chosen: a new text needs a name first. */
static void save_text(void)
{
    if (file.len == 0) {
        ask_name(0);
        return;
    }
    path_free(&target);
    int r = path_append(&target, path_text(&file), file.len);
    if (r == 0)
        save_to_target();
    else
        save_failed(r, save_text);
}

/* Save in the question for a name. */
static void name_given(void)
{
    int r = 0;
    path_free(&target);
    if (name_buf[0] != '/' && file.len > 0) {   /* a name in the same folder */
        r = path_append(&target, path_text(&file), file.len);
        if (r == 0)
            path_cut(&target);
    }
    if (r == 0)
        r = name_buf[0] == '/' ? path_append(&target, name_buf, strlen(name_buf))
                               : path_add(&target, name_buf);
    if (r == 0)
        save_to_target();
    else
        save_failed(r, name_given);
}

/* ---------- the window ---------- */

static void save_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    save_text();
}

static void save_as_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    ask_name(0);
}

static void yes_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    if (mode == NAME)
        name_given();
    else if (mode == UNSAVED)
        save_text();
    else
        overwrite_target();
}

/* Don't save, or Save as for a file that has changed. If something happened to the file since the
 * question, it is about the whole text now and not only about the changes, so it is asked again. */
static void other_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    if (mode != UNSAVED) {
        ask_name(0);
        return;
    }
    int found = look_for_file();
    if (found != TEXT_FILE_THERE && asked_found == TEXT_FILE_THERE)
        ask_unsaved(found);
    else
        go_on();
}

static void cancelled(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    if (mode == REPLACE) {
        ask_name(1);                            /* for another name */
        return;
    }
    then = NOTHING;
    message = NULL;
    end_question();
}

static void editor_key(struct window *w, int c)
{
    (void)w;
    if (mode != EDIT && c == ESC)
        cancelled(NULL, NULL);
    else if (mode == EDIT && c == CTRL('S') && !keyboard_repeated())
        save_text();
    else
        widget_panel_key(&panel, c);
}

static void editor_resize(struct window *w)
{
    (void)w;
    arrange();
}

/* The path says so when the file goes away or comes back. After an error this looks again only
 * after the next change: each try on a disk that has failed can take seconds. */
static void editor_every_second(struct window *w)
{
    uint32_t now = vfs_changes();
    (void)w;
    if (now != looked) {
        looked = now;
        look_for_file();
    }
    if (unsaved() != shown_unsaved)
        show_path();
}

static void editor_close(struct window *w)
{
    int found = look_for_file();
    if (could_be_lost(found)) {
        then = CLOSE;
        ask_unsaved(found);
    } else {
        wm_destroy(w);
    }
}

static const char *editor_unsaved(struct window *w)
{
    (void)w;
    return could_be_lost(look_for_file()) ? name_of(&file) : NULL;
}

static void editor_destroy(struct window *w)
{
    (void)w;
    window = NULL;
    widget_panel_init(&panel, NULL);            /* forget the window and the widgets */
    text_free(&text);
    path_free(&file);
    path_free(&target);
    path_free(&next);
}

static const struct window_class editor_class = {
    .draw = widget_window_draw,
    .mouse = widget_window_mouse,
    .key = editor_key,
    .every_second = editor_every_second,
    .close = editor_close,
    .unsaved = editor_unsaved,
    .resize = editor_resize,
    .destroy = editor_destroy,
};

/* arrange puts them in their places. */
static void add_widgets(void)
{
    struct widget_panel *p = &panel;

    widget_label(p, &path_label, 0, 0, 0, "");
    widget_button(p, &save, PAD, TOOLS_Y, BUTTON_W, "Save");
    widget_on_click(&save, save_clicked, NULL);
    widget_button(p, &save_as, PAD + BUTTON_W + GAP, TOOLS_Y, BUTTON_W, "Save as");
    widget_on_click(&save_as, save_as_clicked, NULL);

    widget_label(p, &prompt, 0, 0, 0, "");
    name_buf[0] = '\0';
    widget_textfield(p, &name_field, 0, TOOLS_Y, BUTTON_W, name_buf, sizeof(name_buf) - 1);
    widget_on_change(&name_field, name_changed, NULL);
    widget_button(p, &yes, 0, TOOLS_Y, BUTTON_W, "");
    widget_on_click(&yes, yes_clicked, NULL);
    widget_button(p, &other, 0, TOOLS_Y, BUTTON_W, "");
    widget_on_click(&other, other_clicked, NULL);
    widget_button(p, &no, 0, TOOLS_Y, BUTTON_W, "Cancel");
    widget_on_click(&no, cancelled, NULL);

    widget_view(p, &view, PAD, VIEW_Y, BUTTON_W, BUTTON_W, &view_class);
    widget_label(p, &status, 0, 0, 0, "");
}

struct window *editor_open(void)
{
    if (window)
        return window;
    window = wm_create(&editor_class, "Text Editor", 280, 84, WIN_W, WIN_H, &panel);
    if (!window)
        return NULL;
    window->min_w = MIN_W;
    window->min_h = MIN_H;
    text_init(&text);
    path_init(&file);
    path_init(&target);
    path_init(&next);
    first_column = 0;
    then = NOTHING;
    message = NULL;
    widget_panel_init(&panel, window);
    add_widgets();
    end_question();
    return window;
}

/* The file that is shown already stays as it is, unless somebody else has changed it and nothing
 * here would be lost. */
static struct window *editor_open_file(const char *path)
{
    if (!editor_open())
        return NULL;
    int found = look_for_file();
    /* The names are enough if the disk has failed. */
    int same = file.len > 0 && (strcmp(path, path_text(&file)) == 0 ||
                                vfs_same(path, path_text(&file)) == 1);
    if (same) {
        if (mode == UNSAVED)
            cancelled(NULL, NULL);              /* it need not go for another one now */
        if (mode != EDIT || unsaved() || text_file_differs(path, &print) == 0)
            return window;
    }
    path_free(&next);
    int r = path_append(&next, path, strlen(path));
    if (r != 0) {
        say(&file, text_error_text(r));
    } else if (same ? unsaved() : could_be_lost(found)) {
        then = OPEN;
        ask_unsaved(found);
    } else {
        open_next();
    }
    return window;
}

/* Files that are text by their name; text_load looks at what is in them. */
static const char *const text_files[] = { "txt", "md", "log", "csv", "ini", "cfg",
                                          "c",   "h",  "asm", "",    NULL };

const struct app editor_app = { .name = "Text Editor",
                                .icon = icon_editor,
                                .open = editor_open,
                                .extensions = text_files,
                                .open_file = editor_open_file };
