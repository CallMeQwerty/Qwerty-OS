#ifndef QWERTY_GUI_GFX_H
#define QWERTY_GUI_GFX_H

#include <stdint.h>

/* Linear 32-bit framebuffer through the Bochs/QEMU display adapter (BGA), with a
 * RAM back buffer. Drawing goes to the back buffer, clipped to the clip rect;
 * gfx_present() copies a rectangle to the screen. The mouse cursor lives only
 * on the screen, on top of whatever was presented.
 *
 * Drawing calls and the clip are relative to the origin, which is the screen's top
 * left corner unless gfx_set_origin moves it: the window manager moves it to a
 * window's content area while the window draws, so the window draws in its own
 * coordinates. gfx_present and the cursor always take screen coordinates. */

/* The back buffer comes from the kernel heap, sized to the mode. This only keeps its
 * size sane: 4096 x 4096 pixels, 64 MiB. */
#define GFX_MAX_PIXELS (4096u * 4096u)

/* The VGA ROM font: one byte per row, 16 rows per glyph. */
#define GFX_GLYPH_W 8
#define GFX_GLYPH_H 16

struct rect {
    int x, y, w, h;
};

static inline struct rect rect_make(int x, int y, int w, int h)
{
    struct rect r = { x, y, w, h };
    return r;
}

static inline int rect_empty(struct rect r)
{
    return r.w <= 0 || r.h <= 0;
}

static inline struct rect rect_intersect(struct rect a, struct rect b)
{
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w;
    int y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}

static inline struct rect rect_union(struct rect a, struct rect b)
{
    if (rect_empty(a))
        return b;
    if (rect_empty(b))
        return a;
    int x0 = a.x < b.x ? a.x : b.x;
    int y0 = a.y < b.y ? a.y : b.y;
    int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
    int y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}

static inline int rect_contains(struct rect r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/* Is a Bochs/QEMU display adapter with 32-bit support present? */
int  gfx_detect(void);

enum gfx_result {
    GFX_OK,
    GFX_NO_MEMORY,                              /* no back buffer, or no room to map the screen */
    GFX_REFUSED,                                /* the adapter does not do it */
};

/* Switches to w x h x 32, from text mode or from another mode. If it cannot, everything stays
 * as it was, screen included. After a switch the back buffer holds nothing: repaint the whole
 * screen. The cursor stays where it is, or at the nearest edge of a smaller screen. */
enum gfx_result gfx_set_mode(int w, int h);
/* The size of the screen, 0 in text mode. */
int  gfx_width(void);
int  gfx_height(void);
/* The framebuffer's physical address. */
uint32_t gfx_framebuffer(void);

void gfx_set_font(const uint8_t *font8x16);
/* Moves the origin to (x, y) on the screen. The clip stays where it is on the screen;
 * gfx_get_clip then returns it relative to the new origin. */
void gfx_set_origin(int x, int y);
/* Where the origin is on the screen, to restore it after a gfx_set_origin. */
void gfx_get_origin(int *x, int *y);
/* Sets the clip, relative to the origin; it is kept inside the screen. */
void gfx_set_clip(struct rect r);
struct rect gfx_get_clip(void);
/* Narrows the clip to its overlap with r, relative to the origin, so drawing stays inside
 * both. Returns the clip from before, for gfx_set_clip to restore it. */
struct rect gfx_narrow_clip(struct rect r);

void gfx_fill(int x, int y, int w, int h, uint32_t color);
void gfx_char(int x, int y, unsigned char c, uint32_t fg, uint32_t bg, int opaque);
void gfx_text(int x, int y, const char *s, uint32_t fg, uint32_t bg, int opaque);
/* Draws the set pixels of a w x h 1-bit bitmap in color and leaves the others as they are.
 * Each row is (w + 7) / 8 bytes, its leftmost pixel in the top bit of the first byte. */
void gfx_bitmap(int x, int y, int w, int h, const uint8_t *bits, uint32_t color);
/* Copies a picture of w x h pixels to (x, y). Each row starts stride pixels after the one before. */
void gfx_pixels(int x, int y, int w, int h, const uint32_t *pixels, int stride);

void gfx_present(struct rect r);
/* Colors of the arrow's outline and fill. Set them before the first gfx_cursor_move(). */
void gfx_set_cursor_colors(uint32_t outline, uint32_t fill);
void gfx_cursor_move(int x, int y);

#endif
