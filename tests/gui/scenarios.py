"""What the GUI tests do: the scenarios, and which part of the screen each check compares.

Each scenario boots the kernel once (light theme, blue accent, windows where the kernel
puts them, the mouse pointer in the middle of the screen) and runs its steps in order.
Scenarios run at the same time, so none may depend on another. check("name", region, ...)
compares regions of the screen with tests/gui/reference/name.png; the other steps are input.
places.py names the regions; other coordinates are screen pixels, 1024x768, from the top left
corner. Check names are lower case: a-z, 0-9 and -. After a change of the resolution,
switched_to(mode) says what it is now, and so does each check, with on=mode.

A check compares the smallest regions that prove what it is for, so that a change elsewhere
leaves its reference alone. The whole screen, screen(...), is for what a region cannot show:
something drawn where it should not be. docs/architecture/tests.md lists the checks that
compare it, and when a new one should.

To add a scenario, add an entry to SCENARIOS, run
`make guitest-update SCENARIOS=<its name>`, look at the new PNGs and commit them.
"""

import time

from places import (
    ABOVE_WINDOWS, BELOW_WINDOWS, BETWEEN, CLOCK_12H, CLOSED_START_MENU, DEFAULT, EDITOR, FILES,
    LARGE, MAXIMIZED, MIDDLE, OPEN_AT_BOOT, SETTINGS, SETTINGS_ASKING, SMALL, START_BUTTON,
    START_MENU, SYSTEM, TASKBAR, TERMINAL, TERMINAL_FREE_FRAMES, WELCOME, WIDGETS, WINDOWS_END,
    Region, menu_row, screen, taskbar_button)

# ---- steps ----

class Check:
    """The step that check() makes. Unlike the other steps it is not a plain function, so that
    the runner can read which checks a scenario has without running it."""

    def __init__(self, name, regions, on, again):
        self.name = name
        self.regions = regions
        self.on = on
        self.again = again

    def __call__(self, desktop):
        desktop.check(self.name, self.regions, self.on, self.again)


def check(name, *regions, on=DEFAULT, again=False):
    """Waits until the regions have matched reference/<name>.png, outside their masks, for a
    little longer than a second (guitest.HOLD). on is the resolution. With again=True the
    scenario has had this check before, and everything must look as it did then: guitest-update
    does not write the reference a second time, but compares."""
    return Check(name, regions, on, again)


def point(where):
    """A step's (x, y), or the middle of a region."""
    return where[0].center if len(where) == 1 else where


def click(*where):
    """Moves the mouse pointer to (x, y), or the middle of a region, and clicks the left
    button."""
    return lambda desktop: desktop.click(*point(where))


# The kernel's time for a double click, WM_DOUBLE_CLICK_TICKS, in seconds. It goes by when a click
# was sent, not by when the desktop gets to it. So only this side can be too slow for it, and then
# must_have_taken() says so.
DOUBLE_CLICK = 0.5


def double_click(x, y, gap=0):
    """Two clicks at (x, y), about 0.1 s apart: well inside the kernel's half second. With gap, so
    many seconds more."""
    def steps(desktop):
        desktop.click(x, y)
        start = desktop.pressed
        time.sleep(gap)
        desktop.click(x, y)
        desktop.must_have_taken(DOUBLE_CLICK, start, "a double click")
    return steps


def quickly(*steps, within=None):
    """Steps that must come right after each other. guitest-update takes no screenshot between
    them. within: the seconds that all of them may take."""
    def together(desktop):
        start = time.monotonic()
        for step in steps:
            step(desktop)
        if within:
            desktop.must_have_taken(within, start, "input that comes together")
    return together


def quick_clicks(*places):
    """A click at each of these places, about 0.2 s after the one before. With four or more, the
    last ones come later than the kernel's half second after the first. They are one step, as with
    quickly()."""
    def steps(desktop):
        before = None
        for x, y in places:
            start = time.monotonic()
            desktop.click(x, y)
            if before:
                desktop.must_have_taken(DOUBLE_CLICK, before, "one quick click after another")
            before = desktop.pressed
            time.sleep(max(0, start + 0.2 - time.monotonic()))
    return steps


def click_at_switch(mode, x, y):
    """Waits for the resolution, and clicks at (x, y) within half a second after it came."""
    def steps(desktop):
        desktop.switched_to(mode)
        desktop.click(x, y)
        desktop.must_have_taken(DOUBLE_CLICK, desktop.not_switched, "a click after a new resolution")
    return steps


def held_click(x, y):
    """A click at (x, y) that takes longer than the time of a double click."""
    return press(x, y), pause(0.6), release()


def drag(x0, y0, x1, y1):
    """Presses the left button at (x0, y0), moves to (x1, y1) and lets go."""
    return lambda desktop: desktop.drag(x0, y0, x1, y1)


def press(*where):
    """Moves the mouse pointer to (x, y), or the middle of a region, and holds the left button
    down."""
    return lambda desktop: desktop.press(*point(where))


def move(*where):
    """Moves the mouse pointer to (x, y), or the middle of a region, without a click. The window
    whose content area is under the pointer gets the moves (hover), and a WM_MOUSE_LEAVE when
    the pointer leaves it; a window that holds the mouse after a press gets every move."""
    return lambda desktop: desktop.move(*point(where))


def release():
    """Lets go of the left button."""
    return lambda desktop: desktop.release()


def keys(text):
    """Types text on the PS/2 keyboard (sendkey); "\\n" is Enter. The Terminal gets it
    only while it has the focus."""
    return lambda desktop: desktop.keys(text)


def key(*names):
    """Presses keys by their sendkey names: tab, shift-tab, ret, spc, left, end and so on."""
    return lambda desktop: desktop.sendkeys(names)


def hold_key(name, repeats=5, meanwhile=None, ctrl=False):
    """Holds a key down until it has repeated that often, and lets it go. With repeats=0 it is a
    press that is over at once, before a click that comes next. meanwhile is a step with the
    mouse, or a command that nothing waits for, after which the key repeats as often again; it
    must take less than a second, or the kernel takes the next repeat for a press. With ctrl, Ctrl
    is held down too."""
    return lambda desktop: desktop.hold_key(name, repeats, meanwhile, ctrl)


def pause(seconds=None):
    """Waits so many seconds. Without a number it is for a question, which takes no click before it
    has been on the screen for half a second: it waits until the screen has stopped changing, which
    can take a slow computer a while, and then a second. A check waits longer than that, so none is
    needed after one."""
    def steps(desktop):
        if seconds is None:
            desktop.settled()
        time.sleep(1.0 if seconds is None else seconds)
    return steps


def slow_disk(writes):
    """From now on the disk takes only so many writes a second. A file that is deleted in Files takes
    three: with 1, the desktop does nothing else for two seconds, on every computer."""
    return lambda desktop: desktop.monitor(f"block_set_io_throttle ide0-hd0 0 0 0 0 0 {writes}")


def serial(line, until=None):
    """Types line and Enter into the serial port, which always reaches the shell. With until,
    waits for the command's output to show that text before the next step."""
    return lambda desktop: desktop.serial(line, until)


def printed(text):
    """Waits until the shell has printed text, since the boot. It types nothing, unlike serial()."""
    return lambda desktop: desktop.printed(text)


def shell(*lines):
    """Runs commands in the shell, over the serial port, and waits for the last one to end."""
    def steps(desktop):
        for line in lines:
            desktop.serial(line)
        desktop.serial("echo done", until="done\n> ")
    return steps


def take_disk_away():
    """The disk fails from now on, as one that is unplugged. The scenario must be in DISKS."""
    return lambda desktop: desktop.monitor("drive_del ide0-hd0")


