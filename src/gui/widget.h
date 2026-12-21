#ifndef QWERTY_GUI_WIDGET_H
#define QWERTY_GUI_WIDGET_H

#include "gui/gfx.h"
#include "gui/wm.h"

/* The widget toolkit: labels, buttons, checkboxes, radio groups, segmented controls, sliders,
 * text fields, lists, scrollbars and swatch groups that draw themselves in the theme's colors
 * and handle the mouse and the keyboard.
 *
 * Widgets live in a panel, one per window, which keeps them in a list: the order they were
 * added is the order Tab moves the focus in. The app owns the memory of the panel and its
 * widgets, usually static, and fills each widget in with one of the constructors below. The
 * window's class passes draw, mouse and key on to the panel; a window whose data is its
 * panel can use widget_window_draw, widget_window_mouse and widget_window_key as they are:
 *
 *     static struct widget_panel panel;
 *     static struct widget name, ok;
 *
 *     win = wm_create(&my_class, "Hello", 100, 100, 200, 80, &panel);
 *     widget_panel_init(&panel, win);
 *     widget_label(&panel, &name, 12, 12, 0, "Hello!");
 *     widget_button(&panel, &ok, 12, 44, 80, "OK");
 *     widget_set_style(&ok, WIDGET_PRIMARY);
 *     widget_on_click(&ok, ok_clicked, NULL);
 *
 * Coordinates are content coordinates. Widgets paint and are repainted on their own: a
 * change through a widget_set_ function, a hover, a press or a focus change repaints that
 * widget and nothing else. */

enum widget_kind {
    WIDGET_LABEL,                               /* one line of text */
    WIDGET_BUTTON,                              /* runs an action when clicked */
    WIDGET_CHECKBOX,                            /* on or off: value 1 or 0 */
    WIDGET_RADIO,                               /* one of a column of options: value its index */
    WIDGET_SEGMENTED,                           /* one of a row of options: value its index */
    WIDGET_SLIDER,                              /* a number from min to max: value */
    WIDGET_TEXTFIELD,                           /* one line of text to edit: value the caret */
    WIDGET_LIST,                                /* one of a column of items: value its index */
    WIDGET_SCROLLBAR,                           /* the first line of a view: value, 0 up */
    WIDGET_SWATCHES,                            /* one of a row of colors: value its index */
};

/* WIDGET_PRIMARY marks the window's default action, which Enter runs: at most one button
 * per window. While it is disabled, Enter does nothing outside other buttons. */
enum widget_style {
    WIDGET_NORMAL,
    WIDGET_HEADING,                             /* label in surface-accent */
    WIDGET_MUTED,                               /* label in surface-text-muted */
    WIDGET_PRIMARY,                             /* button in accent */
};

struct widget;
struct widget_panel;

/* A callback with the widget it came from and the pointer given with it. It may change any
 * widget, and hide or destroy the window, as long as it does not touch a destroyed window's
 * widgets afterwards. */
typedef void (*widget_fn)(struct widget *wd, void *user);

struct widget {
    /* Read these. Change them only through the functions below, which repaint. */
    enum widget_kind kind;
    enum widget_style style;
    struct rect r;                              /* bounds, without the focus ring around them */
    const char *text;                           /* label, button, checkbox; not copied */
    const char *const *options;                 /* radio group, segmented, list; not copied */
    int count;                                  /* how many options, items or colors */
    int value;                                  /* see enum widget_kind */
    int min, max;                               /* slider */
    int enabled;
    int visible;

    char *buf;                                  /* text field: the app's text; not copied */
    int max_len;                                /* text field: buf holds max_len chars + NUL */
    const char *placeholder;                    /* text field: shown while it is empty */
    int scroll;                                 /* text field, list: the first char or item shown */
    int rows;                                   /* list: how many items show at once */
    int total, page;                            /* scrollbar: lines in all, and in view */
    const uint32_t *colors;                     /* swatch group; NULL: theme_accents */

    widget_fn on_click;                         /* button */
    void *click_user;
    widget_fn on_change;                        /* every kind with a value */
    void *change_user;
    widget_fn on_submit;                        /* text field: Enter */
    void *submit_user;

    /* The toolkit's own. */
    struct widget_panel *panel;
    struct widget *next;
};

struct widget_panel {
    struct window *win;
    struct widget *first, *last;
    /* The toolkit's own; a NULL widget is none. */
    struct widget *focus;                       /* gets the keys */
    int focus_shown;                            /* the focus ring shows: keys were used */
    struct widget *hot;                         /* under the pointer */
    int hot_part;                               /* and its part there, or -1 */
    struct widget *pressed;                     /* got the press and holds the mouse */
    int pressed_part;
    int grab;                                   /* a dragged thumb: pointer y - its top */
};

/* ---------- panels ---------- */

/* Empties p and ties it to win, whose content area it fills. Call it again to reuse p for
 * another window, and with NULL from the window's destroy callback, so that nothing repaints
 * through the freed window. */
void widget_panel_init(struct widget_panel *p, struct window *win);
/* Paints the widgets that overlap damage, in content coordinates: for a window's draw. */
void widget_panel_draw(struct widget_panel *p, struct rect damage);
/* Hover, press, click and drag, from a window's mouse callback. */
void widget_panel_mouse(struct widget_panel *p, const struct wm_mouse_event *e);
/* Tab, Shift+Tab, Enter, Space, the arrows, Home and End, and in a text field the characters,
 * Backspace and Delete, from a window's key callback. Returns 1 if a widget used the key, 0 if
 * the window may use it for something else. */
