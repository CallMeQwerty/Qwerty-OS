#ifndef QWERTY_GUI_TASKBAR_H
#define QWERTY_GUI_TASKBAR_H

#include "gui/gfx.h"

/* The taskbar: the strip along the bottom of the screen with the "Qwerty OS" label, a
 * button for every window, oldest first, and the clock. A window's button shows whether
 * it has the focus, is open or is hidden. */

/* Where the taskbar is, in screen coordinates. */
struct rect taskbar_rect(void);
/* Paints the taskbar. The window manager calls it, last, whenever it repaints. */
void taskbar_draw(void);
/* A left-button press at (x, y), inside taskbar_rect. A window's button shows and
 * raises the window, or hides it if it has the focus already. */
void taskbar_click(int x, int y);
/* Once a second: repaints the clock. */
void taskbar_every_second(void);

#endif
