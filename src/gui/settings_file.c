#include "gui/settings_file.h"
#include "drivers/mouse.h"
#include "drivers/timer.h"
#include "fs/vfs.h"
#include "gui/clock.h"
#include "gui/display.h"
#include "gui/theme.h"
#include "gui/wallpaper.h"
#include "lib/kstring.h"
#include "lib/listeners.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* A save writes this file, which then takes the place of the old one. */
#define NEW_PATH STORAGE_PATH "/settings.new"

#define TEXT_MAX  4096                          /* a larger file is not ours: leave it alone */
#define VALUE_MAX 16                            /* the longest value, with the NUL */

static const char intro[] =
    "# The settings of Qwerty OS. Without a line, a setting has its default.\n";

/* ---------- the settings ---------- */

/* A value is a number here, and text in the file. */
struct setting {
    const char *name;
    int normal;                                 /* the default */
    int first, last;                            /* the values there are, if parse is NULL */
    int (*get)(void);
    void (*set)(int value);
    void (*format)(int value, char *buf, size_t size);
    int (*parse)(const char *word);             /* -1 if the word makes no sense */
};

static int get_theme(void)
{
    return theme_get_mode();
}

static void set_theme(int value)
{
    theme_set_mode((enum theme_mode)value);
}

static void format_theme(int value, char *buf, size_t size)
{
    ksnprintf(buf, size, "%s", value == THEME_DARK ? "dark" : "light");
}

static int get_accent(void)
{
    return (int)(theme_get_accent() - theme_accents);
}

static void set_accent(int value)
{
    theme_set_accent(&theme_accents[value]);
}

static void format_accent(int value, char *buf, size_t size)
{
    ksnprintf(buf, size, "%s", theme_accents[value].name);
}

static int get_wallpaper(void)
{
    return (int)(wallpaper_get() - wallpapers);
}

static void set_wallpaper(int value)
{
    wallpaper_set(&wallpapers[value]);
}

static void format_wallpaper(int value, char *buf, size_t size)
{
    ksnprintf(buf, size, "%s", wallpapers[value].name);
}

/* A resolution as one number. */
#define MODE(w, h) ((w) * 65536 + (h))
#define MODE_W_MAX 32767                        /* so that the number is not negative */
#define MODE_H_MAX 65535

/* Not the one on the screen: the user may not see anything there, and has not kept it yet. */
static int get_display(void)
{
    struct display_mode m = display_kept();
    return MODE(m.w, m.h);
}

/* Any size will do: display_start takes the default if the adapter does not offer it. */
static void set_display(int value)
{
    display_choose((struct display_mode){ value / 65536, value % 65536 });
}

static void format_display(int value, char *buf, size_t size)
{
    ksnprintf(buf, size, "%dx%d", value / 65536, value % 65536);
}

static int parse_display(const char *word)
{
    char width[VALUE_MAX];
    unsigned w, h;
    size_t n = 0;
    while (word[n] && word[n] != 'x' && word[n] != 'X' && n < sizeof(width) - 1) {
        width[n] = word[n];
        n++;
    }
    width[n] = '\0';
    if (!word[n] || parse_uint(width, &w) || parse_uint(word + n + 1, &h) || w > MODE_W_MAX ||
        h > MODE_H_MAX)
        return -1;
    return MODE((int)w, (int)h);
}

static int get_clock(void)
{
    return clock_get_format();
}

static void set_clock(int value)
{
    clock_set_format((enum clock_format)value);
}

static void format_clock(int value, char *buf, size_t size)
{
    ksnprintf(buf, size, "%s", value == CLOCK_12H ? "12" : "24");
}

static void format_number(int value, char *buf, size_t size)
{
    ksnprintf(buf, size, "%d", value);
}

/* In the order that a new file has them. */
static const struct setting settings[] = {
    { "theme", THEME_LIGHT, THEME_LIGHT, THEME_DARK, get_theme, set_theme, format_theme, NULL },
    { "accent", 0, 0, THEME_NUM_ACCENTS - 1, get_accent, set_accent, format_accent, NULL },
    { "wallpaper", 0, 0, WALLPAPER_COUNT - 1, get_wallpaper, set_wallpaper, format_wallpaper,
      NULL },
    { "display", MODE(DISPLAY_DEFAULT_W, DISPLAY_DEFAULT_H), 0, 0, get_display, set_display,
      format_display, parse_display },
    { "clock", CLOCK_24H, CLOCK_24H, CLOCK_12H, get_clock, set_clock, format_clock, NULL },
    { "mouse", MOUSE_SPEED_DEFAULT, MOUSE_SPEED_MIN, MOUSE_SPEED_MAX, mouse_get_speed,
      mouse_set_speed, format_number, NULL },
};

