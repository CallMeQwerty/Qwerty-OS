#include "apps/text.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

#define NO_GOAL UINT32_MAX                      /* Up and Down take the caret's own column */

/* What was typed or deleted last, one character after another, while the caret has not moved
 * otherwise. The next one belongs to the same step. */
enum run {
    NO_RUN,
    TYPED,
    DELETED_BACK,                               /* with Backspace */
    DELETED_ON,                                 /* with Delete */
};

/* A step of the history: at a place, some bytes gave way to others. It holds both, so that undoing
 * and redoing need no memory. */
struct text_edit {
    struct text_edit *older, *newer;
    uint32_t at;
    uint32_t removed, inserted;                 /* how many bytes */
    uint32_t room;
    uint32_t caret, anchor;                     /* before the edit */
    uint32_t version;                           /* of the text on the other side of it */
    char bytes[];                               /* what was removed, then what was inserted */
};

const char *text_error_text(int error)
{
    if (error == TEXT_ERR_TOO_LARGE)
        return "larger than 1 MiB, the most the editor takes";
    if (error == TEXT_ERR_NOT_TEXT)
        return "not a text file";
    if (error == TEXT_ERR_NOT_WRITTEN)
        return "it could not be written";
    if (error == TEXT_ERR_NO_UNDO)
        return "nothing to undo";
    if (error == TEXT_ERR_NO_REDO)
        return "nothing to redo";
    return vfs_error_text(error);
}

static uint32_t count_lf(const char *s, uint32_t len)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < len; i++)
        n += s[i] == '\n';
    return n;
}

void text_init(struct text *t)
{
    memset(t, 0, sizeof(*t));
    t->lines = 1;
    t->goal = NO_GOAL;
}

/* What a step with this much room takes. sizeof can count padding at the end, which would hide a
 * write past the bytes from the sanitizer of the host test. */
static uint32_t edit_size(uint32_t room)
{
    return (uint32_t)offsetof(struct text_edit, bytes) + room;
}

/* The step that can be done again next, or NULL. */
static struct text_edit *first_undone(const struct text *t)
{
    return t->done ? t->done->newer : t->oldest;
}

/* Drops the steps that were undone. */
static void forget_undone(struct text *t)
{
    struct text_edit *e = first_undone(t);
    if (t->done)
        t->done->newer = NULL;
    else
        t->oldest = NULL;
    while (e) {
        struct text_edit *newer = e->newer;
        t->history -= edit_size(e->room);
        kfree(e);
        e = newer;
    }
}

int text_forget(struct text *t)
{
    int any = t->oldest != NULL;
    t->done = NULL;
    forget_undone(t);
    t->run = NO_RUN;
    return any;
}

void text_free(struct text *t)
{
    text_forget(t);
    kfree(t->bytes);
    text_init(t);
}

void text_take(struct text *t, char *bytes, uint32_t len, uint32_t room)
{
    text_free(t);
    t->bytes = bytes;
    t->len = len;
    t->room = room;
    t->lines = 1 + count_lf(bytes, len);
    uint32_t end = text_line_end(t, 0);
    t->crlf = end < len && bytes[end] == '\r';
}

/* ---------- places ---------- */

/* Goes back from the line that is remembered to the one before it. */
static void line_back(struct text *t)
{
    t->line_at--;                               /* the LF between the two */
    while (t->line_at > 0 && t->bytes[t->line_at - 1] != '\n')
        t->line_at--;
    t->line--;
}

/* Goes on from it to the last line that starts at end or before, but not past the line last. */
static void lines_on(struct text *t, uint32_t end, uint32_t last)
{
    for (uint32_t i = t->line_at; i < end && t->line < last; i++) {
        if (t->bytes[i] == '\n') {
            t->line++;
            t->line_at = i + 1;
        }
    }
}

/* Remembers the line that the place at is in. */
static void find_line_at(struct text *t, uint32_t at)
{
    while (t->line_at > at)
        line_back(t);
    lines_on(t, at, UINT32_MAX);
}

uint32_t text_line_start(struct text *t, uint32_t line)
{
    while (t->line > line)
        line_back(t);
    lines_on(t, t->len, line);
    return t->line_at;
}