def holds(path, data):
    """Waits until the file at path has these bytes, no others, by the line that the shell prints
    for it: the checksum of the cksum command, the size and the path. Put a check that shows that
    the file was saved before it."""
    crc = 0
    size = len(data)
    for byte in data + size.to_bytes((size.bit_length() + 7) // 8, "little"):
        crc ^= byte << 24
        for _ in range(8):
            crc = (crc << 1 ^ (0x104C11DB7 if crc & 0x80000000 else 0)) & 0xFFFFFFFF
    line = f"\n{crc ^ 0xFFFFFFFF} {size} {path}\n"
    return lambda desktop: desktop.serial("fstest files", until=line)


def switched_to(mode):
    """Waits until the resolution has changed to mode, after the step that changed it."""
    return lambda desktop: desktop.switched_to(mode)


def went_back(mode):
    """The same after an answer that goes back to the resolution before. It fails if that comes more
    than 10 s after the last switch: the answer may have been missed, because the kernel goes back
    by itself after 15 s."""
    return lambda desktop: desktop.went_back(mode)


def restart(on=DEFAULT, damage=()):
    """Kills QEMU and boots again with the same disk, in the resolution on: see Desktop.restart.
    The scenario must be in DISKS."""
    return lambda desktop: desktop.restart(on, damage)


def leave(command):
    """Runs a shell command that must end QEMU, such as halt. It is the last step, or restart()
    comes next."""
    return lambda desktop: desktop.leave(command)


def remember_heap():
    """Notes how much of the kernel heap is in use, for same_heap(). It types `free` into the
    shell, so plain_terminal() comes after it."""
    return lambda desktop: desktop.remember_heap()


def same_heap():
    """Fails if the heap holds more or less than at remember_heap()."""
    return lambda desktop: desktop.same_heap()


def nudge(dx, dy):
    """Moves the mouse by dx, dy PS/2 counts, at another mouse speed than the default: see
    Desktop.nudge."""
    return lambda desktop: desktop.nudge(dx, dy)


def plain_terminal():
    """Replaces the boot messages in the Terminal with one line. Whatever shows the Terminal's
    text comes after it, except `desktop`, so that a new boot message changes only that one."""
    text = "Text in the Terminal"

    def steps(desktop):
        desktop.serial("clear")
        desktop.serial("echo " + text, until=text + "\n> ")
    return steps


# ---- scenarios ----

# The wallpaper where no window covers it at boot.
BACKDROP = (ABOVE_WINDOWS, BELOW_WINDOWS)
# The Settings window and the desktop right below it, which shows the wallpaper.
SETTINGS_ON_DESKTOP = SETTINGS.resized(bottom=60)
# Welcome dragged past the screen's left edge, where 122 px of it stay.
WELCOME_AT_LEFT_EDGE = WELCOME.moved(122 - WELCOME.x - WELCOME.w, 0)
# The Terminal dragged by its title bar: a little, and so that its minimize button is on the
# start menu's Terminal row.
TERMINAL_DRAGGED = TERMINAL.moved(37, 23)
ON_ITS_ROW = TERMINAL.moved(-510, menu_row(TERMINAL).center[1] - TERMINAL.minimize.center[1])
# Opens System, which is not open at boot. It opens below Welcome and gets the focus.
OPEN_SYSTEM = (click(START_BUTTON), click(menu_row(SYSTEM)))
# In the Settings window, with its content at (266, 268): the list of pages on the left, rows
# 20 high from y 281, and the page from x 430.
PAGE_APPEARANCE, PAGE_WALLPAPER = (330, 291), (330, 311)
PAGE_DISPLAY, PAGE_MOUSE, PAGE_CLOCK = (330, 331), (330, 351), (330, 371)
# Appearance: the theme's two segments, 80 wide, and the six swatches, 24 wide and 8 apart:
# blue, teal, green, purple, orange, pink.
THEME_LIGHT, THEME_DARK = (470, 344), (550, 344)
SWATCH_PURPLE = (538, 404)
# Wallpaper: the list's rows, 20 high from y 313: horizon, dusk, lagoon, blueprint, ...
WALLPAPER_LAGOON = (490, 363)
# Display: the first of the list's rows, 20 high from y 313, and the answers to the question that
# comes after a change. The keys give the answer Keep: the other one has the focus.
MODE_800, MODE_1024, MODE_1280 = (480, 323), (480, 343), (480, 383)     # 1280x720
KEEP, GO_BACK = (614, 344), (702, 344)
KEEP_WITH_KEYS = key("shift-tab", "ret")
# Opens Settings on that page, with the focus on the list.
OPEN_DISPLAY_PAGE = (key("meta_l", "end", "ret"), key("tab", "down", "down", "tab"))
# Mouse: the slider, 200 wide, where its thumb's middle is at speed 8.
SPEED_8 = (583, 340)
# Clock: the format's two segments.
FORMAT_24H, FORMAT_12H = (470, 344), (550, 344)

# In the Widgets window.
WIDGETS_CANCEL = Region(274, 256, 80, 24)

# In the Files window, with its content at (254, 156): the way up; below it the buttons, or the
# answers to a question in their place; and the list, with rows 20 high from y 233.
FILES_UP = (306, 180)
FILES_PATH = Region(354, 168, 408, 24)
FILES_NEW_FOLDER, FILES_RENAME, FILES_DELETE = (318, 212), (418, 212), (506, 212)
DELETE_YES, DELETE_NO = (306, 212), (394, 212)
DELETE_LOW = (306, 220)                 # also on it, but not the same place for a double click
# Opens Settings and drags it so that its close button is over DELETE_YES.
SETTINGS_OVER_DELETE = (
    click(START_BUTTON), click(menu_row(SETTINGS)),
    drag(500, 256, 500 + DELETE_YES[0] - SETTINGS.close.center[0],
         256 + DELETE_YES[1] - SETTINGS.close.center[1]))
# Where a press does nothing: in Files on the right of the answers, on the desktop, and on the empty
# part of the taskbar.
BESIDE_ANSWERS, ON_DESKTOP, ON_TASKBAR = (700, 212), (100, 600), (800, 752)


def files_row(i):
    """Row i of the Files window's list, from 0."""
    return 500, 243 + 20 * i


def open_folder(i, gap=0):
    """Double-clicks row i in Files, a folder, and waits until the screen shows that folder: its path
    is another one. The next click on the list may come only then. One that came before was not
    for what is there now, and does nothing."""
    return lambda desktop: desktop.until_other(double_click(*files_row(i), gap),
                                               "Files to show the folder", FILES_PATH, FILES)


# In the Text Editor, with its content at (282, 108): the buttons, or the answers to a question in
# their place. The second and the third answer are not in the same place in every question, but
# these are on them in all that have three; one with two has Cancel in the second place.
EDITOR_SAVE, EDITOR_SAVE_AS = (334, 164), (422, 164)
EDITOR_YES, EDITOR_OTHER, EDITOR_CANCEL = (342, 164), (438, 164), (530, 164)


def editor_text(line, column):
    """Where a press puts the caret before a character, both counted from 0 in the view."""
    return 302 + 8 * column, 196 + 16 * line


# Opens the first file of / in the Text Editor, without the mouse, or with it from the Files
# window behind it.
OPEN_FIRST_FILE = (key("meta_l", "down", "ret"), key("ret"))
FILES_BUTTON = taskbar_button(FILES)
# What shows that the focus went from Files to the Text Editor, which covers most of it, or back.
FILES_BEHIND = (Region(FILES.x, FILES.y, EDITOR.x - FILES.x, FILES.h), FILES_BUTTON,
                taskbar_button(EDITOR, [*OPEN_AT_BOOT, FILES]))

# In the Terminal, with its content at (32, 64): the text, and the scrollbar over its last column
# while it is scrolled back.
TERMINAL_TEXT = Region(32, 64, 632, 400)
TERMINAL_BAR = Region(664, 64, 8, 400)
TERMINAL_BAR_X = TERMINAL_BAR.center[0]
BELOW_BAR = (TERMINAL_BAR_X, 520)

# The panic screen's three lines of registers, after plain_terminal, and at the end of the grid.
PANIC_REGISTERS = TERMINAL.inside(2, 120, 544, 48)
PANIC_REGISTERS_SHORT = TERMINAL.inside(2, 104, 544, 48)   # below a message of one line
PANIC_REGISTERS_LAST = TERMINAL.inside(2, 24 + 16 * 21, 544, 48)

# Text for the Text Editor: more lines than the window shows, every seventh wider than it.
LONG_TEXT = "".join(f"Line {i}{', and so on' * (9 if i % 7 == 0 else 1)}\n" for i in range(1, 61))
# The same with Tabs in a line, up to column 24.
LONG_TEXT_TABS = LONG_TEXT.replace("Line 10, ", "Line 10\t\t\t")
# Text for the Terminal, which wraps at 80 characters: every seventh line has 79 of them, and
# every tenth 80, whose last one is under the scrollbar.
def terminal_lines(count, word="Line"):
    return "".join(f"{f'{word} {i} ':-<{79 if i % 7 == 0 else 80 if i % 10 == 0 else 0}}\n"
                   for i in range(1, count + 1)).encode()


# Line ends of both kinds, the first a CR LF, and bytes that the font has no characters for, among
# them a CR without an LF. It ends without a line end.
ODD_BYTES = b"caf\xc3\xa9\r\n\ttab \x01\x7f \rCR\nLF only\r\nno end"

# What halt and reboot say about unsaved text, and the prompt after it.
UNSAVED = '{} is not saved in the Text Editor. Save it, or use "{} now".\n> '

# The files that are in / when a scenario starts, contents by path, for those that need more than
# the empty ones that the shell can make. In the others / is empty.
FILES_AT_BOOT = {
    "editor-new": {"/b.txt": b"Another file\n"},
    "editor-keys": {"/long.txt": LONG_TEXT_TABS.encode()},
    "editor-mouse": {"/long.txt": LONG_TEXT.encode()},
    "editor-bytes": {"/a.txt": ODD_BYTES, "/b.txt": b"zero \0 byte", "/c.txt": b"x" * 1048577},
    "editor-unsaved": {"/one.txt": b"The first file\n", "/two.txt": b"The second file\n"},
    "editor-changed": {"/one.txt": b"The first file\n", "/three.txt": b"The third file\n",
                       "/two.txt": b"The second file\n"},
    "editor-gone": {"/one.txt": b"The first file\n", "/two.txt": b"The second file\n",
                    "/zero.txt": b""},
    "editor-disk-gone": {"/one.txt": b"The first file\n", "/seven": b"x" * 7 * 512},
    "editor-resize": {"/long.txt": LONG_TEXT.encode()},
    "editor-halt": {"/one.txt": b"The first file\n"},
    "editor-undo": {"/one.txt": b"The first file\n"},
    "resolution-maximized": {"/long.txt": LONG_TEXT.encode()},
    "slow-clicks": {"/notes.txt": b"notes"},
    "busy-files": {"/notes.txt": b"notes", "/docs/1/2/3/4/5/a.txt": b"text",
                   "/docs/large": bytes(32 << 20)},
    # The size of c75485.txt is the number that tree_count finds for an empty folder of that name.
    # So Files can tell the two only by their type.
    "files-delete-replaced": {"/a.txt": b"short", "/b.txt": b"a longer text",
                              "/c75485.txt": bytes(30292)},
    "busy-terminal": {"/long.txt": terminal_lines(40000)},
    "scrollback": {"/100.txt": terminal_lines(100), "/more.txt": terminal_lines(100, "More"),
                   "/1100.txt": terminal_lines(1100)},
    "scrollback-panic": {"/100.txt": terminal_lines(100)},
}

SCENARIOS = {
    # The window manager: open, focus, close, reopen and move, up to the Terminal over both of
    # the others.
    "windows": [
        check("desktop", screen(TERMINAL.masked(TERMINAL_FREE_FRAMES))),  # after boot
        plain_terminal(),
        *OPEN_SYSTEM,
        check("system-opened", SYSTEM, TERMINAL.title_bar, TASKBAR),
        click(TERMINAL.title_bar),
        check("terminal-focused", TERMINAL.title_bar, SYSTEM.title_bar, TASKBAR),
        click(WELCOME.close),                   # destroys Welcome; its button goes too
        check("welcome-closed", screen(TERMINAL, SYSTEM)),
        click(START_BUTTON),
        click(menu_row(WELCOME)),               # opens it again
        check("welcome-reopened", WELCOME, TERMINAL.title_bar,
              taskbar_button(TERMINAL), taskbar_button(WELCOME, [TERMINAL, SYSTEM])),
        drag(300, 52, 400, 152),                # Terminal's title bar, 100 right, 100 down
        check("terminal-dragged", screen(TERMINAL.moved(100, 100), SYSTEM)),
    ],
    # Minimize to the taskbar and back, with the title bar's button and with the taskbar's.
    "minimize": [
        *OPEN_SYSTEM,
        click(SYSTEM.minimize),
        # The next window, the Terminal, gets the focus.
        check("system-minimized", SYSTEM, TERMINAL.title_bar, TASKBAR),
        click(taskbar_button(WELCOME)),         # an open window's button: raises it
        check("welcome-raised-from-taskbar", WELCOME.title_bar, TERMINAL.title_bar, TASKBAR),
        move(taskbar_button(SYSTEM)),           # a minimized window's button, hovered
        check("taskbar-button-hover", taskbar_button(WELCOME), taskbar_button(SYSTEM)),
        click(taskbar_button(SYSTEM)),
        check("system-unminimized", SYSTEM, WELCOME.title_bar, TASKBAR),
        click(taskbar_button(SYSTEM)),          # the focused window's button: minimizes it
        check("system-minimized-from-taskbar", SYSTEM, WELCOME.title_bar, TASKBAR),
    ],
    # Maximize and restore, with the buttons and by double-clicking the title bar.
    "maximize": [
        plain_terminal(),
        *OPEN_SYSTEM,                           # to be covered, as the Terminal is
        click(WELCOME.maximize),
        check("welcome-maximized", MAXIMIZED, taskbar_button(WELCOME), taskbar_button(SYSTEM)),
        click(MAXIMIZED.maximize),
        check("welcome-unmaximized", screen(TERMINAL, SYSTEM)),
        double_click(800, 52),                  # Welcome's title bar
        check("welcome-maximized-by-double-click", MAXIMIZED),
        double_click(500, 12),                  # the maximized title bar
        # All that it covered
        check("welcome-unmaximized-by-double-click", MAXIMIZED.masked(*SYSTEM.masks)),
    ],
    # The second press of a double click does nothing if the first one put something else there:
    # when it closes a window over a question of the Files window, or maximizes one. It counts at
    # another place, and after half a second, also if others in between did not. The question is
    # stricter: Delete takes no click within half a second after any other, wherever that was, nor
    # after the question appeared.
    "second-press": [
        shell("touch a.txt b.txt c.txt d.txt"),
        click(START_BUTTON),
        click(menu_row(FILES)),
        key("delete"),
        *SETTINGS_OVER_DELETE,
        double_click(*DELETE_YES),
        check("second-press-closed", FILES, TASKBAR),   # it still asks about a.txt
        *SETTINGS_OVER_DELETE,
        quick_clicks(*[DELETE_YES] * 5),
        check("second-press-closed", FILES, TASKBAR, again=True),
        quick_clicks(BESIDE_ANSWERS, DELETE_YES),
        key("esc"),
        quickly(key("delete"), click(*DELETE_YES), within=DOUBLE_CLICK),
        check("second-press-closed", FILES, TASKBAR, again=True),
        quick_clicks(ON_DESKTOP, DELETE_YES),
        pause(0.6),
        quick_clicks(ON_TASKBAR, DELETE_YES),
        click(START_BUTTON),
        pause(0.6),
        quick_clicks(ON_DESKTOP, DELETE_YES),   # the first one closes the menu
        check("second-press-closed", FILES, TASKBAR, again=True),
        *SETTINGS_OVER_DELETE,
        quick_clicks(DELETE_YES, DELETE_LOW),
        move(*DELETE_YES),
        check("second-press-closed", FILES, TASKBAR, again=True),
        click(*DELETE_LOW),                     # deletes a.txt: New folder is there now
        *SETTINGS_OVER_DELETE,
        quick_clicks(DELETE_YES, DELETE_LOW),
        check("second-press-elsewhere", FILES),         # it asks for the new folder's name
        key("esc"),
        double_click(*FILES.maximize.center),
        check("second-press-maximized", MAXIMIZED),     # b.txt is selected, as before
        click(taskbar_button(WELCOME)),
        click(WELCOME.maximize),                        # over Files
        click(MAXIMIZED.close.moved(2, 0)),
        pause(0.3),
        click(MAXIMIZED.close),                 # neither the move nor the press counts, or ...
        pause(0.3),
        click(MAXIMIZED.close),                 # ... starts the half second again
        check("second-press-stack", MAXIMIZED.title_bar, TASKBAR),  # both are closed
    ],
    # The half second counts from the release, where a button acts: after a click that was held
    # longer than that, on a title button and on one in a window, and after one that ended 6 pixels
    # further, still on the button, both there and back where it started. A press where a drag ended
    # counts at once, but not as a double click with the one that started it.
    "second-press-held": [
        shell("touch a.txt b.txt"),
        click(START_BUTTON),
        click(menu_row(FILES)),
        key("delete"),
        *SETTINGS_OVER_DELETE,
        *held_click(*DELETE_YES),
        click(*DELETE_YES),
        check("second-press-held", FILES, TASKBAR),     # it still asks about a.txt
        key("esc"),
        press(*DELETE_YES),
        key("delete"),                          # it asks while the button is held
        pause(0.8),
        release(),
        click(*DELETE_YES),
        check("second-press-held", FILES, TASKBAR, again=True),
        *SETTINGS_OVER_DELETE,
        drag(*DELETE_YES, DELETE_YES[0] + 6, DELETE_YES[1]),
        click(DELETE_YES[0] + 6, DELETE_YES[1]),
        move(*DELETE_YES),
        check("second-press-held", FILES, TASKBAR, again=True),
        *SETTINGS_OVER_DELETE,
        drag(*DELETE_YES, DELETE_YES[0] + 6, DELETE_YES[1]),
        click(*DELETE_YES),
        check("second-press-held", FILES, TASKBAR, again=True),
        click(START_BUTTON),
        click(menu_row(EDITOR)),
        keys("x"),
        click(EDITOR.close),
        drag(400, 96, 400 + DELETE_YES[0] - EDITOR_OTHER[0], 96 + DELETE_YES[1] - EDITOR_OTHER[1]),
        pause(),
        *held_click(*DELETE_YES),               # Don't save, which closes the editor
        click(*DELETE_YES),
        check("second-press-held", FILES, TASKBAR, again=True),
        drag(400, 144, 440, 174),               # Files, by its title bar, twice
        drag(440, 174, 480, 204),
        check("second-press-dragged", FILES.moved(80, 60)),
    ],
    # Clicks and keys that come while the desktop is busy: it deletes a file on a slow disk, and gets
    # to them two seconds later. They count by when they came, and not for something that was not on
    # the screen yet. First five quick clicks on Delete, the last of them later than half a second
    # after the first: New folder, which is there then, gets none. Then Delete is chosen again
    # meanwhile, and the click on its answer comes 0.8 s later: before the question is there. Last
    # the same, but with Cancel, which the click does reach, because it came after the key; two
    # clicks on the title bar, which are too far apart to maximize the window; and the key again,
    # which asks once more, because it came after Cancel.
    "slow-clicks": [
        *[shell(f"cp notes.txt /disk/{name}.txt") for name in "abcd"],
        click(START_BUTTON),
        click(menu_row(FILES)),
        double_click(*files_row(0)),            # disk
        slow_disk(1),
        key("delete"),
        pause(),
        quickly(quick_clicks(*[DELETE_YES] * 5), within=1.8),
        check("slow-clicks", FILES),            # b.txt is selected, and nothing is asked
        key("delete"),
        pause(),
        quickly(click(*DELETE_YES), key("delete"), pause(0.8), click(*DELETE_YES), within=1.8),
        check("slow-clicks-question", FILES),   # it asks about c.txt
        quickly(click(*DELETE_YES), key("delete"), click(*DELETE_NO), click(*FILES.title_bar.center),
                pause(0.7), click(*FILES.title_bar.center), key("delete"), within=1.8),
        check("slow-clicks-order", FILES),      # it asks about d.txt
    ],
    # The same with the start menu: it stays open after a double click on the start button, and
    # the Terminal, launched with one, whose minimize button comes up under the pointer.
    "second-press-menu": [
        drag(600, 52, 600 + ON_ITS_ROW.x - TERMINAL.x, 52 + ON_ITS_ROW.y - TERMINAL.y),
        click(ON_ITS_ROW.minimize),
        double_click(*START_BUTTON.center),
        check("second-press-start", menu_row(TERMINAL), START_BUTTON),
        double_click(*ON_ITS_ROW.minimize.center),      # the Terminal row
        check("second-press-menu", ON_ITS_ROW.title_bar.on_screen(), WELCOME.title_bar,
              taskbar_button(TERMINAL), taskbar_button(WELCOME)),
        click(ON_ITS_ROW.minimize),
        click(START_BUTTON),
        *held_click(*ON_ITS_ROW.minimize.center),
        click(ON_ITS_ROW.minimize),
        check("second-press-menu", ON_ITS_ROW.title_bar.on_screen(), WELCOME.title_bar,
              taskbar_button(TERMINAL), taskbar_button(WELCOME), again=True),
        click(START_BUTTON),
        press(*ON_ITS_ROW.minimize.center),
        key("esc"),                             # closes the menu while the button is held
        pause(0.6),
        release(),
        click(ON_ITS_ROW.minimize),
        check("second-press-menu", ON_ITS_ROW.title_bar.on_screen(), WELCOME.title_bar,
              taskbar_button(TERMINAL), taskbar_button(WELCOME), again=True),
    ],
    # The same with a new resolution, which puts the taskbar under the pointer, or moves Settings
    # away from over a question of the Files window.
    "second-press-resolution": [
        shell("touch a.txt b.txt"),
        plain_terminal(),
        click(START_BUTTON),
        click(menu_row(FILES)),
        key("delete"),
        drag(400, 144, 400, 353),               # its Delete button to (306, 421)
        click(START_BUTTON),
        click(menu_row(SETTINGS)),
        click(*PAGE_DISPLAY),
        drag(500, 256, 326, 518),               # Settings to (90, 506)
        double_click(306, 585),                 # 800x600: Welcome's button is there now
        switched_to(SMALL),
        # Settings, at y 322, is in front. It asks whether to keep 800x600.
        check("second-press-800", screen(SETTINGS_ASKING.moved(-174, 78), on=SMALL), on=SMALL),
        double_click(306, 421),                 # 1024x768: Settings goes back to y 506
        went_back(DEFAULT),
        check("second-press-1024", screen()),   # Files still asks about a.txt
        key("home"),                            # 800x600
        switched_to(SMALL),
        pause(),                                # the question takes no click before that
        *held_click(306, 421),                  # it switches while the button is held
        click(306, 421),
        went_back(DEFAULT),
        check("second-press-1024", screen(), again=True),
        key("home"),                            # 800x600
        switched_to(SMALL),
        pause(),
        press(300, 421),
        went_back(DEFAULT),
        move(306, 421),                         # after the switch, with the button still down
        release(),
        click(306, 421),
        check("second-press-1024", screen(), again=True),
        key("home"),                            # 800x600
        switched_to(SMALL),
        pause(),
        quick_clicks(*[(306, 421)] * 5),
        went_back(DEFAULT),
        # Files still asks. The last clicks raise it, but not on a computer that is too slow to show
        # it before they come, so that a click on its title bar does.
        click(400, 353),
        move(306, 421),
        check("second-press-raised", FILES.moved(0, 209).on_screen(), TASKBAR),
    ],
    # Resizing from a corner and from an edge, and the minimum size.
    "resize": [
        plain_terminal(),
        *OPEN_SYSTEM,
        click(TERMINAL.title_bar),              # takes the focus back
        drag(981, 383, 997, 431),               # System's bottom right corner, 16 by 48
        check("system-resized-corner", SYSTEM.resized(right=16, bottom=48), TERMINAL.title_bar,
              taskbar_button(TERMINAL), taskbar_button(SYSTEM)),
        drag(681, 140, 601, 140),               # Welcome's left edge, 80 to the left
        check("welcome-resized-edge", WELCOME.resized(left=80)),
        drag(1005, 193, 700, 70),               # Welcome's bottom right corner, too far
        # 324x130 content, as it opens: its smallest
        check("welcome-min-size", WELCOME.resized(left=80)),
        drag(681, 300, 990, 300),               # System's left edge, far to the right
        # 300 wide: System moved 16 to the right, off the strip on its left.
        check("system-min-width-left-edge", SYSTEM.moved(16, 0).resized(bottom=48),
              Region(SYSTEM.x, SYSTEM.y, 16, SYSTEM.h + 48)),
        drag(601, 140, 200, 140),               # Welcome's left edge, 400 to the left
        drag(400, 52, 1000, 52),                # its title bar, 600 to the right: to x 800
        drag(801, 140, 1023, 140),              # its left edge, to the screen's right edge
        # From x 800 on: 60 px of title bar stay on screen, and nothing where it was, from x 199.
        check("welcome-left-edge-at-screen-edge", WELCOME.resized(left=481, right=20).on_screen()),
    ],
    # A window held at the screen's left edge keeps 60 px of title bar beside its
    # buttons, whether its title bar is dragged there or its right edge.
    "left-edge": [
        plain_terminal(),
        drag(681, 140, 281, 140),               # Welcome's left edge, 400 to the left
        drag(900, 52, 0, 52),                   # its title bar, past the screen's left edge
        # It stops at x -606: 122 px stay on screen, and nothing where it was.
        check("welcome-dragged-left-edge", WELCOME_AT_LEFT_EDGE.on_screen(),
              WELCOME.resized(left=400)),
        drag(120, 140, 520, 140),               # its right edge, 400 to the right
        drag(520, 194, 0, 294),                 # its bottom right corner, past the left edge
        # The right edge stops at x 122 again; 100 taller.
        check("welcome-resized-left-edge",
              WELCOME_AT_LEFT_EDGE.resized(right=400, bottom=100).on_screen()),
    ],
    # Title-bar buttons under the mouse and held down. The action runs on the release,
    # and only over the button.
    "title-buttons": [
        *OPEN_SYSTEM,
        click(TERMINAL.title_bar),              # takes the focus back
        move(SYSTEM.close),                     # close of a window without the focus
        check("close-hover", SYSTEM.title_bar),
        move(TERMINAL.minimize),                # minimize of the focused window
        check("minimize-hover", TERMINAL.title_bar, SYSTEM.title_bar),
        press(SYSTEM.maximize),                 # raises System, holds maximize down
        check("maximize-pressed", TERMINAL.title_bar, SYSTEM.title_bar, taskbar_button(TERMINAL),
              taskbar_button(SYSTEM)),
        move(880, 292),
        release(),                              # let go elsewhere: nothing happens
        check("maximize-released-elsewhere", SYSTEM),
    ],
    # The Terminal's close button only hides it: the shell keeps running in it. It leaves
    # the taskbar like the others, and the start menu shows it again.
    "terminal-close": [
        plain_terminal(),
        click(TERMINAL.close),
        # The next window, Welcome, gets the focus.
        check("terminal-closed", TERMINAL, WELCOME.title_bar, TASKBAR),
        click(START_BUTTON),
        click(menu_row(TERMINAL)),
        check("terminal-reopened", TERMINAL, WELCOME.title_bar, TASKBAR),
    ],
    # A command that takes long. The desktop goes on meanwhile: the start menu, a new window, a
    # dragged one. The Terminal has no prompt then, and names the command in its title bar. What
    # is typed shows and runs when the command is over.
    "busy-desktop": [
        plain_terminal(),
        keys("sleep 20000\n"),
        *OPEN_SYSTEM,
        drag(720, 52, 740, 452),                # Welcome, 20 to the right and 400 down
        check("busy-desktop", TERMINAL, SYSTEM, WELCOME, WELCOME.moved(20, 400).on_screen(),
              TASKBAR),
        click(TERMINAL.title_bar),
        keys("echo typed meanwhile\n"),
        check("busy-typed", TERMINAL),
        printed("\ntyped meanwhile\n> "),
        check("busy-over", TERMINAL),
    ],
    # Files while cp -r writes to the disk, which takes it 16 seconds (see DRIVES): something else
    # can be deleted, though files change all the time. What it copies cannot, nor can a file in the
    # unfinished copy, though that one is complete already, and Files says why. On the way there
    # each double click has to open a folder: Files reads the folder again every second, and a
    # double click in which it does that must not get lost. The next one waits until the folder is
    # on the screen, or it would do nothing. The Terminal's title bar shows that the
    # command still runs. When it is over, its source can be deleted.
    "busy-files": [
        plain_terminal(),
        serial("cp -r docs /disk/copy"),
        click(START_BUTTON),
        click(menu_row(FILES)),
        click(*files_row(2)),                   # notes.txt, below disk and docs
        click(*FILES_DELETE),
        pause(),
        click(*DELETE_YES),
        click(*FILES_DELETE),                   # docs, which is selected now
        pause(),
        click(*DELETE_YES),
        check("busy-files-kept", TERMINAL.title_bar, FILES),
        *[open_folder(0, 0.2)] * 7,             # disk/copy0.tmp/1/2/3/4/5
        click(*files_row(0)),                   # a.txt
        click(*FILES_DELETE),
        pause(),
        click(*DELETE_YES),
        check("busy-files-copy", TERMINAL.title_bar, FILES),
        *[click(*FILES_UP)] * 7,
        printed("cp -r docs /disk/copy\n> "),
        click(*files_row(1)),                   # docs
        click(*FILES_DELETE),
        pause(),
        click(*DELETE_YES),
        check("busy-files-over", TERMINAL.title_bar, FILES),
    ],
    # The Terminal is closed, opened, minimized and shown again while a command prints, and gets
    # another theme and another resolution. Scrolled back, it shows the oldest lines that are kept
    # in the end, and nothing is missing. The command is not over before the last two checks,
    # which the title bar shows.
    "busy-terminal": [
        shell("cp /long.txt /disk/long.txt"),
        plain_terminal(),
        serial("cat /disk/long.txt"),
        click(TERMINAL.close),
        check("busy-closed", TERMINAL, WELCOME.title_bar, TASKBAR),
        click(START_BUTTON),
        click(menu_row(TERMINAL)),
        check("busy-reopened", TERMINAL.title_bar, TASKBAR),
        click(TERMINAL.minimize),
        click(START_BUTTON),
        click(menu_row(SETTINGS)),
        click(*THEME_DARK),
        click(*PAGE_DISPLAY),
        click(*MODE_800),
        switched_to(SMALL),
        KEEP_WITH_KEYS,
        click(SMALL.low(taskbar_button(TERMINAL))),
        click(SMALL.low(taskbar_button(SETTINGS))),
        check("busy-800-dark", TERMINAL.title_bar, SETTINGS, on=SMALL),
        click(SETTINGS.close),
        key("pgup"),
        # On a slow computer it can take longer than guitest.TIMEOUT, which is for each step.
        *[printed(f"\nLine {number} ") for number in (10000, 20000, 30000)],
        printed("\nLine 40000 " + "-" * 69 + "\n> "),
        check("busy-scrolled-back", TERMINAL, on=SMALL),
        key("end"),
        check("busy-printed", TERMINAL, on=SMALL),
    ],
    # The lines that went past the top of the Terminal: with the keyboard, with the scrollbar, and
    # with output that comes meanwhile. The pointer waits below the window.
    "scrollback": [
        plain_terminal(),
        move(*BELOW_BAR),
        serial("cat /100.txt", until="Line 100 "),
        check("scrollback-end", TERMINAL),      # no scrollbar
        # Two pages back: 1, 2, 3, 2, 3, 2. A key that the shell gets instead goes to the end.
        key("pgup", "shift-pgup", "ctrl-pgup", "ctrl-pgdn", "pgup", "shift-pgdn"),
        check("scrollback-page-up", TERMINAL),
        key("esc"),                             # the shell prints nothing, but the end shows
        check("scrollback-end", TERMINAL, again=True),
        key("pgup", "pgup"),
        check("scrollback-text", TERMINAL_TEXT),
        # Output does not move what is in view, only the thumb. Neither does a click into the text.
        serial("cat /more.txt", until="More 100 "),
        click(300, 300),
        move(*BELOW_BAR),
        check("scrollback-text", TERMINAL_TEXT, again=True),
        check("scrollback-output", TERMINAL_BAR),
        key("pgdn"),
        check("scrollback-page-down", TERMINAL),
        press(TERMINAL_BAR_X, 200),             # the thumb
        move(*BELOW_BAR),
        check("scrollback-held-at-end", TERMINAL),  # the scrollbar stays while it is held
        move(TERMINAL_BAR_X, 350),
        release(),
        check("scrollback-dragged", TERMINAL),
        click(TERMINAL_BAR_X, 100),             # the track above the thumb
        check("scrollback-track", TERMINAL),
        drag(TERMINAL_BAR_X, 310, *BELOW_BAR),
        check("scrollback-let-go", TERMINAL),   # at the end, so no scrollbar
        key("pgup"),
        keys("x"),                              # goes to the shell, so the end shows
        check("scrollback-typed", TERMINAL),
        key("backspace"),
        key(*["pgup"] * 10),                    # as far as it goes
        check("scrollback-first-line", TERMINAL),
        # More lines than are kept: the first ones are gone, and the oldest that is left shows.
        serial("cat /1100.txt", until="Line 1100 "),
        serial("theme dark"),
        move(TERMINAL_BAR_X, 80),               # the thumb, under the pointer
        check("scrollback-oldest-dark", TERMINAL),
        serial("clear"),
        check("scrollback-cleared-dark", TERMINAL),
        key("pgup"),                            # nothing to go back to
        check("scrollback-cleared-dark", TERMINAL, again=True),
    ],
    # The start button and its menu, with the mouse: the button hovered and held down, the
    # menu open with a row under the mouse, a press outside the menu, which only closes it,
    # and an app launched, closed and launched again.
    "start-menu": [
        plain_terminal(),
        move(START_BUTTON),
        check("start-hover", START_BUTTON),
        press(START_BUTTON),
        check("start-pressed", START_BUTTON),
        release(),
        check("start-menu", screen(TERMINAL)),  # open above the start button
        move(menu_row(SYSTEM)),
        # The row under the mouse is selected.
        check("start-menu-hover", menu_row(TERMINAL), menu_row(SYSTEM)),
        click(WELCOME.close),                   # closes the menu; Welcome stays open
        check("start-menu-closed", CLOSED_START_MENU, START_BUTTON, WELCOME),
        click(START_BUTTON),
        click(menu_row(WIDGETS)),
        # Widgets opens, with a taskbar button, and the menu closes. Welcome's close button, which
        # the pointer left for the start button, is plain again.
        check("start-menu-launched", WIDGETS, TERMINAL.title_bar, WELCOME.title_bar,
              CLOSED_START_MENU, START_BUTTON, taskbar_button(TERMINAL), taskbar_button(WIDGETS)),
        click(WIDGETS.close),
        # It closes, button and all.
        check("start-menu-app-closed", WIDGETS, TERMINAL.title_bar, TASKBAR),
        click(START_BUTTON),
        click(menu_row(WIDGETS)),
        move(226, 268),                         # OK, hovered
        move(menu_row(WIDGETS)),                # out of the window: OK is plain again
        check("start-menu-relaunched", WIDGETS, taskbar_button(WIDGETS)),
    ],
    # The start menu with the keyboard: the arrows, Escape, End and Enter, which raises an
    # app that is open already, then the menu in the dark theme.
    "start-menu-keys": [
        click(START_BUTTON),
        key("down", "down"),                    # Terminal, then Files
        check("start-menu-keys", START_BUTTON, menu_row(TERMINAL), menu_row(FILES)),
        key("esc"),
        # Closed; the start button is hovered again.
        check("start-menu-escape", CLOSED_START_MENU, START_BUTTON),
        click(START_BUTTON),
        key("end", "up", "up", "ret"),          # Settings, Widgets, then Welcome: raised
        check("start-menu-enter", WELCOME, TERMINAL.title_bar, CLOSED_START_MENU, START_BUTTON,
              taskbar_button(TERMINAL), taskbar_button(WELCOME)),
        serial("theme dark"),
        click(START_BUTTON),
        key("shift-home"),                      # Terminal, as without Shift
        check("start-menu-dark", START_MENU, START_BUTTON),
    ],
    # The start menu's shortcuts, from a fresh boot and without the mouse. The Windows key opens
    # the menu, with the first row selected, and closes it; with another key pressed before it
    # is let go it does nothing. Ctrl+Esc does the same as the key, and an app opens. Then the
    # menu over a focused text field, which gets none of the keys, and Enter on the first row,
    # the Terminal: the command typed there runs, so nothing was left on the shell's line.
    "start-menu-shortcut": [
        plain_terminal(),
        key("meta_l-down"),                     # not a shortcut: the menu stays closed
        key("meta_l"),
        # Open, with the Terminal selected.
        check("start-menu-shortcut", START_BUTTON, menu_row(TERMINAL), menu_row(SYSTEM)),
        key("meta_r"),
        check("start-menu-shortcut-closed", CLOSED_START_MENU, START_BUTTON),  # closed again
        key("ctrl-esc"),
        key(*["down"] * 5, "ret"),              # Files, Text Editor, ... Widgets: opened
        key("tab"),                             # OK, the first widget
        key("shift-tab", "shift-tab", "shift-tab", "shift-tab"),  # round to the text field
        keys("hi"),
        key("ctrl_r-esc"),                      # with the right Ctrl
        keys("x"),                              # goes nowhere: the menu has the keyboard
        key("ctrl-esc"),                        # closes it
        key("meta_l", "esc"),                   # opens and closes it
        # Widgets, with "hi" in the field
        check("start-menu-shortcut-launched", WIDGETS, CLOSED_START_MENU, START_BUTTON),
        key("meta_l"),
        hold_key("ret"),                        # Terminal: raised, and it gets no Enter
        keys("theme dark\n"),
        check("start-menu-shortcut-terminal", TERMINAL, CLOSED_START_MENU, START_BUTTON),
    ],
    # The Windows key while the Terminal is dragged by its title bar: opening the menu ends the
    # drag. The button is let go over a row that it did not go down on, which launches nothing,
    # and once the menu is closed the Terminal does not follow the pointer again.
    "start-menu-shortcut-drag": [
        press(300, 52),                         # Terminal's title bar
        move(337, 75),                          # 37 right, 23 down
        # Waits for the drag: on a busy machine the key could overtake the mouse.
        check("start-menu-shortcut-dragged", TERMINAL_DRAGGED.title_bar),
        key("meta_l"),
        move(menu_row(SYSTEM)),                 # still held
        release(),
        check("start-menu-shortcut-drag",       # open, System selected; the Terminal stayed
              START_BUTTON, menu_row(TERMINAL), menu_row(SYSTEM), TERMINAL_DRAGGED.title_bar),
        key("meta_l"),
        move(500, 600),                         # over the desktop
        check("start-menu-shortcut-drag-ended", CLOSED_START_MENU, START_BUTTON,
              TERMINAL_DRAGGED.title_bar),
    ],
    # An app launched from the start menu whose window comes up under the pointer: the
    # Terminal, dragged so that its minimize button is on the menu's Terminal row, then
    # minimized and launched from that row. The button is hovered at once, with no move.
    "start-menu-launch-hover": [
        drag(600, 52, 600 + ON_ITS_ROW.x - TERMINAL.x, 52 + ON_ITS_ROW.y - TERMINAL.y),
        click(ON_ITS_ROW.minimize),             # minimizes the Terminal
        click(START_BUTTON),
        click(ON_ITS_ROW.minimize),             # the Terminal row
        check("start-menu-launch-hover", ON_ITS_ROW.title_bar.on_screen(), WELCOME.title_bar,
              taskbar_button(TERMINAL), taskbar_button(WELCOME)),
    ],
    # The dark theme, typed into the Terminal, which has the focus after boot. The check waits
    # for it before the mouse opens System.
    "dark": [
        plain_terminal(),
        keys("theme dark\n"),
        check("theme-dark", screen(TERMINAL)),
        *OPEN_SYSTEM,
        click(TERMINAL.title_bar),
        move(SYSTEM.minimize),                  # a button without the focus, hovered
        check("theme-dark-hover", SYSTEM.title_bar),
    ],
    # A non-blue accent.
    "accent": [
        serial("accent orange"),
        check("accent-orange", TERMINAL.title_bar, WELCOME, START_BUTTON, taskbar_button(TERMINAL)),
    ],
    # The wallpapers other than the default horizon, in the light theme and then the dark.
    "wallpaper": [
        serial("wallpaper dusk"),
        check("wallpaper-dusk", *BACKDROP),
        serial("wallpaper lagoon"),
        check("wallpaper-lagoon", *BACKDROP),
        serial("wallpaper blueprint"),
        check("wallpaper-blueprint", *BACKDROP),
        serial("theme dark"),
        check("wallpaper-blueprint-dark", *BACKDROP),
        serial("wallpaper pegboard"),
        check("wallpaper-pegboard-dark", *BACKDROP),
        serial("wallpaper slate"),
        check("wallpaper-slate-dark", *BACKDROP),
        # A pattern repainted in parts: the strips a dragged window uncovers must line
        # up with the rest of the desktop.
        serial("wallpaper blueprint"),
        drag(300, 52, 337, 75),                 # Terminal's title bar, 37 right, 23 down
        check("wallpaper-blueprint-dragged",    # from the screen's edges to the window
              Region(0, 0, TERMINAL_DRAGGED.x, WINDOWS_END),
              Region(0, 0, TERMINAL.x + TERMINAL.w, TERMINAL_DRAGGED.y)),
    ],
    # The Widgets window, driven with the mouse: every kind of widget changed, a click that
    # changes nothing, a button held down and let go of elsewhere, which is not a click, and
    # everything disabled, where clicks and drags do nothing, in the light theme and then the
    # dark one.
    "widgets-mouse": [
        plain_terminal(),
        *OPEN_SYSTEM,                           # to be under it, as the Terminal is
        click(START_BUTTON),
        click(menu_row(WIDGETS)),
        check("widgets", WIDGETS),              # the window as it opens
        click(430, 312),                        # radio group: Large
        click(622, 368),                        # segmented control: Month
        click(194, 324),                        # Show seconds: off, on its box
        click(260, 348),                        # Snap to edges: on, on its text
        drag(502, 424, 546, 424),               # the slider's thumb from 4 to 9, with ...
        drag(546, 424, 590, 424),               # ... another press on the way
        click(622, 368),                        # the chosen segment again: no change
        move(590, 424),                         # back to where the drag left the pointer
        check("widgets-mouse", WIDGETS),        # the status line still shows the slider
        press(226, 268),                        # OK, held down
        check("widgets-pressed", WIDGETS),
        move(226, 300),                         # off the button, still held
        release(),
        check("widgets-released-outside", WIDGETS),  # no click: the status line stays
        click(194, 372),                        # Disable controls
        check("widgets-disabled", WIDGETS),
        click(430, 264),                        # disabled: Small
        click(226, 268),                        # disabled: OK
        drag(590, 424, 450, 424),               # disabled: the slider
        click(194, 324),                        # disabled: Show seconds
        move(194, 372),                         # back on Disable controls, as before
        serial("theme dark"),                   # nothing above may have changed
        check("widgets-disabled-dark", screen(TERMINAL)),
        click(194, 372),                        # Disable controls again
        press(314, 268),                        # Cancel, held down
        check("widgets-pressed-dark", WIDGETS),
        release(),
        check("widgets-clicked-dark", WIDGETS),
        press(314, 268),                        # and again, without moving the mouse
        check("widgets-pressed-again-dark", WIDGETS_CANCEL),
    ],
    # The Widgets window, driven with the keyboard: Tab and Shift+Tab move the focus round,
    # the arrows, End and Space change the focused widget, and Enter runs the primary
    # button from a checkbox.
    "widgets-keys": [
        plain_terminal(),
        serial("widgets", until="Opened the Widgets window."),
        key("tab"),                             # OK, the first widget
        check("widgets-focus-ok", WIDGETS, TERMINAL.title_bar, taskbar_button(TERMINAL),
              taskbar_button(WIDGETS)),
        key("shift-tab"),                       # round to the swatches, the last
        key("shift-tab", "shift-tab", "shift-tab", "shift-tab"),  # scrollbar, list, text, slider
        key("right", "right", "end"),           # 4, 5, 6, then 10
        check("widgets-focus-slider", WIDGETS),
        key("shift-tab", "shift-right"),        # segmented control: Week, as without Shift
        key("shift-tab", "ctrl-down"),          # radio group: Large, as without Ctrl
        key("shift-tab", "shift-tab"),
        hold_key("spc"),                        # Snap to edges: on, and its repeats do nothing
        check("widgets-keys", WIDGETS),
        key("ret"),                             # OK, the primary button
        check("widgets-enter", screen(TERMINAL)),
        serial("theme dark"),
        check("widgets-keys-dark", WIDGETS),
    ],
    # The Widgets window's text field: a click puts the caret there, typing inserts at the
    # caret, Backspace and Delete remove a character, and the arrows, Home and End move the
    # caret. Text longer than the field scrolls, and the field takes at most 40 characters.
    # Enter submits the text, and the gallery then empties the buffer behind the field's back,
    # with the caret at the end of the old text: the field must draw and edit it safely.
    "widgets-text": [
        serial("widgets", until="Opened the Widgets window."),
        click(300, 428),                        # the empty field: the caret at its start
        check("widgets-text-focused", WIDGETS),  # at once, before any key
        keys("hello world"),                    # a space, not a click of anything
        check("widgets-text-typed", WIDGETS),
        key(*["left"] * 5, "backspace"),        # the space before "world"
        keys(", "),                             # "hello, world"
        key("home", "delete"),                  # "ello, world"
        keys("H"),                              # "Hello, world", the caret after the H
        check("widgets-text-edited", WIDGETS),
        click(233, 428),                        # between "Hello" and ","
        keys(" there"),                         # "Hello there, world"
        check("widgets-text-clicked", WIDGETS),
        key("end"),
        keys(" and goodbye to all of that"),    # " that" goes past 40 characters
        check("widgets-text-full", WIDGETS),    # scrolled: the end and the caret show
        key("home"),                            # scrolled back to the start
        serial("theme dark"),
        check("widgets-text-home-dark", WIDGETS),
        key("end"),                             # the caret at 40, scrolled by 14
        key("ret"),                             # submits the text, then the buffer is emptied
        check("widgets-text-submitted-dark", WIDGETS),  # the placeholder, the caret at the start
        key("backspace"),                       # with the old caret, out of bounds
        keys("ok"),
        check("widgets-text-retyped-dark", WIDGETS),
    ],
    # The Widgets window's list and scrollbars: a click and the arrow keys choose an item, and
    # the list scrolls to show it; the scrollbar's track pages and its thumb drags. Then the
    # scrollbar on its own, with the mouse and the keys.
    "widgets-list": [
        serial("widgets", until="Opened the Widgets window."),
        click(720, 307),                        # the list's third row: March
        move(720, 347),                         # May, under the pointer
        check("widgets-list-clicked", WIDGETS),
        key("down", "down", "down", "down"),    # July, past the last row: the list scrolls
        check("widgets-list-keys", WIDGETS),    # the list's border shows the focus
        key("end", "up"),                       # December, then November
        click(835, 265),                        # the track above the thumb: a page up
        move(835, 270),                         # the thumb, at the top now, under the pointer
        check("widgets-list-paged", WIDGETS),   # November out of view, still chosen
        press(835, 280),                        # the thumb
        move(835, 309),                         # dragged 29 px down: April at the top
        check("widgets-list-dragging", WIDGETS),
        release(),
        key("down"),                            # December: scrolled back into view
        check("widgets-list-scrolled-back", WIDGETS),
        key("ret"),                             # opens it: the list takes Enter, not OK
        check("widgets-list-opened", WIDGETS),
        click(872, 360),                        # the scrollbar's track below its thumb: 0 to 5
        click(872, 370),                        # 5 to 10
        check("widgets-scrollbar-paged", WIDGETS),
        drag(872, 330, 872, 313),               # its thumb, 17 px up: 7
        check("widgets-scrollbar-dragged", WIDGETS),
        key("down", "end", "down"),             # 8, then 15, the last
        serial("theme dark"),
        check("widgets-scrollbar-keys-dark", WIDGETS),
    ],
    # The Widgets window's swatches, chosen with the mouse and the keys.
    "widgets-swatches": [
        serial("widgets", until="Opened the Widgets window."),
        click(718, 428),                        # teal
        move(750, 428),                         # green, under the pointer
        check("widgets-swatch-clicked", WIDGETS),
        press(782, 428),                        # purple, held down
        move(782, 470),
        move(782, 428),                         # off it and back, still held
        check("widgets-swatch-pressed", WIDGETS),
        move(782, 470),                         # off it
        release(),                              # not a click: teal stays
        key("right"),                           # green, with the focus ring
        check("widgets-swatch-keys", WIDGETS),
        key("end", "right", "left"),            # pink, which is the last, then orange
        serial("theme dark"),
        check("widgets-swatch-keys-dark", WIDGETS),
    ],
    # The Settings window, driven with the mouse: opened from the start menu, then the theme,
    # the accent, the wallpaper, the clock format and the mouse speed changed, each of which
    # applies at once. The speed comes last: the runner's moves assume the default speed.
    "settings-mouse": [
        plain_terminal(),
        *OPEN_SYSTEM,
        click(START_BUTTON),
        click(menu_row(SETTINGS)),
        check("settings", SETTINGS),            # light, blue, the Appearance page
        click(*THEME_DARK),
        check("settings-dark", screen(SYSTEM)),
        click(*SWATCH_PURPLE),
        # The accent, and its name beside the swatches.
        check("settings-purple", SETTINGS, taskbar_button(SETTINGS, [*OPEN_AT_BOOT, SYSTEM])),
        click(*PAGE_WALLPAPER),
        click(*WALLPAPER_LAGOON),
        check("settings-wallpaper", SETTINGS_ON_DESKTOP),  # the desktop and the preview lagoon
        click(*PAGE_CLOCK),
        click(*FORMAT_12H),
        # The taskbar's clock, which is wider, and System's.
        check("settings-clock-12h", SETTINGS, CLOCK_12H, SYSTEM),
        click(*PAGE_MOUSE),
        click(*SPEED_8),                        # the thumb jumps to 8 on the press
        check("settings-speed", SETTINGS),
    ],
    # Every setting is another one than the default when QEMU is killed, a second after the last
    # change. The desktop then starts as it was. Then the file's line for the accent is damaged:
    # the accent alone is the default again. At last the file is removed, with the keyboard alone
    # and right after a start, as somebody would who cannot see the screen.
    "settings-saved": [
        key("meta_l", "end", "ret"),            # Settings, the last row
        key("tab", "down", "down", "tab", "home"),  # Display, and the smallest resolution
        switched_to(SMALL),
        KEEP_WITH_KEYS,
        click(SETTINGS.close),
        move(SMALL.w // 2, SMALL.h // 2),       # where the pointer is after a start
        shell("theme dark", "accent purple", "wallpaper lagoon", "clock 12", "mouse 8"),
        plain_terminal(),
        check("settings-saved", screen(on=SMALL), on=SMALL),
        restart(on=SMALL),
        plain_terminal(),
        check("settings-saved", screen(on=SMALL), on=SMALL, again=True),
        restart(on=SMALL, damage=[(b"accent=purple", b"accent=\xff\0\r\n=#")]),
        plain_terminal(),
        key("meta_l", "end", "ret"),
        key("tab", "down", "down", "down"),     # Mouse: the speed, and where it is saved
        check("settings-saved-damaged", screen(on=SMALL), on=SMALL),
        restart(on=SMALL),
        keys("rm /disk/settings.txt\n"),
        pause(),
        restart(),
        plain_terminal(),
        check("settings-saved-removed", screen()),
    ],
    # The Settings window with the keyboard: opened from the start menu with End and Enter,
    # then Tab, Shift+Tab and the arrows through the pages and their controls. Then the
    # pointer at the fastest speed, and at the slowest, which the shell sets while the window
    # follows, moves twice and a fifth as far as the mouse.
    "settings-keys": [
        click(START_BUTTON),
        key("end", "ret"),                      # Settings, the last row
        key("tab", "down"),                     # the list of pages: Wallpaper
        check("settings-keys-pages", SETTINGS),
        key("tab", "down", "down", "down"),     # the wallpapers: blueprint
        check("settings-keys-wallpaper", SETTINGS),
        key("shift-tab", "up"),                 # the pages: Appearance
        key("tab", "right"),                    # the theme: Dark
        key("tab", "end", "left"),              # the swatches: pink, then orange
        check("settings-keys-appearance-dark", SETTINGS),
        key("shift-tab", "shift-tab", "end"),   # the pages: Clock
        key("tab", "right"),                    # 12-hour
        check("settings-keys-clock", SETTINGS, CLOCK_12H),
        key("shift-tab", "up"),                 # the pages: Mouse
        key("tab", "end"),                      # the slider: 10, twice the default
        check("settings-keys-speed", SETTINGS),
        nudge(100, -100),                       # from the start button at (60, 752) ...
        nudge(100, -100),                       # ... 400 right and 400 up: to (460, 352)
        check("settings-pointer-fast", SETTINGS, START_BUTTON),  # which is plain again
        serial("mouse 1", until="Mouse speed: 1"),
        nudge(25, 0),                           # a fifth of 25: to (465, 352)
        check("settings-pointer-slow", SETTINGS),  # the slider and its value follow
        serial("mouse 5", until="Mouse speed: 5"),
    ],
    # The shell changes the settings while the Settings window is open, and the window
    # follows: the theme and the accent, the wallpaper, the mouse speed and the clock format,
    # each on its page. Then the window closes on its Wallpaper page and the wallpaper
    # changes: a listener left behind would repaint the preview through the freed window.
    "settings-shell": [
        *OPEN_SYSTEM,
        click(START_BUTTON),
        click(menu_row(SETTINGS)),
        serial("theme dark", until="Theme: dark"),
        serial("accent green", until="Theme: dark, accent green"),
        check("settings-shell-appearance", SETTINGS),  # Dark chosen, green checked and named
        click(*PAGE_WALLPAPER),
        serial("wallpaper pegboard", until="Wallpaper: pegboard"),
        check("settings-shell-wallpaper", SETTINGS),  # the list and the preview
        click(*PAGE_MOUSE),
        serial("mouse 8", until="Mouse speed: 8"),
        check("settings-shell-speed", SETTINGS),
        serial("mouse 5", until="Mouse speed: 5"),  # back before the next move
        click(*PAGE_CLOCK),
        serial("clock 12", until="Clock: 12-hour"),
        check("settings-shell-clock-12h", SETTINGS, CLOCK_12H),
        serial("clock 24", until="Clock: 24-hour"),
        # The taskbar as it was, and no AM or PM left in System, beside Settings
        check("settings-shell-clock-24h", SETTINGS, SYSTEM, TASKBAR),
        click(*PAGE_WALLPAPER),
        click(SETTINGS.close),
        serial("wallpaper dusk", until="Wallpaper: dusk"),
        serial("clear"),                        # only the prompt, above where the window was
        check("settings-closed", SETTINGS, SYSTEM.title_bar, TASKBAR),
    ],
    # The Files window with the mouse: folders first and names in order whatever their case, a
    # click that only selects, a double click on an image, which no app opens yet, and on a
    # folder, a name too long for its row, and the way back up, with the folder selected.
    "files-mouse": [
        shell("mkdir docs Music docs/old", "touch zebra.png Apple.txt banana.md docs/todo.txt",
              "touch docs/minutes-of-the-meeting-about-names-that-are-too-long-for-a-row.txt"),
        click(START_BUTTON),
        click(menu_row(FILES)),
        check("files", FILES),
        click(*files_row(1)),                   # Music
        move(*files_row(3)),                    # banana.md, under the pointer
        check("files-clicked", FILES),
        double_click(*files_row(4)),            # zebra.png
        check("files-no-app", FILES),
        double_click(*files_row(0)),            # docs
        check("files-folder", FILES),
        click(*files_row(2)),                   # todo.txt
        click(*FILES_UP),
        check("files-up", FILES),
        # A double click, with another folder in the list at its second press, only selects
        open_folder(0),                         # docs
        click(*files_row(0)),                   # old, in docs
        pause(0.1),
        key("backspace"),
        pause(0.1),
        click(*files_row(0)),                   # docs again
        check("files-list-changed", FILES),
    ],
    # The Files window with the keyboard only: into an empty folder and back up, a path typed
    # into the path field, one that does not exist, and Escape, which brings back the old one.
    "files-keys": [
        shell("mkdir docs docs/old docs/old/deep music", "touch notes.txt"),
        key("meta_l", "down", "ret"),           # Files, the second row
        key("end", "up", "ret"),                # notes.txt, then music: opened
        check("files-keys-empty", FILES),
        key("backspace"),
        check("files-keys-up", FILES),          # music selected
        key("tab"),                             # the path: Up is disabled in /
        keys("docs/../docs//old\n"),
        check("files-keys-path", FILES),        # /docs/old, and the list has the focus
        key("tab", "tab"),                      # Up, then the path
        keys("er\n"),
        check("files-keys-bad-path", FILES),    # says so, and stays in /docs/old
        # A click that takes the focus from the path, below the list: it does not go up now
        hold_key("backspace", meanwhile=click(500, 492)),
        key("esc", "down"),                     # the old path; Down shows the focus again
        serial("theme dark"),
        check("files-keys-escape-dark", FILES),
    ],
    # New folder and Rename in the Files window: the question in place of the buttons, also when
    # Space is held down to ask it, the new folder selected where its name belongs, a name that
    # exists, which is refused, another one that is not, and Escape.
    "files-names": [
        shell("mkdir docs music", "touch notes.txt todo.txt"),
        click(START_BUTTON),
        click(menu_row(FILES)),
        click(*FILES_NEW_FOLDER),
        check("files-new-folder", FILES),       # no name yet: Create is disabled
        key("esc", "shift-tab", "shift-tab", "shift-tab"),  # from the list to New folder
        hold_key("spc"),                        # asks again, and puts no spaces into the name
        keys("Lists"),
        check("files-new-folder-typed", FILES),
        hold_key("ret"),                        # creates it, but does not open it as well
        check("files-new-folder-created", FILES),
        click(*files_row(3)),                   # notes.txt
        click(*FILES_RENAME),
        key(*["backspace"] * 9),
        keys("todo.txt\n"),
        check("files-rename-exists", FILES),    # the question stays
        key("home"),
        keys("a "),
        key("ret"),
        check("files-renamed", FILES),          # "a todo.txt", and todo.txt is still there
        click(*FILES_RENAME),
        serial("theme dark"),
        check("files-rename-dark", FILES),
        key("x", "esc"),
        check("files-rename-escaped-dark", FILES),
    ],
    # Delete in the Files window: the question with the number of items at any depth, Enter,
    # which cancels, clicks that count although something else came just before, a folder that
    # changes while the question is open, which asks again, and then the answer, with the mouse
    # and with the keys.
    "files-delete": [
        shell("mkdir docs docs/old docs/old/deep", "touch docs/a docs/old/b notes.txt"),
        click(START_BUTTON),
        click(menu_row(FILES)),
        key("delete"),
        check("files-delete", FILES),           # 4 items; Cancel has the focus
        key("ret"),
        check("files-delete-cancelled", FILES),
        # Quick clicks that count: on a row right after Escape, and on Cancel at once
        click(*files_row(1)),                   # notes.txt
        hold_key("delete", 0),
        hold_key("esc", 0),
        click(*files_row(0)),                   # docs
        click(*FILES_DELETE),
        click(*DELETE_NO),
        check("files-delete-quick-clicks", FILES),  # docs is selected, and nothing is asked
        click(506, 226),                        # just below Delete, and then on it
        click(506, 222),
        shell("touch docs/old/deep/c"),
        pause(),
        click(*DELETE_YES),
        check("files-delete-changed", FILES),   # nothing is gone, and it asks about 5
        click(*DELETE_YES),
        check("files-deleted", FILES),          # notes.txt is left, and selected
        key("delete"),
        serial("theme dark"),
        check("files-delete-dark", FILES),
        key("shift-tab", "ret"),                # Delete
        check("files-deleted-last-dark", FILES),
    ],
    # Delete removes only what its question said, and each question needs an answer of its own.
    # The shell changes the folder while the question is open: then three quick clicks ask again
    # once, other contents with the same number of items ask again too, and a button that was held
    # when the question changed does not answer it. Enter held down deletes once, and its repeats
    # do not open what is selected next. Nor does the second press of a double click on Delete
    # reach the button that is there afterwards.
    "files-delete-asks": [
        shell("mkdir docs music", "touch docs/a notes.txt"),
        click(START_BUTTON),
        click(menu_row(FILES)),
        key("delete"),                          # docs, with 1 item
        shell("touch docs/new1 docs/new2"),
        pause(),
        click(*DELETE_YES),
        double_click(*DELETE_YES),
        check("files-delete-many-clicks", FILES),  # nothing is gone, and it asks about 3
        shell("rm docs/a", "touch docs/precious"),
        click(*DELETE_YES),
        check("files-delete-same-count", FILES),  # 3 again, but others: it asks again
        shell("rm docs/precious"),
        press(*DELETE_YES),
        hold_key("ret"),                        # on Delete too: it asks about 2, and the
        release(),                              # repeats do not press Cancel
        check("files-delete-held-button", FILES),
        key("shift-tab"),                       # Delete
        hold_key("ret"),
        check("files-delete-held-enter", FILES),  # docs is gone; still in /, with music selected
        click(*FILES_DELETE),
        pause(),
        double_click(*DELETE_YES),
        check("files-delete-double-click", FILES),  # notes.txt is left, and nothing is asked
    ],
    # The same for a file, when the shell puts something else with its name in its place: a longer
    # file, and an empty folder.
    "files-delete-replaced": [
        click(START_BUTTON),
        click(menu_row(FILES)),
        click(*files_row(0)),                   # a.txt
        key("delete"),
        shell("mv b.txt a.txt"),
        pause(),
        click(*DELETE_YES),
        check("files-delete-longer", FILES),    # the longer one is there, and it asks again
        key("esc"),
        pause(),                                # for the list, which b.txt leaves
        click(*files_row(1)),                   # c75485.txt
        key("delete"),
        shell("rm c75485.txt", "mkdir c75485.txt"),
        pause(),
        click(*DELETE_YES),
        check("files-delete-other-type", FILES),    # it asks about the folder
    ],
    # The shell changes the folder that the Files window shows: the selected file stays in its
    # row while others go and come, and when the folder itself goes, the window shows the one
    # above. In the end the number of entries stays the same, but first one gets another name, and
    # then a file is in the place of a folder. Each time the list has new items: the row under the
    # pointer is not lit any more, and a double click that began before would open nothing.
    "files-follow": [
        shell("mkdir docs music", "touch x y", "cd docs",
              "touch a1 a2 a3 a4 a5 a6 a7 a8 a9 b1 b2 b3 b4 b5 b6 b7", "cd .."),
        click(START_BUTTON),
        click(menu_row(FILES)),
        key("ret", "end", "up", "up"),          # docs, then b5: scrolled to the end
        check("files-follow-scrolled", FILES),
        shell("rm docs/a3 docs/b3", "touch docs/c1"),
        check("files-follow", FILES),
        shell("rm -r docs"),
        check("files-follow-removed", FILES),   # says that /docs is gone
        key("end"),                             # y, and not one of those that change
        move(*files_row(1)),
        shell("mv x w"),
        check("files-follow-renamed", FILES),
        move(*files_row(0)),
        shell("rm -r music", "touch music"),
        check("files-follow-other-type", FILES),
    ],
    # The Files window in other sizes: maximized, the smallest with a question in it, and in
    # the dark theme, where the whole screen is repainted.
    "files-resize": [
        plain_terminal(),
        shell("mkdir docs music", "touch a1 a2 a3 a4 a5 a6 a7 a8 a9 b1 b2 b3 b4 b5 b6 b7"),
        plain_terminal(),
        click(START_BUTTON),
        click(menu_row(FILES)),
        click(FILES.maximize),
        check("files-maximized", MAXIMIZED),
        click(MAXIMIZED.maximize),
        key("end"),                             # b7, the last row
        # Its bottom right corner, too far: 440x176 content, its smallest
        drag(FILES.x + FILES.w - 2, FILES.y + FILES.h - 2, 400, 200),
        check("files-min-size", FILES),         # and what it covered
        click(*FILES_DELETE),
        check("files-min-size-delete", FILES.resized(right=-80, bottom=-180)),
        serial("theme dark"),
        check("files-min-size-dark", screen(TERMINAL)),
    ],
    # The Text Editor from the start menu, with an empty text: typing with a Tab and empty lines,
    # a selection with Shift, cut and pasted, Backspace and Delete, and Ctrl+S, which asks for a
    # name; one in a folder that does not exist, which is refused, and one that is saved.
    "editor-new": [
        click(START_BUTTON),
        click(menu_row(EDITOR)),
        check("editor", EDITOR, TERMINAL.title_bar, taskbar_button(TERMINAL),
              taskbar_button(EDITOR), CLOSED_START_MENU, START_BUTTON),
        keys("One, two\n"),
        key("tab"),
        keys("three\n\nfour"),
        key("shift-up", "shift-up", "shift-home"),  # past the empty line, and the Tab as well
        check("editor-selected", EDITOR),
        key("ctrl-x", "ctrl-home", "ctrl-v"),
        keys("five"),
        key("left", "left", "delete", "backspace"),  # "fe"
        check("editor-edited", EDITOR),
        click(EDITOR.close),
        check("editor-new-unsaved", EDITOR),    # a text without a file is not lost either
        key("esc"),
        move(menu_row(EDITOR)),                 # off the close button
        key("ctrl-s"),
        check("editor-save-as", EDITOR),        # no name yet: Save is disabled
        keys("none/a.txt\n"),
        check("editor-save-refused", EDITOR),   # says why, and the name can be changed
        key("home", *["right"] * 6, *["backspace"] * 5),
        hold_key("ret"),                        # saves, and adds no lines to the text after it
        check("editor-saved", EDITOR),
        holds("/a.txt", b"\tthree\n\nfourfeOne, two\n"),
        keys("x"),
        # Held down, Ctrl+S saves once. The shell changes the file after that, and the repeats
        # neither ask nor overwrite it.
        hold_key("s", meanwhile=serial("cp b.txt a.txt"), ctrl=True),
        check("editor-held-save", EDITOR),
        holds("/a.txt", b"Another file\n"),
    ],
    # Moving in a text that is longer and wider than the window: Page Down, End, which scrolls to
    # the right, Ctrl+End and Ctrl+Home, and a selection with Shift+Page Up over the edge.
    "editor-keys": [
        *OPEN_FIRST_FILE,
        check("editor-opened", EDITOR, *FILES_BEHIND),
        key("down", "down", "end", "pgdn"),     # line 3, then 23: the same row
        check("editor-page-down", EDITOR),
        key("down", "down", "down", "down", "down", "end"),  # line 28 is a long one
        check("editor-scrolled-right", EDITOR),
        key("up"),                              # a shorter one: the end of it
        key("down"),                            # and back in the old column
        key("shift-pgup"),
        check("editor-selected-page", EDITOR),  # with a selected Tab across the left edge
        key("ctrl-end", "up", "up"),
        check("editor-end", EDITOR),
        key("shift-ctrl-home", "ctrl-c", "ctrl-home"),
        check("editor-start", EDITOR),          # as it was opened: nothing is selected
        key("ctrl-a", "ctrl-v"),                # the text without its last line
        serial("theme dark"),
        check("editor-pasted-dark", EDITOR),
    ],
    # The text with the mouse: a press puts the caret there, and a drag selects, also over the
    # edge, where the text scrolls. What is typed replaces the selection. Then the scrollbar.
    "editor-mouse": [
        *OPEN_FIRST_FILE,
        click(*editor_text(2, 6)),              # before the 3 of line 3
        keys("x"),
        drag(*editor_text(4, 5), *editor_text(6, 40)),
        check("editor-dragged", EDITOR),
        keys("y"),
        check("editor-replaced", EDITOR),
        press(*editor_text(18, 5)),
        move(500, 560),                         # below the window: 4 lines more
        move(504, 560),                         # and 4 more
        release(),
        check("editor-dragged-out", EDITOR, Region(EDITOR.x, EDITOR.y + EDITOR.h, EDITOR.w, 60)),
        click(955, 480),                        # the scrollbar, below its thumb
        check("editor-scrollbar", EDITOR),      # a page on; the caret is out of view
        drag(955, 400, 955, 600),               # the thumb, to the end and past it
        check("editor-scrollbar-end", EDITOR, Region(EDITOR.x, EDITOR.y + EDITOR.h, EDITOR.w, 90)),
    ],
    # What the font has no characters for shows as boxes, and saving keeps every byte. Enter makes
    # the line end that the file has. A file with a zero byte and one that is too large are
    # refused, and the text stays.
    "editor-bytes": [
        *OPEN_FIRST_FILE,
        key("shift-down", "shift-down"),
        check("editor-bytes", EDITOR),
        key("ctrl-s"),
        check("editor-bytes-saved", EDITOR),
        holds("/a.txt", ODD_BYTES),
        key("ctrl-home", "end", "ret", "backspace", "ret"),
        keys("x"),
        key("ctrl-s"),
        check("editor-bytes-edited", EDITOR),
        holds("/a.txt", ODD_BYTES.replace(b"\r\n", b"\r\nx\r\n", 1)),
        click(FILES_BUTTON),
        double_click(*files_row(1)),
        check("editor-not-text", EDITOR, *FILES_BEHIND),
        click(FILES_BUTTON),
        double_click(*files_row(2)),
        check("editor-too-large", EDITOR),
    ],
    # Nothing is lost: Enter held down to open a file types nothing into it, and with changes that
    # are not saved, the close button and another file ask first. Enter cancels. Don't save opens
    # the other file, and Save saves and closes.
    "editor-unsaved": [
        plain_terminal(),
        key("meta_l", "down", "ret"),
        hold_key("ret"),
        check("editor-held-enter", EDITOR),
        keys("New, "),
        click(EDITOR.close),
        check("editor-unsaved", EDITOR),        # Cancel has the focus
        key("ret", "ctrl-s"),
        check("editor-unsaved-cancelled", EDITOR),  # saved, and not closed after that
        keys("x"),
        click(FILES_BUTTON),
        double_click(*files_row(1)),            # two.txt
        pause(),
        click(*EDITOR_OTHER),                   # Don't save
        check("editor-not-saved", EDITOR),      # two.txt
        holds("/one.txt", b"New, The first file\n"),
        keys("New, "),
        click(EDITOR.close),
        pause(),
        click(*EDITOR_YES),                     # Save
        check("editor-closed", EDITOR, *FILES_BEHIND),
        holds("/two.txt", b"New, The second file\n"),
    ],
    # Nobody else's changes are lost: the shell changes the file, so Save asks, and asks again
    # once it changed another time. Another file that has the name is replaced only after a
    # question, and Escape there goes back to the name.
    "editor-changed": [
        *OPEN_FIRST_FILE,
        keys("New, "),
        shell("cp two.txt one.txt"),
        click(*EDITOR_SAVE),
        check("editor-changed", EDITOR),
        shell("cp three.txt one.txt"),
        click(*EDITOR_YES),                     # Overwrite
        check("editor-changed-again", EDITOR),
        holds("/one.txt", b"The third file\n"),
        click(*EDITOR_OTHER),                   # Save as
        key(*["backspace"] * 7),
        keys("two.txt\n"),
        check("editor-replace", EDITOR),
        key("esc"),
        check("editor-replace-cancelled", EDITOR),  # the name can be changed
        holds("/two.txt", b"The second file\n"),
        key("ret"),
        pause(),
        click(*EDITOR_YES),                     # Replace
        check("editor-replaced-file", EDITOR),
        holds("/two.txt", b"New, The first file\n"),
        shell("cp three.txt two.txt"),
        key("ctrl-s"),
        key("shift-tab", "shift-tab", "ret"),   # Overwrite
        serial("theme dark"),
        check("editor-overwritten-dark", EDITOR),
        holds("/two.txt", b"New, The first file\n"),
    ],
    # The editor has the only copy of a text once its file is gone, also without a change: halt
    # names it, right after the shell has deleted the file, and the close button and another file
    # ask. Save makes the file again. One that was moved counts as gone, too, until it is back. A
    # file with other contents that gets the name does not bring the text back: the question says
    # so, and Save asks before it overwrites it. If the file goes while the question is about the
    # changes, Don't save asks once more, about the whole text. The last halt goes on only if an
    # empty text whose file is gone does not count.
    "editor-gone": [
        plain_terminal(),
        *OPEN_FIRST_FILE,
        pause(),
        serial("rm one.txt"),
        serial("halt", until=UNSAVED.format("one.txt", "halt")),
        check("editor-gone", EDITOR),
        click(FILES_BUTTON),
        double_click(*files_row(0)),            # two.txt
        move(EDITOR.close),                     # where the pointer is the next time
        check("editor-gone-question", EDITOR),
        key("esc"),
        click(EDITOR.close),
        check("editor-gone-question", EDITOR, again=True),
        click(*EDITOR_YES),                     # Save
        pause(),
        holds("/one.txt", b"The first file\n"),
        key("home", "ret"),                     # one.txt again, from Files
        move(512, 384),                         # where the pointer was the first time
        shell("mv one.txt three.txt"),
        check("editor-gone", EDITOR, again=True),   # without a key or a press
        shell("mv three.txt one.txt"),
        check("editor-there-again", EDITOR),
        shell("rm one.txt"),
        check("editor-gone", EDITOR, again=True),   # it has seen that the file is gone
        shell("cp two.txt one.txt"),
        pause(1.5),                             # and looks again
        check("editor-gone", EDITOR, again=True),
        serial("halt", until=UNSAVED.format("one.txt", "halt")),
        click(EDITOR.close),
        check("editor-other-question", EDITOR),
        click(*EDITOR_YES),                     # Save
        check("editor-other-overwrite", EDITOR),
        holds("/one.txt", b"The second file\n"),
        click(*EDITOR_YES),                     # Overwrite, and close
        pause(),
        holds("/one.txt", b"The first file\n"),
        key("home", "ret"),                     # one.txt again, from Files
        pause(),
        keys("New, "),
        click(EDITOR.close),
        pause(),
        shell("rm one.txt"),
        click(*EDITOR_OTHER),                   # Don't save
        check("editor-gone-asked-again", EDITOR),
        click(*EDITOR_OTHER),
        pause(),
        key("end", "ret"),                      # zero.txt, the last file
        pause(),
        shell("rm zero.txt"),
        check("editor-gone-empty", EDITOR),     # it is there, or halt would prove nothing
        leave("halt"),
    ],
    # The disk is taken away. Nothing has changed the tree, but once the cache has forgotten the
    # folder of the file, nobody knows whether it is still there: halt names the text, and the close
    # button and another file ask, although nothing was typed. Save fails, and the text stays. Don't
    # save closes the window. The cache has 32 pieces of 4 KiB. A folder and a file of seven sectors
    # fill one, so reading 40 such folders replaces them all. The file's own folder comes after
    # them: next to the root directory, which is always in use, it would stay.
    "editor-disk-gone": [
        plain_terminal(),
        shell(*[line for i in range(40)
                for line in (f"mkdir /disk/b{i}", f"cp seven /disk/b{i}/seven")],
              "mkdir /disk/a", "cp one.txt /disk/a/one.txt"),
        key("meta_l", "down", "ret"),           # Files
        key("ret", "ret", "ret"),               # disk, a and one.txt, each the first one
        pause(),
        click(FILES_BUTTON),
        click(*FILES_UP),                       # to /, which needs no disk
        click(*FILES_UP),
        click(taskbar_button(EDITOR, [*OPEN_AT_BOOT, FILES])),
        shell(*[f"ls /disk/b{i}" for i in range(40)]),
        take_disk_away(),
        serial("halt", until=UNSAVED.format("one.txt", "halt")),
        check("editor-disk-gone", EDITOR),      # not "(not saved)": it was so when it last looked
        click(EDITOR.close),
        check("editor-disk-gone-question", EDITOR),
        key("esc"),
        click(FILES_BUTTON),
        double_click(*files_row(1)),            # the other one.txt, below the folder disk
        move(EDITOR.close),                     # where the pointer was
        check("editor-disk-gone-question", EDITOR, again=True),
        click(*EDITOR_YES),                     # Save
        check("editor-disk-gone-not-saved", EDITOR),
        click(EDITOR.close),
        pause(),
        click(*EDITOR_OTHER),                   # Don't save
        check("editor-disk-gone-closed", taskbar_button(EDITOR, [*OPEN_AT_BOOT, FILES])),
    ],
    # Undo and redo: a paste over a selection is one step, which brings the selection back, and what
    # was typed is another. The keys do nothing to the text while the editor asks something. Held
    # down, they go on to the end, and say so. Back at the text of the file, nothing is unsaved any
    # more: closing the window asks nothing, and halt goes on. The window gives back all its memory,
    # also when it closes with steps to undo and to redo.
    "editor-undo": [
        *OPEN_FIRST_FILE,
        keys("New, "),
        key("shift-end", "ctrl-c", "ctrl-home", *["shift-right"] * 3, "ctrl-v"),
        click(EDITOR.close),
        key("ctrl-z", "esc"),
        click(*EDITOR_SAVE_AS),
        key("ctrl-z", "ctrl-y", "esc"),
        move(menu_row(EDITOR)),                 # off the button
        check("editor-undo-pasted", EDITOR),    # still there
        key("ctrl-z"),
        check("editor-undone", EDITOR),         # "New" is selected, as before the paste
        hold_key("y", ctrl=True),
        check("editor-redone", EDITOR),         # nothing to redo
        hold_key("z", ctrl=True),
        check("editor-undone-all", EDITOR),     # nothing to undo, and not "(not saved)"
        click(EDITOR.close),
        pause(),
        remember_heap(),                        # with what was copied, which stays
        key("ret"),                             # one.txt again, from Files
        keys("New, "),
        key("backspace", "ctrl-z"),
        click(EDITOR.close),
        pause(),
        click(*EDITOR_OTHER),                   # Don't save
        pause(),
        same_heap(),
        key("ret"),
        keys("x"),
        key("ctrl-z"),
        pause(),
        leave("halt"),
    ],
    # The Text Editor in other sizes: maximized, and the smallest, with a question that has three
    # answers, and in the dark theme, where the whole screen is repainted.
    "editor-resize": [
        plain_terminal(),
        *OPEN_FIRST_FILE,
        click(EDITOR.maximize),
        check("editor-maximized", MAXIMIZED),
        click(MAXIMIZED.maximize),
        key("ctrl-end"),
        keys("x"),
        # Its bottom right corner, too far: 440x168 content, its smallest
        drag(EDITOR.x + EDITOR.w - 2, EDITOR.y + EDITOR.h - 2, 500, 200),
        check("editor-min-size", EDITOR),       # and what it covered
        click(START_BUTTON),
        click(menu_row(EDITOR)),                # open already: nothing changes
        click(706, 96),                         # its close button
        check("editor-min-size-question", EDITOR.resized(right=-252, bottom=-272)),
        serial("theme dark"),
        check("editor-min-size-dark", screen(TERMINAL)),
    ],
    # halt and reboot do not throw away text: they name it, and the session goes on. Once it is
    # saved, halt powers off, but not after a save that failed. A new text counts too, in a
    # minimized window and while the editor asks for its name, but not when it is empty again. halt
    # now and reboot now end the session in any case. The settings cannot be saved here, and trying
    # to would print a line: a refused halt has none before its own. The pauses are for the keys,
    # which the serial port could overtake.
    "editor-halt": [
        shell("mkdir /disk/settings.new", "clock 12"),
        plain_terminal(),
        key("meta_l", "down", "ret"),           # Files
        key("down", "ret"),                     # one.txt, below the folder disk
        keys("New, "),
        pause(),
        serial("halt", until="halt\n" + UNSAVED.format("one.txt", "halt")),
        serial("reboot", until="reboot\n" + UNSAVED.format("one.txt", "reboot")),
        check("editor-halt", EDITOR),           # still there
        key("ctrl-s"),
        check("editor-halt-saved", EDITOR),
        leave("halt"),
        restart(),
        plain_terminal(),
        key("meta_l", "down", "down", "ret"),   # the Text Editor, with an empty text
        keys("x"),
        click(EDITOR.minimize),
        serial("halt", until=UNSAVED.format("New file", "halt")),
        check("editor-halt-minimized", TERMINAL),
        leave("halt now"),
        restart(),
        key("meta_l", "down", "down", "ret"),
        keys("x"),
        key("ctrl-s"),                          # asks for a name
        pause(),
        serial("reboot", until=UNSAVED.format("New file", "reboot")),
        leave("reboot now"),
        restart(),
        shell("mkdir docs", "cp one.txt docs/a.txt"),
        key("meta_l", "down", "ret"),           # Files
        key("down", "ret", "ret"),              # docs, below the folder disk, and a.txt in it
        keys("New, "),
        pause(),
        shell("rm -r docs"),
        key("ctrl-s"),                          # fails: its folder is gone
        pause(),
        serial("halt", until=UNSAVED.format("a.txt", "halt")),
        click(EDITOR.close),
        pause(),
        click(*EDITOR_OTHER),                   # Don't save
        key("meta_l", "down", "down", "ret"),   # an empty text
        keys("x"),
        key("backspace"),
        pause(),
        leave("halt"),
    ],
    # The resolution with the keyboard alone, from the start menu to the answer. It goes to
    # 1920x1080 and, through all the ones in between without an answer to any of them, back.
    "resolution-keys": [
        plain_terminal(),
        key("meta_l", "end", "ret"),            # Settings, the last row
        key("tab", "down", "down"),             # the list of pages: Display
        check("resolution-page", SETTINGS),
        key("tab", "end"),                      # the resolutions: the largest
        switched_to(LARGE),
        KEEP_WITH_KEYS,
        check("resolution-1920", screen(on=LARGE), on=LARGE),
        click(SETTINGS.close),                  # to start again without the mouse
        key("meta_l"),
        check("resolution-1920-menu", LARGE.low(START_MENU), LARGE.low(START_BUTTON), on=LARGE),
        key("end", "ret"),
        key("tab", "down", "down", "tab"),
        # Tab goes from Go back, round the list of pages, which is off, to the resolutions.
        *[step for mode in BETWEEN for step in (key("up"), switched_to(mode), key("tab"))],
        key("up"),
        switched_to(DEFAULT),
        KEEP_WITH_KEYS,
        check("resolution-back", screen()),
    ],
    # There and back: two windows hang over the edges of the desktop, and Files is larger than the
    # small one. There, each can be reached, and Files fits. Back, after ten switches, the screen
    # is as it was, and so is the heap. Escape goes back to a resolution that was kept, too. The
    # pointer comes along from the far corner of 1920x1080: it is in the wrong place at the end if
    # the kernel lost it there.
    "resolution-edges": [
        click(START_BUTTON),
        click(menu_row(FILES)),
        drag(400, 144, 168, 32),                # Files to (20, 20) by its title bar, and ...
        drag(FILES.x + FILES.w - 234, FILES.y + FILES.h - 114, 980, 690),   # ... larger
        click(taskbar_button(TERMINAL)),
        drag(*TERMINAL.title_bar.center, 350, 750),     # as low as it goes
        click(taskbar_button(WELCOME)),
        drag(720, 52, 940, 52),                 # Welcome, 220 to the right
        click(START_BUTTON),
        click(menu_row(SETTINGS)),
        remember_heap(),
        plain_terminal(),
        click(*PAGE_DISPLAY),
        key("tab"),
        check("resolution-edges", screen()),
        key("home"),
        switched_to(SMALL),
        KEEP_WITH_KEYS,
        check("resolution-edges-800", screen(on=SMALL), on=SMALL),
        *[key("down"), switched_to(DEFAULT), key("esc"), went_back(SMALL)] * 3,
        key("end"),
        switched_to(LARGE),
        move(1900, 1070),
        key("esc"),
        went_back(SMALL),
        key("down"),
        switched_to(DEFAULT),
        KEEP_WITH_KEYS,
        move(*PAGE_DISPLAY),
        check("resolution-edges", screen(), again=True),
        same_heap(),
    ],
    # A maximized window fills each desktop, and restored on another one it is where it was. The
    # mouse chooses the first resolution: the switch comes while the button is held. Then Welcome
    # is made larger than the small desktop and only moved there: on the large one it is where it
    # was moved to, and has its size back. Last, the Text Editor, maximized, with a selection near
    # the end of a text: on the small desktop the view scrolls to the caret, and back again.
    "resolution-maximized": [
        plain_terminal(),
        click(WELCOME.maximize),
        click(START_BUTTON),
        click(menu_row(SETTINGS)),
        click(*PAGE_DISPLAY),
        click(*MODE_800),
        switched_to(SMALL),
        pause(),
        click(*KEEP),
        move(*MODE_800),
        check("resolution-800-maximized", screen(on=SMALL), on=SMALL),
        key("end"),
        switched_to(LARGE),
        KEEP_WITH_KEYS,
        check("resolution-1920-maximized", LARGE.maximized, on=LARGE),
        click(LARGE.maximized.maximize),
        check("resolution-1920-restored", screen(on=LARGE), on=LARGE),
        drag(WELCOME.x + WELCOME.w - 2, WELCOME.y + WELCOME.h - 2, 1700, 900),
        click(SETTINGS.title_bar),
        key("home"),
        switched_to(SMALL),
        KEEP_WITH_KEYS,
        click(SMALL.low(taskbar_button(WELCOME))),
        drag(300, 10, 340, 40),                 # Welcome, 40 to the right and 30 down
        click(SMALL.low(taskbar_button(SETTINGS))),
        key("end"),
        switched_to(LARGE),
        KEEP_WITH_KEYS,
        check("resolution-1920-moved", screen(on=LARGE), on=LARGE),
        *OPEN_FIRST_FILE,
        click(EDITOR.maximize),
        key("ctrl-end", "shift-up", "shift-up", "shift-up"),
        click(LARGE.low(taskbar_button(SETTINGS))),
        key("home"),
        switched_to(SMALL),
        KEEP_WITH_KEYS,
        click(SMALL.maximized.title_bar),       # the Text Editor's
        check("resolution-800-editor", screen(on=SMALL), on=SMALL),
        click(SMALL.low(taskbar_button(SETTINGS))),
        key("end"),
        switched_to(LARGE),
        KEEP_WITH_KEYS,
        click(LARGE.maximized.title_bar),
        check("resolution-1920-editor", screen(on=LARGE), on=LARGE),
    ],
    # On a small desktop: a drag ends with the switch, a window that was minimized comes back
    # where it can be reached, and one that opens there is moved in. What the user moves there
    # stays, and the rest goes back.
    "resolution-800": [
        plain_terminal(),
        click(WELCOME.minimize),
        click(START_BUTTON),
        click(menu_row(SETTINGS)),
        click(*PAGE_DISPLAY),
        key("tab"),
        press(SETTINGS.title_bar),
        move(518, 276),                         # 8 to the right and 20 down
        key("home"),
        switched_to(SMALL),
        move(400, 300),                         # nothing follows
        release(),
        KEEP_WITH_KEYS,
        check("resolution-800-drag", screen(on=SMALL), on=SMALL),
        click(SMALL.low(taskbar_button(WELCOME))),
        click(SMALL.low(START_BUTTON)),
        click(SMALL.low(menu_row(SYSTEM))),
        serial("about", until="CMOS clock, 800x600 desktop"),
        plain_terminal(),
        check("resolution-800-windows", screen(SYSTEM.moved(-184, 0), on=SMALL), on=SMALL),
        drag(600, 224, 700, 424),               # System, over the edges, where it stays
        check("resolution-800-moved", SYSTEM.moved(-184, 0),
              SYSTEM.moved(-84, 200).on_screen(SMALL), on=SMALL),
        click(480, 276),                        # Settings' title bar
        key("down"),
        switched_to(DEFAULT),
        KEEP_WITH_KEYS,
        check("resolution-800-back", screen(SYSTEM.moved(-84, 200))),
    ],
    # The question whether to keep a new resolution, with the mouse. Settings hangs over the right
    # and the bottom edge, and is moved in for it, to (308, 322). Go back works at once and puts
    # everything back where it was. A click on Keep right after the question appeared does nothing,
    # and a later one ends the question. From then on Settings belongs where it was moved in to: the
    # next question does not leave it over the edge.
    "resolution-question": [
        plain_terminal(),
        click(START_BUTTON),
        click(menu_row(SETTINGS)),
        click(*PAGE_DISPLAY),
        drag(500, 256, 868, 602),               # Settings to (632, 590)
        move(400, 560),
        check("resolution-not-asked", screen()),
        quickly(click(MODE_800[0] + 368, MODE_800[1] + 346), switched_to(SMALL),
                click(GO_BACK[0] + 44, GO_BACK[1] + 78)),
        went_back(DEFAULT),
        move(400, 560),
        check("resolution-not-asked", screen(), again=True),
        move(KEEP[0] + 44, KEEP[1] + 78),
        quickly(key("home"), click_at_switch(SMALL, KEEP[0] + 44, KEEP[1] + 78)),
        check("resolution-question", screen(SETTINGS_ASKING.moved(44, 78), on=SMALL), on=SMALL),
        click(KEEP[0] + 44, KEEP[1] + 78),
        check("resolution-kept", SETTINGS.moved(44, 78), on=SMALL),
        quickly(click(MODE_1024[0] + 44, MODE_1024[1] + 78), switched_to(DEFAULT),
                click(GO_BACK[0] + 44, GO_BACK[1] + 78)),
        went_back(SMALL),
        move(KEEP[0] + 44, KEEP[1] + 78),
        check("resolution-kept", SETTINGS.moved(44, 78), on=SMALL, again=True),
    ],
    # The same with five quick clicks. In 1280x720, Settings is near the right edge, and 1024x768
    # brings Keep under the pointer: none of the clicks may answer. Once it is kept, and then
    # 1280x720 again, Settings is back where it was, as every window that was not moved in. Last, it
    # hangs over the left edge, and Go back comes under the pointer, which rests.
    "resolution-clicks": [
        plain_terminal(),
        *OPEN_DISPLAY_PAGE,
        click(*MODE_1280),
        switched_to(MIDDLE),
        pause(),
        click(*KEEP),
        drag(500, 256, 902, 256),               # Settings to (666, 244)
        move(MODE_1024[0] + 402, MODE_1024[1]),
        check("resolution-1280", screen(on=MIDDLE), on=MIDDLE),
        quick_clicks(*[(MODE_1024[0] + 402, MODE_1024[1])] * 5),
        switched_to(DEFAULT),
        check("resolution-clicks", screen(SETTINGS_ASKING.moved(268, 0))),
        click(KEEP[0] + 268, KEEP[1]),
        click(MODE_1280[0] + 268, MODE_1280[1]),
        switched_to(MIDDLE),
        pause(),
        click(KEEP[0] + 402, KEEP[1]),
        move(MODE_1024[0] + 402, MODE_1024[1]),
        check("resolution-1280", screen(on=MIDDLE), on=MIDDLE, again=True),
        drag(1066, 256, 200, 256),              # Settings to (-200, 244)
        move(GO_BACK[0] - 264, GO_BACK[1]),
        key("home"),
        switched_to(SMALL),
        check("resolution-left", SETTINGS_ASKING.moved(-264, 0), on=SMALL),
    ],
    # Nobody answers: the question goes with its window, closed or minimized, and the resolution
    # goes back. That it does so after 15 seconds is tested on the host, which has no need to wait.
    "resolution-no-answer": [
        plain_terminal(),
        *OPEN_DISPLAY_PAGE,
        key("home"),
        switched_to(SMALL),
        click(SETTINGS.close),
        went_back(DEFAULT),
        check("resolution-question-closed", screen()),
        *OPEN_DISPLAY_PAGE,
        key("home"),
        switched_to(SMALL),
        click(SETTINGS.minimize),
        went_back(DEFAULT),
        click(taskbar_button(SETTINGS)),
        check("resolution-question-minimized", screen()),
        hold_key("home", meanwhile=quickly(switched_to(SMALL), click(*GO_BACK))),
        went_back(DEFAULT),                     # and the held key does not choose it again
        move(taskbar_button(SETTINGS)),
        check("resolution-question-minimized", screen(), again=True),
    ],
    # With a disk: a resolution that was not kept is not saved, but the theme that was changed
    # during the question is. QEMU is killed during one question, and the shell's halt ends the
    # session during the next one.
    "resolution-not-saved": [
        *OPEN_DISPLAY_PAGE,
        key("home"),
        switched_to(SMALL),
        shell("theme dark"),
        plain_terminal(),
        check("resolution-question-dark", SETTINGS_ASKING, on=SMALL),
        restart(),
        plain_terminal(),
        check("resolution-not-saved", screen()),
        *OPEN_DISPLAY_PAGE,
        key("home"),
        switched_to(SMALL),
        leave("halt"),
        restart(),
        plain_terminal(),
        check("resolution-not-saved", screen(), again=True),
    ],
    # A machine without the memory for 1920x1080: the resolution stays, and Settings says why and
    # shows the one in use, until the page is opened again. Then another one works, and the panic
    # screen can be read there.
    "resolution-memory": [
        plain_terminal(),
        click(START_BUTTON),
        click(menu_row(SETTINGS)),
        click(*PAGE_DISPLAY),
        key("tab", "end"),
        check("resolution-no-memory", SETTINGS),
        key("shift-tab", "down", "up"),         # Mouse, and back to Display
        check("resolution-no-memory-gone", SETTINGS),
        key("tab"),
        key("up"),                              # from 1024x768, the one in use
        switched_to(SMALL),
        KEEP_WITH_KEYS,
        check("resolution-after-no-memory", SETTINGS, on=SMALL),
        serial("crash null"),
        check("resolution-panic", screen(TERMINAL.masked(PANIC_REGISTERS), on=SMALL), on=SMALL),
    ],
    # The page-fault panic screen, which closes the start menu and raises the Terminal, minimized
    # here, so that it shows.
    "panic": [
        plain_terminal(),
        click(TERMINAL.minimize),
        click(START_BUTTON),
        serial("crash null"),
        check("panic-page-fault", screen(TERMINAL.masked(PANIC_REGISTERS))),
    ],
    # The panic screen for a stack that overflowed, painted on the stack for double faults.
    "panic-stack": [
        plain_terminal(),
        serial("crash stack"),
        check("panic-stack-overflow", TERMINAL.masked(PANIC_REGISTERS)),
    ],
    # A panic with 900 bytes of stack left, less than it takes to paint the desktop.
    "panic-full": [
        plain_terminal(),
        serial("crash full"),
        check("panic-stack-full", TERMINAL.masked(PANIC_REGISTERS_SHORT)),
    ],
    # A panic in a second thread, in the middle of a kprintf: it must get through the console's lock
    # to print, and paint the desktop, which belongs to the first thread.
    "panic-lock": [
        plain_terminal(),
        serial("crash lock"),
        check("panic-lock-held", TERMINAL.masked(PANIC_REGISTERS)),
    ],
    # The panic screen while the Terminal is scrolled back, with the thumb held: it shows the end of
    # the output, without the scrollbar.
    "scrollback-panic": [
        plain_terminal(),
        serial("cat /100.txt", until="Line 100 "),
        key("pgup"),
        press(TERMINAL_BAR_X, 340),
        check("scrollback-panic-held", TERMINAL_BAR),
        serial("crash null"),
        check("scrollback-panic", TERMINAL.masked(PANIC_REGISTERS_LAST)),
    ],
    # The panic screen with the pointer on a taskbar button: the panic forgets the hover,
    # so the button is drawn plain.
    "panic-taskbar": [
        move(taskbar_button(WELCOME)),
        serial("crash null"),
        check("panic-taskbar-hover-cleared", taskbar_button(WELCOME)),
    ],
}

# QEMU options of single scenarios, after those that all have.
MACHINES = {
    "resolution-memory": ["-m", "10M"],
}

# The scenarios with a disk. The others have none.
DISKS = {"slow-clicks", "busy-files", "busy-terminal", "settings-saved", "resolution-not-saved",
         "editor-halt", "editor-disk-gone"}

# Options for the disk of single scenarios. With a limit for its speed, a command takes 16 seconds or
# more on every computer: 32 MiB are written, or 1 MiB is read.
DRIVES = {
    "busy-files": "throttling.bps-write=2097152",
    "busy-terminal": "throttling.bps-read=65536",
}

# The scenarios whose checks need a command that still runs. guitest-update makes no list of what
# they do not compare: for that it waits after each step until the screen stays the same, and by
# then the command would be over.
RUNNING = {"busy-files", "busy-terminal"}
