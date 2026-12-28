"""Where things are on the screen, by name: windows, the taskbar and its buttons, the start
menu and its rows. The scenarios click on them, and the checks compare them.

They are where the kernel should put things, not where it did: a check that asked the kernel
would follow a window that opened in the wrong place. So a change of the layout, such as another
window at boot or a new app in the start menu, needs an edit here, mostly in OPEN_AT_BOOT or
START_MENU_APPS, and the rest follows.

The names are for the default resolution. Mode, at the end, finds what is at the right and the
bottom edge of another one.
"""

import copy

from images import Rect

SCREEN_W, SCREEN_H = 1024, 768

# Sizes from src/gui/theme.c.
BORDER, TITLE_H = 2, 24
BUTTON_SIZE, BUTTON_GAP = 16, 4         # in the title bar
TASKBAR_H, TASKBAR_INSET = 32, 4
TASKBAR_BUTTON_X, TASKBAR_BUTTON_W, TASKBAR_BUTTON_GAP = 124, 120, 8
MENU_W, MENU_ROW_H = 160, 24
MENU_ROWS_IN = BORDER + 2               # from the menu's edge to its rows


class Region(Rect):
    """A part of the screen that a check compares, with the masks inside it: text that differs
    from run to run, or with the size of the kernel image."""

    def __init__(self, x, y, w, h, masks=()):
        super().__init__(x, y, w, h)
        self.masks = list(masks)

    @property
    def center(self):
        return self.x + self.w // 2, self.y + self.h // 2

    def moved(self, dx, dy):
        region = copy.copy(self)
        region.x, region.y = self.x + dx, self.y + dy
        region.masks = [m.moved(dx, dy) for m in self.masks]
        return region

    def resized(self, left=0, right=0, bottom=0):
        """The region with its edges moved out by so many pixels, or in if negative. The masks
        keep their distance from the top left corner, as the text in a window does."""
        region = self.moved(-left, 0)
        region.w, region.h = self.w + left + right, self.h + bottom
        return region

    def masked(self, *masks):
        region = copy.copy(self)
        region.masks = self.masks + list(masks)
        return region

    def on_screen(self, on=None):
        """The part of the region that is on the desktop, for a window dragged past an edge. on
        is the mode, if it is not the default."""
        w, h = (on.w, on.h) if on else (SCREEN_W, SCREEN_H)
        x0, y0 = max(self.x, 0), max(self.y, 0)
        x1, y1 = min(self.x + self.w, w), min(self.y + self.h, h - TASKBAR_H)
        return Region(x0, y0, x1 - x0, y1 - y0, self.masks)

    def problem(self, mode):
        """Why a check of this region in that mode would prove nothing, or None."""
        if self.w <= 0 or self.h <= 0:
            return f"the region {self} is empty"
        if self.x < 0 or self.y < 0 or self.x + self.w > mode.w or self.y + self.h > mode.h:
            return f"the region {self} is not all on the screen"
        return None

    def hidden_by(self, masks):
        """Whether the masks, together, leave nothing of the region to compare."""
        left = [self]
        for m in masks:
            left = [part for r in left for part in r.without(m)]
        return not left


