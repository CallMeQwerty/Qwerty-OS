"""Tests the programs of /bin, except hello: python3 bin_test.py PROGRAMS

They run in the tracer of program_test.py, so Linux never sees one of their system calls. Here the
answers do not come from a list: Kernel has files, a console and memory of its own. What a program
makes of a file must be what the one of this computer with the same name makes of it.
"""
import os
import random
import signal
import struct
import subprocess
import sys
import tempfile

from program_test import ABI, LIMIT, Program, check, segments

PAGE = 4096
MEMORY = 4 << 20                                # what a program can get from SYS_MAP
READ, WRITE, CREATE, EXCLUSIVE, TRUNCATE, APPEND = (
    ABI[f"OPEN_{name}"] for name in "READ WRITE CREATE EXCLUSIVE TRUNCATE APPEND".split())
NOT_FOUND, IS_DIR, NO_MEMORY, NO_SPACE, IO = (
    ABI[f"ERR_{name}"] for name in "NOT_FOUND IS_DIR NO_MEMORY NO_SPACE IO".split())


def with_memory(path, folder):
    """A copy of the program with MEMORY more behind its variables, for SYS_MAP: only the size of its
    last segment differs. Returns its path and the address of that memory."""
    with open(path, "rb") as f:
        elf = bytearray(f.read())
    i, last = max(((i, s) for i, s in enumerate(segments(elf)) if s.kind == 1),
                  key=lambda found: found[1].address)
    check(last.flags == 6, "the last segment is not for variables")
    end = (last.address + last.size + PAGE - 1) // PAGE * PAGE
    start = struct.unpack_from("<I", elf, 28)[0]
    struct.pack_into("<I", elf, start + 32 * i + 20, end + MEMORY - last.address)
    copy = f"{folder}/{os.path.basename(path)}"
    with open(copy, "wb") as f:
        f.write(elf)
    os.chmod(copy, 0o700)
    return copy, end


class Kernel:
    """files: what is in them, by name; None is a directory. typed: the lines from the keyboard.
    memory and disk: how many bytes there are. fail: {call: (how many work, the error then)}."""
    def __init__(self, files=None, typed=(), memory=MEMORY, disk=1 << 30, fail=None):
        self.files = {name: data if data is None else bytearray(data)
                      for name, data in (files or {}).items()}
        self.typed, self.memory, self.disk, self.fail = list(typed), memory, disk, fail or {}
        self.handles = {0: None, 1: None, 2: None}  # a file: [name, position, flags]
        self.areas, self.most = {}, 0               # of SYS_MAP: the size by address
        self.output, self.errors = b"", b""

    def run(self, program, *arguments):
        """Returns the status. What it wrote is in output and errors."""
        path, self.start = program
        self.program = Program(path, [f"/bin/{os.path.basename(path)}", *arguments], [])
        count = {}
        try:
            while True:
                name, r = self.program.next_call()
                if name == "EXIT":
                    return struct.unpack("<i", struct.pack("<I", r.rbx & 0xFFFFFFFF))[0]
                count[name] = count.get(name, 0) + 1
                works, result = self.fail.get(name, (count[name], 0))
                if count[name] <= works:
                    call = getattr(self, "sys_" + name.lower(), None)
                    check(call, "no answer to", name)
                    result = call(r.rbx, r.rcx, r.rdx)
                self.program.answer(r, result)
        finally:
            self.program.end()

    def sys_getcwd(self, *_):
        return ABI["ERR_NO_ROOM"]

    def sys_fstat(self, handle, stat, _):
        file = self.handles[handle]
        kind = "TYPE_FILE" if file else "TYPE_CONSOLE"
        size = len(self.files[file[0]]) if file else 0
        self.program.write(stat, struct.pack("<II8x", ABI[kind], size))
        return 0

    def sys_open(self, path, flags, _):
        name = self.program.string(path)
        if name not in self.files:
            if not flags & CREATE:
                return NOT_FOUND
            self.files[name] = bytearray()
        if self.files[name] is None:
            return IS_DIR
        check(not flags & (EXCLUSIVE | APPEND), "no answer to the flags", flags)
        if flags & TRUNCATE:
            del self.files[name][:]
        handle = max(self.handles) + 1
        self.handles[handle] = [name, 0, flags]
        return handle

    def sys_close(self, handle, *_):
        del self.handles[handle]
        return 0

    def sys_read(self, handle, to, size):
        """A line of the console, or a part of a file, which can be less than was asked for."""
        file = self.handles[handle]
        if file:
            check(file[2] & READ, "it reads from a file for writing")
            size = random.choice((size, random.randint(1, size)))
            data = self.files[file[0]][file[1]:file[1] + size]
            file[1] += len(data)
        else:
            check(handle == 0, "it reads from handle", handle)
            data = self.typed.pop(0) if self.typed else b""
            check(len(data) <= size, "no room for the line")
        self.program.write(to, data)
        return len(data)

    def sys_write(self, handle, start, size):
        """To a file it can also be less than was asked for."""
        data = self.program.read(start, size)
        file = self.handles[handle]
        if not file:
            check(handle in (1, 2), "it writes to handle", handle)
            if handle == 1:
                self.output += data
            else:
                self.errors += data
            return size
        check(file[2] & WRITE, "it writes to a file for reading")
        data = data[:min(self.disk, random.choice((size, random.randint(1, size))))]
        if not data:
            return NO_SPACE
        self.disk -= len(data)
        self.files[file[0]][file[1]:file[1] + len(data)] = data
        file[1] += len(data)
        return len(data)

    def sys_map(self, size, address, _):
        check(size and size % PAGE == 0, "SYS_MAP of", size)
        at = self.start
        for area in sorted(self.areas):
            if at + size <= area:
                break
            at = area + self.areas[area]
        used = sum(self.areas.values()) + size
        if used > self.memory or at + size > self.start + MEMORY:
            return NO_MEMORY
        self.areas[at], self.most = size, max(self.most, used)
        self.program.write(at, bytes(size))
        self.program.write(address, struct.pack("<I", at))
        return 0

    def sys_unmap(self, address, size, _):
        check(self.areas.pop(address, None) == size, "SYS_UNMAP of", hex(address), size)
        self.program.write(address, b"\xCC" * size)     # nobody may look at it any more
        return 0


