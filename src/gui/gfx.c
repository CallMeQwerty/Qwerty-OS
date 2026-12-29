#include "gui/gfx.h"
#include "drivers/bga.h"
#include "kernel/heap.h"
#include "kernel/vmm.h"

#include <stdint.h>

/* ---------- state ---------- */

static uint32_t *backbuf;                       /* width * height pixels, inside back_block */
static void *back_block;                        /* from the heap */
static uint32_t back_size;                      /* its size in bytes */
static uint8_t *lfb;
static uint32_t lfb_phys;
static uint32_t pitch;                          /* bytes per screen row */
static int width, height;                       /* 0 in text mode */
static struct rect clip;                        /* screen coordinates */
static int origin_x, origin_y;                  /* added to every drawing call's coordinates */
static const uint8_t *font;

static int cursor_x, cursor_y, cursor_shown;
static uint32_t cursor_outline, cursor_fill;

static inline void copy32(uint32_t *dst, const uint32_t *src, uint32_t n)
{
    __asm__ volatile ("rep movsl" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
}

static inline void fill32(uint32_t *dst, uint32_t value, uint32_t n)
{
    __asm__ volatile ("rep stosl" : "+D"(dst), "+c"(n) : "a"(value) : "memory");
}

/* Without KVM, QEMU finds the page of every access in a table that it indexes with the lowest bits
 * of the page's number. If the back buffer and the screen use the same entry, each pixel that
 * gfx_present copies throws the other page out, and it takes over ten times as long. The table has
 * from 2^6 to 2^20 entries (CPU_TLB_DYN_MIN_BITS and _MAX_BITS in QEMU 8.2) and changes its size
 * while QEMU runs. Pages whose numbers differ in their lowest 6 bits have two entries at every
 * size. */
#define TLB_PAGES 64u
#define BACK_ROOM (2 * VMM_PAGE_SIZE)           /* what place_back_buffer may need */

/* Where in a block of size bytes the bytes of the back buffer go, for a screen at address fb: on
 * the first page that cannot share an entry with the screen's. The rows of both have the same
 * length, so what holds for the first pixel holds for all. A block without the room is used from
 * its start: it works, and is slower at worst. */
static uint32_t *place_back_buffer(void *block, uint32_t size, uint32_t bytes, uintptr_t fb)
{
    uintptr_t start = (uintptr_t)block;
    uintptr_t at = (start + VMM_PAGE_SIZE - 1) & ~(uintptr_t)(VMM_PAGE_SIZE - 1);
    if ((at - fb) / VMM_PAGE_SIZE % TLB_PAGES == 0)
        at += VMM_PAGE_SIZE;
    return at - start + bytes <= size ? (uint32_t *)at : block;
}

int gfx_detect(void)
{
    return bga_detect();
}

enum gfx_result gfx_set_mode(int w, int h)
{
    if (!gfx_detect() || w <= 0 || h <= 0 || (uint64_t)w * (uint64_t)h > GFX_MAX_PIXELS)
        return GFX_REFUSED;
    /* Map the framebuffer and get the back buffer first, so that running out of memory leaves
     * the adapter alone. Its virtual width is the width we set, so a row is w * 4 bytes. */
    uint32_t bytes = (uint32_t)w * (uint32_t)h * 4;
    uint32_t fb_phys = bga_framebuffer();
    uintptr_t fb = vmm_map_device(fb_phys, bytes);
    uint32_t size = bytes + BACK_ROOM;
    void *block = fb ? kmalloc(size) : NULL;
    if (fb && !block) {
        size = bytes;                           /* without the choice of a place */
        block = kmalloc(size);
    }
    if (fb && !block && bytes <= back_size) {
        size = back_size;                       /* large enough, so there is always a way down */
        block = back_block;
    }
    if (!block)
        return GFX_NO_MEMORY;
    if (!bga_set_mode(w, h, 32)) {
        if (block != back_block)
            kfree(block);
        if (backbuf) {                          /* the mode before, with what it showed */
            bga_set_mode(width, height, 32);
            gfx_present(rect_make(0, 0, width, height));
        }
        return GFX_REFUSED;
    }

    void *old = back_block;
    back_block = block;
    back_size = size;
    backbuf = place_back_buffer(block, size, bytes, fb);
    width  = w;
    height = h;
    pitch  = (uint32_t)bga_virtual_width() * 4;
    lfb    = (uint8_t *)fb;
    lfb_phys = fb_phys;                         /* for the boot message */
    clip   = rect_make(0, 0, w, h);
    if (cursor_x > w - 1)
        cursor_x = w - 1;
    if (cursor_y > h - 1)
        cursor_y = h - 1;
    /* Last: if the heap panics, the new mode shows it. */
    if (block != old) {
        kfree(old);
    } else if (size > bytes + BACK_ROOM && (block = krealloc(old, bytes + BACK_ROOM))) {
        back_block = block;                     /* it gave back what is too much */
        back_size = bytes + BACK_ROOM;
        backbuf = place_back_buffer(block, back_size, bytes, fb);
    }
    return GFX_OK;
}

int gfx_width(void)  { return width; }
int gfx_height(void) { return height; }
uint32_t gfx_framebuffer(void) { return lfb_phys; }

void gfx_set_font(const uint8_t *font8x16)
{
    font = font8x16;
}

void gfx_set_origin(int x, int y)
{
    origin_x = x;
    origin_y = y;
}

void gfx_set_clip(struct rect r)
{
    clip = rect_intersect(rect_make(r.x + origin_x, r.y + origin_y, r.w, r.h),
                          rect_make(0, 0, width, height));
}

void gfx_get_origin(int *x, int *y)
{
    *x = origin_x;
    *y = origin_y;
}

struct rect gfx_get_clip(void)
{
    return rect_make(clip.x - origin_x, clip.y - origin_y, clip.w, clip.h);
}

struct rect gfx_narrow_clip(struct rect r)
{
    struct rect old = gfx_get_clip();
    gfx_set_clip(rect_intersect(old, r));
    return old;
}

/* ---------- drawing into the back buffer ---------- */

void gfx_fill(int x, int y, int w, int h, uint32_t color)
{
    struct rect r = rect_intersect(rect_make(x + origin_x, y + origin_y, w, h), clip);
    if (rect_empty(r))
        return;
    for (int row = r.y; row < r.y + r.h; row++)
        fill32(&backbuf[row * width + r.x], color, (uint32_t)r.w);
}

void gfx_char(int x, int y, unsigned char c, uint32_t fg, uint32_t bg, int opaque)
{
    if (!font)
        return;
    x += origin_x;
    y += origin_y;
    int x0 = clip.x, x1 = clip.x + clip.w;
    int y0 = clip.y, y1 = clip.y + clip.h;
    if (x + GFX_GLYPH_W <= x0 || x >= x1 || y + GFX_GLYPH_H <= y0 || y >= y1)
        return;

    const uint8_t *glyph = &font[c * GFX_GLYPH_H];
    for (int gy = 0; gy < GFX_GLYPH_H; gy++) {
        int py = y + gy;
        if (py < y0 || py >= y1)
            continue;
        uint32_t *line = &backbuf[py * width];
        uint8_t bits = glyph[gy];
        for (int gx = 0; gx < GFX_GLYPH_W; gx++) {
            int px = x + gx;
            if (px < x0 || px >= x1)
                continue;
            if (bits & (0x80 >> gx))
                line[px] = fg;
            else if (opaque)
                line[px] = bg;
        }
    }
}

void gfx_text(int x, int y, const char *s, uint32_t fg, uint32_t bg, int opaque)
{
    for (; *s; s++, x += GFX_GLYPH_W)
        gfx_char(x, y, (unsigned char)*s, fg, bg, opaque);
}

void gfx_bitmap(int x, int y, int w, int h, const uint8_t *bits, uint32_t color)
{
    int stride = (w + 7) / 8;
    x += origin_x;
    y += origin_y;
    for (int by = 0; by < h; by++) {
        int py = y + by;
        if (py < clip.y || py >= clip.y + clip.h)
            continue;
        const uint8_t *row = &bits[by * stride];
        for (int bx = 0; bx < w; bx++) {
            int px = x + bx;
            if (px >= clip.x && px < clip.x + clip.w && (row[bx / 8] & (0x80 >> (bx % 8))))
                backbuf[py * width + px] = color;
        }
    }
}

/* ---------- mouse cursor (drawn straight onto the screen) ---------- */

#define CURSOR_W 12
#define CURSOR_H 19

static const char *const cursor_shape[CURSOR_H] = {
    "X           ",
    "XX          ",
    "X.X         ",
    "X..X        ",
    "X...X       ",
    "X....X      ",
    "X.....X     ",
    "X......X    ",
    "X.......X   ",
    "X........X  ",
    "X.........X ",
    "X......XXXXX",
    "X...X..X    ",
    "X..XX..X    ",
    "X.X  X..X   ",
    "XX   X..X   ",
    "X     X..X  ",
    "      X..X  ",
    "       XX   ",
};

static struct rect cursor_rect(void)
{
    return rect_make(cursor_x, cursor_y, CURSOR_W, CURSOR_H);
}

static void draw_cursor(void)
{
    if (!cursor_shown)
        return;
    for (int cy = 0; cy < CURSOR_H; cy++) {
        int py = cursor_y + cy;
        if (py < 0 || py >= height)
            continue;
        uint32_t *line = (uint32_t *)(lfb + (uint32_t)py * pitch);
        for (int cx = 0; cx < CURSOR_W; cx++) {
            int px = cursor_x + cx;
            if (px < 0 || px >= width)
                continue;
            char p = cursor_shape[cy][cx];
            if (p == 'X')
                line[px] = cursor_outline;
            else if (p == '.')
                line[px] = cursor_fill;
        }
    }
}

/* ---------- back buffer -> screen ---------- */

void gfx_present(struct rect r)
{
    r = rect_intersect(r, rect_make(0, 0, width, height));
    if (rect_empty(r))
        return;
    for (int row = r.y; row < r.y + r.h; row++)
        copy32((uint32_t *)(lfb + (uint32_t)row * pitch) + r.x,
               &backbuf[row * width + r.x], (uint32_t)r.w);
    if (cursor_shown && !rect_empty(rect_intersect(r, cursor_rect())))
        draw_cursor();
}

void gfx_set_cursor_colors(uint32_t outline, uint32_t fill)
{
    cursor_outline = outline;
    cursor_fill = fill;
}

void gfx_cursor_move(int x, int y)
{
    struct rect old = cursor_rect();
    int was_shown = cursor_shown;
    cursor_x = x;
    cursor_y = y;
    cursor_shown = 1;
    if (was_shown)
        gfx_present(old);                       /* erase the old one */
    draw_cursor();
}
