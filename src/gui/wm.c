#include "gui/wm.h"
#include "gui/desktop.h"
#include "gui/gfx.h"
#include "gui/taskbar.h"
#include "gui/theme.h"
#include "kernel/heap.h"

#include <stddef.h>

/* How much of a window's frame stays on the screen, in pixels, sideways: enough of the
 * title bar to grab the window again. */
#define GRAB_MIN 60

/* ---------- state ---------- */

/* Every window, oldest first, and the stacking order, bottom to top. */
static struct window *oldest, *newest;
static struct window *bottom, *top;

/* One bounding rectangle of everything that needs repainting, in screen coordinates. */
static struct rect dirty;

/* The pointer and the buttons after the last mouse packet. */
static int mouse_x, mouse_y, mouse_buttons;
/* The window dragged by its title bar, and where in its frame it was grabbed. */
static struct window *drag_win;
static int drag_dx, drag_dy;
/* The window that got the last press in its content area, until the button goes up. */
static struct window *mouse_win;

/* ---------- geometry ---------- */

static struct rect screen_rect(void)
{
    return rect_make(0, 0, gfx_width(), gfx_height());
}

struct rect wm_frame_rect(const struct window *w)
{
    const struct theme *t = theme_current();
    return rect_make(w->x, w->y, w->content_w + 2 * t->border,
                     w->content_h + t->title_h + t->border);
}

struct rect wm_content_rect(const struct window *w)
{
    const struct theme *t = theme_current();
    return rect_make(w->x + t->border, w->y + t->title_h, w->content_w, w->content_h);
}

static struct rect close_rect(const struct window *w)
{
    const struct theme *t = theme_current();
    struct rect f = wm_frame_rect(w);
    return rect_make(f.x + f.w - t->border - t->close_margin - t->close_size,
                     f.y + (t->title_h - t->close_size) / 2, t->close_size, t->close_size);
}

/* Keeps a frame at (*x, *y) where part of its title bar is on the screen, above the
 * taskbar, so the window can always be grabbed. */
static void clamp_position(const struct window *w, int *x, int *y)
{
    const struct theme *t = theme_current();
    int frame_w = wm_frame_rect(w).w;
    int max_y = taskbar_rect().y - t->title_h;
    if (*x < GRAB_MIN - frame_w)
        *x = GRAB_MIN - frame_w;
    if (*x > gfx_width() - GRAB_MIN)
        *x = gfx_width() - GRAB_MIN;
    if (*y < 0)
        *y = 0;
    if (*y > max_y)
        *y = max_y;
}

/* ---------- lists ---------- */

static void stack_on_top(struct window *w)
{
    w->below = top;
    w->above = NULL;
    if (top)
        top->above = w;
    else
        bottom = w;
    top = w;
}

static void unstack(struct window *w)
{
    if (w->below)
        w->below->above = w->above;
    else
        bottom = w->above;
    if (w->above)
        w->above->below = w->below;
    else
        top = w->below;
    w->below = w->above = NULL;
}

struct window *wm_first(void)
{
    return oldest;
}

struct window *wm_next(const struct window *w)
{
    return w->next;
}

struct window *wm_focused(void)
{
    for (struct window *w = top; w; w = w->below)
        if (w->visible)
            return w;
    return NULL;
}

/* ---------- damage ---------- */

void wm_invalidate(struct rect r)
{
    dirty = rect_union(dirty, rect_intersect(r, screen_rect()));
}

void wm_invalidate_content(struct window *w, struct rect r)
{
    if (!w->visible)
        return;
    struct rect cr = wm_content_rect(w);
    wm_invalidate(rect_intersect(rect_make(cr.x + r.x, cr.y + r.y, r.w, r.h), cr));
}

/* Focus changes recolor title bars and taskbar buttons, so repaint the window that had
 * the focus (old, or NULL), the one that has it now, and the taskbar. */
static void focus_changed(struct window *old)
{
    struct window *now = wm_focused();
    if (old)
        wm_invalidate(wm_frame_rect(old));
    if (now)
        wm_invalidate(wm_frame_rect(now));
    wm_invalidate(taskbar_rect());
}

/* ---------- windows ---------- */

struct window *wm_create(const struct window_class *cls, const char *title, int x, int y,
                         int content_w, int content_h, void *data)
{
    struct window *w = kzalloc(sizeof(*w));
    if (!w)
        return NULL;
    struct window *old = wm_focused();
    w->cls = cls;
    w->title = title;
    w->data = data;
    w->content_w = content_w;
    w->content_h = content_h;
    clamp_position(w, &x, &y);
    w->x = x;
    w->y = y;
    w->visible = 1;

    w->prev = newest;
    if (newest)
        newest->next = w;
    else
        oldest = w;
    newest = w;
    stack_on_top(w);
    focus_changed(old);
    return w;
}

void wm_destroy(struct window *w)
{
    struct window *old = wm_focused();
    if (w == drag_win || w == mouse_win)
        wm_release_mouse();
    if (w->cls->destroy)
        w->cls->destroy(w);
    if (w->visible)
        wm_invalidate(wm_frame_rect(w));

    if (w->prev)
        w->prev->next = w->next;
    else
        oldest = w->next;
    if (w->next)
        w->next->prev = w->prev;
    else
        newest = w->prev;
    unstack(w);
    kfree(w);
    focus_changed(old == w ? NULL : old);       /* the taskbar loses a button either way */
}

