#ifndef QWERTY_DRIVERS_KEYBOARD_H
#define QWERTY_DRIVERS_KEYBOARD_H

/* PS/2 keyboard on IRQ 1, scan code set 1, US layout. */

#include <stdint.h>

void keyboard_init(void);
/* Keys that are not characters arrive as these codes. They are above 0x7F, outside ASCII,
 * so code that takes only text, such as the shell, ignores them. */
#define KEY_UP      0x80
#define KEY_DOWN    0x81
#define KEY_LEFT    0x82
#define KEY_RIGHT   0x83
#define KEY_HOME    0x84
#define KEY_END     0x85
#define KEY_BACKTAB 0x86                        /* Shift+Tab */
#define KEY_DELETE  0x87
#define KEY_START   0x88                        /* the start menu: a Windows key pressed and
                                                 * let go with no other key in between, or
                                                 * Ctrl+Esc */
#define KEY_PAGE_UP   0x89
#define KEY_PAGE_DOWN 0x8A

/* Added to the code of an arrow, Home, End, Page Up or Page Down that was pressed with Shift or
 * Ctrl held: Shift+Left is KEY_SHIFT | KEY_LEFT. Where that makes no difference, compare
 * KEY_PLAIN(c). */
#define KEY_SHIFT 0x100
#define KEY_CTRL  0x200
#define KEY_PLAIN(c) ((c) & ~(KEY_SHIFT | KEY_CTRL))

/* Next key from the PS/2 keyboard, or -1: a character, or one of the KEY_ codes. Ctrl+letter
 * arrives as 1-26. */
int  keyboard_poll(void);
/* Did the key that keyboard_poll returned last come from a key that is held down and repeats,
 * not from a new press? */
int  keyboard_repeated(void);
int  keyboard_pending(void);
/* The tick when the next key came. Only while one is pending. */
uint32_t keyboard_next_tick(void);

#endif
