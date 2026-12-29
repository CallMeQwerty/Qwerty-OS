/* Runs the window manager, src/gui/wm.c, and the drawing, src/gui/gfx.c, on the host, with windows
 * that show a picture (wm_set_picture) and one that draws itself. They are opened, moved, resized,
 * hidden and closed at random, and get new pictures and new pixels. After each step only the damage
 * is repainted, and then every pixel on the screen must be the one that a simple model finds: the
 * top window there, and what it shows. The sanitizer notices a read outside a picture. */
#include "drivers/bga.h"
#include "drivers/timer.h"
#include "gui/desktop.h"
#include "gui/gfx.h"
#include "gui/taskbar.h"
#include "gui/theme.h"
#include "gui/wm.h"
#include "kernel/heap.h"
#include "kernel/panic.h"
#include "kernel/thread.h"
#include "kernel/vmm.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(ok, ...)                           \
    do {                                         \
        if (!(ok)) {                             \
            printf("FAIL  line %d: ", __LINE__); \
            printf(__VA_ARGS__);                 \
            printf("\n");                        \
            exit(1);                             \
        }                                        \
    } while (0)

#define SCREEN_W  320
#define SCREEN_H  240
#define TASKBAR_H 20
#define WINDOWS   5
#define STEPS     1000

#define DESKTOP_COLOR 0x00102030u
#define TASKBAR_COLOR 0x00405060u

/* ---------- what the code needs of the kernel ---------- */

static uint32_t screen[SCREEN_W * SCREEN_H];
static int allocations;

void *kmalloc(size_t size)
{
    allocations++;
    return malloc(size);
}

void *kzalloc(size_t size)
{
    allocations++;
    return calloc(1, size);
}

void *krealloc(void *p, size_t size)
{
    return realloc(p, size);
}

void kfree(void *p)
{
    allocations -= p != NULL;
    free(p);
}

int bga_detect(void)
{
    return 1;
}

int bga_set_mode(int width, int height, int bpp)
{
    return width == SCREEN_W && height == SCREEN_H && bpp == 32;
}

int bga_virtual_width(void)
{
    return SCREEN_W;
}

uint32_t bga_framebuffer(void)
{
    return 0xFD000000u;
}

uintptr_t vmm_map_device(uint32_t phys, uint32_t bytes)
{
    (void)phys;
    return bytes <= sizeof(screen) ? (uintptr_t)screen : 0;
}

uint32_t timer_ticks(void)
{
    return 0;
}

int keyboard_repeated(void)
{
    return 0;
}

int thread_is_main(void)
{
    return 1;
}

struct thread *thread_current(void)
{
    return NULL;
}

int panic_active(void)
{
    return 0;
}

void panic(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("FAIL  panic: ");
    vprintf(fmt, ap);
    printf("\n");
    exit(1);
}

struct rect taskbar_rect(void)
{
    return rect_make(0, SCREEN_H - TASKBAR_H, SCREEN_W, TASKBAR_H);
}

struct rect desktop_rect(void)
{
    return rect_make(0, 0, SCREEN_W, SCREEN_H - TASKBAR_H);
}

void desktop_draw(struct rect r)
{
    gfx_fill(r.x, r.y, r.w, r.h, DESKTOP_COLOR);
}

void taskbar_draw(void)
{
    struct rect r = taskbar_rect();
    gfx_fill(r.x, r.y, r.w, r.h, TASKBAR_COLOR);
}

void taskbar_mouse(const struct wm_mouse_event *e)
{
    (void)e;
}

void taskbar_forget(const struct window *w)
{
    (void)w;
}

/* ---------- the windows ---------- */

static uint32_t seed;

/* A random number from 0 to n - 1. */
static int below(int n)
{
    seed = seed * 1103515245u + 12345u;
    return (int)((seed >> 8) % (uint32_t)n);
}

/* What the window that draws itself has at (x, y): only on a part of it, so that the surface color
 * has to be there before. */
static int drawn(int x, int y)
{
    return (x + y) % 16 == 0;
}

static uint32_t drawn_color(int x, int y)
{
    return 0x00800000u + (uint32_t)(y * 1000 + x);
}

static void draw(struct window *w, struct rect damage)
{
    (void)w;
    for (int y = damage.y; y < damage.y + damage.h; y++)
        for (int x = damage.x; x < damage.x + damage.w; x++)
            if (drawn(x, y))
                gfx_fill(x, y, 1, 1, drawn_color(x, y));
}

static const struct window_class draws = { .draw = draw };
static const struct window_class shows = { .draw = NULL };

static struct window *windows[WINDOWS];

