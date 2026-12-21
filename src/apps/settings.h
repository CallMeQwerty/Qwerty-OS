#ifndef QWERTY_APPS_SETTINGS_H
#define QWERTY_APPS_SETTINGS_H

#include "gui/app.h"
#include "gui/wm.h"

/* The Settings window (UI Settings): the theme, the accent color, the wallpaper, the mouse
 * speed and the clock format, one page each beside a list of the pages. A change applies at
 * once, and the window follows the changes that the shell's theme, accent, wallpaper, mouse
 * and clock commands make while it is open. Nothing is saved yet: that comes with the file
 * system (v0.4.0). */

/* The app, for the start menu. */
extern const struct app settings_app;

/* Opens the Settings window, or returns it if it is open already. NULL if the heap is out
 * of memory. */
struct window *settings_open(void);

#endif
