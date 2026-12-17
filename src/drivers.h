#ifndef DRIVERS_H
#define DRIVERS_H

#include <stdint.h>

#define TIMER_HZ 100

void     timer_init(void);
uint32_t timer_ticks(void);
void     timer_sleep_ms(uint32_t ms);

void keyboard_init(void);
/* Next key from the PS/2 keyboard, or -1. Ctrl+letter arrives as 1-26. */
int  keyboard_poll(void);
int  keyboard_pending(void);
/* Next key from the serial port (CR -> '\n', DEL -> '\b'), or -1. */
int  serial_getkey(void);
/* Blocks (halting the CPU between interrupts) until a key arrives from either. */
char keyboard_getchar(void);

struct mouse_event {
    int dx, dy;                         /* screen direction: +y is down */
    int buttons;                        /* bit 0 left, bit 1 right, bit 2 middle */
};

/* Call with interrupts disabled: it talks to the PS/2 controller by polling. */
void mouse_init(void);
int  mouse_poll(struct mouse_event *e);
int  mouse_pending(void);

/* Wall-clock time from the CMOS real-time clock. */
void rtc_time(int *hour, int *minute, int *second);

#endif
