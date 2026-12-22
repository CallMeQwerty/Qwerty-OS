"""What the GUI tests do: the scenarios, and the masks their screenshots share.

Each scenario boots the kernel once (light theme, blue accent, windows where the kernel
puts them, the mouse pointer in the middle of the screen) and runs its steps in order.
Scenarios run at the same time, so none may depend on another.
check("name") compares the screen with tests/gui/reference/name.png; the other steps are
input. Coordinates are screen pixels, 1024x768, from the top left corner. Check names are
lower case: a-z, 0-9 and -.

To add a scenario, add an entry to SCENARIOS, run
`make guitest-update SCENARIOS=<its name>`, look at the new PNGs and commit them.
"""

from images import Rect

# ---- masks ----
# Text that differs from run to run (the clock and the uptime) or with the size of the
# kernel image (memory figures, registers). Each covers only the characters that change; a
# glyph is 8x16 pixels. Everything outside a mask must match exactly.

# Where the kernel opens the windows: the top left corner of the frame, as the apps in
# src/apps/ pass it to wm_create. A mask in a window is given from that corner, so a window
# that opens elsewhere moves only its line here.
TERMINAL_AT = (30, 40)
SYSTEM_AT = (700, 40)


def inside(window_at, x, y, w, h):
    """A w x h mask at (x, y) from the top left corner of a window's frame."""
    return Rect(window_at[0] + x, window_at[1] + y, w, h)


TASKBAR_CLOCK = Rect(970, 744, 40, 16)                       # minutes and seconds
# The 12-hour clock's area is 24 px wider to the left, and its text ends where the 24-hour
# one does: the minutes and seconds are 3 characters further left, and AM or PM stays in.
TASKBAR_CLOCK_12H = TASKBAR_CLOCK.moved(-24, 0)
SYSTEM_MEMORY = inside(SYSTEM_AT, 84, 52, 80, 34)            # Used and Free figures
SYSTEM_UPTIME = inside(SYSTEM_AT, 100, 106, 40, 16)          # Uptime minutes and seconds
SYSTEM_CLOCK = inside(SYSTEM_AT, 108, 124, 40, 16)           # Clock minutes and seconds,
                                                             # either format
TERMINAL_FREE_FRAMES = inside(TERMINAL_AT, 106, 72, 48, 16)  # free page frames at boot
PANIC_REGISTERS = inside(TERMINAL_AT, 2, 216, 432, 48)       # registers on a panic screen

SYSTEM = [SYSTEM_MEMORY, SYSTEM_UPTIME, SYSTEM_CLOCK]
DESKTOP = [TASKBAR_CLOCK, *SYSTEM, TERMINAL_FREE_FRAMES]
DESKTOP_12H = [TASKBAR_CLOCK_12H, *SYSTEM, TERMINAL_FREE_FRAMES]     # with the 12-hour clock


def terminal_text(row, column, chars):
    """A mask over chars characters of the Terminal's text from row and column, counted
    from 0: cells are 8x16, from (2, 24) in the frame."""
    return inside(TERMINAL_AT, 2 + column * 8, 24 + row * 16, chars * 8, 16)


# The minutes and seconds of the time that the shell's clock command prints, "Clock: 12-hour,
# now 12:00:07 PM", in the rows where the settings-shell scenario has it.
SHELL_CLOCK_LINES = [terminal_text(19, 23, 5), terminal_text(21, 23, 5)]


# ---- steps ----

class Check:
    """The step that check() makes. Unlike the other steps it is not a plain function, so that
    the runner can read which checks a scenario has without running it."""

    def __init__(self, name, masks):
        self.name = name
        self.masks = masks

    def __call__(self, desktop):
        desktop.check(self.name, self.masks)


def check(name, masks=DESKTOP):
    """Waits until the screen has matched reference/<name>.png outside the masks for
    a little longer than a second (guitest.HOLD)."""
    return Check(name, masks)


def click(x, y):
    """Moves the mouse pointer to (x, y) and clicks the left button."""
    return lambda desktop: desktop.click(x, y)


def double_click(x, y):
    """Two clicks at (x, y), about 0.1 s apart: well inside the kernel's half second."""
    def steps(desktop):
        desktop.click(x, y)
        desktop.click(x, y)
    return steps


