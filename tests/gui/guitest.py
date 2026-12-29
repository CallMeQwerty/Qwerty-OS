#!/usr/bin/env python3
"""GUI tests: boots the kernel in QEMU without a display, drives the desktop with real
mouse and keyboard input through the QEMU monitor (and with typing over the serial port),
and compares parts of the screen pixel by pixel with the PNGs in tests/gui/reference/.
scenarios.py lists the scenarios and which regions each check compares, and places.py says
where those are and masks what changes from run to run, such as the clock. Scenarios run at
the same time, each in a QEMU of its own.

    guitest.py --kernel K [--qemu Q] [--out DIR] [--jobs N] [--update] [SCENARIO ...]

Without --update, a check passes once its regions have matched its reference outside the
masks for HOLD seconds, across a tick of the clock. It fails once they have stopped changing
without a match, or after GUITEST_TIMEOUT seconds (default 30). For each failure it writes
images to the --out directory, which must be inside build/, and prints how many pixels differ
and where: NAME.expected.png and NAME.actual.png show the regions, NAME.diff.png and
NAME.screen.png the whole screen. With --update, every check waits until its regions stop
changing and writes them as the new reference, unless they match the old one outside the
masks, and prints and draws what changed. With --update and the names of scenarios, it also
takes a screenshot after every step, and lists for each check where the steps before it changed
the screen but the check does not compare it: NAME.uncompared.png.
"""

import argparse
import io
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import traceback
from collections import namedtuple
from concurrent.futures import ThreadPoolExecutor

sys.dont_write_bytecode = True                          # no __pycache__ in tests/gui/

import images  # noqa: E402
import scenarios  # noqa: E402
from places import ALWAYS_CHANGING, DEFAULT, POINTER  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
REFERENCE_DIR = os.path.join(HERE, "reference")
BUILD_DIR = os.path.normpath(os.path.join(HERE, "..", "..", "build"))
CHECK_NAME = re.compile(r"[a-z0-9-]+")                  # also the reference file's name
OUT_SUFFIXES = (".expected.png", ".actual.png", ".diff.png", ".screen.png", ".masks.png",
                ".uncompared.png")

# The clock starts at 12:00:00 and runs with the virtual machine, so it reads 12:0x:xx in
# every run; the masks hide its minutes and seconds. -m 3G as in `make run` and `make test`.
QEMU_OPTIONS = ["-m", "3G", "-rtc", "base=2026-01-01T12:00:00,clock=vm",
                "-display", "none", "-no-reboot"]

# Scenarios in scenarios.DISKS have a new disk, made as `make run` makes it. FAT32 needs 33 MiB.
MAKE_DISK = os.path.join(HERE, "..", "..", "tools", "make-disk.sh")
DISK_SIZE = "40M"

# QEMU's PS/2 mouse sends at most 127 pixels per packet and keeps the rest of a larger
# move until its 16-byte queue has room, so a move goes in steps of up to 100 pixels with a
# pause after each, in which the kernel reads the packet. The runner assumes that the
# kernel moves the pointer 1:1 with the PS/2 counts, without acceleration, which is the
# default mouse speed, 5. A scenario that changes the speed moves the mouse with nudge(),
# and sets the speed back with `mouse 5` before it moves it otherwise again.
MOUSE_STEP = 100
INPUT_PAUSE = 0.02
SENDKEY_TIME = 0.2      # sendkey puts a key in a queue, and hold_key waits this long for each.
                        # QEMU takes 10 ms after each press and each release, so 60 ms for three
                        # keys at once; the rest is for a slow computer

POLL = 0.05             # seconds between screenshots while waiting
HOLD = 1.2              # a check passes once the screen has matched this long: across a
                        # clock tick, so a repaint once a second cannot undo the match
SETTLE = 1.5            # --update: how long the screen must stay the same; >= HOLD
STEP_SETTLE = 0.3       # the same after a step, for the list of uncompared changes
GIVE_UP = 3.0           # a check fails once the screen has stayed the same this long
TIMEOUT = float(os.environ.get("GUITEST_TIMEOUT", "30"))
ENDING = 3.0            # how long a QEMU that has closed its monitor may take to end
LAST_LINES = 10         # how much of its output the error shows if there is no desktop yet
# How many scenarios run at the same time. They mostly wait, so a CPU has room for two. More
# than 8 gain little, as the longest scenario alone takes 25 s, and would crowd out whatever
# else runs on the machine.
JOBS_PER_CPU = 2
MAX_JOBS = 8
MAX_PLACES = 8          # how many uncompared places the list names for a step

STOP_SIGNALS = (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)

# sendkey names for the characters keys() can type; letters and digits are their own.
KEY_NAMES = {" ": "spc", "\n": "ret", "-": "minus", "=": "equal", ".": "dot", ",": "comma",
             "/": "slash", ";": "semicolon", "'": "apostrophe", "_": "shift-minus",
             "|": "shift-backslash", "\\": "backslash"}


# A screenshot after a step, for the list of uncompared changes. pointer: what the mouse
# pointer's picture covers, or None if the runner does not know where it is.
Shot = namedtuple("Shot", "screen pointer")


