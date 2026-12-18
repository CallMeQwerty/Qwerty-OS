#include "gui/taskbar.h"
#include "drivers/rtc.h"
#include "gui/gfx.h"
#include "gui/theme.h"
#include "gui/wm.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

struct rect taskbar_rect(void)
{
    const struct theme *t = theme_current();
    return rect_make(0, gfx_height() - t->taskbar_h, gfx_width(), t->taskbar_h);
}

/* The button of the window at index i in the list of windows, oldest first. */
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

    int i = 0;
    for (struct window *w = wm_first(); w; w = wm_next(w), i++) {
        struct rect b = button_rect(i);
        uint32_t bg = w == focus    ? t->taskbar_button_active
                      : w->visible ? t->taskbar_button
                                   : t->taskbar_button_closed;
        gfx_fill(b.x, b.y, b.w, b.h, bg);
        gfx_text(b.x + t->taskbar_button_pad, b.y + (b.h - GFX_GLYPH_H) / 2, w->title,
                 w->visible ? t->taskbar_text : t->taskbar_text_dim, 0, 0);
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
    int i = 0;
    for (struct window *w = wm_first(); w; w = wm_next(w), i++) {
        if (!rect_contains(button_rect(i), x, y))
            continue;
        if (!w->visible || wm_focused() != w)
            wm_raise(w);                        /* open or bring to front */
        else
            wm_hide(w);                         /* already in front: put away */
        return;
    }
}

void taskbar_every_second(void)
{
    wm_invalidate(clock_rect());
}
