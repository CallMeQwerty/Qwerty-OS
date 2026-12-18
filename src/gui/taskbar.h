#ifndef QWERTY_GUI_TASKBAR_H
#define QWERTY_GUI_TASKBAR_H

#include "gui/gfx.h"
#include "gui/wm.h"

/* The taskbar: the strip along the bottom of the screen with the "Qwerty OS" label, a
 * button for every window, and the clock. A button shows whether its window has the
 * focus, is open, or is minimized or closed.
 *
 * Pinned windows come first, in the order they were pinned, then the other windows,
 * oldest first. A pinned window keeps its button after it is closed, so a click can open
 * it again: until the start menu exists, that is how the desktop's own windows come
 * back. */

/* Where the taskbar is, in screen coordinates. */
struct rect taskbar_rect(void);
/* Paints the taskbar. The window manager calls it, last, whenever it repaints. */
void taskbar_draw(void);
/* A left-button press at (x, y), inside taskbar_rect. A window's button shows and
 * raises the window, or minimizes it if it has the focus already. The button of a
 * closed pinned window opens it again. */
void taskbar_click(int x, int y);
/* Once a second: repaints the clock. */
void taskbar_every_second(void);

/* Pins w: its button stays after w is destroyed, with w's title, and a click on it then
 * calls reopen, which opens the window again and returns it (NULL if it cannot). The
 * pin keeps showing the title after w is freed, so the title must be a static string,
 * such as a string literal. There is room for TASKBAR_PINS pins; w must not be NULL. */
#define TASKBAR_PINS 8
void taskbar_pin(struct window *w, struct window *(*reopen)(void));
/* The window manager calls it before it frees w, so a pin of w shows w as closed. */
void taskbar_forget(const struct window *w);

#endif
