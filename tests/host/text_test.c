/* Runs the Text Editor's text, src/apps/text.c and src/apps/text_file.c, on the host. Random edits,
 * undos and redos go to it and to a simple model, which must agree after each one, and files are
 * loaded and saved on the RAM file system while memory runs out. */
#include "apps/text.h"
#include "apps/text_file.h"
#include "fs/filesystem.h"
#include "fs/ramfs.h"
#include "fs/tree.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "kernel/mutex.h"
#include "kernel/panic.h"

#include <malloc.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUNS  60                                /* texts to edit at random */
#define STEPS 1500                              /* edits and moves in each */

static uint32_t seed;

#define CHECK(ok)                                                                                  \
    do {                                                                                           \
        if (!(ok)) {                                                                               \
            printf("FAIL  line %d, seed %u: %s\n", __LINE__, seed, #ok);                           \
            fflush(stdout);                     /* the leak check at the exit does not */          \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static uint32_t rnd(uint32_t below)
{
    static uint32_t x, of;
    if (of != seed) {
        of = seed;
        x = seed * 2654435761u + 1;
    }
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x % below;
}

/* ---------- the kernel's heap ---------- */

static int heap_left = -1;                      /* allocations until it fails; -1: never */
static size_t heap_max = SIZE_MAX;              /* bytes that it has */
static int allocations;                         /* in use */
static size_t heap_bytes;                       /* in use */
static int given, refused;                      /* what was asked of it since these were 0 */

/* May a block of size bytes take the place of one with old bytes? */
static int heap_gives(size_t old, size_t size)
{
    if (heap_left == 0 || heap_bytes - old + size > heap_max) {
        refused++;
        return 0;
    }
    if (heap_left > 0)
        heap_left--;
    given++;
    heap_bytes += size - old;
    return 1;
}

void *kmalloc(size_t size)
{
    if (!heap_gives(0, size))
        return NULL;
    allocations++;
    return malloc(size);
}

void *kzalloc(size_t size)
{
    void *p = kmalloc(size);
    return p ? memset(p, 0, size) : NULL;
}

void kfree(void *p)
{
    allocations -= p != NULL;
    heap_bytes -= malloc_usable_size(p);        /* what was asked for, with the sanitizer */
    free(p);
}

void *krealloc(void *p, size_t size)
{
    if (!p)
        return kmalloc(size);
    return heap_gives(malloc_usable_size(p), size) ? realloc(p, size) : NULL;
}

void panic(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}

/* ---------- the model ---------- */

/* The same text, with everything found out again each time: all the places that the caret can have,
 * with their lines and columns. Its history has the whole text before and after each step. */
#define MODEL_MAX 8192

struct shot {
    char *bytes;
    uint32_t len, caret, anchor;
    uint32_t version;                           /* every edit makes a new one */
};

enum model_run { NO_RUN, TYPED, DELETED_BACK, DELETED_ON };

static struct {
    char bytes[MODEL_MAX];
    uint32_t len, caret, anchor;
    int64_t goal;                               /* -1: the caret's own column */
    uint32_t places, lines;
    uint32_t at[MODEL_MAX + 1], line[MODEL_MAX + 1], column[MODEL_MAX + 1];
    uint32_t version, last_version, saved;
    struct {
        struct shot before, after;
    } step[STEPS];
    int steps, done;                            /* those from done on are undone */
    enum model_run run;                         /* what the next edit can go on with */
} m;

static struct shot shot_of(const char *bytes, uint32_t len)
{
    struct shot s = { malloc(len + 1), len, 0, 0, 0 };
    if (len > 0)
        memcpy(s.bytes, bytes, len);
    return s;
}

static void model_update(void)
{
    uint32_t line = 0, column = 0;
    m.places = 0;
    for (uint32_t i = 0;; i++) {
        m.at[m.places] = i;
        m.line[m.places] = line;
        m.column[m.places++] = column;
        if (i == m.len)
            break;
        if (m.bytes[i] == '\r' && i + 1 < m.len && m.bytes[i + 1] == '\n')
            i++;
        if (m.bytes[i] == '\n') {
            line++;
            column = 0;
        } else {
            do
                column++;
            while (m.bytes[i] == '\t' && column % 8 != 0);
        }
    }
    m.lines = line + 1;
}

/* The index of the last place that is not after at. */
static uint32_t model_place(uint32_t at)
{
    uint32_t i = 0;
    while (i + 1 < m.places && m.at[i + 1] <= at)
        i++;
    return i;
}

/* The place in a line that is nearest to a column, the later one of two. */
static uint32_t model_at(uint32_t line, int64_t column)
{
    int64_t best = INT64_MAX;
    uint32_t at = 0;
    for (uint32_t i = 0; i < m.places; i++) {
        int64_t d = m.column[i] - column;
        if (m.line[i] == line && (d < 0 ? -d : d) <= best) {
            best = d < 0 ? -d : d;
            at = m.at[i];
        }
    }
    return at;
}

static void model_replace(uint32_t from, uint32_t to, const char *bytes, uint32_t len)
{
    static char rest[MODEL_MAX];
    uint32_t rest_len = m.len - to;
    CHECK(from + len + rest_len <= MODEL_MAX);
    memcpy(rest, m.bytes + to, rest_len);
    memcpy(m.bytes + from, bytes, len);
    memcpy(m.bytes + from + len, rest, rest_len);
    m.len = from + len + rest_len;
    model_update();
    m.caret = m.anchor = m.at[model_place(from + len)];
    m.goal = -1;
}

static struct shot model_shot(void)
{
    struct shot s = shot_of(m.bytes, m.len);
    s.caret = m.caret;
    s.anchor = m.anchor;
    s.version = m.version;
    return s;
}

static void model_go_to(const struct shot *s)
{
    memcpy(m.bytes, s->bytes, s->len);
    m.len = s->len;
    m.caret = s->caret;
    m.anchor = s->anchor;
    m.version = s->version;
    m.goal = -1;
    m.run = NO_RUN;
    model_update();
}

/* Drops the steps from first on. */
static void model_forget(int first)
{
    while (m.steps > first) {
        m.steps--;
        free(m.step[m.steps].before.bytes);
        free(m.step[m.steps].after.bytes);
    }
    if (m.done > first)
        m.done = first;
}

/* An edit. It goes into the history, unless there is no memory for that. */
static void model_edit(uint32_t from, uint32_t to, const char *bytes, uint32_t len,
                       enum model_run run, int no_memory)
{
    int joins = run != NO_RUN && run == m.run;
    if (no_memory) {
        model_forget(0);
    } else if (!joins) {
        model_forget(m.done);
        m.step[m.steps].before = model_shot();
        m.step[m.steps].after.bytes = NULL;
        m.done = ++m.steps;
    }
    model_replace(from, to, bytes, len);
    m.version = ++m.last_version;
    m.run = NO_RUN;
    if (no_memory)
        return;
    free(m.step[m.done - 1].after.bytes);
    m.step[m.done - 1].after = model_shot();
    if (m.caret == from + len)                  /* not if it is before a new CR LF now */
        m.run = run;
}

static void model_move(enum text_step step, uint32_t count, int select)
{
    uint32_t i = model_place(m.caret), line = m.line[i], at = m.caret;
    uint32_t from = m.caret < m.anchor ? m.caret : m.anchor;
    uint32_t to = m.caret < m.anchor ? m.anchor : m.caret;
    int64_t goal = -1;
    if (step == TEXT_LEFT)
        at = !select && from != to ? from : i > 0 ? m.at[i - 1] : 0;
    if (step == TEXT_RIGHT)
        at = !select && from != to ? to : i + 1 < m.places ? m.at[i + 1] : m.len;
    if (step == TEXT_UP || step == TEXT_DOWN) {
        int64_t want = step == TEXT_UP ? (int64_t)line - count : (int64_t)line + count;
        want = want < 0 ? 0 : want >= m.lines ? m.lines - 1 : want;
        goal = m.goal < 0 ? m.column[i] : m.goal;
        at = model_at((uint32_t)want, goal);
    }
    if (step == TEXT_LINE_START)
        at = model_at(line, 0);
    if (step == TEXT_LINE_END)
        at = model_at(line, INT32_MAX);
    if (step == TEXT_START)
        at = 0;
    if (step == TEXT_END)
        at = m.len;
    m.caret = at;
    if (!select)
        m.anchor = at;
    m.goal = goal;
    m.run = NO_RUN;
}

/* ---------- random edits ---------- */

static struct clip clip;
static char clip_copy[MODEL_MAX];

static void compare(struct text *t)
{
    uint32_t line, column, i = model_place(m.caret);
    CHECK(t->len == m.len && t->len <= t->room);
    CHECK(m.len == 0 || memcmp(t->bytes, m.bytes, m.len) == 0);
    CHECK(t->caret == m.caret && t->anchor == m.anchor);
    CHECK(t->lines == m.lines);
    CHECK(text_changed(t) == (m.version != m.saved));
    /* A block for each step, and none for those that were dropped. */
    CHECK(allocations == (t->bytes != NULL) + (clip.bytes != NULL) + m.steps);
    text_where(t, t->caret, &line, &column);
    CHECK(line == m.line[i] && column == m.column[i]);

    i = rnd(m.places);                          /* and anywhere else, as a click asks for it */
    text_where(t, m.at[i], &line, &column);
    CHECK(line == m.line[i] && column == m.column[i]);
    column = rnd(40);
    line = rnd(m.lines + 1);
    CHECK(text_at(t, line, column) == model_at(line < m.lines ? line : m.lines - 1, column));
    uint32_t start = text_line_start(t, line);
    CHECK(start == model_at(line < m.lines ? line : m.lines - 1, 0));
    CHECK(text_line_end(t, start) ==
          model_at(line < m.lines ? line : m.lines - 1, INT32_MAX));
}

/* Bytes that meet often: line ends of every kind, tabs, and some that are not ASCII. */
static uint32_t random_bytes(char *out, uint32_t max)
{
    static const char some[] = "\n\n\r\r\tab\xC3\xA9 ~\x01";
    uint32_t len = rnd(max + 1), style = rnd(3), n = 0;
    while (n < len) {
        char c = some[rnd(sizeof(some) - 1)];
        if (style > 0 && (c == '\n' || c == '\r')) {        /* lines that end in one way */
            if (style == 2 && n + 2 > len)
                break;
            if (style == 2)
                out[n++] = '\r';
            c = '\n';
        }
        out[n++] = c;
    }
    return n;
}

static int first_is_crlf(const char *bytes, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++)
        if (bytes[i] == '\n')
            return i > 0 && bytes[i - 1] == '\r';
    return 0;
}

/* The clip's bytes as a text with these line ends gets them. */
static uint32_t as_pasted(char *out, const char *clip, uint32_t len, int convert, int crlf)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < len; i++) {
        int pair = clip[i] == '\r' && i + 1 < len && clip[i + 1] == '\n';
        if (convert && (pair || clip[i] == '\n')) {
            if (crlf)
                out[n++] = '\r';
            out[n++] = '\n';
            i += pair;
        } else {
            out[n++] = clip[i];
        }
    }
    return n;
}

