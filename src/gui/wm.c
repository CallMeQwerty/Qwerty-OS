#include "gui/wm.h"
#include "drivers/keyboard.h"
#include "drivers/timer.h"
#include "gui/desktop.h"
#include "gui/display.h"
#include "gui/gfx.h"
#include "gui/taskbar.h"
#include "gui/theme.h"
#include "kernel/heap.h"
#include "kernel/panic.h"
#include "kernel/thread.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* How much of a window's title bar stays on the screen, in pixels, sideways: enough to
 * grab the window again. At the right edge that is the frame's first GRAB_MIN pixels; at
 * the left edge, GRAB_MIN beside the title-bar buttons (grab_min_left). */
#define GRAB_MIN 60

/* A press this close to a resizable window's outer edge resizes it, and one this close
 * to a corner, along either edge, resizes both edges of the corner. The band is the
 * 2-pixel border and 2 pixels inside it. */
#define RESIZE_EDGE   4
#define RESIZE_CORNER 12

/* Two presses on the same title bar or content area within WM_DOUBLE_CLICK_TICKS and at most
 * this many pixels apart are a double click. */
#define DOUBLE_CLICK_SLOP 4

/* What a press reaches, as a number: one of these, or that of a window, from FIRST_WINDOW on.
 * ON_OLD_SCREEN is for a press that was held while the screen changed: it is nothing that is there
 * now. */
enum { ON_DESKTOP, ON_TASKBAR, ON_POPUP, ON_OLD_SCREEN, FIRST_WINDOW };

/* The damage is up to this many rectangles; more get merged. */
#define DAMAGE_MAX 8

/* The title-bar buttons, left to right. */
enum title_button { BUTTON_NONE, BUTTON_MINIMIZE, BUTTON_MAXIMIZE, BUTTON_CLOSE };

/* The parts of a window where two presses can be a double click. */
enum click_part { PART_NONE, PART_TITLE, PART_CONTENT };

enum { EDGE_LEFT = 1, EDGE_RIGHT = 2, EDGE_TOP = 4, EDGE_BOTTOM = 8 };

/* What a left-button press holds until the release. */
enum grab_kind {
    GRAB_NONE,
    GRAB_MOVE,                                  /* dragging a window by its title bar */
    GRAB_RESIZE,                                /* dragging edges or a corner */
    GRAB_BUTTON,                                /* a pressed title-bar button */
    GRAB_CONTENT,                               /* the window's mouse callback holds it */
    GRAB_TASKBAR,                               /* the taskbar holds it */
};

/* ---------- state ---------- */

/* Every window, oldest first, and the stacking order, bottom to top. */
static struct window *oldest, *newest;
static struct window *bottom, *top;
static uint32_t next_number = FIRST_WINDOW;     /* for the next window */

/* Everything that needs repainting, in screen coordinates: rectangles that do not
 * overlap. */
static struct rect damage[DAMAGE_MAX];
static int num_damage;

/* The pointer and the buttons after the last mouse packet, and the tick when that came. */
static int mouse_x, mouse_y, mouse_buttons;
static uint32_t mouse_tick;

static struct {
    enum grab_kind kind;
    struct window *win;
    int dx, dy;                                 /* move: where in the frame it was grabbed */
    int edges;                                  /* resize: EDGE_* */
    struct rect frame;                          /* resize: the frame at the press */
    int x, y;                                   /* resize: the pointer at the press */
    enum title_button button;                   /* the pressed title-bar button */
} grab;

/* The window whose content area the pointer is over, which gets the hover moves. */
static struct window *hover_win;
/* The pointer is over the taskbar, which then gets the hover moves. */
static int hover_taskbar;
/* The title-bar button under the pointer, drawn hovered, or pressed while it is held. */
static struct window *hot_win;
static enum title_button hot_button;

/* What was under the pointer at some moment. It can be gone since, and a new window can be at its
 * address, so this has its number. */
struct spot {
    uint32_t target, tick;
    int x, y;                                   /* on the screen */
    int in_x, in_y;                             /* the same from the window's corner */
};

/* The last press that was not ignored (press_counts), before it did anything, and its release
 * (note_release); whether the button is still down since then; and the part of the window where
 * another press would make it a double click. */
static struct spot last_press, last_release;
static int press_held;
static enum click_part press_part;
static uint32_t press_end;                      /* of any press, ignored ones too */

/* Whether what the last click did waits for the repaint that shows it, and the tick after that
 * repaint; and whether the press in work came before that, at the same place. */
static int click_fresh;
static uint32_t click_seen;
static int press_unseen;

/* The popup or window that got the last key press, and so the only one that gets its repeats. */
static const void *key_target;

/* The open popup, or NULL; whether the pointer is over it, and whether it holds the mouse
 * after a press inside it. */
static struct wm_popup *popup;
static int popup_hover, popup_held;

static void end_grab(enum wm_mouse_action action);
static void send_mouse(struct window *w, enum wm_mouse_action action, int x, int y);
static void draw_popup(void);
static void popup_mouse(int was, int moved);

/* ---------- geometry ---------- */

static struct rect screen_rect(void)
{
    return rect_make(0, 0, gfx_width(), gfx_height());
}

