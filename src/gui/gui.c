#include "gui/gui.h"
#include "drivers/keyboard.h"
#include "drivers/mouse.h"
#include "drivers/rtc.h"
#include "drivers/serial.h"
#include "drivers/timer.h"
#include "drivers/vga.h"
#include "gui/gfx.h"
#include "kernel/console.h"
#include "kernel/memory.h"
#include "kernel/multiboot.h"
#include "lib/printf.h"
#include "shell/shell.h"

#include <stdint.h>

#define SCREEN_W   1024
#define SCREEN_H   768
#define TASKBAR_H  32
#define TITLE_H    24
#define BORDER     2
#define CLOSE_SIZE 16
#define LINE_H     18

#define RGB(r, g, b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

#define COL_FRAME        RGB(24, 24, 32)
#define COL_TITLE_ACTIVE RGB(45, 95, 168)
#define COL_TITLE_IDLE   RGB(105, 105, 115)
#define COL_CLOSE_ACTIVE RGB(196, 60, 46)
#define COL_CLOSE_IDLE   RGB(140, 140, 150)
#define COL_PANEL        RGB(238, 238, 242)
#define COL_PANEL_TEXT   RGB(30, 30, 36)
#define COL_WHITE        RGB(255, 255, 255)
#define COL_TASKBAR      RGB(28, 28, 38)
#define COL_TASKBAR_EDGE RGB(80, 80, 96)
#define COL_BTN_ACTIVE   RGB(60, 110, 180)
#define COL_BTN_OPEN     RGB(64, 64, 76)
#define COL_BTN_CLOSED   RGB(40, 40, 50)
#define COL_BTN_TEXT_DIM RGB(150, 150, 160)
#define COL_LOGO         RGB(127, 178, 255)

