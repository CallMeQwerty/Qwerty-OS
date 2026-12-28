#include "gui/display.h"
#include "drivers/bga.h"
#include "drivers/timer.h"
#include "gui/gfx.h"
#include "lib/listeners.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* Widths are multiples of 8: the adapter rounds others down, so there is no 1366x768. */
static const struct display_mode common[DISPLAY_MODES_MAX] = {
    { 800, 600 },  { 1024, 768 }, { 1152, 864 }, { 1280, 720 },  { 1280, 800 },  { 1280, 1024 },
    { 1360, 768 }, { 1440, 900 }, { 1600, 900 }, { 1680, 1050 }, { 1920, 1080 },
};

#define TRIAL_TICKS (DISPLAY_TRIAL_SECONDS * (uint32_t)TIMER_HZ)

static struct display_mode modes[DISPLAY_MODES_MAX];    /* the ones that the adapter offers */
static int num_modes;

static struct display_mode chosen = { DISPLAY_DEFAULT_W, DISPLAY_DEFAULT_H };
static int waiting;                             /* chosen waits for display_update */
static struct display_mode kept;
static int on_trial;                            /* the mode on the screen, since trial_start */
static uint32_t trial_start;
static char error[DISPLAY_ERROR_LEN + 1];       /* empty if the last switch worked */
static struct listeners listeners;

static int same(struct display_mode a, struct display_mode b)
{
    return a.w == b.w && a.h == b.h;
}

static int find(struct display_mode m)
{
    for (int i = 0; i < num_modes; i++)
        if (same(modes[i], m))
            return i;
    return -1;
}

static struct display_mode on_screen(void)
{
    return (struct display_mode){ gfx_width(), gfx_height() };
}

/* Lists the modes that fit into the adapter's limits. One that it does not tell is no limit:
 * the switch checks what the adapter made of the mode. */
static void list_modes(void)
{
    struct bga_limits limits;
    bga_get_limits(&limits);
    num_modes = 0;
    for (int i = 0; i < DISPLAY_MODES_MAX; i++) {
        struct display_mode m = common[i];
        if ((!limits.width || m.w <= limits.width) && (!limits.height || m.h <= limits.height) &&
            (!limits.memory || (uint32_t)m.w * (uint32_t)m.h * 4 <= limits.memory))
            modes[num_modes++] = m;
    }
}

/* Switches to m and keeps the reason if it fails. Returns 1 on success. */
static int switch_to(struct display_mode m)
{
    enum gfx_result result = find(m) < 0 ? GFX_REFUSED : gfx_set_mode(m.w, m.h);
    error[0] = '\0';
    if (result == GFX_NO_MEMORY)
        ksnprintf(error, sizeof(error), "Not enough memory for %dx%d.", m.w, m.h);
    else if (result != GFX_OK)
        ksnprintf(error, sizeof(error), "The display does not support %dx%d.", m.w, m.h);
    return result == GFX_OK;
}

int display_start(void)
{
    static const struct display_mode normal = { DISPLAY_DEFAULT_W, DISPLAY_DEFAULT_H };
    if (!gfx_detect())
        return 0;
    list_modes();
    waiting = on_trial = 0;
    int ok = switch_to(chosen) || switch_to(normal);
    kept = on_screen();
    return ok;
}

int display_mode_count(void)
{
    return num_modes;
}

struct display_mode display_mode_at(int i)
{
    return modes[i];
}

int display_current(void)
{
    return find(on_screen());
}

struct display_mode display_kept(void)
{
    return kept;
}

void display_choose(struct display_mode mode)
{
    chosen = mode;
    waiting = 1;
}

void display_update(void)
{
    if (!waiting && on_trial && timer_ticks() - trial_start >= TRIAL_TICKS)
        display_go_back();
    if (!waiting)
        return;
    waiting = 0;
    error[0] = '\0';
    int back = same(chosen, kept);
    /* It can be there already: chosen, and back again before the switch. */
    if (same(chosen, on_screen()) || switch_to(chosen)) {
        on_trial = !back;
        trial_start = timer_ticks();            /* after the switch, which can take a while */
    } else if (back) {
        on_trial = 0;                           /* or it would try again all the time */
    }
    listeners_call(&listeners);
}

int display_seconds_left(void)
{
    uint32_t gone = timer_ticks() - trial_start;
    if (!on_trial)
        return 0;
    return gone < TRIAL_TICKS ? (int)((TRIAL_TICKS - gone + TIMER_HZ - 1) / TIMER_HZ) : 1;
}

void display_keep(void)
{
    if (!on_trial || waiting)
        return;
    kept = on_screen();
    on_trial = 0;
}

void display_go_back(void)
{
    if (on_trial || waiting)
        display_choose(kept);
}

const char *display_error(void)
{
    return error[0] ? error : NULL;
}

void display_clear_error(void)
{
    error[0] = '\0';
}

int display_add_listener(void (*fn)(void))
{
    return listeners_add(&listeners, fn);
}

void display_remove_listener(void (*fn)(void))
{
    listeners_remove(&listeners, fn);
}
