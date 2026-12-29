#ifndef QWERTY_GUI_WIDGET_H
#define QWERTY_GUI_WIDGET_H

#include "gui/gfx.h"
#include "gui/wm.h"

#include <stdint.h>

/* The widget toolkit: labels, buttons, checkboxes, radio groups, segmented controls, sliders,
 * text fields, lists, scrollbars and swatch groups that draw themselves in the theme's colors
 * and handle the mouse and the keyboard, and views, whose inside the app draws.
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
    WIDGET_VIEW,                                /* lines that the app draws, such as a text */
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

/* What a list shows in one row. Text that does not fit is shortened (widget_shorten). */
#define WIDGET_DETAIL_MAX 15
struct widget_row {
    const uint8_t *icon;                        /* ICON_SIZE square, before the text; or NULL */
    const char *text;
    char detail[WIDGET_DETAIL_MAX + 1];         /* at the right end, such as a size; or "" */
};
/* Fills in *row, which is empty, for one item of a list. The text must stay until the next
 * call. It runs while the list is drawn, for the rows in view: it must only look things up. */
typedef void (*widget_row_fn)(int item, struct widget_row *row, void *user);

/* The app's part of a view. The callbacks run for a view that takes input, but draw always. area
 * is where the lines are (widget_view_area). */
struct widget_view_class {
    /* Paints the lines in view, from wd->scroll. The background and the border are there already,
     * and the clip is area and one pixel to the left of it, for a caret. focused: the keys go
     * here now. Like a window's draw it must only paint. */
    void (*draw)(struct widget *wd, struct rect area, int focused);
    /* A key, with KEY_SHIFT and KEY_CTRL. Returns 1 if it was used. */
    int (*key)(struct widget *wd, int c);
    /* A press beside the scrollbar, WM_MOUSE_DOWN, and each WM_MOUSE_MOVE until the button is
     * let go, also outside area. */
    void (*mouse)(struct widget *wd, struct rect area, const struct wm_mouse_event *e);
};

struct widget {
    /* Read these. Change them only through the functions below, which repaint. */
    enum widget_kind kind;
    enum widget_style style;
    struct rect r;                              /* bounds, without the focus ring around them */
    const char *text;                           /* label, button, checkbox; not copied */
    const char *const *options;                 /* radio group, segmented, list; not copied.
                                                 * NULL for a list with on_row */
    int count;                                  /* how many options, items, colors or lines */
    int value;                                  /* see enum widget_kind */
    int min, max;                               /* slider */
    int enabled;
    int visible;

    char *buf;                                  /* text field: the app's text; not copied */
    int max_len;                                /* text field: buf holds max_len chars + NUL */
    const char *placeholder;                    /* text field: shown while it is empty */
    int scroll;                                 /* the first char, item or line shown */
    int rows;                                   /* list, view: how many show at once */
    int total, page;                            /* scrollbar: lines in all, and in view */
    const uint32_t *colors;                     /* swatch group; NULL: theme_accents */

    widget_fn on_click;                         /* button */
    void *click_user;
    widget_fn on_change;                        /* every kind with a value */
    void *change_user;
    widget_fn on_submit;                        /* text field, list: Enter, double click */
    void *submit_user;
    widget_row_fn on_row;                       /* list: what its rows show */
    void *row_user;
    const struct widget_view_class *view;       /* view */

    /* The toolkit's own. */
    struct widget_panel *panel;
    struct widget *next;
};