/* The 16 VGA text colors, so the terminal looks like the text console. */
static const uint32_t vga_palette[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

/* ---------- windows ---------- */

enum { WIN_TERMINAL, WIN_SYSTEM, WIN_WELCOME, NUM_WINDOWS };

struct window {
    const char *title;
    int x, y, w, h;                             /* outer frame, screen coordinates */
    int visible;
    void (*draw)(int ox, int oy);               /* paints the content area */
};

static void draw_terminal(int ox, int oy);
static void draw_system(int ox, int oy);
static void draw_welcome(int ox, int oy);

#define FRAME_W(content_w) ((content_w) + 2 * BORDER)
#define FRAME_H(content_h) ((content_h) + TITLE_H + BORDER)
#define TERM_W (CONSOLE_COLS * 8)
#define TERM_H (CONSOLE_ROWS * 16)

static struct window windows[NUM_WINDOWS] = {
    [WIN_TERMINAL] = { "Terminal", 30, 40, FRAME_W(TERM_W), FRAME_H(TERM_H), 1, draw_terminal },
    [WIN_SYSTEM]   = { "System", 700, 40, FRAME_W(300), FRAME_H(112), 1, draw_system },
    [WIN_WELCOME]  = { "Welcome", 680, 230, FRAME_W(324), FRAME_H(130), 1, draw_welcome },
};

/* Bottom to top. The top visible window has the focus. */
static int zorder[NUM_WINDOWS] = { WIN_SYSTEM, WIN_WELCOME, WIN_TERMINAL };

static uint16_t term_cells[CONSOLE_COLS * CONSOLE_ROWS];
static uint8_t font[256 * 16];
static const struct multiboot_info *boot_info;
static uint32_t usable_mib;

static int mouse_x = SCREEN_W / 2, mouse_y = SCREEN_H / 2, mouse_buttons;
static int drag_win = -1, drag_dx, drag_dy;

static struct rect dirty;

/* ---------- geometry ---------- */

static struct rect screen_rect(void)
{
    return rect_make(0, 0, SCREEN_W, SCREEN_H);
}

static struct rect frame_rect(int i)
{
    return rect_make(windows[i].x, windows[i].y, windows[i].w, windows[i].h);
}

static struct rect content_rect(int i)
{
    const struct window *w = &windows[i];
    return rect_make(w->x + BORDER, w->y + TITLE_H, w->w - 2 * BORDER, w->h - TITLE_H - BORDER);
}

static struct rect close_rect(int i)
{
    const struct window *w = &windows[i];
    return rect_make(w->x + w->w - BORDER - 4 - CLOSE_SIZE, w->y + (TITLE_H - CLOSE_SIZE) / 2,
                     CLOSE_SIZE, CLOSE_SIZE);
}

static struct rect taskbar_rect(void)
{
    return rect_make(0, SCREEN_H - TASKBAR_H, SCREEN_W, TASKBAR_H);
}

static struct rect taskbar_button(int i)
{
    return rect_make(110 + i * 130, SCREEN_H - TASKBAR_H + 4, 120, TASKBAR_H - 8);
}

static struct rect clock_rect(void)
{
    return rect_make(SCREEN_W - 84, SCREEN_H - TASKBAR_H, 84, TASKBAR_H);
}

/* ---------- damage tracking ---------- */

static void invalidate(struct rect r)
{
    dirty = rect_union(dirty, rect_intersect(r, screen_rect()));
}

static int top_window(void)
{
    for (int z = NUM_WINDOWS - 1; z >= 0; z--)
        if (windows[zorder[z]].visible)
            return zorder[z];
    return -1;
}

/* Focus changes recolor title bars and taskbar buttons, so repaint those windows too. */
static void focus_changed(int old_top)
{
    int new_top = top_window();
    if (old_top >= 0)
        invalidate(frame_rect(old_top));
    if (new_top >= 0)
        invalidate(frame_rect(new_top));
    invalidate(taskbar_rect());
}

static void raise_window(int i)
{
    int old_top = top_window();
    int z = 0;
    while (zorder[z] != i)
        z++;
    for (; z < NUM_WINDOWS - 1; z++)
        zorder[z] = zorder[z + 1];
    zorder[NUM_WINDOWS - 1] = i;
    windows[i].visible = 1;
    focus_changed(old_top);
}

static void hide_window(int i)
{
    int old_top = top_window();
    windows[i].visible = 0;
    invalidate(frame_rect(i));
    focus_changed(old_top);
}

static void move_window(int i, int x, int y)
{
    struct window *w = &windows[i];
    /* Keep part of the title bar on screen so the window can always be grabbed. */
    if (x < 60 - w->w)
        x = 60 - w->w;
    if (x > SCREEN_W - 60)
        x = SCREEN_W - 60;
    if (y < 0)
        y = 0;
    if (y > SCREEN_H - TASKBAR_H - TITLE_H)
        y = SCREEN_H - TASKBAR_H - TITLE_H;
    if (x == w->x && y == w->y)
        return;
    invalidate(frame_rect(i));
    w->x = x;
    w->y = y;
    invalidate(frame_rect(i));
}

/* ---------- painting ---------- */

static void draw_desktop(void)
{
    struct rect clip = gfx_get_clip();
    int area_h = SCREEN_H - TASKBAR_H;
    for (int y = clip.y; y < clip.y + clip.h && y < area_h; y++) {
        /* vertical gradient, deep blue to steel blue */
        uint32_t r = 16 + (44 * (uint32_t)y) / (uint32_t)area_h;
        uint32_t g = 40 + (70 * (uint32_t)y) / (uint32_t)area_h;
        uint32_t b = 80 + (80 * (uint32_t)y) / (uint32_t)area_h;
        gfx_fill(clip.x, y, clip.w, 1, RGB(r, g, b));
    }
    static const char label[] = "Qwerty OS " QWERTY_VERSION;
    gfx_text(SCREEN_W - 8 * (int)(sizeof(label) - 1) - 12, area_h - 26, label,
             RGB(170, 200, 235), 0, 0);
}

static void draw_window(int i, int active)
{
    const struct window *w = &windows[i];

    gfx_fill(w->x, w->y, w->w, w->h, COL_FRAME);
    gfx_fill(w->x + BORDER, w->y + BORDER, w->w - 2 * BORDER, TITLE_H - BORDER,
             active ? COL_TITLE_ACTIVE : COL_TITLE_IDLE);
    gfx_text(w->x + 10, w->y + (TITLE_H - 16) / 2, w->title, COL_WHITE, 0, 0);

    struct rect cb = close_rect(i);
    gfx_fill(cb.x, cb.y, cb.w, cb.h, active ? COL_CLOSE_ACTIVE : COL_CLOSE_IDLE);
    gfx_char(cb.x + (CLOSE_SIZE - 8) / 2, cb.y, 'x', COL_WHITE, 0, 0);

    struct rect cr = content_rect(i);
    struct rect saved = gfx_get_clip();
    struct rect inner = rect_intersect(saved, cr);
    if (!rect_empty(inner)) {
        gfx_set_clip(inner);
        gfx_fill(cr.x, cr.y, cr.w, cr.h, COL_PANEL);
        w->draw(cr.x, cr.y);
        gfx_set_clip(saved);
    }
}

static void draw_taskbar(void)
{
    struct rect tb = taskbar_rect();
    int top = top_window();

    gfx_fill(tb.x, tb.y, tb.w, tb.h, COL_TASKBAR);
    gfx_fill(tb.x, tb.y, tb.w, 1, COL_TASKBAR_EDGE);
    gfx_text(14, tb.y + 8, "Qwerty OS", COL_LOGO, 0, 0);

    for (int i = 0; i < NUM_WINDOWS; i++) {
        struct rect b = taskbar_button(i);
        uint32_t bg = i == top ? COL_BTN_ACTIVE : windows[i].visible ? COL_BTN_OPEN : COL_BTN_CLOSED;
        gfx_fill(b.x, b.y, b.w, b.h, bg);
        gfx_text(b.x + 10, b.y + (b.h - 16) / 2, windows[i].title,
                 windows[i].visible ? COL_WHITE : COL_BTN_TEXT_DIM, 0, 0);
    }

    int h, m, s;
    char buf[16];
    rtc_time(&h, &m, &s);
    ksnprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, s);
    struct rect c = clock_rect();
    gfx_text(c.x + 6, c.y + 8, buf, COL_WHITE, 0, 0);
}

