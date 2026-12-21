#include "gui/taskbar.h"
#include "drivers/rtc.h"
#include "gui/gfx.h"
#include "gui/theme.h"
#include "gui/wm.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* A pinned window, open or closed. */
struct pin {
    const char *title;
    struct window *win;                         /* NULL while it is closed */
    struct window *(*reopen)(void);
};

static struct pin pins[TASKBAR_PINS];
static int num_pins;

/* A button on the taskbar: a pin, or a window that is not pinned. */
struct button {
    const char *title;
    struct window *win;                         /* NULL: a closed pin */
    struct pin *pin;                            /* NULL: not pinned */
};

static int is_pinned(const struct window *w)
{
    for (int i = 0; i < num_pins; i++)
        if (pins[i].win == w)
            return 1;
    return 0;
}

/* Fills in the button at index i, counted from the left: the pins first, then the
 * other windows, oldest first. Returns 0 if there are fewer buttons. */
static int nth_button(int i, struct button *b)
{
    if (i < num_pins) {
        b->title = pins[i].title;
        b->win = pins[i].win;
        b->pin = &pins[i];
        return 1;
    }
    i -= num_pins;
    for (struct window *w = wm_first(); w; w = wm_next(w)) {
        if (is_pinned(w) || i-- > 0)
            continue;
        b->title = w->title;
        b->win = w;
        b->pin = NULL;
        return 1;
    }
    return 0;
}

struct rect taskbar_rect(void)
{
    const struct theme *t = theme_current();
    return rect_make(0, gfx_height() - t->taskbar_h, gfx_width(), t->taskbar_h);
}

/* Where the button at index i is (nth_button). */
static struct rect button_rect(int i)
{
    const struct theme *t = theme_current();
    struct rect tb = taskbar_rect();
    return rect_make(t->taskbar_button_x + i * (t->taskbar_button_w + t->taskbar_button_gap),
                     tb.y + t->taskbar_button_inset, t->taskbar_button_w,
                     tb.h - 2 * t->taskbar_button_inset);
}

static struct rect clock_rect(void)
{
    const struct theme *t = theme_current();
    struct rect tb = taskbar_rect();
    return rect_make(tb.x + tb.w - t->clock_w, tb.y, t->clock_w, tb.h);
}

void taskbar_draw(void)
{
    const struct theme *t = theme_current();
    struct rect tb = taskbar_rect();
    struct window *focus = wm_focused();

    gfx_fill(tb.x, tb.y, tb.w, tb.h, t->taskbar);
    gfx_fill(tb.x, tb.y, tb.w, 1, t->taskbar_edge);
    gfx_text(tb.x + t->taskbar_label_x, tb.y + (tb.h - GFX_GLYPH_H) / 2, "Qwerty OS",
             t->taskbar_accent, 0, 0);

    struct button b;
    for (int i = 0; nth_button(i, &b); i++) {
        struct rect r = button_rect(i);
        int open = b.win && b.win->visible;     /* not minimized or closed */
        uint32_t bg = b.win && b.win == focus ? t->taskbar_button_active
                      : open                  ? t->taskbar_button
                                              : t->taskbar_button_closed;
        gfx_fill(r.x, r.y, r.w, r.h, bg);
        gfx_text(r.x + t->taskbar_button_pad, r.y + (r.h - GFX_GLYPH_H) / 2, b.title,
                 open ? t->taskbar_text : t->taskbar_text_dim, 0, 0);
    }

    int h, m, s;
    char buf[16];
    rtc_time(&h, &m, &s);
    ksnprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, s);
    struct rect c = clock_rect();
    gfx_text(c.x + t->clock_pad, c.y + (c.h - GFX_GLYPH_H) / 2, buf, t->taskbar_text, 0, 0);
}

void taskbar_click(int x, int y)
{
    struct button b;
    for (int i = 0; nth_button(i, &b); i++) {
        if (!rect_contains(button_rect(i), x, y))
            continue;
        if (!b.win) {                           /* closed: open it again */
            b.pin->win = b.pin->reopen();
            if (b.pin->win)
                wm_raise(b.pin->win);
        } else if (!b.win->visible || wm_focused() != b.win) {
            wm_raise(b.win);                    /* show or bring to front */
        } else {
            wm_hide(b.win);                     /* already in front: minimize */
        }
        return;
    }
}

void taskbar_every_second(void)
{
    wm_invalidate(clock_rect());
}

void taskbar_pin(struct window *w, struct window *(*reopen)(void))
{
    if (num_pins == TASKBAR_PINS)
        return;
    pins[num_pins].title = w->title;
    pins[num_pins].win = w;
    pins[num_pins].reopen = reopen;
    num_pins++;
    wm_invalidate(taskbar_rect());
}

void taskbar_forget(const struct window *w)
{
    for (int i = 0; i < num_pins; i++)
        if (pins[i].win == w)
            pins[i].win = NULL;
}
