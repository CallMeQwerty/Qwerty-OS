#include "drivers/timer.h"
#include "arch/x86/idt.h"
#include "arch/x86/io.h"
#include "kernel/thread.h"

#include <stdint.h>

#define PIT_BASE_HZ 1193182u

static volatile uint32_t ticks;                 /* only the interrupt handler writes it */

static void timer_irq(struct regs *r)
{
    (void)r;
    ticks++;
    thread_tick();
}

void timer_init(void)
{
    uint32_t divisor = PIT_BASE_HZ / TIMER_HZ;

    outb(0x43, 0x36);                           /* channel 0, lo/hi byte, mode 3 */
    outb(0x40, (uint8_t)(divisor & 0xFF));
    outb(0x40, (uint8_t)(divisor >> 8));
    irq_install(0, timer_irq);
}

uint32_t timer_ticks(void)
{
    return ticks;
}

void timer_sleep_ms(uint32_t ms)
{
    const uint32_t ms_per_tick = 1000 / TIMER_HZ;
    if (ms > 0)                                 /* rounded up, and the first can come at once */
        thread_sleep(ms / ms_per_tick + (ms % ms_per_tick != 0) + 1);
}