static void undo(struct text *t)
{
    CHECK(text_undo(t) == (m.done > 0 ? 0 : TEXT_ERR_NO_UNDO));
    if (m.done > 0)
        model_go_to(&m.step[--m.done].before);
}

static void redo(struct text *t)
{
    CHECK(text_redo(t) == (m.done < m.steps ? 0 : TEXT_ERR_NO_REDO));
    if (m.done < m.steps)
        model_go_to(&m.step[m.done++].after);
}

/* One edit or move, or an undo or a redo. If failing, sometimes without memory: then either nothing
 * changes, or the edit is there and the history is empty. */
static void step(struct text *t, int failing)
{
    static char bytes[2 * MODEL_MAX];
    static uint32_t what, again;                /* the same thing a few times in a row */
    uint32_t from = m.caret < m.anchor ? m.caret : m.anchor;
    uint32_t to = m.caret < m.anchor ? m.anchor : m.caret;
    uint32_t len = 0, selected = to - from;
    int r = 0, select = (int)rnd(2);
    int edit = 0;                               /* it replaces what is from from to to */
    int before = 0;                             /* blocks that it takes before the edit */
    enum model_run run = NO_RUN;
    if (again > 0) {
        again--;
    } else {
        what = rnd(28);
        again = what < 8 ? rnd(8) : 0;
    }
    heap_left = failing && rnd(4) == 0 ? (int)rnd(3) : -1;
    given = refused = 0;
    if (what < 4) {
        bytes[0] = rnd(4) ? (char)('a' + rnd(26)) : "\n\r\t"[rnd(3)];
        len = 1;
        r = text_type(t, bytes[0]);
        run = TYPED;
        edit = 1;
    } else if (what < 8) {
        int forward = what < 6;
        uint32_t i = model_place(m.caret);
        text_erase(t, forward);                 /* always works */
        if (selected == 0) {
            run = forward ? DELETED_ON : DELETED_BACK;
            if (forward && i + 1 < m.places)
                to = m.at[i + 1];
            if (!forward && i > 0)
                from = m.at[i - 1];
        }
        edit = to > from;
    } else if (what < 11) {
        len = random_bytes(bytes, what == 8 ? 60 : 1);
        r = text_insert(t, bytes, len);
        edit = len + selected > 0;
    } else if (what < 13) {
        r = text_enter(t);
        len = t->crlf ? 2 : 1;
        memcpy(bytes, t->crlf ? "\r\n" : "\n", len);
        edit = 1;
    } else if (what < 15) {
        int cut = (int)rnd(2);
        r = cut ? text_cut(t, &clip) : text_copy(t, &clip);
        before = 1;
        if (r == 0 && selected > 0) {
            CHECK(clip.len == selected && clip.crlf == t->crlf);
            memcpy(clip_copy, m.bytes + from, selected);
            edit = cut;
        }
        CHECK(clip.len == 0 || memcmp(clip.bytes, clip_copy, clip.len) == 0);
    } else if (what < 16 && m.len < 1000) {
        int convert = clip.crlf != t->crlf;
        r = text_paste(t, &clip);
        before = convert;
        len = as_pasted(bytes, clip_copy, clip.len, convert, t->crlf);
        edit = len > 0;
    } else if (what < 21) {
        heap_left = 0;                          /* they need none */
        if (what < 19)
            undo(t);
        else
            redo(t);
    } else if (what < 22) {
        if (rnd(4) == 0) {
            text_mark_saved(t);
            m.saved = m.version;
            m.run = NO_RUN;
        }
    } else if (what < 23) {
        uint32_t at = m.at[rnd(m.places)];
        text_put_caret(t, at, select);
        m.caret = at;
        if (!select)
            m.anchor = at;
        m.goal = -1;
        m.run = NO_RUN;
    } else if (what < 24 && rnd(10) == 0) {
        text_select_all(t);
        m.anchor = 0;
        m.caret = m.len;
        m.goal = -1;
        m.run = NO_RUN;
    } else {
        enum text_step way = (enum text_step)rnd(TEXT_END + 1);
        uint32_t count = rnd(3) ? 1 : 1 + rnd(12);
        text_move(t, way, count, select);
        model_move(way, count, select);
    }
    CHECK(r == 0 || (r == VFS_ERR_NO_MEMORY && refused > 0));
    if (r == 0 && edit)
        model_edit(from, to, bytes, len, run, refused > 0);
    else if (r != 0 && given >= before)
        model_forget(0);                        /* the text needed the memory more */
    heap_left = -1;
    compare(t);
}

