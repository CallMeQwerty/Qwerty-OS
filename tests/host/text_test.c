/* Runs the Text Editor's text, src/apps/text.c and src/apps/text_file.c, on the host. Random edits
 * go to it and to a simple model, which must agree after each one, and files are loaded and saved
 * on the RAM file system while memory runs out. */
#include "apps/text.h"
#include "apps/text_file.h"
#include "fs/filesystem.h"
#include "fs/ramfs.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "kernel/panic.h"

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
static int allocations;                         /* in use */

void *kmalloc(size_t size)
{
    if (heap_left == 0)
        return NULL;
    if (heap_left > 0)
        heap_left--;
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
    free(p);
}

void *krealloc(void *p, size_t size)
{
    if (!p)
        return kmalloc(size);
    if (heap_left == 0)
        return NULL;
    if (heap_left > 0)
        heap_left--;
    return realloc(p, size);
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
 * with their lines and columns. */
#define MODEL_MAX 8192

static struct {
    char bytes[MODEL_MAX];
    uint32_t len, caret, anchor;
    int64_t goal;                               /* -1: the caret's own column */
    uint32_t places, lines;
    uint32_t at[MODEL_MAX + 1], line[MODEL_MAX + 1], column[MODEL_MAX + 1];
} m;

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

static void model_replace(const char *bytes, uint32_t len)
{
    uint32_t from = m.caret < m.anchor ? m.caret : m.anchor;
    uint32_t to = m.caret < m.anchor ? m.anchor : m.caret;
    static char rest[MODEL_MAX];
    uint32_t rest_len = m.len - to;
    memcpy(rest, m.bytes + to, rest_len);
    memcpy(m.bytes + from, bytes, len);
    memcpy(m.bytes + from + len, rest, rest_len);
    m.len = from + len + rest_len;
    model_update();
    m.caret = m.anchor = m.at[model_place(from + len)];
    m.goal = -1;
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
}

/* ---------- random edits ---------- */

static void compare(struct text *t)
{
    uint32_t line, column, i = model_place(m.caret);
    CHECK(t->len == m.len && t->len <= t->room);
    CHECK(m.len == 0 || memcmp(t->bytes, m.bytes, m.len) == 0);
    CHECK(t->caret == m.caret && t->anchor == m.anchor);
    CHECK(t->lines == m.lines);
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

static struct clip clip;
static char clip_copy[MODEL_MAX];

/* One edit or move, sometimes without memory for it: then nothing may change. */
static void step(struct text *t)
{
    static char bytes[2 * MODEL_MAX];
    uint32_t from = m.caret < m.anchor ? m.caret : m.anchor;
    uint32_t selected = m.caret < m.anchor ? m.anchor - from : m.caret - from;
    uint32_t len, what = rnd(20);
    int r = 0, select = (int)rnd(2);
    t->changed = 0;
    heap_left = rnd(4) == 0 ? (int)rnd(2) : -1;
    if (what < 3) {
        len = random_bytes(bytes, what == 0 ? 60 : 1);
        r = text_insert(t, bytes, len);
        CHECK(t->changed == (r == 0 && len + selected > 0));
        if (r == 0 && len + selected > 0)
            model_replace(bytes, len);
    } else if (what < 5) {
        r = text_enter(t);
        if (r == 0)
            model_replace(t->crlf ? "\r\n" : "\n", t->crlf ? 2 : 1);
    } else if (what < 8) {
        int forward = (int)rnd(2);
        uint32_t i = model_place(m.caret);
        heap_left = 0;                          /* it needs none */
        text_erase(t, forward);
        if (selected == 0 && forward && i + 1 < m.places)
            m.anchor = m.at[i + 1];
        else if (selected == 0 && !forward && i > 0)
            m.anchor = m.at[i - 1];
        CHECK(t->changed == (m.anchor != m.caret));
        if (m.anchor != m.caret)
            model_replace("", 0);
    } else if (what < 10) {
        int cut = (int)rnd(2);
        r = cut ? text_cut(t, &clip) : text_copy(t, &clip);
        if (r == 0 && selected > 0) {
            CHECK(clip.len == selected && clip.crlf == t->crlf);
            memcpy(clip_copy, m.bytes + from, selected);
            if (cut)
                model_replace("", 0);
        }
        CHECK(t->changed == (r == 0 && cut && selected > 0));
        CHECK(clip.len == 0 || memcmp(clip.bytes, clip_copy, clip.len) == 0);
    } else if (what < 11 && m.len < 1000) {
        r = text_paste(t, &clip);
        if (r == 0 && clip.len > 0) {
            len = as_pasted(bytes, clip_copy, clip.len, clip.crlf != t->crlf, t->crlf);
            model_replace(bytes, len);
        }
    } else if (what < 12) {
        uint32_t at = m.at[rnd(m.places)];
        text_put_caret(t, at, select);
        m.caret = at;
        if (!select)
            m.anchor = at;
        m.goal = -1;
    } else if (what < 13 && rnd(10) == 0) {
        text_select_all(t);
        m.anchor = 0;
        m.caret = m.len;
        m.goal = -1;
    } else {
        enum text_step way = (enum text_step)rnd(TEXT_END + 1);
        uint32_t count = rnd(3) ? 1 : 1 + rnd(12);
        text_move(t, way, count, select);
        CHECK(!t->changed);
        model_move(way, count, select);
    }
    CHECK(r == 0 || (r == VFS_ERR_NO_MEMORY && !t->changed));
    heap_left = -1;
    compare(t);
}

static void test_edits(void)
{
    struct text t;
    text_init(&t);
    for (seed = 1; seed <= RUNS; seed++) {
        uint32_t len = random_bytes(m.bytes, 400);
        char *bytes = kmalloc(len + 1);
        memcpy(bytes, m.bytes, len);
        text_take(&t, bytes, len, len + 1);
        CHECK(t.crlf == first_is_crlf(m.bytes, len) && !t.changed);
        m.len = len;
        m.caret = m.anchor = 0;
        m.goal = -1;
        model_update();
        compare(&t);
        for (int i = 0; i < STEPS; i++)
            step(&t);
    }
    text_free(&t);
    kfree(clip.bytes);
    clip = (struct clip){ NULL, 0, 0 };
    CHECK(allocations == 0);
}

/* A text of the largest size takes nothing more, but it can be edited. */
static void test_limit(void)
{
    struct text t;
    static char big[TEXT_MAX];
    text_init(&t);
    memset(big, 'x', sizeof(big));
    CHECK(text_insert(&t, big, TEXT_MAX) == 0 && t.len == TEXT_MAX);
    CHECK(text_insert(&t, "y", 1) == TEXT_ERR_TOO_LARGE && text_enter(&t) == TEXT_ERR_TOO_LARGE);
    CHECK(t.len == TEXT_MAX && t.caret == TEXT_MAX && t.bytes[TEXT_MAX - 1] == 'x');
    text_move(&t, TEXT_LEFT, 1, 1);
    CHECK(text_insert(&t, "yz", 2) == TEXT_ERR_TOO_LARGE && t.anchor == TEXT_MAX);
    CHECK(text_insert(&t, "y", 1) == 0 && t.len == TEXT_MAX && t.bytes[TEXT_MAX - 1] == 'y');
    text_select_all(&t);
    CHECK(text_insert(&t, big, UINT32_MAX) == TEXT_ERR_TOO_LARGE);
    text_erase(&t, 0);
    CHECK(t.len == 0 && t.lines == 1);
    text_free(&t);
}

/* ---------- files ---------- */

/* The RAM file system with a disk's troubles. */
static const struct fs_ops *ram;
static struct fs_ops disk;
static int64_t disk_left = -1;                  /* bytes until it is full; -1: never */
static uint32_t disk_piece = UINT32_MAX;        /* bytes that one write takes, at most */
static int rename_error;                        /* what every rename returns, unless 0 */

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
    static struct vfs_dirent e;
    int n = 0, fd = vfs_open(path, VFS_READ);
    CHECK(fd >= 0);
    while (vfs_readdir(fd, &e) == 1)
        n++;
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
        CHECK(t.len == len && t.caret == 0 && !t.changed);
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
        CHECK(t.changed && t.len == sizeof(text) && memcmp(t.bytes, text, sizeof(text)) == 0);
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
        CHECK(t.changed && t.len == sizeof(text) && memcmp(t.bytes, text, sizeof(text)) == 0);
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

/* Each starts with an empty folder on a new file system, and all memory comes back. */
static void on_new_files(const char *name, void (*test)(void))
{
    struct filesystem *fs = ramfs_create();
    CHECK(fs);
    ram = fs->ops;
    disk = *ram;
    disk.write = disk_write;
    disk.rename = disk_rename;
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
    on_new_files("loading and saving gives the same bytes", test_round_trip);
    on_new_files("files that are refused", test_refused);
    on_new_files("saving without memory", test_failed_save);
    on_new_files("saving on a full disk", test_full_disk);
    on_new_files("files that somebody else changes", test_differs);
    printf("All text tests passed.\n");
    return 0;
}
