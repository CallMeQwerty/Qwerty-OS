# Apps and settings

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

## App registry and start menu

An app is a `struct app` (`gui/app.h`): a name, a 16x16 icon and an entry point, `open`,
which takes nothing and returns the app's window. Every app defines its own next to its
code, for example `system_app` at the end of `apps/system.c`, and its header declares it.
`gui_run` registers them with `app_register`, in the order the start menu lists them. The
registry keeps up to `APP_MAX` (16) pointers; `app_count` and `app_at` list them, and `app_launch` opens an app and raises its window, which brings a
window that is open already, or minimized or closed, to the front. Since `open` takes no
arguments, an app asks the kernel for anything else it needs: the System window reads the
boot loader's name from `bootinfo_loader_name` (`kernel/bootinfo.h`), which `kernel_main`
saves before anything else runs, instead of being handed the Multiboot information.

The start menu (`gui/startmenu.c`) is a popup above the start button with a row for each
registered app, its icon and its name. Its look and sizes are in the
[design guidelines](../design/README.md#start-menu). The start button opens it with
`startmenu_open`, on the release over the button, and draws itself pressed while
`startmenu_is_open`. The row under the pointer is selected, and Up, Down, Home and End move
the selection; a click on a row, or Enter, calls `app_launch` and then closes the menu, so
that the hover is worked out with the app's window up: a window that comes up under the
pointer is hovered at once. Escape or a press outside closes it.

The Windows key and Ctrl+Esc open and close the menu too. The
[keyboard driver](drivers.md) turns both into one key code, `KEY_START`, and `handle_keys` in
`gui/gui.c` calls `startmenu_toggle` for it instead of passing it to `wm_key`. So the
shortcut works whichever window has the focus, and neither the window nor the menu gets it as
a key. `startmenu_toggle` opens the menu with the first row selected, even if the pointer is
over another one, so that Enter launches it.

A taskbar button stands for a window that is open or minimized; every app, open or not, is
in the start menu. So a closed app has no button, and the start menu opens it again.

## App windows

Each app opens its window with the `open` of its `struct app`, a function called
`<name>_open` (see [App registry and start menu](#app-registry-and-start-menu)). An app keeps at most one window
and returns it if it is open already; `widgets_open` also raises it. `gui_run` opens
Terminal, System and Welcome at boot, and the start menu opens any app. The shell's
`widgets` command opens the Widgets window too:

| Window | Content size | Resizable | Close button | Content |
| --- | --- | --- | --- | --- |
| Terminal | 640x400 (80x25 cells of 8x16) | No: the console is a fixed grid | Hides it as closed (`wm_hide_closed`) | The console grid, in the theme's terminal colors (the VGA palette, six text colors tuned for contrast) |
| System | 300x148 | Yes, down to 300x148: its labels have a fixed layout | Destroys it | Labels: usable memory, used and free memory, screen mode, uptime, clock, boot loader name |
| Welcome | 324x130 | Yes, down to 324x130: its labels have a fixed layout | Destroys it | Labels: short usage notes |
| Widgets | 776x276 | No: a fixed layout of widgets | Destroys it | Every kind of widget, a status line that shows the last change, and a checkbox that disables the rest |
| Settings | 488x220 | No: a fixed layout of widgets | Destroys it | A list of pages and the page shown: the theme and the accent, the wallpaper with a preview, the mouse speed, the clock format |

The Terminal's close callback hides it instead of destroying it. The shell runs whether the
window is open or not, so destroying it would free little, and the panic screen needs the
window to show in without allocating one. It hides it with `wm_hide_closed`, which sets the
window's `closed` flag: the taskbar leaves the window out, as if it were destroyed, until
`wm_raise` shows it again and clears the flag. The start menu raises it like any open app.

## Settings and change listeners

The Settings window (`apps/settings.c`) changes the desktop's settings, and each setting
lives in the module that uses it:

| Setting | Module | Read and set with | Default |
| --- | --- | --- | --- |
| Theme and accent | `gui/theme` | `theme_get_mode`, `theme_set_mode`, `theme_get_accent`, `theme_set_accent` | Light, blue |
| Wallpaper | `gui/wallpaper` | `wallpaper_get`, `wallpaper_set` | Horizon |
| Clock format | `gui/clock` | `clock_get_format`, `clock_set_format` | 24-hour |
| Mouse speed | `drivers/mouse` | `mouse_get_speed`, `mouse_set_speed` | 5 |

- **Listeners.** Each module calls its listeners after every change, whoever made it:
  `theme_add_listener`, `wallpaper_add_listener`, `clock_add_listener` and
  `mouse_add_listener` add one, and the `_remove_` functions take it out again. A
  `struct listeners` (`lib/listeners.h`) is a short array of functions, up to
  `LISTENERS_MAX` (4), and a function is added once. `listeners_add` returns -1 when the
  list is full, or while it is being called, and is marked `warn_unused_result`, as the four
  `_add_listener` functions that return its result are, so a caller cannot ignore it.
  `lib/` cannot panic, so every caller does: a listener that went missing would leave a
  window out of date without a word. A listener may invalidate and change widgets and remove
  listeners, but not add any: `listeners_call` counts the calls in progress in `calling`, and
  a removal during a call empties the slot, which is skipped from then on and closed up when
  the call ends. `gui_run` adds the desktop's: a theme or wallpaper change repaints the
  whole screen (`apply_theme`), and a clock format change the whole taskbar
  (`apply_clock_format`), because the clock's width changes and the window buttons share
  what is left. The System window adds one to the clock format while it is open, and the
  Settings window one to all four.
- **Settings window.** A list of pages (Appearance, Wallpaper, Mouse, Clock) on the left,
  and the page shown beside it; every page's widgets are in the one panel, and a page
  switch shows that page's widgets and hides the others with `widget_set_visible`, so Tab
  skips the hidden ones. The window's `draw` calls `widget_panel_draw` and then draws the
  wallpaper preview with `wallpaper_draw`. Each widget's `on_change` calls the setter: the
  theme's segmented control `theme_set_mode`, the swatches `theme_set_accent`, the
  wallpaper list `wallpaper_set`, the slider `mouse_set_speed` and the clock's segmented
  control `clock_set_format`. Its listener, `follow_settings`, sets every widget from the
  settings as they are with `widget_set_value` and `widget_set_text`, which do not call
  `on_change`, so a change from the window comes back to it without a loop, and a change
  from the shell's `theme`, `accent`, `wallpaper`, `clock` or `mouse` command shows in the
  window at once. The window adds its listener when it opens and removes it in `destroy`.
  The wallpapers' and accents' names are the lower-case names that the shell takes, with
  the first letter in upper case.
- **Clock format.** `clock_format_time(buf, size, h, m, s)` writes the time from
  `rtc_time` in the current format: `14:05:09`, or ` 2:05:09 PM`, with the hour padded to
  two characters so the width stays the same all day (`CLOCK_LEN_24H` 8 and
  `CLOCK_LEN_12H` 11 characters). The taskbar's clock area is `clock_w` wide for the
  24-hour time and as many characters wider, to the left, as the 12-hour time is longer,
  so the text keeps its right edge.
- **Mouse speed.** From `MOUSE_SPEED_MIN` (1) to `MOUSE_SPEED_MAX` (10). `mouse_poll`
  scales each movement by speed / `MOUSE_SPEED_DEFAULT` (5): `d * speed + rest`, divided by
  5, where `rest` is what the division left over the last time, per axis, with the sign of
  its direction. So 5 moves the pointer one pixel per count, as before there was a setting,
  and a slow speed loses no movement. A new speed clears the remainders. The scaling is in
  the reader, not in the IRQ handler, so the handler and the queue stay as they were.
- **Not saved.** The settings are kept in memory only and are back to their defaults at the
  next boot. Saving them needs the file system (v0.4.0).
- **Screen resolution** is not a setting yet: changing the mode at run time needs a new
  `gfx_init`, a back buffer of the new size and the windows moved onto the new screen.
