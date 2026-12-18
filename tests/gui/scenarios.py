"""What the GUI tests do: the scenarios, and the masks their screenshots share.

Each scenario boots the kernel once (light theme, blue accent, windows where the kernel
puts them, the mouse pointer in the middle of the screen) and runs its steps in order.
check("name") compares the screen with tests/gui/reference/name.png; the other steps are
input. Coordinates are screen pixels, 1024x768, from the top left corner.

To add a scenario, add an entry to SCENARIOS, run
`make guitest-update SCENARIOS=<its name>`, look at the new PNGs and commit them.
"""

from images import Rect

# ---- masks ----
# Text that differs from run to run (the clock and the uptime) or with the size of the
# kernel image (memory figures, registers), for windows where the kernel puts them at
# boot. Each covers only the characters that change; a glyph is 8x16 pixels. Everything
# outside a mask must match exactly.

TASKBAR_CLOCK = Rect(970, 744, 40, 16)          # taskbar clock, minutes and seconds
SYSTEM_MEMORY = Rect(784, 92, 80, 34)           # System window, Used and Free figures
SYSTEM_UPTIME = Rect(800, 146, 40, 16)          # System window, Uptime minutes and seconds
SYSTEM_CLOCK = Rect(808, 164, 40, 16)           # System window, Clock minutes and seconds
TERMINAL_FREE_FRAMES = Rect(136, 112, 48, 16)   # Terminal, free page frames at boot
PANIC_REGISTERS = Rect(32, 256, 432, 48)       # Terminal, the registers on a panic screen

SYSTEM = [SYSTEM_MEMORY, SYSTEM_UPTIME, SYSTEM_CLOCK]
DESKTOP = [TASKBAR_CLOCK, *SYSTEM, TERMINAL_FREE_FRAMES]


# ---- steps ----

def check(name, masks=DESKTOP):
    """Waits until the screen matches reference/<name>.png outside the masks."""
    return lambda desktop: desktop.check(name, masks)


def click(x, y):
    """Moves the mouse pointer to (x, y) and clicks the left button."""
    return lambda desktop: desktop.click(x, y)


def drag(x0, y0, x1, y1):
    """Presses the left button at (x0, y0), moves to (x1, y1) and lets go."""
    return lambda desktop: desktop.drag(x0, y0, x1, y1)


def keys(text):
    """Types text on the PS/2 keyboard (sendkey); "\\n" is Enter. The Terminal gets it
    only while it has the focus."""
    return lambda desktop: desktop.keys(text)


def serial(line):
    """Types line and Enter into the serial port, which always reaches the shell."""
    return lambda desktop: desktop.serial(line)


# ---- scenarios ----

SCENARIOS = {
    # The window manager: focus, close, reopen and move.
    "windows": [
        check("desktop"),                       # the desktop after boot
        click(800, 52),                         # System's title bar
        check("system-focused"),
        click(994, 242),                        # Welcome's x button
        check("welcome-closed"),
        click(430, 752),                        # Welcome's taskbar button
        check("welcome-reopened"),
        drag(300, 52, 400, 202),                # Terminal's title bar, 100 right, 150 down
        check("terminal-dragged", [TASKBAR_CLOCK, *SYSTEM, TERMINAL_FREE_FRAMES.moved(100, 150)]),
    ],
    # The dark theme, typed into the Terminal, which has the focus after boot.
    "dark": [
        keys("theme dark\n"),
        check("theme-dark"),
    ],
    # A non-blue accent.
    "accent": [
        serial("accent orange"),
        check("accent-orange"),
    ],
    # The page-fault panic screen.
    "panic": [
        serial("crash null"),
        check("panic-page-fault", DESKTOP + [PANIC_REGISTERS]),
    ],
}
