#include "apps/text.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

#define NO_GOAL UINT32_MAX                      /* Up and Down take the caret's own column */

const char *text_error_text(int error)
{
    if (error == TEXT_ERR_TOO_LARGE)
        return "larger than 1 MiB, the most the editor takes";
    if (error == TEXT_ERR_NOT_TEXT)
        return "not a text file";
    if (error == TEXT_ERR_NOT_WRITTEN)
        return "it could not be written";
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

void text_free(struct text *t)
{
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

/* ---------- edits ---------- */

/* Every edit: puts len bytes in the place of those from from to to. All that can fail comes
 * first. Less text than before always fits. */
static int replace(struct text *t, uint32_t from, uint32_t to, const char *bytes, uint32_t len)
{
    uint32_t rest = t->len - (to - from);       /* what stays */
    if (len > TEXT_MAX - rest)
        return TEXT_ERR_TOO_LARGE;
    if (rest + len > t->room) {
        uint32_t room = rest + len + (rest + len) / 4 + 256;
        char *moved = krealloc(t->bytes, room);
        if (!moved)
            return VFS_ERR_NO_MEMORY;
        t->bytes = moved;
        t->room = room;
    }
    if (from == to && len == 0)
        return 0;

    find_line_at(t, from);                      /* a line that starts before the edit stays */
    t->lines -= count_lf(t->bytes + from, to - from);
    t->lines += count_lf(bytes, len);
    memmove(t->bytes + from + len, t->bytes + to, t->len - to);
    memcpy(t->bytes + from, bytes, len);
    t->len = rest + len;
    t->changed = 1;
    /* What now meets can be a CR and an LF. */
    text_put_caret(t, outside_crlf(t, from + len), 0);
    return 0;
}

int text_insert(struct text *t, const char *bytes, uint32_t len)
{
    return replace(t, text_from(t), text_to(t), bytes, len);
}

int text_enter(struct text *t)
{
    return t->crlf ? text_insert(t, "\r\n", 2) : text_insert(t, "\n", 1);
}

void text_erase(struct text *t, int forward)
{
    uint32_t from = text_from(t), to = text_to(t);
    if (from == to && forward)
        to = after(t, to);
    else if (from == to)
        from = before(t, from);
    replace(t, from, to, "", 0);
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