struct widget_panel {
    struct window *win;
    struct widget *first, *last;
    /* The toolkit's own; a NULL widget is none. */
    struct widget *focus;                       /* gets the keys */
    struct widget *key_focus;                   /* had the focus at the last key press */
    int key_used;                               /* and a widget used that press */
    int focus_shown;                            /* the focus ring shows: keys were used */
    struct widget *hot;                         /* under the pointer */
    int hot_part;                               /* and its part there, or -1 */
    struct widget *pressed;                     /* got the press and holds the mouse */
    int pressed_part;
    int grab;                                   /* a dragged thumb: pointer y - its top */
    struct widget *clicked;                     /* got the last press, and has the same items */
    struct widget *refilled;                    /* got it, and has other items now */
    struct widget *safe;                        /* an open question's safe answer, or none */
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
/* Tab, Shift+Tab, Enter, Space, the arrows, Home and End, in a text field the characters,
 * Backspace and Delete, and in a view all but Shift+Tab, from a window's key callback. Returns 1
 * if a widget used the key, 0 if the window may use it for something else. KEY_SHIFT and KEY_CTRL
 * make no difference but in a view. What a key does can put the focus on something else, so while
 * it is held down, its repeats do not go into a text field or a view that did not get the press,
 * nor to the window if a widget used the press. The arrows, Home and End change only a widget that
 * got the press, and Enter and Space act once for each press outside text fields and views. */
int widget_panel_key(struct widget_panel *p, int c);
/* For a question that has appeared or changed, so that it gets an answer of its own: a button or
 * an arrow key that is held does nothing more, and a press on anything but safe counts only if it
 * can be an answer (wm_press_answers): it came later than the time of a double click after the
 * question was on the screen, and after the last press, wherever that was. safe is the answer that
 * changes nothing, such as Cancel; it gets the focus. Call it with NULL when the question is over,
 * and every press counts again. */
void widget_panel_ask(struct widget_panel *p, struct widget *safe);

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
 * no items (count 0 or less) there is nothing to choose, but the list can have the focus, so
 * that the keys work as soon as it gets some. */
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

/* A view, with a border like a list's and room for whole lines, 16 px each, inside it. The app
 * draws them and takes the keys and the mouse (view, which must stay). It has no lines until
 * widget_set_lines, and with more than fit, a scrollbar at its right end scrolls them. */
void widget_view(struct widget_panel *p, struct widget *wd, int x, int y, int w, int h,
                 const struct widget_view_class *view);

/* fn runs when the button is clicked, with the mouse or with Space or Enter. */
void widget_on_click(struct widget *wd, widget_fn fn, void *user);
/* fn runs after the user changed the value, with wd->value already the new one; for a text
 * field, after the user changed the text. It does not run for widget_set_value or
 * widget_set_text. */
void widget_on_change(struct widget *wd, widget_fn fn, void *user);
/* fn runs when Enter is pressed in the text field, or in the list, which has the item in
 * wd->value; a double click on an item does the same, unless the items changed between its two
 * presses. Without it, Enter runs the window's primary button, as it does elsewhere. */
void widget_on_submit(struct widget *wd, widget_fn fn, void *user);
/* fn says what the rows of a list show, instead of an array of texts: for icons and a second
 * column, or items that the app keeps in its own way. Give widget_list NULL for the items, and a
 * width: it does not measure them. */
void widget_on_row(struct widget *wd, widget_row_fn fn, void *user);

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
/* The items of a list changed: there are count now, in items unless the list has on_row, and
 * the chosen one is at selected. It stays in the row where it was, as far as the new items
 * allow, so that the view does not jump; widget_set_value scrolls it into view if it was not.
 * Does not call on_change. */
void widget_set_items(struct widget *wd, const char *const *items, int count, int selected);
/* How many lines a view has, or a scrollbar's view in all. It scrolls back if it is past the last
 * ones now. Does not call on_change. */
void widget_set_lines(struct widget *wd, int count);
/* Scrolls a view: line first to its top, as far as the lines go, or as little as it takes to show
 * line. */
void widget_scroll_to(struct widget *wd, int first);
void widget_show_line(struct widget *wd, int line);
/* Where a view's lines are: inside its border and beside the scrollbar, if it has one now. */
struct rect widget_view_area(const struct widget *wd);
/* Repaints wd, after a change to what a view shows. */
void widget_repaint(struct widget *wd);
/* Moves wd to r, or gives it another size: for the resize callback of a window. Keep the height
 * of its kind, but for a list or a view, which shows as many whole rows as fit, and a
 * scrollbar. */
void widget_set_rect(struct widget *wd, struct rect r);
/* A disabled widget is drawn dimmed and takes no input; a hidden one is not drawn at all.
 * Either loses the focus. */
void widget_set_enabled(struct widget *wd, int enabled);
void widget_set_visible(struct widget *wd, int visible);
/* Gives wd the keyboard focus. The ring shows if it did before, so after a key, not after a
 * click. */
void widget_focus(struct widget *wd);

/* The most characters in one line that is put together or shortened to fit: as many as fit across
 * 1024 px. A wider window shows no more of them. */
#define WIDGET_LINE_MAX 128
/* Copies text to out, max characters at most and the NUL. One that is longer gets "..." in
 * place of its middle, so that the end, such as a file's extension, still shows. */
void widget_shorten(char *out, const char *text, int max);
/* Puts before, name and after together in out, which has room for WIDGET_LINE_MAX characters and
 * the NUL. If they do not fit in width pixels, the name is shortened, so that the rest still
 * shows. */
void widget_compose(char *out, int width, const char *before, const char *name, const char *after);

#endif
