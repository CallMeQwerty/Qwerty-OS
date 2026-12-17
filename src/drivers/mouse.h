#ifndef QWERTY_DRIVERS_MOUSE_H
#define QWERTY_DRIVERS_MOUSE_H

/* PS/2 mouse on the controller's aux port, IRQ 12. */

struct mouse_event {
    int dx, dy;                         /* screen direction: +y is down */
    int buttons;                        /* bit 0 left, bit 1 right, bit 2 middle */
};

/* Call with interrupts disabled: it talks to the PS/2 controller by polling. */
void mouse_init(void);
int  mouse_poll(struct mouse_event *e);
int  mouse_pending(void);

#endif
