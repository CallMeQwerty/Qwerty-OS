#ifndef QWERTY_APPS_WELCOME_H
#define QWERTY_APPS_WELCOME_H

#include "gui/wm.h"

/* The Welcome window: short notes on how to use the desktop. */

/* Opens the Welcome window, or returns it if it is open already. NULL if the heap is
 * out of memory. */
struct window *welcome_open(void);

#endif
