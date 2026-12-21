#include "gui/clock.h"
#include "lib/listeners.h"
#include "lib/printf.h"

#include <stddef.h>

static enum clock_format format = CLOCK_24H;
static struct listeners listeners;

enum clock_format clock_get_format(void)
{
    return format;
}

void clock_set_format(enum clock_format f)
{
    format = f;
    listeners_call(&listeners);
}

int clock_text_len(void)
{
    return format == CLOCK_12H ? CLOCK_LEN_12H : CLOCK_LEN_24H;
}

void clock_format_time(char *buf, size_t size, int hour, int minute, int second)
{
    if (format == CLOCK_24H) {
        ksnprintf(buf, size, "%02d:%02d:%02d", hour, minute, second);
        return;
    }
    int h12 = hour % 12 == 0 ? 12 : hour % 12;
    ksnprintf(buf, size, "%2d:%02d:%02d %s", h12, minute, second, hour < 12 ? "AM" : "PM");
}

int clock_add_listener(void (*fn)(void))
{
    return listeners_add(&listeners, fn);
}

void clock_remove_listener(void (*fn)(void))
{
    listeners_remove(&listeners, fn);
}
