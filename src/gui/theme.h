#ifndef QWERTY_GUI_THEME_H
#define QWERTY_GUI_THEME_H

#include <stdint.h>

/* Colors (0xRRGGBB) and sizes of the desktop. The fields are the tokens of the
 * design guidelines in docs/design/README.md, in snake_case: the token
 * surface-text is the field surface_text. Drawing code reads them from
 * theme_current() instead of using literal values, so that switching the theme
 * or the accent changes the whole desktop without touching the drawing code. */
struct theme {
    /* desktop; the wallpapers have their own colors (gui/wallpaper.h) */
    uint32_t desktop_text;              /* the version label on the wallpaper */

    /* windows */
    uint32_t frame;
    uint32_t title_active;              /* the accent */
    uint32_t title_inactive;
    uint32_t title_text;
    uint32_t danger;                    /* close button: focused window, or under the mouse */
    uint32_t danger_pressed;            /* close button held down */
    uint32_t surface;
    uint32_t surface_text;
    uint32_t surface_accent;            /* light: the accent; dark: 50 % toward white */

    /* accent, for the widgets (#8); set from one base color by theme_set_accent() */
    uint32_t accent;
    uint32_t accent_hover;              /* 8 % toward white */
    uint32_t accent_pressed;            /* 20 % toward black */

    /* widgets (#8); the same in every accent */
    uint32_t accent_text;               /* text on any accent fill */
    uint32_t control;                   /* secondary button, segment, slider track */
    uint32_t control_hover;             /* ... under the mouse */
    uint32_t control_pressed;           /* ... held down */
    uint32_t control_border;            /* border of checkboxes and radio buttons */
    uint32_t field;                     /* inside checkboxes and radio buttons; check mark */
    uint32_t surface_text_muted;        /* secondary text in panels */
    uint32_t text_disabled;             /* text and marks of disabled controls */

    /* taskbar */
    uint32_t taskbar;
    uint32_t taskbar_edge;
    uint32_t taskbar_text;
    uint32_t taskbar_text_dim;
    uint32_t taskbar_accent;            /* the start button's label at rest */
    uint32_t taskbar_button;            /* open window */
    uint32_t taskbar_button_hover;      /* any taskbar button under the mouse, start too */
    uint32_t taskbar_button_active;     /* focused window, pressed, menu open; accent_hover */
    uint32_t taskbar_button_closed;     /* minimized window */

    /* mouse cursor */
    uint32_t cursor_outline;
    uint32_t cursor_fill;

    /* The terminal's 16 colors, indexed by the console's attribute nibbles: the low
     * nibble picks the text color, the high nibble the background. */
    uint32_t terminal_text[16];
    uint32_t terminal_bg[16];

    /* window metrics, in pixels */
    int border;
    int title_h;                        /* title bar height, top border included */
    int title_pad;                      /* title inset from the inner edge of the frame */
    int close_size;
    int close_margin;                   /* gap between title-bar buttons, and on their right */
    int content_pad;                    /* text inset in content panels */
    int line_h;                         /* line height in content panels */

    /* taskbar and desktop metrics, in pixels */
    int taskbar_h;
    int start_button_x;                 /* left edge of the start button */
    int start_button_w;
    int start_button_pad;               /* keycap inset, and the gap after the keycap */
    int taskbar_button_x;               /* left edge of the first window button */
    int taskbar_button_w;               /* window button width while they all fit */
    int taskbar_button_min_w;           /* the narrowest a window button gets */
    int taskbar_button_gap;
    int taskbar_button_inset;           /* space above and below each button */
    int taskbar_button_pad;             /* label inset */
    int start_menu_w;
    int start_menu_row_h;
    int clock_w;
    int clock_pad;                      /* text inset */
    int desktop_label_margin;           /* version label inset from the right edge */
    int desktop_label_bottom;           /* version label top, measured up from the taskbar */
};

enum theme_mode { THEME_LIGHT, THEME_DARK };

/* An accent color that UI Settings offers. */
struct theme_accent {
    const char *name;                   /* lower case, as the shell's accent command takes it */
    uint32_t color;                     /* the accent token; the other accent tokens follow it */
};

#define THEME_NUM_ACCENTS 6

/* The THEME_NUM_ACCENTS accent options of the design guidelines. The first one,
 * blue, is the default. */
extern const struct theme_accent theme_accents[];

/* The active theme: the light or dark theme with the accent applied. Never NULL;
 * the desktop starts with the light theme and the blue accent. */
const struct theme *theme_current(void);

enum theme_mode theme_get_mode(void);
const struct theme_accent *theme_get_accent(void);

/* Switch to the light or dark theme, or to another accent. Each call runs the
 * listeners afterwards. */
void theme_set_mode(enum theme_mode mode);
void theme_set_accent(const struct theme_accent *accent);

/* Functions called after every switch, up to LISTENERS_MAX (lib/listeners.h): the GUI
 * repaints the whole desktop from its own, and UI Settings updates its widgets from its
 * own while its window is open. Adding returns -1 if the list is full or being called, as
 * listeners_add does; the caller panics then. */
int theme_add_listener(void (*fn)(void)) __attribute__((warn_unused_result));
void theme_remove_listener(void (*fn)(void));

/* Does a desktop show the theme? The GUI adds the first listener and windows add the
 * others, so this is 0 in text mode, where a switch changes nothing on screen. */
int theme_is_shown(void);

#endif