uint32_t text_line_end(const struct text *t, uint32_t start)
{
    uint32_t at = start;
    while (at < t->len && t->bytes[at] != '\n')
        at++;
    return at < t->len && at > start && t->bytes[at - 1] == '\r' ? at - 1 : at;
}

void text_where(struct text *t, uint32_t at, uint32_t *line, uint32_t *column)
{
    find_line_at(t, at);
    *line = t->line;
    *column = 0;
    for (uint32_t i = t->line_at; i < at; i++)
        *column += text_width(t->bytes[i], *column);
}

uint32_t text_at(struct text *t, uint32_t line, uint32_t column)
{
    uint32_t at = text_line_start(t, line), end = text_line_end(t, at), x = 0;
    for (; at < end; at++) {
        uint32_t w = text_width(t->bytes[at], x);
        if (column < x + w)                     /* on this one: which of its sides is nearer? */
            return (column - x) * 2 < w ? at : at + 1;
        x += w;
    }
    return end;
}

/* at, or the place before the CR LF that at is in the middle of. */
static uint32_t outside_crlf(const struct text *t, uint32_t at)
{
    int inside = at > 0 && at < t->len && t->bytes[at - 1] == '\r' && t->bytes[at] == '\n';
    return inside ? at - 1 : at;
}

static uint32_t before(const struct text *t, uint32_t at)
{
    return at > 0 ? outside_crlf(t, at - 1) : 0;
}

static uint32_t after(const struct text *t, uint32_t at)
{
    if (at == t->len)
        return at;
    return outside_crlf(t, at + 1) == at ? at + 2 : at + 1;
}

/* ---------- the caret and the selection ---------- */

uint32_t text_from(const struct text *t)
{
    return t->caret < t->anchor ? t->caret : t->anchor;
}

uint32_t text_to(const struct text *t)
{
    return t->caret > t->anchor ? t->caret : t->anchor;
}

void text_put_caret(struct text *t, uint32_t at, int select)
{
    t->caret = at;
    if (!select)
        t->anchor = at;
    t->goal = NO_GOAL;
    t->run = NO_RUN;
}

/* Up, or down, by count lines. */
static void move_lines(struct text *t, uint32_t count, int down, int select)
{
    uint32_t line, column, last = t->lines - 1;
    text_where(t, t->caret, &line, &column);
    uint32_t goal = t->goal == NO_GOAL ? column : t->goal;
    if (down)
        line = count < last - line ? line + count : last;
    else
        line = count < line ? line - count : 0;
    text_put_caret(t, text_at(t, line, goal), select);
    t->goal = goal;                             /* shorter lines on the way do not change it */
}

void text_move(struct text *t, enum text_step step, uint32_t count, int select)
{
    int let_go = !select && t->caret != t->anchor;
    uint32_t at = t->caret;
    switch (step) {
    case TEXT_LEFT:
        at = let_go ? text_from(t) : before(t, at);
        break;
    case TEXT_RIGHT:
        at = let_go ? text_to(t) : after(t, at);
        break;
    case TEXT_UP:
    case TEXT_DOWN:
        move_lines(t, count, step == TEXT_DOWN, select);
        return;
    case TEXT_LINE_START:
        find_line_at(t, at);
        at = t->line_at;
        break;
    case TEXT_LINE_END:
        find_line_at(t, at);
        at = text_line_end(t, t->line_at);
        break;
    case TEXT_START:
        at = 0;
        break;
    case TEXT_END:
        at = t->len;
        break;
    }
    text_put_caret(t, at, select);
}

void text_select_all(struct text *t)
{
    text_put_caret(t, t->len, 0);
    t->anchor = 0;
}

/* ---------- the history ---------- */

/* Drops the oldest steps until there is room for more bytes, at most TEXT_HISTORY_MAX. Nothing is
 * undone, and the newest step stays if it leaves enough room. */
static void make_room(struct text *t, uint32_t more)
{
    while (t->history > TEXT_HISTORY_MAX - more) {
        struct text_edit *e = t->oldest;
        t->oldest = e->newer;
        if (t->oldest)
            t->oldest->older = NULL;
        else
            t->done = NULL;
        t->history -= edit_size(e->room);
        kfree(e);
    }
}

