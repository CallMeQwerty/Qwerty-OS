#include "gui/taskbar.h"
#include "drivers/rtc.h"
#include "gui/clock.h"
#include "gui/gfx.h"
#include "gui/icons.h"
#include "gui/startmenu.h"
#include "gui/theme.h"
#include "gui/wm.h"

#include <stddef.h>
#include <stdint.h>

/* What the pointer is over, or what the left button went down on. */
enum target_kind { TARGET_NONE, TARGET_START, TARGET_WINDOW };

struct target {
    enum target_kind kind;
    struct window *win;                         /* TARGET_WINDOW: whose button */
};

static const struct target nothing = { TARGET_NONE, NULL };
static struct target hot;                       /* under the pointer: drawn hovered */
static struct target pressed;                   /* where the left button went down */

static int same_target(struct target a, struct target b)
{
    return a.kind == b.kind && a.win == b.win;
}

/* ---------- geometry ---------- */

struct rect taskbar_rect(void)
{
    const struct theme *t = theme_current();
    return rect_make(0, gfx_height() - t->taskbar_h, gfx_width(), t->taskbar_h);
}

struct rect taskbar_start_rect(void)
{
    const struct theme *t = theme_current();
    struct rect tb = taskbar_rect();
    return rect_make(tb.x + t->start_button_x, tb.y + t->taskbar_button_inset, t->start_button_w,
                     tb.h - 2 * t->taskbar_button_inset);
}

/* clock_w fits the 24-hour time. The 12-hour time is longer, and its area is wider to the
 * left, so the text keeps its right edge and the window buttons make room. */
static struct rect clock_rect(void)
{
    const struct theme *t = theme_current();
    struct rect tb = taskbar_rect();
    int w = t->clock_w + (clock_text_len() - CLOCK_LEN_24H) * GFX_GLYPH_W;
    return rect_make(tb.x + tb.w - w, tb.y, w, tb.h);
}

/* The window after w that has a button, or the first one if w is NULL: every window but
 * the closed ones, oldest first. */
static struct window *next_with_button(struct window *w)
{
    for (w = w ? wm_next(w) : wm_first(); w; w = wm_next(w))
        if (!w->closed)
            return w;
    return NULL;
}

/* How many window buttons there are and how wide. They share the room from
 * taskbar_button_x to a gap before the clock: as many as fit at taskbar_button_min_w, each
 * as wide as the room allows on the 4 px grid, but no wider than taskbar_button_w. */
struct layout {
    int count;
    int w;
};

static struct layout layout(void)
{
    const struct theme *t = theme_current();
    int gap = t->taskbar_button_gap;
    int room = clock_rect().x - gap - (taskbar_rect().x + t->taskbar_button_x);
    int fit = (room + gap) / (t->taskbar_button_min_w + gap);
    struct layout l = { 0, t->taskbar_button_w };
    for (struct window *w = next_with_button(NULL); w && l.count < fit; w = next_with_button(w))
        l.count++;
    if (l.count > 0) {
        int share = ((room + gap) / l.count - gap) & ~3;
        if (share < l.w)
            l.w = share;
    }
    return l;
}

/* Where window button i is, counted from the left. */
static struct rect button_rect(struct layout l, int i)
{
    const struct theme *t = theme_current();
    struct rect tb = taskbar_rect();
    return rect_make(tb.x + t->taskbar_button_x + i * (l.w + t->taskbar_button_gap),
                     tb.y + t->taskbar_button_inset, l.w, tb.h - 2 * t->taskbar_button_inset);
}

/* Where t is on the taskbar; empty for nothing, or a window without a button. */
static struct rect target_rect(struct target t)
{
    if (t.kind == TARGET_START)
        return taskbar_start_rect();
    if (t.kind == TARGET_WINDOW) {
        struct layout l = layout();
        int i = 0;
        for (struct window *w = next_with_button(NULL); w && i < l.count; w = next_with_button(w)) {
            if (w == t.win)
                return button_rect(l, i);
            i++;
        }
    }
    return rect_make(0, 0, 0, 0);
}

/* What is at (x, y): the start button, a window's button or nothing. */
static struct target target_at(int x, int y)
{
    struct target t = nothing;
    if (rect_contains(taskbar_start_rect(), x, y)) {
        t.kind = TARGET_START;
        return t;
    }
    struct layout l = layout();
    int i = 0;
    for (struct window *w = next_with_button(NULL); w && i < l.count; w = next_with_button(w)) {
        if (rect_contains(button_rect(l, i), x, y)) {
            t.kind = TARGET_WINDOW;
            t.win = w;
            break;
        }
        i++;
    }
    return t;
}

/* ---------- painting ---------- */

/* The start button: the keycap and "Qwerty OS". At rest it has no fill and the label is
 * taskbar_accent. Under the mouse it fills with taskbar_button_hover, and held down or while
 * the start menu is open with taskbar_button_active; then the label is taskbar_text. */