def of_this_computer(name, files, *arguments):
    """What its own program with that name writes. The lines and bytes count, not the language."""
    with tempfile.TemporaryDirectory() as folder:
        for file, data in files.items():
            with open(f"{folder}/{file}", "wb") as f:
                f.write(data)
        return subprocess.run([name, *arguments], cwd=folder, capture_output=True, check=True,
                              env={"PATH": os.environ["PATH"], "LC_ALL": "C"}).stdout


# ---------- tests ----------

TEXTS = {
    "empty": b"",
    "line": b"one line\n",
    "no end": b"b\na\nthe last line has no end",
    "spaces": b"  two \t words\n\n\v\f\r\n   \n x",
    "same start": b"ab\na\n\nabc\nab\nab c\nAB\n",
    "long": b"x" * 5000 + b" y\n" + b"x" * 5000 + b"\n" + b"w" * 4095 + b"\n",
}


def random_text(size, letters):
    return bytes(random.choices(letters, k=size))


def wc_test(wc):
    def numbers(text):
        """The names have spaces, so only the first three are split off."""
        return [line.split(None, 3) for line in text.splitlines()]

    files = {**TEXTS, "random": random_text(30000, b"ab \t\n\v\f\r"),
             "all": random_text(30000, bytes(range(33, 127)) + b" \n")}
    for names in [[name] for name in files] + [["line", "empty", "long"], list(files)]:
        kernel = Kernel(files)
        check(kernel.run(wc, *names) == 0 and not kernel.errors, names, kernel.errors)
        want = of_this_computer("wc", files, *names)
        check(numbers(kernel.output) == numbers(want), kernel.output, "instead of", want)

    kernel = Kernel({"a": b"1 2\n"})
    check(kernel.run(wc, "a") == 0, "status")
    check(kernel.output == b"      1       2       4 a\n", "the columns:", kernel.output)
    kernel = Kernel(typed=[b"one two\n", b"three\n"])
    check(kernel.run(wc) == 0, "status")
    check(kernel.output == b"      2       3      14\n", "typed:", kernel.output)

    # The others still count.
    kernel = Kernel({"a": b"1 2\n", "dir": None})
    check(kernel.run(wc, "none", "a", "dir") == 1, "status")
    check(kernel.errors == b"wc: none: no such file or directory\nwc: dir: is a directory\n",
          kernel.errors)
    check(numbers(kernel.output) == [[b"1", b"2", b"4", b"a"], [b"1", b"2", b"4", b"total"]],
          kernel.output)

    # A disk that fails: no numbers for a part of a file.
    kernel = Kernel({"a": b"x\n" * 9000}, fail={"READ": (1, IO)})
    check(kernel.run(wc, "a") == 1 and not kernel.output, "status, or", kernel.output)
    check(kernel.errors.startswith(b"wc: a: "), kernel.errors)
    kernel = Kernel(fail={"READ": (0, IO)})
    check(kernel.run(wc) == 1 and kernel.errors.startswith(b"wc: input: "), kernel.errors)


