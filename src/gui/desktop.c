#include "gui/desktop.h"
#include "gui/gfx.h"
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

void desktop_draw(struct rect r)
{
    const struct theme *t = theme_current();
    int area_h = gfx_height() - t->taskbar_h;   /* the gradient ends at the taskbar */
    for (int y = r.y; y < r.y + r.h && y < area_h; y++)
        gfx_fill(r.x, y, r.w, 1, color_mix(t->wallpaper_top, t->wallpaper_bottom, y, area_h));

    static const char label[] = "Qwerty OS " QWERTY_VERSION;
    gfx_text(gfx_width() - GFX_GLYPH_W * (int)(sizeof(label) - 1) - t->desktop_label_margin,
             area_h - t->desktop_label_bottom, label, t->desktop_text, 0, 0);
}
