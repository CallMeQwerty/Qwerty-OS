#include "gui/theme.h"
#include "lib/listeners.h"

#include <stddef.h>
#include <stdint.h>

#define WHITE 0xFFFFFF
#define BLACK 0x000000

/* The default accent. Its accent-hover keeps the value the desktop had before the
 * accent could change; the 8 % rule would give #3E6CAF. */
#define BLUE       0x2D5FA8
#define BLUE_HOVER 0x3C6EB4

/* clang-format off */

/* The accent options of the design guidelines. Red is left out: it means danger. */
const struct theme_accent theme_accents[] = {
    { "blue",   BLUE     },
    { "teal",   0x16756F },
    { "green",  0x26703E },
    { "purple", 0x6A4AA8 },
    { "orange", 0xB04E12 },
    { "pink",   0xA8336E },
};
_Static_assert(sizeof(theme_accents) / sizeof(theme_accents[0]) == THEME_NUM_ACCENTS,
               "THEME_NUM_ACCENTS must match the accent table");

/* Sizes and the terminal palettes are the same in both themes, so they are written
 * once. GCC does not warn about a field left out of a designated initializer, so a
 * second copy could silently leave a size at 0.
 *
 * The terminal uses the VGA palette, so it looks like the text console at boot. Six
 * VGA colors are under 4.5:1 as text on the black default background: blue, red,
 * magenta, brown, dark grey and light blue. Text uses tuned values for them. The
 * backgrounds keep the classic values, because the tuned ones would make common
 * pairs worse (light grey on blue would drop from 5.72:1 to 1.98:1). Tuned text on a
 * light background loses some pairs too; docs/design lists the trade-off. */
#define THEME_SHARED                                                                    \
    .terminal_text = {                                                                  \
        0x000000, 0x5F5FFF, 0x00AA00, 0x00AAAA, 0xEC0000, 0xD000D0, 0xB85C00, 0xAAAAAA, \
        0x767676, 0x8888FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF, \
    },                                                                                  \
    .terminal_bg = {                                                                    \
        0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA, \
        0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF, \
    },                                                                                  \
                                                                                        \
    .border                = 2,                                                         \
    .title_h               = 24,                                                        \
    .title_pad             = 8,                                                         \
    .close_size            = 16,                                                        \
    .close_margin          = 4,                                                         \
    .content_pad           = 10,                                                        \
    .line_h                = 18,                                                        \
                                                                                        \
    .taskbar_h             = 32,                                                        \
    .start_button_x        = 4,                                                         \
    .start_button_w        = 112,                                                       \
    .start_button_pad      = 8,                                                         \
    .taskbar_button_x      = 124,                                                       \
    .taskbar_button_w      = 120,                                                       \
    .taskbar_button_min_w  = 64,                                                        \
    .taskbar_button_gap    = 8,                                                         \
    .taskbar_button_inset  = 4,                                                         \
    .taskbar_button_pad    = 12,                                                        \
    .start_menu_w          = 160,                                                       \
    .start_menu_row_h      = 24,                                                        \
    .clock_w               = 84,                                                        \
    .clock_pad             = 6,                                                         \
    .desktop_label_margin  = 12,                                                        \
    .desktop_label_bottom  = 26,

/* The two themes, as the light and dark columns of the design guidelines. The
 * accent tokens (accent, accent_hover, accent_pressed, title_active,
 * surface_accent and taskbar_button_active) are not listed: build() sets them
 * from the accent. */

/* The light theme: the desktop's original look, with the contrast fixes of #58. */
static const struct theme theme_light = {
    .desktop_text          = 0xFFFFFF,

    .frame                 = 0x181820,
    .title_inactive        = 0x696973,
    .title_text            = 0xFFFFFF,
    .danger                = 0xC43C2E,
    .danger_pressed        = 0x9D3025,
    .surface               = 0xEEEEF2,
    .surface_text          = 0x1E1E24,

    .taskbar               = 0x1C1C26,
    .taskbar_edge          = 0x505060,
    .taskbar_text          = 0xFFFFFF,
    .taskbar_text_dim      = 0x9696A0,
    .taskbar_accent        = 0x7FB2FF,
    .taskbar_button        = 0x40404C,
    .taskbar_button_hover  = 0x4E4E5C,
    .taskbar_button_closed = 0x282832,

    .cursor_outline        = 0x000000,
    .cursor_fill           = 0xFFFFFF,

    /* widgets (#8) */
    .accent_text           = 0xFFFFFF,
    .control               = 0xDCDCE4,
    .control_hover         = 0xCFCFD9,
    .control_pressed       = 0xC2C2CE,
    .control_border        = 0x767680,
    .field                 = 0xFFFFFF,
    .surface_text_muted    = 0x5A5A66,
    .text_disabled         = 0x8C8C96,

    THEME_SHARED
};