static void test_edits(void)
{
    static char file[400];
    struct text t;
    text_init(&t);
    for (seed = 1; seed <= RUNS; seed++) {
        int failing = seed % 3 == 0;            /* the others have a longer history */
        uint32_t len = random_bytes(file, sizeof(file));
        char *bytes = kmalloc(len + 1);
        memcpy(bytes, file, len);
        text_take(&t, bytes, len, len + 1);
        CHECK(t.crlf == first_is_crlf(file, len) && !text_changed(&t));
        memcpy(m.bytes, file, len);
        m.len = len;
        m.caret = m.anchor = 0;
        m.goal = -1;
        m.version = m.last_version = m.saved = 0;
        m.run = NO_RUN;
        model_update();
        compare(&t);
        for (int i = 0; i < STEPS; i++)
            step(&t, failing);
        do
            undo(&t);
        while (m.done > 0);
        compare(&t);
        CHECK(failing || (t.len == len && memcmp(t.bytes, file, len) == 0));
        while (m.done < m.steps)
            redo(&t);
        compare(&t);
        model_forget(0);
    }
    text_free(&t);
    kfree(clip.bytes);
    clip = (struct clip){ NULL, 0, 0 };
    CHECK(allocations == 0 && heap_bytes == 0);
}

/* A text of the largest size takes nothing more, but it can be edited. All of it can be deleted and
 * come back, but not be replaced and come back. */
static void test_limit(void)
{
    struct text t;
    static char big[TEXT_MAX];
    text_init(&t);
    memset(big, 'x', sizeof(big));
    CHECK(text_insert(&t, big, TEXT_MAX) == 0 && t.len == TEXT_MAX);
    text_mark_saved(&t);
    CHECK(text_type(&t, 'y') == TEXT_ERR_TOO_LARGE && text_enter(&t) == TEXT_ERR_TOO_LARGE);
    CHECK(!text_changed(&t));                   /* an edit that is refused changes nothing */
    CHECK(t.len == TEXT_MAX && t.caret == TEXT_MAX && t.bytes[TEXT_MAX - 1] == 'x');
    text_move(&t, TEXT_LEFT, 1, 1);
    CHECK(text_insert(&t, "yz", 2) == TEXT_ERR_TOO_LARGE && t.anchor == TEXT_MAX);
    CHECK(text_insert(&t, "y", 1) == 0 && t.len == TEXT_MAX && t.bytes[TEXT_MAX - 1] == 'y');
    text_select_all(&t);
    CHECK(text_insert(&t, big, UINT32_MAX) == TEXT_ERR_TOO_LARGE);
    text_erase(&t, 0);
    CHECK(t.len == 0 && t.lines == 1);
    CHECK(text_undo(&t) == 0 && t.len == TEXT_MAX && t.bytes[TEXT_MAX - 1] == 'y');
    CHECK(t.anchor == 0 && t.caret == TEXT_MAX);
    CHECK(text_undo(&t) == 0 && t.bytes[TEXT_MAX - 1] == 'x');
    CHECK(t.anchor == TEXT_MAX && t.caret == TEXT_MAX - 1);
    CHECK(text_undo(&t) == TEXT_ERR_NO_UNDO);   /* there was no room for the first step */
    text_select_all(&t);
    CHECK(text_insert(&t, big, TEXT_MAX) == 0 && t.caret == TEXT_MAX);
    CHECK(text_undo(&t) == TEXT_ERR_NO_UNDO && text_redo(&t) == TEXT_ERR_NO_REDO);
    CHECK(t.len == TEXT_MAX && text_changed(&t));
    text_free(&t);
}

/* ---------- the limits of the history ---------- */

#define LARGE_EDITS 80

static int is_shot(const struct text *t, const struct shot *s)
{
    return t->len == s->len && memcmp(t->bytes, s->bytes, s->len) == 0;
}

/* Is what t has the start of these bytes? */
static int is_start(const struct text *t, const char *bytes, uint32_t len)
{
    return t->len <= len && (t->len == 0 || memcmp(t->bytes, bytes, t->len) == 0);
}

/* Edits of many kilobytes, with undos and redos in between. The history must take exactly the
 * memory of the steps that fit into it: an edit first drops what was undone, and then the oldest
 * steps, but no more of them than it has to. */