#define COUNT ((int)(sizeof(settings) / sizeof(settings[0])))

/* A value of each setting. */
struct values {
    int v[COUNT];
};

static struct values current(void)
{
    struct values now;
    for (int i = 0; i < COUNT; i++)
        now.v[i] = settings[i].get();
    return now;
}

static int same(const struct values *a, const struct values *b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}

/* Returns the value that the word stands for, or -1. */
static int parse(const struct setting *s, const char *word)
{
    char option[VALUE_MAX];
    if (s->parse)
        return s->parse(word);
    for (int v = s->first; v <= s->last; v++) {
        s->format(v, option, sizeof(option));
        if (strcasecmp(word, option) == 0)
            return v;
    }
    return -1;
}

/* ---------- the text ---------- */

/* The file while it is read or changed. It can hold anything: nothing here relies on what it
 * looks like, and only the values of known settings are ever changed. */
static char text[TEXT_MAX];
static uint32_t length;

/* A part of the text, from its first byte to the one behind its last. */
struct part {
    uint32_t from, to;
};

static int is_space(char c)
{
    return c == ' ' || c == '\t';
}

/* Line ends are LF, CR LF, which is a line end and an empty line here, or CR alone. */
static int is_line_end(char c)
{
    return c == '\n' || c == '\r';
}

/* The end first, so that of nothing but spaces the empty part at their start is left. */
static struct part trim(uint32_t from, uint32_t to)
{
    while (to > from && is_space(text[to - 1]))
        to--;
    while (from < to && is_space(text[from]))
        from++;
    return (struct part){ from, to };
}

/* Copies a part as a string. Returns 0 if it does not fit or has control characters in it. */
static int copy(struct part p, char *buf, uint32_t size)
{
    uint32_t len = p.to - p.from;
    if (len >= size)
        return 0;
    for (uint32_t i = 0; i < len; i++) {
        if ((unsigned char)text[p.from + i] < ' ')
            return 0;
        buf[i] = text[p.from + i];
    }
    buf[len] = '\0';
    return 1;
}

/* Finds what is behind the = in the last line with that name, up to a comment: a # with a space or
 * a tab in front of it. Returns 0 if there is no such line. */
static int find(const char *name, struct part *value)
{
    char word[VALUE_MAX];
    int found = 0;
    /* Some editors on Windows put a mark in front of the first line. */
    uint32_t start = length >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0 ? 3 : 0, end;
    for (; start < length; start = end + 1) {
        uint32_t equals = length, comment = length;     /* the first ones in the line */
        for (end = start; end < length && !is_line_end(text[end]); end++) {
            if (text[end] == '=' && equals == length)
                equals = end;
            if (text[end] == '#' && end > start && is_space(text[end - 1]) && comment == length)
                comment = end;
        }
        if (equals != length && copy(trim(start, equals), word, sizeof(word)) &&
            strcasecmp(word, name) == 0) {
            *value = trim(equals + 1, comment < end ? comment : end);
            found = 1;
        }
    }
    return found;
}

/* The value that the text gives a setting, or -1 if it gives it none that makes sense. */
static int value_in_text(const struct setting *s)
{
    char word[VALUE_MAX];
    struct part p;
    return find(s->name, &p) && copy(p, word, sizeof(word)) ? parse(s, word) : -1;
}

/* Puts a string in the place of a part. Returns 0, or an error if the text gets too long. */
static int replace(struct part p, const char *with)
{
    uint32_t len = (uint32_t)strlen(with), rest = length - p.to;
    if (p.from + len + rest > TEXT_MAX)
        return VFS_ERR_TOO_BIG;
    memmove(text + p.from + len, text + p.to, rest);
    memcpy(text + p.from, with, len);
    length = p.from + len + rest;
    return 0;
}

static int append(const char *with)
{
    return replace((struct part){ length, length }, with);
}

/* The line end that the file has: that of its first line. */
static const char *line_end(void)
{
    for (uint32_t i = 0; i < length; i++)
        if (is_line_end(text[i]))
            return text[i] == '\n' ? "\n" : i + 1 < length && text[i + 1] == '\n' ? "\r\n" : "\r";
    return "\n";
}

/* Changes the value in the setting's line, or adds a line. */
static int put(const struct setting *s, int value)
{
    char word[VALUE_MAX];
    struct part p;
    s->format(value, word, sizeof(word));
    if (find(s->name, &p))
        return replace(p, word);

    const char *end = line_end();
    int r = length > 0 && !is_line_end(text[length - 1]) ? append(end) : 0;
    const char *const pieces[] = { s->name, "=", word, end };
    for (int i = 0; i < 4 && r == 0; i++)
        r = append(pieces[i]);
    return r;
}

/* ---------- the file ---------- */

