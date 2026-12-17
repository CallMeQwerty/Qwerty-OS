#ifndef QWERTY_DRIVERS_RTC_H
#define QWERTY_DRIVERS_RTC_H

/* Wall-clock time from the CMOS real-time clock. */
void rtc_time(int *hour, int *minute, int *second);

#endif
