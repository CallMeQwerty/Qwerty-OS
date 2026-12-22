#ifndef QWERTY_APPS_EDITOR_H
#define QWERTY_APPS_EDITOR_H

#include "gui/app.h"
#include "gui/wm.h"

/* The Text Editor: one window with one text (apps/text.h), from a file (apps/text_file.h) or
 * new. It asks before it closes or opens another file while there are changes that are not
 * saved, and before it writes over a file that it has not read. */

/* The app, for the start menu and for the files that it opens. */
extern const struct app editor_app;

/* Opens the window with an empty text, or returns it if it is open already. NULL if the heap is
 * out of memory. */
struct window *editor_open(void);

#endif