/* Makes room for more bytes in the newest step. Returns it, or NULL if it cannot grow. */
static struct text_edit *grow_newest(struct text *t, uint32_t more)
{
    struct text_edit *e = t->done;
    uint32_t need = e->removed + e->inserted + more;
    if (need <= e->room)
        return e;
    uint32_t room = need + need / 4 + 32;
    if (edit_size(room) > TEXT_HISTORY_MAX)
        return NULL;
    make_room(t, room - e->room);
    e = krealloc(e, edit_size(room));
    if (!e)
        return NULL;
    t->history += room - e->room;
    e->room = room;
    t->done = e;
    if (e->older)
        e->older->newer = e;
    else
        t->oldest = e;
    return e;
}

/* Adds an edit to the newest step if it goes on with it. Returns 0 if not. */
static int extend(struct text *t, uint32_t from, uint32_t to, const char *bytes, uint32_t len,
                  enum run run)
{
    struct text_edit *e = t->done;
    uint32_t more = to - from + len;            /* one of the two is 0 */
    if (run == NO_RUN || t->run != (int)run)
        return 0;
    /* The caret is somewhere else if a CR and an LF met. */
    if (run == DELETED_BACK ? to != e->at : from != e->at + e->inserted)
        return 0;
    e = grow_newest(t, more);
    if (!e)
        return 0;
    if (run == TYPED) {
        memcpy(e->bytes + e->removed + e->inserted, bytes, len);
        e->inserted += len;
    } else if (run == DELETED_ON) {
        memcpy(e->bytes + e->removed, t->bytes + from, more);
        e->removed += more;
    } else {
        memmove(e->bytes + more, e->bytes, e->removed);
        memcpy(e->bytes, t->bytes + from, more);
        e->removed += more;
        e->at = from;
    }
    return 1;
}

/* Puts an edit into the history, right before it happens. If that does not work, the history is
 * empty after it. */
static void remember(struct text *t, uint32_t from, uint32_t to, const char *bytes, uint32_t len,
                     enum run run)
{
    uint32_t removed = to - from, room = removed + len;
    struct text_edit *e = NULL;
    if (extend(t, from, to, bytes, len, run))
        return;
    forget_undone(t);
    if (edit_size(room) <= TEXT_HISTORY_MAX) {
        make_room(t, edit_size(room));
        e = kmalloc(edit_size(room));
    }
    if (!e) {
        text_forget(t);
        return;
    }
    e->older = t->done;
    e->newer = NULL;
    e->at = from;
    e->removed = removed;
    e->inserted = len;
    e->room = room;
    e->caret = t->caret;
    e->anchor = t->anchor;
    e->version = t->version;
    memcpy(e->bytes, t->bytes + from, removed);
    memcpy(e->bytes + removed, bytes, len);
    if (t->done)
        t->done->newer = e;
    else
        t->oldest = e;
    t->done = e;
    t->history += edit_size(room);
}

/* ---------- edits ---------- */

/* Puts len bytes, which fit, in the place of those from from to to. */
static void change(struct text *t, uint32_t from, uint32_t to, const char *bytes, uint32_t len)
{
    find_line_at(t, from);                      /* a line that starts before the edit stays */
    t->lines -= count_lf(t->bytes + from, to - from);
    t->lines += count_lf(bytes, len);
    memmove(t->bytes + from + len, t->bytes + to, t->len - to);
    memcpy(t->bytes + from, bytes, len);
    t->len = t->len - (to - from) + len;
}

/* Every edit but undo and redo: all that can fail comes first. Less text than before always
 * fits. */
static int replace(struct text *t, uint32_t from, uint32_t to, const char *bytes, uint32_t len,
                   enum run run)
{
    uint32_t rest = t->len - (to - from);       /* what stays */
    if (len > TEXT_MAX - rest)
        return TEXT_ERR_TOO_LARGE;
    if (rest + len > t->room) {
        uint32_t room = rest + len + (rest + len) / 4 + 256;
        char *moved = krealloc(t->bytes, room);
        if (!moved) {                           /* the edit counts more than the history */
            text_forget(t);
            moved = krealloc(t->bytes, room);
        }
        if (!moved)
            return VFS_ERR_NO_MEMORY;
        t->bytes = moved;
        t->room = room;
    }
    if (from == to && len == 0)
        return 0;