/* Reads the file into text. Returns 0 or a VFS_ERR_ code. */
static int read_file(void)
{
    struct vfs_stat st;
    length = 0;
    int fd = vfs_open(SETTINGS_PATH, VFS_READ);
    if (fd < 0)
        return fd;
    int r = vfs_fstat(fd, &st);
    if (r == 0 && st.size > TEXT_MAX)
        r = VFS_ERR_TOO_BIG;
    if (r == 0)
        r = vfs_read(fd, text, st.size);        /* fails if it is a directory */
    vfs_close(fd);
    if (r < 0)
        return r;
    length = (uint32_t)r;
    return 0;
}

/* Writes text. A write that stops halfway is tried again, which returns the reason. */
static int write_text(int fd)
{
    uint32_t done = 0;
    while (done < length) {
        int32_t n = vfs_write(fd, text + done, length - done);
        if (n <= 0)
            return n < 0 ? n : VFS_ERR_NO_SPACE;
        done += (uint32_t)n;
    }
    return 0;
}

static const char *error_path;                  /* the file that the last error is about */

/* The old file stays as it is until the last step, which replaces it at once. */
static int write_file(void)
{
    int fd = vfs_open(NEW_PATH, VFS_WRITE | VFS_CREATE | VFS_TRUNCATE);
    if (fd < 0) {
        error_path = NEW_PATH;                  /* whatever has that name, leave it there */
        return fd;
    }
    int r = write_text(fd);
    vfs_close(fd);
    if (r == 0)
        r = vfs_rename(NEW_PATH, SETTINGS_PATH);
    if (r != 0)
        vfs_unlink(NEW_PATH);                   /* if that fails too, the next save empties it */
    return r;
}

/* ---------- loading and saving ---------- */

static struct values saved;                     /* what is in the file, or what it led to */
static struct values seen;                      /* at the last settings_file_update */
static uint32_t changed_at;
static int waiting;                             /* for the settings to settle */
static int error;                               /* of the last time, or 0 */
static struct listeners listeners;

int settings_file_has_disk(void)
{
    /* A directory with that name can be in memory, too. */
    return vfs_has_mount(STORAGE_PATH) == 1;
}

void settings_file_load(void)
{
    if (!settings_file_has_disk())
        return;
    error_path = SETTINGS_PATH;
    error = read_file();                        /* if it fails, the text is empty */
    if (error == VFS_ERR_NOT_FOUND)
        error = 0;
    for (int i = 0; i < COUNT; i++) {
        int value = value_in_text(&settings[i]);
        if (value >= 0)
            settings[i].set(value);
    }
}

void settings_file_watch(void)
{
    saved = seen = current();
}

/* Reads the file again, in case it was edited since, and changes the lines of the settings that
 * are not saved. No file means that every setting has its default, so a new one says that. One
 * that is there and cannot be read stays: what else is in it would be lost. */
static int save(const struct values *now)
{
    int changed = 0;
    int r = read_file();
    if (r == VFS_ERR_NOT_FOUND || (r == 0 && length == 0)) {
        r = append(intro);
        for (int i = 0; i < COUNT && r == 0; i++)
            r = put(&settings[i], settings[i].normal);
    }
    for (int i = 0; i < COUNT && r == 0; i++) {
        if (now->v[i] != saved.v[i] && value_in_text(&settings[i]) != now->v[i]) {
            r = put(&settings[i], now->v[i]);
            changed = 1;
        }
    }
    if (r == 0 && changed)
        r = write_file();
    if (r == 0)
        saved = *now;
    return r;
}

static void try_to_save(const struct values *now)
{
    waiting = 0;
    if (!settings_file_has_disk())
        return;
    error_path = SETTINGS_PATH;
    error = save(now);
    listeners_call(&listeners);
}

void settings_file_update(uint32_t settle)
{
    struct values now = current();
    if (!same(&now, &seen)) {
        seen = now;
        changed_at = timer_ticks();
        waiting = 1;
    }
    if (waiting && timer_ticks() - changed_at >= settle)
        try_to_save(&now);
    if (error == VFS_ERR_KEPT && !waiting) {    /* a command copies the disk: later, then */
        changed_at = timer_ticks();
        waiting = 1;
    }
}

int settings_file_save(void)
{
    struct values now = current();
    if (same(&now, &saved) || !settings_file_has_disk())
        return 0;
    try_to_save(&now);
    return error ? -1 : 0;
}

const char *settings_file_error(void)
{
    static char message[64];
    if (!error)
        return NULL;
    ksnprintf(message, sizeof(message), "%s: %s", error_path, vfs_error_text(error));
    return message;
}

int settings_file_add_listener(void (*fn)(void))
{
    return listeners_add(&listeners, fn);
}

void settings_file_remove_listener(void (*fn)(void))
{
    listeners_remove(&listeners, fn);
}
