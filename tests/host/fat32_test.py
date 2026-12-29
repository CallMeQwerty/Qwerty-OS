"""Tests the FAT32 driver in src/fs/fat32 on the host: python3 tests/host/fat32_test.py LIBRARY

LIBRARY is tests/host/fat32_lib.c with the driver and the VFS. fat32_image.py, which shares no
code with the driver, reads the disk after every step and says what it holds. Three tests at a
time run side by side, or as many as JOBS says, each in a process of its own. They always do the
same. A disk only takes memory where something is written, so large ones cost little.

    python3 tests/host/fat32_test.py LIBRARY [-x] [WORD...]

runs only the tests with one of the words in their names; -x stops at the first that fails.
"""
import collections
import ctypes
import faulthandler
import itertools
import math
import multiprocessing
import os
import random
import re
import resource
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import traceback

from fat32_image import FREE_UNKNOWN, Builder, Entry, Volume, long_slots, short_slot

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
LIBRARY = None                                  # set by main
TIME_LIMIT = 60                                 # seconds for one test


def read_header(path, pattern):
    with open(os.path.join(ROOT, path), encoding="utf-8") as f:
        return {name: int(value, 0) for name, value in re.findall(pattern, f.read())}


ERRORS = read_header("src/fs/vfs.h", r"VFS_ERR_(\w+) = (-\d+)")
FLAGS = read_header("src/fs/vfs.h", r"#define VFS_(\w+)\s+(0x\d\d)\b")
NAMES = {value: name for name, value in ERRORS.items()}


class Error(Exception):
    """A VFS_ERR_ code. str() is its name."""


def check(ok, *what):
    if not ok:
        raise AssertionError(" ".join(str(w) for w in what))


def result(code):
    if code < 0:
        raise Error(NAMES.get(code, str(code)))
    return code


# ---------- the driver ----------

class Disk(ctypes.Structure):
    _fields_ = [("data", ctypes.c_void_p)] + \
        [(n, ctypes.c_uint32) for n in ("sectors", "written", "reads", "writes", "flushes")] + \
        [(n, ctypes.c_int32) for n in ("fail_read", "fail_write", "fail_flush", "fail_all")] + \
        [("failed_write", ctypes.c_uint32)]


class Dirent(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("size", ctypes.c_uint32), ("name", ctypes.c_char * 256)]


class Stat(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("size", ctypes.c_uint32)]


class Space(ctypes.Structure):
    _fields_ = [("kib", ctypes.c_uint32), ("free_kib", ctypes.c_uint32),
                ("read_only", ctypes.c_char_p)]