def sort_test(sort):
    # The lines of one start with those of another, and have bytes above 127 and zeros.
    files = {**TEXTS, "random": random_text(30000, b"\0\x01ab\x7F\x80\xFF\n\n"),
             "lines": b"".join(b"%d\n" % random.randrange(10**6) for _ in range(20000))}
    for names in [[name] for name in files] + [["no end", "line"], list(files)]:
        kernel = Kernel(files)
        check(kernel.run(sort, *names) == 0 and not kernel.errors, names, kernel.errors)
        check(kernel.output == of_this_computer("sort", files, *names), names, "in another order")

        kernel = Kernel({**files, "result": b"what was there before" * 9999})
        check(kernel.run(sort, "-o", "result", *names) == 0 and not kernel.output, names, "status")
        check(kernel.files.pop("result") == of_this_computer("sort", files, *names), names, "-o")
        check(kernel.files == files, names, "changed")
    check(kernel.most > 1 << 19, "a test with little memory:", kernel.most)

    kernel = Kernel(files)
    check(kernel.run(sort, "-o", "lines", "line", "lines") == 0, "status")
    check(kernel.files["lines"] == of_this_computer("sort", files, "line", "lines"), "into itself")
    kernel = Kernel(typed=[b"b\n", b"c\n", b"a\n"])
    check(kernel.run(sort) == 0 and kernel.output == b"a\nb\nc\n", "typed:", kernel.output)

    # A mistake or an error: a message, status 1, and what was in the result stays.
    for arguments, message, more in (
            (["-o"], b"Usage: sort [-o result] [file...]\n", {}),
            (["-o", "result", "none"], b"sort: none: no such file or directory\n", {}),
            (["-o", "result", "dir"], b"sort: dir: is a directory\n", {}),
            (["-o", "result", "lines"], b"sort: lines: ", {"fail": {"READ": (2, IO)}}),
            (["-o", "result"], b"sort: input: ", {"fail": {"READ": (0, IO)}}),
            (["-o", "result", "lines"], b"sort: lines: ", {"memory": 200000}),
            (["-o", "result", "short"], b"sort: list of lines: ", {"memory": 200000}),
            (["-o", "dir", "line"], b"sort: dir: is a directory\n", {})):
        kernel = Kernel({**files, "result": b"old", "dir": None, "short": b"\n" * 60000}, **more)
        check(kernel.run(sort, *arguments) == 1 and not kernel.output, arguments, "status")
        check(kernel.errors.startswith(message) and kernel.errors.count(b"\n") == 1,
              arguments, kernel.errors)
        check(kernel.files["result"] == b"old", arguments, "changed the result")

    # A full disk, which shows in the middle or only when the file is closed.
    for name, disk in (("lines", 50000), ("line", 3)):
        kernel = Kernel(files, disk=disk)
        check(kernel.run(sort, "-o", "result", name) == 1, "the disk is full, but the status is 0")
        check(kernel.errors.startswith(b"sort: result: "), kernel.errors)


def main():
    signal.alarm(LIMIT)                         # ends this test, and the program with it
    random.seed(1)
    with tempfile.TemporaryDirectory() as folder:
        for name, test in (("wc", wc_test), ("sort", sort_test)):
            try:
                test(with_memory(f"{sys.argv[1]}/{name}", folder))
            except (AssertionError, OSError, subprocess.CalledProcessError) as e:
                print(f"FAIL {name}: {str(e)[:500]}")
                sys.exit(1)
            print(f"ok   {name}")
    print("All tests of the programs passed.")


if __name__ == "__main__":
    main()