static int rect_covers(struct rect outer, struct rect inner)
{
    return inner.x >= outer.x && inner.y >= outer.y && inner.x + inner.w <= outer.x + outer.w &&
           inner.y + inner.h <= outer.y + outer.h;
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

/* Where title-bar button b of w is: close-size squares, close-margin apart, from the
 * right. Empty if w has no such button: a window that is not resizable has no maximize
 * button. */
static struct rect button_rect(const struct window *w, enum title_button b)
{
    const struct theme *t = theme_current();
    int slot;                                   /* counted from the right, close is 0 */
    if (b == BUTTON_CLOSE)
        slot = 0;
    else if (b == BUTTON_MAXIMIZE && w->resizable)
        slot = 1;
    else if (b == BUTTON_MINIMIZE)
        slot = w->resizable ? 2 : 1;
    else
        return rect_make(0, 0, 0, 0);
    struct rect f = wm_frame_rect(w);
    int x = f.x + f.w - t->border - t->close_margin - t->close_size;
    return rect_make(x - slot * (t->close_size + t->close_margin),
                     f.y + (t->title_h - t->close_size) / 2, t->close_size, t->close_size);
}

static enum title_button button_at(const struct window *w, int x, int y)
{
    for (int b = BUTTON_MINIMIZE; b <= BUTTON_CLOSE; b++)
        if (rect_contains(button_rect(w, (enum title_button)b), x, y))
            return (enum title_button)b;
    return BUTTON_NONE;
}

/* Which edges a press at (x, y), inside w's frame, resizes: EDGE_* bits, 0 for none. */
static int resize_edges(const struct window *w, int x, int y)
{
    if (!w->resizable || w->maximized)
        return 0;
    struct rect f = wm_frame_rect(w);
    int to_left = x - f.x, to_right = f.x + f.w - 1 - x;
    int to_top = y - f.y, to_bottom = f.y + f.h - 1 - y;
    int edges = 0;
    if (to_left < RESIZE_EDGE)
        edges |= EDGE_LEFT;
    else if (to_right < RESIZE_EDGE)
        edges |= EDGE_RIGHT;
    if (to_top < RESIZE_EDGE)
        edges |= EDGE_TOP;
    else if (to_bottom < RESIZE_EDGE)
        edges |= EDGE_BOTTOM;
    /* Near a corner, the band along one edge takes the other edge too. */
    if (edges & (EDGE_LEFT | EDGE_RIGHT)) {
        if (to_top < RESIZE_CORNER)
            edges |= EDGE_TOP;
        else if (to_bottom < RESIZE_CORNER)
            edges |= EDGE_BOTTOM;
    }
    if (edges & (EDGE_TOP | EDGE_BOTTOM)) {
        if (to_left < RESIZE_CORNER)
            edges |= EDGE_LEFT;
        else if (to_right < RESIZE_CORNER)
            edges |= EDGE_RIGHT;
    }
    return edges;
}

/* Is (x, y) in w's content area, outside the resize band? */
static int in_content(const struct window *w, int x, int y)
{
    return rect_contains(wm_content_rect(w), x, y) && !resize_edges(w, x, y);
}

/* How much of w's frame stays on the desktop when it hangs off the left edge: GRAB_MIN of
 * title bar, then the buttons at the frame's right end, from the minimize button, the
 * leftmost. That is 122 pixels with three buttons and 102 without a maximize button. */
static int grab_min_left(const struct window *w)
{
    struct rect f = wm_frame_rect(w);
    return GRAB_MIN + f.x + f.w - button_rect(w, BUTTON_MINIMIZE).x;
}

/* Keeps w's frame at (*x, *y), around a content area content_w wide, where part of its
 * title bar is on the desktop, above the taskbar, so the window can always be grabbed. */
static void clamp_position(const struct window *w, int content_w, int *x, int *y)
{
    struct rect d = desktop_rect();
    int frame_w = content_w + 2 * theme_current()->border;
    int max_y = d.y + d.h - theme_current()->title_h;
    if (*x < d.x + grab_min_left(w) - frame_w)
        *x = d.x + grab_min_left(w) - frame_w;
    if (*x > d.x + d.w - GRAB_MIN)
        *x = d.x + d.w - GRAB_MIN;
    if (*y < d.y)
        *y = d.y;
    if (*y > max_y)
        *y = max_y;
}

/* Moves pos in from the far end of a desktop that is to long, for a window that is size long
 * there and whose far end was at end on a desktop from long. What hung over the far end may
 * still do so, and the window starts no further out than it did. */
static int fit_position(int pos, int size, int end, int from, int to)
{
    int limit = to + (end > from ? end - from : 0) - size;
    int least = pos < 0 ? pos : 0;
    if (pos > limit)
        pos = limit;
    return pos < least ? least : pos;
}

/* How long a content size chosen on a desktop from long is on one that is to long: with the
 * frame, which adds extra, no longer than that, but at least min. */
static int fit_size(const struct window *w, int size, int min, int extra, int from, int to)
{
    if (!w->resizable || to >= from || size <= to - extra)
        return size;
    return to - extra > min ? to - extra : min;
}

/* Where w goes on the desktop as it is now, not maximized: its frame's x and y and its content
 * size. That is its home, unless the desktop is smaller than the one that home is on. */
static struct rect fit_home(const struct window *w)
{
    const struct theme *t = theme_current();
    struct rect d = desktop_rect();
    struct rect r = w->home;
    int extra_w = 2 * t->border, extra_h = t->title_h + t->border;     /* the frame */
    int right = r.x + r.w + extra_w, bottom_y = r.y + r.h + extra_h;
    r.w = fit_size(w, r.w, w->min_w, extra_w, w->sized_w, d.w);
    r.h = fit_size(w, r.h, w->min_h, extra_h, w->sized_h, d.h);
    if (d.w < w->home_w)
        r.x = fit_position(r.x, r.w + extra_w, right, w->home_w, d.w);
    if (d.h < w->home_h)
        r.y = fit_position(r.y, r.h + extra_h, bottom_y, w->home_h, d.h);
    clamp_position(w, r.w, &r.x, &r.y);
    return r;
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

struct window *wm_unsaved(const char **what)
{
    for (struct window *w = oldest; w; w = w->next) {
        *what = w->cls->unsaved ? w->cls->unsaved(w) : NULL;
        if (*what)
            return w;
    }
    return NULL;
}

struct window *wm_focused(void)
{
    for (struct window *w = top; w; w = w->below)
        if (w->visible)
            return w;
    return NULL;
}

/* The top window shown at (x, y), or NULL. The taskbar lies above every window. */
static struct window *window_at(int x, int y)
{
    if (rect_contains(taskbar_rect(), x, y))
        return NULL;
    for (struct window *w = top; w; w = w->below)
        if (w->visible && rect_contains(wm_frame_rect(w), x, y))
            return w;
    return NULL;
}

/* ---------- damage ---------- */

static int area(struct rect r)
{
    return r.w * r.h;
}

void wm_invalidate(struct rect r)
{
    /* Whatever changes something on the screen comes by here, so a mistake shows at once. A panic
     * paints from any thread. */
    if (!thread_is_main() && !panic_active())
        panic("The desktop was changed outside of \"main\"\n\"%s\" did not use request_run.",
              thread_current()->name);
    r = rect_intersect(r, screen_rect());
    if (rect_empty(r))
        return;
    for (;;) {
        /* Take in every rectangle that r overlaps; the union can overlap more. */
        int i = 0;
        while (i < num_damage && rect_empty(rect_intersect(damage[i], r)))
            i++;
        if (i == num_damage) {
            if (num_damage < DAMAGE_MAX)
                break;
            /* Full: take in the rectangle whose union with r adds the least area. */
            int growth = 0;
            for (int j = 0; j < num_damage; j++) {
                int g = area(rect_union(damage[j], r)) - area(damage[j]);
                if (j == 0 || g < growth) {
                    growth = g;
                    i = j;
                }
            }
        }
        r = rect_union(r, damage[i]);
        damage[i] = damage[--num_damage];
    }
    damage[num_damage++] = r;
}

void wm_invalidate_content(struct window *w, struct rect r)
{
    if (!w->visible)
        return;
    struct rect cr = wm_content_rect(w);
    wm_invalidate(rect_intersect(rect_make(cr.x + r.x, cr.y + r.y, r.w, r.h), cr));
}

static void invalidate_button(const struct window *w, enum title_button b)
{
    if (w && w->visible)
        wm_invalidate(button_rect(w, b));
}

void wm_set_note(struct window *w, const char *note)
{
    struct rect f = wm_frame_rect(w);
    w->note = note;
    if (w->visible)
        wm_invalidate(rect_make(f.x, f.y, f.w, theme_current()->title_h));
}

void wm_set_picture(struct window *w, uint32_t *pixels, int pw, int ph)
{
    kfree(w->picture);
    w->picture = pixels;
    w->picture_w = pw;
    w->picture_h = ph;
    wm_invalidate_content(w, rect_make(0, 0, w->content_w, w->content_h));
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
    w->resizable = 1;
    w->min_w = WM_MIN_W;
    w->min_h = WM_MIN_H;
    /* Smaller, the title-bar buttons would not fit in the frame. */
    w->content_w = content_w > WM_MIN_W ? content_w : WM_MIN_W;
    w->content_h = content_h > WM_MIN_H ? content_h : WM_MIN_H;
    w->home = rect_make(x, y, w->content_w, w->content_h);
    w->home_w = w->sized_w = DISPLAY_DEFAULT_W;
    w->home_h = w->sized_h = DISPLAY_DEFAULT_H - theme_current()->taskbar_h;
    struct rect r = fit_home(w);
    w->x = r.x;
    w->y = r.y;
    w->content_w = r.w;
    w->content_h = r.h;
    w->visible = 1;
    w->number = next_number++;

    w->prev = newest;
    if (newest)
        newest->next = w;
    else
        oldest = w;
    newest = w;
    stack_on_top(w);
    wm_ask(w);
    focus_changed(old);
    return w;
}

void wm_destroy(struct window *w)
{
    struct window *old = wm_focused();
    if (grab.win == w)
        end_grab(WM_MOUSE_CANCEL);              /* first, while the window is whole */
    if (hover_win == w)
        hover_win = NULL;
    if (hot_win == w)
        hot_win = NULL;
    if (key_target == w)
        key_target = NULL;
    taskbar_forget(w);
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
    kfree(w->picture);
    kfree(w);
    focus_changed(old == w ? NULL : old);       /* the taskbar changes either way */
}

void wm_close(struct window *w)
{
    if (w->cls->close)
        w->cls->close(w);
    else
        wm_destroy(w);
}

void wm_raise(struct window *w)
{
    struct window *old = wm_focused();
    if (!w->visible)
        wm_ask(w);
    unstack(w);
    stack_on_top(w);
    w->visible = 1;
    w->closed = 0;
    focus_changed(old);
}

void wm_hide(struct window *w)
{
    struct window *old = wm_focused();
    int leave = hover_win == w;
    if (leave)
        hover_win = NULL;
    if (hot_win == w)
        hot_win = NULL;
    w->visible = 0;
    wm_invalidate(wm_frame_rect(w));
    focus_changed(old);
    /* Last, as the window may act on them. */
    if (grab.win == w)
        end_grab(WM_MOUSE_CANCEL);
    if (leave)
        send_mouse(w, WM_MOUSE_LEAVE, mouse_x, mouse_y);
}

void wm_hide_closed(struct window *w)
{
    w->closed = 1;                              /* first: wm_hide repaints the taskbar */
    wm_hide(w);
}

/* Puts w's frame at (x, y) with a content area of content_w x content_h, repaints the
 * old and the new place, and tells the window if its size changed. */
static void set_geometry(struct window *w, int x, int y, int content_w, int content_h)
{
    int resized = content_w != w->content_w || content_h != w->content_h;
    if (x == w->x && y == w->y && !resized)
        return;
    if (w->visible)
        wm_invalidate(wm_frame_rect(w));
    w->x = x;
    w->y = y;
    w->content_w = content_w;
    w->content_h = content_h;
    if (w->visible)
        wm_invalidate(wm_frame_rect(w));
    if (resized && w->cls->resize)
        w->cls->resize(w);
}

/* Puts w where it belongs on the desktop as it is now: all over it, or at home. */
static void place(struct window *w)
{
    const struct theme *t = theme_current();
    struct rect r = fit_home(w);
    if (w->maximized) {
        struct rect d = desktop_rect();
        r = rect_make(d.x, d.y, d.w - 2 * t->border, d.h - t->title_h - t->border);
    }
    set_geometry(w, r.x, r.y, r.w, r.h);
}

/* Makes r, the frame's x and y and the content size, w's home. While w is maximized, that is
 * where it goes when it is restored. A width or a height that this does not change stays as it
 * was chosen: a window that a small desktop made smaller and that is only moved there has its
 * size back on a larger one. */
static void set_home(struct window *w, struct rect r)
{
    struct rect d = desktop_rect(), now = fit_home(w);
    if (r.w != now.w) {
        w->home.w = r.w;
        w->sized_w = d.w;
    }
    if (r.h != now.h) {
        w->home.h = r.h;
        w->sized_h = d.h;
    }
    w->home.x = r.x;
    w->home.y = r.y;
    w->home_w = d.w;
    w->home_h = d.h;
    place(w);
}

void wm_move(struct window *w, int x, int y)
{
    struct rect r = fit_home(w);
    clamp_position(w, r.w, &x, &y);
    set_home(w, rect_make(x, y, r.w, r.h));
}

void wm_resize(struct window *w, int content_w, int content_h)
{
    if (content_w < w->min_w)
        content_w = w->min_w;
    if (content_h < w->min_h)
        content_h = w->min_h;
    struct rect r = fit_home(w);                /* a narrower window may need to move in */
    clamp_position(w, content_w, &r.x, &r.y);
    set_home(w, rect_make(r.x, r.y, content_w, content_h));
}

void wm_maximize(struct window *w)
{
    if (w->maximized || !w->resizable)
        return;
    if (grab.win == w && (grab.kind == GRAB_MOVE || grab.kind == GRAB_RESIZE)) {
        grab.kind = GRAB_NONE;                  /* the drag ends where the window was */
        grab.win = NULL;
    }
    w->maximized = 1;
    place(w);
}

void wm_restore(struct window *w)
{
    if (!w->maximized)
        return;
    w->maximized = 0;
    place(w);
}

/* ---------- painting ---------- */

/* A box with a 2-pixel top, like a title bar, and 1-pixel sides and bottom. */
static void draw_box(int x, int y, int w, int h, uint32_t color)
{
    gfx_fill(x, y, w, 2, color);
    gfx_fill(x, y + 2, 1, h - 2, color);
    gfx_fill(x + w - 1, y + 2, 1, h - 2, color);
    gfx_fill(x, y + h - 1, w, 1, color);
}

/* A title-bar button. At rest only the focused window's close button has a fill; the
 * other glyphs sit on the title bar. Under the mouse, close fills with danger and the
 * others with accent_hover; held down, with danger_pressed and accent_pressed. */
static void draw_button(const struct window *w, enum title_button b, int active)
{
    const struct theme *t = theme_current();
    struct rect r = button_rect(w, b);
    int hot = hot_win == w && hot_button == b;
    int pressed = hot && grab.kind == GRAB_BUTTON && grab.win == w && grab.button == b;
    uint32_t bg = active ? t->title_active : t->title_inactive;
    uint32_t fg = t->title_text;
    if (b == BUTTON_CLOSE)
        bg = pressed ? t->danger_pressed : hot || active ? t->danger : bg;
    else
        bg = pressed ? t->accent_pressed : hot ? t->accent_hover : bg;
    gfx_fill(r.x, r.y, r.w, r.h, bg);

    /* The minimize and maximize glyphs fit an 8x8 box in the middle of the button, the
     * size of the font's 'x'. */
    int x = r.x + (r.w - 8) / 2, y = r.y + (r.h - 8) / 2;
    if (b == BUTTON_CLOSE) {
        gfx_char(r.x + (r.w - GFX_GLYPH_W) / 2, r.y + (r.h - GFX_GLYPH_H) / 2, 'x', fg, 0, 0);
    } else if (b == BUTTON_MINIMIZE) {
        gfx_fill(x, y + 6, 8, 2, fg);           /* a bar along the bottom */
    } else if (!w->maximized) {
        draw_box(x, y, 8, 8, fg);               /* maximize: a window */
    } else {
        draw_box(x + 2, y, 6, 6, fg);           /* restore: one window over another */
        gfx_fill(x, y + 2, 6, 6, bg);
        draw_box(x, y + 2, 6, 6, fg);
    }
}

/* Fills the part of outer that is not in inner. The corner at the top left of inner is in outer. */
static void fill_around(struct rect outer, struct rect inner, uint32_t color)
{
    int right = inner.x + inner.w, bottom = inner.y + inner.h;
    gfx_fill(outer.x, outer.y, outer.w, inner.y - outer.y, color);
    gfx_fill(outer.x, inner.y, inner.x - outer.x, inner.h, color);
    gfx_fill(right, inner.y, outer.x + outer.w - right, inner.h, color);
    gfx_fill(outer.x, bottom, outer.w, outer.y + outer.h - bottom, color);
}

/* The content, in the window's own coordinates, clipped to the damage inside it. */
static void draw_content(struct window *w)
{
    const struct theme *t = theme_current();
    struct rect cr = wm_content_rect(w);
    struct rect saved = gfx_narrow_clip(cr);
    if (!rect_empty(gfx_get_clip())) {
        gfx_set_origin(cr.x, cr.y);
        if (w->picture) {
            gfx_pixels(0, 0, w->picture_w, w->picture_h, w->picture, w->picture_w);
            fill_around(rect_make(0, 0, cr.w, cr.h),
                        rect_make(0, 0, w->picture_w, w->picture_h), t->surface);
        } else {
            gfx_fill(0, 0, cr.w, cr.h, t->surface);
            if (w->cls->draw)
                w->cls->draw(w, gfx_get_clip());
        }
        gfx_set_origin(0, 0);
    }
    gfx_set_clip(saved);
}

static void draw_window(struct window *w, int active)
{
    const struct theme *t = theme_current();
    struct rect f = wm_frame_rect(w);

    fill_around(f, wm_content_rect(w), t->frame);
    gfx_fill(f.x + t->border, f.y + t->border, f.w - 2 * t->border, t->title_h - t->border,
             active ? t->title_active : t->title_inactive);

    /* The title stops close-margin before the first button. */
    int title_x = f.x + t->border + t->title_pad;
    int title_end = button_rect(w, BUTTON_MINIMIZE).x - t->close_margin;
    struct rect saved = gfx_narrow_clip(rect_make(title_x, f.y, title_end - title_x, t->title_h));
    int title_y = f.y + (t->title_h - GFX_GLYPH_H) / 2;
    gfx_text(title_x, title_y, w->title, t->title_text, 0, 0);
    if (w->note && *w->note) {
        int note_x = title_x + (int)strlen(w->title) * GFX_GLYPH_W;
        gfx_text(note_x, title_y, ": ", t->title_text, 0, 0);
        gfx_text(note_x + 2 * GFX_GLYPH_W, title_y, w->note, t->title_text, 0, 0);
    }
    gfx_set_clip(saved);

    for (int b = BUTTON_MINIMIZE; b <= BUTTON_CLOSE; b++)
        if (!rect_empty(button_rect(w, (enum title_button)b)))
            draw_button(w, (enum title_button)b, active);

    draw_content(w);
}

/* Repaints r: from the top window that covers all of it, which hides everything below,
 * or else from the desktop; then the windows above that overlap r, and the taskbar. */
static void compose_rect(struct rect r, struct window *focus)
{
    gfx_set_clip(r);
    if (popup && rect_covers(popup->rect, r)) { /* it hides everything else */
        draw_popup();
        return;
    }
    struct window *start = NULL;
    for (struct window *w = top; w && !start; w = w->below)
        if (w->visible && rect_covers(wm_frame_rect(w), r))
            start = w;
    if (!start) {
        desktop_draw(r);
        start = bottom;
    }
    for (struct window *w = start; w; w = w->above)
        if (w->visible && !rect_empty(rect_intersect(wm_frame_rect(w), r)))
            draw_window(w, w == focus);
    if (!rect_empty(rect_intersect(taskbar_rect(), r)))
        taskbar_draw();
    if (popup && !rect_empty(rect_intersect(popup->rect, r)))
        draw_popup();
}

static void repaint(void)
{
    /* Take the damage first: whatever is invalidated while this pass paints waits for
     * the next one. */
    struct rect todo[DAMAGE_MAX];
    int n = num_damage;
    for (int i = 0; i < n; i++)
        todo[i] = damage[i];
    num_damage = 0;

    gfx_set_origin(0, 0);                       /* a panic inside a draw leaves it moved */
    struct window *focus = wm_focused();
    for (int i = 0; i < n; i++)
        compose_rect(todo[i], focus);
    gfx_set_clip(screen_rect());
    for (int i = 0; i < n; i++)
        gfx_present(todo[i]);
}

void wm_compose(void)
{
    if (num_damage > 0)
        repaint();

    uint32_t now = timer_ticks();               /* the screen shows everything as it is */
    if (click_fresh)
        click_seen = now;
    click_fresh = 0;
    for (struct window *w = oldest; w; w = w->next) {
        if (w->fresh)
            w->seen = now;                      /* for a hidden one, wm_raise starts anew */
        w->fresh = 0;
    }
}

/* ---------- input ---------- */

/* Passes the pointer at (x, y) on the screen to w's mouse callback, with the clicks of a
 * press. */
static void send_clicks(struct window *w, enum wm_mouse_action action, int x, int y, int clicks)
{
    struct rect cr = wm_content_rect(w);
    struct wm_mouse_event e = { action, x - cr.x, y - cr.y, mouse_buttons, clicks,
                                clicks && press_unseen };
    w->cls->mouse(w, &e);
}

/* The same for anything but a press. */
static void send_mouse(struct window *w, enum wm_mouse_action action, int x, int y)
{
    send_clicks(w, action, x, y, 0);
}

/* Passes the pointer at (x, y) on the screen to the taskbar, in screen coordinates. */
static void send_taskbar(enum wm_mouse_action action, int x, int y)
{
    struct wm_mouse_event e = { action, x, y, mouse_buttons, 0, 0 };
    taskbar_mouse(&e);
}

/* Ends what the left button held. A window that held the mouse gets action at the
 * pointer: WM_MOUSE_UP for a release, WM_MOUSE_CANCEL otherwise. */
static void end_grab(enum wm_mouse_action action)
{
    struct window *w = grab.win;
    enum grab_kind kind = grab.kind;
    grab.kind = GRAB_NONE;
    grab.win = NULL;
    if (kind == GRAB_BUTTON)
        invalidate_button(w, grab.button);      /* no longer drawn pressed */
    else if (kind == GRAB_CONTENT)
        send_mouse(w, action, mouse_x, mouse_y);
    else if (kind == GRAB_TASKBAR)
        send_taskbar(action, mouse_x, mouse_y);
}

/* Makes button b of w the one under the pointer (w NULL for none). */
static void set_hot(struct window *w, enum title_button b)
{
    if (w == hot_win && b == hot_button)
        return;
    invalidate_button(hot_win, hot_button);
    hot_win = w;
    hot_button = w ? b : BUTTON_NONE;
    invalidate_button(hot_win, hot_button);
}

/* Ends every hover: of a title-bar button, a window's content area and the taskbar. */
static void drop_hover(void)
{
    set_hot(NULL, BUTTON_NONE);
    if (hover_win) {
        struct window *old = hover_win;
        hover_win = NULL;
        send_mouse(old, WM_MOUSE_LEAVE, mouse_x, mouse_y);
    }
    if (hover_taskbar) {
        hover_taskbar = 0;
        send_taskbar(WM_MOUSE_LEAVE, mouse_x, mouse_y);
    }
}

/* After every mouse packet, and after a release: which title-bar button is under the
 * pointer, and which window, or the taskbar, gets the hover moves and leaves. An open
 * popup takes the mouse, so nothing below it is hovered. */
static void track_pointer(int x, int y, int moved)
{
    if (popup) {
        drop_hover();
        return;
    }
    struct window *w = window_at(x, y);
    enum title_button b = w ? button_at(w, x, y) : BUTTON_NONE;
    if (grab.kind == GRAB_BUTTON) {             /* only the pressed button can be hot */
        if (w != grab.win || b != grab.button)
            b = BUTTON_NONE;
    } else if (grab.kind != GRAB_NONE) {
        b = BUTTON_NONE;
    }
    set_hot(b != BUTTON_NONE ? w : NULL, b);

    /* A window or the taskbar that holds the mouse gets its LEAVE after the release. */
    if (grab.kind == GRAB_CONTENT || grab.kind == GRAB_TASKBAR)
        return;
    struct window *h = NULL;
    if (grab.kind == GRAB_NONE && w && w->cls->mouse && in_content(w, x, y))
        h = w;
    int window_moved = moved;
    if (h != hover_win) {
        struct window *old = hover_win;
        hover_win = h;
        if (old)
            send_mouse(old, WM_MOUSE_LEAVE, x, y);
        window_moved = 1;                       /* the new window learns where it is */
    }
    if (h && h == hover_win && window_moved)
        send_mouse(h, WM_MOUSE_MOVE, x, y);

    int bar = grab.kind == GRAB_NONE && rect_contains(taskbar_rect(), x, y);
    if (bar != hover_taskbar) {
        hover_taskbar = bar;
        send_taskbar(bar ? WM_MOUSE_MOVE : WM_MOUSE_LEAVE, x, y);
    } else if (bar && moved) {
        send_taskbar(WM_MOUSE_MOVE, x, y);
    }
}

static struct spot spot_at(int x, int y)
{
    struct spot s = { ON_DESKTOP, mouse_tick, x, y, x, y };
    struct window *w;
    if (popup) {
        s.target = ON_POPUP;                    /* also outside it: a press closes it */
    } else if (rect_contains(taskbar_rect(), x, y)) {
        s.target = ON_TASKBAR;
    } else if ((w = window_at(x, y))) {
        s.target = w->number;
        s.in_x = x - w->x;
        s.in_y = y - w->y;
    }
    return s;
}

static int is_near(int dx, int dy)
{
    return dx * dx + dy * dy <= DOUBLE_CLICK_SLOP * DOUBLE_CLICK_SLOP;
}

static int same_place(const struct spot *a, const struct spot *b)
{
    return is_near(a->x - b->x, a->y - b->y);
}

static int same_thing(const struct spot *a, const struct spot *b)
{
    return a->target == b->target && is_near(a->in_x - b->in_x, a->in_y - b->in_y);
}

/* Is b as soon after a, and as close to it, as the second press of a double click? */
static int follows(const struct spot *a, const struct spot *b)
{
    return b->tick - a->tick <= WM_DOUBLE_CLICK_TICKS && same_place(a, b);
}

/* Did the mouse packet in work come before the screen showed what the last click did? The ages are
 * compared, not the ticks, because those wrap around. */
static int came_before_seen(void)
{
    uint32_t now = timer_ticks();
    return click_fresh || now - mouse_tick >= now - click_seen;
}

/* Is b a press at the place of a that was meant for what was there then, but reaches something
 * else? */
static int replaced(const struct spot *a, const struct spot *b)
{
    return (follows(a, b) || (press_unseen && same_place(a, b))) && !same_thing(a, b);
}

/* Does the press at (x, y) do anything? Not if it follows a click that put something else there,
 * because it closed, opened or moved a window or a popup: it was not meant for that. The click's
 * release can be later than its press, and at another place, so both count. */
static int press_counts(int x, int y)
{
    struct spot now = spot_at(x, y);
    press_held = 0;
    press_unseen = came_before_seen() &&
                   (same_place(&last_press, &now) || same_place(&last_release, &now));
    if (replaced(&last_press, &now) || replaced(&last_release, &now))
        /* The time does not start again. If it did, somebody who closes windows on top of each
         * other with a click every 0.4 s would only ever close the first. */
        return 0;

    if (!follows(&last_press, &now))
        press_part = PART_NONE;                 /* a first press */
    last_press = now;
    press_held = 1;
    return 1;
}

void wm_ask(struct window *w)
{
    w->fresh = 1;
}

int wm_press_answers(const struct window *w)
{
    uint32_t now = timer_ticks(), age = now - mouse_tick;
    return !w->fresh && now - w->seen > age + WM_DOUBLE_CLICK_TICKS &&
           mouse_tick - press_end > WM_DOUBLE_CLICK_TICKS;
}

/* If the button has gone up at (x, y), notes what the click was meant for: what is there before the
 * release does anything, or what was there before the press, if that has changed it already. */
static void note_release(int x, int y)
{
    if ((mouse_buttons & 1) || !press_held)
        return;
    struct spot now = spot_at(x, y);
    last_release = now;
    if (last_press.target == ON_OLD_SCREEN ||
        (same_place(&last_press, &now) && !same_thing(&last_press, &now))) {
        last_release.target = last_press.target;
        last_release.in_x = last_press.in_x;
        last_release.in_y = last_press.in_y;
    }
    press_held = 0;
    click_fresh = 1;
}

/* 2 if the press that press_counts let through, on this part of a window, is the second one of a
 * double click, 1 if not. A third press starts over. */
static int count_clicks(enum click_part part)
{
    int twice = press_part == part;
    press_part = twice ? PART_NONE : part;
    return twice ? 2 : 1;
}

/* A press on w's title bar, away from the buttons: the second press of a double click
 * maximizes or restores w; any other starts a drag, unless w is maximized. */
static void press_title(struct window *w, int x, int y)
{
    if (count_clicks(PART_TITLE) == 2 && w->resizable) {
        if (w->maximized)
            wm_restore(w);
        else
            wm_maximize(w);
        return;
    }
    if (w->maximized)
        return;
    grab.kind = GRAB_MOVE;
    grab.win = w;
    grab.dx = x - w->x;
    grab.dy = y - w->y;
}

static void press(int x, int y)
{
    if (!press_counts(x, y))
        return;                                 /* nothing is held, so its release does nothing */
    if (rect_contains(taskbar_rect(), x, y)) {
        grab.kind = GRAB_TASKBAR;
        send_taskbar(WM_MOUSE_DOWN, x, y);
        return;
    }

    struct window *w = window_at(x, y);
    if (!w)
        return;
    if (wm_focused() != w)
        wm_raise(w);
    enum title_button b = button_at(w, x, y);
    int edges = resize_edges(w, x, y);
    if (b != BUTTON_NONE) {
        grab.kind = GRAB_BUTTON;
        grab.win = w;
        grab.button = b;
        set_hot(w, b);
        invalidate_button(w, b);                /* drawn pressed */
    } else if (edges) {
        grab.kind = GRAB_RESIZE;
        grab.win = w;
        grab.edges = edges;
        grab.frame = wm_frame_rect(w);
        grab.x = x;
        grab.y = y;
    } else if (y < w->y + theme_current()->title_h) {
        press_title(w, x, y);
    } else if (w->cls->mouse && in_content(w, x, y)) {
        grab.kind = GRAB_CONTENT;
        grab.win = w;
        send_clicks(w, WM_MOUSE_DOWN, x, y, count_clicks(PART_CONTENT));
    }
}

/* Drags the grabbed edges to follow the pointer at (x, y), keeping the minimum size and
 * enough of the title bar on the desktop to grab it (as clamp_position). */
static void resize_to(int x, int y)
{
    const struct theme *t = theme_current();
    struct window *w = grab.win;
    struct rect f = grab.frame;
    struct rect d = desktop_rect();
    int dx = x - grab.x, dy = y - grab.y;
    int min_w = w->min_w + 2 * t->border, min_h = w->min_h + t->title_h + t->border;
    int x0 = f.x, y0 = f.y, x1 = f.x + f.w, y1 = f.y + f.h;

    if (grab.edges & EDGE_LEFT) {
        x0 += dx;
        if (x0 > x1 - min_w)
            x0 = x1 - min_w;
        if (x0 > d.x + d.w - GRAB_MIN)
            x0 = d.x + d.w - GRAB_MIN;
    } else if (grab.edges & EDGE_RIGHT) {
        x1 += dx;
        if (x1 < x0 + min_w)
            x1 = x0 + min_w;
        if (x1 < d.x + grab_min_left(w))
            x1 = d.x + grab_min_left(w);
    }
    if (grab.edges & EDGE_TOP) {
        y0 += dy;
        if (y0 > y1 - min_h)
            y0 = y1 - min_h;
        if (y0 > d.y + d.h - t->title_h)
            y0 = d.y + d.h - t->title_h;
        if (y0 < d.y)
            y0 = d.y;
    } else if (grab.edges & EDGE_BOTTOM) {
        y1 += dy;
        if (y1 < y0 + min_h)
            y1 = y0 + min_h;
    }
    set_home(w, rect_make(x0, y0, x1 - x0 - 2 * t->border, y1 - y0 - t->title_h - t->border));
}

/* The left button went up at (x, y). A title-bar button acts if the pointer is still
 * over it. */
static void release(int x, int y)
{
    if (grab.kind != GRAB_BUTTON) {
        end_grab(WM_MOUSE_UP);
        return;
    }
    struct window *w = grab.win;
    enum title_button b = grab.button;
    int over = window_at(x, y) == w && button_at(w, x, y) == b;
    end_grab(WM_MOUSE_UP);
    if (!over)
        return;
    if (b == BUTTON_MINIMIZE)
        wm_hide(w);
    else if (b == BUTTON_MAXIMIZE && w->maximized)
        wm_restore(w);
    else if (b == BUTTON_MAXIMIZE)
        wm_maximize(w);
    else
        wm_close(w);
}

void wm_set_pointer(int x, int y)
{
    mouse_x = x;
    mouse_y = y;
}

void wm_mouse(int x, int y, int buttons, uint32_t tick)
{
    int was = mouse_buttons;
    int moved = x != mouse_x || y != mouse_y;
    mouse_x = x;
    mouse_y = y;
    mouse_buttons = buttons;
    mouse_tick = tick;
    if (was & 1)
        press_end = tick;

    if (popup) {
        note_release(x, y);
        popup_mouse(was, moved);
        return;
    }
    if (moved) {
        if (grab.kind == GRAB_MOVE)
            wm_move(grab.win, x - grab.dx, y - grab.dy);
        else if (grab.kind == GRAB_RESIZE)
            resize_to(x, y);
        else if (grab.kind == GRAB_CONTENT)
            send_mouse(grab.win, WM_MOUSE_MOVE, x, y);
        else if (grab.kind == GRAB_TASKBAR)
            send_taskbar(WM_MOUSE_MOVE, x, y);
    }
    track_pointer(x, y, moved);
    note_release(x, y);                         /* a window that is dragged has moved along */
    if ((buttons & 1) && !(was & 1)) {
        press(x, y);
    } else if (!(buttons & 1) && grab.kind != GRAB_NONE) {
        release(x, y);
        track_pointer(x, y, 0);
    }
}

void wm_screen_changed(int x, int y)
{
    last_press.x += x - mouse_x;                /* the screen moved the pointer, not the user */
    last_press.y += y - mouse_y;
    last_release.x += x - mouse_x;
    last_release.y += y - mouse_y;
    if (press_held)
        last_press.target = ON_OLD_SCREEN;
    mouse_x = x;
    mouse_y = y;
    wm_close_popup();
    if (grab.kind != GRAB_NONE)
        end_grab(WM_MOUSE_CANCEL);              /* a drag ends where the window is */
    drop_hover();
    for (struct window *w = oldest; w; w = w->next) {
        place(w);
        wm_ask(w);                              /* what it asks can be at another place now */
    }
    num_damage = 0;                             /* it may lie outside the screen, and ... */
    wm_invalidate(screen_rect());               /* ... this takes it in */
    track_pointer(x, y, 0);
}

void wm_move_in(struct window *w)
{
    struct rect d = desktop_rect(), f = wm_frame_rect(w);
    if (f.x > d.x + d.w - f.w)
        f.x = d.x + d.w - f.w;
    if (f.y > d.y + d.h - f.h)
        f.y = d.y + d.h - f.h;
    if (f.x < d.x)
        f.x = d.x;
    if (f.y < d.y)
        f.y = d.y;
    set_geometry(w, f.x, f.y, w->content_w, w->content_h);
    track_pointer(mouse_x, mouse_y, 0);
}

void wm_stay(struct window *w)
{
    struct rect r = fit_home(w);
    if (!w->maximized && (w->x != r.x || w->y != r.y))
        wm_move(w, w->x, w->y);
}

void wm_cancel_mouse(void)
{
    grab.kind = GRAB_NONE;
    grab.win = NULL;
    hover_win = NULL;
    hover_taskbar = 0;
    hot_win = NULL;
}

void wm_key(int c)
{
    struct window *w = wm_focused();
    const void *target = popup ? (const void *)popup : w;
    if (keyboard_repeated() && target != key_target)
        return;                                 /* its press can have opened this window */
    key_target = target;
    if (popup) {
        if (popup->key)
            popup->key(popup, c);
    } else if (w && w->cls->key) {
        w->cls->key(w, c);
    }
}

void wm_every_second(void)
{
    struct window *next;
    for (struct window *w = oldest; w; w = next) {
        next = w->next;                         /* a window that destroys itself is safe */
        if (w->cls->every_second)
            w->cls->every_second(w);
    }
}

/* ---------- popups ---------- */

/* Passes the pointer at (x, y) on the screen to popup p, in its coordinates. */
static void send_popup(struct wm_popup *p, enum wm_mouse_action action, int x, int y)
{
    struct wm_mouse_event e = { action, x - p->rect.x, y - p->rect.y, mouse_buttons, 0, 0 };
    if (p->mouse)
        p->mouse(p, &e);
}

/* A mouse packet while a popup is open, with the buttons before it (was). The popup gets
 * the hover moves and its LEAVE, and holds the mouse from a press inside it until the
 * release; a press outside closes it and is not passed on. A callback may close the
 * popup, so each step checks that it is still open. */
static void popup_mouse(int was, int moved)
{
    struct wm_popup *p = popup;
    int x = mouse_x, y = mouse_y;
    int inside = rect_contains(p->rect, x, y);
    int down = (mouse_buttons & 1) && !(was & 1) && press_counts(x, y);
    int up = !(mouse_buttons & 1) && (was & 1);

    if (down && !inside) {
        wm_close_popup();
        return;
    }
    if (popup_held) {
        if (moved)
            send_popup(p, WM_MOUSE_MOVE, x, y);
        if (popup != p || !up)
            return;
        popup_held = 0;
        send_popup(p, WM_MOUSE_UP, x, y);
        if (popup != p)
            return;
        moved = 0;                              /* then the hover below: LEAVE if outside */
    }
    if (inside != popup_hover) {
        popup_hover = inside;
        send_popup(p, inside ? WM_MOUSE_MOVE : WM_MOUSE_LEAVE, x, y);
    } else if (inside && moved) {
        send_popup(p, WM_MOUSE_MOVE, x, y);
    }
    if (popup == p && down) {                   /* inside: a press outside closed it */
        popup_held = 1;
        send_popup(p, WM_MOUSE_DOWN, x, y);
    }
}

static void draw_popup(void)
{
    struct rect saved = gfx_narrow_clip(popup->rect);
    if (!rect_empty(gfx_get_clip())) {
        gfx_set_origin(popup->rect.x, popup->rect.y);
        popup->draw(popup, gfx_get_clip());
        gfx_set_origin(0, 0);
    }
    gfx_set_clip(saved);
}

/* Forgets the open popup and repaints where it was. */
static struct wm_popup *forget_popup(void)
{
    struct wm_popup *p = popup;
    if (p)
        wm_invalidate(p->rect);
    popup = NULL;
    popup_hover = 0;
    popup_held = 0;
    return p;
}

void wm_open_popup(struct wm_popup *p)
{
    struct wm_popup *old = forget_popup();
    if (old && old->closed)
        old->closed(old);
    if (grab.kind != GRAB_NONE)
        end_grab(WM_MOUSE_CANCEL);
    popup = p;                                  /* first: no hover comes back below */
    drop_hover();
    wm_invalidate(p->rect);
    if (popup == p && rect_contains(p->rect, mouse_x, mouse_y)) {
        popup_hover = 1;
        send_popup(p, WM_MOUSE_MOVE, mouse_x, mouse_y);
    }
}

void wm_close_popup(void)
{
    struct wm_popup *p = forget_popup();
    if (!p)
        return;
    if (p->closed)
        p->closed(p);
    if (!popup)
        track_pointer(mouse_x, mouse_y, 0);
}

struct wm_popup *wm_current_popup(void)
{
    return popup;
}

void wm_invalidate_popup(struct rect r)
{
    if (popup)
        wm_invalidate(rect_intersect(rect_make(popup->rect.x + r.x, popup->rect.y + r.y, r.w, r.h),
                                     popup->rect));
}

void wm_cancel_popup(void)
{
    forget_popup();
}