static void compose(void)
{
    if (rect_empty(dirty))
        return;
    gfx_set_clip(dirty);
    draw_desktop();
    int top = top_window();
    for (int z = 0; z < NUM_WINDOWS; z++) {
        int i = zorder[z];
        if (windows[i].visible)
            draw_window(i, i == top);
    }
    draw_taskbar();
    gfx_set_clip(screen_rect());
    gfx_present(dirty);
    dirty = rect_make(0, 0, 0, 0);
}

/* ---------- window contents ---------- */

static void draw_terminal(int ox, int oy)
{
    struct rect clip = gfx_get_clip();
    int c0 = (clip.x - ox) / 8, c1 = (clip.x + clip.w - 1 - ox) / 8;
    int r0 = (clip.y - oy) / 16, r1 = (clip.y + clip.h - 1 - oy) / 16;
    if (c0 < 0) c0 = 0;
    if (r0 < 0) r0 = 0;
    if (c1 > CONSOLE_COLS - 1) c1 = CONSOLE_COLS - 1;
    if (r1 > CONSOLE_ROWS - 1) r1 = CONSOLE_ROWS - 1;

    const volatile uint16_t *cells = console_cells();
    for (int r = r0; r <= r1; r++) {
        for (int c = c0; c <= c1; c++) {
            uint16_t v = cells[r * CONSOLE_COLS + c];
            uint8_t attr = (uint8_t)(v >> 8);
            gfx_char(ox + c * 8, oy + r * 16, (unsigned char)(v & 0xFF),
                     vga_palette[attr & 0x0F], vga_palette[attr >> 4], 1);
        }
    }

    int cr, cc;
    console_cursor(&cr, &cc);
    if (cr >= r0 && cr <= r1 && cc < CONSOLE_COLS) {
        uint8_t attr = (uint8_t)(cells[cr * CONSOLE_COLS + cc] >> 8);
        gfx_fill(ox + cc * 8, oy + cr * 16 + 13, 8, 2, vga_palette[attr & 0x0F]);
    }
}

static void draw_system(int ox, int oy)
{
    char buf[48];
    int x = ox + 10, y = oy + 10;
    uint32_t secs = timer_ticks() / TIMER_HZ;
    int h, m, s;
    rtc_time(&h, &m, &s);

    ksnprintf(buf, sizeof(buf), "Memory:  %u MiB usable", usable_mib);
    gfx_text(x, y, buf, COL_PANEL_TEXT, 0, 0);
    y += LINE_H;
    ksnprintf(buf, sizeof(buf), "Screen:  %dx%d, 32-bit", SCREEN_W, SCREEN_H);
    gfx_text(x, y, buf, COL_PANEL_TEXT, 0, 0);
    y += LINE_H;
    ksnprintf(buf, sizeof(buf), "Uptime:  %u:%02u:%02u", secs / 3600, (secs / 60) % 60, secs % 60);
    gfx_text(x, y, buf, COL_PANEL_TEXT, 0, 0);
    y += LINE_H;
    ksnprintf(buf, sizeof(buf), "Clock:   %02d:%02d:%02d", h, m, s);
    gfx_text(x, y, buf, COL_PANEL_TEXT, 0, 0);
    y += LINE_H;
    const char *loader = (boot_info->flags & MB_INFO_LOADER_NAME)
                         ? (const char *)(uintptr_t)boot_info->boot_loader_name : "unknown";
    ksnprintf(buf, sizeof(buf), "Booted:  %s", loader);
    gfx_text(x, y, buf, COL_PANEL_TEXT, 0, 0);
}

static void draw_welcome(int ox, int oy)
{
    static const char *const lines[] = {
        "Welcome to Qwerty OS!",
        "",
        "- Drag windows by their title bar.",
        "- Click x to close, taskbar to reopen.",
        "- Type in the Terminal: try 'help'.",
        "- Ctrl+Alt+G frees the mouse (QEMU).",
    };
    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
        gfx_text(ox + 10, oy + 10 + (int)i * LINE_H, lines[i],
                 i == 0 ? COL_TITLE_ACTIVE : COL_PANEL_TEXT, 0, 0);
}

