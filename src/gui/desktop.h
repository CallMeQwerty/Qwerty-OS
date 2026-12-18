#ifndef QWERTY_GUI_DESKTOP_H
#define QWERTY_GUI_DESKTOP_H

#include "gui/gfx.h"

/* The desktop background: what is behind the windows, above the taskbar. */

/* The area above the taskbar, in screen coordinates: where the background shows and
 * where windows are kept. */
struct rect desktop_rect(void);

/* Paints the background inside r, in screen coordinates: the wallpaper (gui/wallpaper.h)
 * and the version label in the bottom right corner. The window manager calls it first
 * whenever it repaints part of the screen, with the clip and r set to the damaged area
 * and the origin at the screen's corner; the windows and the taskbar are painted over
 * it afterwards. This is the one place that paints the background. */
void desktop_draw(struct rect r);

#endif