def drag(x0, y0, x1, y1):
    """Presses the left button at (x0, y0), moves to (x1, y1) and lets go."""
    return lambda desktop: desktop.drag(x0, y0, x1, y1)


def press(x, y):
    """Moves the mouse pointer to (x, y) and holds the left button down."""
    return lambda desktop: desktop.press(x, y)


def move(x, y):
    """Moves the mouse pointer to (x, y) without a click. The window whose content area is
    under the pointer gets the moves (hover), and a WM_MOUSE_LEAVE when the pointer leaves
    it; a window that holds the mouse after a press gets every move."""
    return lambda desktop: desktop.move(x, y)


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


def serial(line, until=None):
    """Types line and Enter into the serial port, which always reaches the shell. With until,
    waits for the command's output to show that text before the next step."""
    return lambda desktop: desktop.serial(line, until)


def nudge(dx, dy):
    """Moves the mouse by dx, dy PS/2 counts, at another mouse speed than the default: see
    Desktop.nudge."""
    return lambda desktop: desktop.nudge(dx, dy)


# ---- scenarios ----

# Where the title-bar buttons are at boot (16x16 squares, 4 px apart, y 44 to 59 on the
# top windows, 234 to 249 on Welcome). The Terminal cannot be resized, so it has no
# maximize button.
TERMINAL_MINIMIZE, TERMINAL_CLOSE = (640, 52), (660, 52)
SYSTEM_MINIMIZE, SYSTEM_MAXIMIZE, SYSTEM_CLOSE = (950, 52), (970, 52), (990, 52)
WELCOME_MAXIMIZE, WELCOME_CLOSE = (974, 242), (994, 242)
# A maximized window fills the 1024x736 desktop; its restore button is at the top right.
MAXIMIZED_RESTORE = (990, 12)
# The Widgets window, which opens at (172, 200), has no maximize button.
WIDGETS_CLOSE = (938, 212)
# The start button, then the window buttons, 120 wide and 8 apart: Terminal, System and
# Welcome after boot.
START_BUTTON = (60, 752)
TERMINAL_BUTTON, SYSTEM_BUTTON, WELCOME_BUTTON = (184, 752), (312, 752), (440, 752)
# The start menu's rows, 24 high, from y 608: Terminal, System, Welcome, Widgets, Settings.
MENU_TERMINAL, MENU_SYSTEM = (84, 620), (84, 644)
MENU_WELCOME, MENU_WIDGETS, MENU_SETTINGS = (84, 668), (84, 692), (84, 716)
# The Settings window opens at (264, 244), with its content at (266, 268): the list of
# pages on the left, rows 20 high from y 281, and the page from x 430.
SETTINGS_CLOSE = (742, 256)
PAGE_APPEARANCE, PAGE_WALLPAPER = (330, 291), (330, 311)
PAGE_MOUSE, PAGE_CLOCK = (330, 331), (330, 351)
# Appearance: the theme's two segments, 80 wide, and the six swatches, 24 wide and 8 apart:
# blue, teal, green, purple, orange, pink.
THEME_LIGHT, THEME_DARK = (470, 344), (550, 344)
SWATCH_PURPLE = (538, 404)
# Wallpaper: the list's rows, 20 high from y 313: horizon, dusk, lagoon, blueprint, ...
WALLPAPER_LAGOON = (490, 363)
# Mouse: the slider, 200 wide, where its thumb's middle is at speed 8.
SPEED_8 = (583, 340)
# Clock: the format's two segments.
FORMAT_24H, FORMAT_12H = (470, 344), (550, 344)

