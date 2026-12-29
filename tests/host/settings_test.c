/* Runs the settings file, src/gui/settings_file.c, on the host, with the VFS and a RAM file system
 * in the place of the disk. Each call to that disk can fail, run full or stop halfway, and the
 * file can hold anything: the settings must come back after a restart, no other line may change,
 * and a save that fails must leave the old file. The Settings window, src/apps/settings.c, must say
 * so while it is open. It also asks whether to keep a new resolution, with src/gui/display.c: only
 * one that was kept may get into the file.
 *
 * Each test runs in a process of its own, because the modules have no way to start over. */
#include "apps/settings.h"
#include "drivers/bga.h"
#include "drivers/mouse.h"
#include "drivers/timer.h"
#include "fs/filesystem.h"
#include "fs/ramfs.h"
#include "fs/vfs.h"
#include "gui/clock.h"
#include "gui/display.h"
#include "gui/gfx.h"
#include "gui/icons.h"
#include "gui/settings_file.h"
#include "gui/theme.h"
#include "gui/wallpaper.h"
#include "gui/widget.h"
#include "gui/wm.h"
#include "kernel/heap.h"
#include "kernel/panic.h"
#include "kernel/thread.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define NEW_PATH  "/disk/settings.new"
#define FILE_MAX  4096                          /* the largest file that is read */
#define INTRO     "# The settings of Qwerty OS. Without a line, a setting has its default.\n"
#define DEFAULTS  "theme=light\naccent=blue\nwallpaper=horizon\ndisplay=1024x768\nclock=24\nmouse=5\n"

#define CHECK(ok, ...)                           \
    do {                                         \
        if (!(ok)) {                             \
            printf("      line %d: ", __LINE__); \
            printf(__VA_ARGS__);                 \
            printf("\n");                        \
            exit(1);                             \
        }                                        \
    } while (0)

/* ---------- what the code needs of the kernel ---------- */

static int heap_left = -1;                      /* allocations until it fails, -1: never */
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

void kfree(void *p)
{
    allocations -= p != NULL;
    free(p);
}

void panic(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("      panic: ");
    vprintf(fmt, ap);
    printf("\n");
    exit(1);
}

int parse_uint(const char *s, unsigned *out)    /* as in lib/kstring.c */
{
    unsigned long long v = 0;
    if (!*s)
        return -1;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || (v = v * 10 + (unsigned)(*s - '0')) > UINT32_MAX)
            return -1;
    }
    *out = (unsigned)v;
    return 0;
}

static uint32_t ticks;

uint32_t timer_ticks(void)
{
    return ticks;
}

static int speed = MOUSE_SPEED_DEFAULT;

int mouse_get_speed(void)
{
    return speed;
}

void mouse_set_speed(int s)
{
    CHECK(s >= MOUSE_SPEED_MIN && s <= MOUSE_SPEED_MAX, "mouse speed %d", s);
    speed = s;
}

void gfx_fill(int x, int y, int w, int h, uint32_t color)
{
    (void)x, (void)y, (void)w, (void)h, (void)color;
}

/* The display, which offers these and the ones in between. */
static const struct display_mode offered[] = { { 800, 600 }, { 1024, 768 }, { 1920, 1080 } };
static struct bga_limits limits;                /* none */
static int refused_w;                           /* the adapter takes no mode of this width */
static struct display_mode on_screen;
static int text_mode;

int gfx_detect(void)
{
    return !text_mode;
}

void bga_get_limits(struct bga_limits *out)
{
    *out = limits;
}

enum gfx_result gfx_set_mode(int w, int h)
{
    if (w == refused_w)
        return GFX_REFUSED;
    on_screen = (struct display_mode){ w, h };
    return GFX_OK;
}

int gfx_width(void)
{
    return on_screen.w;
}

int gfx_height(void)
{
    return on_screen.h;
}

/* ---------- the disk ---------- */

static struct filesystem *disk;
static const struct fs_ops *ramfs;
static struct fs_ops failing;

/* The calls that change the disk or read contents. The one with the number fail_at fails, and
 * with fail_all every one after it. */
static int calls, changes, fail_at = -1, fail_all;
static int fail_with = VFS_ERR_NO_MEMORY;
static uint32_t space = UINT32_MAX;             /* bytes that can still be written */

static int fails(void)
{
    int n = calls++;
    return fail_at >= 0 && (n == fail_at || (fail_all && n > fail_at));
}

static int disk_create(struct vnode *dir, const struct vfs_name *name, enum vfs_type type,
                       struct vnode **out)
{
    if (fails())
        return fail_with;
    changes++;
    return ramfs->create(dir, name, type, out);
}

static int disk_remove(struct vnode *dir, struct vnode *node)
{
    if (fails())
        return fail_with;
    changes++;
    return ramfs->remove(dir, node);
}

static int disk_rename(struct vnode *node, struct vnode *from, struct vnode *to,
                       const struct vfs_name *name, struct vnode *replaced)
{
    if (fails())
        return fail_with;
    changes++;
    return ramfs->rename(node, from, to, name, replaced);
}

static int32_t disk_read(struct vnode *node, uint32_t offset, void *buf, uint32_t len)
{
    if (fails()) {
        memset(buf, 'x', len);                  /* what is in buf then has no meaning */
        return fail_with;
    }
    return ramfs->read(node, offset, buf, len);
}

/* One that fails has written half of the bytes, if there is more than one. */
static int32_t disk_write(struct vnode *node, uint32_t offset, const void *buf, uint32_t len)
{
    if (fails())
        len /= 2;
    if (len > space)
        len = space;
    if (len == 0)
        return space == 0 ? VFS_ERR_NO_SPACE : fail_with;
    changes++;
    space -= len;
    return ramfs->write(node, offset, buf, len);
}

static int disk_truncate(struct vnode *node, uint32_t size)
{
    if (fails())
        return fail_with;
    changes++;
    return ramfs->truncate(node, size);
}

static void plug_in(void)
{
    disk = ramfs_create();
    ramfs = disk->ops;
    failing = *ramfs;
    failing.create = disk_create;
    failing.remove = disk_remove;
    failing.rename = disk_rename;
    failing.read = disk_read;
    failing.write = disk_write;
    failing.truncate = disk_truncate;
    disk->ops = &failing;
    CHECK(vfs_mkdir("/disk") == 0 && vfs_mount("/disk", disk) == 0, "no disk");
}

static void works_again(void)
{
    fail_at = -1;
    fail_all = 0;
    space = UINT32_MAX;
    heap_left = -1;
}

static void put_bytes(const char *path, const void *data, uint32_t len)
{
    int fd = vfs_open(path, VFS_WRITE | VFS_CREATE | VFS_TRUNCATE);
    CHECK(fd >= 0 && vfs_write(fd, data, len) == (int32_t)len, "cannot write %s", path);
    vfs_close(fd);
}

static void put_file(const char *text)
{
    put_bytes(SETTINGS_PATH, text, (uint32_t)strlen(text));
}

static char contents[2 * FILE_MAX + 1];