/* ---------- input ---------- */

static void on_click(int x, int y)
{
    if (rect_contains(taskbar_rect(), x, y)) {
        for (int i = 0; i < NUM_WINDOWS; i++) {
            if (!rect_contains(taskbar_button(i), x, y))
                continue;
            if (!windows[i].visible || top_window() != i)
                raise_window(i);                /* open or bring to front */
            else
                hide_window(i);                 /* already in front: put away */
            return;
        }
        return;
    }

    for (int z = NUM_WINDOWS - 1; z >= 0; z--) {
        int i = zorder[z];
        if (!windows[i].visible || !rect_contains(frame_rect(i), x, y))
            continue;
        if (top_window() != i)
            raise_window(i);
        if (rect_contains(close_rect(i), x, y)) {
            hide_window(i);
        } else if (y < windows[i].y + TITLE_H) {
            drag_win = i;
            drag_dx = x - windows[i].x;
            drag_dy = y - windows[i].y;
        }
        return;
    }
}

static void handle_mouse(void)
{
    struct mouse_event e;
    int moved = 0;

    while (mouse_poll(&e)) {
        int was = mouse_buttons;
        mouse_buttons = e.buttons;

        if (e.dx || e.dy) {
            mouse_x += e.dx;
            mouse_y += e.dy;
            if (mouse_x < 0) mouse_x = 0;
            if (mouse_y < 0) mouse_y = 0;
            if (mouse_x > SCREEN_W - 1) mouse_x = SCREEN_W - 1;
            if (mouse_y > SCREEN_H - 1) mouse_y = SCREEN_H - 1;
            moved = 1;
            if (drag_win >= 0)
                move_window(drag_win, mouse_x - drag_dx, mouse_y - drag_dy);
        }
        if ((mouse_buttons & 1) && !(was & 1))
            on_click(mouse_x, mouse_y);
        if (!(mouse_buttons & 1))
            drag_win = -1;
    }
    if (moved)
        gfx_cursor_move(mouse_x, mouse_y);
}

static void handle_keys(void)
{
    int c;
    /* Keyboard input goes to the terminal only when it has the focus. */
    while ((c = keyboard_poll()) >= 0)
        if (top_window() == WIN_TERMINAL)
            shell_input((char)c);
    /* Serial input always reaches the shell (that is how the tests drive it). */
    while ((c = serial_getkey()) >= 0)
        shell_input((char)c);
}

static void sync_terminal(void)
{
    int first, last;
    if (!console_take_dirty(&first, &last) || !windows[WIN_TERMINAL].visible)
        return;
    struct rect cr = content_rect(WIN_TERMINAL);
    invalidate(rect_make(cr.x, cr.y + first * 16, cr.w, (last - first + 1) * 16));
}

/* Before a kernel panic halts the CPU: bring the terminal up and paint everything. */
static void panic_repaint(void)
{
    drag_win = -1;
    raise_window(WIN_TERMINAL);
    invalidate(screen_rect());
    compose();
}

int gui_run(const struct multiboot_info *mbi)
{
    if (!gfx_detect())
        return 0;

    console_use_buffer(term_cells);             /* keep the boot messages */
    vga_font_load(font);                        /* must happen while still in text mode */
    if (!gfx_init(SCREEN_W, SCREEN_H)) {
        console_use_vga();
        return 0;
    }
    gfx_set_font(font);
    boot_info = mbi;
    usable_mib = memory_usable_mib(mbi);
    console_set_flush_hook(panic_repaint);

    kprintf("Graphics: %dx%d, 32-bit, framebuffer at %p\n",
            SCREEN_W, SCREEN_H, (void *)(uintptr_t)gfx_framebuffer());
    shell_init(mbi);

    invalidate(screen_rect());
    compose();
    gfx_cursor_move(mouse_x, mouse_y);

    uint32_t last_second = timer_ticks() / TIMER_HZ;
    for (;;) {
        handle_mouse();
        handle_keys();
        sync_terminal();

        uint32_t second = timer_ticks() / TIMER_HZ;
        if (second != last_second) {
            last_second = second;
            invalidate(clock_rect());
            if (windows[WIN_SYSTEM].visible)
                invalidate(content_rect(WIN_SYSTEM));
        }

        compose();

        /* Sleep until the next interrupt unless input is already waiting.
         * sti only takes effect after hlt starts, so no wakeup can be missed. */
        __asm__ volatile ("cli");
        if (!keyboard_pending() && !mouse_pending())
            __asm__ volatile ("sti; hlt");
        else
            __asm__ volatile ("sti");
    }
}
