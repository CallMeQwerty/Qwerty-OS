#include "apps/welcome.h"
#include "gui/gfx.h"
#include "gui/theme.h"
#include "gui/wm.h"

#include <stddef.h>

static struct window *welcome_window;

static void welcome_draw(struct window *w, struct rect damage)
{
    static const char *const lines[] = {
        "Welcome to Qwerty OS!",
        "",
        "- Drag windows by their title bar.",
        "- Click x to close, taskbar to reopen.",
        "- Type in the Terminal: try 'help'.",
        "- Ctrl+Alt+G frees the mouse (QEMU).",
    };
    (void)w;
    (void)damage;
    const struct theme *t = theme_current();
    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
        gfx_text(t->content_pad, t->content_pad + (int)i * t->line_h, lines[i],
                 i == 0 ? t->surface_accent : t->surface_text, 0, 0);
}

static void welcome_destroy(struct window *w)
{
    (void)w;
    welcome_window = NULL;
}

static const struct window_class welcome_class = {
    .draw = welcome_draw,
    .destroy = welcome_destroy,
};

struct window *welcome_open(void)
{
    if (!welcome_window)
        welcome_window = wm_create(&welcome_class, "Welcome", 680, 230, 324, 130, NULL);
    return welcome_window;
}
