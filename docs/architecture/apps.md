# Apps and settings

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

## App registry and start menu

An app is a `struct app` (`gui/app.h`): a name, a 16x16 icon and an entry point, `open`,
which takes nothing and returns the app's window. Every app defines its own next to its
code, for example `system_app` at the end of `apps/system.c`, and its header declares it.
`gui_run` registers them with `app_register`, in the order the start menu lists them. The
registry keeps up to `APP_MAX` (16) pointers; `app_count` and `app_at` list them, and
`app_launch` opens an app and raises its window, which brings a window that is open already,
or minimized or closed, to the front. Since `open` takes no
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

## Opening files

An app that opens files says which in its `struct app`, and any other app can ask for it
without knowing it:

| Name | What it is |
| --- | --- |
| `extensions` | The extensions of the files that the app opens, in lower case and without the dot, with a `NULL` at the end. `""` stands for names without one. `NULL`, as in every app without files, for none |
| `open_file(path)` | Shows the file at `path` and returns the app's window. The path is absolute and normalized (`path_normalize`), and gone after the call, so the app keeps a copy of its own. An app with one window returns that window; if it holds changes that are not saved, it asks there first and shows the file only after the answer. If the file cannot be read, the app says so in its window; `NULL` is only for a window that could not be opened |
| `app_for_file(path)` | The app for the file's name, or `NULL`. If two take the same extension, the one registered first. An app without `open_file` is passed over |
| `app_open_file(app, path)` | Opens the file at an absolute, normalized path in the app and raises its window |

```c
static const char *const text_files[] = { "txt", "md", "log", "", NULL };

const struct app editor_app = {
    .name = "Text Editor",
    .icon = icon_editor,
    .open = editor_open,
    .extensions = text_files,
    .open_file = editor_open_file,
};
```

```c
const struct app *app = app_for_file("/docs/Notes.TXT");
if (app)
    app_open_file(app, "/docs/Notes.TXT");
```