static void new_picture(struct window *w)
{
    static uint32_t color;
    int pw = 1 + below(260), ph = 1 + below(200);
    uint32_t *pixels = kmalloc((size_t)(pw * ph) * 4);
    for (int i = 0; i < pw * ph; i++)
        pixels[i] = 0x00C00000u + color++ % 0x100000u;
    wm_set_picture(w, pixels, pw, ph);
}

/* The program shows a part of its picture that is finished, perhaps outside the window. */
static void new_pixels(struct window *w)
{
    struct rect r = rect_make(below(w->picture_w), below(w->picture_h), 1 + below(60),
                              1 + below(60));
    r = rect_intersect(r, rect_make(0, 0, w->picture_w, w->picture_h));
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++)
            w->picture[y * w->picture_w + x] ^= 0x000FFFFFu;
    wm_invalidate_content(w, r);
}

static const char *step(void)
{
    int i = below(WINDOWS);
    struct window *w = windows[i];
    if (!w) {
        w = windows[i] = wm_create(i ? &shows : &draws, "", below(SCREEN_W), below(SCREEN_H),
                                   WM_MIN_W + below(120), WM_MIN_H + below(120), NULL);
        CHECK(w, "no window");
        if (i && below(4))                      /* a few have none yet */
            new_picture(w);
        return "open";
    }
    switch (below(12)) {
    case 0:
        windows[i] = NULL;
        wm_destroy(w);
        return "destroy";
    case 1:
        if (w->visible)
            wm_hide(w);
        return "hide";
    case 2:
    case 3:
        wm_raise(w);
        return "raise";
    case 4:
        if (w->maximized)
            wm_restore(w);
        else
            wm_maximize(w);
        return "maximize or restore";
    case 5:
    case 6:
        wm_move(w, below(SCREEN_W + 100) - 100, below(SCREEN_H));
        return "move";
    case 7:
    case 8:
        wm_resize(w, WM_MIN_W + below(120), WM_MIN_H + below(120));
        return "resize";
    case 9:
        if (i)
            new_picture(w);
        return "another picture";
    case 10:
        if (i && !below(4))
            wm_set_picture(w, NULL, 0, 0);
        return "no picture";
    default:
        if (w->picture)
            new_pixels(w);
        return "new pixels";
    }
}

/* ---------- the model ---------- */

static uint32_t content_at(const struct window *w, int x, int y)
{
    if (w->picture && x < w->picture_w && y < w->picture_h)
        return w->picture[y * w->picture_w + x];
    if (!w->picture && w->cls->draw && drawn(x, y))
        return drawn_color(x, y);
    return theme_current()->surface;
}

/* What the screen must show at (x, y), or -1 in a title bar, which is not part of this test. */
static int64_t expected(int x, int y)
{
    if (rect_contains(taskbar_rect(), x, y))
        return TASKBAR_COLOR;
    struct window *top = NULL;
    for (int i = 0; i < WINDOWS; i++) {
        struct window *w = windows[i];
        if (w && w->visible && rect_contains(wm_frame_rect(w), x, y)) {
            struct window *above = top;
            while (above && above != w)
                above = above->above;
            if (!top || above == w)
                top = w;
        }
    }
    if (!top)
        return DESKTOP_COLOR;
    struct rect cr = wm_content_rect(top), f = wm_frame_rect(top);
    if (rect_contains(cr, x, y))
        return content_at(top, x - cr.x, y - cr.y);
    int border = theme_current()->border;
    if (y >= f.y + border && y < cr.y && x >= f.x + border && x < f.x + f.w - border)
        return -1;
    return theme_current()->frame;
}

int main(void)
{
    CHECK(gfx_set_mode(SCREEN_W, SCREEN_H) == GFX_OK, "no screen");
    int at_start = allocations, shown = 0;
    wm_invalidate(rect_make(0, 0, SCREEN_W, SCREEN_H));
    for (int n = 0; n < STEPS; n++) {
        const char *what = step();
        if (below(4) == 0)
            continue;                           /* several steps before a repaint */
        wm_compose();
        for (int y = 0; y < SCREEN_H; y++)
            for (int x = 0; x < SCREEN_W; x++) {
                int64_t want = expected(x, y);
                uint32_t have = screen[y * SCREEN_W + x];
                CHECK(want < 0 || have == want,
                      "step %d, %s: (%d, %d) is 0x%06X, not 0x%06X", n, what, x, y, have,
                      (unsigned)want);
                shown += want >= 0x00C00000 && want < 0x00D00000;
            }
    }
    for (int i = 0; i < WINDOWS; i++)
        if (windows[i])
            wm_destroy(windows[i]);
    CHECK(allocations == at_start, "%d allocations are left", allocations - at_start);
    CHECK(shown / STEPS > 1000, "the pictures were hardly ever on the screen");
    printf("ok    %d steps with windows that show pictures\n", STEPS);
    return 0;
}
