#include "gui/gfx.h"
#include "arch/x86/io.h"

#include <stdint.h>

/* ---------- Bochs Graphics Adapter (QEMU -vga std, Bochs, VirtualBox) ---------- */

#define BGA_INDEX 0x01CE
#define BGA_DATA  0x01CF

enum {
    BGA_ID, BGA_XRES, BGA_YRES, BGA_BPP, BGA_ENABLE,
    BGA_BANK, BGA_VIRT_WIDTH, BGA_VIRT_HEIGHT, BGA_X_OFFSET, BGA_Y_OFFSET,
};

#define BGA_ENABLED      0x01
#define BGA_LFB_ENABLED  0x40

static void bga_write(uint16_t index, uint16_t value)
{
    outw(BGA_INDEX, index);
    outw(BGA_DATA, value);
}

static uint16_t bga_read(uint16_t index)
{
    outw(BGA_INDEX, index);
    return inw(BGA_DATA);
}

static uint32_t pci_read(unsigned bus, unsigned dev, unsigned fn, unsigned offset)
{
    outl(0xCF8, 0x80000000u | bus << 16 | dev << 11 | fn << 8 | (offset & 0xFC));
    return inl(0xCFC);
}

/* The framebuffer address is BAR 0 of the display adapter's PCI function. */
static uint32_t find_framebuffer(void)
{
    for (unsigned bus = 0; bus < 256; bus++) {
        for (unsigned dev = 0; dev < 32; dev++) {
            uint32_t id = pci_read(bus, dev, 0, 0x00);
            if ((id & 0xFFFF) == 0xFFFF)
                continue;
            if (id == 0x11111234 ||             /* QEMU/Bochs std VGA: 1234:1111 */
                id == 0xBEEF80EE)               /* VirtualBox VGA: 80ee:beef */
                return pci_read(bus, dev, 0, 0x10) & 0xFFFFFFF0u;
        }
    }
    return 0xE0000000u;                         /* Bochs' fixed default */
}

/* ---------- state ---------- */

static uint32_t backbuf[GFX_MAX_W * GFX_MAX_H];
static uint8_t *lfb;
static uint32_t pitch;                          /* bytes per screen row */
static int width, height;
static struct rect clip;
static const uint8_t *font;

static int cursor_x, cursor_y, cursor_shown;

static inline void copy32(uint32_t *dst, const uint32_t *src, uint32_t n)
{
    __asm__ volatile ("rep movsl" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
}

static inline void fill32(uint32_t *dst, uint32_t value, uint32_t n)
{
    __asm__ volatile ("rep stosl" : "+D"(dst), "+c"(n) : "a"(value) : "memory");
}

int gfx_detect(void)
{
    uint16_t id = bga_read(BGA_ID);
    return id >= 0xB0C2 && id <= 0xB0CF;        /* 0xB0C2+ supports 32 bpp */
}

int gfx_init(int w, int h)
{
    if (!gfx_detect() || w > GFX_MAX_W || h > GFX_MAX_H)
        return 0;

    bga_write(BGA_ENABLE, 0);
    bga_write(BGA_XRES, (uint16_t)w);
    bga_write(BGA_YRES, (uint16_t)h);
    bga_write(BGA_BPP, 32);
    bga_write(BGA_ENABLE, BGA_ENABLED | BGA_LFB_ENABLED);

    if (bga_read(BGA_XRES) != w || bga_read(BGA_YRES) != h || bga_read(BGA_BPP) != 32) {
        bga_write(BGA_ENABLE, 0);
        return 0;
    }

    width  = w;
    height = h;
    pitch  = (uint32_t)bga_read(BGA_VIRT_WIDTH) * 4;
    lfb    = (uint8_t *)(uintptr_t)find_framebuffer();
    clip   = rect_make(0, 0, w, h);
    return 1;
}

int gfx_width(void)  { return width; }
int gfx_height(void) { return height; }
uint32_t gfx_framebuffer(void) { return (uint32_t)(uintptr_t)lfb; }

void gfx_set_font(const uint8_t *font8x16)
{
    font = font8x16;
}

void gfx_set_clip(struct rect r)
{
    clip = rect_intersect(r, rect_make(0, 0, width, height));
}

struct rect gfx_get_clip(void)
{
    return clip;
}

/* ---------- drawing into the back buffer ---------- */

void gfx_fill(int x, int y, int w, int h, uint32_t color)
{
    struct rect r = rect_intersect(rect_make(x, y, w, h), clip);
    if (rect_empty(r))
        return;
    for (int row = r.y; row < r.y + r.h; row++)
        fill32(&backbuf[row * width + r.x], color, (uint32_t)r.w);
}

void gfx_char(int x, int y, unsigned char c, uint32_t fg, uint32_t bg, int opaque)
{
    if (!font)
        return;
    int x0 = clip.x, x1 = clip.x + clip.w;
    int y0 = clip.y, y1 = clip.y + clip.h;
    if (x + 8 <= x0 || x >= x1 || y + 16 <= y0 || y >= y1)
        return;

    const uint8_t *glyph = &font[c * 16];
    for (int gy = 0; gy < 16; gy++) {
        int py = y + gy;
        if (py < y0 || py >= y1)
            continue;
        uint32_t *line = &backbuf[py * width];
        uint8_t bits = glyph[gy];
        for (int gx = 0; gx < 8; gx++) {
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
    for (; *s; s++, x += 8)
        gfx_char(x, y, (unsigned char)*s, fg, bg, opaque);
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
                line[px] = 0x000000;
            else if (p == '.')
                line[px] = 0xFFFFFF;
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