The extension is what follows the last dot of the name, and its letter case does not matter:
`b.tar.gz` has `gz`. A name with nothing after its last dot, or with its only dot at the front
like `.profile`, has none. Only the name counts, not what is in the file. A normalized path
still is not the only one for its file on a file system that ignores letter case, so
`vfs_same` answers whether two paths are the same file. The
[Text Editor](#text-editor) is the first app that opens files.

## App windows

Each app opens its window with the `open` of its `struct app`, a function called
`<name>_open` (see [App registry and start menu](#app-registry-and-start-menu)). An app keeps at most one window
and returns it if it is open already; `widgets_open` also raises it. `gui_run` opens
Terminal and Welcome at boot, and the start menu opens any app. The shell's `widgets`
command opens the Widgets window too:

| Window | Content size | Resizable | Close button | Content |
| --- | --- | --- | --- | --- |
| Terminal | 640x400 (80x25 cells of 8x16) | No: the console is a fixed grid | Hides it as closed (`wm_hide_closed`) | The console's view, in the theme's terminal colors (the VGA palette, six text colors tuned for contrast), and a scrollbar while it is scrolled back |
| Files | 520x356 | Yes, down to 440x176: three rows of the list | Destroys it | The path of a folder, buttons, the list of what is in the folder, and a status line |
| Text Editor | 692x440 | Yes, down to 440x168: three lines of the text | Destroys it, after a question if the text is not saved | The file's path, buttons, the text, and a status line |
| System | 300x148 | Yes, down to 300x148: its labels have a fixed layout | Destroys it | Labels: usable memory, used and free memory, screen mode, uptime, clock, boot loader name |
| Welcome | 324x130 | Yes, down to 324x130: its labels have a fixed layout | Destroys it | Labels: short usage notes |
| Widgets | 776x276 | No: a fixed layout of widgets | Destroys it | Every kind of widget but the view, a status line that shows the last change, and a checkbox that disables the rest |
| Settings | 488x220 | No: a fixed layout of widgets | Destroys it | A list of pages and the page shown: the theme and the accent, the wallpaper with a preview, the resolution and the question whether to keep a new one, the mouse speed, the clock format |

The Terminal's close callback hides it instead of destroying it. The shell runs whether the
window is open or not, so destroying it would free little, and the panic screen needs the
window to show in without allocating one. It hides it with `wm_hide_closed`, which sets the
window's `closed` flag: the taskbar leaves the window out, as if it were destroyed, until
`wm_raise` shows it again and clears the flag. The start menu raises it like any open app.

The Terminal can scroll back to the lines that the [console](shell.md#console) keeps:

- **Keys.** Page Up and Page Down, also with Shift or Ctrl, scroll by 24 lines, so that one line
  stays in view. Every other key goes to the shell and returns the view to the end, also a key
  that the shell ignores, such as Escape. Input from the serial port does not.
- **Scrollbar.** While the view is scrolled back, a [scrollbar](widgets.md) of the toolkit, alone
  in a panel, lies over the last column, because the window has no room beside the grid. It is
  8 pixels wide instead of 12, so that lines of 79 characters can still be read. At the end of
  the output it is hidden. If the thumb is dragged there, it stays until the button is let go, so
  that the same drag can go back up.
- **Repainting.** The console keeps the view, so a scroll only sets it. `terminal_sync`, which
  the event loop calls after the input, repaints the rows that changed and moves the thumb. At
  the end of the output nothing is repainted for the scrollbar.
- **Busy.** `terminal_sync` also puts the name of a command that has run for half a second into the
  title bar, and takes it away when it is over. See [While a command
  runs](shell.md#while-a-command-runs).
- **Panic.** Before the panic screen is painted, `terminal_show_end` returns the view to the end
  and hides the scrollbar. `halt` on a machine that cannot power off does the same.

## Files

The Files app (`apps/files.c`) shows one folder at a time, starting with `/`, and creates,
renames and deletes. How it looks and answers is in the
[design guidelines](../design/README.md#files-window); this is how it works:

- **Listing.** `listing_read` reads the whole folder into two blocks on the heap that grow as
  needed: an array of entries, and their names one after the other. `tree_list` asks the file system
  for 128 entries at a time (`PIECE`), because it can have to [wait](threads.md#locks) for a command
  each time. The array for them takes 33 KiB and is static. A heapsort, which takes no memory
  and does not recurse, puts folders first and then goes by name, whatever the letter case. The
  list widget asks for the rows in view with `widget_on_row`, so a size is formatted only when
  it is drawn.
- **Following changes.** The shell can change the same folder at any time, so once a second, while
  the window is visible, the app lists the folder again if something in it has changed, or if its
  path leads to another one ([File systems](filesystem.md#using-files)). A change anywhere else must
  not make it read: with 1,500 files in the folder, the whole desktop stood still for up to 0.65
  seconds, again and again, while `cp -r` wrote to a disk. For that the app keeps the folder open.
  A folder that is removed while it is open keeps its space on the disk, so the app lets go of it
  when it shows another one, when a question is open, when the window is hidden or closed, and
  before `halt` and `reboot`. It also follows changes after each of its own actions and when the
  start menu brings the window back. The chosen entry stays chosen, by its
  name; if it is gone, the one in its place is. If the names are the same as before, only the
  sizes are painted again: a command that writes somewhere else changes the tree all the time, and
  new items in the list would cancel a double click between its two presses. While a question is
  open the list waits, so that what the question is about stays on the screen.
- **A folder that goes away.** If the folder itself is gone, the nearest one above that is still
  there takes its place, and the status line says which one was not found.
- **Out of memory.** A new listing replaces the old one only when it is complete. If there is no
  memory for it, the old one stays with an error in the status line, and the app tries again
  every second. After any other error it waits for the next change instead, because each try on a
  disk that has failed can take seconds. The old list does not stay for a folder that went away:
  its names would stand for other files in the folder above, so the list is empty then.
- **Paths.** The folder is a `struct path` (`fs/path.h`), which has no limit. The path field
  takes 1,023 characters and shows the end of a longer path.
- **Names.** The name for a new folder or for renaming must not have a `/`; every other rule is
  the file system's. `vfs_rename` would replace a file without a word, so the app calls
  `vfs_rename_onto` without a file to replace. That refuses a name that exists, also one that a
  command has only just made.
  There is one exception: on a file system that ignores letter case, the new name can find the
  file itself, and then only its spelling changes.
- **Deleting.** `tree_count` counts what is in a folder for the question, and `tree_remove`,
  which the shell's `rm -r` uses too, deletes it. A folder with another file system on it or in
  it is refused before the question. `tree_count` also returns a print of the names, the types
  and the sizes. If that is another one when the answer comes, the app asks again, so what goes
  is what the last question was about, and each question needs a press of its own
  (`widget_panel_ask`, see [Widgets](widgets.md)). What a command writes somewhere else
  meanwhile does not count, or nothing could be deleted during a long `cp`. `vfs_changes` from
  before the count saves the second one if nothing changed at all. The print does not look at the
  contents: another file with the same name, type and size, for example after `mv b.txt a.txt` in
  the Terminal, counts as the one of the question and is deleted. `tree_remove` stops at the
  first thing that does not go, and the status line names that. Neither recurses. Up to a path
  of 255 characters, a file or an empty folder goes without any memory, and a folder with
  contents needs only what `vfs_open` takes, so files can be deleted when they have filled the
  memory. Without the memory to count, the question says "and everything in it".
- **Opening a file** asks `app_for_file`. Without an app, the status line says that no app opens
  this kind of file yet.

## Text Editor

The Text Editor (`apps/editor.c`) edits one file at a time in one window. How it looks and answers
is in the [design guidelines](../design/README.md#text-editor-window). It opens `.txt`, `.md`,
`.log`, `.csv`, `.ini`, `.cfg`, `.c`, `.h` and `.asm` files and those without an extension. The
window is only one of three parts, so that a [host test](tests.md#host-tests) can run the others:

| File | What it does |
| --- | --- |
| `apps/text` | `struct text`: the text in memory, the caret, the selection, every edit, the history to undo, and what was copied (`struct clip`) |
| `apps/text_file` | Loading and saving, and finding out whether a file has changed or is gone |
| `apps/editor` | The window: it draws the text in a [view](widgets.md), passes on keys and presses, and asks the questions |

- **One block of bytes.** The text is what the file is: its bytes, one after the other in a single
  heap block with some room at the end. An edit moves what comes after it, up to 1 MiB, and nothing
  else has to be kept in step with it. A gap buffer or a list of lines would save that move, which
  is not what an edit waits for: with a text of 1 MiB, a key and its repaint together took less
  than 20 ms in QEMU without hardware acceleration. The places of the lines are not kept either:
  `text_line_start` counts line ends from the start, or from the line it found last, whichever is
  closer.
- **Known limit: very long lines.** A column is counted from the start of its line, so a key takes
  longer the further along a line the caret is. At the end of a single line of 1 MiB, a key and
  its repaint took about 55 ms in the same QEMU, so a key that is held down there lags.
- **What it does not show stays.** Loading changes no byte. A line ends at LF, and a CR right
  before that LF belongs to the line end: the caret passes both as one character. Every other byte
  that is no character of the font, and no tab, is drawn as a small box, so a UTF-8 letter shows as
  two or more, and is saved as it was. A file keeps its line ends, also when it has both kinds.
  Enter, and text pasted from a file with other line ends, use the kind that the first line has. A
  file that does not end with a line end gets none.
- **Limits.** `TEXT_MAX` is 1 MiB. Larger files are refused before anything is read. A file with a
  zero byte, which no text has, is refused too. The message says which, and the text that was open
  stays. An edit takes the memory it needs before it changes anything, so without memory it does
  nothing but say so. Deleting always works, and saving needs only what the file system takes and
  the path of the new file. If even that is not there, saving empties the history and tries once
  more.
- **Undo and redo.** Ctrl+Z takes back the last step and Ctrl+Y does it again. The history is a
  part of `struct text`, below every edit, so that no edit can go past it. A step (`struct
  text_edit`) is a place, the bytes that were removed there, the bytes that took their place, and
  the caret and the selection before. Characters typed one after another are one step, also if the
  first one replaced a selection; so are Backspaces in a row, and Deletes. Everything else is a
  step of its own: Enter, a paste, a cut, a selection that is deleted. Saving ends a step, and so
  does whatever moves the caret. An edit after an undo drops what could be redone. Undo and redo
  need no memory: a step holds the bytes of both sides, and the block of the text never gets
  smaller.
- **The history has a limit,** `TEXT_HISTORY_MAX`: 1 MiB, and 4 KiB more so that deleting the
  whole of the largest text can be undone. It counts the bytes of the steps and what describes
  them, not the heap's own headers, so many tiny steps take up to 1.8 MiB in memory. When it is
  full, the oldest steps go. An edit that is larger than that works, but neither it nor what came
  before it can be undone. The same goes for an edit without memory for its step. If the text
  itself has to grow and cannot, or a save finds no memory, the history gives up its memory first
  (`text_forget`). It is always emptied as a whole, because with a gap it would give back a wrong
  text. A key in a text of 1 MiB takes as long
  as without a history, also when that is full: about 3 ms at the start of the text, in the same
  QEMU, without the repaint.
- **What counts as saved.** Every edit gives the text a new number, and undo and redo bring the
  old ones back. While the number is that of the text that was loaded or saved last, nothing is
  unsaved (`text_changed`). "Save as" counts like any save: from then on it is the text in the new
  file. After a save that failed, the text that was saved before still counts. Loading starts an
  empty history, also when a file is loaded again because it has changed on the disk. If the saved
  text has dropped out of the history, or an edit after an undo has cut off the way to it, the
  text stays unsaved until it is saved, even if the same is typed again.
- **Saving.** `text_save` follows the rule for [saving safely](filesystem.md#using-files). It
  writes a new file `~save00.tmp` in the same folder, or the next number up to 99 if there is one
  already (`VFS_EXCLUSIVE`), checks each write, closes the file and renames it over the old one. If
  anything fails it removes the new file, which only a disk that has failed can prevent. The old
  one is as it was, the text is still in the window, and the status line has the reason.
- **Changes by somebody else.** The file systems keep no time of the last change, so
  `struct text_print` holds the size and a 64-bit hash of what was loaded or saved last, and
  `vfs_changes` from then. Before it saves, the editor compares: if `vfs_changes` has not moved,
  nothing in any file has, and otherwise it reads the file again. The number is from before the
  file was read or renamed, so a write of another thread in the middle of that is not missed. If
  something else is in it, it asks before it overwrites it. A file that is there already under a
  new name gets a question too. The answer counts only for what was in the file when it was
  asked; after another change it asks again. If the file is gone, Save writes it again without a
  question.
- **The only copy.** A text whose file is gone counts as not saved, also without a change.
  `text_file_gone` looks for the file. The editor calls it once a second if `vfs_changes` has moved
  since, and always before it closes the window, opens another file, gives up changes, or answers
  `halt`. A key looks for nothing: it only reads what the last look has found. In a FAT32 folder
  with 200 long names a look took less than 1 ms, in the same QEMU.

  | What happened to the file | Does it count as gone? |
  | --- | --- |
  | It was deleted, renamed or moved, or a folder above it was | Yes. The editor does not follow it to its new name |
  | A folder has its name now | Yes. Saving fails with the reason, and "Save as" remains |
  | It was gone, and there is a file with its name again | Only if something else is in it than was in the file of the text. The question says that it is another file, and Save asks before it overwrites it. It is read only if it has the same size |
  | Somebody has changed it, and it was never gone when the editor looked | No. Save asks before it overwrites it |
  | The look once a second fails, for example because the disk gives an error | Nobody knows, so the last answer stays. The next look is after the next change in the tree, because each try on a disk that has failed can take seconds |
  | The look before the window closes, before another file opens or for `halt` fails | Yes, for that one question, which says that the file cannot be read |
- **Changes that are not saved.** Closing the window and opening another file ask first, with Save,
  Don't save and Cancel. What waits for the answer (`then`) goes on only once the text is saved or
  given up; if saving fails, it does not. If the file is gone, the question says so, because Don't
  save then gives up the whole text. If that happened only after the question, Don't save asks once
  more.
  A new text that is empty again is not asked about, nor is an empty text without changes whose
  file is gone. The shell's `halt` and `reboot` name the text instead of going on
  (`editor_unsaved`, [Leaving](shell.md#leaving)).
- **Opening the same file again** (`vfs_same`) only raises the window, so nothing is lost. If the
  file has changed on the disk, and the text has not, it is loaded again.
- **Not there yet.** Search, and copying between apps: what was copied stays in the editor, also
  after its window is closed.

## Settings and change listeners

The Settings window (`apps/settings.c`) changes the desktop's settings, and each setting
lives in the module that uses it:

| Setting | Module | Read and set with | Default |
| --- | --- | --- | --- |
| Theme and accent | `gui/theme` | `theme_get_mode`, `theme_set_mode`, `theme_get_accent`, `theme_set_accent` | Light, blue |
| Wallpaper | `gui/wallpaper` | `wallpaper_get`, `wallpaper_set` | Horizon |
| Clock format | `gui/clock` | `clock_get_format`, `clock_set_format` | 24-hour |
| Mouse speed | `drivers/mouse` | `mouse_get_speed`, `mouse_set_speed` | 5 |
| Screen resolution | `gui/display` | `display_kept`, `display_choose` and `display_keep` | 1024x768 |

- **Listeners.** Each module calls its listeners after every change, whoever made it:
  `theme_add_listener`, `wallpaper_add_listener`, `clock_add_listener`,
  `mouse_add_listener` and `display_add_listener` add one, and the `_remove_` functions take it
  out again. The display's run after a switch that failed too. A
  `struct listeners` (`lib/listeners.h`) is a short array of functions, up to
  `LISTENERS_MAX` (4), and a function is added once. `listeners_add` returns -1 when the
  list is full, or while it is being called, and is marked `warn_unused_result`, as the five
  `_add_listener` functions that return its result are, so a caller cannot ignore it.
  `lib/` cannot panic, so every caller does: a listener that went missing would leave a
  window out of date without a word. A listener may invalidate and change widgets and remove
  listeners, but not add any: `listeners_call` counts the calls in progress in `calling`, and
  a removal during a call empties the slot, which is skipped from then on and closed up when
  the call ends. `gui_run` adds the desktop's: a theme or wallpaper change repaints the
  whole screen (`apply_theme`), and a clock format change the whole taskbar
  (`apply_clock_format`), because the clock's width changes and the window buttons share
  what is left. After a change of the resolution it puts the windows onto the new screen
  (`apply_display`). The System window adds one to the clock format and the resolution while it
  is open, and the Settings window one to all five.
- **Settings window.** A list of pages (Appearance, Wallpaper, Display, Mouse, Clock) on the left,
  and the page shown beside it; every page's widgets are in the one panel, and a page
  switch shows that page's widgets and hides the others with `widget_set_visible`, so Tab
  skips the hidden ones. The window's `draw` calls `widget_panel_draw` and then draws the
  wallpaper preview with `wallpaper_draw`. Each widget's `on_change` calls the setter: the
  theme's segmented control `theme_set_mode`, the swatches `theme_set_accent`, the
  wallpaper list `wallpaper_set`, the list of resolutions `display_choose`, the slider
  `mouse_set_speed` and the clock's segmented control `clock_set_format`. Its listener, `follow_settings`, sets every widget from the
  settings as they are with `widget_set_value` and `widget_set_text`, which do not call
  `on_change`, so a change from the window comes back to it without a loop, and a change
  from the shell's `theme`, `accent`, `wallpaper`, `clock` or `mouse` command shows in the
  window at once. The display has a listener of its own, `follow_display`. The window adds them
  when it opens and removes them in `destroy`.
  The line at the bottom says whether the changes are [saved](#saved-settings); `show_note`
  listens to every attempt.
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
- **Screen resolution.** The one setting that can fail, and that applies between two events
  instead of at once; see [Resolution](graphics.md#resolution). After a failure the list goes
  back to the resolution in use, and the line below it says why. No shell command changes it.
- **Keep this resolution?** A new resolution is [on trial](graphics.md#resolution) for 15 seconds,
  and the Display page asks whether to keep it (`show_question`). Keep calls `display_keep`, and
  `wm_stay` for a window that was moved in. Go back, Escape, closing the window and minimizing it
  call `display_go_back`, and without any answer the display goes back by itself, also if the
  window is not there. The question is one of the toolkit's [questions](widgets.md), with Go back
  as the safe answer. The list of resolutions stays on, so another one can be tried; the list of
  pages does not, so that the question stays in view, and `wm_move_in` brings the whole window
  onto the desktop. Once a second only the line with the seconds is repainted.

### Saved settings

`gui/settings_file.c` keeps the settings in `/disk/settings.txt`, a text file at the top of the
[disk](fat32.md), where it is easy to find from another system:

```
# The settings of Qwerty OS. Without a line, a setting has its default.
theme=dark
accent=purple
wallpaper=lagoon
display=1280x800
clock=12
mouse=8
```

The names and values are those of the shell's commands, plus `display`. The file can be edited
while Qwerty OS runs, too, but is only read at the start.

- **Reading.** `settings_file_load` runs before the desktop starts, so the first picture has the
  right colors and the right resolution. Each line counts by itself: a setting whose line is
  missing, unknown or damaged has its default, and the others are not affected. Capital letters,
  spaces around the name and the value, and the line ends of other systems make no difference. A
  `#` starts a comment, behind a value only with a space or a tab in front of it: `mouse=5 # slow`
  means 5. Of two lines for the same setting, the last one counts. A resolution that the display
  does not offer, or that there is not enough memory for, starts the desktop in 1024x768.
- **When it is saved.** The event loop calls `settings_file_update`, which compares the settings
  with what they were. Half a second (`SETTINGS_FILE_SETTLE`) after the last change it saves, so
  dragging the slider writes once, and closing the QEMU window a second after a change loses
  nothing. `halt` and `reboot` save at once (`settings_file_save`), and so does text mode. A
  start writes nothing, and neither does a change back to what the file says.
- **A new resolution** is saved once the user has kept it: what counts is `display_kept`, not the
  mode on the screen. If the session ends during the question, with `halt` or by closing QEMU, the
  next one starts in the old resolution. The other settings are saved during the question, too.
- **What is written.** The file is read again, and only the values of the settings that changed
  since the last save are replaced. Everything else stays byte for byte: comments, the order, the
  lines of a newer Qwerty OS, and `display=1920x1080` on a display that does not offer it, until
  the user keeps another resolution. Without a file, a new one gets all the settings.
- **Safely.** The new text goes to `/disk/settings.new`, which then [takes the
  place](filesystem.md#using-files) of the old file in one step. If anything fails, the old file
  stays as it was and the choice stays in effect. The Settings window says why: "Not saved.
  /disk/settings.txt: read-only." Nothing asks or tries again by itself; the next change, `halt`
  and `reboot` do. The one exception is a command that [still
  uses](shell.md#while-a-command-runs) the disk: then it tries again every half a second.
- **A file that cannot be read** is never replaced, because its other lines would be lost: one
  larger than 4 KiB, a directory with that name, or a disk that fails. Every setting then has its
  default, and Settings says why. Only when there is no file, or an empty one, a new one is made.
- **Without a disk** the settings last until the restart, and Settings says that.

**Back to the defaults.** Remove the file, or only the line that is in the way. That also helps
when the saved resolution is too large for another monitor than the one it was kept on. The Terminal
has the focus after a start, so these two lines work without seeing them:

```
rm /disk/settings.txt
reboot
```

A setting that changes between the two would be saved again. From another system, with Qwerty OS
off: `mdel -i disk.img ::settings.txt` with mtools, or mount the
[disk image](../building.md#the-hard-disk) and edit the file.
