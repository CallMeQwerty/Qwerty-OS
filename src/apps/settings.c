#include "apps/settings.h"
#include "drivers/mouse.h"
#include "gui/app.h"
#include "gui/clock.h"
#include "gui/display.h"
#include "gui/gfx.h"
#include "gui/icons.h"
#include "gui/settings_file.h"
#include "gui/theme.h"
#include "gui/wallpaper.h"
#include "gui/widget.h"
#include "gui/wm.h"
#include "kernel/panic.h"
#include "lib/printf.h"

#include <stddef.h>

/* The layout, on the 4 px grid as the design guidelines' v0.3.0 mockup has it: the list of
 * pages on the left, the page 16 px to its right, a heading on top of the page, 16 px between
 * groups, and a label 4 px above its control. */
#define WIN_X      264
#define WIN_Y      244
#define WIN_W      488
#define WIN_H      220
#define LEFT       12
#define PAGES_W    136
#define PAGES_ROWS 8
#define PAGE_X     (LEFT + PAGES_W + 16)
#define HEADING_Y  12
#define LABEL_Y    44                            /* a group's label ... */
#define CONTROL_Y  64                            /* ... and its control */
#define LABEL2_Y   104                           /* the second group */
#define CONTROL2_Y 124
#define NOTE_Y     192
#define NOTE_LEN   ((WIN_W - LEFT) / GFX_GLYPH_W)

/* The wallpaper page: the list, and a preview of the wallpaper beside it, as high as the
 * list: its rows are 20 px high, inside a 1 px border. */
#define WALLPAPER_ROWS 6
#define PREVIEW_X      (PAGE_X + PAGES_W + 16)
#define PREVIEW_W      160
#define PREVIEW_H      (WALLPAPER_ROWS * 20 + 2)

/* The display page: the list of resolutions, and a line 12 px below it. The question whether to
 * keep a new one is beside the list, as wide as its text and as its two answers. */
#define MODE_ROWS   5
#define MODE_HINT_Y (LABEL_Y + MODE_ROWS * 20 + 2 + 12)
#define QUESTION_X  (PAGE_X + PAGES_W + 8)
#define QUESTION_W  168
#define ANSWER_W    80
#define BACK_TO_Y   100
#define COUNTDOWN_Y 118

#define NAME_MAX 16                             /* the longest name shown, with the NUL */
#define ESC      0x1B

enum page { PAGE_APPEARANCE, PAGE_WALLPAPER, PAGE_DISPLAY, PAGE_MOUSE, PAGE_CLOCK, NUM_PAGES };

static const char *const page_names[NUM_PAGES] = { "Appearance", "Wallpaper", "Display", "Mouse",
                                                   "Clock" };
/* In the order of enum theme_mode and enum clock_format. */
static const char *const themes[] = { "Light", "Dark" };
static const char *const formats[] = { "24-hour", "12-hour" };

static struct window *settings_window;
static struct widget_panel panel;
static enum page page;

static struct widget pages_list;
static struct widget appearance_heading, theme_label, theme_choice, accent_label, accent,
    accent_name;
static struct widget wallpaper_heading, wallpaper_list;
static struct widget display_heading, mode_list, mode_hint;
static struct widget question, keep, back, back_to, countdown;
static struct widget mouse_heading, speed_label, speed, speed_value, speed_hint;
static struct widget clock_heading, format_label, format;
static struct widget note;

/* Each page's widgets, which only that page shows. */
static struct widget *const appearance_page[] = {
    &appearance_heading, &theme_label, &theme_choice, &accent_label, &accent, &accent_name, NULL,
};
static struct widget *const wallpaper_page[] = { &wallpaper_heading, &wallpaper_list, NULL };
static struct widget *const display_page[] = { &display_heading, &mode_list, &mode_hint, NULL };
/* These belong to the display page, too, but only show while a resolution is on trial. */
static struct widget *const question_widgets[] = {
    &question, &keep, &back, &back_to, &countdown, NULL,
};
static struct widget *const mouse_page[] = {
    &mouse_heading, &speed_label, &speed, &speed_value, &speed_hint, NULL,
};
static struct widget *const clock_page[] = { &clock_heading, &format_label, &format, NULL };
static struct widget *const *const page_widgets[NUM_PAGES] = {
    appearance_page, wallpaper_page, display_page, mouse_page, clock_page,
};

/* The accents' and wallpapers' names as the window shows them, from the lower-case names
 * that the shell takes, the resolutions, the line below them, what the question counts down to,
 * the speed as text and the line at the bottom of the window. */