static void test_full_history(void)
{
    static struct shot shots[LARGE_EDITS + 1];  /* the text after so many steps */
    static uint32_t size[LARGE_EDITS];          /* what the step after it takes */
    static char some[300000];
    struct text t;
    text_init(&t);
    CHECK(text_type(&t, 'a') == 0);
    uint32_t head = (uint32_t)(heap_bytes - t.room - 1);    /* of a step, beside its bytes */
    for (seed = 1; seed <= 20; seed++) {
        int first = 0, done = 0, last = 0;      /* from first to done they can be undone */
        uint32_t used = 0;
        for (uint32_t i = 0; i < sizeof(some); i++)
            some[i] = rnd(40) ? (char)('a' + rnd(26)) : '\n';
        char *bytes = kmalloc(sizeof(some));
        memcpy(bytes, some, sizeof(some));
        text_take(&t, bytes, sizeof(some), sizeof(some));
        shots[0] = shot_of(t.bytes, t.len);
        for (int i = 0; i < LARGE_EDITS; i++) {
            for (uint32_t n = rnd(4) ? 0 : rnd(6); n > 0; n--) {
                if (rnd(4) && done > first)
                    CHECK(text_undo(&t) == 0 && is_shot(&t, &shots[--done]));
                else if (done < last)
                    CHECK(text_redo(&t) == 0 && is_shot(&t, &shots[++done]));
            }
            uint32_t at = rnd(t.len + 1), len = rnd(4) ? 1 + rnd(100000) : 1;
            uint32_t rest = t.len - at, to = at + rnd((rest < 60000 ? rest : 60000) + 1);
            if (t.len + len > TEXT_MAX)
                len = 1;
            text_put_caret(&t, at, 0);
            text_put_caret(&t, to, 1);
            CHECK(text_insert(&t, some + rnd(sizeof(some) - len), len) == 0);
            for (; last > done; last--) {
                used -= size[last - 1];
                free(shots[last].bytes);
            }
            size[done] = head + to - at + len;
            used += size[done];
            while (used > TEXT_HISTORY_MAX)
                used -= size[first++];
            shots[++done] = shot_of(t.bytes, t.len);
            last = done;
            CHECK(heap_bytes == t.room + used);
        }
        CHECK(first > 0);
        while (text_undo(&t) == 0) {
            CHECK(done > first);
            CHECK(is_shot(&t, &shots[--done]));
        }
        CHECK(done == first);
        while (text_redo(&t) == 0) {
            CHECK(done < last);
            CHECK(is_shot(&t, &shots[++done]));
        }
        CHECK(done == last);
        for (; last >= 0; last--)
            free(shots[last].bytes);
    }
    text_free(&t);
    CHECK(allocations == 0);
}

/* So much typed in a row that it is too large for the history. What can be undone is right. */
static void test_long_run(void)
{
    static char typed[TEXT_MAX];
    struct text t;
    int undone = 0;
    text_init(&t);
    for (uint32_t i = 0; i < TEXT_MAX; i++) {
        typed[i] = i % 64 == 63 ? '\n' : (char)('a' + i % 23);
        CHECK(text_type(&t, typed[i]) == 0);
        CHECK(heap_bytes - t.room <= TEXT_HISTORY_MAX);
    }
    for (uint32_t len = t.len; text_undo(&t) == 0; len = t.len, undone++)
        CHECK(t.len < len && is_start(&t, typed, sizeof(typed)));
    CHECK(undone > 0);
    while (text_redo(&t) == 0)
        undone--;
    CHECK(undone == 0 && t.len == TEXT_MAX && is_start(&t, typed, sizeof(typed)));
    text_free(&t);
}

/* Memory that is nearly used up. The history gives its own back if the text needs it, and what can
 * be undone is right, however far it goes. */
static void test_little_memory(void)
{
    static char big[100000];
    struct text t;
    memset(big, 'x', sizeof(big));
    text_init(&t);
    CHECK(text_insert(&t, big, sizeof(big)) == 0);
    text_mark_saved(&t);
    for (int i = 0; i < 4; i++) {
        text_select_all(&t);
        CHECK(text_insert(&t, big, sizeof(big)) == 0);
    }
    heap_max = heap_bytes + 1000;               /* the text cannot grow beside the history */
    CHECK(text_insert(&t, big, t.room - t.len + 1) == 0 && t.len > sizeof(big));
    CHECK(text_undo(&t) == 0 && t.len == sizeof(big) && text_changed(&t));
    CHECK(text_undo(&t) == TEXT_ERR_NO_UNDO);
    text_mark_saved(&t);
    text_put_caret(&t, 3, 0);
    heap_max = heap_bytes + 1000;               /* nor without it */
    CHECK(text_insert(&t, big, 1) == 0 && text_undo(&t) == 0 && !text_changed(&t));
    text_put_caret(&t, 5, 1);
    CHECK(text_insert(&t, big, sizeof(big)) == VFS_ERR_NO_MEMORY);
    CHECK(t.len == sizeof(big) && t.anchor == 3 && t.caret == 5 && !text_changed(&t));
    CHECK(text_undo(&t) == TEXT_ERR_NO_UNDO && text_redo(&t) == TEXT_ERR_NO_REDO);
    heap_max = SIZE_MAX;

    for (uint32_t i = 0; i < 300; i++)
        big[i] = (char)('a' + i % 26);
    for (uint32_t more = 0; more < 900; more += 3) {
        text_take(&t, kmalloc(300), 0, 300);
        heap_max = heap_bytes + more;
        for (uint32_t i = 0; i < 300; i++)
            CHECK(text_type(&t, big[i]) == 0);
        for (uint32_t len = t.len; text_undo(&t) == 0; len = t.len)
            CHECK(t.len < len && is_start(&t, big, 300));
        while (text_redo(&t) == 0)
            CHECK(is_start(&t, big, 300));
        CHECK(t.len == 300 && is_start(&t, big, 300));
        heap_max = SIZE_MAX;
    }
    text_free(&t);
    CHECK(allocations == 0);
}

/* ---------- files ---------- */

/* The RAM file system with a disk's troubles. */
static const struct fs_ops *ram;
static struct fs_ops disk;
static int64_t disk_left = -1;                  /* bytes until it is full; -1: never */
static uint32_t disk_piece = UINT32_MAX;        /* bytes that one write takes, at most */
static int rename_error;                        /* what every rename returns, unless 0 */
static int lookup_error, read_error;            /* the same for every lookup, and for every read */
static int reads;

static int32_t disk_write(struct vnode *node, uint32_t offset, const void *buf, uint32_t len)
{
    if (disk_left == 0)
        return VFS_ERR_NO_MEMORY;
    if (len > disk_piece)
        len = disk_piece;
    if (disk_left > 0 && len > disk_left)
        len = (uint32_t)disk_left;
    int32_t n = ram->write(node, offset, buf, len);
    if (disk_left > 0 && n > 0)
        disk_left -= n;
    return n;
}

static int disk_rename(struct vnode *node, struct vnode *from_dir, struct vnode *to_dir,
                       const struct vfs_name *name, struct vnode *replaced)
{
    return rename_error ? rename_error : ram->rename(node, from_dir, to_dir, name, replaced);
}

static int disk_lookup(struct vnode *dir, const struct vfs_name *name, struct vnode **out)
{
    return lookup_error ? lookup_error : ram->lookup(dir, name, out);
}

static int32_t disk_read(struct vnode *node, uint32_t offset, void *buf, uint32_t len)
{
    reads++;
    return read_error ? read_error : ram->read(node, offset, buf, len);
}

static void write_file(const char *path, const char *bytes, uint32_t len)
{
    int fd = vfs_open(path, VFS_WRITE | VFS_CREATE | VFS_TRUNCATE);
    CHECK(fd >= 0 && vfs_write(fd, bytes, len) == (int32_t)len);
    vfs_close(fd);
}

static int file_is(const char *path, const char *bytes, uint32_t len)
{
    static char got[MODEL_MAX + 1];
    int fd = vfs_open(path, VFS_READ);
    if (fd < 0)
        return 0;
    int32_t n = vfs_read(fd, got, sizeof(got));
    vfs_close(fd);
    return n == (int32_t)len && memcmp(got, bytes, len) == 0;
}

