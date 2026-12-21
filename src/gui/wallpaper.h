#ifndef QWERTY_GUI_WALLPAPER_H
#define QWERTY_GUI_WALLPAPER_H

#include "gui/gfx.h"

#include <stdint.h>

/* The desktop's wallpaper: built-in gradients and patterns, drawn behind the windows.
 * Every wallpaper has colors for the light and for the dark theme, so a theme switch
 * changes the wallpaper too. The design guidelines (docs/design/README.md) list them,
 * with the contrast of the version label on each.
 *
 * Drawing has to be cheap, because the desktop is redrawn under every damaged rect
 * while a window is dragged. Both kinds draw with fills only. A version that rendered
 * patterns into a buffer once and copied rows from it measured slower in QEMU, and a
 * table of precomputed gradient rows gained nothing measurable.
 * - a gradient fills each row of the rect with that row's blend of its two colors;
 * - a pattern fills the rect with its background, then fills the detail rectangles of
 *   the tiles that the rect touches.
 * Images, once BMP and JPEG decoding exist (v0.7.0), will be a third kind: decoded and
 * scaled to the desktop once, when the image is chosen, into a buffer that drawing
 * copies from. */

enum wallpaper_kind {
    WALLPAPER_GRADIENT,                 /* a vertical blend between two colors */
    WALLPAPER_PATTERN,                  /* a tile repeated from the top left corner */
};

/* A wallpaper's colors in one theme. A gradient blends from base in its top row to
 * detail, which it reaches at its bottom edge. A pattern fills with base and draws its
 * lines or dots in detail. */
struct wallpaper_colors {
    uint32_t base;
    uint32_t detail;
};

struct wallpaper {
    const char *name;                   /* lower case, for the shell's wallpaper command */
    enum wallpaper_kind kind;
    struct wallpaper_colors light, dark;
    /* Patterns only: the tile's size in pixels, and the rectangles of the tile, in tile
     * coordinates, that have the detail color. A mark must lie inside its tile: drawing
     * visits only the tiles that the damaged rect touches, so a mark reaching into the
     * next tile would be cut off where the desktop is repainted in parts. */
    int tile_w, tile_h;
    const struct rect *marks;
    int num_marks;
};

#define WALLPAPER_COUNT 6

/* The WALLPAPER_COUNT built-in wallpapers. The first one, horizon, is the default. */
extern const struct wallpaper wallpapers[];

const struct wallpaper *wallpaper_get(void);

/* Switches to another wallpaper and runs the listeners. */
void wallpaper_set(const struct wallpaper *w);

/* Functions called after every switch, up to LISTENERS_MAX (lib/listeners.h): the GUI
 * repaints the desktop from its own, and UI Settings updates its list and its preview
 * from its own while its window is open. Adding returns -1 if the list is full or being
 * called, as listeners_add does; the caller panics then. */
int wallpaper_add_listener(void (*fn)(void)) __attribute__((warn_unused_result));
void wallpaper_remove_listener(void (*fn)(void));

/* Does a desktop show the wallpaper? The GUI adds the first listener and windows add the
 * others, so this is 0 in text mode, where a switch changes nothing on screen. */
int wallpaper_is_shown(void);

/* Draws the part of w that lies inside both area and r; as every drawing call, it is
 * also clipped to the clip rect. area is where w lies, and the drawing is anchored to it,
 * whatever r is: a gradient reaches its bottom color at area's bottom edge, and a
 * pattern's tiles start at area's top left corner. The desktop passes the area above
 * the taskbar and the damaged rect; UI Settings can draw a preview of any wallpaper into
 * a small area. w need not be the current wallpaper. */
void wallpaper_draw(const struct wallpaper *w, struct rect area, struct rect r);

#endif