    remember(t, from, to, bytes, len, run);
    change(t, from, to, bytes, len);
    t->version = ++t->last_version;
    /* What now meets can be a CR and an LF. */
    text_put_caret(t, outside_crlf(t, from + len), 0);
    t->run = t->done ? run : NO_RUN;
    return 0;
}

int text_insert(struct text *t, const char *bytes, uint32_t len)
{
    return replace(t, text_from(t), text_to(t), bytes, len, NO_RUN);
}

int text_type(struct text *t, char c)
{
    return replace(t, text_from(t), text_to(t), &c, 1, TYPED);
}

int text_enter(struct text *t)
{
    return t->crlf ? text_insert(t, "\r\n", 2) : text_insert(t, "\n", 1);
}

void text_erase(struct text *t, int forward)
{
    uint32_t from = text_from(t), to = text_to(t);
    enum run run = from != to ? NO_RUN : forward ? DELETED_ON : DELETED_BACK;
    if (run == DELETED_ON)
        to = after(t, to);
    else if (run == DELETED_BACK)
        from = before(t, from);
    replace(t, from, to, "", 0, run);
}

int text_copy(const struct text *t, struct clip *c)
{
    uint32_t from = text_from(t), len = text_to(t) - from;
    if (len == 0)
        return 0;
    char *bytes = kmalloc(len);
    if (!bytes)
        return VFS_ERR_NO_MEMORY;
    memcpy(bytes, t->bytes + from, len);
    kfree(c->bytes);
    *c = (struct clip){ bytes, len, t->crlf };
    return 0;
}

int text_cut(struct text *t, struct clip *c)
{
    int r = text_copy(t, c);
    if (r == 0 && t->caret != t->anchor)
        text_erase(t, 0);
    return r;
}

int text_paste(struct text *t, const struct clip *c)
{
    if (c->len == 0)
        return 0;
    if (c->crlf == t->crlf)
        return text_insert(t, c->bytes, c->len);

    char *bytes = kmalloc(c->len + count_lf(c->bytes, c->len));
    uint32_t len = 0;
    if (!bytes)
        return VFS_ERR_NO_MEMORY;
    for (uint32_t i = 0; i < c->len; i++) {
        if (c->bytes[i] == '\r' && i + 1 < c->len && c->bytes[i + 1] == '\n')
            continue;
        if (c->bytes[i] == '\n' && t->crlf)
            bytes[len++] = '\r';
        bytes[len++] = c->bytes[i];
    }
    int r = text_insert(t, bytes, len);
    kfree(bytes);
    return r;
}

/* ---------- undo and redo ---------- */

/* Every text in the history was there once, and the room never gets smaller, so each one fits. */

/* The text on the other side of e is the one that is there now. */
static void swap_version(struct text *t, struct text_edit *e)
{
    uint32_t version = e->version;
    e->version = t->version;
    t->version = version;
}

int text_undo(struct text *t)
{
    struct text_edit *e = t->done;
    if (!e)
        return TEXT_ERR_NO_UNDO;
    change(t, e->at, e->at + e->inserted, e->bytes, e->removed);
    swap_version(t, e);
    t->done = e->older;
    text_put_caret(t, e->anchor, 0);
    text_put_caret(t, e->caret, 1);
    return 0;
}

int text_redo(struct text *t)
{
    struct text_edit *e = first_undone(t);
    if (!e)
        return TEXT_ERR_NO_REDO;
    change(t, e->at, e->at + e->removed, e->bytes + e->removed, e->inserted);
    swap_version(t, e);
    t->done = e;
    text_put_caret(t, outside_crlf(t, e->at + e->inserted), 0);
    return 0;
}

void text_mark_saved(struct text *t)
{
    t->saved = t->version;
    t->run = NO_RUN;
}

int text_changed(const struct text *t)
{
    return t->version != t->saved;
}
