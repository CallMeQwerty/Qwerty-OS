#include "gui/startmenu.h"
#include "drivers/keyboard.h"
#include "gui/app.h"
#include "gui/gfx.h"
#include "gui/icons.h"
#include "gui/taskbar.h"
#include "gui/theme.h"
#include "gui/wm.h"

#include <stddef.h>
#include <stdint.h>

/* The rows sit this far inside the border, like the gap inside a focus ring. */
#define ROW_INSET 2

#define KEY_ESCAPE 0x1B

static int selected = -1;                       /* the highlighted row, or -1 */
static int pressed = -1;                        /* the row the left button went down on */

static void menu_draw(struct wm_popup *p, struct rect damage);
static void menu_mouse(struct wm_popup *p, const struct wm_mouse_event *e);
static void menu_key(struct wm_popup *p, int c);
static void menu_closed(struct wm_popup *p);

static struct wm_popup menu = {
    .draw = menu_draw,
    .mouse = menu_mouse,
    .key = menu_key,
    .closed = menu_closed,
};

/* ---------- geometry ---------- */

/* From the menu's edge to its rows: the border and the inset. */
static int rows_in(void)
{
    return theme_current()->border + ROW_INSET;
}

/* Where the menu goes: its left edge on the start button's, its bottom edge the button
 * inset above the taskbar, start_menu_w wide and as high as its rows. */
static struct rect menu_rect(void)
{
    const struct theme *t = theme_current();
    struct rect tb = taskbar_rect();
    int h = 2 * rows_in() + app_count() * t->start_menu_row_h;
    return rect_make(tb.x + t->start_button_x, tb.y - t->taskbar_button_inset - h, t->start_menu_w,
                     h);
}

/* Row i, in the menu's coordinates. */
static struct rect row_rect(int i)
{
    const struct theme *t = theme_current();
    int in = rows_in();
    return rect_make(in, in + i * t->start_menu_row_h, menu.rect.w - 2 * in, t->start_menu_row_h);
}

/* The row at (x, y), in the menu's coordinates, or -1. */
static int row_at(int x, int y)
{
    for (int i = 0; i < app_count(); i++)
        if (rect_contains(row_rect(i), x, y))
            return i;
    return -1;
}

/* ---------- painting ---------- */

/* A window's frame without the title bar, around a surface panel. The selected row is
 * surface_accent with field text, like a chosen segment, and the others surface_text on
 * surface. Each row's icon and name line up with the start button's keycap and label,
 * start_button_pad apart. */
static void menu_draw(struct wm_popup *p, struct rect damage)
{
    (void)damage;
    const struct theme *t = theme_current();
    int w = p->rect.w, h = p->rect.h;
    gfx_fill(0, 0, w, h, t->frame);
    gfx_fill(t->border, t->border, w - 2 * t->border, h - 2 * t->border, t->surface);

    for (int i = 0; i < app_count(); i++) {
        const struct app *a = app_at(i);
        struct rect r = row_rect(i);
        uint32_t fg = t->surface_text;
        if (i == selected) {
            gfx_fill(r.x, r.y, r.w, r.h, t->surface_accent);
            fg = t->field;
        }
        int x = t->start_button_pad;            /* the menu starts where the button does */
        gfx_bitmap(x, r.y + (r.h - ICON_SIZE) / 2, ICON_SIZE, ICON_SIZE, a->icon, fg);
        x += ICON_SIZE + t->start_button_pad;
        struct rect saved =
            gfx_narrow_clip(rect_make(x, r.y, r.x + r.w - t->start_button_pad - x, r.h));
        gfx_text(x, r.y + (r.h - GFX_GLYPH_H) / 2, a->name, fg, 0, 0);
        gfx_set_clip(saved);
    }
}

/* ---------- input ---------- */

static void select_row(int i)
{
    if (i == selected)
        return;
    if (selected >= 0)
        wm_invalidate_popup(row_rect(selected));
    selected = i;
    if (selected >= 0)
        wm_invalidate_popup(row_rect(selected));
}

/* Launches app i, then closes the menu. Closing works out what is under the pointer, so it
 * comes last: a window that comes up under the pointer is hovered at once. */
static void launch(int i)
{
    const struct app *a = app_at(i);
    if (a)
        app_launch(a);
    if (startmenu_is_open())
        wm_close_popup();
}

/* A row launches on the release, if the pointer is still over the row it was pressed on.
 * Moving over a row selects it; leaving the menu keeps the selection. */
static void menu_mouse(struct wm_popup *p, const struct wm_mouse_event *e)
{
    (void)p;
    int row = row_at(e->x, e->y);
    switch (e->action) {
    case WM_MOUSE_MOVE:
        if (row >= 0)
            select_row(row);
        break;
    case WM_MOUSE_DOWN:
        pressed = row;
        break;
    case WM_MOUSE_UP:
        if (row >= 0 && row == pressed) {
            pressed = -1;
            launch(row);
            return;
        }
        pressed = -1;
        break;
    case WM_MOUSE_LEAVE:
    case WM_MOUSE_CANCEL:
        pressed = -1;
        break;
    }
}

/* Up and Down move the selection, from none to the last or the first row, and stop at the
 * ends; Home and End go to the first and the last. Enter launches the selected app and
 * Escape closes the menu. Other keys do nothing while the menu is open. */
static void menu_key(struct wm_popup *p, int c)
{
    (void)p;
    int last = app_count() - 1;
    c = KEY_PLAIN(c);
    if (c == KEY_ESCAPE) {
        wm_close_popup();
    } else if (last < 0) {
        return;
    } else if (c == KEY_UP) {
        select_row(selected < 0 ? last : selected > 0 ? selected - 1 : 0);
    } else if (c == KEY_DOWN) {
        select_row(selected < 0 ? 0 : selected < last ? selected + 1 : last);
    } else if (c == KEY_HOME) {
        select_row(0);
    } else if (c == KEY_END) {
        select_row(last);
    } else if (c == '\n' && selected >= 0) {
        launch(selected);
    }
}

static void menu_closed(struct wm_popup *p)
{
    (void)p;
    selected = -1;
    pressed = -1;
    wm_invalidate(taskbar_start_rect());        /* the start button: no longer open */
}

void startmenu_open(void)
{
    if (startmenu_is_open())
        return;
    menu.rect = menu_rect();
    selected = -1;
    pressed = -1;
    wm_open_popup(&menu);
    wm_invalidate(taskbar_start_rect());
}

void startmenu_toggle(void)
{
    if (startmenu_is_open()) {
        wm_close_popup();
        return;
    }
    startmenu_open();
    if (app_count() > 0)
        select_row(0);                          /* even with the pointer over another row */
}

int startmenu_is_open(void)
{
    return wm_current_popup() == &menu;
}
