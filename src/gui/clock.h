#ifndef QWERTY_GUI_CLOCK_H
#define QWERTY_GUI_CLOCK_H

#include <stddef.h>

/* The clock format: how the taskbar and the System window show the time of day. UI Settings
 * and the shell's clock command choose it. The desktop starts with the 24-hour clock. */

enum clock_format {
    CLOCK_24H,                                  /* "14:05:09" */
    CLOCK_12H,                                  /* " 2:05:09 PM" */
};

/* How many characters the time has in each format. The 12-hour hour is padded with a space,
 * so the time keeps its width all day. */
#define CLOCK_LEN_24H 8
#define CLOCK_LEN_12H 11
/* Room for the time in any format, with the NUL. */
#define CLOCK_TEXT_MAX (CLOCK_LEN_12H + 1)

enum clock_format clock_get_format(void);
/* Switches to another format and runs the listeners. */
void clock_set_format(enum clock_format format);
/* How many characters clock_format_time writes in the current format. */
int clock_text_len(void);

/* Writes the time hour:minute:second, with the hour from 0 to 23 as rtc_time gives it, into
 * buf in the current format: 0:00 is 12 AM, 12:00 is 12 PM. */
void clock_format_time(char *buf, size_t size, int hour, int minute, int second);

/* Functions called after every switch, up to LISTENERS_MAX (lib/listeners.h): the GUI
 * repaints the taskbar, whose clock changes width, and the System window and UI Settings
 * update their widgets while they are open. Adding returns -1 if the list is full or being
 * called, as listeners_add does; the caller panics then. */
int clock_add_listener(void (*fn)(void)) __attribute__((warn_unused_result));
void clock_remove_listener(void (*fn)(void));

#endif
