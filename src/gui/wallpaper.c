#include "gui/wallpaper.h"
#include "gui/gfx.h"
#include "gui/theme.h"
#include "lib/listeners.h"

#include <stddef.h>
#include <stdint.h>

/* ---------- the built-in wallpapers ---------- */

/* Blueprint: 1-pixel lines every 32 pixels, on the 4 px grid of the design. They run
 * through the middle of each tile, so the grid is centered on the screen, with margins
 * of 16 and 15 pixels on every side. */
static const struct rect grid_marks[] = { { 0, 16, 32, 1 }, { 16, 0, 1, 32 } };

/* Pegboard: brown hardboard with a 2x2 dot in the middle of every 16x16 square. */
static const struct rect dot_marks[] = { { 7, 7, 2, 2 } };

#define MARKS(m) .marks = (m), .num_marks = (int)(sizeof(m) / sizeof((m)[0]))

/* clang-format off */

/* The wallpapers of the design guidelines. Every color is dark enough for the version
 * label (desktop-text) to keep 4.5:1 on it, and in the dark theme for the light grey
 * window frame to keep 3:1. A solid wallpaper is a gradient between equal colors. */
const struct wallpaper wallpapers[] = {
    { .name  = "horizon",   .kind = WALLPAPER_GRADIENT,
      .light = { 0x102850, 0x3C6EA0 }, .dark = { 0x0B1730, 0x1F3D63 } },
    { .name  = "dusk",      .kind = WALLPAPER_GRADIENT,
      .light = { 0x1E1A3C, 0x844E74 }, .dark = { 0x110E22, 0x3A2338 } },
    { .name  = "lagoon",    .kind = WALLPAPER_GRADIENT,
      .light = { 0x0A2A2E, 0x2A6E68 }, .dark = { 0x06191B, 0x163C3A } },
    { .name  = "blueprint", .kind = WALLPAPER_PATTERN,
      .light = { 0x1F4A7A, 0x3A6698 }, .dark = { 0x0E1E33, 0x1C3556 },
      .tile_w = 32, .tile_h = 32, MARKS(grid_marks) },
    { .name  = "pegboard",  .kind = WALLPAPER_PATTERN,
      .light = { 0x4E3D2C, 0x6E5840 }, .dark = { 0x221A12, 0x3E3124 },
      .tile_w = 16, .tile_h = 16, MARKS(dot_marks) },
    { .name  = "slate",     .kind = WALLPAPER_GRADIENT,
      .light = { 0x3E4A5C, 0x3E4A5C }, .dark = { 0x1A2029, 0x1A2029 } },
};
_Static_assert(sizeof(wallpapers) / sizeof(wallpapers[0]) == WALLPAPER_COUNT,
               "WALLPAPER_COUNT must match the wallpaper table");

/* clang-format on */

static const struct wallpaper *current = &wallpapers[0];
static struct listeners listeners;

const struct wallpaper *wallpaper_get(void)
{
    return current;
}

void wallpaper_set(const struct wallpaper *w)
{
    current = w;
    listeners_call(&listeners);
}

int wallpaper_add_listener(void (*fn)(void))
{
    return listeners_add(&listeners, fn);
}

void wallpaper_remove_listener(void (*fn)(void))
{
    listeners_remove(&listeners, fn);
}

int wallpaper_is_shown(void)
{
    return listeners.count > 0;
}

/* ---------- drawing ---------- */

/* Blends two colors channel by channel, num/den of the way from a to b. The division
 * truncates toward zero, as the desktop's first gradient did, so horizon looks exactly
 * as the desktop did before there were other wallpapers. */
static uint32_t mix(uint32_t a, uint32_t b, int num, int den)
{
    uint32_t mixed = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int ca = (int)((a >> shift) & 0xFF);
        int cb = (int)((b >> shift) & 0xFF);
        mixed |= (uint32_t)(ca + (cb - ca) * num / den) << shift;
    }
    return mixed;
}

/* Each row's color is blended as the row is drawn. Three divisions per row cost nothing
 * next to filling the row: a table of row colors, computed once, measured no faster. */
static void draw_gradient(const struct wallpaper_colors *c, struct rect area, struct rect r)
{
    for (int y = r.y; y < r.y + r.h; y++)
        gfx_fill(r.x, y, r.w, 1, mix(c->base, c->detail, y - area.y, area.h));
}

static void draw_pattern(const struct wallpaper *w, const struct wallpaper_colors *c,
                         struct rect area, struct rect r)
{
    gfx_fill(r.x, r.y, r.w, r.h, c->base);

    /* The tiles that r touches, counted from area's top left corner. */
    int tx0 = (r.x - area.x) / w->tile_w, tx1 = (r.x + r.w - 1 - area.x) / w->tile_w;
    int ty0 = (r.y - area.y) / w->tile_h, ty1 = (r.y + r.h - 1 - area.y) / w->tile_h;
    for (int ty = ty0; ty <= ty1; ty++) {
        for (int tx = tx0; tx <= tx1; tx++) {
            int x = area.x + tx * w->tile_w, y = area.y + ty * w->tile_h;
            for (int i = 0; i < w->num_marks; i++) {
                const struct rect *m = &w->marks[i];
                struct rect d = rect_intersect(rect_make(x + m->x, y + m->y, m->w, m->h), r);
                if (!rect_empty(d))
                    gfx_fill(d.x, d.y, d.w, d.h, c->detail);
            }
        }
    }
}

void wallpaper_draw(const struct wallpaper *w, struct rect area, struct rect r)
{
    r = rect_intersect(area, r);
    if (rect_empty(r))
        return;
    const struct wallpaper_colors *c = theme_get_mode() == THEME_DARK ? &w->dark : &w->light;
    if (w->kind == WALLPAPER_GRADIENT)
        draw_gradient(c, area, r);
    else
        draw_pattern(w, c, area, r);
}