/* The dark theme. Its light grey frame outlines the windows against the dark
 * wallpaper, which the dark surface alone does not. */
static const struct theme theme_dark = {
    .desktop_text          = 0xC8D6E8,

    .frame                 = 0x8C8C96,
    .title_inactive        = 0x3C3C48,
    .title_text            = 0xFFFFFF,
    .danger                = 0xC43C2E,
    .danger_pressed        = 0x9D3025,
    .surface               = 0x23232C,
    .surface_text          = 0xE6E6EC,

    .taskbar               = 0x121218,
    .taskbar_edge          = 0x34343F,
    .taskbar_text          = 0xFFFFFF,
    .taskbar_text_dim      = 0x8C8C96,
    .taskbar_accent        = 0x7FB2FF,
    .taskbar_button        = 0x2E2E38,
    .taskbar_button_hover  = 0x3A3A46,
    .taskbar_button_closed = 0x1C1C24,

    .cursor_outline        = 0x000000,
    .cursor_fill           = 0xFFFFFF,

    /* widgets (#8) */
    .accent_text           = 0xFFFFFF,
    .control               = 0x34343F,
    .control_hover         = 0x3E3E4A,
    .control_pressed       = 0x484856,
    .control_border        = 0x8C8C96,
    .field                 = 0x1A1A22,
    .surface_text_muted    = 0xA0A0AC,
    .text_disabled         = 0x6E6E7A,

    THEME_SHARED
};

/* clang-format on */

static enum theme_mode mode = THEME_LIGHT;
static const struct theme_accent *accent = &theme_accents[0];
static struct listeners listeners;

/* The base theme of the mode with the accent tokens filled in. Rebuilt on first
 * use and after every switch. */
static struct theme active;
static int active_stale = 1;

/* Moves each channel of c pct percent of the way toward target. The result is
 * rounded to the nearest value, ties to even, which reproduces the accent table
 * of the design guidelines. */
static uint32_t toward(uint32_t c, uint32_t target, int pct)
{
    uint32_t mixed = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int from = (int)((c >> shift) & 0xFF);
        int to = (int)((target >> shift) & 0xFF);
        int hundredths = from * (100 - pct) + to * pct;
        int v = hundredths / 100, rest = hundredths % 100;
        if (rest > 50 || (rest == 50 && (v & 1)))
            v++;
        mixed |= (uint32_t)v << shift;
    }
    return mixed;
}

static void build(void)
{
    uint32_t a = accent->color;

    active = mode == THEME_DARK ? theme_dark : theme_light;
    active.accent = a;
    active.accent_hover = a == BLUE ? BLUE_HOVER : toward(a, WHITE, 8);
    active.accent_pressed = toward(a, BLACK, 20);
    active.title_active = active.accent;
    active.taskbar_button_active = active.accent_hover;
    /* The plain accent is too dark for text on the dark surface. */
    active.surface_accent = mode == THEME_DARK ? toward(a, WHITE, 50) : a;
}

const struct theme *theme_current(void)
{
    if (active_stale) {
        build();
        active_stale = 0;
    }
    return &active;
}

enum theme_mode theme_get_mode(void)
{
    return mode;
}

const struct theme_accent *theme_get_accent(void)
{
    return accent;
}

static void changed(void)
{
    active_stale = 1;
    listeners_call(&listeners);
}

void theme_set_mode(enum theme_mode m)
{
    mode = m;
    changed();
}

void theme_set_accent(const struct theme_accent *a)
{
    accent = a;
    changed();
}

int theme_add_listener(void (*fn)(void))
{
    return listeners_add(&listeners, fn);
}

void theme_remove_listener(void (*fn)(void))
{
    listeners_remove(&listeners, fn);
}

int theme_is_shown(void)
{
    return listeners.count > 0;
}
