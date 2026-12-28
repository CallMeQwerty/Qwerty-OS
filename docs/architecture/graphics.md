# Graphics and theme

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

## Graphics

`gui/gfx.c` draws; `drivers/bga.c` sets the video mode.

1. **Mode set.** `gfx_set_mode(w, h)` maps the framebuffer from `bga_framebuffer`, allocates
   the new back buffer, then calls `bga_set_mode(w, h, 32)` and takes the pitch (bytes per
   row) from the adapter's virtual width times 4. The old back buffer is freed last. If the
   memory does not suffice (`GFX_NO_MEMORY`), the adapter has not been touched; if the adapter
   refuses (`GFX_REFUSED`), the old mode is set again and its picture presented, or the card
   stays in text mode at boot. Pixels are `0x00RRGGBB`.
2. **Back buffer.** All drawing goes to `backbuf`, width x height 32-bit pixels from the
   kernel heap, sized to the mode: 3 MiB at 1024x768. `GFX_MAX_PIXELS` (4096 x 4096) only
   keeps the size sane. `gfx_fill` fills rows with `rep stosl`. `gfx_char` and `gfx_text` draw
   8x16 glyphs from the font copied out of VGA memory at boot, either transparent or with a
   background color.
3. **Clipping and origin.** Every drawing call is clipped to the current clip rectangle,
   which `gfx_set_clip` keeps inside the screen. Drawing calls and the clip are relative to
   an origin, the screen's top left corner unless `gfx_set_origin` moves it;
   `gfx_get_origin` reads it, so code that moves it can put it back. `gfx_narrow_clip(rect)`
   narrows the clip to its overlap with a rectangle and returns the old clip to restore, so
   nested drawing never paints outside the area it was given. The window manager sets the
   clip to the damaged area while it repaints. While a window draws its content, it narrows
   the clip to the content area and moves the origin to the content area's corner, so the
   window draws in its own coordinates. `gfx_present` and the cursor always take screen
   coordinates.
4. **Present.** `gfx_present(rect)` copies the rows of a rectangle from the back buffer to
   the framebuffer with `rep movsl`.
5. **Cursor.** The 12x19 arrow is drawn straight onto the framebuffer and never into the back
   buffer. To move it, `gfx_cursor_move` presents the old cursor rectangle from the back
   buffer, which erases it, and draws the arrow at the new position. `gfx_present` redraws
   the cursor whenever it overwrites it. Moving the mouse therefore never repaints a window.
   The arrow's outline and fill colors come from the theme through `gfx_set_cursor_colors`,
   so `gfx` keeps no colors of its own.

`gfx_bitmap` draws the set pixels of a 1-bit bitmap in one color, for small icons such as the
widgets' check mark: each row is `(w + 7) / 8` bytes, the leftmost pixel in the top bit.

### Resolution

`gui/display.c` has the list of resolutions, the one in use and the one to go back to.

- **Modes.** `display_start` asks the adapter for its limits and lists those of eleven common
  sizes, from 800x600 to 1920x1080, that fit into them and into the video memory. A limit that
  the adapter does not tell is none: the switch checks what the adapter made of the mode. The
  widths are multiples of 8, because the adapter rounds others down, so there is no 1366x768.
