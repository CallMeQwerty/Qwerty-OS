#ifndef QWERTY_GUI_APP_H
#define QWERTY_GUI_APP_H

#include "gui/wm.h"

#include <stdint.h>

/* The app registry: the apps that the start menu lists, in the order they were registered.
 * Each app describes itself with a struct app next to its code in apps/, and gui_run
 * registers them at boot. */

struct app {
    const char *name;                           /* the start menu's label; static */
    const uint8_t *icon;                        /* ICON_SIZE square, as gui/icons.h says */
    /* Opens the app's window, or returns it if it is open already, hidden or not. NULL if
     * it cannot, because the heap is out of memory. The app sets itself up here: open takes
     * nothing, so what an app needs from the kernel it asks the kernel for. */
    struct window *(*open)(void);
};

/* Room for this many apps; app_register leaves out the rest. */
#define APP_MAX 16

/* Adds app at the end of the list. The registry keeps the pointer, so app must stay, as a
 * static const struct app does. */
void app_register(const struct app *app);
/* How many apps there are, and the one at index i, the first registered at 0. NULL if
 * there is no app i. */
int app_count(void);
const struct app *app_at(int i);
/* Opens app, or shows its window and puts it on top if it is open already: what the start
 * menu does. Returns the window, or NULL if the app could not open it. */
struct window *app_launch(const struct app *app);

#endif