static int entries(const char *path)
{
    static struct vfs_dirent e[3];
    int n = 0, r, fd = vfs_open(path, VFS_READ);
    CHECK(fd >= 0);
    while ((r = vfs_readdir(fd, e, 3)) > 0)
        n += r;
    CHECK(r == 0);
    vfs_close(fd);
    return n;
}

/* Loading and saving without an edit gives the same bytes, whatever they are but zero. */
static void test_round_trip(void)
{
    static const char *const special[] = { "", "\n", "\r\n", "\r", "a\r\nb\nc\rd", "no end",
                                           "\xEF\xBB\xBF" "caf\xC3\xA9\n", "\n\n\n" };
    static char bytes[MODEL_MAX];
    struct text t;
    struct text_print print;
    text_init(&t);
    for (uint32_t i = 0; i < 300; i++) {
        uint32_t len;
        seed = 1000 + i;
        if (i < sizeof(special) / sizeof(special[0])) {
            len = (uint32_t)strlen(special[i]);
            memcpy(bytes, special[i], len);
        } else {
            len = rnd(MODEL_MAX);
            for (uint32_t k = 0; k < len; k++)
                bytes[k] = (char)(1 + rnd(255));
        }
        write_file("/dir/in", bytes, len);
        CHECK(text_load(&t, "/dir/in", &print) == 0);
        CHECK(t.len == len && t.caret == 0 && !text_changed(&t));
        CHECK(text_file_differs("/dir/in", &print) == 0);
        CHECK(text_save(&t, "/dir/out", &print) == 0 && file_is("/dir/out", bytes, len));
        CHECK(text_save(&t, "/dir/in", &print) == 0 && file_is("/dir/in", bytes, len));
        CHECK(entries("/dir") == 2);
    }
    text_free(&t);
}

/* What cannot be loaded leaves the text that is there. */
static void test_refused(void)
{
    static char big[TEXT_MAX + 1];
    struct text t;
    struct text_print print, same;
    text_init(&t);
    memset(big, 'x', sizeof(big));
    write_file("/dir/in", "old", 3);
    CHECK(text_load(&t, "/dir/in", &print) == 0);
    same = print;
    write_file("/dir/big", big, TEXT_MAX + 1);
    CHECK(text_load(&t, "/dir/big", &print) == TEXT_ERR_TOO_LARGE);
    big[5000] = '\0';
    write_file("/dir/big", big, 6000);
    CHECK(text_load(&t, "/dir/big", &print) == TEXT_ERR_NOT_TEXT);
    CHECK(text_load(&t, "/dir", &print) == VFS_ERR_IS_DIR);
    CHECK(text_load(&t, "/dir/none", &print) == VFS_ERR_NOT_FOUND);
    heap_left = 0;
    CHECK(text_load(&t, "/dir/in", &print) == VFS_ERR_NO_MEMORY);
    heap_left = -1;
    CHECK(t.len == 3 && memcmp(t.bytes, "old", 3) == 0);
    CHECK(print.len == same.len && print.hash == same.hash && print.seen == same.seen);
    big[5000] = 'x';
    write_file("/dir/big", big, TEXT_MAX);      /* the largest that fits */
    CHECK(text_load(&t, "/dir/big", &print) == 0 && t.len == TEXT_MAX && t.lines == 1);
    text_free(&t);
}

/* Memory that runs out at any point of saving: the old file stays whole, or the new one is
 * there, no other file is left behind, and the text stays. */
static void test_failed_save(void)
{
    static char text[MODEL_MAX];
    struct text t;
    struct text_print print;
    int failed = 0, r = -1;
    memset(text, 'n', sizeof(text));
    text_init(&t);
    write_file("/dir/in", "old", 3);
    /* A file that somebody else has under the name that is tried first. */
    write_file("/dir/~save00.tmp", "mine", 4);
    CHECK(text_insert(&t, text, sizeof(text)) == 0);
    for (int left = 0; r != 0; left++) {
        CHECK(left < 200);
        heap_left = left;
        r = text_save(&t, "/dir/in", &print);
        heap_left = -1;
        CHECK(t.len == sizeof(text) && memcmp(t.bytes, text, sizeof(text)) == 0);
        CHECK(text_changed(&t));
        CHECK(file_is("/dir/~save00.tmp", "mine", 4) && entries("/dir") == 2);
        if (r != 0) {
            failed++;
            CHECK(file_is("/dir/in", "old", 3));
        }
    }
    CHECK(failed > 2 && file_is("/dir/in", text, sizeof(text)));
    CHECK(text_file_differs("/dir/in", &print) == 0);

    CHECK(text_save(&t, "/none/in", &print) == VFS_ERR_NOT_FOUND);
    CHECK(text_save(&t, "/dir/in/below", &print) == VFS_ERR_NOT_DIR);
    CHECK(vfs_mkdir("/dir/sub") == 0);
    CHECK(text_save(&t, "/dir/sub", &print) < 0 && entries("/dir") == 3);
    text_free(&t);
}

/* The same with a full history, which has taken the memory: it makes room for the file, and is
 * there after the save only if that did not need it. */
static void test_save_beside_history(void)
{
    static char big[50000];
    struct text t;
    struct text_print print;
    int kept = 0, dropped = 0;
    text_init(&t);
    memset(big, 'x', sizeof(big));
    for (uint32_t more = 0; more < 2 * sizeof(big); more += 500) {
        write_file("/dir/in", "old", 3);
        CHECK(text_load(&t, "/dir/in", &print) == 0);
        for (int i = 0; i < 12; i++) {
            text_select_all(&t);
            CHECK(text_insert(&t, big, sizeof(big)) == 0);
        }
        CHECK(t.history > TEXT_HISTORY_MAX - 2 * sizeof(big) - 1000);   /* no room for one more */
        heap_max = heap_bytes + more;
        CHECK(text_save(&t, "/dir/in", &print) == 0);
        heap_max = SIZE_MAX;
        CHECK(t.len == sizeof(big) && memcmp(t.bytes, big, sizeof(big)) == 0);
        CHECK(text_file_differs("/dir/in", &print) == 0 && entries("/dir") == 1);
        CHECK(text_changed(&t));                /* until the caller says that this one counts */
        text_mark_saved(&t);
        if (text_undo(&t) == 0) {
            kept++;
            CHECK(text_changed(&t) && text_redo(&t) == 0);
        } else {
            dropped++;
        }
        CHECK(!text_changed(&t));
        CHECK(vfs_unlink("/dir/in") == 0);
    }
    CHECK(kept > 0 && dropped > 0);

    write_file("/dir/in", "old", 3);            /* too little even without a history */
    CHECK(text_type(&t, 'y') == 0);
    heap_max = heap_bytes - t.history + 1000;
    CHECK(text_save(&t, "/dir/in", &print) == VFS_ERR_NO_MEMORY);
    heap_max = SIZE_MAX;
    CHECK(file_is("/dir/in", "old", 3) && entries("/dir") == 1);
    CHECK(t.len == sizeof(big) + 1 && text_changed(&t));

    static const int others[] = { VFS_ERR_IO, VFS_ERR_NO_SPACE, VFS_ERR_READ_ONLY };
    for (int i = 0; i < 3; i++) {               /* no memory would help with these */
        CHECK(text_type(&t, 'z') == 0);
        rename_error = others[i];
        CHECK(text_save(&t, "/dir/in", &print) == others[i]);
        rename_error = 0;
        CHECK(text_undo(&t) == 0 && text_redo(&t) == 0);
    }
    text_free(&t);
}