class TestError(Exception):
    """The scenario cannot go on, for example because QEMU exited."""


def key_name(ch):
    if ch in KEY_NAMES:
        return KEY_NAMES[ch]
    if ch.isascii() and (ch.islower() or ch.isdigit()):
        return ch
    if ch.isascii() and ch.isupper():
        return "shift-" + ch.lower()
    raise ValueError(f"keys() cannot type {ch!r}; add it to KEY_NAMES")


class Machines:
    """The QEMU processes that are running. Each scenario starts and ends its own in its own
    thread; stop() ends them all from the main thread, which is where signals arrive."""

    def __init__(self):
        self.lock = threading.Lock()
        self.running = set()
        self.stopped = False

    def start(self, command):
        with self.lock:                                 # so stop() misses no new process
            if self.stopped:
                raise TestError("the run was stopped")
            proc = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT)
            self.running.add(proc)
            return proc

    def end(self, proc):
        proc.kill()                                     # does nothing if it has exited
        proc.wait()
        with self.lock:
            self.running.discard(proc)

    def stop(self):
        """Kills every QEMU and starts no more. The scenarios then fail at their next step and
        clean up after themselves."""
        with self.lock:
            self.stopped = True
            for proc in self.running:
                proc.kill()


class Desktop:
    """The kernel in QEMU, from its boot on. Input goes through QMP: the monitor commands
    mouse_move, mouse_button and sendkey. Typed lines go to the serial port."""

    def __init__(self, tester):
        self.tester = tester
        self.lock = threading.Lock()
        self.last_check = None                          # (name, screen) of the last check
        self.late = None                                # see must_have_taken
        self.shots = []                                 # one at the last check, or at boot, and
                                                        # one after each step since
        self.proc = None
        self.reader = None                              # the thread that reads the serial port
        self.qmp_sock = None
        self.dir = tempfile.mkdtemp(dir=tester.tmp)
        self.shot_path = os.path.join(self.dir, "screen.ppm")
        self.disk = os.path.join(self.dir, "disk.img") if tester.name in scenarios.DISKS else None
        try:
            if self.disk:
                subprocess.run(["sh", MAKE_DISK, self.disk, DISK_SIZE], check=True,
                               stdout=subprocess.DEVNULL)
            self._start()
        except TestError as e:                          # run() prints the output of a Desktop,
            self.close()                                # and this one does not get that far
            raise TestError(f"{e}. {self._last_lines()}") from e
        except BaseException:
            self.close()
            raise

    # ---- QEMU ----

    def _start(self, mode=DEFAULT):
        """Boots the kernel, and waits for the desktop in that resolution."""
        self.serial_log = b""
        self.mode = mode
        self.mouse = None                               # unknown until the first move
        self.pointer = POINTER.moved(mode.w // 2, mode.h // 2)      # see Shot
        self.changing = [*ALWAYS_CHANGING, *mode.clock.masks]   # and the masks of the checks so far
        self.keys_sent = 0                              # when the keys in the queue are through
        sock_path = os.path.join(self.dir, "qmp.sock")
        disk = ["-drive", ",".join([f"if=ide,index=0,media=disk,format=raw,file={self.disk}",
                                    *scenarios.DRIVES.get(self.tester.name, "").split()])]
        files = scenarios.FILES_AT_BOOT.get(self.tester.name)
        self.proc = self.tester.machines.start(
            [self.tester.qemu, "-kernel", self.tester.kernel, *QEMU_OPTIONS,
             *scenarios.MACHINES.get(self.tester.name, []), *(disk if self.disk else []),
             "-serial", "stdio", "-qmp", f"unix:{sock_path},server=on,wait=off",
             *(["-initrd", self._archive(files)] if files else [])])
        self.reader = threading.Thread(target=self._read_serial, daemon=True)
        self.reader.start()
        self._connect(sock_path)
        # The kernel clears the UART FIFO when it sets up COM1, so nothing may be typed
        # before the first prompt; the desktop is painted right after it.
        self._wait("the shell prompt", lambda: re.search(r"(^|\n)> ", self.log_text()))
        if mode != DEFAULT:
            self.switched_to(mode)

    def _kill(self):
        if self.proc:
            self.tester.machines.end(self.proc)
        if self.reader:
            self.reader.join()
        if self.qmp_sock:
            self.qmp_sock.close()

    def restart(self, mode, damage=()):
        """Kills QEMU, which is what closing its window comes to, and boots again with the same
        disk, which must bring up the desktop in that resolution. damage: pairs of bytes of the
        same length; the first of each become the second, wherever they are on the disk."""
        self._kill()
        if damage:
            with open(self.disk, "r+b") as f:
                data = f.read()
                for old, new in damage:
                    if len(old) != len(new) or old not in data:
                        raise TestError(f"cannot replace {old} on the disk with {new}")
                    data = data.replace(old, new)
                f.seek(0)
                f.write(data)
        self._start(mode)

    def leave(self, command):
        """Runs a shell command that must end QEMU. After it, only restart() works."""
        self.serial(command)
        try:
            self.proc.wait(TIMEOUT)
        except subprocess.TimeoutExpired:
            raise TestError(f"QEMU still runs {TIMEOUT:.0f} s after {command!r}") from None

    def _archive(self, files):
        """Packs files, contents by path, as the kernel's initial files."""
        path = os.path.join(self.dir, "initrd.tar")
        with tarfile.open(path, "w", format=tarfile.USTAR_FORMAT) as archive:
            for name, data in files.items():
                entry = tarfile.TarInfo(name.lstrip("/"))
                entry.size = len(data)
                archive.addfile(entry, io.BytesIO(data))
        return path

    def _read_serial(self):
        while True:
            data = os.read(self.proc.stdout.fileno(), 4096)
            if not data:
                return
            with self.lock:
                self.serial_log += data

    def log_text(self):
        with self.lock:
            return self.serial_log.decode("utf-8", "replace").replace("\r", "")

    def _last_lines(self):
        """What came last over the serial port and from QEMU itself, for an error message."""
        lines = [line for line in self.log_text().split("\n") if line.strip()]
        if not lines:
            return "There was no output."
        return "\n        ".join(["The last output:", *lines[-LAST_LINES:]])

    def _check_running(self, doing, seconds=0):
        """Raises an error that says how QEMU ended, if it has, or does so within seconds."""
        try:
            status = self.proc.wait(seconds)
        except subprocess.TimeoutExpired:
            return
        self.reader.join(ENDING)                        # until it has read all of the output
        how = (f"exited with status {status}" if status >= 0 else
               f"was ended by signal {-status} ({signal.strsignal(-status)})")
        raise TestError(f"QEMU {how} while {doing}")

    def _wait(self, what, condition, seconds=TIMEOUT):
        deadline = time.monotonic() + seconds
        while not condition():
            self._check_running(f"waiting for {what}")
            if time.monotonic() > deadline:
                raise TestError(f"timed out after {seconds:.0f} s waiting for {what}")
            time.sleep(POLL)

    def _connect(self, sock_path):
        deadline = time.monotonic() + TIMEOUT
        while True:
            self._check_running("connecting to the QEMU monitor")
            sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                sock.connect(sock_path)
                break
            except OSError:
                sock.close()
                if time.monotonic() > deadline:
                    raise TestError("could not connect to the QEMU monitor")
                time.sleep(POLL)
        sock.settimeout(TIMEOUT)
        self.qmp_sock = sock
        self.qmp_file = sock.makefile("rw", encoding="utf-8", newline="\n")
        greeting = self._read_reply("waiting for the greeting of the QEMU monitor")
        if "QMP" not in greeting:
            raise TestError(f"the QEMU monitor sent {greeting} instead of a greeting")
        self.qmp("qmp_capabilities")

    def _read_reply(self, doing):
        """The next message from the QEMU monitor."""
        try:
            line = self.qmp_file.readline()
        except socket.timeout as e:
            self._check_running(doing)
            raise TestError(f"no answer from QEMU for {TIMEOUT:.0f} s while {doing}") from e
        except OSError:                                 # QEMU ended before it took the connection
            line = ""
        if not line.endswith("\n"):
            # The connection is closed, usually because QEMU is ending. That can take a moment.
            self._check_running(doing, ENDING)
            raise TestError(f"QEMU closed the connection to its monitor while {doing}, but it "
                            "still runs")
        return json.loads(line)

    def qmp(self, command, **arguments):
        message = {"execute": command}
        if arguments:
            message["arguments"] = arguments
        try:
            self.qmp_file.write(json.dumps(message) + "\n")
            self.qmp_file.flush()
        except OSError as e:
            self._check_running(f"running {command}", ENDING)
            raise TestError(f"could not send {command} to QEMU: {e}") from e
        while True:
            reply = self._read_reply(f"running {command}")
            if "return" in reply:
                return reply["return"]
            if "error" in reply:
                raise TestError(f"QEMU {command}: {reply['error'].get('desc')}")
            # Anything else is an asynchronous event: skip it.

    def monitor(self, command_line):
        """Runs a human monitor command, such as mouse_move 10 -5."""
        output = self.qmp("human-monitor-command", **{"command-line": command_line})
        if output.strip():
            raise TestError(f"QEMU {command_line}: {output.strip()}")
        time.sleep(INPUT_PAUSE)

    def close(self):
        self._kill()
        shutil.rmtree(self.dir, ignore_errors=True)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    # ---- input, for the steps in scenarios.py ----

    def _move_by(self, dx, dy):
        while dx or dy:
            step_x = max(-MOUSE_STEP, min(MOUSE_STEP, dx))
            step_y = max(-MOUSE_STEP, min(MOUSE_STEP, dy))
            self.monitor(f"mouse_move {step_x} {step_y}")
            dx -= step_x
            dy -= step_y

    def move(self, x, y):
        """Moves the mouse pointer to (x, y). The first move pushes it into the top left
        corner, where the kernel stops it, so the tests do not depend on where it starts."""
        if not (0 <= x < self.mode.w and 0 <= y < self.mode.h):
            raise ValueError(f"({x}, {y}) is off the screen")
        if self.mouse is None:
            self._move_by(-self.mode.w, -self.mode.h)
            self.mouse = (0, 0)
        self._move_by(x - self.mouse[0], y - self.mouse[1])
        self.mouse = (x, y)
        self.pointer = POINTER.moved(x, y)

    def nudge(self, dx, dy):
        """Moves the mouse by dx, dy PS/2 counts, up to MOUSE_STEP each, at another mouse
        speed than the default: the pointer moves as far as the speed takes it, so a check
        shows where it went. The runner then no longer knows where the pointer is, and the
        next move() pushes it into the top left corner again, which needs the default speed
        back first."""
        if max(abs(dx), abs(dy)) > MOUSE_STEP:
            raise ValueError(f"nudge({dx}, {dy}) is more than {MOUSE_STEP} counts")
        self.monitor(f"mouse_move {dx} {dy}")
        self.mouse = None
        self.pointer = None

    def click(self, x, y):
        self.press(x, y)
        self.release()

    def drag(self, x0, y0, x1, y1):
        self.press(x0, y0)
        self.move(x1, y1)
        self.release()

    def press(self, x, y):
        """Moves to (x, y) and holds the left button down."""
        self.move(x, y)
        self.pressed = time.monotonic()                 # at the latest, for must_have_taken
        self.monitor("mouse_button 1")

    def release(self):
        self.monitor("mouse_button 0")

    def must_have_taken(self, seconds, since, what):
        """For input that has to come within so many seconds, which end now. If this computer was
        too slow for that, the kernel was right to take it as something else. A check that matches
        after it is still good, but one that fails says so, and --update writes no reference."""
        took = time.monotonic() - since
        if took > seconds:
            self.late = (f"the test itself was too slow, which can be why: "
                         f"{what} took {took:.2f} s, and must take less than {seconds} s")

    def keys(self, text):
        self.sendkeys(key_name(ch) for ch in text)

    def sendkeys(self, names):
        """Presses keys by their sendkey names, such as tab, shift-tab or left."""
        for name in names:
            self.monitor(f"sendkey {name}")
            self.keys_sent = max(self.keys_sent, time.monotonic()) + SENDKEY_TIME

    def hold_key(self, name, repeats, meanwhile=None, ctrl=False):
        """Holds a key down, by its QEMU key code such as ret, until it has repeated that often,
        and lets it go. With meanwhile, runs that step then and lets the key repeat as often again
        first. With ctrl, Ctrl is down all the time. A keyboard repeats a key by sending its press
        again. These events do not go through sendkey's queue, so this waits until the queue is
        empty. The keys are up when this returns."""
        def send(down, code=name):
            self.qmp("input-send-event", events=[{"type": "key", "data": {
                "down": down, "key": {"type": "qcode", "data": code}}}])
            time.sleep(INPUT_PAUSE)

        time.sleep(max(0, self.keys_sent - time.monotonic()))
        if ctrl:
            send(True, "ctrl")
        for _ in range(1 + repeats):
            send(True)
        if meanwhile:
            meanwhile(self)
            for _ in range(repeats):
                send(True)
        send(False)
        if ctrl:
            send(False, "ctrl")

    def serial(self, line, until=None):
        """Types line and Enter into the serial port. With until, waits until the serial
        output has that text once more than before, so that input after it comes after the
        command has run: keys sent at once could reach the window that had the focus
        before the command opened another."""
        self._check_running("typing into the serial port")
        seen = self.log_text().count(until) if until else 0
        self.proc.stdin.write(line.encode() + b"\r")
        self.proc.stdin.flush()
        if until:
            self._wait(repr(until), lambda: self.log_text().count(until) > seen)

    def printed(self, text):
        """Waits until the serial output has that text, wherever it is."""
        self._wait(repr(text), lambda: text in self.log_text())

    def switched_to(self, mode, seconds=TIMEOUT):
        """Waits until the screen has this resolution. The pointer is where it was, or at the
        nearest edge."""
        self.not_switched = time.monotonic()            # when it still had the old one

        def has_mode():
            before = time.monotonic()
            if images.size(self.screenshot()) == (mode.w, mode.h):
                return True
            self.not_switched = before
            return False
        self._wait(f"the resolution {mode}", has_mode, seconds)
        self.switched = time.monotonic()
        self.mode = mode
        self.changing = [*ALWAYS_CHANGING, *mode.clock.masks]
        if self.mouse:
            self.mouse = min(self.mouse[0], mode.w - 1), min(self.mouse[1], mode.h - 1)
            self.pointer = POINTER.moved(*self.mouse)

    def went_back(self, mode):
        """The same after an answer that goes back to the resolution before. It must be there 10 s
        after the last switch, or the answer may have been missed: the kernel goes back by itself
        after 15 s."""
        self.switched_to(mode, max(0, self.switched + 10 - time.monotonic()))

    def heap_in_use(self):
        """What the kernel heap holds, as the shell's free command says it."""
        self.serial("free", until=" bytes free\n> ")
        return re.findall(r"\d+ bytes in use in \d+ allocations", self.log_text())[-1]

    def remember_heap(self):
        self.heap = self.heap_in_use()

    def same_heap(self):
        """The heap must hold as much as at remember_heap(), in as many blocks."""
        now = self.heap_in_use()
        if now != self.heap:
            raise TestError(f"the heap has {now}; it had {self.heap}")

    def check(self, name, regions, mode, again):
        self.tester.check(self, View(name, regions, mode), again)

    # ---- screenshots ----

    def screenshot(self):
        self._check_running("taking a screenshot")
        self.qmp("screendump", filename=self.shot_path)
        try:
            return images.read_ppm(self.shot_path)
        except ValueError as e:
            raise TestError(f"QEMU wrote a bad screenshot: {e}") from e
        finally:
            # A file that is gone at once never reaches the disk. ext4 writes one that is
            # overwritten each time, and scenarios that run together would wait for the disk.
            os.remove(self.shot_path)

    def wait_for(self, want, view):
        """Takes screenshots until view.compared() of them has been want for HOLD seconds, or
        has stayed the same, without a match, for GIVE_UP seconds, or does not match after
        TIMEOUT seconds. Returns the last screenshot and whether it matched."""
        deadline = time.monotonic() + TIMEOUT
        last, since, matched = None, time.monotonic(), None
        while True:
            before = time.monotonic()                   # so a slow screenshot adds nothing to
            shot = self.screenshot()                    # the time that the match has held
            got = view.compared(shot)
            now = time.monotonic()
            if got != last:
                last, since = got, now
            if got == want:
                matched = matched or now
                if before - matched >= HOLD:
                    return shot, True
            else:
                matched = None
                if now - since >= GIVE_UP or now > deadline:
                    return shot, False
            time.sleep(POLL)

    def settle(self, compared, seconds=SETTLE):
        """Takes screenshots until what compared() returns for them stays the same for so many
        seconds."""
        deadline = time.monotonic() + TIMEOUT
        last, since = None, time.monotonic()
        while True:
            before = time.monotonic()
            shot = self.screenshot()
            got = compared(shot)
            now = time.monotonic()
            if got != last:
                last, since = got, now
            elif before - since >= seconds:
                return shot
            if now > deadline:
                raise TestError(f"the screen kept changing for {TIMEOUT:.0f} s")
            time.sleep(POLL)

    def settled(self):
        """Waits until the screen has stopped changing, and returns a screenshot."""
        return self.settle(lambda shot: images.masked(shot, self.changing), STEP_SETTLE)

    def until_other(self, step, what, part, whole):
        """Takes the step, and waits until part of the screen shows something else. The kernel can
        still be in the middle of the repaint then: so also until whole is the same in the next
        screenshot. A busy desktop changes nothing for a while, so that alone would not do."""
        def shown(region, screen):
            return images.cropped(screen, [region]).rgb
        before = shown(part, self.screenshot())
        step(self)
        self._wait(what, lambda: shown(part, self.screenshot()) != before)
        self.settle(lambda screen: shown(whole, screen), POLL)

    def record(self):
        """Keeps what the screen shows after a step, or at boot."""
        screen = self.settled()
        if self.shots and images.size(self.shots[0].screen) != images.size(screen):
            self.shots.clear()                          # another resolution: all has changed
        self.shots.append(Shot(screen, self.pointer))


class View:
    """What a check looks at: its regions of the screen, without what their masks hide."""

    def __init__(self, name, regions, mode):
        self.name = name
        self.regions = regions
        self.mode = mode
        self.masks = [m for r in regions for m in r.masks]
        self.size = images.parts_size(regions)
        self.path = os.path.join(REFERENCE_DIR, name + ".png")

    def crop(self, screen):
        return images.cropped(screen, self.regions)

    def compared(self, screen):
        """The pixels that count, as bytes. A screen of another size matches no reference."""
        if self.wrong_size(screen):
            return screen.rgb
        masked = images.Image(screen.width, screen.height, images.masked(screen, self.masks))
        return self.crop(masked).rgb

    def wrong_size(self, screen):
        """That the screen does not have the check's resolution, or None if it has."""
        if images.size(screen) == (self.mode.w, self.mode.h):
            return None
        return f"the screen is {screen.width}x{screen.height} instead of {self.mode}"

    def misfit(self, reference):
        """Why the reference cannot be one of these regions, or None."""
        if reference is None:
            return "no reference"
        if (reference.width, reference.height) != self.size:
            return (f"the reference is {reference.width}x{reference.height}, but the check's "
                    f"regions make {self.size[0]}x{self.size[1]}")
        if not images.only_parts(reference, self.regions):
            return "the reference shows more than the check's regions: one of them was wider"
        return None

    def on(self, screen, reference):
        """screen as it should be: with the regions from the reference."""
        return images.pasted(screen, reference, self.regions)


class Tester:
    """Runs one scenario and collects its output and its results: scenarios run at the same
    time, so the main thread prints the output of each in one piece."""

    def __init__(self, args, tmp, machines, name, steps):
        self.name = name
        self.steps = steps
        self.machines = machines
        self.qemu = args.qemu
        self.tmp = tmp
        self.kernel = os.path.join(tmp, "kernel.elf")
        self.update = args.update
        self.listing = (args.update and args.scenario and   # what the checks do not compare
                        name not in scenarios.RUNNING)
        self.out = args.out
        self.lines = []
        self.took = 0.0
        self.checked = []                               # the names of the checks that ran
        self.passed = 0
        self.written = 0
        self.failed = []                                # "check: what is wrong"

    def log(self, line):
        self.lines.append(line)

    def fail(self, name, message):
        self.log(f"  FAIL  {name}: {message}")
        self.failed.append(f"{name}: {message}")

    def save(self, name, kind, image):
        os.makedirs(self.out, exist_ok=True)
        path = os.path.join(self.out, f"{name}.{kind}.png")
        images.write_png(path, image)
        return os.path.relpath(path)

    def describe(self, diff):
        """The changed pixels as "N pixels differ in x a-b, y c-d (WxH)"."""
        box = diff.bounding_box()
        count = len(diff.pixels)
        return (f"{count} pixel{' differs' if count == 1 else 's differ'} in {box} "
                f"({box.w}x{box.h})")

    def check(self, desktop, view, again):
        """again: an earlier check has this name, so --update has just written the reference."""
        self.checked.append(view.name)
        if desktop.late and self.update:
            raise TestError(f"{view.name}: {desktop.late}")
        reference = images.read_png(view.path) if os.path.exists(view.path) else None
        if self.update and not again:
            self.write_reference(desktop, view, reference)
            if self.listing:
                desktop.changing += view.masks
                desktop.record()
                self.list_uncompared(desktop, view)
                del desktop.shots[:-1]
        else:
            self.compare(desktop, view, reference)

    def write_reference(self, desktop, view, reference):
        """--update: writes the view as the reference, and shows what changed: against the old
        reference, or for a new one against the scenario's last check, so that input the kernel
        missed stands out."""
        name = view.name
        screen = desktop.settle(view.compared)
        if view.wrong_size(screen):
            raise TestError(f"{name}: {view.wrong_size(screen)}")
        previous = desktop.last_check
        desktop.last_check = (name, screen)
        self.save(name, "masks", view.crop(images.with_masks(screen, view.masks)))
        diff, against = None, None
        misfit = view.misfit(reference)
        if not misfit:
            diff = images.Difference(view.on(screen, reference), screen, view.masks)
            if not diff:
                self.log(f"  same  {name}")
                return
            against = "the old reference"
        elif reference is None and previous and images.size(previous[1]) == images.size(screen):
            before = view.on(screen, view.crop(previous[1]))
            diff = images.Difference(before, screen, view.masks)
            against = previous[0]
        os.makedirs(REFERENCE_DIR, exist_ok=True)
        images.write_png(view.path, view.crop(screen))
        self.written += 1
        self.log(f"  {'new  ' if reference is None else 'wrote'} {os.path.relpath(view.path)}")
        if diff:
            self.log(f"        {self.describe(diff)} from {against}")
            self.log(f"        diff     {self.save(name, 'diff', diff.image(view.regions))}")
        elif diff is not None:
            self.log(f"        the same as at {against}: did the kernel miss the input?")
        elif reference is not None:
            self.log(f"        {misfit}")

    def list_uncompared(self, desktop, view):
        """Prints where each step since the check before this one changed the screen, also if a
        later step undid it, but no region of this one compares it. Often that is as it should
        be, so it is no failure. What changes by itself, and the pointer, are left out. The steps
        are looked at one by one: a new theme or wallpaper changes everything, and in the sum of
        the steps it would hide the rest."""
        shots = desktop.shots
        hidden = [*view.regions, *desktop.changing]
        pixels, listed = set(), set()
        for step, (before, now) in enumerate(zip(shots, shots[1:]), start=1):
            pointers = [shot.pointer for shot in (before, now) if shot.pointer]
            diff = images.Difference(before.screen, now.screen, hidden + pointers)
            pixels.update(diff.pixels)
            places = diff.places()
            if len(pointers) < 2:                       # one of them can be the pointer
                places = [r for r in places if r.w > POINTER.w or r.h > POINTER.h]
            places = [name for name in map(str, places) if name not in listed]
            if not places:
                continue
            listed.update(places)
            named = "; ".join(places[:MAX_PLACES])
            if len(places) > MAX_PLACES:
                named += f"; {len(places) - MAX_PLACES} more"
            self.log(f"        step {step} of {len(shots) - 1} changed, but not compared: {named}")
        if listed:
            diff = images.Difference(shots[0].screen, shots[-1].screen, hidden)
            diff.pixels = list(pixels)
            self.log(f"        see      {self.save(view.name, 'uncompared', diff.image())}")

    def compare(self, desktop, view, reference):
        name = view.name
        misfit = view.misfit(reference)
        if misfit:
            screen = desktop.settle(view.compared)
            self.fail(name, f"{misfit}; run make guitest-update and check the new PNG "
                      f"(the screen is in {self.save(name, 'screen', screen)})")
            return
        blank = images.Image(view.mode.w, view.mode.h, bytes(view.mode.w * view.mode.h * 3))
        screen, matched = desktop.wait_for(view.compared(view.on(blank, reference)), view)
        late = f"; {desktop.late}" if desktop.late else ""
        desktop.late = None
        if matched:
            self.log(f"  ok    {name}")
            self.passed += 1
            return
        if view.wrong_size(screen):
            self.fail(name, view.wrong_size(screen) + late)
            self.save(name, "screen", screen)
            return
        diff = images.Difference(view.on(screen, reference), screen, view.masks)
        self.fail(name, self.describe(diff) + late)
        self.log(f"        expected {os.path.relpath(view.path)}")
        self.log(f"        actual   {self.save(name, 'actual', view.crop(screen))}")
        self.log(f"        screen   {self.save(name, 'screen', screen)}")
        self.log(f"        diff     {self.save(name, 'diff', diff.image(view.regions))}")
        self.save(name, "expected", reference)

    def run(self):
        start = time.monotonic()
        try:
            with Desktop(self) as desktop:
                try:
                    if self.listing:
                        desktop.record()
                    for step in self.steps:
                        step(desktop)
                        if (self.listing and not isinstance(step, scenarios.Check) and
                                desktop.proc.poll() is None):   # not after leave()
                            desktop.record()
                except TestError as e:
                    self.log("--- serial output ---")
                    self.log(desktop.log_text().rstrip())
                    self.log("--- end of serial output ---")
                    raise
            listed = [check.name for check in checks_in(self.steps)]
            if self.checked != listed:
                raise TestError(f"{len(self.checked)} checks ran, but the scenario lists "
                                f"{len(listed)}: a check must be a step of its own")
        except TestError as e:
            self.fail(self.name, str(e))
        except Exception as e:                          # a bug: the other scenarios go on
            self.log(traceback.format_exc().rstrip())
            self.fail(self.name, f"{type(e).__name__}: {e}")
        self.took = time.monotonic() - start


def checks_in(steps):
    return [step for step in steps if isinstance(step, scenarios.Check)]


def bad_scenario():
    """What is wrong with the checks in scenarios.py, or None. A check whose regions are empty,
    off the screen or hidden by its masks would pass without proving anything."""
    seen = set()
    for scenario in scenarios.FILES_AT_BOOT:
        if scenario not in scenarios.SCENARIOS:
            return f"there are files for {scenario}, which is no scenario"
    for scenario, steps in scenarios.SCENARIOS.items():
        if not checks_in(steps):
            return f"the scenario {scenario} has no check"
        here = {}                                       # the checks of this scenario by name
        for check in checks_in(steps):
            if not CHECK_NAME.fullmatch(check.name):
                return (f"the check name {check.name!r} may have only a-z, 0-9 and -, as it names "
                        "the reference")
            if check.again:
                first = here.get(check.name)
                if not first or str(first.regions) != str(check.regions) or first.on != check.on:
                    return f"no check before the second {check.name} compares the same regions"
                continue
            if check.name in seen:
                return f"two checks are named {check.name}"
            seen.add(check.name)
            here[check.name] = check
            if not check.regions:
                return f"the check {check.name} has no region"
            masks = [m for r in check.regions for m in r.masks]     # they hide all regions
            for region in check.regions:
                if region.problem(check.on):
                    return f"the check {check.name}: {region.problem(check.on)}"
                if region.hidden_by(masks):
                    return f"the check {check.name}: its masks cover all of the region {region}"
    return None


def longest_first(names):
    """The scenarios by how long they take, so that no long one runs alone at the end. HOLD
    is most of a check, so the number of checks comes first, then the number of steps."""
    def length(name):
        steps = scenarios.SCENARIOS[name]
        return len(checks_in(steps)), len(steps)
    return sorted(names, key=length, reverse=True)


def run_all(args, names, jobs):
    """Runs the scenarios, jobs at a time, prints the output of each in the order of names, and
    returns their testers."""
    machines = Machines()
    with tempfile.TemporaryDirectory(prefix="guitest-") as tmp:
        # QEMU must not open files in the checkout. In WSL that is usually on the Windows
        # drive, and killing QEMUs while they load the kernel from there, as Ctrl+C does, can
        # hang the drive for everything in WSL until it is mounted again. So they load a copy
        # from the temporary directory, which is on the Linux disk.
        shutil.copyfile(args.kernel, os.path.join(tmp, "kernel.elf"))
        testers = [Tester(args, tmp, machines, name, scenarios.SCENARIOS[name]) for name in names]
        pool = ThreadPoolExecutor(jobs)
        try:
            for tester, done in [(t, pool.submit(t.run)) for t in testers]:
                done.result()
                print(f"{tester.name} ({tester.took:.1f} s):", *tester.lines, sep="\n")
        finally:                                        # also after Ctrl+C or an exception
            machines.stop()
            pool.shutdown(cancel_futures=True)
    return testers


def unused_references():
    """References that no check in scenarios.py uses. Files that a check could not have
    written stay out."""
    if not os.path.isdir(REFERENCE_DIR):
        return []
    used = {c.name for steps in scenarios.SCENARIOS.values() for c in checks_in(steps)}
    return sorted(f for f in os.listdir(REFERENCE_DIR)
                  if f.endswith(".png") and CHECK_NAME.fullmatch(f[:-4]) and f[:-4] not in used)


def clean_out(out):
    """Deletes the images an earlier run left in out, and nothing else."""
    if os.path.isdir(out):
        for f in os.listdir(out):
            if f.endswith(OUT_SUFFIXES):
                os.remove(os.path.join(out, f))


def stop(signum, frame):
    """Ends the runner on Ctrl+C, SIGTERM and SIGHUP: run_all stops every QEMU and deletes the
    temporary files on the way out. A second signal must not cut that short, so from here on
    they are ignored."""
    for s in STOP_SIGNALS:
        signal.signal(s, signal.SIG_IGN)
    raise KeyboardInterrupt if signum == signal.SIGINT else SystemExit(128 + signum)


def cpu_count():
    """The CPUs this process may use, which taskset or a container can limit."""
    if hasattr(os, "sched_getaffinity"):                # Linux
        return len(os.sched_getaffinity(0))
    return os.cpu_count() or 1


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--kernel", required=True, help="the kernel to boot")
    parser.add_argument("--qemu", default="qemu-system-i386", help="the QEMU binary")
    parser.add_argument("--out", default=os.path.join(BUILD_DIR, "guitest", "images"),
                        help="where the images of failed checks go, and with --update the "
                        "screenshots with their masks; must be inside build/")
    parser.add_argument("--jobs", type=int, default=min(JOBS_PER_CPU * cpu_count(), MAX_JOBS),
                        help="how many scenarios run at the same time (default: "
                        f"{JOBS_PER_CPU} per CPU, at most {MAX_JOBS})")
    parser.add_argument("--update", action="store_true",
                        help="write the screenshots as the new references")
    parser.add_argument("scenario", nargs="*", help="scenarios to run (default: all)")
    args = parser.parse_args()

    if not shutil.which(args.qemu):
        parser.error(f"{args.qemu} not found; install QEMU (qemu-system-x86)")
    if not os.path.isfile(args.kernel):
        parser.error(f"no kernel at {args.kernel}")
    if not os.path.realpath(args.out).startswith(os.path.realpath(BUILD_DIR) + os.sep):
        parser.error(f"--out {args.out} is not inside {os.path.relpath(BUILD_DIR)}/")
    unknown = [s for s in args.scenario if s not in scenarios.SCENARIOS]
    if unknown:
        parser.error(f"no scenario {', '.join(unknown)}; there are "
                     f"{', '.join(scenarios.SCENARIOS)}")
    if args.jobs < 1:
        parser.error("--jobs must be at least 1")
    if bad_scenario():
        parser.error(f"scenarios.py: {bad_scenario()}")
    for s in STOP_SIGNALS:
        signal.signal(s, stop)
    sys.stdout.reconfigure(line_buffering=True)        # progress shows up in CI logs
    clean_out(args.out)
    names = longest_first(s for s in scenarios.SCENARIOS if not args.scenario or s in args.scenario)
    jobs = min(args.jobs, len(names))
    if len(names) > 1:                                  # the first result takes a while
        print(f"Running {len(names)} scenarios, {jobs} at a time, the longest first.")
    start = time.monotonic()
    testers = run_all(args, names, jobs)
    failed = [failure for tester in testers for failure in tester.failed]
    checked = sum(len(tester.checked) for tester in testers)
    passed = sum(tester.passed for tester in testers)
    written = sum(tester.written for tester in testers)

    # Only after a full run in which every listed check ran and nothing failed: until then a
    # reference may still be wanted.
    if not args.scenario and not failed:
        for f in unused_references():
            path = os.path.join(REFERENCE_DIR, f)
            if args.update:
                os.remove(path)
                print(f"removed {os.path.relpath(path)}: no check uses it")
            else:
                failed.append(f"{f}: no check uses this reference; delete it or run make "
                              "guitest-update")

    took = f"{time.monotonic() - start:.1f} s"
    if failed:
        print(f"{len(failed)} failed, {passed} passed ({took}):")
        for failure in failed:
            print(f"  {failure}")
        if not args.update:
            print(f"Images of the failures are in {os.path.relpath(args.out)}/. If the change "
                  "is intended, run make guitest-update and commit the new references.")
        return 1
    if args.update and written:
        print(f"Wrote {written} of {checked} references ({took}). Look at "
              f"them, and at the masks drawn in red in {os.path.relpath(args.out)}/*.masks.png.")
    elif args.update:
        print(f"All {checked} references are up to date ({took}).")
    else:
        print(f"All {checked} screenshots match ({took}).")
    if args.update and not args.scenario:
        print("After a change to a scenario, name it to see what its checks do not compare: "
              "make guitest-update SCENARIOS=<name>.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("guitest: interrupted")
        sys.exit(130)
