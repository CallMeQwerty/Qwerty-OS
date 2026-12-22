#include "gui/app.h"
#include "gui/wm.h"
#include "lib/kstring.h"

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

/* What follows the last dot of the name at the end of path, or "". A dot that starts the name
 * hides it on Unix and starts no extension. */
static const char *extension(const char *path)
{
    const char *found = "", *start = path;
    for (const char *s = path; *s; s++) {
        if (*s == '/') {
            start = s + 1;
            found = "";
        } else if (*s == '.' && s > start) {
            found = s + 1;
        }
    }
    return found;
}

const struct app *app_for_file(const char *path)
{
    const char *wanted = extension(path);
    for (int i = 0; i < num_apps; i++) {
        if (!apps[i]->open_file)
            continue;
        for (const char *const *e = apps[i]->extensions; e && *e; e++)
            if (strcasecmp(*e, wanted) == 0)
                return apps[i];
    }
    return NULL;
}

struct window *app_open_file(const struct app *app, const char *path)
{
    struct window *w = app->open_file(path);
    if (w)
        wm_raise(w);
    return w;
}
