#ifndef QWERTY_DRIVERS_TIMER_H
#define QWERTY_DRIVERS_TIMER_H

#include <stdint.h>

/* The PIT (8253/8254) channel 0 on IRQ 0, the kernel's tick. It also ends the turns of the
 * threads: see kernel/thread.h. */

#define TIMER_HZ 100

void     timer_init(void);
uint32_t timer_ticks(void);
/* The calling thread waits at least that long and up to two ticks more, and others run. */
void     timer_sleep_ms(uint32_t ms);

#endif
