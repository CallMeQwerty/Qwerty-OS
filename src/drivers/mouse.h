#ifndef QWERTY_DRIVERS_MOUSE_H
#define QWERTY_DRIVERS_MOUSE_H

/* PS/2 mouse on the controller's aux port, IRQ 12. */

#include <stdint.h>

struct mouse_event {
    int dx, dy;                         /* screen direction: +y is down */
    int buttons;                        /* bit 0 left, bit 1 right, bit 2 middle */
    uint32_t tick;                      /* when it came, which can be long before mouse_poll */
};

/* Call with interrupts disabled: it talks to the PS/2 controller by polling. */
void mouse_init(void);
/* Takes the next event, with its movement scaled by the speed. */
int  mouse_poll(struct mouse_event *e);
int  mouse_pending(void);
/* When the next event came. Only while one is pending. */
uint32_t mouse_next_tick(void);

/* The pointer speed: mouse_poll scales every movement by speed / MOUSE_SPEED_DEFAULT, so
 * the default moves one pixel per count, 1 a fifth of that and 10 twice as far. What a
 * slow speed leaves of a count is carried over to the next event, so slow movements are not
 * lost. UI Settings and the shell's mouse command set it. */
#define MOUSE_SPEED_MIN     1
#define MOUSE_SPEED_MAX     10
#define MOUSE_SPEED_DEFAULT 5

int  mouse_get_speed(void);
/* Sets the speed, kept from MOUSE_SPEED_MIN to MOUSE_SPEED_MAX, and runs the listeners. */
void mouse_set_speed(int speed);
/* Functions called after every change of the speed, up to LISTENERS_MAX
 * (lib/listeners.h): UI Settings updates its slider from its own while its window is
 * open. Adding returns -1 if the list is full or being called, as listeners_add does; the
 * caller panics then. */
int  mouse_add_listener(void (*fn)(void)) __attribute__((warn_unused_result));
void mouse_remove_listener(void (*fn)(void));

#endif
