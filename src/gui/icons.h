#ifndef QWERTY_GUI_ICONS_H
#define QWERTY_GUI_ICONS_H

#include <stdint.h>

/* The desktop's icons, as docs/design/README.md describes them: 1-bit bitmaps on the pixel
 * grid, which gfx_bitmap draws in one theme color. An app's icon, and one in a list, is
 * ICON_SIZE x ICON_SIZE, two bytes a row, the leftmost pixel in the top bit of the first
 * byte. */

#define ICON_SIZE 16

extern const uint8_t icon_terminal[];          /* a window with a prompt */
extern const uint8_t icon_system[];            /* a chip */
extern const uint8_t icon_welcome[];           /* a speech bubble with an i */
extern const uint8_t icon_widgets[];           /* three sliders */
extern const uint8_t icon_settings[];          /* a gear */
extern const uint8_t icon_folder[];            /* a folder: the Files app, and one in a list */
extern const uint8_t icon_file[];              /* a page with a folded corner */
extern const uint8_t icon_editor[];            /* a page and a pencil */

/* Draws the keycap, the start button's ICON_SIZE x ICON_SIZE logo, with its top left corner
 * at (x, y): a title_active square, an accent_hover top face and an accent_text Q. */
void icon_draw_keycap(int x, int y);

#endif
