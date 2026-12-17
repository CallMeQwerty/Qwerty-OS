#ifndef QWERTY_DRIVERS_KEYBOARD_H
#define QWERTY_DRIVERS_KEYBOARD_H

/* PS/2 keyboard on IRQ 1, scan code set 1, US layout. */

void keyboard_init(void);
/* Next key from the PS/2 keyboard, or -1. Ctrl+letter arrives as 1-26. */
int  keyboard_poll(void);
int  keyboard_pending(void);

#endif
