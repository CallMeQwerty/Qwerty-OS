#include "apps/system.h"
#include "drivers/rtc.h"
#include "drivers/timer.h"
#include "gui/gfx.h"
#include "gui/theme.h"
#include "gui/wm.h"
#include "kernel/memory.h"
#include "kernel/multiboot.h"
#include "kernel/pmm.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* The window's lines, top to bottom. */
enum { SYS_TOTAL, SYS_USED, SYS_FREE, SYS_SCREEN, SYS_UPTIME, SYS_CLOCK, SYS_BOOTED, SYS_LINES };

static struct window *sys_window;
static const char *boot_loader = "unknown";
/* The used frames that the window shows. They are sampled once a second, so every
 * repaint in between shows the same numbers. */
static uint32_t shown_used_frames;

/* Lines first to last (SYS_*), in content coordinates. */
static struct rect lines_rect(const struct window *w, int first, int last)
{
    const struct theme *t = theme_current();
    return rect_make(0, t->content_pad + first * t->line_h, w->content_w,
                     (last - first + 1) * t->line_h);
}

static uint32_t frames_tenths(uint32_t frames)
{
    return memory_mib_tenths(frames * (PMM_FRAME_SIZE / 1024));
}

/* Writes "<label><tenths as MiB with one decimal> MiB<note>" into buf. */
static void format_mib(char *buf, size_t size, const char *label, uint32_t tenths,
                       const char *note)
{
    ksnprintf(buf, size, "%s%u.%u MiB%s", label, tenths / 10, tenths % 10, note);
}

static void system_draw(struct window *w, struct rect damage)
{
    (void)w;
    (void)damage;
    const struct theme *t = theme_current();
    char lines[SYS_LINES][48];
    /* Rounded down like 'free', and free is what is left, so used and free add up to
     * the total here too. */
    uint32_t total = frames_tenths(pmm_total_frames());
    uint32_t used = frames_tenths(shown_used_frames);
    uint32_t secs = timer_ticks() / TIMER_HZ;
    int h, m, s;
    rtc_time(&h, &m, &s);

    format_mib(lines[SYS_TOTAL], sizeof(lines[0]), "Memory:  ", total, " usable");
    format_mib(lines[SYS_USED], sizeof(lines[0]), "Used:    ", used, "");
    format_mib(lines[SYS_FREE], sizeof(lines[0]), "Free:    ", total - used, "");
    ksnprintf(lines[SYS_SCREEN], sizeof(lines[0]), "Screen:  %dx%d, 32-bit", gfx_width(),
              gfx_height());
    ksnprintf(lines[SYS_UPTIME], sizeof(lines[0]), "Uptime:  %u:%02u:%02u", secs / 3600,
              (secs / 60) % 60, secs % 60);
    ksnprintf(lines[SYS_CLOCK], sizeof(lines[0]), "Clock:   %02d:%02d:%02d", h, m, s);
    ksnprintf(lines[SYS_BOOTED], sizeof(lines[0]), "Booted:  %s", boot_loader);

    for (int i = 0; i < SYS_LINES; i++)
        gfx_text(t->content_pad, t->content_pad + i * t->line_h, lines[i], t->surface_text, 0,
                 0);
}

/* Repaints the uptime and the clock, and the memory lines if a frame was allocated or
 * freed since the last second. */
static void system_every_second(struct window *w)
{
    uint32_t used = pmm_used_frames();
    wm_invalidate_content(w, lines_rect(w, SYS_UPTIME, SYS_CLOCK));
    if (used != shown_used_frames)
        wm_invalidate_content(w, lines_rect(w, SYS_USED, SYS_FREE));
    shown_used_frames = used;                   /* a hidden window shows it when shown again */
}

static void system_destroy(struct window *w)
{
    (void)w;
    sys_window = NULL;
}

static const struct window_class system_class = {
    .draw = system_draw,
    .every_second = system_every_second,
    .destroy = system_destroy,
};

void system_set_boot_info(const struct multiboot_info *mbi)
{
    if (mbi->flags & MB_INFO_LOADER_NAME)
        boot_loader = (const char *)(uintptr_t)mbi->boot_loader_name;
}

struct window *system_open(void)
{
    if (!sys_window) {
        shown_used_frames = pmm_used_frames();
        sys_window = wm_create(&system_class, "System", 700, 40, 300, 148, NULL);
    }
    return sys_window;
}
