#include "gui/gui.h"
#include "arch/x86/cpu.h"
#include "drivers/keyboard.h"
#include "drivers/mouse.h"
#include "drivers/rtc.h"
#include "drivers/serial.h"
#include "drivers/timer.h"
#include "drivers/vga.h"
#include "gui/gfx.h"
#include "gui/theme.h"
#include "kernel/console.h"
#include "kernel/memory.h"
#include "kernel/multiboot.h"
#include "kernel/pmm.h"
#include "lib/printf.h"
#include "shell/shell.h"

#include <stddef.h>
#include <stdint.h>

#define SCREEN_W 1024
#define SCREEN_H 768

/* The VGA text cursor covers scan lines 13 and 14 of a 16-line character cell. */
#define TERM_CURSOR_Y 13
#define TERM_CURSOR_H 2

/* ---------- windows ---------- */

enum { WIN_TERMINAL, WIN_SYSTEM, WIN_WELCOME, NUM_WINDOWS };

struct window {
    const char *title;
    int x, y;                                   /* outer frame, screen coordinates */
    int content_w, content_h;                   /* the theme sets the frame around it */
    int visible;
    void (*draw)(int ox, int oy);               /* paints the content area */
};

static void draw_terminal(int ox, int oy);
static void draw_system(int ox, int oy);
static void draw_welcome(int ox, int oy);

#define TERM_W (CONSOLE_COLS * GFX_GLYPH_W)
#define TERM_H (CONSOLE_ROWS * GFX_GLYPH_H)

static struct window windows[NUM_WINDOWS] = {
    [WIN_TERMINAL] = { "Terminal", 30, 40, TERM_W, TERM_H, 1, draw_terminal },
    [WIN_SYSTEM] = { "System", 700, 40, 300, 148, 1, draw_system },
    [WIN_WELCOME] = { "Welcome", 680, 230, 324, 130, 1, draw_welcome },
};

/* Bottom to top. The top visible window has the focus. */
static int zorder[NUM_WINDOWS] = { WIN_SYSTEM, WIN_WELCOME, WIN_TERMINAL };

/* The System window's lines, top to bottom. */
enum { SYS_TOTAL, SYS_USED, SYS_FREE, SYS_SCREEN, SYS_UPTIME, SYS_CLOCK, SYS_BOOTED, SYS_LINES };

static uint16_t term_cells[CONSOLE_COLS * CONSOLE_ROWS];
static uint8_t font[256 * 16];
static const struct multiboot_info *boot_info;
/* The used frames that the System window shows. The event loop samples them once a
 * second, so every repaint in between shows the same numbers. */
static uint32_t shown_used_frames;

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
    const struct theme *t = theme_current();
    const struct window *w = &windows[i];
    return rect_make(w->x, w->y, w->content_w + 2 * t->border,
                     w->content_h + t->title_h + t->border);
}

static struct rect content_rect(int i)
{
    const struct theme *t = theme_current();
    const struct window *w = &windows[i];
    return rect_make(w->x + t->border, w->y + t->title_h, w->content_w, w->content_h);
}

static struct rect close_rect(int i)
{
    const struct theme *t = theme_current();
    struct rect f = frame_rect(i);
    return rect_make(f.x + f.w - t->border - t->close_margin - t->close_size,
                     f.y + (t->title_h - t->close_size) / 2, t->close_size, t->close_size);
}

static struct rect taskbar_rect(void)
{
    const struct theme *t = theme_current();
    return rect_make(0, SCREEN_H - t->taskbar_h, SCREEN_W, t->taskbar_h);
}

static struct rect taskbar_button(int i)
{
    const struct theme *t = theme_current();
    return rect_make(t->taskbar_button_x + i * (t->taskbar_button_w + t->taskbar_button_gap),
                     SCREEN_H - t->taskbar_h + t->taskbar_button_inset, t->taskbar_button_w,
                     t->taskbar_h - 2 * t->taskbar_button_inset);
}

static struct rect clock_rect(void)
{
    const struct theme *t = theme_current();
    return rect_make(SCREEN_W - t->clock_w, SCREEN_H - t->taskbar_h, t->clock_w, t->taskbar_h);
}

/* Lines first to last of the System window's content (SYS_*). */
static struct rect system_lines_rect(int first, int last)
{
    const struct theme *t = theme_current();
    struct rect cr = content_rect(WIN_SYSTEM);
    return rect_make(cr.x, cr.y + t->content_pad + first * t->line_h, cr.w,
                     (last - first + 1) * t->line_h);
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
    const struct theme *t = theme_current();
    struct window *w = &windows[i];
    int frame_w = frame_rect(i).w;
    /* Keep part of the title bar on screen so the window can always be grabbed. */
    if (x < 60 - frame_w)
        x = 60 - frame_w;
    if (x > SCREEN_W - 60)
        x = SCREEN_W - 60;
    if (y < 0)
        y = 0;
    if (y > SCREEN_H - t->taskbar_h - t->title_h)
        y = SCREEN_H - t->taskbar_h - t->title_h;
    if (x == w->x && y == w->y)
        return;
    invalidate(frame_rect(i));
    w->x = x;
    w->y = y;
    invalidate(frame_rect(i));
}