- **Choosing.** `display_choose(mode)` only notes the mode. Before `display_start` it is the
  one that the desktop starts in, or 1024x768 if the adapter does not offer it or the switch
  fails: this is how the [saved](apps.md#saved-settings) one gets in. Later the event loop calls `display_update`
  between two events, which switches, so a mouse or key callback can choose a mode without the
  windows moving while one of them handles its input.
- **After a switch** the listeners run, first the desktop's (`apply_display`): it keeps the
  pointer on the screen and calls `wm_screen_changed`, which
  [places the windows](window-manager.md#window-manager) and repaints everything.
- **Failures.** The screen stays as it was, and the listeners run too. `display_error` says why
  in a sentence for the user: "Not enough memory for 1920x1080." Settings clears it with
  `display_clear_error` when its page opens. `display_current` is always
  the mode on the screen, not the one that was asked for.
- **On trial.** The monitor may not show a new mode, and then nobody can change it back. So each one
  is on trial for `DISPLAY_TRIAL_SECONDS` (15) after the switch, until `display_keep`. When the time
  is over, `display_update` goes back to `display_kept`: the mode that the desktop started in, or
  the last one that was kept, which is also the one to save. `display_go_back` does the same at
  once. This does not need the Settings window, which only
  [asks the question](apps.md#settings-and-change-listeners) and shows `display_seconds_left`.
  Another mode that is chosen during the trial gets the whole time again, and the way back stays the
  same. The time is only looked at between two events, so a shell command that is still running
  delays the way back until it is over. If another mode fails, the time of the one on the screen
  goes on. If the way back fails, the trial is over and the screen stays as it is, so that it is
  not tried again and again.

A switch needs both back buffers for a moment. If there is no memory for that and the new screen
is not larger, it uses the old buffer, and gives back what is too much once the adapter has
switched: a desktop that started in a large resolution can always leave it. The heap may keep the hole that the old one
leaves mapped, but it does not grow with more switches: `free` shows the same bytes in use every
time the screen has the same resolution.

`gfx.h` also names the glyph size, `GFX_GLYPH_W` by `GFX_GLYPH_H` (8x16), which the window
manager uses for text layout.

## Theme

The desktop's colors and its window and taskbar sizes come from a theme, so that switching
the theme or the accent changes the whole desktop without touching the drawing code.

- **`struct theme`** (`gui/theme.h`) holds the color tokens of the
  [design guidelines](../design/README.md), with the token names in snake case (the token
  `surface-text` is the field `surface_text`): the desktop label (the wallpapers have
  their own colors, see [Wallpaper](#wallpaper)), frames, active and inactive title bars,
  the focused window's close button, the panel surface and its text, the accent and its
  hover and pressed shades, the widgets' colors (`accent_text`, `control` and its hover
  and pressed shades, `control_border`, `field`, `surface_text_muted`, `text_disabled`),
  the taskbar and its buttons, the cursor, and the terminal's 16 text and 16 background
  colors. It also holds
  the metrics: border, title bar height, paddings, close button size, line height, and the
  taskbar's sizes. Colors are `0xRRGGBB`, sizes are pixels.
- **Light and dark.** `gui/theme.c` holds both themes as `static const` structs, written
  from the light and dark columns of the guidelines; the light theme is the desktop's
  original look with the contrast fixes of #58. The sizes and the terminal palettes are the
  same in both and written once (`THEME_SHARED`), because GCC does not warn about a field
  left out of a designated initializer. The terminal's text colors are the VGA palette with
  six colors tuned to reach 4.5:1 on black; its backgrounds keep the classic values.
- **Accent.** The accent is one base color from `theme_accents`, the six options of the
  guidelines (blue, teal, green, purple, orange, pink). The other accent tokens are derived
  from it by the guidelines' rules: `title_active` is the accent; `accent_hover` and
  `taskbar_button_active` are 8 % toward white (blue keeps its original `#3C6EB4`);
  `accent_pressed` is 20 % toward black; `surface_accent` is the accent in the light theme
  and 50 % toward white in the dark one.
- **`theme_current()`** returns the active theme: a copy of the light or dark theme with the
  accent tokens filled in, rebuilt on first use and after every switch. The desktop starts
  with the light theme and the blue accent.
- **Switching.** `theme_set_mode()` and `theme_set_accent()` change the theme and call its
  [listeners](apps.md#settings-and-change-listeners). The GUI's listener sets the cursor colors and
  invalidates the whole screen, so the next `wm_compose` repaints everything in the new
  colors. The Settings window and the shell's `theme` and `accent` commands call them. In
  text mode nothing listens (`theme_is_shown()` is 0), and the commands say that the theme
  applies to the desktop only.
- **Drawing and layout code** in `gui/` and `apps/` reads its colors and its window and
  taskbar metrics from `theme_current()`; there are no color literals left in it. The screen
  size and the glyph size are not part of the theme.

## Wallpaper

`gui/wallpaper.c` draws the desktop behind the windows. It holds the table of built-in
wallpapers from the [design guidelines](../design/README.md#wallpapers): three gradients
(horizon, dusk, lagoon), two patterns (blueprint, pegboard) and a solid color (slate),
which is a gradient between equal colors. Horizon, the first, is the default.

- **`struct wallpaper`** (`gui/wallpaper.h`) has a name, a kind, and two colors for each
  theme: `base` and `detail`. A gradient blends from `base` at the top to `detail` at the
  bottom; a pattern fills with `base` and draws its marks in `detail`. A pattern also has
  a tile size and its marks: the rectangles of the tile in the detail color, each inside
  the tile. The theme picks the light or the dark colors; the wallpaper reads
  `theme_get_mode()` each time it draws, so a theme switch needs nothing from it.
- **Drawing.** `wallpaper_draw(w, area, r)` draws the part of wallpaper `w` that lies inside
  both `area` and `r`, anchored to `area`. `desktop_draw(r)` in `gui/desktop.c` passes the
  current wallpaper, `desktop_rect()` and the damaged rect. `wm_compose` calls
  `desktop_draw` for every damaged rect, also for each step of a window drag, so the
  wallpaper uses fills only (`rep stosl`):
  - a gradient fills each row of the rect with that row's blend, `base + (detail - base) *
    y / height` per channel, truncated toward zero as the original gradient did;
  - a pattern fills the rect with `base`, then fills each mark of every tile the rect
    touches, clipped to the rect. The tiles are counted from `area`'s corner, so the strips
    that a dragged window uncovers line up with the rest of the desktop.

  In QEMU without KVM, a full-screen repaint of the desktop takes 2.4 ms with a gradient,
  as before there were wallpapers, and 1.1 to 1.3 times as long with a pattern. A whole
  drag step, with the windows, costs the same on every wallpaper. A version that rendered
  patterns into a buffer once and copied rows from it measured slower, and a table of
  precomputed gradient rows gained nothing measurable, so neither is used. Images (v0.7.0)
  will have to be scaled once into a buffer and copied from it. Because `w` and `area` are
  parameters, the Settings window draws a preview of the wallpaper into a small area.
- **Switching.** `wallpaper_set()` changes the wallpaper and calls its
  [listeners](apps.md#settings-and-change-listeners). The GUI's is the theme's (`apply_theme` in
  `gui/gui.c`), which repaints the whole screen. The Settings window and the shell's
  `wallpaper` command call it. In text mode nothing listens (`wallpaper_is_shown()` is 0),
  and the command says that the wallpaper applies to the desktop only.
