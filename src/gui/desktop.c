#include "gui/desktop.h"
#include "gui/gfx.h"
#include "gui/taskbar.h"
#include "gui/theme.h"

#include <stdint.h>

/* Blends two colors channel by channel, num/den of the way from a to b. */
static uint32_t color_mix(uint32_t a, uint32_t b, int num, int den)
{
    uint32_t mixed = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int ca = (int)((a >> shift) & 0xFF);
        int cb = (int)((b >> shift) & 0xFF);
        mixed |= (uint32_t)(ca + (cb - ca) * num / den) << shift;
    }
    return mixed;
}

struct rect desktop_rect(void)
{
    return rect_make(0, 0, gfx_width(), taskbar_rect().y);
}

void desktop_draw(struct rect r)
{
    const struct theme *t = theme_current();
    struct rect area = desktop_rect();          /* the gradient ends at the taskbar */
    int bottom = area.y + area.h;
    for (int y = r.y; y < r.y + r.h && y < bottom; y++)
        gfx_fill(r.x, y, r.w, 1,
                 color_mix(t->wallpaper_top, t->wallpaper_bottom, y - area.y, area.h));

    static const char label[] = "Qwerty OS " QWERTY_VERSION;
    gfx_text(area.x + area.w - GFX_GLYPH_W * (int)(sizeof(label) - 1) - t->desktop_label_margin,
             bottom - t->desktop_label_bottom, label, t->desktop_text, 0, 0);
}
