#include "gui/theme.h"

/* The light theme: the look the desktop had before themes existed. The design
 * guidelines list these values with their contrast ratios. */
/* clang-format off */
static const struct theme theme_light = {
    .wallpaper_top         = 0x102850,
    .wallpaper_bottom      = 0x3C6EA0,
    .desktop_text          = 0xAAC8EB,

    .frame                 = 0x181820,
    .title_active          = 0x2D5FA8,
    .title_inactive        = 0x696973,
    .title_text            = 0xFFFFFF,
    .danger                = 0xC43C2E,
    .close_inactive        = 0x8C8C96,
    .surface               = 0xEEEEF2,
    .surface_text          = 0x1E1E24,
    .surface_accent        = 0x2D5FA8,

    .taskbar               = 0x1C1C26,
    .taskbar_edge          = 0x505060,
    .taskbar_text          = 0xFFFFFF,
    .taskbar_text_dim      = 0x9696A0,
    .taskbar_accent        = 0x7FB2FF,
    .taskbar_button        = 0x40404C,
    .taskbar_button_active = 0x3C6EB4,
    .taskbar_button_closed = 0x282832,

    .cursor_outline        = 0x000000,
    .cursor_fill           = 0xFFFFFF,

    /* The VGA palette, so the Terminal window looks like the text console at boot. */
    .terminal = {
        0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
        0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
    },

    .border                = 2,
    .title_h               = 24,
    .title_pad             = 8,
    .close_size            = 16,
    .close_margin          = 4,
    .content_pad           = 10,
    .line_h                = 18,

    .taskbar_h             = 32,
    .taskbar_label_x       = 14,
    .taskbar_button_x      = 110,
    .taskbar_button_w      = 120,
    .taskbar_button_gap    = 10,
    .taskbar_button_inset  = 4,
    .taskbar_button_pad    = 10,
    .clock_w               = 84,
    .clock_pad             = 6,
    .desktop_label_margin  = 12,
    .desktop_label_bottom  = 26,
};
/* clang-format on */

const struct theme *theme_current(void)
{
    /* Only one theme exists so far; #7 adds a dark one and switching between them. */
    return &theme_light;
}
