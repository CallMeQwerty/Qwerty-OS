#include "apps/terminal.h"
#include "drivers/keyboard.h"
#include "drivers/timer.h"
#include "gui/app.h"
#include "gui/gfx.h"
#include "gui/icons.h"
#include "gui/theme.h"
#include "gui/widget.h"
#include "gui/wm.h"
#include "kernel/console.h"
#include "lib/kstring.h"
#include "shell/input.h"

#include <stddef.h>
#include <stdint.h>

/* The content area holds the grid exactly: 80x25 cells of 8x16 pixels. */
#define TERM_W (CONSOLE_COLS * GFX_GLYPH_W)
#define TERM_H (CONSOLE_ROWS * GFX_GLYPH_H)

/* The VGA text cursor covers scan lines 13 and 14 of a 16-line character cell. */
#define TERM_CURSOR_Y 13
#define TERM_CURSOR_H 2

/* The scrollbar lies over the last column, so that it hides no more of the text. */
#define BAR_W GFX_GLYPH_W

/* How far Page Up and Page Down go: one line stays in view. */
#define PAGE (CONSOLE_ROWS - 1)

/* A command that runs for longer than this has its name in the title bar, so that the Terminal
 * does not look stuck without a prompt. Most are over sooner, and the title bar does not
 * flicker. */
#define BUSY_AFTER (TIMER_HZ / 2)

static struct window *term_window;
static struct widget_panel panel;               /* the scrollbar's */
static struct widget bar;                       /* hidden at the end of the output */
static char busy_with[SHELL_NAME_MAX];          /* the command in the title bar, or empty */

static void terminal_draw(struct window *w, struct rect damage)
{
    (void)w;
    const struct theme *t = theme_current();
    int c0 = damage.x / GFX_GLYPH_W, c1 = (damage.x + damage.w - 1) / GFX_GLYPH_W;
    int r0 = damage.y / GFX_GLYPH_H, r1 = (damage.y + damage.h - 1) / GFX_GLYPH_H;
    if (c0 < 0)
        c0 = 0;
    if (r0 < 0)
        r0 = 0;
    if (c1 > CONSOLE_COLS - 1)
        c1 = CONSOLE_COLS - 1;
    if (r1 > CONSOLE_ROWS - 1)
        r1 = CONSOLE_ROWS - 1;

    uint16_t cells[CONSOLE_COLS];
    for (int r = r0; r <= r1; r++) {
        console_view_row(r, cells);
        for (int c = c0; c <= c1; c++) {
            uint16_t v = cells[c];
            uint8_t attr = (uint8_t)(v >> 8);
            gfx_char(c * GFX_GLYPH_W, r * GFX_GLYPH_H, (unsigned char)(v & 0xFF),
                     t->terminal_text[attr & 0x0F], t->terminal_bg[attr >> 4], 1);
        }
    }

    int cr, cc;
    console_cursor(&cr, &cc);
    if (cr >= r0 && cr <= r1 && cc < CONSOLE_COLS) {
        console_view_row(cr, cells);
        uint8_t attr = (uint8_t)(cells[cc] >> 8);
        gfx_fill(cc * GFX_GLYPH_W, cr * GFX_GLYPH_H + TERM_CURSOR_Y, GFX_GLYPH_W, TERM_CURSOR_H,
                 t->terminal_text[attr & 0x0F]);
    }

    widget_panel_draw(&panel, damage);
}

/* The console marks what it scrolls as changed, and terminal_sync, which comes after the input,
 * repaints that and moves the scrollbar. */
static void terminal_key(struct window *w, int c)
{
    (void)w;
    if (KEY_PLAIN(c) == KEY_PAGE_UP) {
        console_move_view(PAGE);
    } else if (KEY_PLAIN(c) == KEY_PAGE_DOWN) {
        console_move_view(-PAGE);
    } else {
        console_set_view(0);                    /* what is typed shows at the end */
        shell_input((char)c);
    }
}

static void terminal_mouse(struct window *w, const struct wm_mouse_event *e)
{
    (void)w;
    widget_panel_mouse(&panel, e);
}

static void bar_moved(struct widget *wd, void *user)
{
    (void)user;
    console_set_view(console_kept() - wd->value);
}

/* Shows the scrollbar while the view is scrolled back, with the thumb where the view is. Dragged
 * to the end, it stays until the button is let go, so that the same drag can go back up. */
static void update_bar(void)
{
    int kept = console_kept(), view = console_view();
    int shown = view > 0 || (kept > 0 && panel.pressed == &bar);
    if (shown) {
        widget_set_lines(&bar, kept + CONSOLE_ROWS);
        widget_set_value(&bar, kept - view);
    }
    widget_set_visible(&bar, shown);
}

static void update_title(void)
{
    char name[SHELL_NAME_MAX];
    uint32_t since;
    if (!shell_running(name, &since) || timer_ticks() - since < BUSY_AFTER)
        name[0] = '\0';
    if (strcmp(name, busy_with) == 0)
        return;
    memcpy(busy_with, name, sizeof(name));
    wm_set_note(term_window, busy_with);
}

static void terminal_destroy(struct window *w)
{
    (void)w;
    term_window = NULL;
    widget_panel_init(&panel, NULL);
}

/* The close button hides the Terminal instead of destroying it. The shell runs whether
 * the window is open or not, so destroying it would free little, and the panic screen
 * needs the window to show in without allocating one. It is hidden as closed, so it leaves
 * the taskbar like a destroyed window, and the start menu shows it again. */
static void terminal_close(struct window *w)
{
    wm_hide_closed(w);
}

static const struct window_class terminal_class = {
    .draw = terminal_draw,
    .mouse = terminal_mouse,
    .key = terminal_key,
    .destroy = terminal_destroy,
    .close = terminal_close,
};

struct window *terminal_open(void)
{
    if (!term_window) {
        term_window = wm_create(&terminal_class, "Terminal", 30, 40, TERM_W, TERM_H, NULL);
        if (!term_window)
            return NULL;
        /* The console is a fixed grid of 80x25 cells, so the window keeps its size. */
        term_window->resizable = 0;
        widget_panel_init(&panel, term_window);
        widget_scrollbar(&panel, &bar, 0, 0, TERM_H, CONSOLE_ROWS, CONSOLE_ROWS, 0);
        widget_set_rect(&bar, rect_make(TERM_W - BAR_W, 0, BAR_W, TERM_H));
        widget_set_visible(&bar, 0);
        widget_on_change(&bar, bar_moved, NULL);
    }
    return term_window;
}

struct window *terminal_window(void)
{
    return term_window;
}

void terminal_sync(void)
{
    int first, last;
    /* Take the rows even while there is no window, so they do not pile up. */
    int changed = console_take_dirty(&first, &last);
    if (!term_window)
        return;
    if (changed)
        wm_invalidate_content(term_window, rect_make(0, first * GFX_GLYPH_H, TERM_W,
                                                     (last - first + 1) * GFX_GLYPH_H));
    update_bar();
    update_title();
}

void terminal_show_end(void)
{
    console_set_view(0);
    if (term_window)
        widget_set_visible(&bar, 0);
}

const struct app terminal_app = {
    .name = "Terminal",
    .icon = icon_terminal,
    .open = terminal_open,
};