/* A disk that gets full after each number of bytes, and one that fails at the end: the same. A
 * write that takes only a part is no error by itself. */
static void test_full_disk(void)
{
    static char text[1000];
    struct text t;
    struct text_print print;
    for (uint32_t i = 0; i < sizeof(text); i++)
        text[i] = (char)('a' + i % 26);
    text_init(&t);
    write_file("/dir/in", "old", 3);
    CHECK(text_load(&t, "/dir/in", &print) == 0);
    text_select_all(&t);
    CHECK(text_insert(&t, text, sizeof(text)) == 0);
    disk_piece = 300;
    for (uint32_t room = 0; room <= sizeof(text); room++) {
        rename_error = room == sizeof(text) ? VFS_ERR_NO_MEMORY : 0;
        disk_left = room;
        CHECK(text_save(&t, "/dir/in", &print) == VFS_ERR_NO_MEMORY);
        disk_left = -1;
        CHECK(file_is("/dir/in", "old", 3) && entries("/dir") == 1);
        CHECK(t.len == sizeof(text) && memcmp(t.bytes, text, sizeof(text)) == 0);
        CHECK(text_changed(&t));
        CHECK(text_file_differs("/dir/in", &print) == 0);
    }
    rename_error = 0;
    disk_left = sizeof(text);
    CHECK(text_save(&t, "/dir/in", &print) == 0 && disk_left == 0);
    CHECK(file_is("/dir/in", text, sizeof(text)) && entries("/dir") == 1);
    disk_left = -1;
    disk_piece = UINT32_MAX;
    text_free(&t);
}

static void type(struct text *t, const char *s)
{
    for (; *s; s++)
        CHECK(text_type(t, *s) == 0);
}

static int text_is(const struct text *t, const char *s)
{
    return t->len == strlen(s) && (t->len == 0 || memcmp(t->bytes, s, t->len) == 0);
}

/* Undoing back to the text that was saved, which is not always where the file was loaded. */
static void test_saved(void)
{
    struct text t;
    struct text_print print;
    static char big[TEXT_MAX];
    text_init(&t);
    write_file("/dir/in", "file", 4);
    CHECK(text_load(&t, "/dir/in", &print) == 0);
    CHECK(text_undo(&t) == TEXT_ERR_NO_UNDO && text_redo(&t) == TEXT_ERR_NO_REDO);
    type(&t, "one ");
    CHECK(text_changed(&t));
    CHECK(text_save(&t, "/dir/in", &print) == 0);
    text_mark_saved(&t);
    CHECK(!text_changed(&t));
    type(&t, "two ");                           /* a new step, although the caret did not move */
    CHECK(text_changed(&t) && text_is(&t, "one two file"));
    CHECK(text_undo(&t) == 0 && !text_changed(&t) && text_is(&t, "one file"));
    CHECK(file_is("/dir/in", t.bytes, t.len));
    CHECK(text_undo(&t) == 0 && text_changed(&t) && text_is(&t, "file"));
    CHECK(text_redo(&t) == 0 && !text_changed(&t));
    CHECK(text_redo(&t) == 0 && text_changed(&t));

    rename_error = VFS_ERR_IO;                  /* a save that fails: "one file" still counts */
    CHECK(text_save(&t, "/dir/in", &print) != 0 && text_changed(&t));
    rename_error = 0;
    CHECK(text_undo(&t) == 0 && !text_changed(&t) && file_is("/dir/in", t.bytes, t.len));
    CHECK(text_redo(&t) == 0 && text_is(&t, "one two file"));

    CHECK(text_save(&t, "/dir/other", &print) == 0);    /* as another file: now that one counts */
    text_mark_saved(&t);
    CHECK(text_undo(&t) == 0 && text_changed(&t));
    CHECK(text_redo(&t) == 0 && !text_changed(&t) && file_is("/dir/other", t.bytes, t.len));

    CHECK(text_undo(&t) == 0);                  /* an edit cuts off the way back there */
    type(&t, "two ");
    CHECK(text_is(&t, "one two file") && text_changed(&t));
    CHECK(text_redo(&t) == TEXT_ERR_NO_REDO);
    while (text_undo(&t) == 0)
        CHECK(text_changed(&t));
    while (text_redo(&t) == 0)
        CHECK(text_changed(&t));

    text_mark_saved(&t);                        /* and so does a history that is full */
    memset(big, 'x', sizeof(big));
    for (int i = 0; i < 2; i++) {
        CHECK(text_insert(&t, big, TEXT_MAX - t.len) == 0);
        text_select_all(&t);
        text_erase(&t, 0);
    }
    while (text_undo(&t) == 0)
        CHECK(text_changed(&t));

    CHECK(text_load(&t, "/dir/in", &print) == 0 && !text_changed(&t) && text_is(&t, "one file"));
    CHECK(text_undo(&t) == TEXT_ERR_NO_UNDO && text_redo(&t) == TEXT_ERR_NO_REDO);
    text_free(&t);
}

/* Somebody else writes to the file, or removes it. */
static void test_differs(void)
{
    static const char big[TEXT_MAX + 1];
    struct text t;
    struct text_print print;
    text_init(&t);
    write_file("/dir/in", "one\ntwo\n", 8);
    CHECK(text_load(&t, "/dir/in", &print) == 0);
    write_file("/dir/other", "x", 1);
    CHECK(text_file_differs("/dir/in", &print) == 0);
    write_file("/dir/in", "one\ntwo\n", 8);     /* the same again is no change */
    CHECK(text_file_differs("/dir/in", &print) == 0);
    write_file("/dir/in", "one\ntwo!", 8);
    CHECK(text_file_differs("/dir/in", &print) == 1);
    write_file("/dir/in", "one\n", 4);
    CHECK(text_file_differs("/dir/in", &print) == 1);
    write_file("/dir/in", "one\ntwo\n", 8);
    CHECK(text_file_differs("/dir/in", &print) == 0);
    int fd = vfs_open("/dir/in", VFS_WRITE);    /* one byte of it, and nothing else */
    CHECK(fd >= 0 && vfs_write(fd, "O", 1) == 1);
    vfs_close(fd);
    CHECK(text_file_differs("/dir/in", &print) == 1);
    CHECK(text_save(&t, "/dir/in", &print) == 0 && text_file_differs("/dir/in", &print) == 0);
    CHECK(vfs_unlink("/dir/in") == 0);
    CHECK(text_file_differs("/dir/in", &print) == VFS_ERR_NOT_FOUND);
    CHECK(vfs_mkdir("/dir/in") == 0 && text_file_differs("/dir/in", &print) == 1);

    /* The print of any file, for a question about it. */
    CHECK(text_print_file("/dir/in", &print) == VFS_ERR_IS_DIR);
    CHECK(text_print_file("/dir/other", &print) == 0 && print.len == 1);
    write_file("/dir/other", "y", 1);
    CHECK(text_file_differs("/dir/other", &print) == 1);
    write_file("/dir/other", big, sizeof(big));
    CHECK(text_print_file("/dir/other", &print) == 0 && print.len == sizeof(big));
    CHECK(text_file_differs("/dir/other", &print) == 0);
    write_file("/dir/other", big, sizeof(big));
    CHECK(text_file_differs("/dir/other", &print) == 1);
    text_free(&t);
}

