#ifndef QWERTY_APPS_TERMINAL_H
#define QWERTY_APPS_TERMINAL_H

#include "gui/app.h"
#include "gui/wm.h"

/* The Terminal: the console's 80x25 grid in a window, where the shell runs. Keys typed
 * while it has the focus go to the shell. There is one console, so there is at most one
 * Terminal. */

/* The app, for the start menu. */
extern const struct app terminal_app;

/* Opens the Terminal, or returns it if it is open already. NULL if the heap is out of
 * memory. */
struct window *terminal_open(void);
/* The Terminal, or NULL if it is not open. */
struct window *terminal_window(void);
/* Repaints the rows the console changed since the last call. The event loop calls it
 * before every wm_compose. */
void terminal_sync(void);

#endif