/* Returns the length of the settings file, or an error. */
static int get_file(void)
{
    int fd = vfs_open(SETTINGS_PATH, VFS_READ);
    contents[0] = '\0';
    if (fd < 0)
        return fd;
    int n = vfs_read(fd, contents, sizeof(contents) - 1);
    vfs_close(fd);
    if (n >= 0)
        contents[n] = '\0';
    return n;
}

static void check_file(const char *text)
{
    int n = get_file();
    CHECK(n == (int)strlen(text) && strcmp(contents, text) == 0,
          "the file has %d bytes:\n%s\ninstead of:\n%s", n, contents, text);
}

static void check_no_new_file(void)
{
    struct vfs_stat st;
    CHECK(vfs_stat(NEW_PATH, &st) == VFS_ERR_NOT_FOUND, NEW_PATH " was left behind");
}

/* ---------- the machine ---------- */

/* All the settings, as the desktop would show them. */
struct state {
    int theme, accent, wallpaper, w, h, clock, mouse;
};

static const struct state normal = { THEME_LIGHT, 0, 0, 1024, 768, CLOCK_24H, 5 };

static struct state state_now(void)
{
    return (struct state){ theme_get_mode(),
                           (int)(theme_get_accent() - theme_accents),
                           (int)(wallpaper_get() - wallpapers),
                           on_screen.w,
                           on_screen.h,
                           clock_get_format(),
                           speed };
}

/* Another resolution waits for display_update. */
static void choose_state(struct state s)
{
    theme_set_mode((enum theme_mode)s.theme);
    theme_set_accent(&theme_accents[s.accent]);
    wallpaper_set(&wallpapers[s.wallpaper]);
    clock_set_format((enum clock_format)s.clock);
    mouse_set_speed(s.mouse);
    display_choose((struct display_mode){ s.w, s.h });
}

/* The user keeps the resolution, too. */
static void set_state(struct state s)
{
    choose_state(s);
    display_update();
    display_keep();
}

static void check_state(struct state want)
{
    struct state is = state_now();
    CHECK(memcmp(&is, &want, sizeof(is)) == 0,
          "theme %d, accent %d, wallpaper %d, display %dx%d, clock %d, mouse %d instead of "
          "%d, %d, %d, %dx%d, %d, %d; the file is:\n%s", is.theme, is.accent, is.wallpaper, is.w,
          is.h, is.clock, is.mouse, want.theme, want.accent, want.wallpaper, want.w, want.h,
          want.clock, want.mouse, get_file() >= 0 ? contents : "not there");
}

/* A start with the disk as it is. Everything in memory has its default until the file is read. */
static void start(void)
{
    on_screen = (struct display_mode){ 0, 0 };
    choose_state(normal);
    settings_file_load();
    CHECK(on_screen.w == 0, "the display was switched while loading");
    CHECK(display_start() == !text_mode, "the display did not start");
    settings_file_watch();
}

static struct window window;
static const struct window_class *window_class; /* of the open Settings window, or NULL */

/* What the event loop does in this many ticks. */
static void run(int n)
{
    for (; n > 0; n--) {
        ticks++;
        display_update();
        settings_file_update(SETTINGS_FILE_SETTLE);
        if (ticks % TIMER_HZ == 0 && window_class)
            window_class->every_second(&window);
    }
}

/* Runs until everything must be saved, a second. */
static void settle(void)
{
    run(TIMER_HZ);
}

/* ---------- the Settings window ---------- */

/* What src/apps/settings.c needs of the window manager, the widgets and the mouse. Nothing is
 * drawn; the test looks at what the window sets, and does what the user would. */
static struct widget_panel *widgets;            /* of the window */
static struct widget *last_set;                 /* the last widget with a new text or value */
static int sets;                                /* how often one got one */
static int asked, moved_in, stayed;             /* the calls of these functions */

struct window *wm_create(const struct window_class *cls, const char *title, int x, int y,
                         int content_w, int content_h, void *data)
{
    (void)title, (void)x, (void)y, (void)content_w, (void)content_h;
    window_class = cls;
    window.visible = 1;
    widgets = data;
    return &window;
}

void wm_move_in(struct window *w)
{
    CHECK(w == &window, "another window is moved");
    moved_in++;
}

void wm_stay(struct window *w)
{
    CHECK(w == &window, "another window stays");
    stayed++;
}

void widget_panel_init(struct widget_panel *p, struct window *win)
{
    *p = (struct widget_panel){ .win = win };
}

void widget_panel_ask(struct widget_panel *p, struct widget *safe)
{
    asked += safe != NULL;
    p->safe = safe;
    if (safe)
        p->focus = safe;
}

void widget_focus(struct widget *wd)
{
    wd->panel->focus = wd;
}

static void add(struct widget_panel *p, struct widget *wd, struct widget values)
{
    *wd = values;
    wd->enabled = wd->visible = 1;
    wd->panel = p;
    if (p->last)
        p->last->next = wd;
    else
        p->first = wd;
    p->last = wd;
}

void widget_set_text(struct widget *wd, const char *text)
{
    wd->text = text;
    last_set = wd;
    sets++;
}

void widget_set_value(struct widget *wd, int value)
{
    wd->value = value;
    last_set = wd;
    sets++;
}

void widget_set_style(struct widget *wd, enum widget_style style)
{
    wd->style = style;
}

void widget_set_visible(struct widget *wd, int visible)
{
    wd->visible = visible;
}

void widget_set_enabled(struct widget *wd, int enabled)
{
    wd->enabled = enabled;
}

void widget_on_change(struct widget *wd, widget_fn fn, void *user)
{
    wd->on_change = fn;
    wd->change_user = user;
}

