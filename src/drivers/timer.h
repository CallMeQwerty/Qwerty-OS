#ifndef QWERTY_DRIVERS_TIMER_H
#define QWERTY_DRIVERS_TIMER_H

#include <stdint.h>

/* The PIT (8253/8254) channel 0 on IRQ 0, the kernel's tick. It also ends the turns of the
 * threads: see kernel/thread.h. */

#define TIMER_HZ 100

void     timer_init(void);
uint32_t timer_ticks(void);
/* How many ticks a wait of at least that long takes: none for 0, and always less than 2^31. The
 * first tick can come at once, so it is one more than the time needs. */
static inline uint32_t timer_ticks_for(uint32_t ms)
{
    const uint32_t ms_per_tick = 1000 / TIMER_HZ;
    return ms ? ms / ms_per_tick + (ms % ms_per_tick != 0) + 1 : 0;
}
/* The calling thread waits at least that long and up to two ticks more, and others run. */
void     timer_sleep_ms(uint32_t ms);

#endif
