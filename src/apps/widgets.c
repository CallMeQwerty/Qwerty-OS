#include "apps/widgets.h"
#include "gui/app.h"
#include "gui/icons.h"
#include "gui/theme.h"
#include "gui/widget.h"
#include "gui/wm.h"
#include "lib/printf.h"

#include <stddef.h>

/* The layout, on the 4 px grid: three columns 12 px in from the edges, a heading 4 px above
 * each group, 16 px between groups. */
#define LEFT     12
#define RIGHT    248
#define THIRD    500
#define BAR_X    692                            /* the scrollbar on its own, right of the list */
#define WIN_W    776
#define WIN_H    276
#define NAME_MAX 40                             /* longer than the field: it scrolls */

static struct window *gallery;
static struct widget_panel panel;

static struct widget buttons_heading, ok, cancel;
static struct widget checks_heading, seconds, snap, disable;
static struct widget radio_heading, size;
static struct widget segmented_heading, view;
static struct widget slider_heading, slider, slider_value;
static struct widget field_heading, field;
static struct widget list_heading, list;
static struct widget bar_heading, bar, bar_value;
static struct widget swatches_heading, swatches;
static struct widget status, hint;

static const char *const sizes[] = { "Small", "Medium", "Large" };
static const char *const views[] = { "Day", "Week", "Month" };
static const char *const months[] = {
    "January", "February", "March",     "April",   "May",      "June",
    "July",    "August",   "September", "October", "November", "December",
};

/* What the last change was, the text field's text, and the slider's and the scrollbar's
 * values. */
static char status_text[64];
static char name[NAME_MAX + 1];
static char value_text[8];
static char bar_text[8];

/* The widgets that "Disable controls" turns off. */
static struct widget *const controls[] = {
    &ok,           &cancel, &seconds, &snap, &size,      &view,     &slider,
    &slider_value, &field,  &list,    &bar,  &bar_value, &swatches,
};

static void show_status(void)
{
    widget_set_text(&status, status_text);
}

static void button_clicked(struct widget *wd, void *user)
{
    (void)user;
    ksnprintf(status_text, sizeof(status_text), "%s clicked.", wd->text);
    show_status();
}

static void checkbox_changed(struct widget *wd, void *user)
{
    (void)user;
    ksnprintf(status_text, sizeof(status_text), "%s: %s", wd->text, wd->value ? "on" : "off");
    show_status();
}

static void disable_changed(struct widget *wd, void *user)
{
    for (unsigned i = 0; i < sizeof(controls) / sizeof(controls[0]); i++)
        widget_set_enabled(controls[i], !wd->value);
    checkbox_changed(wd, user);
}

/* user names the choice: "Size" or "View". */
static void option_changed(struct widget *wd, void *user)
{
    ksnprintf(status_text, sizeof(status_text), "%s: %s", (const char *)user,
              wd->options[wd->value]);
    show_status();
}

static void slider_changed(struct widget *wd, void *user)
{
    (void)user;
    ksnprintf(value_text, sizeof(value_text), "%d", wd->value);
    widget_set_text(&slider_value, value_text);
    ksnprintf(status_text, sizeof(status_text), "Slider: %d", wd->value);
    show_status();
}

static void field_changed(struct widget *wd, void *user)
{
    (void)user;
    ksnprintf(status_text, sizeof(status_text), "Text: %s", wd->buf);
    show_status();
}

/* Shows the text and empties the field for the next one. It empties the buffer in place,
 * without widget_set_text, so that the field's caret is left past the end of its text: the
 * GUI tests check that the field draws and edits the shorter text safely all the same. The
 * placeholder is set again only to repaint the field. */
static void field_submitted(struct widget *wd, void *user)
{
    (void)user;
    ksnprintf(status_text, sizeof(status_text), "Submitted: %s", wd->buf);
    show_status();
    name[0] = '\0';
    widget_set_placeholder(wd, wd->placeholder);
}

/* The months with an icon, and how many days they have in a second column. */
static void show_month(int item, struct widget_row *row, void *user)
{
    static const uint8_t days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    (void)user;
    row->icon = icon_file;
    row->text = months[item];
    ksnprintf(row->detail, sizeof(row->detail), "%u", days[item]);
}

static void list_changed(struct widget *wd, void *user)
{
    (void)user;
    ksnprintf(status_text, sizeof(status_text), "List: %s", months[wd->value]);
    show_status();
}

static void list_submitted(struct widget *wd, void *user)
{
    (void)user;
    ksnprintf(status_text, sizeof(status_text), "Opened: %s", months[wd->value]);
    show_status();
}

static void bar_changed(struct widget *wd, void *user)
{
    (void)user;
    ksnprintf(bar_text, sizeof(bar_text), "%d", wd->value);
    widget_set_text(&bar_value, bar_text);
    ksnprintf(status_text, sizeof(status_text), "Scrollbar: %d", wd->value);
    show_status();
}

static void swatch_changed(struct widget *wd, void *user)
{
    (void)user;
    ksnprintf(status_text, sizeof(status_text), "Swatch: %s", theme_accents[wd->value].name);
    show_status();
}

