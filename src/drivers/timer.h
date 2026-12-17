#ifndef QWERTY_DRIVERS_TIMER_H
#define QWERTY_DRIVERS_TIMER_H

#include <stdint.h>

/* The PIT (8253/8254) channel 0 on IRQ 0, the kernel's tick. */

#define TIMER_HZ 100

void     timer_init(void);
uint32_t timer_ticks(void);
void     timer_sleep_ms(uint32_t ms);

#endif