/* A theme switch changes colors only, because both themes share their sizes, so a full
 * repaint is enough. A theme with other sizes would also have to clamp the windows again
 * (move_window) and adjust a drag in progress. */
static void apply_theme(void)
{
    const struct theme *t = theme_current();
    gfx_set_cursor_colors(t->cursor_outline, t->cursor_fill);
    invalidate(screen_rect());
}

/* ---------- painting ---------- */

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

static void draw_desktop(void)
{
    const struct theme *t = theme_current();
    struct rect clip = gfx_get_clip();
    int area_h = SCREEN_H - t->taskbar_h;
    for (int y = clip.y; y < clip.y + clip.h && y < area_h; y++)
        gfx_fill(clip.x, y, clip.w, 1, color_mix(t->wallpaper_top, t->wallpaper_bottom, y, area_h));
    static const char label[] = "Qwerty OS " QWERTY_VERSION;
    gfx_text(SCREEN_W - GFX_GLYPH_W * (int)(sizeof(label) - 1) - t->desktop_label_margin,
             area_h - t->desktop_label_bottom, label, t->desktop_text, 0, 0);
}

static void draw_window(int i, int active)
{
    const struct theme *t = theme_current();
    const struct window *w = &windows[i];
    struct rect f = frame_rect(i);

    gfx_fill(f.x, f.y, f.w, f.h, t->frame);
    gfx_fill(f.x + t->border, f.y + t->border, f.w - 2 * t->border, t->title_h - t->border,
             active ? t->title_active : t->title_inactive);
    gfx_text(f.x + t->border + t->title_pad, f.y + (t->title_h - GFX_GLYPH_H) / 2, w->title,
             t->title_text, 0, 0);

    /* Only the focused window fills its close button. On the others the glyph sits on
     * the title bar, which keeps it readable. */
    struct rect cb = close_rect(i);
    if (active)
        gfx_fill(cb.x, cb.y, cb.w, cb.h, t->danger);
    gfx_char(cb.x + (cb.w - GFX_GLYPH_W) / 2, cb.y + (cb.h - GFX_GLYPH_H) / 2, 'x', t->title_text,
             0, 0);

    struct rect cr = content_rect(i);
    struct rect saved = gfx_get_clip();
    struct rect inner = rect_intersect(saved, cr);
    if (!rect_empty(inner)) {
        gfx_set_clip(inner);
        gfx_fill(cr.x, cr.y, cr.w, cr.h, t->surface);
        w->draw(cr.x, cr.y);
        gfx_set_clip(saved);
    }
}

static void draw_taskbar(void)
{
    const struct theme *t = theme_current();
    struct rect tb = taskbar_rect();
    int top = top_window();

    gfx_fill(tb.x, tb.y, tb.w, tb.h, t->taskbar);
    gfx_fill(tb.x, tb.y, tb.w, 1, t->taskbar_edge);
    gfx_text(tb.x + t->taskbar_label_x, tb.y + (tb.h - GFX_GLYPH_H) / 2, "Qwerty OS",
             t->taskbar_accent, 0, 0);

    for (int i = 0; i < NUM_WINDOWS; i++) {
        struct rect b = taskbar_button(i);
        uint32_t bg = i == top             ? t->taskbar_button_active
                      : windows[i].visible ? t->taskbar_button
                                           : t->taskbar_button_closed;
        gfx_fill(b.x, b.y, b.w, b.h, bg);
        gfx_text(b.x + t->taskbar_button_pad, b.y + (b.h - GFX_GLYPH_H) / 2, windows[i].title,
                 windows[i].visible ? t->taskbar_text : t->taskbar_text_dim, 0, 0);
    }

    int h, m, s;
    char buf[16];
    rtc_time(&h, &m, &s);
    ksnprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, s);
    struct rect c = clock_rect();
    gfx_text(c.x + t->clock_pad, c.y + (c.h - GFX_GLYPH_H) / 2, buf, t->taskbar_text, 0, 0);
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
    const struct theme *t = theme_current();
    struct rect clip = gfx_get_clip();
    int c0 = (clip.x - ox) / GFX_GLYPH_W, c1 = (clip.x + clip.w - 1 - ox) / GFX_GLYPH_W;
    int r0 = (clip.y - oy) / GFX_GLYPH_H, r1 = (clip.y + clip.h - 1 - oy) / GFX_GLYPH_H;
    if (c0 < 0) c0 = 0;
    if (r0 < 0) r0 = 0;
    if (c1 > CONSOLE_COLS - 1) c1 = CONSOLE_COLS - 1;
    if (r1 > CONSOLE_ROWS - 1) r1 = CONSOLE_ROWS - 1;

    const volatile uint16_t *cells = console_cells();
    for (int r = r0; r <= r1; r++) {
        for (int c = c0; c <= c1; c++) {
            uint16_t v = cells[r * CONSOLE_COLS + c];
            uint8_t attr = (uint8_t)(v >> 8);
            gfx_char(ox + c * GFX_GLYPH_W, oy + r * GFX_GLYPH_H, (unsigned char)(v & 0xFF),
                     t->terminal_text[attr & 0x0F], t->terminal_bg[attr >> 4], 1);
        }
    }

    int cr, cc;
    console_cursor(&cr, &cc);
    if (cr >= r0 && cr <= r1 && cc < CONSOLE_COLS) {
        uint8_t attr = (uint8_t)(cells[cr * CONSOLE_COLS + cc] >> 8);
        gfx_fill(ox + cc * GFX_GLYPH_W, oy + cr * GFX_GLYPH_H + TERM_CURSOR_Y, GFX_GLYPH_W,
                 TERM_CURSOR_H, t->terminal_text[attr & 0x0F]);
    }
}