int widget_panel_key(struct widget_panel *p, int c);

/* Window callbacks for a window whose data is its panel. */
void widget_window_draw(struct window *w, struct rect damage);
void widget_window_mouse(struct window *w, const struct wm_mouse_event *e);
void widget_window_key(struct window *w, int c);

/* ---------- widgets ----------
 * Each fills wd in and adds it to the end of p, enabled and visible, with no callbacks. A
 * width of 0 or less fits the text. */

/* One line of text, 16 px high. Give a width when the text will change, so that the label
 * repaints all of its old text. */
void widget_label(struct widget_panel *p, struct widget *wd, int x, int y, int w, const char *text);
/* A button, 24 px high, with its text in the middle. */
void widget_button(struct widget_panel *p, struct widget *wd, int x, int y, int w,
                   const char *text);
/* A 16 x 16 box with its text 8 px to the right; checked is 1 or 0. */
void widget_checkbox(struct widget_panel *p, struct widget *wd, int x, int y, const char *text,
                     int checked);
/* count options in a column, 24 px apart, with selected checked. With no options (count 0
 * or less) the group takes no input. */
void widget_radio(struct widget_panel *p, struct widget *wd, int x, int y,
                  const char *const *options, int count, int selected);
/* count options side by side, as wide as the widest, 24 px high, with selected checked.
 * With no options it takes no input. */
void widget_segmented(struct widget_panel *p, struct widget *wd, int x, int y,
                      const char *const *options, int count, int selected);
/* A slider w px wide, 16 px high, for whole numbers from min to max; any int range works.
 * A max below min is taken as min: a slider that cannot move. Show its value next to it in
 * a label: the guidelines ask for it. */
void widget_slider(struct widget_panel *p, struct widget *wd, int x, int y, int w, int min, int max,
                   int value);
/* A text field, 24 px high, that edits buf in place: the app's buffer, with room for max_len
 * characters and the NUL, holding the text to start with, cut to max_len. The caret starts at
 * the end. A width of 0 or less fits max_len characters. */
void widget_textfield(struct widget_panel *p, struct widget *wd, int x, int y, int w, char *buf,
                      int max_len);
/* count items in a column, rows of them in view (20 px each, inside a 1 px border), with
 * selected chosen. With more items than rows, a scrollbar inside the right border scrolls
 * them; give such a list at least 2 rows, or the thumb fills the track and cannot move. With
 * no items (count 0 or less) the list takes no input. */
void widget_list(struct widget_panel *p, struct widget *wd, int x, int y, int w, int rows,
                 const char *const *items, int count, int selected);
/* A vertical scrollbar, 12 px wide and h px high, for a view that shows page of total lines:
 * value is the first line in view, from 0 to total - page. The app scrolls the view from
 * on_change. With nothing to scroll (total at most page) it takes no input. */
void widget_scrollbar(struct widget_panel *p, struct widget *wd, int x, int y, int h, int total,
                      int page, int value);
/* count colors (0xRRGGBB) side by side, 24 x 24 swatches 8 px apart, with selected checked.
 * The check mark is accent_text, so a color needs 3:1 against it, as every accent has. With
 * no colors (count 0 or less) the group takes no input. */
void widget_swatches(struct widget_panel *p, struct widget *wd, int x, int y,
                     const uint32_t *colors, int count, int selected);
/* The same with the accent options of theme_accents; value is an index into it. */
void widget_accent_swatches(struct widget_panel *p, struct widget *wd, int x, int y, int selected);

/* fn runs when the button is clicked, with the mouse or with Space or Enter. */
void widget_on_click(struct widget *wd, widget_fn fn, void *user);
/* fn runs after the user changed the value, with wd->value already the new one; for a text
 * field, after the user changed the text. It does not run for widget_set_value or
 * widget_set_text. */
void widget_on_change(struct widget *wd, widget_fn fn, void *user);
/* fn runs when Enter is pressed in the text field. Without it, Enter runs the window's
 * primary button, as it does elsewhere. */
void widget_on_submit(struct widget *wd, widget_fn fn, void *user);

void widget_set_style(struct widget *wd, enum widget_style style);
/* Shows text instead; it is not copied. Call it again after changing the text in place. A
 * text field copies text into its buffer instead, cut to max_len, and moves the caret to the
 * end; after changing the buffer in place, pass the buffer itself. */
void widget_set_text(struct widget *wd, const char *text);
/* What a text field shows in surface_text_muted while it is empty; it is not copied. */
void widget_set_placeholder(struct widget *wd, const char *text);
/* Sets the value, kept in range, without calling on_change. A list scrolls the item into
 * view. */
void widget_set_value(struct widget *wd, int value);
/* A disabled widget is drawn dimmed and takes no input; a hidden one is not drawn at all.
 * Either loses the focus. */
void widget_set_enabled(struct widget *wd, int enabled);
void widget_set_visible(struct widget *wd, int visible);
/* Gives wd the keyboard focus and shows the focus ring. */
void widget_focus(struct widget *wd);

#endif