static char accent_names[THEME_NUM_ACCENTS][NAME_MAX];
static char wallpaper_names[WALLPAPER_COUNT][NAME_MAX];
static const char *wallpaper_items[WALLPAPER_COUNT];
static char mode_names[DISPLAY_MODES_MAX][NAME_MAX];
static const char *mode_items[DISPLAY_MODES_MAX];
static char mode_text[DISPLAY_ERROR_LEN + 1];
static char countdown_text[QUESTION_W / GFX_GLYPH_W + 1];
static char speed_text[4];
static char note_text[NOTE_LEN + 1];

/* Copies a lower-case name with its first letter in upper case: "dusk" becomes "Dusk". */
static void title_case(char *dst, size_t size, const char *name)
{
    ksnprintf(dst, size, "%s", name);
    if (dst[0] >= 'a' && dst[0] <= 'z')
        dst[0] = (char)(dst[0] - 'a' + 'A');
}

static struct rect preview_rect(void)
{
    return rect_make(PREVIEW_X, LABEL_Y, PREVIEW_W, PREVIEW_H);
}

/* Sets the line below the resolutions: why the last switch failed, as dark as any text, or the
 * default, muted like the other hints. */
static void show_mode_hint(void)
{
    const char *error = display_error();
    if (error)
        ksnprintf(mode_text, sizeof(mode_text), "%s", error);
    else
        ksnprintf(mode_text, sizeof(mode_text), "The default is %dx%d.", DISPLAY_DEFAULT_W,
                  DISPLAY_DEFAULT_H);
    widget_set_style(&mode_hint, error ? WIDGET_NORMAL : WIDGET_MUTED);
    widget_set_text(&mode_hint, mode_text);
}

/* Sets the line at the bottom: what becomes of the choices. */
static void show_note(void)
{
    const char *error = settings_file_error();
    if (error)
        ksnprintf(note_text, sizeof(note_text), "Not saved. %s.", error);
    else if (settings_file_has_disk())
        ksnprintf(note_text, sizeof(note_text),
                  "Changes apply at once and are saved in " SETTINGS_PATH ".");
    else
        ksnprintf(note_text, sizeof(note_text),
                  "No disk: changes apply at once and last until the restart.");
    widget_set_style(&note, error ? WIDGET_NORMAL : WIDGET_MUTED);
    widget_set_text(&note, note_text);
}

/* ---------- following the settings ---------- */

/* Sets every widget from the settings as they are. The listeners call it after every change,
 * the window's own and the shell's; widget_set_value does not call on_change, so nothing is
 * set twice. */
static void follow_settings(void)
{
    int a = (int)(theme_get_accent() - theme_accents);
    widget_set_value(&theme_choice, theme_get_mode());
    widget_set_value(&accent, a);
    widget_set_text(&accent_name, accent_names[a]);
    widget_set_value(&wallpaper_list, (int)(wallpaper_get() - wallpapers));
    widget_set_value(&speed, mouse_get_speed());
    ksnprintf(speed_text, sizeof(speed_text), "%d", mouse_get_speed());
    widget_set_text(&speed_value, speed_text);
    widget_set_value(&format, clock_get_format());
    if (page == PAGE_WALLPAPER)
        wm_invalidate_content(settings_window, preview_rect());
}

/* ---------- the pages ---------- */

static void show_page(enum page p)
{
    page = p;
    if (p == PAGE_DISPLAY) {
        display_clear_error();                  /* one from before the page was opened */
        show_mode_hint();
    }
    for (int i = 0; i < NUM_PAGES; i++)
        for (struct widget *const *wd = page_widgets[i]; *wd; wd++)
            widget_set_visible(*wd, i == (int)p);
    wm_invalidate_content(settings_window, preview_rect());    /* drawn or cleared */
}

/* ---------- the question about a new resolution ---------- */

static void show_countdown(void)
{
    struct display_mode m = display_kept();
    ksnprintf(countdown_text, sizeof(countdown_text), "%dx%d in %d s", m.w, m.h,
              display_seconds_left());
    widget_set_text(&countdown, countdown_text);
}

/* Asks while a resolution is on trial, again for each new one, and not any more when it is over.
 * The list stays on, to try another one; the pages do not, so that the question stays in view. */
static void show_question(void)
{
    int asks = display_seconds_left() > 0;
    if (!asks && !question.visible)
        return;
    for (struct widget *const *wd = question_widgets; *wd; wd++)
        widget_set_visible(*wd, asks);
    widget_set_enabled(&pages_list, !asks);
    if (!asks) {
        widget_panel_ask(&panel, NULL);
        widget_focus(&mode_list);
        return;
    }
    if (page != PAGE_DISPLAY) {                 /* chosen, and left before the switch */
        widget_set_value(&pages_list, PAGE_DISPLAY);
        show_page(PAGE_DISPLAY);
    }
    show_countdown();
    widget_panel_ask(&panel, &back);
    wm_move_in(settings_window);
}

