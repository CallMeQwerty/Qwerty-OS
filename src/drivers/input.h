#ifndef QWERTY_DRIVERS_INPUT_H
#define QWERTY_DRIVERS_INPUT_H

/* Waiting for the keyboard and the mouse. One thread reads both: the one that runs the desktop,
 * or the shell in text mode. */

/* For the interrupt handlers: something new is in a queue. */
void input_arrived(void);

/* Waits until input arrives, or until the next tick, because the serial port has to be polled:
 *
 *     uint32_t flags = irq_save();
 *     if (!keyboard_pending() && !mouse_pending())
 *         input_wait();
 *     irq_restore(flags);
 *
 * Interrupts must be off from the look at the queues on, or a key could arrive in between and
 * wait for the tick. */
void input_wait(void);

#endif
