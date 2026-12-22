#include "apps/welcome.h"
#include "gui/app.h"
#include "gui/icons.h"
#include "gui/theme.h"
#include "gui/widget.h"
#include "gui/wm.h"

#include <stddef.h>

/* The lines, one label each; the empty one is a gap. */
static const char *const lines[] = {
    "Welcome to Qwerty OS!",
    "",
    "- Drag windows by their title bar.",
    "- Start apps from the Qwerty OS menu.",
    "- Type in the Terminal: try 'help'.",
    "- Ctrl+Alt+G frees the mouse (QEMU).",
};
#define NUM_LINES (sizeof(lines) / sizeof(lines[0]))

static struct window *welcome_window;
static struct widget_panel panel;
static struct widget labels[NUM_LINES];

static void welcome_destroy(struct window *w)
{
    (void)w;
    welcome_window = NULL;
    widget_panel_init(&panel, NULL);            /* forget the window and the widgets */
}

static const struct window_class welcome_class = {
    .draw = widget_window_draw,
    .mouse = widget_window_mouse,
    .key = widget_window_key,
    .destroy = welcome_destroy,
};

struct window *welcome_open(void)
{
    if (welcome_window)
        return welcome_window;
    welcome_window = wm_create(&welcome_class, "Welcome", 680, 40, 324, 130, &panel);
    if (!welcome_window)
        return NULL;
    /* The labels have a fixed layout: the window can grow, but not shrink below it. */
    welcome_window->min_w = welcome_window->content_w;
    welcome_window->min_h = welcome_window->content_h;

    const struct theme *t = theme_current();
    widget_panel_init(&panel, welcome_window);
    for (unsigned i = 0; i < NUM_LINES; i++) {
        if (!lines[i][0])
            continue;
        widget_label(&panel, &labels[i], t->content_pad, t->content_pad + (int)i * t->line_h, 0,
                     lines[i]);
    }
    widget_set_style(&labels[0], WIDGET_HEADING);
    return welcome_window;
}

const struct app welcome_app = { .name = "Welcome", .icon = icon_welcome, .open = welcome_open };