/* After every switch, and after one that failed. */
static void follow_display(void)
{
    widget_set_value(&mode_list, display_current());    /* not the one that failed */
    show_mode_hint();
    show_question();
}

/* ---------- the user's changes ---------- */

static void page_changed(struct widget *wd, void *user)
{
    (void)user;
    show_page((enum page)wd->value);
}

static void theme_changed(struct widget *wd, void *user)
{
    (void)user;
    theme_set_mode((enum theme_mode)wd->value);
}

static void accent_changed(struct widget *wd, void *user)
{
    (void)user;
    theme_set_accent(&theme_accents[wd->value]);
}

static void wallpaper_changed(struct widget *wd, void *user)
{
    (void)user;
    wallpaper_set(&wallpapers[wd->value]);
}

/* The switch comes after this event, and then follow_display. */
static void mode_changed(struct widget *wd, void *user)
{
    (void)user;
    display_choose(display_mode_at(wd->value));
}

static void keep_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    display_keep();
    wm_stay(settings_window);                   /* or the next question starts over the edge */
    show_question();
}

static void back_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    display_go_back();
}

static void speed_changed(struct widget *wd, void *user)
{
    (void)user;
    mouse_set_speed(wd->value);
}

static void format_changed(struct widget *wd, void *user)
{
    (void)user;
    clock_set_format((enum clock_format)wd->value);
}

/* ---------- the window ---------- */

/* The wallpaper as the desktop shows it, inside a 1 px control_border border, which outlines
 * it against the dark surface. */
static void draw_preview(struct rect damage)
{
    const struct theme *t = theme_current();
    struct rect r = preview_rect();
    if (rect_empty(rect_intersect(r, damage)))
        return;
    gfx_fill(r.x, r.y, r.w, 1, t->control_border);
    gfx_fill(r.x, r.y + r.h - 1, r.w, 1, t->control_border);
    gfx_fill(r.x, r.y + 1, 1, r.h - 2, t->control_border);
    gfx_fill(r.x + r.w - 1, r.y + 1, 1, r.h - 2, t->control_border);
    wallpaper_draw(wallpaper_get(), rect_make(r.x + 1, r.y + 1, r.w - 2, r.h - 2), damage);
}

static void settings_draw(struct window *w, struct rect damage)
{
    (void)w;
    widget_panel_draw(&panel, damage);
    if (page == PAGE_WALLPAPER)
        draw_preview(damage);
}

static void settings_key(struct window *w, int c)
{
    if (c == ESC)
        display_go_back();
    else
        widget_window_key(w, c);
}

static void settings_every_second(struct window *w)
{
    if (display_seconds_left() == 0)
        return;
    if (w->visible)
        show_countdown();
    else
        display_go_back();                      /* minimized: nobody sees the question */
}

static void settings_destroy(struct window *w)
{
    (void)w;
    display_go_back();
    theme_remove_listener(follow_settings);
    wallpaper_remove_listener(follow_settings);
    display_remove_listener(follow_display);
    mouse_remove_listener(follow_settings);
    clock_remove_listener(follow_settings);
    settings_file_remove_listener(show_note);
    settings_window = NULL;
    widget_panel_init(&panel, NULL);            /* forget the window and the widgets */
}

static const struct window_class settings_class = {
    .draw = settings_draw,
    .mouse = widget_window_mouse,
    .key = settings_key,
    .every_second = settings_every_second,
    .destroy = settings_destroy,
};

static void heading(struct widget *wd, const char *text)
{
    widget_label(&panel, wd, PAGE_X, HEADING_Y, 0, text);
    widget_set_style(wd, WIDGET_HEADING);
}

/* The widgets in Tab order: the list of pages, then each page's controls; Tab skips the
 * hidden pages. */
