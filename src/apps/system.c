#include "apps/system.h"
#include "drivers/rtc.h"
#include "drivers/timer.h"
#include "gui/app.h"
#include "gui/clock.h"
#include "gui/display.h"
#include "gui/gfx.h"
#include "gui/icons.h"
#include "gui/theme.h"
#include "gui/widget.h"
#include "gui/wm.h"
#include "kernel/bootinfo.h"
#include "kernel/memory.h"
#include "kernel/panic.h"
#include "kernel/pmm.h"
#include "lib/kstring.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* The window's lines, top to bottom, one label each. */
enum { SYS_TOTAL, SYS_USED, SYS_FREE, SYS_SCREEN, SYS_UPTIME, SYS_CLOCK, SYS_BOOTED, SYS_LINES };

#define LINE_MAX 48

static struct window *sys_window;

static struct widget_panel panel;
static struct widget labels[SYS_LINES];
/* What the labels show. They are written once a second, so every repaint in between shows
 * the same numbers. */
static char texts[SYS_LINES][LINE_MAX];

static uint32_t frames_tenths(uint32_t frames)
{
    return memory_mib_tenths(frames * (PMM_FRAME_SIZE / 1024));
}

/* Writes "<label><tenths as MiB with one decimal> MiB<note>" into buf. */
static void format_mib(char *buf, size_t size, const char *label, uint32_t tenths, const char *note)
{
    ksnprintf(buf, size, "%s%u.%u MiB%s", label, tenths / 10, tenths % 10, note);
}

/* Formats every line and repaints the labels whose text changed: the uptime and the clock
 * every second, the used and free memory when a frame was allocated or freed. */
static void update_lines(void)
{
    char lines[SYS_LINES][LINE_MAX];
    /* Rounded down like 'free', and free is what is left, so used and free add up to
     * the total here too. */
    uint32_t total = frames_tenths(pmm_total_frames());
    uint32_t used = frames_tenths(pmm_used_frames());
    uint32_t secs = timer_ticks() / TIMER_HZ;
    const char *loader = bootinfo_loader_name();
    int h, m, s;
    char now[CLOCK_TEXT_MAX];
    rtc_time(&h, &m, &s);
    clock_format_time(now, sizeof(now), h, m, s);

    format_mib(lines[SYS_TOTAL], LINE_MAX, "Memory:  ", total, " usable");
    format_mib(lines[SYS_USED], LINE_MAX, "Used:    ", used, "");
    format_mib(lines[SYS_FREE], LINE_MAX, "Free:    ", total - used, "");
    ksnprintf(lines[SYS_SCREEN], LINE_MAX, "Screen:  %dx%d, 32-bit", gfx_width(), gfx_height());
    ksnprintf(lines[SYS_UPTIME], LINE_MAX, "Uptime:  %u:%02u:%02u", secs / 3600, (secs / 60) % 60,
              secs % 60);
    ksnprintf(lines[SYS_CLOCK], LINE_MAX, "Clock:   %s", now);
    ksnprintf(lines[SYS_BOOTED], LINE_MAX, "Booted:  %s", loader ? loader : "unknown");

    for (int i = 0; i < SYS_LINES; i++) {
        if (strcmp(lines[i], texts[i]) != 0) {
            memcpy(texts[i], lines[i], LINE_MAX);
            widget_set_text(&labels[i], texts[i]);
        }
    }
}

/* It goes on while the window is hidden, which then shows the latest lines when shown
 * again; only the repaint is left out. */
static void system_every_second(struct window *w)
{
    (void)w;
    update_lines();
}

/* The clock format or the resolution changed: show it at once. */
static void setting_changed(void)
{
    update_lines();
}

static void system_destroy(struct window *w)
{
    (void)w;
    sys_window = NULL;
    clock_remove_listener(setting_changed);
    display_remove_listener(setting_changed);
    widget_panel_init(&panel, NULL);            /* forget the window and the widgets */
}

static const struct window_class system_class = {
    .draw = widget_window_draw,
    .mouse = widget_window_mouse,
    .key = widget_window_key,
    .every_second = system_every_second,
    .destroy = system_destroy,
};

struct window *system_open(void)
{
    if (sys_window)
        return sys_window;
    /* The free space of the first screen: beside the Terminal, right below Welcome. */
    sys_window = wm_create(&system_class, "System", 680, 212, 300, 148, &panel);
    if (!sys_window)
        return NULL;
    /* The labels have a fixed layout: the window can grow, but not shrink below it. */
    sys_window->min_w = sys_window->content_w;
    sys_window->min_h = sys_window->content_h;

    const struct theme *t = theme_current();
    widget_panel_init(&panel, sys_window);
    for (int i = 0; i < SYS_LINES; i++) {
        texts[i][0] = '\0';
        /* As wide as the panel inside its padding, so a longer number repaints. */
        widget_label(&panel, &labels[i], t->content_pad, t->content_pad + i * t->line_h,
                     sys_window->content_w - 2 * t->content_pad, texts[i]);
    }
    update_lines();
    if (clock_add_listener(setting_changed) || display_add_listener(setting_changed))
        panic("System: a list of setting listeners is full");
    return sys_window;
}

const struct app system_app = { .name = "System", .icon = icon_system, .open = system_open };
