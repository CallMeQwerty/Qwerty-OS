#include "gui/desktop.h"
#include "gui/gfx.h"
#include "gui/taskbar.h"
#include "gui/theme.h"
#include "gui/wallpaper.h"

struct rect desktop_rect(void)
{
    return rect_make(0, 0, gfx_width(), taskbar_rect().y);
}

void desktop_draw(struct rect r)
{
    const struct theme *t = theme_current();
    struct rect area = desktop_rect();
    int bottom = area.y + area.h;
    /* Anchored to the whole desktop, not to r: a gradient and a pattern's tiles must line
     * up across repaints of different parts. */
    wallpaper_draw(wallpaper_get(), area, r);

    static const char label[] = "Qwerty OS " QWERTY_VERSION;
    gfx_text(area.x + area.w - GFX_GLYPH_W * (int)(sizeof(label) - 1) - t->desktop_label_margin,
             bottom - t->desktop_label_bottom, label, t->desktop_text, 0, 0);
}
