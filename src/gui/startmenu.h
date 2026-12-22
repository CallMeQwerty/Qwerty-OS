#ifndef QWERTY_GUI_STARTMENU_H
#define QWERTY_GUI_STARTMENU_H

/* The start menu: a popup (struct wm_popup) above the start button that lists the
 * registered apps (gui/app.h), one row each with its icon and name. Clicking a row, or
 * Enter on the selected one, launches the app: it opens, or its window comes to the front
 * if it is open already, and the menu closes. The row under the pointer is selected, and
 * the arrow keys, Home and End move the selection. Escape or a press outside the menu
 * closes it, and so does KEY_START, which opens it too. */

/* Opens the start menu, unless it is open already. The start button calls it. */
void startmenu_open(void);
/* KEY_START from the keyboard: opens the start menu with the first row selected, so that
 * Enter launches it, or closes the menu if it is open. */
void startmenu_toggle(void);
/* Is the start menu open? The start button looks pressed while it is. */
int startmenu_is_open(void);

#endif
