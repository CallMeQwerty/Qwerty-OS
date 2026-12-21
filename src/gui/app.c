#include "gui/app.h"
#include "gui/wm.h"

#include <stddef.h>

static const struct app *apps[APP_MAX];
static int num_apps;

void app_register(const struct app *app)
{
    if (num_apps < APP_MAX)
        apps[num_apps++] = app;
}

int app_count(void)
{
    return num_apps;
}

const struct app *app_at(int i)
{
    return i >= 0 && i < num_apps ? apps[i] : NULL;
}

struct window *app_launch(const struct app *app)
{
    struct window *w = app->open();
    if (w)
        wm_raise(w);
    return w;
}