SCENARIOS = {
    # The window manager: focus, close, reopen and move.
    "windows": [
        check("desktop"),                       # the desktop after boot
        click(800, 52),                         # System's title bar
        check("system-focused"),
        click(*WELCOME_CLOSE),                  # destroys Welcome; its button goes too
        check("welcome-closed"),
        click(*START_BUTTON),
        click(*MENU_WELCOME),                   # opens it again
        check("welcome-reopened"),
        drag(300, 52, 400, 202),                # Terminal's title bar, 100 right, 150 down
        check("terminal-dragged", [TASKBAR_CLOCK, *SYSTEM, TERMINAL_FREE_FRAMES.moved(100, 150)]),
    ],
    # Minimize to the taskbar and back.
    "minimize": [
        click(*SYSTEM_MINIMIZE),
        check("system-minimized"),
        move(*SYSTEM_BUTTON),                   # a minimized window's button, hovered
        check("taskbar-button-hover"),
        click(*SYSTEM_BUTTON),
        check("system-unminimized"),
    ],
    # Maximize and restore, with the buttons and by double-clicking the title bar.
    "maximize": [
        click(*WELCOME_MAXIMIZE),
        check("welcome-maximized"),
        click(*MAXIMIZED_RESTORE),
        check("welcome-unmaximized"),
        double_click(800, 242),                 # Welcome's title bar
        check("welcome-maximized-by-double-click"),
        double_click(500, 12),                  # the maximized title bar
        check("welcome-unmaximized-by-double-click"),
    ],
    # Resizing from a corner and from an edge, and the minimum size.
    "resize": [
        drag(1001, 211, 1017, 259),             # System's bottom right corner, 16 by 48
        check("system-resized-corner"),
        drag(681, 330, 601, 330),               # Welcome's left edge, 80 to the left
        check("welcome-resized-edge"),
        drag(1005, 383, 700, 260),              # Welcome's bottom right corner, too far
        check("welcome-min-size"),              # 324x130 content, as it opens: its smallest
        drag(701, 150, 1010, 150),              # System's left edge, far to the right
        check("system-min-width-left-edge",     # 300 wide: System moved 16 to the right
              [TASKBAR_CLOCK, *(m.moved(16, 0) for m in SYSTEM), TERMINAL_FREE_FRAMES]),
        drag(601, 330, 200, 330),               # Welcome's left edge, 400 to the left
        drag(400, 242, 1000, 242),              # its title bar, 600 to the right
        drag(801, 330, 1023, 330),              # its left edge, to the screen's right edge
        check("welcome-left-edge-at-screen-edge",  # 60 px of title bar stay on screen
              [TASKBAR_CLOCK, *(m.moved(16, 0) for m in SYSTEM), TERMINAL_FREE_FRAMES]),
    ],
    # A window held at the screen's left edge keeps 60 px of title bar beside its
    # buttons, whether its title bar is dragged there or its right edge.
    "left-edge": [
        drag(681, 330, 281, 330),               # Welcome's left edge, 400 to the left
        drag(900, 242, 0, 242),                 # its title bar, past the screen's left edge
        check("welcome-dragged-left-edge"),     # stops at x -606: 122 px on screen
        drag(120, 330, 520, 330),               # its right edge, 400 to the right
        drag(520, 384, 0, 484),                 # its bottom right corner, past the left edge
        check("welcome-resized-left-edge"),     # the right edge stops at x 122, 100 taller
    ],
    # Title-bar buttons under the mouse and held down. The action runs on the release,
    # and only over the button.
    "title-buttons": [
        move(*SYSTEM_CLOSE),                    # close of a window without the focus
        check("close-hover"),
        move(*TERMINAL_MINIMIZE),               # minimize of the focused window
        check("minimize-hover"),
        press(*SYSTEM_MAXIMIZE),                # raises System, holds maximize down
        check("maximize-pressed"),
        move(900, 120),
        release(),                              # let go elsewhere: nothing happens
        check("maximize-released-elsewhere"),
    ],
    # The Terminal's close button only hides it: the shell keeps running in it. It leaves
    # the taskbar like the others, and the start menu shows it again.
    "terminal-close": [
        click(*TERMINAL_CLOSE),
        check("terminal-closed"),
        click(*START_BUTTON),
        click(*MENU_TERMINAL),
        check("terminal-reopened"),
    ],
    # The start button and its menu, with the mouse: the button hovered and held down, the
    # menu open with a row under the mouse, a press outside the menu, which only closes it,
    # and an app launched, closed and launched again.
    "start-menu": [
        move(*START_BUTTON),
        check("start-hover"),
        press(*START_BUTTON),
        check("start-pressed"),
        release(),
        check("start-menu"),                    # open above the start button
        move(*MENU_SYSTEM),
        check("start-menu-hover"),              # the row under the mouse is selected
        click(*WELCOME_CLOSE),                  # closes the menu; Welcome stays open
        check("start-menu-closed"),
        click(*START_BUTTON),
        click(*MENU_WIDGETS),
        check("start-menu-launched"),           # Widgets opens, with a taskbar button
        click(*WIDGETS_CLOSE),
        check("start-menu-app-closed"),         # and closes, button and all
        click(*START_BUTTON),
        click(*MENU_WIDGETS),
        check("start-menu-relaunched"),
    ],
    # The start menu with the keyboard: the arrows, Escape, End and Enter, which raises an
    # app that is open already, then the menu in the dark theme.
    "start-menu-keys": [
        click(*START_BUTTON),
        key("down", "down"),                    # Terminal, then System
        check("start-menu-keys"),
        key("esc"),
        check("start-menu-escape"),             # closed; the start button is hovered again
        click(*START_BUTTON),
        key("end", "up", "up", "ret"),          # Settings, Widgets, then Welcome: raised
        check("start-menu-enter"),
        serial("theme dark"),
        click(*START_BUTTON),
        key("home"),                            # Terminal
        check("start-menu-dark"),
    ],
    # The start menu's shortcuts, from a fresh boot and without the mouse. The Windows key opens
    # the menu, with the first row selected, and closes it; with another key pressed before it
    # is let go it does nothing. Ctrl+Esc does the same as the key, and an app opens. Then the
    # menu over a focused text field, which gets none of the keys, and Enter on the first row,
    # the Terminal: the command typed there runs, so nothing was left on the shell's line.
    "start-menu-shortcut": [
        key("meta_l-down"),                     # not a shortcut: the menu stays closed
        key("meta_l"),
        check("start-menu-shortcut"),           # open, Terminal selected
        key("meta_r"),
        check("start-menu-shortcut-closed"),    # the desktop as after boot
        key("ctrl-esc"),
        key("down", "down", "down", "ret"),     # System, Welcome, then Widgets: opened
        key("tab"),                             # OK, the first widget
        key("shift-tab", "shift-tab", "shift-tab", "shift-tab"),  # round to the text field
        keys("hi"),
        key("ctrl-esc", "ctrl-esc"),            # opens and closes it
        key("meta_l", "esc"),                   # so does this
        check("start-menu-shortcut-launched"),  # Widgets, with "hi" in the field
        key("meta_l", "ret"),                   # Terminal: raised
        keys("theme dark\n"),
        check("start-menu-shortcut-terminal"),
    ],
    # The Windows key while the Terminal is dragged by its title bar: opening the menu ends the
    # drag. The button is let go over a row that it did not go down on, which launches nothing,
    # and once the menu is closed the Terminal does not follow the pointer again.
    "start-menu-shortcut-drag": [
        press(300, 52),                         # Terminal's title bar
        move(337, 75),                          # 37 right, 23 down
        key("meta_l"),
        move(*MENU_SYSTEM),                     # still held
        release(),
        check("start-menu-shortcut-drag",       # open, System selected; the Terminal stayed
              [TASKBAR_CLOCK, *SYSTEM, TERMINAL_FREE_FRAMES.moved(37, 23)]),
        key("meta_l"),
        move(500, 600),                         # over the desktop
        check("start-menu-shortcut-drag-ended",
              [TASKBAR_CLOCK, *SYSTEM, TERMINAL_FREE_FRAMES.moved(37, 23)]),
    ],
    # An app launched from the start menu whose window comes up under the pointer: the
    # Terminal, dragged so that its minimize button is on the menu's Terminal row, then
    # minimized and launched from that row. The button is hovered at once, with no move.
    "start-menu-launch-hover": [
        drag(600, 52, 90, 620),                 # minimize from (640, 52) to (130, 620)
        click(130, 620),                        # minimizes the Terminal
        click(*START_BUTTON),
        click(130, 620),                        # the Terminal row
        check("start-menu-launch-hover", [TASKBAR_CLOCK, *SYSTEM]),
    ],
    # The dark theme, typed into the Terminal, which has the focus after boot.
    "dark": [
        keys("theme dark\n"),
        check("theme-dark"),
        move(*SYSTEM_MINIMIZE),                 # a hovered button in the dark theme
        check("theme-dark-hover"),
    ],
    # A non-blue accent.
    "accent": [
        serial("accent orange"),
        check("accent-orange"),
    ],
    # The wallpapers other than the default horizon, in the light theme and then the dark.
    "wallpaper": [
        serial("wallpaper dusk"),
        check("wallpaper-dusk"),
        serial("wallpaper lagoon"),
        check("wallpaper-lagoon"),
        serial("wallpaper blueprint"),
        check("wallpaper-blueprint"),
        serial("theme dark"),
        check("wallpaper-blueprint-dark"),
        serial("wallpaper pegboard"),
        check("wallpaper-pegboard-dark"),
        serial("wallpaper slate"),
        check("wallpaper-slate-dark"),
        # A pattern repainted in parts: the strips a dragged window uncovers must line
        # up with the rest of the desktop.
        serial("wallpaper blueprint"),
        drag(300, 52, 337, 75),                 # Terminal's title bar, 37 right, 23 down
        check("wallpaper-blueprint-dragged",
              [TASKBAR_CLOCK, *SYSTEM, TERMINAL_FREE_FRAMES.moved(37, 23)]),
    ],
    # The Widgets window, driven with the mouse: every kind of widget changed, a click that
    # changes nothing, a button held down and let go of elsewhere, which is not a click, and
    # everything disabled, where clicks and drags do nothing, in the light theme and then the
    # dark one.
    "widgets-mouse": [
        serial("widgets"),
        check("widgets"),                       # the window as it opens
        click(430, 312),                        # radio group: Large
        click(622, 368),                        # segmented control: Month
        click(194, 324),                        # Show seconds: off, on its box
        click(260, 348),                        # Snap to edges: on, on its text
        drag(502, 424, 590, 424),               # the slider's thumb from 4 to 9
        click(622, 368),                        # the chosen segment again: no change
        move(590, 424),                         # back to where the drag left the pointer
        check("widgets-mouse"),                 # the status line still shows the slider
        press(226, 268),                        # OK, held down
        check("widgets-pressed"),
        move(226, 300),                         # off the button, still held
        release(),
        check("widgets-released-outside"),      # no click: the status line stays
        click(194, 372),                        # Disable controls
        check("widgets-disabled"),
        click(430, 264),                        # disabled: Small
        click(226, 268),                        # disabled: OK
        drag(590, 424, 450, 424),               # disabled: the slider
        click(194, 324),                        # disabled: Show seconds
        move(194, 372),                         # back on Disable controls, as before
        serial("theme dark"),                   # nothing above may have changed
        check("widgets-disabled-dark"),
        click(194, 372),                        # Disable controls again
        press(314, 268),                        # Cancel, held down
        check("widgets-pressed-dark"),
        release(),
        check("widgets-clicked-dark"),
    ],
    # The Widgets window, driven with the keyboard: Tab and Shift+Tab move the focus round,
    # the arrows, End and Space change the focused widget, and Enter runs the primary
    # button from a checkbox.
    "widgets-keys": [
        serial("widgets", until="Opened the Widgets window."),
        key("tab"),                             # OK, the first widget
        check("widgets-focus-ok"),
        key("shift-tab"),                       # round to the swatches, the last
        key("shift-tab", "shift-tab", "shift-tab", "shift-tab"),  # scrollbar, list, text, slider
        key("right", "right", "end"),           # 4, 5, 6, then 10
        check("widgets-focus-slider"),
        key("shift-tab", "right"),              # segmented control: Week
        key("shift-tab", "down"),               # radio group: Large
        key("shift-tab", "shift-tab", "spc"),   # Snap to edges: on
        check("widgets-keys"),
        key("ret"),                             # OK, the primary button
        check("widgets-enter"),
        serial("theme dark"),
        check("widgets-keys-dark"),
    ],
    # The Widgets window's text field: a click puts the caret there, typing inserts at the
    # caret, Backspace and Delete remove a character, and the arrows, Home and End move the
    # caret. Text longer than the field scrolls, and the field takes at most 40 characters.
    # Enter submits the text, and the gallery then empties the buffer behind the field's back,
    # with the caret at the end of the old text: the field must draw and edit it safely.
    "widgets-text": [
        serial("widgets", until="Opened the Widgets window."),
        click(300, 428),                        # the empty field: the caret at its start
        check("widgets-text-focused"),          # at once, before any key
        keys("hello world"),                    # a space, not a click of anything
        check("widgets-text-typed"),
        key(*["left"] * 5, "backspace"),        # the space before "world"
        keys(", "),                             # "hello, world"
        key("home", "delete"),                  # "ello, world"
        keys("H"),                              # "Hello, world", the caret after the H
        check("widgets-text-edited"),
        click(233, 428),                        # between "Hello" and ","
        keys(" there"),                         # "Hello there, world"
        check("widgets-text-clicked"),
        key("end"),
        keys(" and goodbye to all of that"),    # " that" goes past 40 characters
        check("widgets-text-full"),             # scrolled: the end and the caret show
        key("home"),                            # scrolled back to the start
        serial("theme dark"),
        check("widgets-text-home-dark"),
        key("end"),                             # the caret at 40, scrolled by 14
        key("ret"),                             # submits the text, then the buffer is emptied
        check("widgets-text-submitted-dark"),   # the placeholder, the caret at the start
        key("backspace"),                       # with the old caret, out of bounds
        keys("ok"),
        check("widgets-text-retyped-dark"),
    ],
    # The Widgets window's list and scrollbars: a click and the arrow keys choose an item, and
    # the list scrolls to show it; the scrollbar's track pages and its thumb drags. Then the
    # scrollbar on its own, with the mouse and the keys.
    "widgets-list": [
        serial("widgets", until="Opened the Widgets window."),
        click(720, 307),                        # the list's third row: March
        move(720, 347),                         # May, under the pointer
        check("widgets-list-clicked"),
        key("down", "down", "down", "down"),    # July, past the last row: the list scrolls
        check("widgets-list-keys"),             # the list's border shows the focus
        key("end", "up"),                       # December, then November
        click(835, 265),                        # the track above the thumb: a page up
        move(835, 270),                         # the thumb, at the top now, under the pointer
        check("widgets-list-paged"),            # November out of view, still chosen
        press(835, 280),                        # the thumb
        move(835, 309),                         # dragged 29 px down: April at the top
        check("widgets-list-dragging"),
        release(),
        key("down"),                            # December: scrolled back into view
        check("widgets-list-scrolled-back"),
        click(872, 360),                        # the scrollbar's track below its thumb: 0 to 5
        click(872, 370),                        # 5 to 10
        check("widgets-scrollbar-paged"),
        drag(872, 330, 872, 313),               # its thumb, 17 px up: 7
        check("widgets-scrollbar-dragged"),
        key("down", "end", "down"),             # 8, then 15, the last
        serial("theme dark"),
        check("widgets-scrollbar-keys-dark"),
    ],
    # The Widgets window's swatches, chosen with the mouse and the keys.
    "widgets-swatches": [
        serial("widgets", until="Opened the Widgets window."),
        click(718, 428),                        # teal
        move(750, 428),                         # green, under the pointer
        check("widgets-swatch-clicked"),
        press(782, 428),                        # purple, held down
        check("widgets-swatch-pressed"),
        move(782, 470),                         # off it
        release(),                              # not a click: teal stays
        key("right"),                           # green, with the focus ring
        check("widgets-swatch-keys"),
        key("end", "right", "left"),            # pink, which is the last, then orange
        serial("theme dark"),
        check("widgets-swatch-keys-dark"),
    ],
    # The Settings window, driven with the mouse: opened from the start menu, then the theme,
    # the accent, the wallpaper, the clock format and the mouse speed changed, each of which
    # applies at once. The speed comes last: the runner's moves assume the default speed.
    "settings-mouse": [
        click(*START_BUTTON),
        click(*MENU_SETTINGS),
        check("settings"),                      # light, blue, the Appearance page
        click(*THEME_DARK),
        check("settings-dark"),                 # the whole desktop dark
        click(*SWATCH_PURPLE),
        check("settings-purple"),               # the accent, and its name beside the swatches
        click(*PAGE_WALLPAPER),
        click(*WALLPAPER_LAGOON),
        check("settings-wallpaper"),            # the desktop and the preview lagoon
        click(*PAGE_CLOCK),
        click(*FORMAT_12H),
        check("settings-clock-12h", DESKTOP_12H),  # the taskbar wider, System's clock too
        click(*PAGE_MOUSE),
        click(*SPEED_8),                        # the thumb jumps to 8 on the press
        check("settings-speed", DESKTOP_12H),
    ],
    # The Settings window with the keyboard: opened from the start menu with End and Enter,
    # then Tab, Shift+Tab and the arrows through the pages and their controls. Then the
    # pointer at the fastest speed, and at the slowest, which the shell sets while the window
    # follows, moves twice and a fifth as far as the mouse.
    "settings-keys": [
        click(*START_BUTTON),
        key("end", "ret"),                      # Settings, the last row
        key("tab", "down"),                     # the list of pages: Wallpaper
        check("settings-keys-pages"),
        key("tab", "down", "down", "down"),     # the wallpapers: blueprint
        check("settings-keys-wallpaper"),
        key("shift-tab", "up"),                 # the pages: Appearance
        key("tab", "right"),                    # the theme: Dark
        key("tab", "end", "left"),              # the swatches: pink, then orange
        check("settings-keys-appearance-dark"),
        key("shift-tab", "shift-tab", "end"),   # the pages: Clock
        key("tab", "right"),                    # 12-hour
        check("settings-keys-clock", DESKTOP_12H),
        key("shift-tab", "up"),                 # the pages: Mouse
        key("tab", "end"),                      # the slider: 10, twice the default
        check("settings-keys-speed", DESKTOP_12H),
        nudge(100, -100),                       # from the start button at (60, 752) ...
        nudge(100, -100),                       # ... 400 right and 400 up: to (460, 352)
        check("settings-pointer-fast", DESKTOP_12H),
        serial("mouse 1", until="Mouse speed: 1"),
        nudge(25, 0),                           # a fifth of 25: to (465, 352)
        check("settings-pointer-slow", DESKTOP_12H),  # the slider and its value follow
        serial("mouse 5", until="Mouse speed: 5"),
    ],
    # The shell changes the settings while the Settings window is open, and the window
    # follows: the theme and the accent, the wallpaper, the mouse speed and the clock format,
    # each on its page. Then the window closes on its Wallpaper page and the wallpaper
    # changes: a listener left behind would repaint the preview through the freed window.
    "settings-shell": [
        click(*START_BUTTON),
        click(*MENU_SETTINGS),
        serial("theme dark", until="Theme: dark"),
        serial("accent green", until="Theme: dark, accent green"),
        check("settings-shell-appearance"),     # Dark chosen, green checked and named
        click(*PAGE_WALLPAPER),
        serial("wallpaper pegboard", until="Wallpaper: pegboard"),
        check("settings-shell-wallpaper"),      # the list and the preview
        click(*PAGE_MOUSE),
        serial("mouse 8", until="Mouse speed: 8"),
        check("settings-shell-speed"),
        serial("mouse 5", until="Mouse speed: 5"),  # back before the next move
        click(*PAGE_CLOCK),
        serial("clock 12", until="Clock: 12-hour"),
        check("settings-shell-clock-12h", DESKTOP_12H + SHELL_CLOCK_LINES),
        serial("clock 24", until="Clock: 24-hour"),
        check("settings-shell-clock-24h", DESKTOP + SHELL_CLOCK_LINES),  # the taskbar as it was
        click(*PAGE_WALLPAPER),
        click(*SETTINGS_CLOSE),
        serial("wallpaper dusk", until="Wallpaper: dusk"),
        check("settings-closed", DESKTOP + SHELL_CLOCK_LINES),
    ],
    # The page-fault panic screen, which closes the start menu so that the Terminal shows.
    "panic": [
        click(*START_BUTTON),
        serial("crash null"),
        check("panic-page-fault", DESKTOP + [PANIC_REGISTERS]),
    ],
    # The panic screen with the pointer on a taskbar button: the panic forgets the hover,
    # so the button is drawn plain.
    "panic-taskbar": [
        move(*SYSTEM_BUTTON),
        serial("crash null"),
        check("panic-taskbar-hover-cleared", DESKTOP + [PANIC_REGISTERS]),
    ],
}
