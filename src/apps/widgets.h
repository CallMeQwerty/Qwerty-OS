#ifndef QWERTY_APPS_WIDGETS_H
#define QWERTY_APPS_WIDGETS_H

#include "gui/app.h"
#include "gui/wm.h"

/* The Widgets window: every widget of the toolkit in every state, for trying them out and
 * for the GUI tests. The start menu and the shell's widgets command open it. */

/* The app, for the start menu. */
extern const struct app widgets_app;

/* Opens the Widgets window, or shows it and puts it on top if it is open already. NULL if
 * the heap is out of memory. */
struct window *widgets_open(void);

#endif