void wm_raise(struct window *w)
{
    struct window *old = wm_focused();
    unstack(w);
    stack_on_top(w);
    w->visible = 1;
    focus_changed(old);
}

void wm_hide(struct window *w)
{
    struct window *old = wm_focused();
    if (w == drag_win || w == mouse_win)
        wm_release_mouse();
    w->visible = 0;
    wm_invalidate(wm_frame_rect(w));
    focus_changed(old);
}

void wm_move(struct window *w, int x, int y)
{
    clamp_position(w, &x, &y);
    if (x == w->x && y == w->y)
        return;
    if (w->visible)
        wm_invalidate(wm_frame_rect(w));
    w->x = x;
    w->y = y;
    if (w->visible)
        wm_invalidate(wm_frame_rect(w));
}

/* ---------- painting ---------- */

static void draw_window(struct window *w, int active)
{
    const struct theme *t = theme_current();
    struct rect f = wm_frame_rect(w);

    gfx_fill(f.x, f.y, f.w, f.h, t->frame);
    gfx_fill(f.x + t->border, f.y + t->border, f.w - 2 * t->border, t->title_h - t->border,
             active ? t->title_active : t->title_inactive);
    gfx_text(f.x + t->border + t->title_pad, f.y + (t->title_h - GFX_GLYPH_H) / 2, w->title,
             t->title_text, 0, 0);

    /* Only the focused window fills its close button. On the others the glyph sits on
     * the title bar, which keeps it readable. */
    struct rect cb = close_rect(w);
    if (active)
        gfx_fill(cb.x, cb.y, cb.w, cb.h, t->danger);
    gfx_char(cb.x + (cb.w - GFX_GLYPH_W) / 2, cb.y + (cb.h - GFX_GLYPH_H) / 2, 'x', t->title_text,
             0, 0);

    /* The content, in the window's own coordinates, clipped to the damage inside it. */
    struct rect cr = wm_content_rect(w);
    struct rect saved = gfx_get_clip();
    struct rect inner = rect_intersect(saved, cr);
    if (!rect_empty(inner)) {
        gfx_set_clip(inner);
        gfx_fill(cr.x, cr.y, cr.w, cr.h, t->surface);
        gfx_set_origin(cr.x, cr.y);
        w->cls->draw(w, gfx_get_clip());
        gfx_set_origin(0, 0);
        gfx_set_clip(saved);
    }
}

void wm_compose(void)
{
    if (rect_empty(dirty))
        return;
    gfx_set_clip(dirty);
    desktop_draw(dirty);
    struct window *focus = wm_focused();
    for (struct window *w = bottom; w; w = w->above)
        if (w->visible)
            draw_window(w, w == focus);
    taskbar_draw();
    gfx_set_clip(screen_rect());
    gfx_present(dirty);
    dirty = rect_make(0, 0, 0, 0);
}

/* ---------- input ---------- */

static struct window *window_at(int x, int y)
{
    for (struct window *w = top; w; w = w->below)
        if (w->visible && rect_contains(wm_frame_rect(w), x, y))
            return w;
    return NULL;
}

/* Passes the pointer at (x, y) on the screen to w's mouse callback. */
static void send_mouse(struct window *w, enum wm_mouse_action action, int x, int y)
{
    struct rect cr = wm_content_rect(w);
    struct wm_mouse_event e = { action, x - cr.x, y - cr.y };
    w->cls->mouse(w, &e);
}

static void press(int x, int y)
{
    if (rect_contains(taskbar_rect(), x, y)) {
        taskbar_click(x, y);
        return;
    }

    struct window *w = window_at(x, y);
    if (!w)
        return;
    if (wm_focused() != w)
        wm_raise(w);
    if (rect_contains(close_rect(w), x, y)) {
        wm_hide(w);
    } else if (y < w->y + theme_current()->title_h) {
        drag_win = w;
        drag_dx = x - w->x;
        drag_dy = y - w->y;
    } else if (w->cls->mouse && rect_contains(wm_content_rect(w), x, y)) {
        mouse_win = w;
        send_mouse(w, WM_MOUSE_DOWN, x, y);
    }
}

void wm_mouse(int x, int y, int buttons)
{
    int was = mouse_buttons;
    int moved = x != mouse_x || y != mouse_y;
    mouse_x = x;
    mouse_y = y;
    mouse_buttons = buttons;

    if (moved) {
        if (drag_win)
            wm_move(drag_win, x - drag_dx, y - drag_dy);
        else if (mouse_win)
            send_mouse(mouse_win, WM_MOUSE_MOVE, x, y);
    }
    if ((buttons & 1) && !(was & 1))
        press(x, y);
    if (!(buttons & 1))
        wm_release_mouse();
}

void wm_release_mouse(void)
{
    struct window *w = mouse_win;
    drag_win = NULL;
    mouse_win = NULL;
    if (w)
        send_mouse(w, WM_MOUSE_UP, mouse_x, mouse_y);
}

void wm_key(int c)
{
    struct window *w = wm_focused();
    if (w && w->cls->key)
        w->cls->key(w, c);
}

void wm_every_second(void)
{
    for (struct window *w = oldest; w; w = w->next)
        if (w->cls->every_second)
            w->cls->every_second(w);
}
