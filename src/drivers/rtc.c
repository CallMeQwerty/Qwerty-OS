#include "drivers/rtc.h"
#include "arch/x86/io.h"

#include <stdint.h>

/* CMOS real-time clock. QEMU keeps it in UTC unless started with -rtc base=localtime. */

static uint8_t cmos_read(uint8_t reg)
{
    outb(0x70, reg);
    return inb(0x71);
}

static void wait_update_done(void)
{
    /* Register A bit 7: an update is in progress (lasts under 2 ms). Bounded wait. */
    for (int i = 0; i < 100000 && (cmos_read(0x0A) & 0x80); i++)
        ;
}

static int from_bcd(uint8_t v)
{
    return (v & 0x0F) + (v >> 4) * 10;
}

void rtc_time(int *hour, int *minute, int *second)
{
    uint8_t s, m, h, s2, m2, h2;

    /* Read until two reads in a row agree, so we never catch a half-updated time. */
    wait_update_done();
    s = cmos_read(0x00);
    m = cmos_read(0x02);
    h = cmos_read(0x04);
    for (int tries = 0; tries < 5; tries++) {
        wait_update_done();
        s2 = cmos_read(0x00);
        m2 = cmos_read(0x02);
        h2 = cmos_read(0x04);
        if (s == s2 && m == m2 && h == h2)
            break;
        s = s2;
        m = m2;
        h = h2;
    }

    uint8_t status_b = cmos_read(0x0B);
    int pm = h & 0x80;
    h &= 0x7F;

    int hh = h, mm = m, ss = s;
    if (!(status_b & 0x04)) {                   /* BCD mode */
        hh = from_bcd(h);
        mm = from_bcd(m);
        ss = from_bcd(s);
    }
    if (!(status_b & 0x02)) {                   /* 12-hour mode */
        if (hh == 12)
            hh = 0;
        if (pm)
            hh += 12;
    }

    *hour = hh;
    *minute = mm;
    *second = ss;
}