static uint32_t frames_tenths(uint32_t frames)
{
    return memory_mib_tenths(frames * (PMM_FRAME_SIZE / 1024));
}

/* Writes "<label><tenths as MiB with one decimal> MiB<note>" into buf. */
static void format_mib(char *buf, size_t size, const char *label, uint32_t tenths,
                       const char *note)
{
    ksnprintf(buf, size, "%s%u.%u MiB%s", label, tenths / 10, tenths % 10, note);
}

static void draw_system(int ox, int oy)
{
    const struct theme *t = theme_current();
    char lines[SYS_LINES][48];
    /* Rounded down like 'free', and free is what is left, so used and free add up to
     * the total here too. */
    uint32_t total = frames_tenths(pmm_total_frames());
    uint32_t used = frames_tenths(shown_used_frames);
    uint32_t secs = timer_ticks() / TIMER_HZ;
    int h, m, s;
    rtc_time(&h, &m, &s);
    const char *loader = (boot_info->flags & MB_INFO_LOADER_NAME)
                         ? (const char *)(uintptr_t)boot_info->boot_loader_name : "unknown";

    format_mib(lines[SYS_TOTAL], sizeof(lines[0]), "Memory:  ", total, " usable");
    format_mib(lines[SYS_USED], sizeof(lines[0]), "Used:    ", used, "");
    format_mib(lines[SYS_FREE], sizeof(lines[0]), "Free:    ", total - used, "");
    ksnprintf(lines[SYS_SCREEN], sizeof(lines[0]), "Screen:  %dx%d, 32-bit", SCREEN_W, SCREEN_H);
    ksnprintf(lines[SYS_UPTIME], sizeof(lines[0]), "Uptime:  %u:%02u:%02u", secs / 3600,
              (secs / 60) % 60, secs % 60);
    ksnprintf(lines[SYS_CLOCK], sizeof(lines[0]), "Clock:   %02d:%02d:%02d", h, m, s);
    ksnprintf(lines[SYS_BOOTED], sizeof(lines[0]), "Booted:  %s", loader);

    for (int i = 0; i < SYS_LINES; i++)
        gfx_text(ox + t->content_pad, oy + t->content_pad + i * t->line_h, lines[i],
                 t->surface_text, 0, 0);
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
    const struct theme *t = theme_current();
    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
        gfx_text(ox + t->content_pad, oy + t->content_pad + (int)i * t->line_h, lines[i],
                 i == 0 ? t->surface_accent : t->surface_text, 0, 0);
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
        } else if (y < windows[i].y + theme_current()->title_h) {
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
    invalidate(rect_make(cr.x, cr.y + first * GFX_GLYPH_H, cr.w, (last - first + 1) * GFX_GLYPH_H));
}

/* Once a second: repaints the taskbar clock, the System window's uptime and clock, and
 * its memory lines if a frame was allocated or freed since the last second. The damage
 * is one rectangle, so the clock and the System window are composed one after the
 * other: together they would take in most of the right half of the screen. */
static void second_passed(void)
{
    invalidate(clock_rect());
    compose();

    uint32_t used = pmm_used_frames();
    if (windows[WIN_SYSTEM].visible) {
        invalidate(system_lines_rect(SYS_UPTIME, SYS_CLOCK));
        if (used != shown_used_frames)
            invalidate(system_lines_rect(SYS_USED, SYS_FREE));
    }
    shown_used_frames = used;                   /* a hidden window shows it when reopened */
    compose();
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
        return -1;
    }
    gfx_set_font(font);
    apply_theme();
    theme_set_change_hook(apply_theme);         /* the shell's theme and accent commands */
    boot_info = mbi;
    shown_used_frames = pmm_used_frames();      /* the back buffer is allocated by now */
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
        compose();

        uint32_t second = timer_ticks() / TIMER_HZ;
        if (second != last_second) {
            last_second = second;
            second_passed();
        }

        /* Sleep until the next interrupt unless input is already waiting.
         * sti only takes effect after hlt starts, so no wakeup can be missed. */
        irq_disable();
        if (!keyboard_pending() && !mouse_pending())
            irq_enable_and_halt();
        else
            irq_enable();
    }
}
