#ifndef QWERTY_DRIVERS_RTC_H
#define QWERTY_DRIVERS_RTC_H

/* Wall-clock time from the CMOS real-time clock. */
void rtc_time(int *hour, int *minute, int *second);

struct rtc_date_time {
    int year;                                   /* 2000 to 2099 */
    int month, day;                             /* from 1 */
    int hour, minute, second;
};

/* The date and time, always one that exists, whatever the clock says. */
void rtc_now(struct rtc_date_time *out);

#endif
