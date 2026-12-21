#ifndef QWERTY_APPS_SYSTEM_H
#define QWERTY_APPS_SYSTEM_H

#include "gui/app.h"
#include "gui/wm.h"

/* The System window: usable, used and free memory, the screen mode, the uptime, the
 * clock and the boot loader's name. */

/* The app, for the start menu. */
extern const struct app system_app;

/* Opens the System window, or returns it if it is open already. NULL if the heap is out
 * of memory. */
struct window *system_open(void);

#endif