class Window(Region):
    """A window's frame, where the kernel opens it: the arguments are those of its wm_create."""

    def __init__(self, title, x, y, content_w, content_h, resizable=True):
        super().__init__(x, y, content_w + 2 * BORDER, content_h + TITLE_H + BORDER)
        self.title = title
        self.resizable = resizable

    def inside(self, x, y, w, h):
        """A rectangle at (x, y) from the top left corner of the frame."""
        return Rect(self.x + x, self.y + y, w, h)

    @property
    def title_bar(self):
        return Region(self.x, self.y, self.w, TITLE_H)

    def _button(self, slot):                            # counted from the right
        right = self.x + self.w - BORDER - BUTTON_GAP
        return Region(right - BUTTON_SIZE - slot * (BUTTON_SIZE + BUTTON_GAP),
                      self.y + (TITLE_H - BUTTON_SIZE) // 2, BUTTON_SIZE, BUTTON_SIZE)

    @property
    def close(self):
        return self._button(0)

    @property
    def maximize(self):
        if not self.resizable:
            raise ValueError(f"{self.title} has no maximize button")
        return self._button(1)

    @property
    def minimize(self):
        return self._button(2 if self.resizable else 1)


# ---- windows ----
# A glyph is 8x16 pixels, and a mask covers only the characters that change.

TERMINAL = Window("Terminal", 30, 40, 640, 400, resizable=False)
TERMINAL_FREE_FRAMES = TERMINAL.inside(106, 72, 48, 16)     # free page frames in the boot messages
SYSTEM = Window("System", 680, 212, 300, 148)
SYSTEM = SYSTEM.masked(SYSTEM.inside(84, 52, 80, 34),       # the Used and Free figures
                       SYSTEM.inside(100, 106, 40, 16),     # Uptime's minutes and seconds
                       SYSTEM.inside(108, 124, 40, 16))     # Clock's, in either format
WELCOME = Window("Welcome", 680, 40, 324, 130)
WIDGETS = Window("Widgets", 172, 200, 776, 276)
SETTINGS = Window("Settings", 264, 244, 488, 220, resizable=False)
# While it asks whether to keep a resolution: the seconds that are left.
SETTINGS_ASKING = SETTINGS.masked(SETTINGS.inside(406, 142, 40, 16))
FILES = Window("Files", 252, 132, 520, 356)
EDITOR = Window("Text Editor", 280, 84, 692, 440)


def _maximized(w, h):
    """A maximized window fills the desktop, down to the taskbar."""
    return Window("maximized", 0, 0, w - 2 * BORDER, h - TASKBAR_H - TITLE_H - BORDER)


MAXIMIZED = _maximized(SCREEN_W, SCREEN_H)

# What the desktop starts with, in the order the windows are created (start_apps in gui.c).
OPEN_AT_BOOT = [TERMINAL, WELCOME]

# ---- the desktop ----
# The strips above and below the windows that are open at boot.

ABOVE_WINDOWS = Region(0, 0, SCREEN_W, min(w.y for w in OPEN_AT_BOOT))
WINDOWS_END = max(w.y + w.h for w in OPEN_AT_BOOT)
BELOW_WINDOWS = Region(0, WINDOWS_END, SCREEN_W, SCREEN_H - TASKBAR_H - WINDOWS_END)

# ---- the taskbar ----

TASKBAR_Y = SCREEN_H - TASKBAR_H
CLOCK = Region(940, TASKBAR_Y, 84, TASKBAR_H, [Rect(970, 744, 40, 16)])     # minutes and seconds
# The 12-hour clock's area is 24 px wider to the left, and its text ends where the 24-hour
# one does: the minutes and seconds are 3 characters further left, and AM or PM stays in.
CLOCK_12H = Region(CLOCK.x - 24, TASKBAR_Y, CLOCK.w + 24, TASKBAR_H, [Rect(946, 744, 40, 16)])
TASKBAR = Region(0, TASKBAR_Y, SCREEN_W, TASKBAR_H, CLOCK.masks)
START_BUTTON = Region(4, TASKBAR_Y + TASKBAR_INSET, 112, TASKBAR_H - 2 * TASKBAR_INSET)


def taskbar_button(window, opened=OPEN_AT_BOOT):
    """The window's button. The buttons are in the order in which the windows were opened: give
    the others, in that order, if they are not just those that are open at boot. A window that
    is not among them was opened last."""
    titles = [w.title for w in opened]
    i = titles.index(window.title) if window.title in titles else len(titles)
    return Region(TASKBAR_BUTTON_X + i * (TASKBAR_BUTTON_W + TASKBAR_BUTTON_GAP),
                  START_BUTTON.y, TASKBAR_BUTTON_W, START_BUTTON.h)


# ---- what changes by itself ----
# The clock, in either format, and System's figures where it opens. The pointer moves in most
# steps: its picture is this large, from its tip (cursor_shape in gfx.c), and starts in the middle.

ALWAYS_CHANGING = [*CLOCK.masks, *CLOCK_12H.masks, *SYSTEM.masks]
POINTER = Rect(0, 0, 12, 19)

# ---- the start menu ----

# Its order, see gui.c.
START_MENU_APPS = [TERMINAL, FILES, EDITOR, SYSTEM, WELCOME, WIDGETS, SETTINGS]


def _menu(apps):
    h = 2 * MENU_ROWS_IN + apps * MENU_ROW_H
    return Region(START_BUTTON.x, TASKBAR_Y - TASKBAR_INSET - h, MENU_W, h)


START_MENU = _menu(len(START_MENU_APPS))
# Where the menu was, once it has closed: with room for nine apps, so that a new one leaves the
# references alone.
CLOSED_START_MENU = _menu(max(9, len(START_MENU_APPS)))


def menu_row(window):
    """The row of the window's app."""
    i = [w.title for w in START_MENU_APPS].index(window.title)
    return Region(START_MENU.x + MENU_ROWS_IN, START_MENU.y + MENU_ROWS_IN + i * MENU_ROW_H,
                  MENU_W - 2 * MENU_ROWS_IN, MENU_ROW_H)


# ---- the whole screen, and other resolutions ----

class Mode:
    """A resolution of the screen."""

    def __init__(self, w, h):
        self.w, self.h = w, h
        self.maximized = _maximized(w, h)
        self.clock = CLOCK.moved(w - SCREEN_W, h - SCREEN_H)

    def __str__(self):
        return f"{self.w}x{self.h}"

    def low(self, region):
        """Where a region at the bottom left of the default screen is: the start button, the
        start menu and its rows, and the windows' buttons."""
        return region.moved(0, self.h - SCREEN_H)


DEFAULT = Mode(SCREEN_W, SCREEN_H)
SMALL = Mode(800, 600)                  # the smallest and the largest that Settings offers
LARGE = Mode(1920, 1080)
MIDDLE = Mode(1280, 720)                # a little wider than the default, and not as high
# The ones between LARGE and DEFAULT, from the largest on.
BETWEEN = [Mode(1680, 1050), Mode(1600, 900), Mode(1440, 900), Mode(1360, 768), Mode(1280, 1024),
           Mode(1280, 800), Mode(1280, 720), Mode(1152, 864)]


def screen(*windows, clock=None, on=DEFAULT):
    """The whole screen, with the masks of the clock and of the windows on it: give those that
    are open, where they are now."""
    return Region(0, 0, on.w, on.h,
                  [m for part in (clock or on.clock, *windows) for m in part.masks])