static void gallery_destroy(struct window *w)
{
    (void)w;
    gallery = NULL;
    widget_panel_init(&panel, NULL);            /* forget the window and the widgets */
}

static const struct window_class gallery_class = {
    .draw = widget_window_draw,
    .mouse = widget_window_mouse,
    .key = widget_window_key,
    .destroy = gallery_destroy,
};

static void add_widgets(void)
{
    struct widget_panel *p = &panel;

    widget_label(p, &buttons_heading, LEFT, 12, 0, "Buttons");
    widget_set_style(&buttons_heading, WIDGET_HEADING);
    widget_button(p, &ok, LEFT, 32, 80, "OK");
    widget_set_style(&ok, WIDGET_PRIMARY);
    widget_on_click(&ok, button_clicked, NULL);
    widget_button(p, &cancel, LEFT + 88, 32, 80, "Cancel");
    widget_on_click(&cancel, button_clicked, NULL);

    widget_label(p, &checks_heading, LEFT, 72, 0, "Checkboxes");
    widget_set_style(&checks_heading, WIDGET_HEADING);
    widget_checkbox(p, &seconds, LEFT, 92, "Show seconds", 1);
    widget_on_change(&seconds, checkbox_changed, NULL);
    widget_checkbox(p, &snap, LEFT, 116, "Snap to edges", 0);
    widget_on_change(&snap, checkbox_changed, NULL);
    widget_checkbox(p, &disable, LEFT, 140, "Disable controls", 0);
    widget_on_change(&disable, disable_changed, NULL);

    widget_label(p, &radio_heading, RIGHT, 12, 0, "Radio group");
    widget_set_style(&radio_heading, WIDGET_HEADING);
    widget_radio(p, &size, RIGHT, 32, sizes, 3, 1);
    widget_on_change(&size, option_changed, "Size");

    widget_label(p, &segmented_heading, RIGHT, 112, 0, "Segmented control");
    widget_set_style(&segmented_heading, WIDGET_HEADING);
    widget_segmented(p, &view, RIGHT, 132, views, 3, 0);
    widget_on_change(&view, option_changed, "View");

    widget_label(p, &slider_heading, RIGHT, 172, 0, "Slider");
    widget_set_style(&slider_heading, WIDGET_HEADING);
    widget_slider(p, &slider, RIGHT, 192, 200, 0, 10, 4);
    widget_on_change(&slider, slider_changed, NULL);
    ksnprintf(value_text, sizeof(value_text), "%d", slider.value);
    widget_label(p, &slider_value, RIGHT + 212, 192, 24, value_text);

    widget_label(p, &field_heading, LEFT, 172, 0, "Text field");
    widget_set_style(&field_heading, WIDGET_HEADING);
    name[0] = '\0';
    widget_textfield(p, &field, LEFT, 192, 224, name, NAME_MAX);
    widget_set_placeholder(&field, "Type here");
    widget_on_change(&field, field_changed, NULL);
    widget_on_submit(&field, field_submitted, NULL);

    widget_label(p, &list_heading, THIRD, 12, 0, "List");
    widget_set_style(&list_heading, WIDGET_HEADING);
    widget_list(p, &list, THIRD, 32, 168, 6, NULL, 12, 0);
    widget_on_row(&list, show_month, NULL);
    widget_on_change(&list, list_changed, NULL);
    widget_on_submit(&list, list_submitted, NULL);

    widget_label(p, &bar_heading, BAR_X, 12, 0, "Scrollbar");
    widget_set_style(&bar_heading, WIDGET_HEADING);
    widget_scrollbar(p, &bar, BAR_X, 32, 122, 20, 5, 0);
    widget_on_change(&bar, bar_changed, NULL);
    ksnprintf(bar_text, sizeof(bar_text), "%d", bar.value);
    widget_label(p, &bar_value, BAR_X + 20, 32, 24, bar_text);

    widget_label(p, &swatches_heading, THIRD, 172, 0, "Swatches");
    widget_set_style(&swatches_heading, WIDGET_HEADING);
    widget_accent_swatches(p, &swatches, THIRD, 192, 0);
    widget_on_change(&swatches, swatch_changed, NULL);

    ksnprintf(status_text, sizeof(status_text), "Nothing changed yet.");
    widget_label(p, &status, LEFT, 228, WIN_W - 2 * LEFT, status_text);
    widget_label(p, &hint, LEFT, 248, 0,
                 "Tab moves the focus. Enter runs OK, or submits the text field or the list.");
    widget_set_style(&hint, WIDGET_MUTED);
}

struct window *widgets_open(void)
{
    if (gallery) {
        wm_raise(gallery);
        return gallery;
    }
    gallery = wm_create(&gallery_class, "Widgets", 172, 200, WIN_W, WIN_H, &panel);
    if (!gallery)
        return NULL;
    gallery->resizable = 0;                     /* the layout has a fixed size */
    widget_panel_init(&panel, gallery);
    add_widgets();
    return gallery;
}

const struct app widgets_app = { .name = "Widgets", .icon = icon_widgets, .open = widgets_open };