static void add_widgets(void)
{
    struct widget_panel *p = &panel;
    int a = (int)(theme_get_accent() - theme_accents);

    widget_list(p, &pages_list, LEFT, HEADING_Y, PAGES_W, PAGES_ROWS, page_names, NUM_PAGES,
                PAGE_APPEARANCE);
    widget_on_change(&pages_list, page_changed, NULL);

    heading(&appearance_heading, "Appearance");
    widget_label(p, &theme_label, PAGE_X, LABEL_Y, 0, "Theme");
    widget_segmented(p, &theme_choice, PAGE_X, CONTROL_Y, themes, 2, theme_get_mode());
    widget_on_change(&theme_choice, theme_changed, NULL);
    widget_label(p, &accent_label, PAGE_X, LABEL2_Y, 0, "Accent color");
    widget_accent_swatches(p, &accent, PAGE_X, CONTROL2_Y, a);
    widget_on_change(&accent, accent_changed, NULL);
    /* The name too, so that the choice does not rest on the color alone: 16 px after the six
     * swatches, centered on their height, as wide as the longest name. */
    widget_label(p, &accent_name, PAGE_X + 200, CONTROL2_Y + 4, 6 * GFX_GLYPH_W, accent_names[a]);

    heading(&wallpaper_heading, "Wallpaper");
    widget_list(p, &wallpaper_list, PAGE_X, LABEL_Y, PAGES_W, WALLPAPER_ROWS, wallpaper_items,
                WALLPAPER_COUNT, (int)(wallpaper_get() - wallpapers));
    widget_on_change(&wallpaper_list, wallpaper_changed, NULL);

    heading(&display_heading, "Display");
    widget_list(p, &mode_list, PAGE_X, LABEL_Y, PAGES_W, MODE_ROWS, mode_items,
                display_mode_count(), display_current());
    widget_on_change(&mode_list, mode_changed, NULL);
    widget_label(p, &mode_hint, PAGE_X, MODE_HINT_Y, DISPLAY_ERROR_LEN * GFX_GLYPH_W, mode_text);
    show_mode_hint();
    widget_label(p, &question, QUESTION_X, LABEL_Y, QUESTION_W, "Keep this resolution?");
    widget_button(p, &keep, QUESTION_X, CONTROL_Y, ANSWER_W, "Keep");
    widget_on_click(&keep, keep_clicked, NULL);
    widget_button(p, &back, QUESTION_X + QUESTION_W - ANSWER_W, CONTROL_Y, ANSWER_W, "Go back");
    widget_on_click(&back, back_clicked, NULL);
    widget_label(p, &back_to, QUESTION_X, BACK_TO_Y, QUESTION_W, "Going back to");
    widget_label(p, &countdown, QUESTION_X, COUNTDOWN_Y, QUESTION_W, countdown_text);
    for (struct widget *const *wd = question_widgets; *wd; wd++)
        widget_set_visible(*wd, 0);

    heading(&mouse_heading, "Mouse");
    widget_label(p, &speed_label, PAGE_X, LABEL_Y, 0, "Mouse speed");
    widget_slider(p, &speed, PAGE_X, CONTROL_Y, 200, MOUSE_SPEED_MIN, MOUSE_SPEED_MAX,
                  mouse_get_speed());
    widget_on_change(&speed, speed_changed, NULL);
    ksnprintf(speed_text, sizeof(speed_text), "%d", mouse_get_speed());
    widget_label(p, &speed_value, PAGE_X + 212, CONTROL_Y, 24, speed_text);
    widget_label(p, &speed_hint, PAGE_X, CONTROL_Y + 32, 0, "The default is 5.");
    widget_set_style(&speed_hint, WIDGET_MUTED);

    heading(&clock_heading, "Clock");
    widget_label(p, &format_label, PAGE_X, LABEL_Y, 0, "Format");
    widget_segmented(p, &format, PAGE_X, CONTROL_Y, formats, 2, clock_get_format());
    widget_on_change(&format, format_changed, NULL);

    widget_label(p, &note, LEFT, NOTE_Y, NOTE_LEN * GFX_GLYPH_W, note_text);
    show_note();
}

struct window *settings_open(void)
{
    if (settings_window)
        return settings_window;
    settings_window = wm_create(&settings_class, "Settings", WIN_X, WIN_Y, WIN_W, WIN_H, &panel);
    if (!settings_window)
        return NULL;
    settings_window->resizable = 0;             /* the layout has a fixed size */

    for (int i = 0; i < THEME_NUM_ACCENTS; i++)
        title_case(accent_names[i], NAME_MAX, theme_accents[i].name);
    for (int i = 0; i < WALLPAPER_COUNT; i++) {
        title_case(wallpaper_names[i], NAME_MAX, wallpapers[i].name);
        wallpaper_items[i] = wallpaper_names[i];
    }
    for (int i = 0; i < display_mode_count(); i++) {
        struct display_mode m = display_mode_at(i);
        ksnprintf(mode_names[i], NAME_MAX, "%dx%d", m.w, m.h);
        mode_items[i] = mode_names[i];
    }
    widget_panel_init(&panel, settings_window);
    add_widgets();
    show_page(PAGE_APPEARANCE);
    show_question();                            /* it can be on trial without this window */

    if (theme_add_listener(follow_settings) || wallpaper_add_listener(follow_settings) ||
        display_add_listener(follow_display) || mouse_add_listener(follow_settings) ||
        clock_add_listener(follow_settings) || settings_file_add_listener(show_note))
        panic("Settings: a list of setting listeners is full");
    return settings_window;
}

const struct app settings_app = {
    .name = "Settings",
    .icon = icon_settings,
    .open = settings_open,
};