static int state_is(int state, struct text_print *print)
{
    return text_file_gone("/dir/sub/in", print) == state && print->gone == state;
}

/* Somebody else removes the file, moves it or makes it again. */
static void test_gone(void)
{
    static const int errors[] = { VFS_ERR_IO, VFS_ERR_DAMAGED, VFS_ERR_NO_MEMORY };
    struct text t;
    struct text_print print;
    text_init(&t);
    CHECK(vfs_mkdir("/dir/sub") == 0);
    write_file("/dir/sub/in", "mine", 4);
    CHECK(text_load(&t, "/dir/sub/in", &print) == 0 && state_is(TEXT_FILE_THERE, &print));
    write_file("/dir/other", "x", 1);
    CHECK(state_is(TEXT_FILE_THERE, &print));
    write_file("/dir/sub/in", "MINE", 4);       /* changed and not gone, without reading it */
    reads = 0;
    CHECK(state_is(TEXT_FILE_THERE, &print) && reads == 0);

    CHECK(vfs_rename("/dir/sub/in", "/dir/sub/new name") == 0);
    CHECK(state_is(TEXT_FILE_GONE, &print));
    CHECK(vfs_rename("/dir/sub/new name", "/dir/sub/in") == 0);
    CHECK(state_is(TEXT_FILE_OTHER, &print));   /* the text is in no file */
    write_file("/dir/sub/in", "mine", 4);
    CHECK(state_is(TEXT_FILE_THERE, &print));
    CHECK(vfs_rename("/dir/sub/in", "/dir/in") == 0 && state_is(TEXT_FILE_GONE, &print));
    CHECK(vfs_unlink("/dir/in") == 0 && state_is(TEXT_FILE_GONE, &print));

    write_file("/dir/sub/in", "again", 5);      /* another file, and its size says so */
    reads = 0;
    CHECK(state_is(TEXT_FILE_OTHER, &print) && state_is(TEXT_FILE_OTHER, &print) && reads == 0);
    CHECK(text_file_differs("/dir/sub/in", &print) == 1);   /* so Save asks */
    write_file("/dir/sub/in", "mind", 4);       /* or what is in it */
    CHECK(state_is(TEXT_FILE_OTHER, &print) && state_is(TEXT_FILE_OTHER, &print) && reads > 0);
    CHECK(text_file_differs("/dir/sub/in", &print) == 1);
    CHECK(vfs_unlink("/dir/sub/in") == 0 && state_is(TEXT_FILE_GONE, &print));
    write_file("/dir/sub/in", "mine", 4);       /* the same in a new file */
    CHECK(state_is(TEXT_FILE_THERE, &print) && text_file_differs("/dir/sub/in", &print) == 0);

    CHECK(vfs_unlink("/dir/sub/in") == 0 && vfs_mkdir("/dir/sub/in") == 0);
    CHECK(state_is(TEXT_FILE_GONE, &print));    /* a folder has the name now */
    CHECK(vfs_rmdir("/dir/sub/in") == 0);
    write_file("/dir/sub/in", "theirs", 6);
    CHECK(state_is(TEXT_FILE_OTHER, &print));
    CHECK(text_save(&t, "/dir/sub/in", &print) == 0 && state_is(TEXT_FILE_THERE, &print));

    CHECK(vfs_rename("/dir/sub", "/dir/moved") == 0);   /* the folder above it */
    CHECK(state_is(TEXT_FILE_GONE, &print));
    write_file("/dir/sub", "a file", 6);
    CHECK(state_is(TEXT_FILE_GONE, &print));
    CHECK(vfs_unlink("/dir/sub") == 0 && vfs_rename("/dir/moved", "/dir/sub") == 0);
    CHECK(state_is(TEXT_FILE_THERE, &print));

    /* An error says nothing about the file, so what was known stays. Once the disk works again, the
     * next look finds out. */
    for (int i = 0; i < 9; i++) {
        int before = i % 3;                     /* what the change was that the error hides */
        if (before != TEXT_FILE_THERE)
            CHECK(vfs_unlink("/dir/sub/in") == 0 && state_is(TEXT_FILE_GONE, &print));
        if (before == TEXT_FILE_OTHER) {
            write_file("/dir/sub/in", "back", 4);
            CHECK(state_is(TEXT_FILE_OTHER, &print));
        }
        if (before == TEXT_FILE_THERE)
            CHECK(vfs_unlink("/dir/sub/in") == 0);
        else
            write_file("/dir/sub/in", "mine", 4);
        lookup_error = errors[i / 3];
        CHECK(text_file_gone("/dir/sub/in", &print) == errors[i / 3] && print.gone == before);
        lookup_error = 0;
        if (before != TEXT_FILE_THERE) {        /* it is there, but it cannot be read */
            read_error = errors[i / 3];
            CHECK(text_file_gone("/dir/sub/in", &print) == errors[i / 3] && print.gone == before);
            read_error = 0;
        }
        CHECK(state_is(before == TEXT_FILE_THERE ? TEXT_FILE_GONE : TEXT_FILE_THERE, &print));
        write_file("/dir/sub/in", "mine", 4);
        CHECK(state_is(TEXT_FILE_THERE, &print));
    }
    text_free(&t);
}

/* Another thread, which has its turn after the unlock number write_at, and once. */
static int unlocks, write_at;
static int removes;                             /* it removes the file, and does not write to it */

void thread_yield(void)
{
    if (++unlocks != write_at)
        return;
    if (removes)
        vfs_unlink("/dir/in");
    else
        write_file("/dir/in", "theirs", 6);
}

/* Is it noticed if the file has not what the text has? */
static void check_noticed(const struct text *t, struct text_print *print)
{
    mutex_yield_always(0);
    CHECK(text_file_differs("/dir/in", print) == !file_is("/dir/in", t->bytes, t->len));
}

/* Another thread removes the file while it is loaded, saved, looked for, or read because it is
 * there again, at every place. */