class Machine:
    """A copy of the driver with a disk of its own, mounted at /."""

    def __init__(self):
        with tempfile.NamedTemporaryFile(suffix=".so", delete=False) as f:
            pass
        shutil.copy(LIBRARY, f.name)            # the same file twice would share its variables
        self.lib = ctypes.CDLL(f.name)
        os.unlink(f.name)
        for name in ("disk_mount", "vfs_error_text"):
            getattr(self.lib, name).restype = ctypes.c_char_p
        self.lib.disk_volume.restype = ctypes.c_void_p
        for name in ("disk_log_sectors", "disk_log_flushes"):
            getattr(self.lib, name).restype = ctypes.POINTER(ctypes.c_uint32)
        self.lib.disk_log_data.restype = ctypes.c_void_p
        self.lib.vfs_seek.restype = ctypes.c_int64
        self.lib.vfs_seek.argtypes = [ctypes.c_int, ctypes.c_int64, ctypes.c_int]
        self.lib.vfs_truncate.argtypes = [ctypes.c_int, ctypes.c_uint32]
        self.disk = Disk.in_dll(self.lib, "disk")
        self.piece = 0

    # The disk.

    def load(self, image, sectors=0):
        """A disk with image at its start, and zeros behind it up to sectors."""
        self.lib.disk_make(sectors or len(image) // 512)
        ctypes.memmove(self.disk.data, bytes(image), len(image))

    def image(self):
        return bytearray(ctypes.string_at(self.disk.data, self.disk.sectors * 512))

    def __len__(self):
        return self.disk.sectors * 512

    def __getitem__(self, part):
        """Volume can read a machine's disk without a copy of it."""
        return ctypes.string_at(self.disk.data + part.start, part.stop - part.start)

    def log(self):
        """The sectors written since the last call: (number, data). Then self.flushes has the
        number of flushes before each of them."""
        n = self.disk.written
        sectors, flushes = self.lib.disk_log_sectors(), self.lib.disk_log_flushes()
        self.flushes = [flushes[i] for i in range(n)]
        data = ctypes.string_at(self.lib.disk_log_data(), n * 512) if n else b""
        self.disk.written = 0
        return [(sectors[i], data[i * 512:i * 512 + 512]) for i in range(n)]

    def fail(self, kind=None, at=-1, every=0):
        for k in ("read", "write", "flush"):
            setattr(self.disk, f"fail_{k}", at if k == kind else -1)
        self.disk.fail_all = every
        self.disk.reads = self.disk.writes = self.disk.flushes = 0

    def mount(self):
        why = self.lib.disk_mount()
        return why.decode() if why else None

    def unmount(self):
        result(self.lib.vfs_unmount(b"/"))
        check(self.lib.heap_allocations() == 0, "memory was not given back")

    def space(self):
        space = Space()
        result(self.lib.disk_space(ctypes.byref(space)))
        return space

    def read_only(self):
        space = Space()
        self.lib.disk_space(ctypes.byref(space))
        return space.read_only.decode() if space.read_only else None

    # Files. path is text, or bytes if it is not valid UTF-8.

    def call(self, name, *args):
        return result(getattr(self.lib, name)(
            *(a.encode() if isinstance(a, str) else a for a in args)))

    def open(self, path, *flags):
        return self.call("vfs_open", path, sum(FLAGS[f] for f in flags))

    def close(self, fd):
        self.call("vfs_close", fd)

    def write_at(self, fd, offset, data):
        self.call("vfs_seek", fd, offset, 0)
        return self.call("vfs_write", fd, bytes(data), len(data))

    def write(self, path, offset, data, *flags):
        fd = self.open(path, "WRITE", "CREATE", *flags)
        try:
            return self.write_at(fd, offset, data)
        finally:
            self.close(fd)

    def write_at_end(self, path, data):
        fd = self.open(path, "WRITE", "APPEND")
        try:
            self.call("vfs_write", fd, data, len(data))
        finally:
            self.close(fd)

    def size(self, fd):
        stat = Stat()
        self.call("vfs_fstat", fd, ctypes.byref(stat))
        return stat.size

    def truncate(self, path, size):
        fd = self.open(path, "WRITE")
        try:
            self.call("vfs_truncate", fd, size)
        finally:
            self.close(fd)

    def read_fd(self, fd, size, piece=1 << 14):
        buf = ctypes.create_string_buffer(piece)
        data = bytearray()
        self.call("vfs_seek", fd, 0, 0)
        while len(data) < size:
            n = self.call("vfs_read", fd, buf, piece)
            if n == 0:
                break
            data += buf[:n]
        return bytes(data)

    def read(self, path, size=1 << 32, piece=1 << 14):
        fd = self.open(path, "READ")
        try:
            return self.read_fd(fd, size, piece)
        finally:
            self.close(fd)

    def list(self, path):
        fd = self.open(path, "READ")
        self.piece = self.piece % 5 + 1         # entries at once, from 1 to 5
        piece, entries = (Dirent * self.piece)(), []
        try:
            while n := self.call("vfs_readdir", fd, piece, self.piece):
                entries += [(e.name.decode(), bool(e.type), e.size) for e in piece[:n]]
        finally:
            self.close(fd)
        return entries

    def tree(self):
        """What Volume.tree() returns, as the driver sees it."""
        tree, todo = {}, [""]
        while todo:
            directory = todo.pop()
            for name, is_dir, size in self.list(directory or "/"):
                path = f"{directory}/{name}"
                check(path not in tree, path, "is listed twice")
                if is_dir:
                    tree[path] = None
                    todo.append(path)
                else:
                    tree[path] = self.read(path)
                    check(len(tree[path]) == size, path, "has another size than listed")
        return tree


# ---------- what must be true of an image ----------

def new_mark():
    """The first sector of a new disk."""
    with open(os.path.join(ROOT, "src/fs/fat32/fat32.h"), encoding="utf-8") as f:
        text = re.search(r'FAT32_NEW_DISK "(.*)\\n"', f.read())
    return (text[1].encode() + b"\n").ljust(512, b"\0")


def check_image(image, tree=None, clean=True):
    """Reads the image. After a call that returned, nothing may be left over."""
    volume = Volume(image)
    check(not volume.errors, "the image is damaged:", *volume.errors[:5])
    check(not clean or not volume.leftovers, "left over:", *volume.leftovers[:5])
    if tree is not None:
        compare(volume.tree(), tree)
    return volume


def compare(found, expected):
    for path in sorted(found.keys() | expected.keys()):
        check(path in found, path, "is missing")
        check(path in expected, path, "should not be there")
        a, b = found[path], expected[path]
        check((a is None) == (b is None), path, "is a file and not a directory, or the other way")
        if a != b:
            at = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
            check(False, f"{path} has {len(a)} bytes, not {len(b)}, or differs at {at}")


def in_between(found, before, after):
    """Is the file as before, as after, or with a part of its sectors written?"""
    if found == before or found == after:
        return True
    if None in (found, before, after) or len(found) not in (len(before), len(after)):
        return False
    if len(found) == len(after) != len(before):
        return False                            # the size comes last
    return all(found[i:i + 512] in (before[i:i + 512], after[:len(before)][i:i + 512])
               for i in range(0, len(found), 512))


ABSENT = object()


def check_states(second, before, log, old, new, moved=None, every=1, rng=random):
    """Checks the image after each of the sectors in log, written over the image before. old and
    new are the trees before and after the call. moved are the paths of a rename, from and to."""
    image = bytearray(before)
    for i, (sector, data) in enumerate(log[:-1]):
        image[sector * 512:sector * 512 + 512] = data
        try:
            check_state(second, image, old, new, moved, rng.random() < 1 / every)
        except AssertionError as e:
            raise AssertionError(f"after {i + 1} of {len(log)} sectors: {e}") from None


def below(tree, path):
    """What is at path, and in it."""
    return {p: d for p, d in tree.items() if p == path or p.startswith(path + "/")}


def power_cuts(image, log, flushes, rng, most):
    """The images that a power cut can leave."""
    return (cut for _, cut in power_cuts_after(image, log, flushes, rng, most))


def power_cuts_after(image, log, flushes, rng, most):
    """The images that a power cut can leave, each with the number of the last flush before it. The
    disk has what was written before that. Of what came until the next one it has any part, because
    it saves its cache in any order: a sector is as it was before or has any of its later contents.
    Between two flushes these are all combinations, or some if there are more than most."""
    saved = bytearray(image)
    for last in sorted(set(flushes)):
        later = {}
        for (sector, data), before in zip(log, flushes):
            if before == last:
                later.setdefault(sector, [None]).append(data)
        if math.prod(len(contents) for contents in later.values()) <= most:
            combinations = itertools.product(*later.values())
        else:
            combinations = ([rng.choice(c) for c in later.values()] for _ in range(most))
        for contents in combinations:
            cut = bytearray(saved)
            for sector, data in zip(later, contents):
                if data:
                    cut[sector * 512:sector * 512 + 512] = data
            yield last, cut
        for sector, contents in later.items():
            saved[sector * 512:sector * 512 + 512] = contents[-1]


def counted(image):
    """The image after another system has used it and has counted the free clusters."""
    image, volume = bytearray(image), Volume(image, contents=False)
    at = (volume.start + 1) * 512 + 488
    image[at:at + 4] = struct.pack("<I", volume.free)
    return image


def check_state(second, image, old, new, moved, deep):
    volume = check_image(image, clean=False)
    check(len(volume.fat_differences) <= 1, "the FATs differ in more than a sector")
    tree = volume.tree()
    after = tree
    if moved:
        # What moves has its old name, its new one or both, and what it replaces is there until
        # the new contents are.
        both = {**below(old, moved[0]), **new}
        if tree == both and volume.places:
            after = new
        check(after in (old, new), "a rename that was cut off:", *tree.keys() ^ new.keys())
    else:
        for path in tree.keys() | old.keys() | new.keys():
            found, a, b = (t.get(path, ABSENT) for t in (tree, old, new))
            # A write to a new file makes an empty one first.
            check(found is a or found is b or
                  (found is not ABSENT and in_between(found, b"" if a is ABSENT else a,
                                                      b"" if b is ABSENT else b)),
                  path, "is neither before nor after")
    if deep:
        check_next_session(second, image, after)
    if any(volume.record):
        check_next_session(second, counted(image), after)


def check_next_session(second, image, tree):
    """Everything is there, and new files take nobody's place."""
    volume = Volume(image, contents=False)
    second.load(image)
    check(second.mount() is None, "cannot be mounted")
    found = second.tree()
    compare(found, tree)
    size = volume.cluster_size * 3
    data = bytes(range(256)) * (size // 256)
    try:
        written = second.write("/a new file", 0, data)
        found["/a new file"] = data[:written]
    except Error as e:
        check(str(e) == "NO_SPACE", e)
        if "/a new file" in second.tree():
            found["/a new file"] = b""
    second.unmount()
    volume = check_image(second.image(), found, clean=False)
    check(not volume.fat_differences and not any(volume.record), "not repaired")
    check(volume.free_count == volume.free, "the free clusters were not counted")


# ---------- random calls ----------

FILE_NAMES = ["a", "B.TXT", "readme.md", "Notes.txt", "A long name with spaces.text",
              "A long name with spaces.html", "Žluťoučký kůň.txt", "日本語のファイル名.txt",
              "with.many.dots.in it", "\U0001F600 smile", "x" * 100, ".hidden", "+,;=[] signs"]
DIR_NAMES = ["dir", "Sub", "A directory with a long name", "Šuplík"]


def other_case(rng, name):
    return rng.choice([name, name, name, name.upper(), name.lower(), name.swapcase()])


class Model:
    """What the tree must be: {path in capitals: (path, contents or None)}."""

    def __init__(self, tree=()):
        self.nodes = {p.upper(): (p, d) for p, d in dict(tree).items()}

    def copy(self):
        model = Model()
        model.nodes = dict(self.nodes)
        return model

    def tree(self):
        return dict(self.nodes.values())

    def get(self, path):
        return self.nodes.get(path.upper(), (None, ABSENT))[1]

    def set(self, path, data):
        """Changes what is there, or adds it."""
        old = self.nodes.get(path.upper())
        self.nodes[path.upper()] = (old[0] if old else self.spelled(path), data)

    def spelled(self, path):
        """path with its directory spelled as it is on the disk."""
        above, _, name = path.rpartition("/")
        return (self.nodes[above.upper()][0] if above else "") + "/" + name

    def remove(self, path):
        del self.nodes[path.upper()]

    def below(self, path):
        return [k for k in self.nodes if k.startswith(path.upper() + "/")]

    def move(self, path, to):
        """Returns the path as it was spelled before."""
        old, data = self.nodes.pop(path.upper())
        there = self.nodes.get(to.upper())
        spelled = there[0] if there else self.spelled(to)
        self.nodes[to.upper()] = (spelled, data)
        for key in self.below(path):
            name, data = self.nodes.pop(key)
            name = spelled + name[len(old):]
            self.nodes[name.upper()] = (name, data)
        return old


class Calls:
    """Makes random calls on a machine and on a model, and compares them."""

    def __init__(self, machine, model, rng, largest):
        self.m, self.model, self.rng, self.largest = machine, model, rng, largest
        self.moved = None

    def dirs(self):
        return [""] + [p for p, d in self.model.nodes.values() if d is None]

    def files(self):
        return [p for p, d in self.model.nodes.values() if d is not None]

    def some_path(self, names):
        return other_case(self.rng, self.rng.choice(self.dirs())) + "/" + \
            other_case(self.rng, self.rng.choice(names))

    def some_file(self):
        files = self.files()
        if files and self.rng.random() < 0.9:
            return other_case(self.rng, self.rng.choice(files))
        return self.some_path(FILE_NAMES)

    def some_bytes(self):
        n = self.rng.choice([1, 13, 512, self.rng.randrange(1, 1500),
                             self.rng.randrange(1, self.largest)])
        return self.rng.randbytes(n)

    def step(self):
        """One call. The model changes only as far as it succeeded."""
        self.moved = None
        kind = self.rng.choices(["write", "truncate", "mkdir", "unlink", "rmdir", "rename"],
                                [40, 10, 10, 12, 6, 22])[0]
        before = self.model.copy()
        try:
            text = getattr(self, kind)()
        except Error as e:
            if str(e) != "NO_SPACE":
                raise AssertionError(f"{kind} failed: {e}") from None
            text = f"{kind}: {e}"
            self.model = before
            self.moved = None
        return text

    def expect(self, name, call, *args):
        """The call must fail with the error name, or succeed if that is None."""
        try:
            value = call(*args)
        except Error as e:
            if str(e) == name or (name is None and str(e) == "NO_SPACE"):
                raise
            raise AssertionError(f"{args[0]}: {e}, not {name}") from None
        check(name is None, args[0], "should have been", name)
        return value

    def refused(self, name, call, *args):
        try:
            self.expect(name, call, *args)
        except Error as e:
            check(str(e) == name, args[0], e)
        return f"{args}: {name}"

    def write(self):
        path, data = self.some_file(), self.some_bytes()
        old = self.model.get(path)
        if old is None:
            return self.refused("IS_DIR", self.m.write, path, 0, data)
        old = b"" if old is ABSENT else old
        offset = self.rng.choice([0, len(old), len(old), self.rng.randrange(len(old) + 1),
                                  len(old) + self.rng.randrange(self.largest // 2)])
        fd = self.m.open(path, "WRITE", "CREATE")
        self.model.set(path, old)
        try:
            n = self.m.write_at(fd, offset, data)
        except Error as e:
            check(str(e) == "NO_SPACE", path, e)
            n = 0
        finally:
            self.m.close(fd)
        if n < len(data):
            check(self.m.space().free_kib == 0 or n == 0, "a short write on a disk with space")
        if n:
            new = old[:offset].ljust(offset, b"\0") + data[:n] + old[offset + n:]
            self.model.set(path, new)
        return f"write {path} {len(old)} bytes, {len(data)} at {offset}: {n}"

    def truncate(self):
        path = self.some_file()
        old = self.model.get(path)
        if old is None or old is ABSENT:
            return self.refused("IS_DIR" if old is None else "NOT_FOUND", self.m.truncate, path, 0)
        size = self.rng.choice([0, len(old), self.rng.randrange(len(old) + 1),
                                len(old) + self.rng.randrange(self.largest)])
        self.expect(None, self.m.truncate, path, size)
        self.model.set(path, old[:size].ljust(size, b"\0"))
        return f"truncate {path} from {len(old)} to {size}"

    def mkdir(self):
        path = self.some_path(DIR_NAMES)
        if self.model.get(path) is not ABSENT:
            return self.refused("EXISTS", self.m.call, "vfs_mkdir", path)
        self.expect(None, self.m.call, "vfs_mkdir", path)
        self.model.set(path, None)
        return f"mkdir {path}"

    def unlink(self):
        path = self.some_file()
        if self.model.get(path) is ABSENT:
            return self.refused("NOT_FOUND", self.m.call, "vfs_unlink", path)
        if self.model.get(path) is None:
            return self.refused("IS_DIR", self.m.call, "vfs_unlink", path)
        self.expect(None, self.m.call, "vfs_unlink", path)
        self.model.remove(path)
        return f"unlink {path}"

    def rmdir(self):
        path = self.some_path(DIR_NAMES)
        if self.model.get(path) is ABSENT:
            return self.refused("NOT_FOUND", self.m.call, "vfs_rmdir", path)
        if self.model.below(path):
            return self.refused("NOT_EMPTY", self.m.call, "vfs_rmdir", path)
        self.expect(None, self.m.call, "vfs_rmdir", path)
        self.model.remove(path)
        return f"rmdir {path}"

    def rename(self):
        is_dir = self.rng.random() < 0.3
        path = self.some_path(DIR_NAMES) if is_dir else self.some_file()
        names = DIR_NAMES if is_dir else FILE_NAMES
        to = self.rng.choice([self.some_path(names), self.some_path(names), self.some_file(),
                              path.rpartition("/")[0] + "/" + self.rng.choice(names),
                              other_case(self.rng, path)])
        old, there = self.model.get(path), self.model.get(to)
        if old is ABSENT:
            return self.refused("NOT_FOUND", self.rename_call, path, to)
        if (to.upper().rpartition("/")[0] + "/").startswith(path.upper() + "/"):
            return self.refused("INTO_ITSELF", self.rename_call, path, to)
        same = path.upper() == to.upper()
        if there is not ABSENT and not same and None in (old, there):
            return self.refused("EXISTS", self.rename_call, path, to)
        self.expect(None, self.rename_call, path, to)
        old = self.move_in_model(path, to, same)
        self.moved = old, self.model.nodes[to.upper()][0]
        return f"rename {path} to {to}"

    def move_in_model(self, path, to, same):
        if not same:
            return self.model.move(path, to)
        old, data = self.model.nodes.pop(path.upper())
        spelled = self.model.spelled(to)
        self.model.nodes[path.upper()] = (spelled, data)
        for key in self.model.below(path):
            name, data = self.model.nodes.pop(key)
            name = spelled + name[len(old):]
            self.model.nodes[name.upper()] = (name, data)
        return old

    def rename_call(self, path, to):
        self.m.call("vfs_rename", path, to)


def random_calls(seed, steps, clusters, cluster_sectors, largest, every, fats=2):
    """Random calls, with the image checked after each sector of each of them."""
    rng = random.Random(seed)
    first, second = Machine(), Machine()
    image = Builder(clusters, cluster_sectors, fats, junk=True).finish()
    first.load(image)
    check(first.mount() is None)
    calls = Calls(first, Model(), rng, largest)
    sectors = 0
    for i in range(steps):
        old = calls.model.tree()
        text = calls.step()
        log, new = first.log(), calls.model.tree()
        sectors += len(log)
        try:
            check_states(second, image, log, old, new, calls.moved, every, rng)
            for sector, data in log:
                image[sector * 512:sector * 512 + 512] = data
            check_image(image, new)
            if i % 20 == 0:
                compare(first.tree(), new)
        except AssertionError as e:
            raise AssertionError(f"call {i}, {text}: {e}") from None
    compare(first.tree(), calls.model.tree())
    first.unmount()
    check(check_image(first.image(), calls.model.tree()).free_count != FREE_UNKNOWN)
    return f"{steps} calls, {sectors} sectors"


def scattered():
    """A file with each cluster in another sector of the FAT than the one before. It is cut and
    extended, and the image is checked after each sector."""
    first, second = Machine(), Machine()
    b = Builder(600, junk=True)
    b.order = iter([c for row in zip(range(130, 160), range(3, 33), range(390, 420),
                                     range(260, 290)) for c in row])
    data = bytes(range(255)) * 60
    b.add(b"PIECES  BIN", data)
    b.add(b"OTHER   BIN", data[7:])
    image = b.finish()
    first.load(image)
    check(first.mount() is None)
    old = Volume(image).tree()
    sectors = 0
    for size in (15000, 12800, 12801, 9000, 9728, 9216, 5000, 14000, 5120, 1, 8000, 512, 513, 0,
                 7000, None):
        new = dict(old)
        if size is None:
            first.call("vfs_unlink", "/pieces.bin")
            del new["/PIECES.BIN"]
        else:
            first.truncate("/pieces.bin", size)
            new["/PIECES.BIN"] = old["/PIECES.BIN"][:size].ljust(size, b"\0")
        log = first.log()
        try:
            check_states(second, image, log, old, new)
            for sector, written in log:
                image[sector * 512:sector * 512 + 512] = written
            check_image(image, new)
        except AssertionError as e:
            raise AssertionError(f"to {size}: {e}") from None
        old = new
        sectors += len(log)
    first.unmount()
    return f"16 calls, {sectors} sectors"


def places():
    """A file is made, renamed and removed in a directory, with its entry at each place in a
    sector, between entries, removed ones, parts of names without a file, and what is left
    behind the end of a directory."""
    rng = random.Random(9)
    first, second = Machine(), Machine()

    def name(word, slots):
        return word.upper() + ".TXT" if slots == 1 else (word + " long").ljust(13 * slots - 15, "x")

    removed = b"\xe5" + short_slot(b"REMOVED TXT", 3, 99)[1:]
    before = [b"", removed * 3, long_slots("part of a name without a file", b"OLDNAM~1TXT")]
    neighbor = short_slot(b"BEHIND  TXT")
    after = [b"", neighbor, removed * 4 + neighbor,
             bytes(32) + short_slot(b"JUNK    TXT", 3, 9) * 20]
    cases = [(fill, x, y, old, new) for fill in range(17) for x in before for y in after
             for old in (1, 2, 6) for new in (0, 1, 2, 6, 13)]
    sectors = 0
    for case in rng.sample(cases, 700):
        fill, x, y, old_slots, new_slots = case
        b = Builder(60, junk=True)
        old, short = name("old", old_slots), b"OLD     TXT" if old_slots == 1 else b"OLDNAM~1TXT"
        # Without slots: the file gets its own short name as its only one.
        new = name("new", new_slots) if new_slots else \
            short[:8].decode().rstrip() + "." + short[8:].decode()
        for i in range(fill):
            b.add(b"FILL%04d   " % i)
        b.slots[None] += x
        b.add(short, b"old" * 300, old if old_slots > 1 else None)
        b.slots[None] += y
        image = b.finish()
        first.load(image)
        check(first.mount() is None)
        tree = Volume(image).tree()
        for step in ("make", "rename", "remove"):
            was, tree, moved = tree, dict(tree), None
            if step == "make":
                first.write("/" + name("made", old_slots), 0, b"")
                tree["/" + name("made", old_slots)] = b""
            elif step == "rename":
                first.call("vfs_rename", "/" + old, "/" + new)
                tree["/" + new] = tree.pop("/" + old)
                moved = "/" + old, "/" + new
            else:
                first.call("vfs_unlink", "/" + new)
                del tree["/" + new]
            log = first.log()
            sectors += len(log)
            try:
                check_states(second, image, log, was, tree, moved, 8, rng)
                for sector, written in log:
                    image[sector * 512:sector * 512 + 512] = written
                check_image(image, tree, clean=x is not before[2])
            except AssertionError as e:
                raise AssertionError(f"{step}, {fill} entries, {before.index(x)}, "
                                     f"{after.index(y)}, {old} to {new}: {e}") from None
        first.unmount()
    return f"700 places, {sectors} sectors"


# ---------- the disk fails, memory runs out ----------

def script(m):
    """Calls that use every operation. Yields what each one does and the paths it changes."""
    big = bytes(range(251)) * 40
    yield "make", lambda: m.call("vfs_mkdir", "/dir")
    yield "write", lambda: m.write("/dir/A long name in a directory.txt", 0, big)
    yield "append", lambda: m.write("/dir/A long name in a directory.txt", len(big), big)
    yield "second", lambda: m.write("/SECOND.TXT", 700, b"second")
    yield "rename", lambda: m.call("vfs_rename", "/SECOND.TXT", "/A second long name, elsewhere")
    yield "move", lambda: m.call("vfs_rename", "/A second long name, elsewhere", "/dir/2")
    yield "make 2", lambda: m.call("vfs_mkdir", "/other directory")
    yield "move dir", lambda: m.call("vfs_rename", "/dir", "/other directory/dir")
    yield "replace", lambda: m.call("vfs_rename", "/other directory/dir/2", "/keep.txt")
    yield "cut", lambda: m.truncate("/other directory/dir/A long name in a directory.txt", 600)
    yield "grow", lambda: m.truncate("/keep.txt", 5000)
    yield "remove", lambda: m.call("vfs_unlink", "/keep.txt")
    yield "read", lambda: m.tree()
    yield "sync", lambda: m.call("vfs_sync")


def script_image():
    b = Builder(200)
    b.add(b"UNTOUCH TXT", b"never changed" * 100)
    b.add(b"KEEP    TXT", b"kept" * 300, "keep.txt")
    for i in range(20):                         # so that the root has more than one sector
        b.add(b"FILL%04d   " % i, b"%d" % i)
    return b.finish()


def run_script(m):
    """Runs the calls as far as they go. Returns the errors."""
    errors = []
    for name, call in script(m):
        try:
            call()
        except Error as e:
            errors.append(f"{name}: {e}")
    return errors


def device_errors(kind, every):
    """The disk fails at each of its calls in turn, once or from then on."""
    m, second = Machine(), Machine()
    image = script_image()
    untouched = {p: d for p, d in Volume(image).tree().items() if p != "/keep.txt"}
    at = failed = 0
    while True:
        m.load(image)
        m.fail(kind, at, every)
        mounted = m.mount() is None
        errors = run_script(m) if mounted else []
        calls = getattr(m.disk, kind + "s" if kind != "flush" else "flushes")
        left = m.image()
        if mounted:
            m.fail()
            try:
                compare(m.tree(), Volume(left).tree())
            except AssertionError as e:
                raise AssertionError(f"{kind} {at}: the disk has something else: {e}") from None
            if kind == "write" and errors and m.disk.failed_write < Volume(image).data:
                check(m.read_only(), f"{kind} {at}: still writable after an error in a FAT")
            m.unmount()
        check(m.lib.heap_allocations() == 0, "memory was not given back")
        try:
            check(set(e.split(": ")[1] for e in errors) <=
                  {"IO", "READ_ONLY", "NOT_FOUND", "EXISTS", "NOT_EMPTY"}, errors)
            for image_left in (left, m.image()):
                volume = check_image(image_left, clean=False)
                tree = volume.tree()
                for path, data in untouched.items():
                    check(tree.get(path) == data, path, "was changed")
            second.load(m.image())
            check(second.mount() is None)
            found = second.tree()
            if volume.two_names:                # the next session finishes the rename
                for path in below(tree, volume.two_names[0]):
                    del tree[path]
            compare(found, tree)
            check(second.read_only() is None, second.read_only())
            second.write("/after", 0, b"after" * 1000)
            second.unmount()
            check_image(second.image(), clean=False)
        except AssertionError as e:
            raise AssertionError(f"{kind} {at}{' and later' if every else ''}: {e}") from None
        failed += bool(errors) or not mounted
        if calls <= at:
            break
        at += 1
    return f"{at} calls, {failed} with an error"


def memory_errors():
    """The heap runs out at each allocation in turn. That changes nothing at all."""
    m = Machine()
    image = script_image()
    m.load(image)
    for n in range(2):
        m.lib.heap_fail_after(n)
        why = m.mount()
        m.lib.heap_fail_after(-1)
        check(why == "there is not enough memory", why)
        check(m.lib.heap_allocations() == 0)
    check(m.mount() is None)
    refused = 0
    for name, call in script(m):
        for n in range(500):
            before = m.image()
            m.lib.heap_fail_after(n)
            try:
                call()
                done = True
            except Error as e:
                check(str(e) == "NO_MEMORY", name, e)
                done = False
                refused += 1
            m.lib.heap_fail_after(-1)
            if done:
                break
            compare(Volume(m.image()).tree(), Volume(before).tree())
        check(done, name, "never worked")
        check_image(m.image())
    m.unmount()
    return f"{refused} calls refused"


# ---------- damaged disks ----------

def damaged(seed, count):
    """Images with a few wrong bytes where it hurts. The driver may refuse them, but it must
    come back. Files that the damage does not touch can be read before and after the calls."""
    rng = random.Random(seed)
    m = Machine()
    b = Builder(300, reserved=8)
    b.add(b"SMALL   TXT", b"small")
    b.add(b"BIG     BIN", rng.randbytes(20000), "A big file.bin")
    b.add_directory(b"SUB        ", b"".join(
        long_slots(f"a file {i}", b"AFILE~%02d   " % i) + short_slot(b"AFILE~%02d   " % i)
        for i in range(12)), "Sub directory")
    good = b.finish()
    fat, root = b.reserved * 512, b.data * 512
    refused = failed = intact = 0
    # What a file needs: the boot sector, the root directory up to its entry, its chain, and its
    # contents.
    needs = {}
    for path, entry in Volume(good).files():
        if path in ("/SMALL.TXT", "/A big file.bin"):
            end = good.index(entry.raw, root) + 32
            needs[path] = [range(512), range(root, end)] + \
                [range(fat + c * 4, fat + c * 4 + 4) for c in (2, *entry.clusters)] + \
                [range(root + (c - 2) * 512, root + (c - 1) * 512) for c in entry.clusters]
    check(len(needs) == 2)
    contents = {path: Volume(good).tree()[path] for path in needs}
    for i in range(count):
        image = bytearray(good)
        for _ in range(rng.choice([1, 1, 2, 5, 40])):
            at = rng.choice([rng.randrange(11, 90), rng.randrange(484, 512) + 512,
                             fat + rng.randrange(400), fat + b.fat_sectors * 512 +
                             rng.randrange(400), root + rng.randrange(1024),
                             root + 512 * 41 + rng.randrange(2048)])
            image[at] = rng.choice([0, 1, 2, 5, 0xE5, 0xFF, rng.randrange(256),
                                    image[at] ^ 1 << rng.randrange(8)])
        m.load(image)
        m.disk.reads = 0
        why = m.mount()
        if why:
            refused += 1
            check(bytes(m.image()) == bytes(image), "a refused disk was written")
            continue
        whole = [path for path, parts in needs.items()
                 if all(image[p.start:p.stop] == good[p.start:p.stop] for p in parts)]
        intact += len(whole)
        for path in whole:
            check(m.read(path) == contents[path], i, path, "is not damaged, but is different")
        errors = []
        for name, call in [("list", lambda: walk_some(m)), *script(m)]:
            try:
                call()
            except Error as e:
                errors.append(str(e))
        failed += "DAMAGED" in errors
        check(set(errors) <= {"DAMAGED", "READ_ONLY", "NO_SPACE", "NOT_FOUND", "EXISTS", "IS_DIR",
                              "NOT_DIR", "NOT_EMPTY", "NAME_TOO_LONG", "IO"}, i, errors)
        check("IO" not in errors, i, "went past the end of the disk")
        check(m.disk.reads < 200000, i, "read", m.disk.reads, "times")
        for path in whole:
            check(m.read(path) == contents[path], i, path, "was changed")
        m.unmount()
    check(intact > count // 4, "only", intact, "files that were not damaged")
    return f"{count} disks, {refused} refused, {failed} found damaged, {intact} files intact"


def walk_some(m, limit=200):
    todo, n = [""], 0
    while todo and n < limit:
        directory = todo.pop()
        for name, is_dir, _ in m.list(directory or "/"):
            n += 1
            path = f"{directory}/{name}"
            if is_dir:
                if len(path) < 2000:
                    todo.append(path)
            else:
                m.read(path, 1 << 16)


def broken_chains():
    """A file whose chain is broken or too short for its size is not removed or replaced, and
    nothing is freed: the chain may lead into another file."""
    m = Machine()
    n = 0
    for what, value in (("into a circle", 3), ("to a free cluster", 60),
                        ("out of the volume", 5000), ("into another file", 9),
                        ("nowhere", 0x0FFFFFFF)):
        b = Builder(100)
        b.add(b"BROKEN  BIN", b"x" * 512 * 5)   # clusters 3 to 7
        b.add(b"GOOD    BIN", b"good" * 300)    # 8 to 10
        for i in range(16):                     # LAST.BIN is in another sector
            b.add(b"FILL%04d   " % i)
        b.add(b"LAST    BIN", b"last" * 200)
        b.fat[4] = value
        image = b.finish()
        same = b.data * 512 - b.fat_sectors * 2 * 512, len(image)
        for name, *call in (("remove", "vfs_unlink", "/BROKEN.BIN"),
                            ("replace beside", "vfs_rename", "/GOOD.BIN", "/BROKEN.BIN"),
                            ("replace", "vfs_rename", "/LAST.BIN", "/BROKEN.BIN")):
            m.load(image)
            check(m.mount() is None)
            error = attempt(lambda: m.call(*call))
            check(error == "DAMAGED", name, "a chain that leads", what, "gave", error)
            check(m.read_only(), name, what, "left the disk writable")
            m.unmount()
            check(m.image()[same[0]:same[1]] == image[same[0]:same[1]], name, "a chain that leads",
                  what, "changed the disk")
            n += 1
    return f"{n} calls"


def loops():
    """Chains and directories that lead back into themselves."""
    def build(change):
        b = Builder(100)
        b.add(b"LOOP    BIN", b"x" * 512 * 5)   # clusters 3 to 7
        b.add_directory(b"DIR        ")         # cluster 8
        b.finish()
        change(b)
        return b.finish()
    m = Machine()
    found = []
    for name, change, call in [
            ("a file in a circle", lambda b: b.fat.__setitem__(7, 4),
             lambda: m.write("/LOOP.BIN", 5 * 512, b"more")),
            ("removing it", lambda b: b.fat.__setitem__(7, 4),
             lambda: (m.call("vfs_unlink", "/LOOP.BIN"), m.write("/NEW", 0, b"new"))),
            ("a chain too short", lambda b: b.fat.__setitem__(4, 0x0FFFFFFF),
             lambda: m.read("/LOOP.BIN")),
            ("a free cluster in a chain", lambda b: b.fat.__setitem__(4, 0),
             lambda: m.read("/LOOP.BIN")),
            ("a cluster past the end", lambda b: b.fat.__setitem__(4, 5000),
             lambda: m.read("/LOOP.BIN")),
            ("the root in a circle", lambda b: b.fat.__setitem__(2, 2), lambda: m.list("/")),
            ("a directory in a circle", lambda b: b.fat.__setitem__(8, 8),
             lambda: m.list("/DIR"))]:
        m.load(build(change))
        check(m.mount() is None, name)
        try:
            call()
            check(False, name, "went unnoticed")
        except Error as e:
            check(str(e) in ("DAMAGED", "READ_ONLY"), name, e)
        check(m.read_only(), name, "left the disk writable")
        try:
            m.write("/other", 0, b"x")
            check(False, name, "can still be written")
        except Error as e:
            check(str(e) in ("READ_ONLY", "DAMAGED"), name, e)
        m.unmount()
        found.append(name)
    b = Builder(100)
    b.add_directory(b"DIR        ", short_slot(b"ROOT       ", 2, 0, 0x10) +
                    short_slot(b"SELF       ", 3, 0, 0x10) +
                    short_slot(b"FREE       ", 0, 0, 0x10))
    m.load(b.finish())
    check(m.mount() is None)
    for name in ("ROOT", "SELF", "FREE"):
        try:
            m.list(f"/DIR/{name}")
            check(False, name, "went unnoticed")
        except Error as e:
            check(str(e) == "DAMAGED", name, e)
    m.unmount()
    return f"{len(found) + 3} kinds"


def attempt(call):
    """What the call returns, or the name of its error."""
    try:
        return call()
    except Error as e:
        return str(e)


def check_places(b, log):
    """The driver may write FSInfo, the sector for renames, the FATs and clusters, and nothing
    else on the disk."""
    allowed = {b.start + 1, b.start + b.reserved - 1, *range(b.start + b.reserved,
                                                             b.start + b.total)}
    wrong = [sector for sector, _ in log if sector not in allowed]
    check(not wrong, "sectors", wrong[:5], "were written")


def impossible_first():
    """The first cluster in an entry is none of the volume. Whatever is done with that file, no
    other file changes. Theirs are full of numbers that could be clusters."""
    m = Machine()
    b = Builder(300, start=5)
    numbers = struct.pack("<128I", *(3 + i % 90 for i in range(128)))
    for i in range(30):
        b.add(b"FILE%04d   " % i, numbers * (1 + i % 4))
    entries, last = b.slots[None], 301
    # The FAT sectors of these are in the data, behind the volume, or nowhere.
    in_data = [(b.data - b.reserved + i) * 128 + j for i in range(0, 90, 7) for j in (0, 3, 127)]
    behind = [b.total * 128, 0x0FFFFFF7, 0x0FFFFFFF, 0x10000003, 0xFFFFFFFF]
    count = 0
    for first in [1, last + 1, 383, 384, *in_data, *behind]:
        b.slots[None] = entries + short_slot(b"WRONG   BIN", first, 1300)
        image = b.finish()
        expected = {p: d for p, d in Volume(image).tree().items() if p != "/WRONG.BIN"}
        for name, call in [
                ("read", lambda: m.read("/WRONG.BIN")),
                ("remove", lambda: m.call("vfs_unlink", "/WRONG.BIN")),
                ("empty", lambda: m.truncate("/WRONG.BIN", 0)),
                ("cut", lambda: m.truncate("/WRONG.BIN", 600)),
                ("extend", lambda: m.truncate("/WRONG.BIN", 9000)),
                ("write", lambda: m.write("/WRONG.BIN", 0, b"x" * 2000)),
                ("append", lambda: m.write("/WRONG.BIN", 1300, b"x" * 2000)),
                ("rename", lambda: m.call("vfs_rename", "/WRONG.BIN", "/Renamed.bin")),
                ("replace", lambda: m.call("vfs_rename", "/FILE0001", "/WRONG.BIN"))]:
            m.load(image)
            check(m.mount() is None)
            done = attempt(call)
            attempt(lambda: m.write("/after.txt", 0, b"after" * 200))
            m.unmount()
            found = Volume(m.image()).tree()
            for path, data in expected.items():
                if path != "/FILE0001" or name != "replace":
                    check(found.get(path) == data, name, "with cluster", hex(first), "->", done,
                          "changed", path)
            check_places(b, m.log())
            count += 1
    return f"{count} calls"


def lowest_layer():
    """The functions for the FAT refuse numbers of clusters that the volume does not have, though
    nobody should pass them one. A sector of the FAT for such a number is in somebody's file."""
    m = Machine()
    b = Builder(300, start=5)
    b.add(b"FILE    BIN", struct.pack("<128I", *range(3, 131)) * 200)
    image = b.finish()                          # FILE.BIN has clusters 3 to 202
    out = [ctypes.byref(ctypes.c_uint32()) for _ in range(2)]
    count = 0
    for wrong in (1, 302, 383, 384, 128 * b.fat_sectors, 128 * (b.data - b.reserved) + 5,
                  0x0FFFFFF7, 0x10000003, 0xFFFFFFFF):
        for name, *args in (("fat_next", wrong, out[0]), ("fat_link", wrong, 5),
                            ("fat_link", 202, wrong), ("fat_cut", 0, wrong),
                            ("fat_cut", wrong, 150), ("fat_cut", 149, wrong),
                            ("fat_extend", wrong, 3, *out)):
            m.load(image)
            check(m.mount() is None)
            volume = ctypes.c_void_p(m.lib.disk_volume())
            code = getattr(m.lib, name)(volume, *map(as_c, args))
            check(code == ERRORS["DAMAGED"], name, *args, "->", code)
            check(m.read_only(), name, *args, "left the disk writable")
            check(not m.log(), name, *args, "wrote something")
            m.unmount()
            count += 1
    return f"{count} calls"


def as_c(value):
    return ctypes.c_uint32(value) if isinstance(value, int) else value


def no_parent_entry():
    """A directory that has a file where ".." should be is moved. The file stays as it is."""
    m = Machine()
    b = Builder(100)
    b.add(b"FILE    BIN", b"contents" * 100)
    file, b.slots[None] = b.slots[None][-32:], b"\xe5" * 32 * 15
    b.add_directory(b"TO         ")
    b.add_directory(b"DIR        ")
    first = Entry("", b"", b.slots[None][-32:], 0, 0).first
    image = b.finish()
    at = (b.data + first - 2) * 512
    image[at + 32:at + 64] = file
    m.load(image)
    check(m.mount() is None)
    for path in ("/TO/DIR", "/again"):
        m.call("vfs_rename", "/DIR" if path == "/TO/DIR" else "/TO/DIR", path)
        check(m[at + 32:at + 64] == file, "the entry of the file was changed for", path)
        check(m.read(path + "/FILE.BIN") == b"contents" * 100)
    m.unmount()
    # Without "." either, it could be anything.
    image[at:at + 32] = b"\xe5" * 32
    m.load(image)
    check(m.mount() is None)
    check(attempt(lambda: m.call("vfs_rename", "/DIR", "/TO/DIR")) == "DAMAGED")
    m.unmount()
    return "3 moves"


def directory_twice():
    """Two entries for one directory. What is in it can be held through one of them and changed
    through the other."""
    m = Machine()
    b = Builder(100)
    b.add_directory(b"INNER      ", short_slot(b"FILE    TXT"))
    inner = b.slots[None][-32:]
    b.slots[None] = b.slots[None][:-32]
    b.add_directory(b"DIR        ", inner + short_slot(b"OTHER   TXT"))
    b.slots[None] += short_slot(b"AGAIN      ", Entry("", b"", b.slots[None][-32:], 0, 0).first, 0,
                                0x10)
    b.add(b"KEEP    TXT", b"keep" * 300)
    image = b.finish()
    count = 0
    for held in ("/DIR/INNER", "/DIR/OTHER.TXT", "/DIR", "/DIR/INNER/FILE.TXT"):
        for name, *args in (("vfs_rename", "/AGAIN/INNER", "/moved"),
                            ("vfs_rename", "/AGAIN/INNER", "/AGAIN/moved"),
                            ("vfs_rename", "/AGAIN/INNER", "/DIR/moved"),
                            ("vfs_rename", "/AGAIN/OTHER.TXT", "/moved"),
                            ("vfs_rename", "/KEEP.TXT", "/AGAIN/OTHER.TXT"),
                            ("vfs_unlink", "/AGAIN/OTHER.TXT"),
                            ("vfs_rmdir", "/AGAIN/INNER"),
                            ("vfs_rename", "/AGAIN", "/DIR/AGAIN"),
                            ("vfs_unlink", "/AGAIN/INNER/FILE.TXT")):
            m.load(image)
            check(m.mount() is None)
            fd = m.open(held, "READ")
            attempt(lambda: m.call(name, *args))
            for path in ("/AGAIN", "/DIR", "/AGAIN/INNER", "/moved", "/"):
                attempt(lambda: m.list(path))
            m.close(fd)
            m.unmount()                         # everything was put back
            check(b"keep" * 300 in Volume(m.image()).tree().values(), held, name, *args,
                  "changed another file")
            count += 1
    return f"{count} calls"


def directories_meet():
    """The chains of three directories end in the same cluster. An entry in it has another number
    in each of them, and so have the slots before it with its long name."""
    def names(prefix, count):
        return b"".join(short_slot(b"%c%02d        " % (prefix, i)) for i in range(count))
    long_name = "a name that starts before.txt"
    b = Builder(100)
    # One cluster is 16 slots, two of them for "." and "..". The long name takes the last two or
    # three of the first cluster, and the short one the first of the shared cluster.
    long = long_slots(long_name, b"LONG    TXT")
    b.add_directory(b"INNER      ")
    inner = b.slots[None][-32:]
    b.slots[None] = b""
    before = 14 - len(long) // 32
    b.add_directory(b"FIRST      ", names(0x41, before) + long + short_slot(b"LONG    TXT") +
                    inner + names(0x42, 4))
    first = Entry("", b"", b.slots[None][-32:], 0, 0).first
    b.add_directory(b"SECOND     ", names(0x43, 14))
    b.add_directory(b"THIRD      ", names(0x44, 30))
    b.add(b"KEEP    TXT", b"keep" * 300)
    b.finish()
    shared = b.fat[first]
    chains = {"/FIRST": [first, shared], "/SECOND": [shared + 1, shared],
              "/THIRD": [shared + 2, shared + 3, shared]}
    for *_, last, end in chains.values():
        b.fat[last] = end
    image = b.finish()

    def slots(image):
        """What is in the slots of the clusters above, without deleted ones."""
        found = []
        for c in sorted({c for chain in chains.values() for c in chain}):
            at = (b.start + b.data + c - 2) * 512
            found += [(c, i, bytes(image[at + i * 32:at + i * 32 + 11])) for i in range(16)
                      if image[at + i * 32] not in (0, 0xE5)]
        return found

    m = Machine()
    was, count = slots(image), 0
    for one in chains:
        for other in chains:
            for name, *args in (("vfs_unlink", f"{other}/LONG.TXT"),
                                ("vfs_rename", f"{other}/LONG.TXT", "/moved"),
                                ("vfs_rename", f"{other}/LONG.TXT", f"{other}/new name"),
                                ("vfs_rename", f"{other}/LONG.TXT", f"{one}/new name"),
                                ("vfs_rename", f"{other}/INNER", f"{other}/new name"),
                                ("vfs_rename", f"{other}/INNER", "/moved"),
                                ("vfs_rename", "/KEEP.TXT", f"{other}/LONG.TXT")):
                m.load(image)
                check(m.mount() is None)
                held = [m.open(f"{one}/{path}", "READ") for path in ("LONG.TXT", "INNER")]
                done = attempt(lambda: m.call(name, *args))
                check(done in (0, "DAMAGED", "READ_ONLY"), name, *args, "->", done)
                for fd in held:
                    m.close(fd)
                m.unmount()
                found = slots(m.image())
                gone = [s for s in was if s not in found and
                        not (s[2] == b"LONG    TXT" or s[2] == b"INNER      " or
                             s[0] == first and s[1] >= 16 - len(long) // 32)]
                check(not gone, name, *args, "->", done, "with the file held through", one,
                      "removed", gone)
                check(b"keep" * 300 in Volume(m.image()).tree().values(), name, *args,
                      "changed another file")
                count += 1
    return f"{count} calls"


def taken_again():
    """Two entries for one file or directory. When one of them has been removed, new files get its
    clusters, and the other entry must not lead to them."""
    m = Machine()
    b = Builder(40)
    b.add_directory(b"DIR        ")
    first = Entry("", b"", b.slots[None][-32:], 0, 0).first
    b.slots[None] += short_slot(b"AGAIN      ", first, 0, 0x10)
    b.add(b"FILE    BIN", b"f" * 1024)
    first = Entry("", b"", b.slots[None][-32:], 0, 0).first
    b.slots[None] += short_slot(b"FILE2   BIN", first, 1024) + \
        short_slot(b"ROOT    BIN", 2, 512) + b"\xe5" + bytes(31)
    b.add(b"KEEP    TXT", b"keep" * 300)
    image = b.finish()
    # Read as a directory this is full of free slots, and as the FAT full of clusters.
    data = b"\xe5\0\0\0" * 128
    count = 0
    for held, remove, call in (
            ("/AGAIN", ("vfs_rmdir", "/DIR"), lambda fd: m.write("/AGAIN/X", 0, b"")),
            ("/DIR", ("vfs_rmdir", "/AGAIN"), lambda fd: m.call("vfs_mkdir", "/DIR/X")),
            (None, ("vfs_rmdir", "/DIR"), lambda fd: m.write("/AGAIN/X", 0, b"")),
            (None, ("vfs_rmdir", "/DIR"), lambda fd: m.call("vfs_rmdir", "/AGAIN")),
            ("/FILE.BIN", ("vfs_unlink", "/FILE2.BIN"), lambda fd: m.write_at(fd, 0, b"x" * 1024)),
            ("/FILE2.BIN", ("vfs_unlink", "/FILE.BIN"), lambda fd: m.write_at(fd, 0, b"x" * 1024)),
            (None, ("vfs_sync",), lambda fd: m.write("/ROOT.BIN", 0, b"x" * 512))):
        m.load(image)
        check(m.mount() is None)
        fd = held and m.open(held, "READ", *([] if "." not in held else ["WRITE"]))
        attempt(lambda: m.call(*remove))
        files = {"/KEEP.TXT": b"keep" * 300}
        for i in range(40):                     # until the disk is full
            if attempt(lambda: m.write(f"/F{i}", 0, data)) == 512:
                files[f"/F{i}"] = data
        done = attempt(lambda: call(fd))
        if held:
            m.close(fd)
        m.unmount()
        check(m.mount() is None)
        for path, expected in files.items():
            check(attempt(lambda: m.read(path)) == expected, "held:", held, *remove, "->", done,
                  "changed", path, "of", len(files))
        m.unmount()
        count += 1
    return f"{count} cases"


# ---------- damaged entries ----------

class Planted:
    """A volume with files and directories, their clusters all over the disk, and damage to some
    of its entries.

    harmed are the paths of what is damaged: an entry that was changed, everything that has a
    cluster in common with it, and what is in such a directory. Nothing that is done with those
    may change anything else."""

    FREE_SLOT = b"\xe5" + bytes(31)

    def __init__(self, rng):
        self.rng = rng
        b = self.b = Builder(rng.choice([150, 300]), reserved=8)
        clusters = list(range(3, b.clusters + 2))
        rng.shuffle(clusters)
        b.order = iter(clusters)
        self.names = 0
        inner = self.directory("/D0/D2", [], 3)
        first = self.directory("/D0", [inner], 4)
        second = self.directory("/D1", [], 4)
        b.slots[None] = first + second + b"".join(self.file() for _ in range(5)) + \
            self.FREE_SLOT * 2
        image = b.finish()
        for path, e in Volume(image).files():   # Builder makes directories for the root
            if e.is_dir and path.count("/") > 1:
                parent = dict(Volume(image).files())[path.rpartition("/")[0]].first
                image[self.at(e.first) + 32:self.at(e.first) + 64] = \
                    short_slot(b"..         ", parent, 0, 0x10)
        self.good = check_image(image)
        self.image = image
        self.entries = dict(self.good.files())
        self.chains = {path: self.chain(e.first) for path, e in self.entries.items()}

    def at(self, cluster):
        return (self.b.data + cluster - 2) * 512

    def file(self):
        self.names += 1
        size = self.rng.choice([0, 100, 512, 700, 1500, 4000])
        short = b"FILE%02d  BIN" % self.names
        slot = short_slot(short, self.b.chain(data := self.rng.randbytes(size)), len(data))
        if self.rng.random() < 0.3:
            return long_slots(f"A longer name {self.names}.bin", short) + slot
        return slot

    def directory(self, path, inside, files):
        saved, self.b.slots[None] = self.b.slots[None], b""
        self.b.add_directory(path[-2:].encode().ljust(11), b"".join(
            inside + [self.file() for _ in range(files)]) + self.FREE_SLOT * 2)
        slot, self.b.slots[None] = self.b.slots[None], saved
        return slot

    def chain(self, first, fat=None):
        """As far as it goes."""
        chain, c = [], first
        while 2 <= c < self.b.clusters + 2 and c not in chain:
            chain.append(c)
            c = (fat or self.good.fat)[c] & 0x0FFFFFFF
        return chain

    def slot_of(self, path):
        sector, offset = self.entries[path].at
        return sector * 512 + offset

    def fat_at(self, cluster):
        return [(self.b.reserved + i * self.b.fat_sectors) * 512 + cluster * 4 for i in range(2)]

    def damage(self):
        rng, b, image = self.rng, self.b, self.image
        used = [c for chain in self.chains.values() for c in chain]
        free = [c for c in range(2, b.clusters + 2) if not self.good.fat[c]]
        outside = [1, b.clusters + 2, b.fat_sectors * 128, 0x0FFFFFF7, 0x0FFFFFFF, 0xFFFFFFFF,
                   (b.data - b.reserved) * 128 + rng.randrange(128 * b.clusters)]
        self.kinds, firsts, changed = [], [], set()
        for _ in range(rng.choice([1, 1, 1, 2, 3])):
            path = rng.choice(list(self.entries))
            kind = rng.choice(["outside", "free", "shared", "shared", "twice", "twice", "size",
                               "chain", "type"])
            if kind == "twice" and rng.random() < 0.5:
                path = rng.choice(["/D0", "/D0", "/D1", "/D0/D2"])
            slot = self.slot_of(path)
            raw = bytearray(image[slot:slot + 32])
            if kind in ("outside", "free", "shared"):
                first = rng.choice({"outside": outside, "free": free, "shared": used}[kind])
                raw[20:22], raw[26:28] = struct.pack("<H", first >> 16), \
                    struct.pack("<H", first & 0xFFFF)
                if rng.random() < 0.7 and not raw[11] & 0x10:
                    raw[28:32] = struct.pack("<I", rng.choice([1, 512, 600, 2000]))
            elif kind == "size":
                raw[28:32] = struct.pack("<I", rng.choice(
                    [0, 1, 513, 5000, 100000, 0x7FFFFFFF, 0xFFFFFFFF]))
            elif kind == "type":
                raw[11] ^= 0x10
            elif kind == "twice":
                places = [i for d in ("", *self.entries) if d == "" or self.entries[d].is_dir
                          for c in self.chain(self.entries[d].first if d else 2)
                          for i in range(self.at(c), self.at(c) + 512, 32)
                          if image[i:i + 32] == self.FREE_SLOT]
                if not places:
                    continue
                slot = rng.choice(places)
                raw[:11] = b"AGAIN%d     " % len(self.kinds)
            elif kind == "chain":
                if not self.chains[path]:
                    continue
                c = rng.choice(self.chains[path])
                for at in self.fat_at(c):
                    image[at:at + 4] = struct.pack("<I", value := rng.choice(
                        [0, 1, rng.choice(used), rng.choice(free), rng.choice(outside)]))
                firsts.append(c)
                self.kinds.append((kind, path, c, value))
                changed.add(path)
                continue
            image[slot:slot + 32] = raw
            firsts.append(Entry("", b"", raw, 0, 0).first)
            self.kinds.append((kind, path, bytes(raw[:11]).decode(), hex(firsts[-1])))
            changed.add(path)
        at = b.reserved * 512
        fat = struct.unpack_from(f"<{b.fat_sectors * 128}I", image, at)
        shared = {c for first in firsts for c in self.chain(first, fat)}
        self.harmed = set()
        while True:
            more = {p for p, chain in self.chains.items() if p not in self.harmed and (
                p in changed or shared & set(chain) or 2 in shared or
                any(p.startswith(h + "/") for h in self.harmed))}
            if not more:
                break
            self.harmed |= more
            shared |= {c for p in more for c in self.chains[p] + self.chain(
                self.entries[p].first, fat)}
        self.shared = shared
        self.others = [p for p in self.entries if p not in self.harmed]
        self.keep = []                          # what must stay: where, what, whose
        for p in self.others:
            e, chain = self.entries[p], self.chains[p]
            slot = self.slot_of(p)
            self.keep.append((slot, bytes(image[slot:slot + 32]), p))
            if e.is_dir:
                chain = chain[:-1]              # it may grow
            for c in chain:
                self.keep += [(at, bytes(image[at:at + 4]), p) for at in self.fat_at(c)]
                if not e.is_dir:
                    self.keep.append((self.at(c), bytes(image[self.at(c):self.at(c) + 512]), p))


def damaged_entries(seed, count):
    """Entries that lead out of the volume, to free clusters or into other files, two entries for
    one file, and sizes that are not true. Calls for what is damaged may fail, but they change
    nothing else.

    A damaged entry can lead to a cluster that is free, or is free once another entry has been
    removed. The driver only sees that when it looks at the entry. If a new file gets the cluster
    before that, it is part of the damage from then on. The test counts those files."""
    rng = random.Random(seed)
    m = Machine()
    calls = failed = files = joined = 0
    for number in range(count):
        planted = Planted(rng)
        planted.damage()
        m.load(planted.image)
        check(m.mount() is None)
        session = Session(rng, m, planted)
        try:
            for _ in range(30):
                session.step()
            session.remount()
        except AssertionError as e:
            raise AssertionError(f"disk {number}, {planted.kinds}: {e}\n    " +
                                 "\n    ".join(session.trace[-25:])) from None
        session.close_all()
        m.unmount()
        files += session.files
        joined += session.joined
        calls += len(session.trace)
        failed += sum("DAMAGED" in t or "READ_ONLY" in t for t in session.trace)
    check(joined * 5 < files, joined, "of", files, "new files are part of the damage")
    return f"{count} disks, {calls} calls, {failed} refused, {joined} of {files} files joined"


class Session:
    """Random calls for what is damaged on a disk, and for new files."""

    def __init__(self, rng, m, planted):
        self.rng, self.m, self.planted = rng, m, planted
        self.new = {}                           # files made since, and what is in them
        self.clusters = {}                      # that they have
        self.shared = set(planted.shared)       # clusters that something damaged leads to
        self.lost = set()                       # directories that have got one of those
        self.files = self.joined = 0
        self.held = []
        self.trace = []
        self.count = 0
        self.taken = set()                      # clusters that the last call took

    def call(self, name, *args):
        """Returns what the call returns, or None if it failed as it may."""
        before = self.fat()
        try:
            done = self.m.call(name, *args) if isinstance(name, str) else name(*args)
        except Error as e:
            done = str(e)
        text = name if isinstance(name, str) else name.__name__
        self.trace.append(f"{text} {[a if not isinstance(a, bytes) else len(a) for a in args]}"
                          f" -> {done}")
        check(done not in ("IO", "NO_MEMORY", "INVALID"), self.trace[-1])
        for at, data, path in self.planted.keep:
            check(self.m[at:at + len(data)] == data, path, "changed at", hex(at))
        self.taken = {c for c, (a, b) in enumerate(zip(before, self.fat())) if b and not a}
        return None if isinstance(done, str) else done

    def fat(self):
        b = self.planted.b
        at = b.reserved * 512
        return struct.unpack(f"<{b.clusters + 2}I", self.m[at:at + (b.clusters + 2) * 4])

    def keep(self, path, data):
        """The call before this one has put data into the new file path."""
        self.files += path not in self.new
        self.new[path] = data
        self.clusters.setdefault(path, set()).update(self.taken)
        if self.taken & self.shared:
            # The directory may have grown, too.
            self.lost.add(path.rpartition("/")[0])
            for file in [f for f in self.new if f == path or f.rpartition("/")[0] in self.lost]:
                self.joined += 1
                self.shared |= self.clusters.pop(file)
                del self.new[file]

    def walk(self):
        """What the driver lists: paths, and which of them are directories."""
        found, todo = {}, [""]
        while todo and len(found) < 80:
            directory = todo.pop()
            entries = attempt(lambda: self.m.list(directory or "/"))
            for name, is_dir, _ in entries if isinstance(entries, list) else []:
                path = f"{directory}/{name}"
                found[path] = is_dir
                if is_dir and path.count("/") < 4:
                    todo.append(path)
        return found

    def step(self):
        rng, m, new = self.rng, self.m, self.new
        if m.read_only() and rng.random() < 0.4:    # the user starts the machine again
            self.remount()
        listed = self.walk()
        targets = [p for p in listed if p not in self.planted.others and p not in new]
        directories = [""] + [p for p, is_dir in listed.items() if is_dir]
        self.count += 1
        directory = rng.choice(directories)
        path = f"{directory}/" + rng.choice([f"NEW{self.count}", f"a new file {self.count}"])
        sound = {"", *self.planted.others} - self.lost
        data = rng.randbytes(rng.choice([1, 400, 512, 1300, 5000]))
        folders = [p for p in targets if listed[p]]
        if folders and rng.random() < 0.3:      # there are fewer of them
            targets = folders
        target = rng.choice(targets) if targets else None
        file = rng.choice(list(new)) if new else None
        kind = rng.choice(["make", "make", "write", "write", "truncate", "remove", "remove",
                           "move", "move", "over", "onto", "hold", "hold", "use", "use", "drop",
                           "extend", "delete", "mkdir", "sync", "remount"])
        if kind == "make":
            if self.call(m.write, path, 0, data) == len(data) and directory in sound:
                self.keep(path, data)
                return
        elif kind == "mkdir":
            self.call("vfs_mkdir", path)
        elif kind == "extend" and file:
            at = rng.randrange(len(new[file]) + 1)
            if self.call(m.write, file, at, data) == len(data):
                self.keep(file, new[file][:at] + data + new[file][at + len(data):])
                return
        elif kind == "delete" and file:
            if self.call("vfs_unlink", file) is not None:
                del new[file], self.clusters[file]
        elif kind == "write" and target:
            self.call(m.write, target, rng.randrange(3000), data)
        elif kind == "truncate" and target:
            self.call(m.truncate, target, rng.choice([0, 1, 512, 600, 2000, 6000]))
        elif kind == "remove" and target:
            self.call("vfs_rmdir" if listed[target] else "vfs_unlink", target)
        elif kind == "move" and target:
            self.call("vfs_rename", target, path)
        elif kind == "over" and target and file:
            if self.call("vfs_rename", target, file) is not None:
                del new[file], self.clusters[file]
        elif kind == "onto" and target and file:
            if self.call("vfs_rename", file, target) is not None:
                data, clusters = new.pop(file), self.clusters.pop(file)
                if target.rpartition("/")[0] in sound:
                    new[target], self.clusters[target] = data, clusters
                else:
                    self.shared |= clusters
        elif kind == "hold" and target and len(self.held) < 5:
            fd = self.call(m.open, target, "READ", *([] if listed[target] else ["WRITE"]))
            if fd is not None:
                self.held.append((fd, listed[target]))
        elif kind == "use" and self.held:
            fd, is_dir = rng.choice(self.held)
            if not is_dir:
                self.call(m.write_at, fd, rng.randrange(3000), data)
        elif kind == "drop" and self.held:
            self.call(m.close, self.held.pop(rng.randrange(len(self.held)))[0])
        elif kind == "sync":
            self.call("vfs_sync")
        elif kind == "remount":
            self.remount()
            return
        self.shared |= self.taken

    def close_all(self):
        while self.held:
            self.call(self.m.close, self.held.pop()[0])

    def remount(self):
        self.close_all()
        self.m.unmount()
        self.trace.append("mounted again")
        check(self.m.mount() is None)
        for path, data in self.new.items():
            found = attempt(lambda: self.m.read(path))
            check(found == data, path, "is", found if isinstance(found, str) else "different")
        for path in self.planted.others:
            e = self.planted.entries[path]
            found = attempt(lambda: self.m.list(path) and None if e.is_dir else self.m.read(path))
            check(found == (None if e.is_dir else e.data), path, "is", found)


def refused_disks():
    """What must not be mounted, and what is read-only."""
    m = Machine()

    def try_image(image, expected, read_only=None):
        m.load(image)
        why = m.mount()
        check(why == expected, repr(why), "instead of", repr(expected))
        if not why:
            why = m.read_only()
            check(why == read_only, repr(why), "instead of", repr(read_only))
            if read_only:
                try:
                    m.write("/x", 0, b"x")
                    check(False, "written")
                except Error as e:
                    check(str(e) == "READ_ONLY", e)
            m.unmount()
        check(read_only is None or bytes(m.image()) == bytes(image), "it was written")

    def changed(at, data, **options):
        image = Builder(200, **options).finish()
        image[at:at + len(data)] = data
        return image

    nothing = "there is no FAT32 volume on it"
    damage = "the boot sector of the volume is damaged"
    old = "it has a FAT12 or FAT16 volume, not a FAT32 one"
    larger = "the volume is larger than the disk or its partition"
    kind = "the volume is of an unknown kind of FAT32"
    table = "its partition table is damaged"
    info = "the volume has no valid FSInfo sector"
    part = 446 + 8
    for args in [
            (bytearray(100 * 512), nothing),
            (changed(0, b"\x00"), nothing),
            (changed(510, b"\x00"), nothing),
            (changed(17, b"\x00\x02"), old),
            (changed(22, b"\x09\x00"), old),
            (changed(11, b"\x00\x10"), "the volume does not use sectors of 512 bytes"),
            (changed(13, b"\x03"), nothing),
            (changed(16, b"\x03"), kind),
            (changed(42, b"\x01"), kind),
            (changed(32, struct.pack("<I", 5000)), larger),
            (changed(32, struct.pack("<I", 0xFFFFFFFF)), larger),
            (changed(32, struct.pack("<I", 30)), damage),
            (changed(36, struct.pack("<I", 0)), damage),
            (changed(36, struct.pack("<I", 1)), damage),
            (changed(36, struct.pack("<I", 0x80000001)), damage),
            (changed(44, struct.pack("<I", 0)), damage),
            (changed(44, struct.pack("<I", 1)), damage),
            (changed(44, struct.pack("<I", 5000)), damage),
            (changed(40, b"\x82"), damage),
            (changed(48, b"\x00\x00"), None, info),
            (changed(48, b"\xff\xff"), None, info),
            (changed(512, b"X"), None, info),
            (changed(31 * 512, b"boot code"), None,
             "the volume has no free sector to write a rename down"),
            (changed(446 + 4, b"\xee", start=64), "its partition table is a GPT, which Qwerty OS "
                                                  "cannot read yet"),
            (changed(446 + 4, b"\x83", start=64), nothing),
            (changed(part, struct.pack("<I", 0), start=64), table),
            (changed(part, struct.pack("<I", 50000), start=64), table),
            (changed(part + 4, struct.pack("<I", 50000), start=64), table),
            (changed(part + 4, struct.pack("<I", 100), start=64), larger),
            (changed(64 * 512, b"\0" * 512, start=64), "its partition is not formatted")]:
        try_image(*args)
    m.load(bytearray(100 * 512))
    m.fail("read", 0, 1)
    check(m.mount() == "its first sector cannot be read")
    return "30 disks"


# ---------- images of others ----------

def foreign_images():
    """Everything an image may have that ours do not: partitions, one FAT or another active one,
    files in pieces, short names only, and names that Qwerty OS would not write."""
    rng = random.Random(7)
    n = 0
    for options in [{}, {"start": 63}, {"start": 2048, "cluster_sectors": 8}, {"fats": 1},
                    {"active": 0}, {"active": 1}, {"cluster_sectors": 128, "clusters": 40},
                    {"reserved": 9}, {"label": b""}, {"clusters": 5000, "extra": 77}]:
        b = Builder(**options)
        order = list(range(3, b.clusters + 2))
        rng.shuffle(order)
        b.order = iter(order)
        size = b.cluster_sectors * 512
        b.add(b"EMPTY   TXT")
        b.add(b"PIECES  BIN", rng.randbytes(size * 7 + 13))
        b.add(b"LOWER   TXT", b"lower case", case=0x18)
        b.add(b"MIXED   TXT", b"mixed case", case=0x08)
        b.add(b"\x05TART      ", b"starts with E5")
        b.add(b"\x90T\x90     TXT", b"code page 437")
        b.add(b"LONGNA~1TXT", b"long", "Long name with 26 letters.")
        b.add(b"X" * 8 + b"XXX", b"exact", "exactly thir")
        b.add(b"HIDDEN  SYS", b"hidden", attributes=0x26)
        b.add_directory(b"SUBDIR     ", short_slot(b"INSIDE     "), "sub directory")
        image = b.finish()
        tree = Volume(image).tree()
        # A name that ends in a dot cannot be used in Windows: it goes by its short name.
        tree["/LONGNA~1.TXT"] = tree.pop("/Long name with 26 letters.")
        m = Machine()
        m.load(image)
        why = m.mount()
        check(why is None, why)
        compare(m.tree(), tree)
        for path in ("/lower.txt", "/LOWER.TXT", "/Mixed.Txt", "/\u00c9t\u00e9.txt",
                     "/\u03c3tart", "/EXACTLY THIR", "/xxxxxxxx.xxx", "/SubDir/inside",
                     "/SUB DIRECTORY/INSIDE", "/longna~1.txt"):
            check(m.read(path) is not None)
        for piece in (1 if size == 512 else 100, 511, 512, 513, 5000, size + 1):
            check(m.read("/PIECES.BIN", piece=piece) == tree["/PIECES.BIN"], "pieces of", piece)
        check(bytes(m.image()) == bytes(image), "reading wrote to the disk")
        # Now change it, and read it with the other reader again.
        m.call("vfs_unlink", "/longna~1.txt")
        del tree["/LONGNA~1.TXT"]
        m.write("/PIECES.BIN", 100, b"changed")
        data = bytearray(tree["/PIECES.BIN"])
        data[100:107] = b"changed"
        tree["/PIECES.BIN"] = bytes(data)
        m.call("vfs_rename", "/xxxxxxxx.xxx", "/sub directory/Renamed.txt")
        tree["/sub directory/Renamed.txt"] = tree.pop("/exactly thir")
        m.call("vfs_unlink", "/\u03c3tart")
        del tree["/\u03c3TART"]
        m.write("/new", 0, b"new" * size)
        tree["/new"] = b"new" * size
        compare(m.tree(), tree)
        m.unmount()
        after = m.image()
        volume = check_image(after, tree)
        check(volume.free_count == volume.free)
        if b.active is not None:
            other = b.start + b.reserved + (1 - b.active) * b.fat_sectors
            check(after[other * 512:(other + b.fat_sectors) * 512] ==
                  image[other * 512:(other + b.fat_sectors) * 512], "the unused FAT was written")
        first = b.start * 512
        check(after[first:first + 512] == image[first:first + 512], "the boot sector was written")
        check(after[:first] == image[:first], "the partition table was written")
        n += 1
    return f"{n} images"


def only_read():
    """A session that changes nothing writes nothing, also when it ends in order. After one that
    was cut off, the free count stays unknown, because it says that the FATs may differ."""
    m = Machine()
    n = 0
    for options in ({}, {"start": 63}, {"fats": 1}, {"active": 1}):
        b = Builder(300, **options)
        b.add(b"FILE    BIN", bytes(range(250)) * 100)
        b.add_directory(b"DIR        ", short_slot(b"INSIDE     "))
        good = b.finish()
        info = (b.start + 1) * 512 + 488
        for free in (Volume(good).free, 7, FREE_UNKNOWN):
            for differ in range(b.fats if b.active is None else 1):
                image = bytearray(good)
                image[info:info + 4] = struct.pack("<I", free)
                if differ:                      # the entry of a lost cluster in the second FAT
                    at = (b.start + b.reserved + b.fat_sectors) * 512 + 200 * 4
                    image[at:at + 4] = b"\xff\xff\xff\x0f"
                    if free != FREE_UNKNOWN:
                        continue
                m.load(image)
                for _ in range(2):
                    check(m.mount() is None)
                    tree = m.tree()
                    check(m.space().free_kib == Volume(good).free // 2)
                    m.call("vfs_sync")
                    m.unmount()
                    check(m.disk.writes == 0, options, free, "a session that read made",
                          m.disk.writes, "writes")
                check(bytes(m.image()) == bytes(image))
                check(m.mount() is None)
                m.write("/new", 0, b"new" * 500)
                m.unmount()
                volume = check_image(m.image(), {**tree, "/new": b"new" * 500})
                check(volume.free_count == volume.free)
                n += 1
    return f"{n} disks"


def attributes():
    """Read-only files, and the times and attributes in entries."""
    m = Machine()
    b = Builder(100, junk=True)
    b.add(b"LOCKED  TXT", b"locked", attributes=0x21)
    b.add(b"HIDDEN  SYS", b"hidden", attributes=0x06)
    m.load(b.finish())
    check(m.mount() is None)
    m.write("/free.txt", 0, b"fr, and more that is cut off")
    m.truncate("/free.txt", 2)
    m.write("/free.txt", 2, b"ee")
    for name, call in [("write", lambda: m.write("/locked.txt", 0, b"x")),
                       ("truncate", lambda: m.truncate("/locked.txt", 0)),
                       ("empty", lambda: m.write("/locked.txt", 0, b"x", "TRUNCATE")),
                       ("unlink", lambda: m.call("vfs_unlink", "/LOCKED.TXT")),
                       ("replace", lambda: m.call("vfs_rename", "/free.txt", "/Locked.txt"))]:
        try:
            call()
            check(False, name, "worked")
        except Error as e:
            check(str(e) == "READ_ONLY", name, e)
    check(m.read_only() is None)
    m.call("vfs_rename", "/locked.txt", "/still locked.txt")
    m.write("/hidden.sys", 0, b"HID")
    volume = check_image(m.image(), {"/free.txt": b"free", "/still locked.txt": b"locked",
                                     "/HIDDEN.SYS": b"HIDden"})
    entries = dict(volume.files())
    check(entries["/still locked.txt"].attributes == 0x21)
    check(entries["/HIDDEN.SYS"].attributes == 0x26, "changed, and still hidden")
    now = struct.pack("<HH", 18 << 11 | 30 << 5 | 29, (2026 - 1980) << 9 | 12 << 5 | 24)
    raw = entries["/free.txt"].raw
    check(raw[14:18] == now and raw[22:26] == now and raw[18:20] == now[2:], "the times", raw)
    raw = entries["/HIDDEN.SYS"].raw
    check(raw[22:26] == now and raw[14:18] == b"\0" * 4, "the times", raw)
    raw = entries["/still locked.txt"].raw
    check(raw[22:26] == struct.pack("<HH", 0x6000, 0x5A21), "a rename keeps the time")
    behind = volume.read_clusters([entries["/free.txt"].first])[4:]
    check(not any(behind), "what was cut off or removed is still behind the end of the file")
    m.unmount()
    return "8 rules"


# ---------- names ----------

def names():
    """Case, characters outside ASCII, what is forbidden, and lengths."""
    m = Machine()
    lib = m.lib
    units = ctypes.c_uint16 * 1
    # The letters compare as Python has them in the blocks that names.c promises, and nothing
    # else is equal to anything but itself.
    blocks = [range(0x20, 0x180), range(0x386, 0x3CF), range(0x400, 0x530)]
    odd = {0xB5, 0xDF, 0x130, 0x131, 0x138, 0x149, 0x17F, 0x390, 0x3B0, 0x3C2}
    upper = {}
    for c in range(0x20, 0x10000):
        if 0xD800 <= c < 0xE000:
            continue
        u = chr(c).upper()
        promised = any(c in b for b in blocks) and c not in odd and len(u) == 1
        expected = ord(u) if promised else c
        upper[c] = expected
        check(lib.fat_names_equal(units(c), 1, units(expected), 1) == 1,
              f"{c:04x} is not equal to {expected:04x}")
        if expected == c and promised:
            for near in (c - 32, c + 32, c - 1, c + 1, c + 80):
                if 0x20 <= near < 0xD800 and near != c and chr(near).upper() != chr(c):
                    check(lib.fat_names_equal(units(c), 1, units(near), 1) == 0,
                          f"{c:04x} is equal to {near:04x}")
    m.load(Builder(2000).finish())
    check(m.mount() is None)

    def refused(name, error):
        for call in (lambda: m.write(b"/" + name, 0, b"x"),
                     lambda: m.call("vfs_mkdir", b"/" + name),
                     lambda: m.call("vfs_rename", "/there", b"/" + name)):
            try:
                call()
                check(False, name, "was allowed")
            except Error as e:
                check(str(e) == error, name, e)

    m.write("/there", 0, b"there")
    for c in list(range(1, 32)) + [127] + list(b'"*:<>?\\|'):
        refused(b"a" + bytes([c]) + b"b", "NAME")
    for name in (b"dot.", b"space ", b"...", b" ", b"\xff", b"\xc3", b"\xc0\x80", b"\xed\xa0\x80",
                 b"\xf4\x90\x80\x80", b"a\x80", b"\xef\xbf\xbf", b"\xc1\xa1", b"\xe0\x81\xa1",
                 b"\xf0\x80\x81\xa1", b"\xe0\x80\xaf"):
        refused(name, "NAME")
    refused(b"n" * 256, "NAME_TOO_LONG")
    refused("\u010d".encode() * 128, "NAME_TOO_LONG")
    tree = {"/there": b"there"}
    for name in ("n" * 255, "\u010d" * 127 + "x", "\u65e5" * 85, "\U0001F600" * 63, " leading",
                 "..two dots", ".x", "a.b.c.d", "x" * 13, "y" * 26, "z" * 12, "AUX", "a~1",
                 "UPPER.TXT", "Upper2.txt", "TOOLONGNAME.TXT", "SHORT.LONG", "it's", "100%", "`{}"):
        m.write("/" + name, 0, name.encode())
        tree["/" + name] = name.encode()
        check(m.read("/" + name.swapcase()) == name.encode(), name)
    compare(m.tree(), tree)
    volume = check_image(m.image(), tree)
    entries = {p[1:]: e for p, e in volume.files()}
    check(entries["UPPER.TXT"].short == b"UPPER   TXT")
    check(entries["Upper2.txt"].short == b"UPPER2  TXT")
    check(entries["TOOLONGNAME.TXT"].short == b"TOOLON~1TXT", entries["TOOLONGNAME.TXT"].short)

    # The name of the volume is in the root directory too.
    m.write("/BUILT", 0, b"built")
    built = dict(check_image(m.image()).files())["/BUILT"]
    check(built.short == b"BUILT~1    ", built.short)

    # 1100 names that start in the same way get 1100 short names.
    m.call("vfs_mkdir", "/many")
    for i in range(1100):
        m.write(f"/many/the same start {i}", 0, b"")
    volume = check_image(m.image())
    shorts = {e.short for p, e in volume.files() if p.startswith("/many/")}
    check(len(shorts) == 1100 and b"THESAM~1   " in shorts and b"THE~1100   " in shorts)
    # A new long name never takes the short name of another file.
    m.write("/THESAM~1.X", 0, b"1")
    m.write("/the same start.x", 0, b"2")
    check(m.read("/thesam~1.x") == b"1" and m.read("/thesam~2.x") == b"2")
    check_image(m.image())
    m.unmount()
    return f"{len(tree) + 1102} names"


# ---------- open files ----------

def open_files():
    """Files and directories that change while they are open."""
    m = Machine()
    m.load(Builder(400).finish())
    check(m.mount() is None)
    data = bytes(range(256)) * 20
    m.write("/removed", 0, data)
    fd = m.open("/removed", "READ", "WRITE")
    m.call("vfs_unlink", "/removed")
    m.write("/other", 0, b"o" * 5000)
    check(m.read_fd(fd, len(data)) == data, "a removed file lost its contents")
    m.fail()                                    # counts from here
    m.write_at(fd, len(data), b"more")
    check(m.read_fd(fd, 1 << 20) == data + b"more")
    m.write_at(fd, len(data) + 4, data)
    m.call("vfs_truncate", fd, 3 * len(data))
    check(m.read_fd(fd, 1 << 20) == (data + b"more" + data).ljust(3 * len(data), b"\0"))
    m.call("vfs_truncate", fd, len(data) + 1000)
    check(m.disk.flushes == 0, "a flush for a file without an entry")
    check(m.read_fd(fd, 1 << 20) == (data + b"more" + data)[:len(data) + 1000])
    check(Volume(m.image()).tree() == {"/other": b"o" * 5000})
    m.close(fd)
    check_image(m.image(), {"/other": b"o" * 5000})     # its clusters are free again

    fd = m.open("/other", "READ", "WRITE")
    m.call("vfs_rename", "/other", "/A much longer name than before.txt")
    m.write_at(fd, 0, b"O")
    m.call("vfs_mkdir", "/d")
    m.call("vfs_rename", "/a much longer name than before.txt", "/d/moved")
    m.write_at(fd, 5000, b"!")
    moved = b"O" + b"o" * 4999 + b"!"
    check_image(m.image(), {"/d": None, "/d/moved": moved})
    m.write("/new", 0, b"new")
    second = m.open("/new", "READ")
    m.call("vfs_rename", "/new", "/D/MOVED")
    check(m.read_fd(second, 10) == b"new" and m.read_fd(fd, 1 << 20) == moved,
          "both sides of a replaced file stay open")
    m.close(fd)
    m.close(second)
    check_image(m.image(), {"/d": None, "/d/moved": b"new"})

    # The same file through two descriptors, also by its short name.
    a, b = m.open("/d/moved", "READ", "WRITE"), m.open("/D/MOVED", "READ")
    m.write_at(a, 3, b"er")
    check(m.read_fd(b, 100) == b"newer")
    m.close(a)
    m.close(b)

    # A file that is emptied and written again gets other clusters. What the driver knew of the old
    # ones must not lead there.
    for size in (100, 600, len(data)):
        fd = m.open("/again", "READ", "WRITE", "CREATE")
        m.write_at(fd, 0, data[:size])
        check(m.read_fd(fd, size) == data[:size])
        m.call("vfs_truncate", fd, 0)
        m.write("/between", 0, data)
        m.write_at(fd, 0, data[::-1])
        check(m.read_fd(fd, len(data)) == data[::-1], "emptied, and then wrong")
        found = Volume(m.image()).tree()
        check(found["/again"] == data[::-1] and found["/between"] == data, "wrong on the disk")
        m.call("vfs_truncate", fd, 0)
        m.close(fd)
    m.call("vfs_unlink", "/again")
    m.call("vfs_unlink", "/between")

    # Remove everything while it is listed.
    for i in range(60):
        m.write(f"/d/file with a long name {i}", 0, b"%d" % i)
    fd, entry, seen = m.open("/d", "READ"), Dirent(), []
    while m.call("vfs_readdir", fd, ctypes.byref(entry), 1):
        seen.append(entry.name.decode())
        m.call("vfs_unlink", "/d/" + entry.name.decode())
    check(len(seen) == len(set(seen)) == 61, "listed", len(seen), "of 61")
    m.call("vfs_rmdir", "/d")
    check(m.call("vfs_readdir", fd, ctypes.byref(entry), 1) == 0)
    m.close(fd)
    check_image(m.image(), {})

    # A tree deeper than the kernel's stack: its nodes go away in one loop.
    path = ""
    for i in range(150):
        path += "/d"
        m.call("vfs_mkdir", path)
    fd = m.open(path, "READ")
    m.close(fd)
    check(m.lib.vfs_unmount(b"/") == 0 and m.lib.heap_allocations() == 0)
    check(len(check_image(m.image()).tree()) == 150)
    return "5 cases"


def open_directories():
    """A new size of a file is a change in its directory and in no other one. The root, a directory
    in it and one in that are open meanwhile, as the folder is that the Files app shows."""
    m = Machine()
    m.load(Builder(400).finish())
    check(m.mount() is None)
    m.lib.file_put.argtypes = m.lib.file_changes.argtypes = [ctypes.c_void_p]
    m.lib.file_changes.restype = ctypes.c_uint32
    dirs = "/", "/d", "/d/e"
    m.call("vfs_mkdir", "/d")
    m.call("vfs_mkdir", "/d/e")
    files = [m.open(d + "/f", "WRITE", "CREATE") for d in dirs]
    opened = [ctypes.c_void_p() for _ in dirs]
    for d, o in zip(dirs, opened):
        m.call("file_open", d, FLAGS["READ"], ctypes.byref(o))

    def changed(call, *args):
        before = [m.lib.file_changes(o) for o in opened]
        call(*args)
        return [d for d, o, n in zip(dirs, opened, before) if m.lib.file_changes(o) != n]

    for d, fd in zip(dirs, files):
        for size, want in (700, [d]), (700, []), (5000, [d]), (10, []):
            found = changed(m.write_at, fd, 0, b"x" * size)
            check(found == want, f"{size} bytes in {d}/f changed", found)
        for size, want in (100, [d]), (100, []), (0, [d]), (9000, [d]):
            found = changed(m.call, "vfs_truncate", fd, size)
            check(found == want, f"{d}/f with {size} bytes changed", found)
    for d, fd in zip(dirs, files):
        check(changed(m.call, "vfs_unlink", d + "/f") == [d])
        check(changed(m.write_at, fd, 0, b"y" * 9999) == [], "a removed file changed its directory")
        m.close(fd)
    for o in opened:
        m.lib.file_put(o)
    m.write("/d/e/f", 0, b"new")                # nobody uses its directory
    m.unmount()
    check_image(m.image(), {"/d": None, "/d/e": None, "/d/e/f": b"new"})
    return f"{len(dirs)} directories"


def first_change():
    """The free clusters are counted at the mount. The first change of a session must not read the
    whole FAT for that, because every other thread waits for the file systems meanwhile."""
    m = Machine()
    b = Builder(100000)
    b.add(b"FILE    BIN", b"x" * 5000)
    m.load(b.finish())
    m.fail()
    check(m.mount() is None and m.disk.reads > b.fat_sectors // 8, "the FAT was not read")
    m.disk.reads = 0
    m.write("/new", 0, b"new" * 500)
    check(m.disk.reads <= 10, "read", m.disk.reads, "times")
    check(m.space().free_kib == (100000 - 1 - 10 - 3) // 2 and m.disk.reads <= 10)
    m.unmount()
    # It is no reason not to mount the disk if that fails. The change then says it.
    m.load(b.finish())
    m.fail("read", 60, 1)
    check(m.mount() is None and m.disk.reads > 60)
    try:
        m.write("/new", 0, b"new" * 500)
        check(False, "a file was made without the FAT")
    except Error as e:
        check(str(e) == "IO", e)
    m.fail()
    m.write("/new", 0, b"new" * 500)
    m.unmount()
    check_image(m.image(), {"/FILE.BIN": b"x" * 5000, "/new": b"new" * 500})
    return "100000 clusters"


def full_disk():
    """Fills the disk, and empties it again."""
    m = Machine()
    m.load(Builder(51).finish())
    check(m.mount() is None)
    free = m.space().free_kib * 1024
    check(free == 50 * 512, free)
    check(m.write("/all", 0, b"a" * (free + 5000)) == free, "a write takes what there is")
    check(m.space().free_kib == 0)
    for call in (lambda: m.write("/ALL", free, b"x"), lambda: m.call("vfs_mkdir", "/d"),
                 lambda: m.truncate("/all", free + 1), lambda: m.write("/b", 0, b"x")):
        try:
            call()
            check(False, "worked on a full disk")
        except Error as e:
            check(str(e) == "NO_SPACE", e)
    tree = {"/all": b"a" * free, "/b": b""}
    check_image(m.image(), tree)
    m.write("/all", 0, b"A")
    m.call("vfs_rename", "/all", "/full")
    for i in range(10):                         # the root has one free slot in the end
        m.write(f"/{i}", 0, b"")
    try:
        m.write("/one more with a long name", 0, b"")
        check(False, "the directory grew on a full disk")
    except Error as e:
        check(str(e) == "NO_SPACE", e)
    check_image(m.image())
    m.call("vfs_unlink", "/full")
    check(m.space().free_kib * 1024 == free)
    m.write("/one more with a long name", 0, b"x" * 1000)
    m.unmount()
    volume = check_image(m.image())
    check(volume.free_count == volume.free == 50 - 1 - 2)

    # A new directory needs a cluster, and here its entry needs another one. With one left it
    # must not take that.
    m.load(Builder(51).finish())
    check(m.mount() is None)
    m.write("/ALL", 0, b"a" * (49 * 512))
    for i in range(14):
        m.write(f"/{i}", 0, b"")
    try:
        m.call("vfs_mkdir", "/D")
        check(False, "a directory without room for its entry")
    except Error as e:
        check(str(e) == "NO_SPACE", e)
    check(check_image(m.image()).free == 1)
    m.unmount()

    # Another system can leave clusters to a file without contents. If it can't grow, its entry
    # still leads to the first one, which must not come free.
    b = Builder(51)
    b.slots[None] += short_slot(b"ZERO    TXT", b.chain(b"zero" * 200), 0)
    m.load(b.finish())
    check(m.mount() is None)
    m.write("/ALL", 0, b"a" * (48 * 512))
    for call in (lambda: m.truncate("/ZERO.TXT", 1025), lambda: m.write("/ZERO.TXT", 1024, b"x")):
        try:
            call()
            check(False, "a file grew on a full disk")
        except Error as e:
            check(str(e) == "NO_SPACE", e)
        check_image(m.image(), {"/ALL": b"a" * (48 * 512), "/ZERO.TXT": b""}, clean=False)
    m.write("/NEW", 0, b"n" * 512)              # it gets the second one
    m.unmount()
    check(m.mount() is None)
    m.write("/ZERO.TXT", 0, b"z" * 512)
    check_image(m.image(), {"/ALL": b"a" * (48 * 512), "/NEW": b"n" * 512, "/ZERO.TXT": b"z" * 512})
    m.unmount()
    return "50 clusters"


# ---------- formatting ----------

def format_disk(m):
    """Returns the result and the reason."""
    why = ctypes.c_char_p()
    code = m.lib.disk_format(ctypes.byref(why))
    return code, why.value and why.value.decode()


def formatting(sectors):
    """Formats a disk, and does it again after a session that ended in the middle."""
    m, second = Machine(), Machine()
    m.load(new_mark(), sectors)
    check(m.mount() == "there is no FAT32 volume on it")
    check(format_disk(m)[0] == 1)
    log, flushes = m.log(), m.flushes
    volume = check_image(m, {})
    check(volume.free_count == volume.free == volume.clusters - 1)
    check(volume.label == b"QWERTY OS  ")
    check(volume.data % 8 == 0 or volume.cluster_sectors == 1, "clusters are not aligned")
    check(volume.clusters >= 65525, "others would take it for FAT16:", volume.clusters)
    waste = volume.fat_sectors * 128 - volume.clusters
    check(waste < 128 * 5, "the FAT is", waste, "entries too long")
    check(format_disk(m)[0] == 0 and not m.log(), "it was formatted twice")
    check([s for s, _ in log].index(0) == len(log) - 1, "sector 0 is not last")
    head = volume.data + volume.cluster_sectors
    check(max(s for s, _ in log) < head, "it wrote more than it needs")
    good = m[0:head * 512]

    # Stopped after any sector, the next session finds a new disk again. What was on the disk
    # before does not matter.
    rng = random.Random(sectors)
    for n in rng.sample(range(len(log)), 4) + [len(log) - 1]:
        part = bytearray(new_mark() + rng.randbytes(512 * (head - 1)))
        for sector, data in log[:n]:
            part[sector * 512:sector * 512 + 512] = data
        second.load(part, sectors)
        check(format_disk(second)[0] == 1 and second[0:head * 512] == good, "cut off after", n)
    # After a power cut any of the sectors since the last flush can be missing. If the first one is
    # there, all are.
    part = new_mark() + rng.randbytes(512 * (head - 1))
    done = 0
    for cut in power_cuts(part, log, flushes, rng, 30):
        done += cut[:512] != new_mark()
        check(cut[:512] == new_mark() or cut == good, "a power cut left half a volume")
    check(done, "no power cut came after the first sector")
    m.load(new_mark(), sectors)
    m.fail("write", 3)
    code, why = format_disk(m)
    check(code == -1 and why, "it failed without a reason")
    check(m[0:512] == new_mark(), "a failed format lost the mark")
    m.fail()
    check(format_disk(m)[0] == 1)
    check(m.mount() is None and m.read_only() is None)
    m.write("/first file.txt", 0, b"hello")
    m.unmount()
    check_image(m, {"/first file.txt": b"hello"})
    return f"{sectors // 2048} MiB, {volume.clusters} clusters"


def never_formatted():
    """Any other disk stays as it is, one with zeros too."""
    m = Machine()
    mark = new_mark()
    end = mark.index(b"\0")
    images = [bytes(512), mark[:end - 1] + bytes(513 - end), b" " + mark[:511],
              mark[:end] + b"x" + mark[end + 1:], mark[:511] + b"x", mark.lower(),
              bytes(512) + mark]
    images += [mark[:i] + bytes([mark[i] ^ 0x20]) + mark[i + 1:] for i in range(end)]
    for first in images:
        m.load(first, 70000)
        check(format_disk(m)[0] == 0, first)
        check(m.disk.writes == 0 and m[0:len(first)] == first, first, "was written")
    m.load(mark, 66599)
    check(format_disk(m)[0] == -1 and m.disk.writes == 0)
    m.load(mark, 70000)
    m.fail("read", 0)
    check(format_disk(m)[0] == -1 and m.disk.writes == 0)
    return f"{len(images) + 2} disks"


# ---------- a power cut ----------

def count_unknown():
    """After a power cut FSInfo has a number only if everything else is as it was before the
    session or complete. Else the next session would not repair the second FAT."""
    m, rng = Machine(), random.Random(3)
    b = Builder(300)
    b.add_directory(b"DIR        ")
    b.add(b"FILE    TXT", b"contents" * 400)
    b.add(b"OTHER   TXT", b"other" * 300)
    image = b.finish()
    info = b.start + 1
    at = info * 512 + 488
    n = unknown = 0
    for name, call in (
            ("write", lambda: m.write("/new", 0, b"new" * 1000)),
            ("overwrite", lambda: m.write("/file.txt", 100, b"new" * 100)),
            ("grow", lambda: m.truncate("/file.txt", 9000)),
            ("shrink", lambda: m.truncate("/file.txt", 700)),
            ("remove", lambda: m.call("vfs_unlink", "/file.txt")),
            ("mkdir", lambda: m.call("vfs_mkdir", "/new")),
            ("rename", lambda: m.call("vfs_rename", "/file.txt", "/dir/a long name.txt")),
            ("replace", lambda: m.call("vfs_rename", "/file.txt", "/other.txt"))):
        m.load(image)
        check(m.mount() is None)
        m.log()
        call()
        m.call("vfs_sync")
        log, flushes = m.log(), m.flushes
        m.unmount()
        complete = m.image()
        for cut in power_cuts(image, log, flushes, rng, 60):
            n += 1
            if cut[at:at + 4] == b"\xff\xff\xff\xff":
                unknown += 1
                continue
            for whole in (image, complete):
                if cut[:at] + cut[at + 8:] == whole[:at] + whole[at + 8:]:
                    break
            else:
                check(False, name, "changed the disk before FSInfo")
    check(unknown > n // 3, "only", unknown, "of", n, "in the middle")
    return f"{n} power cuts"


def names_over_sectors():
    """A power cut while an entry is written that lies in one, two or three sectors, for a rename, a
    new file and a new directory. The name must be there in full or not at all, and with a rename
    the old one instead. With one sector per cluster the directory has to grow in some cases."""
    m, second, rng = Machine(), Machine(), random.Random(4)
    removed = b"\xe5" + short_slot(b"REMOVED TXT", 3, 99)[1:]
    n = 0
    for (sectors, start, slots), place in itertools.product(
            ((1, 5, 2), (1, 15, 2), (1, 15, 20), (4, 9, 8), (4, 15, 2), (4, 13, 20)),
            ("end", "old entries behind the end", "gap")):
        b = Builder(60, cluster_sectors=sectors, junk=True)
        b.add(b"FILE    TXT", b"contents" * 100)
        b.add_directory(b"MOVED      ", short_slot(b"INSIDE  TXT"))
        first = b.chain(b"beside" * 50)
        # The slots of /DIR: ".", "..", files up to start, and there the place for the new entry.
        inside = b"".join(short_slot(b"FILL%04d   " % i) for i in range(start - 2))
        old = short_slot(b"BESIDE  TXT", first, 300)
        if place == "gap":                      # BESIDE.TXT is in the sector with the short name
            inside += removed * slots + old
        else:
            inside = old + inside[32:]
            if place != "end":
                inside += bytes(32) + short_slot(b"JUNK    TXT", 3, 9) * 30
        b.add_directory(b"DIR        ", inside)
        # The long name of this one starts in the sector before that of its short name.
        old = "a long name that is in two sectors.txt"
        b.add_directory(b"OLD        ",
                        b"".join(short_slot(b"FILL%04d   " % i) for i in range(12)) +
                        long_slots(old, b"ALONGN~1TXT") +
                        short_slot(b"ALONGN~1TXT", b.chain(b"old" * 100), 300))
        image = b.finish()
        new = "/DIR/" + "a long name".ljust(13 * slots - 15, "x")
        for what, *call in (("a file moves", "vfs_rename", "/FILE.TXT", new),
                            ("a directory moves", "vfs_rename", "/MOVED", new),
                            ("a file gets another name", "vfs_rename", "/DIR/BESIDE.TXT", new),
                            ("a long name goes", "vfs_rename", "/OLD/" + old, "/OLD/b.txt"),
                            ("a new directory", "vfs_mkdir", new), ("a new file", None)):
            m.load(image)
            check(m.mount() is None)
            before = m.tree()
            m.log()
            if call[0]:
                m.call(*call)
            else:
                m.write(new, 0, b"")
            log, after = m.log(), m.tree()
            check((call[-1] or new) in after)
            m.unmount()
            for cut in power_cuts(image, log, m.flushes, rng, 100):
                second.load(cut)
                check(second.mount() is None)
                tree = second.tree()
                about = f"{what}, {slots} slots from {start}, {place}, {sectors} sectors:"
                check(tree in (before, after), about, tree.keys() ^ after.keys())
                check(second.read_only() is None, about, second.read_only())
                second.unmount()
                check_image(second.image(), tree, clean=False)
                n += 1
    return f"{n} power cuts"


def safe_saves():
    """A file is saved as filesystem.md tells programs to do it: everything goes into a second file,
    which is then renamed over the first. After a power cut at any time, until the clusters of the
    old contents are free, the name has all of the old contents or all of the new ones. That is also
    so if one of the flushes fails, each of them in turn. The next session can save the file again,
    over what is left of the second one."""
    m, second, rng = Machine(), Machine(), random.Random(5)
    short, long = ("NOTES.TXT", "NOTES.NEW"), ("a file to be saved.txt", "a file to be saved.new")
    n = cases = apart = failed = 0
    # The slot in /DIR where the entry of the file starts. That of the second one comes next.
    for sectors, (start, name, temporary), (old, new) in itertools.product(
            (1, 4), ((2, *short), (2, *long), (14, *long), (15, *short), (13, short[0], long[1])),
            ((700, 3000), (3000, 700), (0, 700), (700, 0))):
        name, temporary = "/DIR/" + name, "/DIR/" + temporary
        old, new = (b"old " * old)[:old], (b"new " * new)[:new]
        b = Builder(80, cluster_sectors=sectors, junk=True)
        b.add(b"OTHER   TXT", b"other" * 300)
        b.add_directory(b"DIR        ", b"".join(short_slot(b"FILL%04d   " % i)
                                                 for i in range(start - 2)))
        m.load(b.finish())
        check(m.mount() is None)
        m.write(name, 0, old)
        m.unmount()
        image = m.image()
        record = Volume(image, contents=False).reserved - 1
        cases += 1
        for fail_at in itertools.count(-1):     # -1: none fails
            m.load(image)
            check(m.mount() is None)
            m.log()
            m.fail("flush", fail_at)
            try:
                m.write(temporary, 0, new)
                m.call("vfs_rename", temporary, name)
                error = None
            except Error as e:
                error = str(e)
            flushes, log = m.disk.flushes, m.log()
            m.fail()
            check(m.read(name) in ((old, new) if error else (new,)))
            m.unmount()
            if fail_at >= flushes:
                break
            check((error is None) == (fail_at < 0), "flush", fail_at, error)
            failed += fail_at >= 0
            apart += fail_at < 0 and any(sector == record for sector, _ in log)
            for cut in power_cuts(image, log, m.flushes, rng, 60 if fail_at < 0 else 16):
                second.load(cut)
                check(second.mount() is None)
                about = (f"{temporary} to {name}, {len(old)} to {len(new)} bytes, "
                         f"{sectors} sectors, flush {fail_at} fails:")
                found = attempt(lambda: second.read(name))
                check(found in (old, new), about, found)
                if rng.random() < 0.3:
                    second.write(temporary, 0, new + b"again" * 200, "TRUNCATE")
                    second.call("vfs_rename", temporary, name)
                    check(second.read(name) == new + b"again" * 200, about, "saved again")
                check(second.read("/OTHER.TXT") == b"other" * 300, about, "another file")
                check(second.read_only() is None, about, second.read_only())
                second.unmount()
                check_image(second.image(), clean=False)
                n += 1
    check(0 < apart < cases)
    return (f"{cases} files, {apart} with entries in two sectors, {failed} flushes that fail, "
            f"{n} power cuts")


class History:
    """The trees after each of some calls, and what a power cut may leave of them.

    A file is followed through its renames. It may be as it was after any call since the last
    flush, and it may be missing only if one of them made or removed it. Its size is that of one of
    these states, and so are its contents. Only where later calls wrote over them can they be
    newer, unless the file was cut in between."""

    def __init__(self, machine):
        self.m, self.image = machine, machine.image()
        self.states, self.log, self.flushes = [], [], []
        self.ends = []                          # how long the log was after each call
        self.ids = itertools.count()
        machine.log()
        self.add(machine.tree())

    def add(self, tree, moved=None):
        """tree is what there is after a call. moved are the paths of a rename, from and to."""
        old, new = dict(self.states[-1] if self.states else {}), {}
        if moved:
            there = below(old, moved[0])
            old = {p: f for p, f in old.items() if p not in there and p != moved[1]}
            old.update((moved[1] + p[len(moved[0]):], f) for p, f in there.items())
        for path, data in tree.items():
            file, cuts, before = old.get(path, (None, 0, data))
            if file is None:
                file = next(self.ids)
            new[path] = file, cuts + (data is not None and len(data) < len(before)), data
        self.states.append(new)
        self.log += self.m.log()
        self.flushes += self.m.flushes
        self.ends.append(len(self.log))

    def candidates(self, states, path, data):
        """Which files can this be? A new one is made empty before anything is in it."""
        found, old = set(), {f for f, _, _ in states[0].values()}
        for i, state in enumerate(states):
            file, cuts, was = state.get(path, (None, 0, None))
            if file is None or file in found or (was is None) != (data is None):
                continue
            if was != data and (data or file in old):
                if len(was) != len(data):
                    continue
                later = [d for s in states[i:] for f, c, d in s.values()
                         if f == file and c == cuts]
                if not all(any(at < len(d) and d[at] == byte for d in later)
                           for at, byte in enumerate(data)):
                    continue
            found.add(file)
        return found

    def check_tree(self, tree, last):
        """Can this be there if last was the last flush?"""
        start = self.flushes.index(last)
        end = len(self.flushes) - self.flushes[::-1].index(last)
        first = max(i for i, n in enumerate(self.ends) if n <= start)
        states = self.states[first:next(i for i, n in enumerate(self.ends) if n >= end) + 1]
        about = f"after call {first} of {len(self.ends) - 1}:"
        seen = collections.Counter()
        for path, data in tree.items():
            files = self.candidates(states, path, data)
            size = "a directory" if data is None else f"{len(data)} bytes"
            check(files, about, path, "with", size, "is none of",
                  [len(s[path][2] or b"") for s in states if path in s])
            seen.update(files if len(files) == 1 else ())
            seen.update({f: 0 for f in files})
        check(all(n < 2 for n in seen.values()), about, "a file has two names", sorted(tree))
        always = set.intersection(*({f for f, _, _ in s.values()} for s in states))
        check(always <= seen.keys(), about, "lost:",
              [p for p, f in states[0].items() if f[0] in always - seen.keys()])

    def check(self, second, rng, most):
        """Tries power cuts. Returns how many."""
        n = 0
        for last, cut in power_cuts_after(self.image, self.log, self.flushes, rng, most):
            second.load(cut)
            check(second.mount() is None)
            try:
                tree = second.tree()
            except Error as e:
                raise AssertionError(f"reading gives {e}: {second.read_only()}") from None
            self.check_tree(tree, last)
            check(second.read_only() is None, second.read_only())
            if rng.random() < 0.1:              # everything can be changed and removed
                for path in sorted(tree, reverse=True):
                    if tree[path] is None:
                        second.call("vfs_rmdir", path)
                    else:
                        second.write_at_end(path, b"more" * 300)
                        second.call("vfs_unlink", path)
                tree = {}
            check(second.read_only() is None, second.read_only())
            second.unmount()
            check_image(second.image(), tree, clean=False)
            n += 1
        return n


LONG_PATH = "/OLD/a long name that is in two sectors.txt"


def two_kinds(in_pieces):
    """A disk with some files. Either the clusters of a file follow each other, and the free ones
    begin right before the end of a sector of the FAT, or each cluster is in another sector of the
    FAT than the one before."""
    b = Builder(600, junk=True)
    b.order = iter([c for row in zip(range(130, 160), range(3, 33), range(390, 420),
                                     range(260, 290)) for c in row] if in_pieces
                   else range(111, 600))
    b.add(b"FILE    TXT", bytes(range(1, 252)) * 12)
    b.add(b"SMALL   TXT", b"small" * 60)
    b.add(b"EMPTY   TXT")
    # The long name of this one starts in the sector before that of its short name.
    b.add_directory(b"OLD        ",
                    b"".join(short_slot(b"FILL%04d   " % i) for i in range(12)) +
                    long_slots(LONG_PATH[5:], b"ALONGN~1TXT") +
                    short_slot(b"ALONGN~1TXT", b.chain(b"old" * 400), 1200))
    b.add(b"OTHER   TXT", b"other" * 200)
    # Another system can leave a cluster to a file without contents.
    b.slots[None] += short_slot(b"ZERO    TXT", b.chain(b"zero"), 0)
    free = next(b.order)
    image = b.finish()
    image[1004:1008] = free.to_bytes(4, "little")   # where FSInfo says to look for one
    return image


def changed_files():
    """A power cut while a file is written, cut or removed, also if one of the flushes fails, each
    of them in turn."""
    m, second, rng = Machine(), Machine(), random.Random(6)
    n = failed = 0

    def in_turn(*calls):
        for call in calls:
            call()
            yield

    def pieces(path, count, start=0):
        for i in range(count):
            m.write(path, start + 700 * i, bytes([65 + i]) * 700)
            yield

    new = b"new contents " * 150
    changes = {
        "a new file": lambda: m.write("/new.txt", 0, new),
        "contents for an empty file": lambda: m.write("/EMPTY.TXT", 0, new),
        "contents for an empty file with a cluster": lambda: m.write("/ZERO.TXT", 0, new),
        "longer, an empty file with a cluster": lambda: m.truncate("/ZERO.TXT", 3000),
        "removed, an empty file with a cluster": lambda: m.call("vfs_unlink", "/ZERO.TXT"),
        "more at the end": lambda: m.write_at_end("/FILE.TXT", new),
        "more in the last cluster": lambda: m.write_at_end("/SMALL.TXT", b"new"),
        "over the end": lambda: m.write("/FILE.TXT", 2500, new),
        "behind the end": lambda: m.write("/SMALL.TXT", 1700, new),
        "in the middle": lambda: m.write("/FILE.TXT", 700, new),
        "longer": lambda: m.truncate("/FILE.TXT", 6000),
        "shorter": lambda: m.truncate("/FILE.TXT", 700),
        "shorter in the last cluster": lambda: m.truncate("/FILE.TXT", 2900),
        "to nothing": lambda: m.truncate("/FILE.TXT", 0),
        "removed": lambda: m.call("vfs_unlink", "/FILE.TXT"),
        "removed, with a long name": lambda: m.call("vfs_unlink", LONG_PATH),
        "removed, empty and with a long name": lambda: in_turn(
            lambda: m.truncate(LONG_PATH, 0), lambda: m.call("vfs_unlink", LONG_PATH)),
        "straight over it": lambda: in_turn(
            lambda: m.truncate("/FILE.TXT", 0), lambda: m.write("/FILE.TXT", 0, new)),
        "piece by piece": lambda: pieces("/new.txt", 4),
        "piece by piece at the end": lambda: pieces("/SMALL.TXT", 4, 300),
        "cut and written again": lambda: in_turn(
            lambda: m.truncate("/SMALL.TXT", 40), lambda: m.write("/SMALL.TXT", 40, new[:700])),
        "removed, and a new one": lambda: in_turn(
            lambda: m.call("vfs_unlink", "/FILE.TXT"), lambda: m.write("/new.txt", 0, new)),
    }
    for in_pieces, (what, change) in itertools.product((False, True), changes.items()):
        image = two_kinds(in_pieces)
        for fail_at in itertools.count(-1):     # -1: none fails
            m.load(image)
            check(m.mount() is None)
            history = History(m)
            m.fail("flush", fail_at)
            try:
                steps = change()
                for _ in steps if hasattr(steps, "__next__") else ():
                    history.add(m.tree())
                error = None
            except Error as e:
                error = str(e)
            flushes = m.disk.flushes
            m.fail()
            history.add(m.tree())
            m.unmount()
            if fail_at >= flushes:
                break
            failed += fail_at >= 0
            try:
                check(error is None or fail_at >= 0, error)
                n += history.check(second, rng, 24 if fail_at < 0 else 6)
            except AssertionError as e:
                raise AssertionError(f"{what}{', in pieces' if in_pieces else ''}"
                                     f"{f', flush {fail_at} fails' if fail_at >= 0 else ''}: {e}"
                                     ) from None
    return f"{2 * len(changes)} changes, {failed} flushes that fail, {n} power cuts"


def failed_changes(kind, every):
    """The disk fails at each of its calls in turn while an open file is changed, or something new
    is made. What the driver knows of the file must be what is on the disk. No cluster may be lost,
    and the change must work once the disk does. Only an error in a FAT or an entry may keep that
    from happening: the volume is read-only then."""
    m = Machine()
    new, name = b"new contents " * 150, "/OLD/a" + " very" * 40 + " long name"
    changes = {
        "more at the end": ("/FILE.TXT", lambda fd: m.write_at(fd, 3012, new)),
        "more in the last cluster": ("/SMALL.TXT", lambda fd: m.write_at(fd, 300, b"new")),
        "over the end": ("/FILE.TXT", lambda fd: m.write_at(fd, 2500, new)),
        "behind the end": ("/SMALL.TXT", lambda fd: m.write_at(fd, 1700, new)),
        "contents for an empty file": ("/EMPTY.TXT", lambda fd: m.write_at(fd, 0, new)),
        "contents for an empty file with a cluster": (
            "/ZERO.TXT", lambda fd: m.write_at(fd, 0, new)),
        "longer": ("/FILE.TXT", lambda fd: m.call("vfs_truncate", fd, 6000)),
        "longer, an empty file": ("/EMPTY.TXT", lambda fd: m.call("vfs_truncate", fd, 3000)),
        "shorter": ("/FILE.TXT", lambda fd: m.call("vfs_truncate", fd, 700)),
        "to nothing": ("/FILE.TXT", lambda fd: m.call("vfs_truncate", fd, 0)),
        "a new directory": ("/new", lambda _: m.call("vfs_mkdir", "/new")),
        "a new directory with a long name": (name, lambda _: m.call("vfs_mkdir", name)),
        # Unlike /OLD, the root is in use all the time, so the driver goes on with what it knows.
        "a new directory, the root grows": (name[4:], lambda _: m.call("vfs_mkdir", name[4:])),
    }
    failed = refused = 0

    def lost(volume):
        return [text for text in volume.leftovers if "lost" in text]

    def run(image, path, change, at):
        """Returns how many calls the change made, whether it worked at once, and what is there in
        the end: the tree, and how many clusters are free once path is removed. That is None if
        the volume is read-only."""
        m.load(image)
        check(m.mount() is None)
        is_new = path not in Volume(image).tree()
        fd = None if is_new else m.open(path, "READ", "WRITE")
        m.fail(kind, at, every)
        try:
            done = change(fd) in (0, len(new), 3)   # not a write that got only halfway
        except Error:
            done = False
        calls = getattr(m.disk, kind + "s" if kind != "flush" else "flushes")
        m.fail()
        volume = check_image(m.image(), clean=False)
        if fd is not None:
            data = volume.tree()[path]
            check(m.size(fd) == len(data), "the driver says", m.size(fd), "bytes, not", len(data))
            check(m.read_fd(fd, 1 << 20) == data, "the driver has other contents")
        end = None
        if not m.read_only():
            check(not lost(volume), *lost(volume))
            check(not volume.fat_differences, "the FATs differ")
            if not done:
                change(fd)
            volume = check_image(m.image(), clean=False)
            check(not lost(volume), "the second time:", *lost(volume))
            tree = volume.tree()
            if fd is not None:
                m.close(fd)
            m.call("vfs_rmdir" if is_new else "vfs_unlink", path)
            volume = check_image(m.image(), clean=False)
            check(m.space().free_kib == volume.free // 2, "the free clusters are not counted right")
            end = tree, volume.free
        else:
            check(kind != "write" or calls == at + 1, "it wrote to a volume that is read-only")
            if fd is not None:
                m.close(fd)
        m.unmount()
        return calls, done, end

    for in_pieces, (what, (path, change)) in itertools.product((False, True), changes.items()):
        image = two_kinds(in_pieces)
        _, done, expected = run(image, path, change, -1)
        check(done and expected, what, "does not work")
        for at in itertools.count():
            try:
                calls, done, end = run(image, path, change, at)
                if calls <= at:
                    break
                if end:
                    compare(end[0], expected[0])
                    check(end[1] == expected[1], end[1], "clusters are free, not", expected[1])
            except (AssertionError, Error) as e:
                raise AssertionError(f"{what}{', in pieces' if in_pieces else ''}, {kind} {at}: {e}"
                                     ) from None
            failed += not done
            refused += not end
    return f"{2 * len(changes)} changes, {failed} that fail, {refused} times read-only after it"


def random_cuts(seed, steps):
    """Random calls, and after them a power cut at any time."""
    m, second, rng = Machine(), Machine(), random.Random(seed)
    m.load(Builder(300, junk=True).finish())
    check(m.mount() is None)
    calls, n = Calls(m, Model(), rng, 3000), 0
    history, texts = History(m), []
    for _ in range(steps):
        texts.append(calls.step())
        history.add(calls.model.tree(), calls.moved)
    m.unmount()
    try:
        n = history.check(second, rng, 12)
    except AssertionError as e:
        at = re.search(r"after call (\d+)", str(e))
        near = texts[int(at[1]):int(at[1]) + 4] if at else ""
        raise AssertionError(f"{e}. The next calls: {near}") from None
    return f"{steps} calls, {n} power cuts"


# ---------- a rename that was cut off ----------

def renames(m):
    """A disk before each of some renames whose entries are in two sectors, what they change, the
    images after each of their sectors, and some that a power cut can leave."""
    rng = random.Random(8)
    b = Builder(100)
    b.add_directory(b"DIR        ")
    b.add_directory(b"MOVED      ", short_slot(b"INSIDE  TXT"))
    first = b.chain(b"contents" * 100)
    b.slots[None] += short_slot(b"FILE    TXT", first, 800)
    b.add(b"EMPTY   TXT")
    b.add(b"OTHER   TXT", b"other" * 300)
    # Behind its end this directory has old entries of the file: they must not be taken for a name.
    b.add_directory(b"STALE      ", bytes(32) + short_slot(b"OLD     TXT", first, 800) * 13)
    image = b.finish()
    m.load(image)
    check(m.mount() is None)
    m.call("vfs_rename", "/other.txt", "/dir/other.txt")
    m.write("/dir/none.txt", 0, b"")
    m.unmount()
    image = m.image()
    for old, new in (("/FILE.TXT", "/DIR/a long new name.txt"), ("/FILE.TXT", "/DIR/other.txt"),
                     ("/EMPTY.TXT", "/DIR/new.txt"), ("/EMPTY.TXT", "/DIR/none.txt"),
                     ("/EMPTY.TXT", "/DIR/other.txt"), ("/FILE.TXT", "/DIR/none.txt"),
                     ("/FILE.TXT", "/STALE/a long new name.txt"),
                     ("/MOVED", "/DIR/moved")):
        m.load(image)
        check(m.mount() is None)
        m.log()
        m.call("vfs_rename", old, new)
        before, after = Volume(image).tree(), m.tree()
        cut, states, log = bytearray(image), [], m.log()
        for sector, data in log:
            cut[sector * 512:sector * 512 + 512] = data
            states.append(bytes(cut))
        lost = list(power_cuts(image, log, m.flushes, rng, 80))
        m.fail()
        while attempt(m.unmount) is not None:
            pass
        yield old, new, before, after, states, lost


def cut_renames():
    """A rename is cut off after each sector, and another system uses the disk before the next
    session. The file is never lost, and it never leads to clusters that somebody else can get.

    The other system is the driver too, on a disk without the record."""
    m, second = Machine(), Machine()
    cases = twice = apart = reused = 0

    def session(image, *call):
        """What is on the disk after a session that makes a call. Without one it is the next one
        of Qwerty OS, and with one another system."""
        image, record = bytearray(image), None
        if call:
            at = (Volume(image, contents=False).reserved - 1) * 512
            record, image[at:at + 512] = image[at:at + 512], bytes(512)
        second.load(image)
        check(second.mount() is None)
        if call:
            getattr(second, call[0])(*call[1:])
        tree = None if call else second.tree()
        check(second.read_only() is None, second.read_only())
        second.unmount()
        image = second.image()
        if call:
            image[at:at + 512] = record
        else:
            check_image(image, tree, clean=False)
            check(not any(Volume(image).record), "the record is still there")
        return image

    for old, new, before, after, states, lost in renames(m):
        for image in lost:
            found = Volume(session(image)).tree()
            check(found in (before, after), old, "to", new, "and a power cut:", found.keys())
            cases += 1
        both = {**below(before, old), **after}
        for image in states:
            volume = Volume(image)
            tree = volume.tree()
            check(tree == before or tree == after or (tree == both and volume.places), old, new,
                  "neither before nor after")
            if not volume.places:
                continue
            what = f"{old} to {new}, with {sorted(tree.keys() - before.keys()) or 'the old name'}"
            # An empty file that replaces another one: that is there before and after.
            unclear = before == both
            expected = after if tree == both else tree
            cases += 1
            twice += tree == both and not unclear
            for state in (image, counted(image)):
                found = Volume(session(state)).tree()
                check(found == expected or unclear and found == before, what, "was not finished")
            # A damaged record is dropped. It is not written while there are two names.
            if tree == before:
                state = bytearray(image)
                state[(volume.reserved - 1) * 512 + 30] ^= 1
                check(Volume(session(state)).tree() == before, what, "with a damaged record")
            is_dir = before[old] is None
            for name in {old, new} & tree.keys():
                other = new if name == old else old
                shared = tree == both and before[old]
                # The other system removes one of the names.
                if is_dir:
                    state = session(image, "call", "vfs_unlink", name + "/INSIDE.TXT")
                    state = session(state, "call", "vfs_rmdir", name)
                else:
                    state = session(image, "call", "vfs_unlink", name)
                found = Volume(session(state)).tree()
                left = {p: d for p, d in tree.items() if p not in below(tree, name)}
                if tree == both and is_dir:
                    left = {p: d for p, d in left.items() if p not in below(tree, other)}
                elif shared:
                    left[other] = b""           # not a name for clusters that are free
                check(found == left, what, "and", name, "was removed:", found.keys())
                if is_dir:
                    continue
                # An empty file can get the place of the name that was removed. It stays.
                state = session(image, "call", "vfs_unlink", name)
                path = name[:name.rindex("/")] + "/Z.TXT"
                state = session(state, "write", path, 0, b"")
                reused += any(p == path and e.at in volume.places for p, e in Volume(state).files())
                check(Volume(session(state)).tree() == {**left, path: b""}, what, "and", name,
                      "was removed for", path)
                # Or it writes to the file.
                for size, free in ((0, 2), (0, 60), (300, 2), (3000, 2)):
                    data = b"written elsewhere"
                    state = session(image, "truncate", name, size)
                    at = (volume.start + 1) * 512 + 492
                    state[at:at + 4] = struct.pack("<I", free)  # where it takes clusters from
                    state = session(state, "write_at_end", name, data)
                    contents = tree[name][:size].ljust(size, b"\0") + data
                    found = Volume(session(state)).tree()
                    left = {**tree, name: contents}
                    if shared and Volume(state).two_names:
                        del left[old]
                        left[new] = contents
                    elif shared:                # emptied, and written to other clusters
                        left[other] = b""
                        apart += 1
                    check(found == left, what, "and", name, "got", size, "bytes and more:",
                          {p: len(d or b"") for p, d in found.items()})
    check(twice >= 7 and apart >= 4 and reused >= 4, "only", twice, "states with two names,", apart,
          "apart,", reused, "places used again")
    # Numbers in the record that cannot be there, and a wrong sum. Nothing may change then.
    *_, (old, new, before, after, states, _) = renames(m)
    for image in states:
        volume = Volume(image)
        if volume.tree() in (before, after) or not volume.places:
            continue
        for at in range(16, 44, 4):
            for wrong, right_sum in itertools.product((1, 5000, 0x0FFFFFFF, 0xFFFFFFFF), (1, 0)):
                state = bytearray(image)
                record = state[31 * 512:32 * 512]
                record[at:at + 4] = struct.pack("<I", wrong)
                if record == state[31 * 512:32 * 512]:
                    continue
                total = 0
                for byte in record[:508]:
                    total = ((total >> 1 | total << 31) + byte) & 0xFFFFFFFF
                if right_sum:
                    record[508:] = struct.pack("<I", total)
                state[31 * 512:32 * 512] = record
                # Any number but 0 says that there is a new parent, and 1 can be a number of slots.
                possible = right_sum and (at == 36 or (at, wrong) == (32, 1))
                second.load(state)
                check(second.mount() is None)
                check(second.disk.writes <= 3, "a record with", wrong, "at", at, "led to",
                      second.disk.writes, "writes")
                left = second.image()
                attempt(second.unmount)
                data = volume.data * 512
                changed = [i for i in range(data, len(left), 32)
                           if left[i:i + 32] != image[i:i + 32]]
                check(len(changed) <= (3 if possible else 0), "a record with", wrong, "at", at,
                      "" if right_sum else "and a wrong sum", "changed", changed)
                cases += 1
    return f"{cases} disks, {twice} with two names"


def big_file():
    """A file of 4 GiB - 1 byte, the most that FAT32 has. Only its ends are written."""
    m = Machine()
    clusters = 70000
    b = Builder(clusters, cluster_sectors=128, head=1)
    # The file's chain is there, without its contents.
    last = (1 << 32) // 65536 + 2
    for c in range(3, last + 1):
        b.fat[c] = c + 1 if c < last else 0x0FFFFFFF
    b.slots[None] += short_slot(b"BIG     BIN", 3, 0xFFFFFFFE)
    b.order = iter(range(last + 1, clusters))
    m.load(b.finish(), b.total)
    check(m.mount() is None)
    fd = m.open("/big.bin", "READ", "WRITE")
    check(m.write_at(fd, 0xFFFFFFFE, b"xy") == 1, "past the end of a file")
    try:
        m.write_at(fd, 0xFFFFFFFF, b"z")
        check(False, "past the largest size")
    except Error as e:
        check(str(e) == "TOO_BIG", e)
    check(m.write_at(fd, 0xFFFF0000, b"tail") == 4)
    m.call("vfs_seek", fd, 0xFFFF0000, 0)
    buf = ctypes.create_string_buffer(70000)
    check(m.call("vfs_read", fd, buf, 70000) == 65535 and buf.raw[:4] == b"tail" and
          buf.raw[65534:65535] == b"x")
    m.close(fd)
    free = m.space().free_kib
    m.call("vfs_unlink", "/BIG.BIN")
    check(m.space().free_kib - free == 1 << 22, "not all of it was given back")
    m.unmount()
    return "4294967295 bytes"


# ---------- tools of others ----------

def other_tools():
    """fsck.fat and mtools, where they are installed, read what the driver wrote."""
    missing = [t for t in ("fsck.fat", "mkfs.fat", "mcopy", "mdir") if not shutil.which(t)]
    if missing:
        return "SKIPPED, not installed: " + ", ".join(missing)

    def run(*args, **kwargs):
        done = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **kwargs)
        check(done.returncode == 0, *args, done.stdout.decode(errors="replace"))
        return done.stdout

    env = {**os.environ, "MTOOLS_SKIP_CHECK": "1", "LC_ALL": "C.UTF-8"}
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "disk.img")
        for made_by in ("driver", "mkfs.fat"):
            m = Machine()
            if made_by == "driver":
                m.load(new_mark(), 70000)
                check(format_disk(m)[0] == 1)
            else:
                with open(path, "wb") as f:
                    f.truncate(70000 * 512)
                run("mkfs.fat", "-F", "32", "-s", "1", "-n", "MADE", path)
                with open(os.path.join(folder, "theirs"), "wb") as f:
                    f.write(b"theirs" * 5000)
                run("mcopy", "-i", path, f.name, "::/A file of theirs.txt", env=env)
                with open(path, "rb") as f:
                    m.load(f.read())
            check(m.mount() is None and m.read_only() is None, m.read_only())
            model = Model(m.tree())
            check(made_by == "driver" or model.tree() == {"/A file of theirs.txt":
                                                          b"theirs" * 5000})
            calls = Calls(m, model, random.Random(made_by), 20000)
            for i in range(400):
                calls.step()
            m.unmount()
            with open(path, "wb") as f:
                f.write(m.image())
            check_image(m.image(), model.tree())
            run("fsck.fat", "-n", "-v", path)
            for name, data in model.tree().items():
                if data is not None and "\U0001F600" not in name:
                    check(run("mtype", "-i", path, "::" + name, env=env) == data, name)
    return "fsck.fat and mtools agree"


# ---------- running them ----------

TESTS = [
    ("random calls, small clusters", random_calls, 1, 260, 300, 1, 3000, 12),
    ("random calls, small clusters 2", random_calls, 2, 260, 300, 1, 3000, 12),
    ("random calls, small clusters 3", random_calls, 3, 260, 300, 1, 1500, 12),
    ("random calls, a disk that is full", random_calls, 4, 400, 60, 1, 9000, 8),
    ("random calls, a disk that is full 2", random_calls, 5, 400, 40, 1, 6000, 8),
    ("random calls, large clusters", random_calls, 6, 300, 60, 8, 20000, 12),
    ("random calls, one FAT", random_calls, 7, 260, 200, 2, 6000, 12, 1),
    ("a file in pieces", scattered),
    ("entries at each place", places),
    ("read errors", device_errors, "read", 0),
    ("read errors that stay", device_errors, "read", 1),
    ("write errors", device_errors, "write", 0),
    ("write errors that stay", device_errors, "write", 1),
    ("flush errors", device_errors, "flush", 0),
    ("flush errors that stay", device_errors, "flush", 1),
    ("changes that fail, flush", failed_changes, "flush", 0),
    ("changes that fail, flush and later", failed_changes, "flush", 1),
    ("changes that fail, write", failed_changes, "write", 0),
    ("changes that fail, read", failed_changes, "read", 1),
    ("no memory", memory_errors),
    ("damaged disks", damaged, 1, 400),
    ("damaged disks 2", damaged, 2, 400),
    ("damaged disks 3", damaged, 3, 400),
    ("chains in circles", loops),
    ("broken chains", broken_chains),
    ("impossible first clusters", impossible_first),
    ("numbers that no cluster has", lowest_layer),
    ("a directory without ..", no_parent_entry),
    ("a directory with two entries", directory_twice),
    ("directories that meet", directories_meet),
    ("clusters that are taken again", taken_again),
    *[(f"damaged entries{f' {i}' if i > 1 else ''}", damaged_entries, i, 300) for i in (1, 2, 3)],
    ("disks that are refused", refused_disks),
    ("disks of others", foreign_images),
    ("sessions that only read", only_read),
    ("the first change of a session", first_change),
    ("attributes and times", attributes),
    ("names", names),
    ("open files", open_files),
    ("open directories", open_directories),
    ("a full disk", full_disk),
    ("formatting 33 MiB", formatting, 66600),
    ("formatting 128 MiB", formatting, 128 * 2048),
    ("formatting 512 MiB", formatting, 512 * 2048),
    ("never formatted", never_formatted),
    ("a power cut in the first change", count_unknown),
    ("a power cut in a long name", names_over_sectors),
    ("a power cut in a safe save", safe_saves),
    ("a power cut while files change", changed_files),
    ("a power cut after random calls", random_cuts, 1, 150),
    ("a power cut after random calls 2", random_cuts, 2, 150),
    ("a rename that was cut off", cut_renames),
    ("a file of 4 GiB", big_file),
    ("tools of others", other_tools),
]


def run_test(index):
    name, function, *args = TESTS[index]
    signal.signal(signal.SIGALRM, signal.SIG_DFL)
    faulthandler.register(signal.SIGALRM, chain=True)   # says where a test hangs
    signal.alarm(TIME_LIMIT)
    started = time.monotonic()
    try:
        text, ok = function(*args), True
    except BaseException as e:
        text, ok = "".join(traceback.format_exception(e, limit=-3)).rstrip(), False
    signal.alarm(0)
    return index, ok, text, time.monotonic() - started


def main():
    global LIBRARY
    LIBRARY = os.path.abspath(sys.argv[1])
    stop = "-x" in sys.argv
    words = [a for a in sys.argv[2:] if a != "-x"]
    chosen = [i for i, t in enumerate(TESTS) if not words or any(w in t[0] for w in words)]
    jobs = int(os.environ.get("JOBS") or min(3, os.cpu_count() or 1))
    results = {}
    # A process each: a crash in the driver ends one test and not all.
    waiting, running = list(chosen), {}
    context = multiprocessing.get_context("fork")
    while waiting or running:
        while waiting and len(running) < jobs:
            i = waiting.pop(0)
            receiver, sender = context.Pipe(False)
            process = context.Process(target=lambda i=i, s=sender: s.send(run_test(i)))
            process.start()
            sender.close()
            running[i] = process, receiver
        for i, (process, receiver) in list(running.items()):
            if not receiver.poll(0.02):
                continue
            try:
                results[i] = receiver.recv()[1:]
            except EOFError:
                process.join()
                results[i] = False, f"it ended with {process.exitcode}", 0
            process.join()
            del running[i]
            if stop and not results[i][0]:
                for process, _ in running.values():
                    process.kill()
                    process.join()
                chosen, waiting, running = sorted(results), [], {}
                break
    for i in chosen:
        ok, text, seconds = results[i]
        print(f"{'ok  ' if ok else 'FAIL'} fat32: {TESTS[i][0]}: {text} ({seconds:.1f} s)")
    failed = sum(not results[i][0] for i in chosen)
    most = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss // 1024
    print(f"fat32: {len(chosen) - failed} of {len(chosen)} tests passed, "
          f"none took more than {most} MiB of memory")
    sys.exit(1 if failed or not chosen else 0)


if __name__ == "__main__":
    main()
