#ifndef QWERTY_GUI_TASKBAR_H
#define QWERTY_GUI_TASKBAR_H

#include "gui/gfx.h"
#include "gui/wm.h"

/* The taskbar: the strip along the bottom of the screen with the start button, a button for
 * every window that is open or minimized, oldest first, and the clock. A window's button
 * shows whether the window has the focus, is open or is minimized. A closed window has no
 * button: the start menu (gui/startmenu.h) opens it again.
 *
 * The window buttons share the room between the start button and the clock. Each is
 * taskbar_button_w wide while they all fit, then narrower, down to taskbar_button_min_w on
 * the 4 px grid; the windows after the ones that fit then have no button until others
 * close. A title longer than its button is clipped. */

/* Where the taskbar is, and its start button, in screen coordinates. */
struct rect taskbar_rect(void);
struct rect taskbar_start_rect(void);
/* Paints the taskbar. The window manager calls it, after the windows, whenever it
 * repaints. */
void taskbar_draw(void);
/* The mouse over the taskbar, in screen coordinates, as the window manager passes it: the
 * moves while the pointer is over the taskbar, drawn as hover, and WM_MOUSE_LEAVE when it
 * leaves; WM_MOUSE_DOWN for a left-button press on it, then every move and the
 * WM_MOUSE_UP, wherever the pointer is. A button acts when the left button goes up over
 * the button it went down on: the start button opens the start menu, and a window's button
 * shows and raises the window, or minimizes it if it has the focus already. */
void taskbar_mouse(const struct wm_mouse_event *e);
/* Forgets the button under the pointer and the one held down, without repainting or
 * calling anything: for the panic hook, after wm_cancel_mouse. */
void taskbar_cancel_mouse(void);
/* Once a second: repaints the clock. */
void taskbar_every_second(void);
/* The window manager calls it before it frees w, so that the taskbar forgets w. */
void taskbar_forget(const struct window *w);

#endif
