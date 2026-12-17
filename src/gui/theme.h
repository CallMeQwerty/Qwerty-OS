#ifndef QWERTY_GUI_THEME_H
#define QWERTY_GUI_THEME_H

#include <stdint.h>

/* Colors (0xRRGGBB) and sizes of the desktop. The fields are the tokens of the
 * design guidelines in docs/design/README.md, in snake_case: the token
 * surface-text is the field surface_text. Drawing code reads them from
 * theme_current() instead of using literal values, so that a second theme can
 * replace the first one without touching the drawing code (#7). */
struct theme {
    /* desktop */
    uint32_t wallpaper_top;
    uint32_t wallpaper_bottom;          /* reached at the top edge of the taskbar */
    uint32_t desktop_text;

    /* windows */
    uint32_t frame;
    uint32_t title_active;
    uint32_t title_inactive;
    uint32_t title_text;
    uint32_t danger;                    /* close button of the focused window */
    uint32_t close_inactive;
    uint32_t surface;
    uint32_t surface_text;
    uint32_t surface_accent;

    /* taskbar */
    uint32_t taskbar;
    uint32_t taskbar_edge;
    uint32_t taskbar_text;
    uint32_t taskbar_text_dim;
    uint32_t taskbar_accent;
    uint32_t taskbar_button;            /* open window */
    uint32_t taskbar_button_active;     /* focused window */
    uint32_t taskbar_button_closed;

    /* mouse cursor */
    uint32_t cursor_outline;
    uint32_t cursor_fill;

    /* The 16 VGA text colors, indexed by the console's attribute nibbles. */
    uint32_t terminal[16];

    /* window metrics, in pixels */
    int border;
    int title_h;                        /* title bar height, top border included */
    int title_pad;                      /* title inset from the inner edge of the frame */
    int close_size;
    int close_margin;                   /* gap between close button and right border */
    int content_pad;                    /* text inset in content panels */
    int line_h;                         /* line height in content panels */

    /* taskbar and desktop metrics, in pixels */
    int taskbar_h;
    int taskbar_label_x;
    int taskbar_button_x;               /* left edge of the first window button */
    int taskbar_button_w;
    int taskbar_button_gap;
    int taskbar_button_inset;           /* space above and below each button */
    int taskbar_button_pad;             /* label inset */
    int clock_w;
    int clock_pad;                      /* text inset */
    int desktop_label_margin;           /* version label inset from the right edge */
    int desktop_label_bottom;           /* version label top, measured up from the taskbar */
};

/* The active theme. Never NULL. */
const struct theme *theme_current(void);

#endif