static void test_gone_meanwhile(void)
{
    struct text t;
    struct text_print print;
    struct vfs_stat st;
    int gone[4] = { 0 };
    text_init(&t);
    for (int call = 0; call < 4; call++) {
        for (write_at = 1; write_at == 1 || unlocks >= write_at - 1; write_at++) {
            write_file("/dir/in", "one", 3);
            CHECK(text_load(&t, "/dir/in", &print) == 0);
            if (call == 3) {
                CHECK(vfs_unlink("/dir/in") == 0);
                CHECK(text_file_gone("/dir/in", &print) == TEXT_FILE_GONE);
                write_file("/dir/in", "one", 3);
            }
            write_file("/dir/other", "x", 1);
            unlocks = 0;
            removes = 1;
            mutex_yield_always(1);
            int r = call == 0   ? text_load(&t, "/dir/in", &print)
                    : call == 1 ? text_save(&t, "/dir/in", &print)
                                : text_file_gone("/dir/in", &print);
            mutex_yield_always(0);
            removes = 0;
            CHECK(r == 0 || (call == 0 && r == VFS_ERR_NOT_FOUND) ||
                  (call >= 2 && r == TEXT_FILE_GONE));
            int now = vfs_stat("/dir/in", &st) == VFS_ERR_NOT_FOUND;
            CHECK(text_file_gone("/dir/in", &print) == (now ? TEXT_FILE_GONE : TEXT_FILE_THERE));
            gone[call] += now && r == 0;
        }
    }
    for (int call = 0; call < 4; call++)
        CHECK(gone[call] > 0);                  /* it did come too late to be seen */
    text_free(&t);
}

/* Another thread writes to the file while it is loaded or saved, at every place in turn. */
static void test_differs_meanwhile(void)
{
    struct text t;
    struct text_print print;
    int after_load = 0, after_save = 0;
    text_init(&t);
    for (write_at = 1; write_at == 1 || unlocks >= write_at - 1; write_at++) {
        write_file("/dir/in", "one", 3);
        unlocks = 0;
        mutex_yield_always(1);
        int r = text_load(&t, "/dir/in", &print);
        mutex_yield_always(0);
        if (r == VFS_ERR_INVALID)
            continue;                           /* the file was shorter than a moment ago */
        CHECK(r == 0);
        check_noticed(&t, &print);
        after_load += !file_is("/dir/in", t.bytes, t.len);
    }
    for (write_at = 1; write_at == 1 || unlocks >= write_at - 1; write_at++) {
        write_file("/dir/in", "one", 3);
        CHECK(text_load(&t, "/dir/in", &print) == 0);
        type(&t, "mine ");
        unlocks = 0;
        mutex_yield_always(1);
        CHECK(text_save(&t, "/dir/in", &print) == 0);
        check_noticed(&t, &print);
        after_save += !file_is("/dir/in", t.bytes, t.len);
    }
    CHECK(after_load > 0 && after_save > 0);    /* it did come at the bad moment */
    text_free(&t);
}

#define MANY 300                                /* entries, more than tree_list reads at once */

static int seen[MANY];

static int see(const struct vfs_dirent *e, void *arg)
{
    int i = atoi(e->name);
    CHECK(i >= 0 && i < MANY && !seen[i] && e->type == (i % 3 ? VFS_FILE : VFS_DIR));
    seen[i] = 1;
    return --*(int *)arg == 0 ? 7 : 0;
}

/* What Files shows, and how many entries it says that it deletes. */
static void test_many_entries(void)
{
    char name[32];
    uint32_t n, print, now;
    int stop = -1;
    for (int i = 0; i < MANY; i++) {
        snprintf(name, sizeof(name), "/dir/%d", i);
        if (i % 3)
            write_file(name, "x", 1);
        else
            CHECK(vfs_mkdir(name) == 0);
    }
    CHECK(tree_list("/dir", see, &stop) == 0);
    for (int i = 0; i < MANY; i++)
        CHECK(seen[i]);
    memset(seen, 0, sizeof(seen));
    stop = 200;
    CHECK(tree_list("/dir", see, &stop) == 7 && stop == 0);
    CHECK(tree_list("/none", see, &stop) == VFS_ERR_NOT_FOUND);

    write_file("/dir/297/a", "x", 1);
    CHECK(tree_count("/dir", &n, &print) == 0 && n == MANY + 1);

    /* The print is another one after each change in there, also with the same number of entries */
    CHECK(tree_count("/dir", &n, &now) == 0 && now == print);
    CHECK(vfs_mkdir("/beside") == 0 && tree_count("/dir", &n, &now) == 0 && now == print);
    CHECK(vfs_rename("/dir/297/a", "/dir/294/a") == 0);     /* the same names one after the other */
    CHECK(tree_count("/dir", &n, &now) == 0 && n == MANY + 1 && now != print);
    print = now;
    CHECK(vfs_rename("/dir/294/a", "/dir/294/b") == 0);
    CHECK(tree_count("/dir", &n, &now) == 0 && n == MANY + 1 && now != print);
    print = now;
    write_file("/dir/294/b", "xy", 2);
    CHECK(tree_count("/dir", &n, &now) == 0 && n == MANY + 1 && now != print);
}

/* Before the power goes: from then on no other thread gets in. */
static void test_stop(void)
{
    write_file("/dir/in", "one", 3);
    CHECK(thread_current()->held == NULL);
    CHECK(vfs_stop() == 0 && thread_current()->held != NULL);
    vfs_unlock();                               /* the test goes on, unlike the kernel */
    CHECK(file_is("/dir/in", "one", 3));
}

/* Each starts with an empty folder on a new file system, and all memory comes back. */
static void on_new_files(const char *name, void (*test)(void))
{
    struct filesystem *fs = ramfs_create();
    CHECK(fs);
    ram = fs->ops;
    disk = *ram;
    disk.write = disk_write;
    disk.rename = disk_rename;
    disk.lookup = disk_lookup;
    disk.read = disk_read;
    fs->ops = &disk;
    CHECK(vfs_mount("/", fs) == 0 && vfs_mkdir("/dir") == 0);
    test();
    CHECK(vfs_unmount("/") == 0 && allocations == 0);
    printf("ok    %s\n", name);
}

int main(void)
{
    test_edits();
    printf("ok    random edits, as in the model\n");
    test_limit();
    printf("ok    the largest text\n");
    test_full_history();
    printf("ok    a history that is full\n");
    test_long_run();
    printf("ok    more typed than fits into the history\n");
    test_little_memory();
    printf("ok    a history without enough memory\n");
    on_new_files("loading and saving gives the same bytes", test_round_trip);
    on_new_files("files that are refused", test_refused);
    on_new_files("saving without memory", test_failed_save);
    on_new_files("saving beside a history that has the memory", test_save_beside_history);
    on_new_files("saving on a full disk", test_full_disk);
    on_new_files("undoing back to what was saved", test_saved);
    on_new_files("files that somebody else changes", test_differs);
    on_new_files("files that somebody else removes", test_gone);
    on_new_files("files that somebody else removes meanwhile", test_gone_meanwhile);
    on_new_files("files that somebody else changes meanwhile", test_differs_meanwhile);
    on_new_files("folders with many entries", test_many_entries);
    on_new_files("file systems that are stopped", test_stop);
    printf("All text tests passed.\n");
    return 0;
}