void widget_on_click(struct widget *wd, widget_fn fn, void *user)
{
    wd->on_click = fn;
    wd->click_user = user;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
const uint8_t icon_settings[1];
void wm_invalidate_content(struct window *w, struct rect r) {}
void widget_panel_draw(struct widget_panel *p, struct rect damage) {}
void widget_window_mouse(struct window *w, const struct wm_mouse_event *e) {}
void widget_window_key(struct window *w, int c) {}
int mouse_add_listener(void (*fn)(void)) { return 0; }
void mouse_remove_listener(void (*fn)(void)) {}

void widget_label(struct widget_panel *p, struct widget *wd, int x, int y, int w, const char *text)
{
    add(p, wd, (struct widget){ .kind = WIDGET_LABEL, .text = text });
}

void widget_button(struct widget_panel *p, struct widget *wd, int x, int y, int w, const char *text)
{
    add(p, wd, (struct widget){ .kind = WIDGET_BUTTON, .text = text });
}

void widget_segmented(struct widget_panel *p, struct widget *wd, int x, int y,
                      const char *const *options, int count, int selected)
{
    add(p, wd, (struct widget){ .kind = WIDGET_SEGMENTED, .value = selected });
}

void widget_slider(struct widget_panel *p, struct widget *wd, int x, int y, int w, int min, int max,
                   int value)
{
    add(p, wd, (struct widget){ .kind = WIDGET_SLIDER, .value = value });
}

void widget_list(struct widget_panel *p, struct widget *wd, int x, int y, int w, int rows,
                 const char *const *items, int count, int selected)
{
    add(p, wd, (struct widget){ .kind = WIDGET_LIST, .options = items, .count = count,
                                .value = selected });
}

void widget_accent_swatches(struct widget_panel *p, struct widget *wd, int x, int y, int selected)
{
    add(p, wd, (struct widget){ .kind = WIDGET_SWATCHES, .value = selected });
}
#pragma GCC diagnostic pop

/* The label or button with that text that the window shows now, or NULL. */
static struct widget *shown(const char *text)
{
    for (struct widget *wd = widgets->first; wd; wd = wd->next)
        if (wd->visible && wd->text && strcmp(wd->text, text) == 0)
            return wd;
    return NULL;
}

static void click(const char *text)
{
    struct widget *wd = shown(text);
    CHECK(wd && wd->enabled && wd->on_click, "there is no button %s", text);
    wd->on_click(wd, wd->click_user);
}

/* Finds the list with that item, and the item's index. */
static struct widget *list_with(const char *item, int *index)
{
    for (struct widget *wd = widgets->first; wd; wd = wd->next)
        for (*index = 0; wd->kind == WIDGET_LIST && *index < wd->count; ++*index)
            if (strcmp(wd->options[*index], item) == 0)
                return wd;
    CHECK(0, "no list has %s", item);
    return NULL;
}

/* Chooses an item in the list that has it. */
static void pick(const char *item)
{
    int index;
    struct widget *wd = list_with(item, &index);
    CHECK(wd->visible && wd->enabled, "the list with %s takes no input", item);
    wd->value = index;
    wd->on_change(wd, wd->change_user);
}

static void open_settings(void)
{
    CHECK(settings_app.open() == &window, "no window");
}

static void close_settings(void)
{
    const struct window_class *cls = window_class;
    window_class = NULL;
    cls->destroy(&window);
}

/* ---------- the tests ---------- */

static void test_no_disk(void)
{
    start();
    CHECK(!settings_file_has_disk(), "there is a disk");
    set_state((struct state){ THEME_DARK, 1, 1, 800, 600, CLOCK_12H, 9 });
    settle();
    CHECK(settings_file_save() == 0 && !settings_file_error(), "an error without a disk");
    /* A directory with that name in memory is no disk: it is gone after the restart. */
    CHECK(vfs_mkdir("/disk") == 0, "no directory");
    put_file("mouse=9\n");
    start();
    check_state(normal);
    CHECK(!settings_file_has_disk(), "a directory is taken for a disk");
    theme_set_mode(THEME_DARK);
    settle();
    check_file("mouse=9\n");
}

static void test_first_save(void)
{
    plug_in();
    start();
    settle();
    CHECK(settings_file_has_disk() && !settings_file_error(), "no disk, or an error");
    CHECK(get_file() == VFS_ERR_NOT_FOUND && changes == 0, "a start wrote something");
    theme_set_mode(THEME_DARK);
    settle();
    check_file(INTRO "theme=dark\naccent=blue\nwallpaper=horizon\ndisplay=1024x768\nclock=24\n"
                     "mouse=5\n");
    check_no_new_file();
    CHECK(!settings_file_error(), "%s", settings_file_error());
}

/* Every value of every setting comes back. */
static void test_round_trip(void)
{
    plug_in();
    start();
    for (int i = 0; i < 60; i++) {
        struct state s = { i % 2, i % THEME_NUM_ACCENTS, i / 2 % WALLPAPER_COUNT,
                           offered[i % 3].w, offered[i % 3].h, i / 3 % 2,
                           i % MOUSE_SPEED_MAX + 1 };
        set_state(s);
        settle();
        CHECK(!settings_file_error(), "%s", settings_file_error());
        start();
        check_state(s);
        int before = changes;
        settle();
        CHECK(settings_file_save() == 0 && changes == before, "a start wrote something");
    }
    set_state(normal);
    settle();
    check_file(INTRO DEFAULTS);
}

/* Each line of a file, and what it makes of the settings. */
static void test_reading(void)
{
    static const struct {
        const char *text;
        struct state s;
    } cases[] = {
        { "", { 0, 0, 0, 1024, 768, 0, 5 } },
        { "\n\n\n", { 0, 0, 0, 1024, 768, 0, 5 } },
        { "theme=dark", { 1, 0, 0, 1024, 768, 0, 5 } },
        { "theme=dark\r\nmouse=8\r\n", { 1, 0, 0, 1024, 768, 0, 8 } },
        { "  Theme \t=  DARK \t\n\tMouse=1", { 1, 0, 0, 1024, 768, 0, 1 } },
        { "\xEF\xBB\xBFtheme=dark\nmouse=2\n", { 1, 0, 0, 1024, 768, 0, 2 } },
        { "mouse=2\n\xEF\xBB\xBFtheme=dark\n", { 0, 0, 0, 1024, 768, 0, 2 } },
        /* the last line counts, also if it makes no sense */
        { "mouse=2\nmouse=3\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 3 } },
        { "mouse=2\nmouse=fast\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        /* one line that makes no sense, next to one that does */
        { "theme=drak\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "theme=\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "theme\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "=dark\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "theme==dark\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "theme=dark=light\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "theme=dark light\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "#theme=dark\n# theme=dark\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        /* a comment behind the value needs a space in front of it */
        { "mouse=8 # slow\nclock=12\t#=24 # or so\n", { 0, 0, 0, 1024, 768, 1, 8 } },
        { "mouse=8  #\r\nclock=12 # 24\r\n", { 0, 0, 0, 1024, 768, 1, 8 } },
        { "mouse=8# slow\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "mouse=#8\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "mouse= # 8\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "clock=12\nmouse=8 #", { 0, 0, 0, 1024, 768, 1, 8 } },
        { "clock=12\n # mouse=8\nmouse # =8\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        /* a CR ends a line, with or without a LF */
        { "theme=dark\r# mouse=2\rmouse=8\r", { 1, 0, 0, 1024, 768, 0, 8 } },
        { "theme=dark\rmouse=8 # slow\rclock=12", { 1, 0, 0, 1024, 768, 1, 8 } },
        { "theme=dark\rmouse=8\nclock=12\r\r\n", { 1, 0, 0, 1024, 768, 1, 8 } },
        { "theme dark\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "themes=dark\nthem=dark\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "accent=0\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "clock=13\nmouse=6\n", { 0, 0, 0, 1024, 768, 0, 6 } },
        { "mouse=0\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "mouse=11\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "mouse=-1\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "mouse=4294967298\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=800x600\n", { 0, 0, 0, 800, 600, 0, 5 } },
        { "display=800X600\n", { 0, 0, 0, 800, 600, 0, 5 } },
        { "display=1920x1080\n", { 0, 0, 0, 1920, 1080, 0, 5 } },
        { "display=640x480\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=x\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=800x\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=x600\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=800\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=800x600x32\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=0x0\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=66336x600\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=799x66136\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=4294967295x4294967295\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        /* as long as a value can be, and longer */
        { "display=00000000800x600\n", { 0, 0, 0, 800, 600, 0, 5 } },
        { "display=00000000800x600999\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
        { "display=000000000000800\nclock=12\n", { 0, 0, 0, 1024, 768, 1, 5 } },
    };
    plug_in();
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        put_file(cases[i].text);
        start();
        check_state(cases[i].s);
        CHECK(!settings_file_error(), "%s", settings_file_error());
        int before = changes;
        settle();
        CHECK(changes == before, "a start wrote something");
    }
    /* A byte 0 does not end the word. */
    put_bytes(SETTINGS_PATH, "theme=dark\0er\nclock=12\n", 23);
    start();
    check_state((struct state){ 0, 0, 0, 1024, 768, 1, 5 });
}

/* A save changes the value in the line and nothing else in the file. The change is always from
 * what the file says to the dark theme and mouse speed 7. */
static void test_other_lines(void)
{
    static const struct {
        const char *before, *after;
    } cases[] = {
        { "theme=light\nmouse=5\n", "theme=dark\nmouse=7\n" },
        { "mouse=5", "mouse=7\ntheme=dark\n" },
        { "mouse=5\r\n", "mouse=7\r\ntheme=dark\r\n" },
        { "clock=24\r\nmouse=5", "clock=24\r\nmouse=7\r\ntheme=dark\r\n" },
        { "clock=24\nmouse=5\r\n", "clock=24\nmouse=7\r\ntheme=dark\n" },
        { " Theme =  Light \t\r\n\n\tmouse = 5\n", " Theme =  dark \t\r\n\n\tmouse = 7\n" },
        /* comments behind the value, and what is none */
        { "theme=light\t # mine\nmouse=5 # slow\n", "theme=dark\t # mine\nmouse=7 # slow\n" },
        { "theme=light # mine\r\nmouse=5 #\r\n", "theme=dark # mine\r\nmouse=7 #\r\n" },
        { "theme= # mine\nmouse=fast # 10 # 9\n", "theme=dark # mine\nmouse=7 # 10 # 9\n" },
        { "theme=light# mine # too\nmouse=#5\n", "theme=dark # too\nmouse=7\n" },
        /* CR alone, also in a file with other line ends */
        { "theme=light\r# mine\rmouse=5 # slow\r", "theme=dark\r# mine\rmouse=7 # slow\r" },
        { "# mine\rmouse=5\r", "# mine\rmouse=7\rtheme=dark\r" },
        { "# mine\rmouse=5", "# mine\rmouse=7\rtheme=dark\r" },
        { "# mine\nmouse=5\r", "# mine\nmouse=7\rtheme=dark\n" },
        { "\r", "\rtheme=dark\rmouse=7\r" },
        { "# mine\n\n  # theme=light\nfont=big\nfont=small\nmouse=5\n;end",
          "# mine\n\n  # theme=light\nfont=big\nfont=small\nmouse=7\n;end\ntheme=dark\n" },
        /* of two lines, the one that counts */
        { "theme=light\nmouse=3\ntheme=light\nmouse=2\n",
          "theme=light\nmouse=3\ntheme=dark\nmouse=7\n" },
        /* values of a newer version stay, unless the user chooses another one */
        { "theme=sepia\naccent=gold\ndisplay=3840x2160\nmouse=5\n",
          "theme=dark\naccent=gold\ndisplay=3840x2160\nmouse=7\n" },
        /* the value begins behind the first = */
        { "theme=a=b\nmouse==\n", "theme=dark\nmouse=7\n" },
        /* no value, with spaces and a Windows line end */
        { "theme=\nmouse=  \r\n", "theme=dark\nmouse=7  \r\n" },
        /* the file says it already, in its own spelling */
        { "Theme = Dark\nMOUSE=7\n", "Theme = Dark\nMOUSE=7\n" },
        { "\n", "\ntheme=dark\nmouse=7\n" },
        { "\xEF\xBB\xBFtheme=light\nmouse=5\n", "\xEF\xBB\xBFtheme=dark\nmouse=7\n" },
        /* emptied by hand: as good as none */
        { "", INTRO "theme=dark\naccent=blue\nwallpaper=horizon\ndisplay=1024x768\nclock=24\n"
                    "mouse=7\n" },
    };
    plug_in();
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        put_file(cases[i].before);
        start();
        theme_set_mode(THEME_DARK);
        mouse_set_speed(7);
        settle();
        CHECK(!settings_file_error(), "%s", settings_file_error());
        check_file(cases[i].after);
        check_no_new_file();
    }
}

/* The file is edited or removed while the system runs. */
static void test_edited_meanwhile(void)
{
    plug_in();
    put_file("theme=light\ndisplay=1920x1080\nmouse=5\n");
    start();
    put_file("theme=dark\ndisplay=1920x1080\nmouse=5\nnew=1\n");
    mouse_set_speed(7);
    settle();
    check_file("theme=dark\ndisplay=1920x1080\nmouse=7\nnew=1\n");
    /* It says already what is chosen now, in another spelling. */
    put_file("Theme = DARK\nmouse=7\n");
    int before = changes;
    theme_set_mode(THEME_DARK);
    settle();
    CHECK(changes == before, "it was written for no change");
    theme_set_mode(THEME_LIGHT);
    settle();
    check_file("Theme = light\nmouse=7\n");
    /* Removing it is enough to get rid of the large mode, also if something else changes. */
    put_file("display=1920x1080\n");
    start();
    CHECK(vfs_unlink(SETTINGS_PATH) == 0, "cannot remove it");
    mouse_set_speed(8);
    settle();
    start();
    check_state((struct state){ 0, 0, 0, 1024, 768, 0, 8 });
    /* So is removing the line. */
    put_file("display=1920x1080\nmouse=8\n");
    start();
    put_file("mouse=8\n");
    mouse_set_speed(9);
    settle();
    check_file("mouse=9\n");
}

/* The adapter does not offer the mode of the file: the line stays, until another is chosen. */
static void test_mode_not_offered(void)
{
    plug_in();
    put_file("display=1920x1080\nclock=24\n");
    limits.width = 1024;
    start();
    check_state(normal);
    settle();
    CHECK(settings_file_save() == 0, "cannot save");
    clock_set_format(CLOCK_12H);
    settle();
    check_file("display=1920x1080\nclock=12\n");
    limits.width = 0;
    start();
    check_state((struct state){ 0, 0, 0, 1920, 1080, 1, 5 });
    limits.width = 1024;
    start();
    display_choose((struct display_mode){ 800, 600 });
    display_update();
    settle();
    check_file("display=1920x1080\nclock=12\n");
    display_go_back();
    settle();
    CHECK(on_screen.w == 1024, "it did not go back");
    check_file("display=1920x1080\nclock=12\n");
    display_choose((struct display_mode){ 800, 600 });
    display_update();
    display_keep();
    settle();
    check_file("display=800x600\nclock=12\n");
}

/* Without the desktop, a setting is saved as soon as the command is done, and the resolution in
 * the file stays. */
static void test_text_mode(void)
{
    plug_in();
    put_file("display=1920x1080\nclock=24\n");
    text_mode = 1;
    start();
    settings_file_update(0);
    CHECK(settings_file_save() == 0, "cannot save");
    check_file("display=1920x1080\nclock=24\n");
    clock_set_format(CLOCK_12H);
    settings_file_update(0);
    check_file("display=1920x1080\nclock=12\n");
}

/* When it is written: once, after the last of many changes, and not later than a second. */
static void test_when(void)
{
    plug_in();
    ticks = UINT32_MAX - 40;                    /* the counter starts over during the test */
    start();
    settle();
    ticks = UINT32_MAX - 40;
    for (int i = 0; i < 30; i++) {              /* a slider, dragged for 3 seconds */
        mouse_set_speed(i % MOUSE_SPEED_MAX + 1);
        run(TIMER_HZ / 10);
    }
    CHECK(changes == 0, "it was written during the drag");
    theme_set_mode(THEME_DARK);
    run(1);
    run(SETTINGS_FILE_SETTLE - 1);
    CHECK(changes == 0, "it was written before the settings settled");
    run(TIMER_HZ - SETTINGS_FILE_SETTLE);
    CHECK(changes > 0, "it was not written within a second");
    int before = changes, read = calls;
    run(10 * TIMER_HZ);
    CHECK(settings_file_save() == 0 && changes == before && calls == read,
          "the disk was used again without a change");

    /* There and back: nothing to write. */
    theme_set_mode(THEME_LIGHT);
    run(10);
    theme_set_mode(THEME_DARK);
    settle();
    CHECK(changes == before, "it was written for no change");

    /* Off at once. */
    theme_set_mode(THEME_LIGHT);
    CHECK(settings_file_save() == 0, "cannot save");
    CHECK(changes > before, "it was not written before the end");
    before = changes;
    settle();
    CHECK(changes == before, "it was written twice");
    start();
    check_state((struct state){ 0, 0, 0, 1024, 768, 0, 10 });
}

static int told;

static void listener(void)
{
    told++;
}

/* Each call to the disk fails in turn, alone or with all that follow, and so does each
 * allocation. The file is the old one or the new one, never anything else, and Settings knows
 * which. */
static void test_failures(void)
{
    static const char *const old[] = { "theme=light\nfont=big\n", NULL };
    plug_in();
    CHECK(settings_file_add_listener(listener) == 0, "no listener");
    for (int kind = 0; kind < 6; kind++) {
        const char *before = old[kind % 2];
        int worked = 0;
        for (int n = 0; !worked; n++) {
            CHECK(n < 100, "it never works");
            works_again();
            vfs_unlink(SETTINGS_PATH);
            vfs_unlink(NEW_PATH);
            if (before)
                put_file(before);
            start();
            int in_use = allocations;
            theme_set_mode(THEME_DARK);
            calls = told = 0;
            if (kind < 4) {
                fail_at = n;
                fail_all = kind >= 2;
            } else {
                heap_left = n;
            }
            settle();
            CHECK(told == 1, "Settings was told %d times", told);
            int tried = calls;
            const char *why = settings_file_error();
            run(100 * TIMER_HZ);
            CHECK(calls == tried && told == 1, "it tries again and again");
            CHECK(theme_get_mode() == THEME_DARK, "the choice is gone");
            worked = kind < 4 ? calls <= n : heap_left > 0;

            int left = heap_left;
            fail_at = heap_left = -1;
            int is = get_file();
            if (why) {
                CHECK(before ? strcmp(contents, before) == 0 : is == VFS_ERR_NOT_FOUND,
                      "kind %d, call %d: it failed (%s), and the file is:\n%s", kind, n, why,
                      contents);
            } else {
                CHECK(strstr(contents, "theme=dark\n") && (!before || strstr(contents, "font=big\n")),
                      "kind %d, call %d: it did not fail, and the file is:\n%s", kind, n, contents);
                check_no_new_file();
            }
            CHECK(!worked || !why, "nothing failed, and it says: %s", why);
            heap_left = left;

            /* Once more at the end, and then it is fine. */
            works_again();
            CHECK(settings_file_save() == 0 && !settings_file_error(), "it does not recover");
            start();
            CHECK(theme_get_mode() == THEME_DARK, "it was not saved in the end");
            check_no_new_file();
            CHECK(allocations <= in_use + 4, "%d allocations instead of %d", allocations, in_use);
        }
    }
}

/* A failed save is tried again with the next change, which saves both. */
static void test_next_change(void)
{
    plug_in();
    put_file("theme=light\nclock=24\n");
    start();
    space = 0;
    theme_set_mode(THEME_DARK);
    settle();
    CHECK(settings_file_error() && settings_file_save() != 0, "a full disk is no error");
    CHECK(strcmp(settings_file_error(), SETTINGS_PATH ": the disk is full") == 0, "it says: %s",
          settings_file_error());
    check_file("theme=light\nclock=24\n");
    works_again();
    clock_set_format(CLOCK_12H);
    settle();
    CHECK(!settings_file_error(), "%s", settings_file_error());
    check_file("theme=dark\nclock=12\n");
}

/* "cp -r /disk" in the shell's thread: it is saved as soon as that is over, without another
 * change. */
static void test_disk_in_use(void)
{
    static const struct thread shell;
    plug_in();
    put_file("theme=light\n");
    start();
    CHECK(vfs_keep("/disk", &shell) == 0, "cannot keep the disk");
    theme_set_mode(THEME_DARK);
    settle();
    CHECK(settings_file_error(), "it was saved while the disk was in use");
    CHECK(strcmp(settings_file_error(), NEW_PATH ": a command is still using it") == 0,
          "it says: %s", settings_file_error());
    run(5 * TIMER_HZ);
    CHECK(settings_file_error(), "it was saved while the disk was in use");
    vfs_let_go(&shell);
    run(TIMER_HZ);
    CHECK(!settings_file_error(), "%s", settings_file_error());
    check_file("theme=dark\n");
}

/* A disk with room for some of the bytes. */
static void test_full(void)
{
    plug_in();
    put_file("theme=light\nfont=big\n");
    start();
    for (uint32_t room = 0; room < 20; room++) {
        space = room;
        theme_set_mode(room % 2 ? THEME_LIGHT : THEME_DARK);
        mouse_set_speed((int)room % MOUSE_SPEED_MAX + 1);
        settle();
        CHECK(settings_file_error(), "%u bytes are enough", room);
        check_file("theme=light\nfont=big\n");
        check_no_new_file();
    }
}

/* The file is there, but it cannot be read: nothing may take its place. */
static void test_cannot_read(void)
{
    static char large[FILE_MAX + 1];
    plug_in();

    memset(large, '\n', sizeof(large));
    memcpy(large, "theme=dark\n", 11);
    put_bytes(SETTINGS_PATH, large, sizeof(large));
    start();
    check_state(normal);
    CHECK(settings_file_error(), "a file that is too large is no error");
    mouse_set_speed(7);
    settle();
    CHECK(settings_file_error(), "a file that is too large is no error");
    CHECK(get_file() == FILE_MAX + 1 && memcmp(contents, large, sizeof(large)) == 0,
          "the large file changed");

    /* The largest one is read, and changed as long as it does not grow. */
    put_bytes(SETTINGS_PATH, large, FILE_MAX);
    start();
    CHECK(theme_get_mode() == THEME_DARK && !settings_file_error(), "4096 bytes are too many");
    mouse_set_speed(7);
    settle();
    CHECK(settings_file_error() && get_file() == FILE_MAX, "it grew");
    check_no_new_file();
    mouse_set_speed(5);
    theme_set_mode(THEME_LIGHT);                /* one byte more */
    settle();
    CHECK(settings_file_error() && get_file() == FILE_MAX, "it grew");
    put_bytes(SETTINGS_PATH, large, FILE_MAX - 1);
    theme_set_mode(THEME_DARK);
    settle();
    theme_set_mode(THEME_LIGHT);
    settle();
    CHECK(!settings_file_error() && get_file() == FILE_MAX, "it does not take the last byte");

    put_file("theme=dark\n");
    calls = 0;
    fail_at = 0;
    start();
    check_state(normal);
    CHECK(settings_file_error(), "a read error is no error");
    calls = 0;
    mouse_set_speed(7);
    settle();
    CHECK(settings_file_error(), "a read error is no error");
    works_again();
    check_file("theme=dark\n");

    CHECK(vfs_unlink(SETTINGS_PATH) == 0 && vfs_mkdir(SETTINGS_PATH) == 0, "no directory");
    start();
    check_state(normal);
    CHECK(settings_file_error(), "a directory is no error");
    mouse_set_speed(7);
    settle();
    struct vfs_stat st;
    CHECK(settings_file_error() && vfs_stat(SETTINGS_PATH, &st) == 0 && st.type == VFS_DIR,
          "the directory is gone");
    CHECK(vfs_rmdir(SETTINGS_PATH) == 0, "the directory is in use, or something is in it");
}

/* The name for the new file is taken. */
static void test_new_file_there(void)
{
    plug_in();
    put_file("theme=light\n");
    static const char left_behind[] = "a longer file, from a save that was cut off\n";
    put_bytes(NEW_PATH, left_behind, sizeof(left_behind) - 1);
    start();
    theme_set_mode(THEME_DARK);
    settle();
    CHECK(!settings_file_error(), "%s", settings_file_error());
    check_file("theme=dark\n");
    check_no_new_file();

    struct vfs_stat st;
    CHECK(vfs_mkdir(NEW_PATH) == 0, "no directory");
    theme_set_mode(THEME_LIGHT);
    settle();
    CHECK(settings_file_error(), "a directory is no error");
    CHECK(strcmp(settings_file_error(), NEW_PATH ": is a directory") == 0, "it says: %s",
          settings_file_error());
    check_file("theme=dark\n");
    CHECK(vfs_stat(NEW_PATH, &st) == 0 && st.type == VFS_DIR, "the directory is gone");

    /* What fails next may be the settings file: the message names that one then. */
    CHECK(vfs_rmdir(NEW_PATH) == 0, "the directory is in use");
    space = 0;
    mouse_set_speed(7);
    settle();
    CHECK(settings_file_error() &&
              strcmp(settings_file_error(), SETTINGS_PATH ": the disk is full") == 0,
          "it says: %s", settings_file_error());
}

static void check_note(const char *text, enum widget_style style)
{
    CHECK(last_set && last_set->text, "no text was set last");
    CHECK(strcmp(last_set->text, text) == 0 && last_set->style == style,
          "the last text is \"%s\", in style %d", last_set->text, (int)last_set->style);
}

/* The open window says at once why a save failed, as dark as any text, and when it works again. A
 * closed one is not touched any more. */
static void test_window(void)
{
    static const char fine[] = "Changes apply at once and are saved in " SETTINGS_PATH ".";
    plug_in();
    start();
    open_settings();
    check_note(fine, WIDGET_MUTED);
    CHECK(vfs_mkdir(NEW_PATH) == 0, "no directory");
    theme_set_mode(THEME_DARK);
    settle();
    check_note("Not saved. " NEW_PATH ": is a directory.", WIDGET_NORMAL);
    CHECK(vfs_rmdir(NEW_PATH) == 0, "the directory is in use");
    theme_set_mode(THEME_LIGHT);
    settle();
    check_note(fine, WIDGET_MUTED);

    close_settings();
    last_set = NULL;
    theme_set_mode(THEME_DARK);
    settle();
    CHECK(!settings_file_error() && !last_set, "the closed window still follows");
}

/* ---------- the question about a new resolution ---------- */

static const char asks[] = "Keep this resolution?";

/* The window asks, with this line for where it goes back to and when, and takes no other page. */
static void check_question(const char *going_back)
{
    int i;
    CHECK(shown(asks) && shown("Keep") && shown("Go back") && shown("Going back to"),
          "a part of the question is missing");
    CHECK(shown(going_back), "it does not say \"%s\"", going_back);
    CHECK(widgets->safe == shown("Go back") && widgets->focus == widgets->safe,
          "the safe answer is another one");
    CHECK(shown("Display") && !shown("Mouse"), "another page is open");
    struct widget *pages = list_with("Display", &i);
    CHECK(pages->value == i && !pages->enabled, "the list of pages is on, or shows another page");
}

/* It is over, and this is the resolution now. */
static void check_no_question(const char *mode)
{
    int i;
    CHECK(!shown(asks) && !shown("Keep") && !shown("Go back") && !shown("Going back to"),
          "a part of the question is still there");
    CHECK(!widgets->safe && list_with("Display", &i)->enabled, "the window waits for an answer");
    CHECK(widgets->focus == list_with(mode, &i) && widgets->focus->value == i,
          "the focus is not on %s", mode);
}

/* The file has every setting, so that a save adds no line. */
static void open_display_page(const char *file)
{
    put_file(file);
    start();
    open_settings();
    pick("Display");
    CHECK(!shown(asks), "it asks before there is a new resolution");
}

/* Chooses a resolution that works; the desktop is in 1024x768. */
static void pick_mode(const char *mode)
{
    int asked_before = asked, moved_before = moved_in;
    pick(mode);
    run(1);
    check_question("1024x768 in 15 s");
    CHECK(asked == asked_before + 1 && moved_in == moved_before + 1,
          "it was asked %d times, and the window moved in %d times", asked - asked_before,
          moved_in - moved_before);
}

/* Only the answer Keep gets a resolution into the file. */
static void test_keep(void)
{
    plug_in();
    open_display_page("display=1024x768\nmouse=5\n");
    pick_mode("800x600");
    int before = changes;
    settle();
    CHECK(settings_file_save() == 0 && changes == before, "it was saved without an answer");
    mouse_set_speed(7);                         /* the other settings are saved as always */
    settle();
    check_file("display=1024x768\nmouse=7\n");
    CHECK(stayed == 0, "the window stays before the answer");
    click("Keep");
    check_no_question("800x600");
    CHECK(stayed == 1, "the next question can start over the edge");
    settle();
    check_file("display=800x600\nmouse=7\n");
    run(20 * TIMER_HZ);
    CHECK(on_screen.w == 800, "it went back");
    start();
    check_state((struct state){ 0, 0, 0, 800, 600, 0, 7 });
}

/* Everything else goes back, and nothing is written. */
static void test_not_kept(void)
{
    enum { BUTTON, ESCAPE, CLOSE, MINIMIZE, TIME, OLD_ONE, WAYS };
    plug_in();
    open_display_page("display=1024x768\nmouse=5\n");
    int before = changes;
    for (int way = 0; way < WAYS; way++) {
        pick_mode("800x600");
        run(2 * TIMER_HZ);
        CHECK(on_screen.w == 800, "way %d: it went back by itself", way);
        switch (way) {
        case BUTTON:   click("Go back"); break;
        case ESCAPE:   window_class->key(&window, 0x1B); break;
        case CLOSE:    close_settings(); break;
        case MINIMIZE: window.visible = 0; run(TIMER_HZ); break;
        case TIME:     run(13 * TIMER_HZ - 1); break;
        case OLD_ONE:  pick("1024x768"); break;
        }
        run(1);
        CHECK(on_screen.w == 1024, "way %d: it did not go back", way);
        window.visible = 1;
        if (way == CLOSE) {
            open_settings();
            CHECK(!shown(asks), "it asks again");
            pick("Display");
        } else {
            check_no_question("1024x768");
        }
        settle();
        CHECK(settings_file_save() == 0 && changes == before, "way %d: it was saved", way);
        CHECK(stayed == 0, "way %d: the window does not go back", way);
    }
    check_file("display=1024x768\nmouse=5\n");
}

/* The shell's halt saves what is not saved yet, but not the resolution. */
static void test_end_without_answer(void)
{
    plug_in();
    open_display_page("theme=light\ndisplay=1024x768\n");
    pick_mode("1920x1080");
    theme_set_mode(THEME_DARK);
    CHECK(settings_file_save() == 0, "cannot save");
    check_file("theme=dark\ndisplay=1024x768\n");
    start();
    check_state((struct state){ 1, 0, 0, 1024, 768, 0, 5 });
}

/* A new choice is a new question, and the way back stays the same. */
static void test_choice_while_asking(void)
{
    plug_in();
    open_display_page("display=1024x768\n");
    pick_mode("800x600");
    run(5 * TIMER_HZ);
    pick_mode("1280x720");
    refused_w = 1920;
    pick("1920x1080");
    run(1);
    check_question("1024x768 in 15 s");
    CHECK(shown("The display does not support 1920x1080."), "it does not say why");
    click("Keep");
    check_no_question("1280x720");
    settle();
    check_file("display=1280x720\n");
}

static void test_failed_switches(void)
{
    plug_in();
    open_display_page("display=1024x768\n");
    int before = changes;
    refused_w = 1920;
    pick("1920x1080");
    run(1);
    CHECK(!shown(asks), "it asks about one that is not there");
    CHECK(shown("The display does not support 1920x1080."), "it does not say why");

    pick_mode("800x600");
    refused_w = 1024;
    click("Go back");
    run(1);
    check_no_question("800x600");
    CHECK(shown("The display does not support 1024x768."), "it does not say why");
    settle();
    CHECK(settings_file_save() == 0 && changes == before, "nobody kept it, and it was saved");
    refused_w = 0;
    pick("1024x768");
    run(1);
    check_no_question("1024x768");
    CHECK(!display_error(), "%s", display_error());
}

/* Only the line with the seconds changes, once a second, and nothing does without a question. */
static void test_countdown(void)
{
    plug_in();
    open_display_page("display=1024x768\n");
    int before = sets;
    run(5 * TIMER_HZ);
    CHECK(sets == before, "something is repainted without a question");
    run(TIMER_HZ - (int)(ticks % TIMER_HZ));    /* a second begins */
    pick_mode("800x600");
    for (int left = 14; left > 0; left--) {
        char line[32];
        before = sets;
        run(TIMER_HZ);
        snprintf(line, sizeof(line), "1024x768 in %d s", left + 1);
        CHECK(sets == before + 1 && strcmp(last_set->text, line) == 0,
              "%d texts were set, the last is \"%s\" instead of \"%s\"", sets - before,
              last_set->text, line);
    }
    /* That would take the focus away, and Keep would take no click for a while. */
    CHECK(asked == 1 && moved_in == 1, "it asked %d times", asked);
}

/* The resolution is on trial without the window, or while it shows something else. */
static void test_window_comes_later(void)
{
    plug_in();
    put_file("display=1024x768\n");
    start();
    display_choose((struct display_mode){ 800, 600 });
    run(15 * TIMER_HZ);
    CHECK(on_screen.w == 800, "it went back too early");
    run(1);
    CHECK(on_screen.w == 1024, "it does not go back without the window");

    display_choose((struct display_mode){ 800, 600 });
    run(1);
    open_settings();
    check_question("1024x768 in 15 s");
    click("Go back");
    run(1);
    check_no_question("1024x768");

    pick("800x600");
    pick("Mouse");                              /* in the same event, before the switch */
    CHECK(!shown("Display"), "the page did not change");
    run(1);
    check_question("1024x768 in 15 s");
}

/* ---------- random files ---------- */

static uint32_t seed;

static uint32_t random_below(uint32_t n)
{
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) % n;
}

/* A line for the file, and which setting it is for, or -1. value is what it says, or -1 if that
 * makes no sense. A save leaves the comment behind it alone. */
struct line {
    char text[48];
    const char *comment;
    int setting, value;
};

static const char *const names[] = { "theme", "accent", "wallpaper", "display", "clock", "mouse" };

/* The words for a setting's values. */
static int word_for(int setting, int value, char *out, size_t size)
{
    static const char *const modes[] = { "800x600", "1024x768", "1920x1080" };
    static const int counts[] = { 2, THEME_NUM_ACCENTS, WALLPAPER_COUNT, 3, 2, 10 };
    if (value >= counts[setting])
        return 0;
    switch (setting) {
    case 0: snprintf(out, size, "%s", value ? "dark" : "light"); break;
    case 1: snprintf(out, size, "%s", theme_accents[value].name); break;
    case 2: snprintf(out, size, "%s", wallpapers[value].name); break;
    case 3: snprintf(out, size, "%s", modes[value]); break;
    case 4: snprintf(out, size, "%s", value ? "12" : "24"); break;
    default: snprintf(out, size, "%d", value + 1); break;
    }
    return 1;
}

static void set_one(struct state *s, int setting, int value)
{
    switch (setting) {
    case 0: s->theme = value; break;
    case 1: s->accent = value; break;
    case 2: s->wallpaper = value; break;
    case 3: s->w = offered[value].w; s->h = offered[value].h; break;
    case 4: s->clock = value; break;
    default: s->mouse = value + 1; break;
    }
}

static struct line random_line(void)
{
    static const char *const others[] = { "", "# a comment", "=", "font=big", "themes=dark",
                                          "theme", "\x01\x02\xFF\xFE", "a=b=c", "#mouse=2",
                                          "theme dark" };
    static const char *const spaces[] = { "", "", "", " ", "\t", "  " };
    static const char *const wrong[] = { "", "x", "-1", "darkk", "0", "99999999999", "1 2", "=" };
    static const char *const comments[] = { "", "", "", " # 5", "\t#", " #=dark # 1" };
    struct line l = { "", "", -1, -1 };
    char word[24];
    if (random_below(3) == 0) {
        snprintf(l.text, sizeof(l.text), "%s", others[random_below(10)]);
        return l;
    }
    l.setting = (int)random_below(6);
    l.value = (int)random_below(12);
    if (!word_for(l.setting, l.value, word, sizeof(word))) {
        l.value = -1;
        snprintf(word, sizeof(word), "%s", wrong[random_below(8)]);
    }
    l.comment = comments[random_below(6)];
    if (random_below(20) == 0) {                /* no space in front of it: not a comment */
        l.value = -1;
        strcat(word, "#");
    }
    snprintf(l.text, sizeof(l.text), "%s%s%s=%s%s%s%s", spaces[random_below(6)], names[l.setting],
             spaces[random_below(6)], spaces[random_below(6)], word, spaces[random_below(6)],
             l.comment);
    return l;
}

/* Files of random lines, each change saved and read back. The test knows what each line means,
 * and that only the lines of what changed may be other ones afterwards. */
static void test_random_lines(void)
{
    plug_in();
    for (seed = 1; seed < 4000000000u; seed += 400000) {
        struct line lines[12];
        char file[1024] = "";
        int count = (int)random_below(12), last[6] = { -1, -1, -1, -1, -1, -1 };
        static const char *const ends[] = { "\n", "\r\n", "\r" };
        const char *end = ends[random_below(3)];
        struct state want = normal;
        uint32_t again = seed;
        for (int i = 0; i < count; i++) {
            lines[i] = random_line();
            strcat(strcat(file, lines[i].text), end);
            if (lines[i].setting >= 0)
                last[lines[i].setting] = i;
        }
        for (int s = 0; s < 6; s++)
            if (last[s] >= 0 && lines[last[s]].value >= 0)
                set_one(&want, s, lines[last[s]].value);
        put_file(file);
        start();
        check_state(want);

        int s = (int)random_below(6), value = (int)random_below(2);
        struct state changed = want;
        set_one(&changed, s, value);
        int differs = memcmp(&changed, &want, sizeof(want)) != 0;
        set_state(changed);
        settle();
        CHECK(!settings_file_error(), "%s", settings_file_error());
        check_no_new_file();
        get_file();
        if (!differs)
            CHECK(strcmp(contents, file) == 0, "seed %u: changed for nothing:\n%s", again, contents);
        /* Every line but the one that counts for s is where it was. */
        const char *at = contents;
        for (int i = 0; count > 0 && i < count; i++) {
            const char *stop = strstr(at, end);
            CHECK(stop, "seed %u: line %d is missing in:\n%s", again, i, contents);
            size_t len = (size_t)(stop - at);
            CHECK(i == last[s] || (len == strlen(lines[i].text) && !memcmp(at, lines[i].text, len)),
                  "seed %u: line %d changed in:\n%s", again, i, contents);
            size_t tail = strlen(lines[i].comment);
            CHECK(len >= tail && memcmp(stop - tail, lines[i].comment, tail) == 0,
                  "seed %u: the comment in line %d changed in:\n%s", again, i, contents);
            at = stop + strlen(end);
        }
        CHECK(count == 0 || *at == '\0' || (differs && last[s] < 0),
              "seed %u: more lines than needed in:\n%s", again, contents);
        start();
        check_state(changed);
        seed = again;
    }
}

static int count_lines(const char *data, int size)
{
    int n = 0;
    for (int i = 0; i < size; i++)
        n += data[i] == '\n' || (data[i] == '\r' && (i + 1 == size || data[i + 1] != '\n'));
    return n;
}

/* Files of random bytes, some of them with pieces that could be lines. No line goes, and what is
 * saved comes back. */
static void test_random_bytes(void)
{
    static const char *const pieces[] = { "theme=", "dark", "\n", "=", "display=", "1920x1080",
                                          "mouse", "accent=red", "\r\n", " ", "clock=12\n", "\0",
                                          "\r", " #" };
    static char file[FILE_MAX];
    plug_in();
    for (uint32_t round = 0; round < 20000; round++) {
        seed = round * 7919 + 1;
        uint32_t size = random_below(round % 50 ? 200 : FILE_MAX - 100), n = 0;
        while (n < size) {
            const char *p = pieces[random_below(14)];
            size_t len = *p ? strlen(p) : 1;
            if (random_below(3) && n + len <= size) {
                memcpy(file + n, p, len);
                n += (uint32_t)len;
            } else {
                file[n++] = (char)random_below(256);
            }
        }
        put_bytes(SETTINGS_PATH, file, size);
        start();
        struct state s = state_now();
        s.theme = !s.theme;
        s.wallpaper = (s.wallpaper + 1) % WALLPAPER_COUNT;
        s.mouse = s.mouse % MOUSE_SPEED_MAX + 1;
        set_state(s);
        settle();
        CHECK(!settings_file_error(), "round %u: %s", round, settings_file_error());
        start();
        check_state(s);
        int now = count_lines(contents, get_file()), before = count_lines(file, (int)size);
        CHECK(now >= before && (size == 0 || now <= before + 4), "round %u: %d lines instead of %d",
              round, now, before);
    }
}

/* ---------- running them ---------- */

static const struct {
    const char *name;
    void (*run)(void);
} tests[] = {
    { "no disk", test_no_disk },
    { "the first save", test_first_save },
    { "every value comes back after a restart", test_round_trip },
    { "each line is checked by itself", test_reading },
    { "a save changes nothing but the values", test_other_lines },
    { "a file that is edited or removed meanwhile", test_edited_meanwhile },
    { "a resolution that is not offered stays in the file", test_mode_not_offered },
    { "without the desktop", test_text_mode },
    { "when it is saved", test_when },
    { "every call to the disk and every allocation fails", test_failures },
    { "after a failure, the next change saves everything", test_next_change },
    { "a command uses the disk", test_disk_in_use },
    { "a full disk", test_full },
    { "a file that cannot be read is never replaced", test_cannot_read },
    { "the name for the new file is taken", test_new_file_there },
    { "the Settings window says why it was not saved", test_window },
    { "a new resolution is saved when the user keeps it", test_keep },
    { "every other answer goes back, and saves nothing", test_not_kept },
    { "the session ends before the answer", test_end_without_answer },
    { "another resolution instead of an answer", test_choice_while_asking },
    { "switches that fail, there and back", test_failed_switches },
    { "the seconds that are left", test_countdown },
    { "a new resolution without the Settings window", test_window_comes_later },
    { "random lines", test_random_lines },
    { "random bytes", test_random_bytes },
};

int main(void)
{
    int failed = 0;
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        fflush(stdout);
        pid_t child = fork();
        if (child == 0) {
            CHECK(vfs_mount("/", ramfs_create()) == 0, "no root");
            tests[i].run();
            fflush(stdout);
            _exit(0);
        }
        int status = 1;
        waitpid(child, &status, 0);
        printf("%s  %s\n", status == 0 ? "ok  " : "FAIL", tests[i].name);
        failed += status != 0;
    }
    if (failed)
        printf("settings_test: %d of the tests failed\n", failed);
    return failed != 0;
}
