#include "drivers/rtc.h"
#include "arch/x86/cpu.h"
#include "arch/x86/io.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* CMOS real-time clock. QEMU keeps it in UTC unless started with -rtc base=localtime. */

/* Two ports for one register, so no other thread may come in between. */
static uint8_t cmos_read(uint8_t reg)
{
    uint32_t flags = irq_save();
    outb(0x70, reg);
    uint8_t value = inb(0x71);
    irq_restore(flags);
    return value;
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

/* Reads the time registers, and those of the date after them. */
static void read_registers(uint8_t *out, int count)
{
    static const uint8_t reg[] = { 0x00, 0x02, 0x04, 0x07, 0x08, 0x09 };
    wait_update_done();
    for (int i = 0; i < count; i++)
        out[i] = cmos_read(reg[i]);
}

/* Second, minute, hour, and with a count of 6 also day, month and year of the century. */
static void read_clock(int *out, int count)
{
    uint8_t now[6], again[6];
    /* Read until two reads in a row agree, so we never catch a half-updated time. */
    read_registers(now, count);
    for (int tries = 0; tries < 5; tries++) {
        read_registers(again, count);
        if (memcmp(now, again, (size_t)count) == 0)
            break;
        memcpy(now, again, (size_t)count);
    }

    uint8_t status_b = cmos_read(0x0B);
    int pm = now[2] & 0x80;
    now[2] &= 0x7F;
    for (int i = 0; i < count; i++)
        out[i] = status_b & 0x04 ? now[i] : from_bcd(now[i]);
    if (!(status_b & 0x02)) {                   /* 12-hour mode */
        if (out[2] == 12)
            out[2] = 0;
        if (pm)
            out[2] += 12;
    }
}

void rtc_time(int *hour, int *minute, int *second)
{
    int t[3];
    read_clock(t, 3);
    *hour = t[2];
    *minute = t[1];
    *second = t[0];
}

static int between(int value, int least, int most)
{
    return value < least ? least : value > most ? most : value;
}

void rtc_now(struct rtc_date_time *out)
{
    static const uint8_t days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int t[6];
    read_clock(t, 6);
    out->second = between(t[0], 0, 59);
    out->minute = between(t[1], 0, 59);
    out->hour = between(t[2], 0, 23);
    out->year = 2000 + between(t[5], 0, 99);
    out->month = between(t[4], 1, 12);
    int leap = out->month == 2 && out->year % 4 == 0;
    out->day = between(t[3], 1, days[out->month - 1] + leap);
}
