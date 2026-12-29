# Window manager and event loop

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

The desktop is split by job:

| File | Job |
| --- | --- |
| `gui/gui.c` | `gui_run`: sets up the screen, registers the apps, opens the first windows and runs the event loop |
| `gui/wm.c` | The window manager: window objects, stacking order and focus, title bars and their buttons, moving, resizing, maximizing, damage and repainting, the popup layer, and where mouse and keyboard input goes |
| `gui/desktop.c` | The desktop background, painted by `desktop_draw` |
| `gui/taskbar.c` | The taskbar: the start button, a button for each window that is not closed, and the clock |
| `gui/clock.c` | The clock format, 24-hour or 12-hour, and the time formatted in it for the taskbar and the System window |
| `gui/app.c` | The [app registry](apps.md#app-registry-and-start-menu): the apps' names, icons and entry points |
| `gui/startmenu.c` | The [start menu](apps.md#app-registry-and-start-menu), a popup that launches the apps |
| `gui/icons.c` | The keycap and the apps' 16x16 icons |
| `gui/widget.c` | The [widget toolkit](widgets.md): controls that windows are built from |
| `apps/` | The [apps](apps.md#app-windows): what their windows show and what they do with input |

## Windows

A window is a `struct window` (`gui/wm.h`) that `wm_create` allocates from the
[kernel heap](memory.md#kernel-heap) and `wm_destroy` frees. It holds its title, the position of its
outer frame, the size of its content area, whether it is shown and whether it is maximized
(with the place to restore), a pointer to the app's own data, and its class: a
`struct window_class` of callbacks that the window manager calls. Only `draw` is required, and not
even that in a window that shows a [picture](#window-manager).
Right after `wm_create`, an app can set `resizable` (on by default) and the smallest content
size, `min_w` x `min_h` (`WM_MIN_W` x `WM_MIN_H`, 160x64, by default).

| Callback | When |
| --- | --- |
| `draw(w, damage)` | To paint `damage`, the part of the content area to repaint. `damage`, the clip and the gfx origin are in content coordinates, where (0, 0) is the content area's top left corner, and the area is filled with `surface` already |
| `mouse(w, e)` | The mouse over the content area, with the actions in the next table. The event has the action, the pointer in content coordinates and the buttons |
| `key(w, c)` | A key typed on the keyboard while the window has the focus |
| `every_second(w)` | Once a second, for every window, hidden ones too |
| `destroy(w)` | In `wm_destroy`, just before the window is freed |
| `close(w)` | When the close button is clicked (`wm_close`). Without it, the window is destroyed |
| `unsaved(w)` | When somebody asks what would be lost if the machine went off now (`wm_unsaved`). It returns the name that the user knows, such as a file's, or `NULL`, and changes nothing. Without it, the window never holds anything unsaved |
| `resize(w)` | After the content area changed size: by a resize, a maximize or a restore |

The mouse callback gets these actions:

| Action | When |
| --- | --- |
| `WM_MOUSE_MOVE` | The pointer moved over the content area of the top window there, with or without a button (hover), or anywhere while the window holds the mouse |
| `WM_MOUSE_LEAVE` | The pointer left the content area, another window came over it, or the window was hidden. While the window holds the mouse, the leave waits for the release |
| `WM_MOUSE_DOWN` | The left button went down in the content area. The window then holds the mouse: it gets every move and the release, wherever the pointer goes |
| `WM_MOUSE_UP` | The left button went up while the window held the mouse |
| `WM_MOUSE_CANCEL` | The window was hidden or destroyed while it held the mouse: instead of the release, so that a button under the pointer does not take it for a click |

The 4-pixel resize band along a resizable window's edges is not part of the content area for
the mouse. The callbacks run one at a time, inside the event loop, and follow a few rules:

- `draw` only paints. It does not create, destroy, raise, hide, move or resize windows, and
  it does not invalidate, which would repaint the window again on every pass. A focus change
  repaints the whole window, content included, so `draw` may look at `wm_focused() == w`,
  for example for a focus ring.
- `mouse` and `key` may hide or destroy their own window, as long as they do not touch it
  afterwards. A window must not destroy itself in reply to `WM_MOUSE_CANCEL`.
- `every_second` does not create or destroy windows, and `resize` does not create, destroy
  or resize them.

The frame around the content comes from the theme: `wm_frame_rect` adds the border and the title
bar to the content size, and `wm_content_rect` and the title-bar buttons are computed from the
same metrics, so a theme with other sizes lays the windows out correctly. In both themes a frame
is a 2-pixel border, a 24-pixel title bar (top border included) and the content area. The title
bar ends in three 16x16 buttons, 4 pixels apart: minimize, maximize (restore while maximized)
and close. A window that is not resizable has no maximize button. The title is clipped 4 pixels
before the first button. A window that is busy can say with what (`wm_set_note`): the Terminal
shows `Terminal: cp` while that command runs. The taskbar is the bottom 32 pixels of the screen.

## Window manager

- **Lists.** The window manager links the windows into two lists: every window, oldest
  first (`wm_first`, `wm_next`), and the stacking order from bottom to top. A new window goes
  on top. At boot the Terminal is raised once Welcome is open, so it starts on top.
- **Taskbar.** `wm.c` and `taskbar.c` call each other: the window manager paints the
  taskbar, passes it the mouse with `taskbar_mouse` and tells it with `taskbar_forget` when
  a window is destroyed; the taskbar reads the list of windows and raises and hides them.
  It has the start button, which opens the start menu, then a button for every window that
  is not closed, oldest first: a destroyed window, or one hidden with `wm_hide_closed`,
  has none. A window's button raises it, or minimizes it if it has the focus already. The
  buttons act on the release over the button they went down on, and show hover and pressed
  states. They share the room between the start button and the clock: 120 pixels each
  while they fit (six), then narrower, down to 64 pixels on the 4-pixel grid; from the
  twelfth window on, the windows after the first eleven have no button until others close.
  The title is clipped 12 pixels before the button's end.
- **Z-order and focus.** The topmost visible window has the focus (`wm_focused`): its title
  bar, close button and taskbar button use the theme's active colors (`title_active`,
  `danger`, `taskbar_button_active`). Other windows draw their close button flat, with the
  glyph on the title bar. `wm_raise` shows a window and moves it to the top.
- **Title-bar buttons.** A press on a button raises the window and holds the button down;
  the button acts when the left button goes up, and only if the pointer is still over it.
  The button under the pointer is drawn hovered: close fills with `danger`, also on a window
  without the focus, and minimize and maximize with `accent_hover`. A held button fills with
  `danger_pressed` or `accent_pressed`.
- **Minimize.** `wm_hide` hides a window but keeps it in both lists, so its taskbar button
  stays and shows it again. `wm_hide_closed` hides it the same way but as closed, so the
  button goes.
- **Home.** A window's place is its `home`: the frame's corner and the content size that it was
  opened with, or that `wm_move`, `wm_resize` or the mouse gave it last, and the sizes of the
  desktops where it got its place and its size. `place` puts it there.
- **Another resolution.** `wm_screen_changed` closes an open menu, ends a drag where the window
  is, and places every window again, hidden ones too. On a desktop smaller than its home's, a
  window that would leave it is moved in (`fit_home`): what hung over the right or the bottom
  edge still hangs over by as much, and a resizable window that is larger than the desktop gets
  smaller, down to its minimum. A maximized one fills the new desktop. `home` stays as it is, so
  that on the old desktop every window is back where it was, unless the user moved it in between.
  Even then it has its old size again, unless the user changed that too: `set_home` keeps a width
  or a height that stays as it is on the screen.
  Apps open their windows at places for 1024x768, which `wm_create` fits in the same way.
  `wm_move_in` moves a window that hangs over an edge all the way in, for the question whether to
  [keep a new resolution](apps.md#settings-and-change-listeners). Its `home` stays, so the next
  change of the resolution puts it back. When the user keeps this one, `wm_stay` makes the new
  place its home, or the next question would leave it over the edge again.
- **Maximize.** `wm_maximize` makes the window's frame fill `desktop_rect()`, the screen above
  the taskbar, 1024x736 by default; `wm_restore` puts it back to its `home`. The maximize
  button, and a double click on the title bar, toggle between the two. A double click is a
  second press on the same title bar within half a second (`TIMER_HZ / 2` ticks) and 4
  pixels. The same goes for a window's content area: `clicks` in the `WM_MOUSE_DOWN` event is
  2 for the second press of a double click and 1 for any other. A third press counts as a
  first one again (`count_clicks`). A maximized window cannot be dragged or resized with the mouse; `wm_move` and
  `wm_resize` change where and how big `wm_restore` puts it back, kept on the screen too.
- **Resize.** A press within 4 pixels of a resizable window's outer edge (the 2-pixel border
  and 2 pixels inside it) drags that edge; within 12 pixels of a corner, along either edge,
  it drags both edges of the corner. The window keeps at least `min_w` x `min_h` of content
  (`wm_create` starts every window at `WM_MIN_W` x `WM_MIN_H` or more), and its title bar
  stays where it can be grabbed, as when it is dragged: at least 60 pixels of title bar on
  the desktop sideways (`GRAB_MIN`), and the top edge on the desktop. At the right edge
  that is the frame's first 60 pixels. At the left edge it is 60 pixels beside the
  title-bar buttons (`grab_min_left`): 122 pixels of a frame with three buttons, 102 of one
  without a maximize button. `wm_resize` sets a size from code and moves the window in if
  the title bar would leave the screen. The window's `resize` callback runs after every
  change of size.
- **Close.** `wm_close`, which the close button calls, runs the window's `close` callback,
  or `wm_destroy` without one. `wm_destroy` ends a hold on the mouse with
  `WM_MOUSE_CANCEL`, tells the taskbar, calls the `destroy` callback, repaints what the
  window covered and frees it.
- **Damage.** `wm_invalidate(rect)` adds a rectangle, in screen coordinates, to the damage:
  up to 8 rectangles. A new one takes in every rectangle it overlaps; when all 8 are taken,
  it merges with the one whose union with it grows least. `wm_invalidate_content(w, rect)`
  does the same for a rectangle in a window's content coordinates, and nothing while the
  window is hidden. `wm_compose` takes the damage, so whatever is invalidated while it paints
  waits for the next pass, and puts the gfx origin back at the screen's corner, in case a
  panic inside a `draw` left it moved. For each rectangle it sets the clip and starts from
  the top window whose frame covers the whole rectangle, since everything below is hidden,
  or else with `desktop_draw`. Then it paints the visible windows from there up that overlap
  the rectangle, the taskbar if it overlaps, and last the open popup if it overlaps; a
  rectangle that the popup covers whole is painted from the popup alone. For each window it
  draws the frame, then
  narrows the clip to the damage inside the content area, moves the gfx origin to the content
  area's corner, fills the area with `surface` and calls `draw`, or copies the window's picture.
  Then it presents each rectangle.
  Moving or resizing a window invalidates its old and new frame; a focus change invalidates
  the frames of the window that had the focus and the one that has it now, and the taskbar;
  the hovered and pressed title-bar buttons invalidate only themselves.
- **Pictures.** `wm_set_picture` gives a window a picture that it shows instead of calling `draw`:
  pixels from the heap, which the window owns and frees. It is for content that somebody else
  draws, later a program (#24): when another window moves away, the desktop repaints this one from
  the picture and asks nobody. The picture can have another size than the content area, until the
  program has drawn one that fits. It stays at the top left, cut off, or with `surface` beside it.
  A change of some pixels is a write to `w->picture` and a `wm_invalidate_content`. Both happen
  between two repaints, so nothing half drawn shows. No app uses it yet.
- **Desktop background.** `desktop_draw(rect)` in `gui/desktop.c` is the one place that
  paints the background: the [wallpaper](graphics.md#wallpaper) and the version label. The window
  manager calls it in a repaint that no window covers, with the clip set to the damaged
  area. `desktop_rect()` is the area above the taskbar, where the background shows, where
  windows are kept and what a maximized window fills.
- **Mouse.** The pointer starts in the middle of the screen; `gui_run` tells the window
  manager with `wm_set_pointer`. For every packet, `handle_mouse` in `gui/gui.c` adds the
  deltas to the pointer position, clamps it to the screen and passes the position, the
  buttons and the tick when the packet came to `wm_mouse`.
  After every packet, and again after a release, the window manager works out which
  title-bar button is under the pointer and which window's content area is: that window
  gets the hover moves and its `WM_MOUSE_LEAVE`. The taskbar gets the same: `taskbar_mouse`
  takes `struct wm_mouse_event` in screen coordinates. While a popup is open it takes the
  mouse instead, as [Popups](#popups) says. A left-button press:
  - on the taskbar goes to `taskbar_mouse` as `WM_MOUSE_DOWN`, and the taskbar holds the
    mouse until the release;
  - on a window raises it, then, by where it lands, holds a title-bar button down, starts a
    resize on an edge or a corner, starts a drag on the title bar or maximizes or restores
    the window on a double click, or goes to the window's `mouse` callback in the content
    area.

  A press within half a second after the last click, at the same place, does nothing if it would
  reach something else than that click was meant for, and neither does its release
  (`press_counts`). So a double click on a close button cannot answer a question in the window
  below. The time and the place are those of the click's press (`last_press`) and of its release
  (`last_release`), which can be later and at another place, and is when buttons act. Each has what
  was under the pointer before it did anything; the release has what was there before the press, if
  that has changed it already, as a new resolution does (`note_release`). It can be gone since: it
  is the desktop, the taskbar, a popup or a window, by its `number`, because a new window can get
  the address of one that was freed. In a window that has moved since, such as a maximized one,
  another place counts as something else too. When a smaller screen moves the pointer, the places
  of the last click move along. An ignored press does not start the half second again: if it did,
  somebody who closes windows on top of each other with a click every 0.4 seconds would only ever
  close the first. A double click counts from press to press, so a title bar that was dragged and is
  pressed again does not maximize the window.

  All these times are those of the mouse packets (`mouse_tick`). The desktop can get to a click long
  after it came, on a slow computer or while an app writes to the disk. If the time of that counted,
  a quick second click would look like a new one, and two slow clicks like a double click. A click
  that has to wait can also be meant for what was there before: somebody clicks again because
  nothing happens. So a press at the place of the last click does nothing either, however late it
  is, if it came before the end of the repaint that shows what that click did (`click_seen`) and
  would reach something else. In the same window only the app knows what is there, so the event says
  that with `unseen`.

  For an open question that is not enough: a third quick click comes later than half a second after
  the first, and one at another place counts. So a [question](widgets.md) takes an answer other than
  the safe one only half a second after the last press, wherever that was and whether it counted or
  not (`press_end`), and half a second after the question was on the screen. `wm_ask` marks the
  window as `fresh`, and the next `wm_compose` notes the time at its end, when everything is
  presented (`seen`). A window that is shown again, and every window after a change of the
  resolution, is `fresh` too. `wm_press_answers` compares how long ago the press and the repaint
  were, not their ticks, because those start again from 0 after 497 days.

  Known limit: when a key closes or opens a popup or a window while the button is held, and the
  pointer then moves more than 4 pixels before the release, a press there counts at once.

  While a drag is active, every movement moves the window (`wm_move`), clamped so that 60
  pixels of its title bar, beside its buttons, stay on the desktop, above the taskbar (see
  **Resize** above). Releasing the button ends the drag or the resize.
- **Keyboard.** `wm_key` passes keys from the keyboard to the open popup, if there is one,
  or else to the focused window's `key` callback; the Terminal's passes them to the shell,
  except for Page Up and Page Down, which [scroll it](apps.md#app-windows).
  The repeats of a key that is held down go only to the popup or window that got its press
  (`key_target`), so Enter held down to open a window does not go on in that window.
  The one exception is `KEY_START`, the Windows key or Ctrl+Esc: `handle_key` in `gui.c`
  opens or closes the [start menu](apps.md#app-registry-and-start-menu) with it before
  `wm_key`. Serial input always goes to the shell; that is how `make test` drives it.
- **Terminal output.** `terminal_sync` turns the console's dirty rows into damage inside the
  Terminal window, and moves its scrollbar.
- **Once a second** `second_passed` repaints what changes with time, and only that: the
  taskbar clock (`taskbar_every_second`) and whatever the windows' `every_second` callbacks
  invalidate (`wm_every_second`), as separate rectangles in one `wm_compose`. The System
  window's formats its lines from the tick count, the RTC and `pmm_used_frames()`, and gives
  a new text only to the labels whose text changed: the uptime and the clock every second,
  the used and free memory when a frame was allocated or freed, so only those labels are
  repainted. A label shows the text it was given, so every repaint until the next second
  shows the same numbers. The lines are formatted while the window is hidden too, so a
  window that is shown again shows them at most a second old. The memory lines round the
  way `free` does, so both show the same MiB, and Used plus Free is always Memory. The
  clock line is in the [clock format](apps.md#settings-and-change-listeners), and the window
  formats its lines again at once when the format changes.

## Event loop

The event loop in `gui_run` never returns:

```c
for (;;) {
    handle_input();             /* the mouse and the keyboard, in the order in which it came */
    request_serve();            /* what a command of the shell wants from the desktop */
    display_update();
    settings_file_update(SETTINGS_FILE_SETTLE);
    terminal_sync();
    wm_compose();
    /* once a second: second_passed() */
    /* interrupts off; if no key, mouse event or request is waiting: input_wait() */
}
```

`handle_input` takes whatever came first of what waits in the queues of the mouse and of the
keyboard, until both are empty, and moves the cursor at the end. After a long repaint both can have
some, and a click can be meant for what the key before it brought up.

The loop runs in the thread `main`, and the window manager, the apps and everything that draws
belong to that thread: they have no locks. When there is no input, the loop
[waits](threads.md#waiting) for the next key, mouse event or tick, and other threads run. It gets
at least 100 turns a second that way, which also polls the serial port and updates the clock.
The commands of the shell run in [another thread](shell.md#while-a-command-runs), so a long one
does not stop the loop.

Before a panic halts the CPU, the flush hook (`panic_repaint`) forgets any drag, resize,
pressed title-bar button, hovered window and window's or taskbar's hold on the mouse with
`wm_cancel_mouse`, which calls no window back: the panic may have come from that window's
code. With `taskbar_cancel_mouse` it forgets the taskbar button under the pointer or held
down, so that none is drawn hovered or pressed. It closes the start menu with
`wm_cancel_popup`, which does not call the popup either, so the menu cannot cover the
Terminal. With `terminal_show_end` it returns the Terminal to the end of the output, where the
panic message is. Then it raises the Terminal and repaints the whole screen, which runs the
windows' `draw` callbacks and nothing else of theirs.

## Popups

A popup (`struct wm_popup` in `gui/wm.h`) is a box without a frame above the windows and
the taskbar; only the mouse cursor is above it. The start menu is the only one so far. It
is a layer of its own, not a window, so the window lists, the focus and the taskbar do not
know about it: the focused window keeps its active title bar while a popup is open. The
caller owns the struct, sets its `rect` in screen coordinates and calls `wm_open_popup`; at
most one is open, and opening another closes the first. The callbacks are those of a
window, in the popup's coordinates:

| Callback | When |
| --- | --- |
| `draw(p, damage)` | To paint; it paints the whole box, background and border included, with the origin and the clip in the popup's coordinates. Required |
| `mouse(p, e)` | The moves while the pointer is over the popup, `WM_MOUSE_LEAVE` when it leaves, `WM_MOUSE_DOWN` for a press inside, then every move and the `WM_MOUSE_UP` wherever the pointer is |
| `key(p, c)` | Every key from the keyboard while the popup is open, except `KEY_START` |
| `closed(p)` | After it closed: by `wm_close_popup`, a press outside it or another popup opening |

While a popup is open it takes the input. Keys from the keyboard go to it, not to the
focused window. Nothing below it is hovered: opening it ends the hover of the window, the
title-bar button and the taskbar under the pointer, and ends any drag, resize or held
button, a window's hold on the mouse with `WM_MOUSE_CANCEL`. A left-button press outside it
closes it and goes no further, so the press that closes a menu does not also click what is
under it, and a press on the start button closes the start menu instead of opening it
again. When it closes, the window manager works out the hover under the pointer again.
`wm_invalidate_popup` repaints part of it, and the `mouse` and `key` callbacks may close it.
In `wm.c` the layer is a check at the top of `wm_mouse` and `wm_key`, the popup painted last
in `compose_rect`, and the popup functions at the end of the file.