static void draw_start(void)
{
    const struct theme *t = theme_current();
    struct rect r = taskbar_start_rect();
    struct target me = { TARGET_START, NULL };
    int is_hot = same_target(hot, me);
    uint32_t label = t->taskbar_text;
    if (startmenu_is_open() || (is_hot && same_target(pressed, me)))
        gfx_fill(r.x, r.y, r.w, r.h, t->taskbar_button_active);
    else if (is_hot)
        gfx_fill(r.x, r.y, r.w, r.h, t->taskbar_button_hover);
    else
        label = t->taskbar_accent;
    int x = r.x + t->start_button_pad;
    icon_draw_keycap(x, r.y + (r.h - ICON_SIZE) / 2);
    gfx_text(x + ICON_SIZE + t->start_button_pad, r.y + (r.h - GFX_GLYPH_H) / 2, "Qwerty OS", label,
             0, 0);
}

/* Window w's button at r. The focused window's button is taskbar_button_active, an open
 * window's taskbar_button and a minimized window's taskbar_button_closed with a dim label.
 * Another window's button fills with taskbar_button_hover under the mouse, and with
 * taskbar_button_active held down; its label is then taskbar_text. The title is clipped
 * taskbar_button_pad before the button's right edge. */
static void draw_button(struct rect r, struct window *w, struct window *focus)
{
    const struct theme *t = theme_current();
    struct target me = { TARGET_WINDOW, w };
    int is_hot = same_target(hot, me);
    uint32_t bg, label = t->taskbar_text;
    if (w == focus || (is_hot && same_target(pressed, me))) {
        bg = t->taskbar_button_active;
    } else if (is_hot) {
        bg = t->taskbar_button_hover;
    } else if (w->visible) {
        bg = t->taskbar_button;
    } else {
        bg = t->taskbar_button_closed;
        label = t->taskbar_text_dim;
    }
    gfx_fill(r.x, r.y, r.w, r.h, bg);
    int pad = t->taskbar_button_pad;
    struct rect saved = gfx_narrow_clip(rect_make(r.x + pad, r.y, r.w - 2 * pad, r.h));
    gfx_text(r.x + pad, r.y + (r.h - GFX_GLYPH_H) / 2, w->title, label, 0, 0);
    gfx_set_clip(saved);
}

void taskbar_draw(void)
{
    const struct theme *t = theme_current();
    struct rect tb = taskbar_rect();
    struct window *focus = wm_focused();

    gfx_fill(tb.x, tb.y, tb.w, tb.h, t->taskbar);
    gfx_fill(tb.x, tb.y, tb.w, 1, t->taskbar_edge);
    draw_start();

    struct layout l = layout();
    int i = 0;
    for (struct window *w = next_with_button(NULL); w && i < l.count; w = next_with_button(w))
        draw_button(button_rect(l, i++), w, focus);

    int h, m, s;
    char buf[CLOCK_TEXT_MAX];
    rtc_time(&h, &m, &s);
    clock_format_time(buf, sizeof(buf), h, m, s);
    struct rect c = clock_rect();
    gfx_text(c.x + t->clock_pad, c.y + (c.h - GFX_GLYPH_H) / 2, buf, t->taskbar_text, 0, 0);
}

/* ---------- input ---------- */

static void invalidate_target(struct target t)
{
    struct rect r = target_rect(t);
    if (!rect_empty(r))
        wm_invalidate(r);
}

static void set_hot(struct target t)
{
    if (same_target(t, hot))
        return;
    invalidate_target(hot);
    hot = t;
    invalidate_target(hot);
}

/* What a click on t does. */
static void act(struct target t)
{
    if (t.kind == TARGET_START)
        startmenu_open();
    else if (t.kind == TARGET_WINDOW && (!t.win->visible || wm_focused() != t.win))
        wm_raise(t.win);                        /* show or bring to front */
    else if (t.kind == TARGET_WINDOW)
        wm_hide(t.win);                         /* already in front: minimize */
}

void taskbar_mouse(const struct wm_mouse_event *e)
{
    struct target at = target_at(e->x, e->y);
    struct target was = pressed;
    switch (e->action) {
    case WM_MOUSE_MOVE:
        /* While a button is held, only that one can be hot: then it is drawn pressed. */
        if (pressed.kind != TARGET_NONE && !same_target(at, pressed))
            at = nothing;
        set_hot(at);
        break;
    case WM_MOUSE_DOWN:
        pressed = at;
        set_hot(at);
        invalidate_target(at);                  /* drawn pressed */
        break;
    case WM_MOUSE_UP:
        pressed = nothing;
        invalidate_target(was);                 /* no longer drawn pressed */
        set_hot(at);
        if (was.kind != TARGET_NONE && same_target(at, was))
            act(was);                           /* last: it may open the start menu */
        break;
    case WM_MOUSE_LEAVE:
    case WM_MOUSE_CANCEL:
        pressed = nothing;
        invalidate_target(was);
        set_hot(nothing);
        break;
    }
}

void taskbar_cancel_mouse(void)
{
    hot = nothing;
    pressed = nothing;
}

void taskbar_every_second(void)
{
    wm_invalidate(clock_rect());
}

void taskbar_forget(const struct window *w)
{
    if (hot.win == w)
        hot = nothing;
    if (pressed.win == w)
        pressed = nothing;
}
