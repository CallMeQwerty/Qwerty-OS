"""Tests what `make sdk` and `make programs` build: python3 program_test.py SDK HELLO CALLS

The programs run on this computer, but Linux never sees one of their system calls: to it, the
numbers mean something else, for example chmod instead of unlink. So this test starts them with
ptrace and plays the kernel:

- PTRACE_SYSEMU stops the program at each int 0x80 and does not carry it out.
- If a call got through in spite of that, a filter (seccomp) would end the program before the call.
- The program ends with this test, at the latest after LIMIT seconds.

If one of these is not to be had, the test fails. It never runs a program without them.
"""
import ctypes
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time

LIMIT = 60
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def source(path):
    with open(f"{ROOT}/{path}", encoding="utf-8") as f:
        return f.read()


def numbers(text, prefix="SYS_"):
    """The values that text defines with SYS_NAME = value or #define SYS_NAME value."""
    found = re.findall(rf"\b{prefix}(\w+)(?: = |[ ]+)(0x\w+?|-?\d+)u?\b", text)
    return {name: int(value, 0) for name, value in found}


HEADER = source("include/qwerty/abi.h")
ABI = numbers(HEADER)
# Where a program must end: a page that stays free, and the stack, come after it.
TOP = ABI["PROGRAM_END"] - ABI["STACK_SIZE"] - 4096
CALLS = {value: name for name, value in
         numbers(re.search(r"enum sys_call \{(.*?)\};", HEADER, re.S)[1]).items()}


def check(ok, *what):
    if not ok:
        raise AssertionError(" ".join(str(w) for w in what) or "wrong")


# ---------- a program and its kernel ----------

libc = ctypes.CDLL(None, use_errno=True)
libc.ptrace.restype = ctypes.c_long
libc.ptrace.argtypes = [ctypes.c_long, ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p]

PTRACE_TRACEME, PTRACE_CONT, PTRACE_GETREGS, PTRACE_SETREGS = 0, 7, 12, 13
PTRACE_SYSEMU, PTRACE_SETOPTIONS, PTRACE_O_EXITKILL = 31, 0x4200, 1 << 20
PR_SET_PDEATHSIG, PR_SET_SECCOMP, PR_SET_NO_NEW_PRIVS = 1, 22, 38


class Registers(ctypes.Structure):
    _fields_ = [(name, ctypes.c_uint64) for name in (
        "r15 r14 r13 r12 rbp rbx r11 r10 r9 r8 rax rcx rdx rsi rdi orig_rax rip cs eflags rsp ss "
        "fs_base gs_base ds es fs gs").split()]


class Filter(ctypes.Structure):
    _fields_ = [("count", ctypes.c_ushort), ("code", ctypes.c_char_p)]


def must(result):
    if result == -1:
        raise OSError(ctypes.get_errno(), os.strerror(ctypes.get_errno()))
    return result


def no_calls():
    """From now on, a 32-bit system call ends this process before Linux carries it out. The 64-bit
    ones, which this script still needs to start the program, are allowed."""
    rules = [(0x20, 0, 0, 4),                   # load the architecture of the call
             (0x15, 0, 1, 0xC000003E),          # is it x86-64?
             (0x06, 0, 0, 0x7FFF0000),          # then allow it
             (0x06, 0, 0, 0x80000000)]          # else end the whole process
    code = b"".join(struct.pack("<HBBI", *rule) for rule in rules)
    must(libc.prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
    must(libc.prctl(PR_SET_SECCOMP, 2, ctypes.byref(Filter(len(rules), code)), 0, 0))


class Program:
    """A program before its first instruction, with the stack that Qwerty OS gives it."""
    def __init__(self, path, args, env):
        check(os.geteuid() != 0, "do not run this test as root")
        parent = os.getpid()
        self.pid = os.fork()
        if self.pid == 0:
            try:
                must(libc.prctl(PR_SET_PDEATHSIG, signal.SIGKILL, 0, 0, 0))
                check(os.getppid() == parent, "the test has ended already")
                must(libc.ptrace(PTRACE_TRACEME, 0, None, None))
                no_calls()
                os.execve(path, [path], {})
            except BaseException as e:
                print("the program does not start:", e, file=sys.stderr, flush=True)
            finally:
                os._exit(99)
        try:
            self.wait()
            must(libc.ptrace(PTRACE_SETOPTIONS, self.pid, None, PTRACE_O_EXITKILL))
            self.memory = open(f"/proc/{self.pid}/mem", "r+b", buffering=0)
            self.enter(args, env)
        except BaseException:
            self.end()
            raise

    def wait(self):
        _, status = os.waitpid(self.pid, 0)
        if not os.WIFSTOPPED(status):
            self.pid = None
            check(False, "the program ended with", status)
        got = os.WSTOPSIG(status)
        check(got == signal.SIGTRAP, "the program got", signal.Signals(got).name)

    def end(self):
        if self.pid:
            os.kill(self.pid, signal.SIGKILL)
            os.waitpid(self.pid, 0)
            self.pid = None

    def registers(self):
        r = Registers()
        must(libc.ptrace(PTRACE_GETREGS, self.pid, None, ctypes.byref(r)))
        return r

    def set_registers(self, r):
        must(libc.ptrace(PTRACE_SETREGS, self.pid, None, ctypes.byref(r)))

    def read(self, at, size):
        self.memory.seek(at)
        data = self.memory.read(size)
        check(len(data) == size, "cannot read at", hex(at))
        return data

    def write(self, at, data):
        self.memory.seek(at)
        check(self.memory.write(data) == len(data), "cannot write at", hex(at))

    def string(self, at):
        data = b""
        while not data.endswith(b"\0"):
            data += self.read(at + len(data), 1)
        return data[:-1].decode()

    def strings(self, at):
        found = []
        while pointer := struct.unpack("<I", self.read(at + 4 * len(found), 4))[0]:
            found.append(self.string(pointer))
        return found

    def enter(self, args, env):
        """argc, argv, env and the strings go where Linux has its own. What must not matter to a
        program is as bad as it can be: a stack that is not aligned, and wrong registers."""
        r = self.registers()
        top = r.rsp & ~0xFFF
        pointers, strings = [], b""
        for s in args + env:
            pointers.append(top - 2048 + len(strings))
            strings += s.encode() + b"\0"
        words = [len(args), *pointers[:len(args)], 0, *pointers[len(args):], 0]
        r.rsp = top - 4096 + 4
        self.write(top - 2048, strings)
        self.write(r.rsp, struct.pack(f"<{len(words)}I", *words))
        for name in ("rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp"):
            setattr(r, name, 0xDEADBEEF)
        r.eflags |= 0x400                       # the direction flag
        self.set_registers(r)

    def next_call(self):
        """Goes on to the next system call: its name and the registers."""
        must(libc.ptrace(PTRACE_SYSEMU, self.pid, None, None))
        self.wait()
        r = self.registers()
        return CALLS.get(r.orig_rax & 0xFFFFFFFF, "?"), r

    def answer(self, r, result):
        r.rax = result & 0xFFFFFFFF
        self.set_registers(r)


class Out:
    """An argument that points to where the kernel puts data. before: what must be there."""
    def __init__(self, data, before=b""):
        self.data, self.before = data, before


def run(path, args, env, steps, system=ABI["ERR_NO_ROOM"]):
    """Runs a program that must make these calls: (name, result, arguments...). SYS_WRITE to the
    console can come at any time. Before them it asks which system this is, and gets that answer.
    Returns what it wrote and its status."""
    program, output, steps = Program(path, args, env), "", list(steps)
    try:
        name, r = program.next_call()
        check((name, r.rbx, r.rcx) == ("GETCWD", 0, 0), name, r.rbx, r.rcx, "at the start")
        program.answer(r, system)
        while True:
            name, r = program.next_call()
            got = [r.rbx, r.rcx, r.rdx, r.rsi, r.rdi]
            if name == "WRITE" and got[0] == ABI["HANDLE_OUT"]:
                output += program.read(got[1], got[2]).decode()
                program.answer(r, got[2])
                continue
            if name == "EXIT":
                check(not steps, "it ended before", steps[:1], output)
                return output, struct.unpack("<i", struct.pack("<I", got[0]))[0]
            check(steps, "one call too many:", name, output)
            expected, result, *arguments = steps.pop(0)
            check(name == expected, name, "instead of", expected, output)
            for value, want in zip(got, arguments):
                if isinstance(want, int):
                    check(value == want & 0xFFFFFFFF, name, "with", value, "instead of", want)
                elif isinstance(want, str):
                    check(program.string(value) == want, name, "with", program.string(value))
                elif isinstance(want, list):
                    check(program.strings(value) == want, name, "with", program.strings(value))
                else:
                    check(program.read(value, len(want.before)) == want.before, name, "before")
                    program.write(value, want.data)
            program.answer(r, result)
    finally:
        program.end()


# printf asks before its first text whether it goes to the console.
IS_CONSOLE = ("FSTAT", 0, ABI["HANDLE_OUT"], Out(struct.pack("<II8x", ABI["TYPE_CONSOLE"], 0)))


# ---------- tests ----------

def filter_test(hello):
    """The net below the tracer: a call that gets through ends the program. To be safe if it did
    not, the call is number 1, which is exit for Linux as well."""
    program = Program(hello, ["hello"], [])
    try:
        with open(hello, "rb") as f:
            at = segments(f.read())[0]
        code = program.read(at.address, at.size)
        r = program.registers()
        r.rip, r.rax, r.rbx = at.address + code.index(b"\xCD\x80"), 1, 0
        program.set_registers(r)
        must(libc.ptrace(PTRACE_CONT, program.pid, None, None))
        _, status = os.waitpid(program.pid, 0)
        program.pid = None
        check(os.WIFSIGNALED(status) and os.WTERMSIG(status) == signal.SIGSYS, "status", status)
    finally:
        program.end()


def hello_test(hello):
    text = "Hello from a program!\n"
    check(run(hello, ["hello", "a", "b c"], [], [IS_CONSOLE]) ==
          (text + "Argument 1: a\nArgument 2: b c\n", 0), "with arguments")
    check(run(hello, [], [], [IS_CONSOLE]) == (text, 0), "without arguments")
    # A kernel without these calls, and Linux, where the first one is getpid.
    no_call = ABI["ERR_BAD_CALL"]
    check(run(hello, [], [], [("FSTAT", no_call)], no_call) == (text, 0), "no calls")
    for pid in (1, 4194304):
        check(run(hello, ["hello"], [], [], pid) == ("", 126), "it goes on with Linux")


def calls_test(calls):
    """Every call, with its arguments in the right registers, and the start and end of a program."""
    def entry(kind, size, name):
        return struct.pack("<II8x256s", kind, size, name)

    symbols = subprocess.run(["nm", f"{calls}.debug"], capture_output=True, text=True,
                             check=True).stdout
    area = int(re.search(r"^(\w+) b area", symbols, re.M)[1], 16)
    steps = [
        ("SLEEP", 0, 4000000000),
        ("TIME", 0, Out(struct.pack("<Q", 0x123456789ABC), bytes(8))),
        ("DATE", 0, Out(struct.pack("<6i", 2026, 12, 29, 13, 14, 15))),
        ("SPAWN", 40, "/bin/x", ["a", "b"], ["C=d"], Out(b"", struct.pack("<3i", 0, -1, 7))),
        ("WAIT", 3, 40, Out(b"", struct.pack("<i", -7)), 0),
        ("WAIT", 1, 40, Out(struct.pack("<i", 14)), 0xFFFFFFFF),
        ("WAIT", 0, 41, Out(struct.pack("<i", 5)), 1500),
        ("OPEN", 42, "/file", 7),
        ("READ", 5, 42, Out(b"bytes", b"x" * 10), 10),
        ("SEEK", 0, 42, Out(struct.pack("<q", 6000000000), struct.pack("<q", -5000000000)), 2),
        ("TRUNCATE", 0, 42, 3000000000),
        ("STAT", 0, "/there", Out(struct.pack("<II8x", 0, 4000000001))),
        ("FSTAT", 0, 1, Out(struct.pack("<II8x", 2, 0))),
        ("READDIR", 2, 43, Out(entry(1, 0, b"first") + entry(0, 77, b"second")), 3),
        ("CLOSE", 0, 42),
        ("MKDIR", 0, "/made"),
        ("UNLINK", -1, "/gone"),
        ("RMDIR", -5, "/full"),
        ("RENAME", 0, "/old", "/new"),
        ("SAME", 1, "/a.txt", "/A.TXT"),
        ("CHDIR", 0, ".."),
        ("GETCWD", 5, Out(b"/disk\0"), 16),
        ("MAP", 0, 8192, Out(struct.pack("<I", 0xB0000000))),
        ("UNMAP", 0, 0xB0000000, 4096),
        ("MAP", 0, 65536, Out(struct.pack("<I", area))),
        ("MAP", -18, 102400),
        IS_CONSOLE,
        ("OPEN", 50, "/data", 3),
        ("READ", 8, 50, Out(b"one\ntwo\n"), 4096),
        ("SEEK", 0, 50, Out(struct.pack("<q", 8), bytes(8)), 1),
        ("SEEK", 0, 50, Out(struct.pack("<q", 7), struct.pack("<q", -1)), 2),
        ("WRITE", 4, 50, Out(b"", b"4294967295"), 10),
        ("WRITE", 6, 50, Out(b"", b"967295"), 6),
        ("CLOSE", 0, 50),
    ]
    check({step[0] for step in steps} | {"EXIT"} == set(CALLS.values()), "calls missing")
    result = run(calls, ["/bin/calls", "one", "", "with a space"], ["HOME=/disk", "EMPTY="], steps)
    check(result == ("to the console,    07%\ndone\nfirst\nlast", -3), result)


def fault_test(calls):
    """A division by 0 is an exception of the CPU, also in the library's function for 64 bits."""
    try:
        result = run(calls, ["/bin/calls", "divide"], [], [])
    except AssertionError as e:
        check("SIGFPE" in str(e), e)
    else:
        check(False, "it goes on:", result)


def assert_test(calls):
    """What an assert says, and that the program ends there. Each part is a call."""
    with open(f"{ROOT}/tests/host/program/main.c", encoding="utf-8") as f:
        line = f.read().split("assert(++looked")[0].count("\n") + 1
    parts = ("main.c", ":", str(line), ": ", "check_this", ": not true: ",
             "++looked && n != 100 % 7", "\n")
    steps = [("WRITE", len(part), ABI["HANDLE_ERROR"], Out(b"", part.encode()), len(part))
             for part in parts]
    result = run(calls, ["/bin/calls", "assert"], [], steps)
    check(result == ("it goes on\n", 134), result)


class Segment:
    def __init__(self, fields):
        self.kind, self.offset, self.address, _, self.in_file, self.size, self.flags, _ = fields


def segments(elf):
    start, _, _, _, size, count = struct.unpack_from("<IIIHHH", elf, 28)
    check(size == 32 and start + 32 * count <= 4096, "the program headers are too far away")
    return [Segment(struct.unpack_from("<8I", elf, start + 32 * i)) for i in range(count)]


def elf_test(path):
    """What the kernel's loader relies on."""
    with open(path, "rb") as f:
        elf = f.read()
    check(elf[:7] == b"\x7fELF\1\1\1", "not a 32-bit ELF file")
    kind, machine, _, entry = struct.unpack_from("<HHII", elf, 16)
    check(kind == 2 and machine == 3, "type", kind, "for machine", machine)
    found = segments(elf)
    check({s.kind for s in found} <= {1, 0x6474E551}, "segments", [s.kind for s in found])
    loaded = [s for s in found if s.kind == 1]
    end = ABI["PROGRAM_START"]
    for s in loaded:
        check(s.address >= end and s.address % 4096 == 0, "a segment at", hex(s.address))
        check(s.offset % 4096 == 0 and s.in_file <= s.size, "a segment from", hex(s.offset))
        check(s.flags in (4, 5, 6), "a segment with flags", s.flags)
        end = s.address + s.size
    check(end <= ABI["PROGRAM_END"] - ABI["STACK_SIZE"] - 4096, "it reaches", hex(end))
    check([s.address for s in loaded if s.flags & 1] == [ABI["PROGRAM_START"]], "the code")
    check(loaded[0].address <= entry < loaded[0].address + loaded[0].size, "entry", hex(entry))
    parts = subprocess.run(["readelf", "-SW", path], capture_output=True, text=True, check=True)
    for name, address in re.findall(r"\] (\.\w+) +\w+ +(\w+) ", parts.stdout):
        at = int(address, 16)
        inside = [s for s in loaded if s.address <= at < s.address + s.size]
        want = {".text": 5, ".rodata": 4, ".data": 6, ".bss": 6}.get(name)
        if want:                                # 4: read, 2: write, 1: execute
            check([s.flags for s in inside] == [want], name, "has", [s.flags for s in inside])


def strip_test(path):
    """The program without and with the debug data is the same to the kernel."""
    files = []
    for name in (path, f"{path}.debug"):
        with open(name, "rb") as f:
            elf = f.read()
        files.append([(vars(s), elf[s.offset:s.offset + s.in_file]) for s in segments(elf)])
    check(files[0] == files[1], "the segments are not the same")

    def output(*command):
        return subprocess.run(command, capture_output=True, text=True, check=True).stdout

    parts = output("readelf", "-SW", path)
    check(".debug" not in parts and ".symtab" not in parts, "it is not stripped")
    main = re.search(r"^(\w+) T main$", output("nm", f"{path}.debug"), re.M)[1]
    line = output("addr2line", "-e", f"{path}.debug", main)
    check(re.search(r"main\.c:\d", line), "nothing for a debugger:", line)


def instructions_test(path):
    """No FPU, MMX or SSE: the kernel would end the program."""
    text = subprocess.run(["objdump", "-d", "--no-show-raw-insn", path], capture_output=True,
                          text=True, check=True).stdout
    code = re.findall(r"^ +\w+:\t(.*)$", text, re.M)
    check(len(code) > 50, "no code found")
    bad = [c for c in code if re.search(r"%st|%[xyz]?mm|^f|^emms|mxcsr|^[lsm]fence|^prefetch"
                                        r"|^movnt|^x?rstor|^xsave", c)]
    check(not bad, "instructions:", bad[:5])


def names_test(sdk):
    """The library has what its headers promise, and nothing that a program may define itself."""
    declared = set()
    for folder, _, files in os.walk(f"{sdk}/include"):
        for name in files:
            with open(f"{folder}/{name}", encoding="utf-8") as f:
                # Without comments, macros, also those of several lines, and SYS_LAYOUT.
                text = re.sub(r"/\*.*?\*/|^#([^\n]*\\\n)*[^\n]*$|^SYS_LAYOUT.*?$", "", f.read(),
                              flags=re.S | re.M)
            declared |= set(re.findall(r"(\w+)\((?!\*)", text))
    listed = subprocess.run(["nm", "-g", "--defined-only", f"{sdk}/lib/libc.a"],
                            capture_output=True, text=True, check=True).stdout
    defined = set(re.findall(r"^\w+ [A-Z] (\w+)$", listed, re.M))
    check(declared <= defined, "missing:", sorted(declared - defined))
    more = {name for name in defined - declared if not name.startswith("__")} - {"errno"}
    check(not more, "names that belong to the programs:", sorted(more))


# What a name can be made of in a header without belonging to the program. The last one is a word of
# the preprocessor, which cannot be a macro.
KEYWORDS = set("""auto break case char const continue default do double else enum extern float for
    goto if inline int long register restrict return short signed sizeof static struct switch
    typedef union unsigned void volatile while defined""".split())


def headers_test(sdk):
    """A program can have a macro of its own with every name that a header does not promise. So each
    header is compiled after a macro for every other word that is in any of them."""
    def gcc(text, *flags):
        return subprocess.run(["gcc", "-m32", "-std=c11", "-nostdinc", "-isystem", folder,
                               "-isystem", own, "-x", "c", *flags, "-"], input=text,
                              capture_output=True, text=True)

    def plain(text):
        return set(re.findall(r"\b[a-zA-Z]\w*", text))

    folder = f"{sdk}/include"
    names = sorted(os.path.relpath(f"{where}/{name}", folder)
                   for where, _, files in os.walk(folder) for name in files)
    words = set()
    for name in names:
        with open(f"{folder}/{name}", encoding="utf-8") as f:
            words |= plain(f.read())
    own = subprocess.run(["gcc", "-print-file-name=include"], capture_output=True, text=True,
                         check=True).stdout.strip()

    for name in names:
        include = f"#include <{name}>\n"
        text = gcc(include, "-E", "-P").stdout
        while text != (text := re.sub(r"\([^()]*\)", " ", text)):
            pass                                # without the parameters
        macros = re.findall(r"#define (\w+)", gcc(include, "-E", "-dM").stdout)
        promised = plain(text) | set(macros)
        if not name.startswith("qwerty/"):
            more = promised & {"offsetof", "ptrdiff_t", "max_align_t"}
            check(not more, name, "brings along", more)
        others = words - promised - KEYWORDS
        check(len(others) > 100, name, "is tested with too few words:", len(others))
        built = gcc("".join(f"#define {word} 5 +\n" for word in sorted(others)) + include,
                    "-fsyntax-only")
        check(built.returncode == 0, name, "uses a name of the program:", built.stderr[:500])


def kernel_test():
    """The programs have the numbers and the texts of the kernel."""
    def texts(path, prefix):
        found = re.findall(rf"case {prefix}(\w+):\s+return (\".*?\");", source(path))
        return dict(found)

    def compare(path, prefix, at_least, name_here):
        """The errors of the kernel's path.h and path.c are those of the programs."""
        errors = {name: value for name, value in numbers(source(f"{path}.h"), prefix).items()
                  if name.startswith("ERR_")}
        words, ours = texts(f"{path}.c", prefix), texts("sdk/lib/error.c", "SYS_")
        check(len(errors) >= at_least and set(errors) == set(words), "cannot read", path)
        for name, value in errors.items():
            same = name_here(name)
            check(ABI.get(same) == value, name, "is", ABI.get(same))
            check(ours.get(same) == words[name], name, "is", ours.get(same))

    compare("src/fs/vfs", "VFS_", 22, lambda name: name.replace("BAD_FD", "BAD_HANDLE"))
    compare("src/kernel/elf", "ELF_", 6, lambda name: name if name == "ERR_NOT_PROGRAM"
            else name.replace("ERR_", "ERR_PROGRAM_"))
    codes = {name for name in ABI if name.startswith("ERR_")}
    wrong = codes ^ set(texts("sdk/lib/error.c", "SYS_"))
    check(not wrong, "a code without a text, or the other way round:", wrong)
    header = source("src/fs/vfs.h")
    kernel = numbers(header, "VFS_")
    for name in ("READ", "WRITE", "CREATE", "EXCLUSIVE", "TRUNCATE", "APPEND"):
        check(ABI[f"OPEN_{name}"] == kernel[name], "the flag", name)
    for enum, prefix in (("type", "TYPE_"), ("whence", "")):
        names = re.search(rf"enum vfs_{enum} \{{(.*?)\}}", header)[1].replace("VFS_", prefix)
        for value, name in enumerate(names.split(",")):
            check(ABI[name.strip()] == value, name.strip(), "is", ABI[name.strip()])
    # The linker cannot read the header.
    limits = re.findall(r"\. (?:=|<=) (0x\w+)", source("sdk/program.ld"))
    check([int(n, 0) for n in limits] == [ABI["PROGRAM_START"], TOP], "program.ld has", limits)


def make(folder, *arguments, **more):
    """Runs make as somebody would who is not in the middle of another make."""
    env = {k: v for k, v in os.environ.items() if not k.startswith(("MAKE", "MFLAGS"))}
    return subprocess.run(["make", "-C", folder, *arguments], env={**env, **more},
                          capture_output=True, text=True)


def changes_test(sdk, hello):
    """What a change reaches without make clean. -n only says what make would do, and -W says that a
    file has changed."""
    header = "../include/qwerty/abi.h"          # seen from both folders
    # The folder as the Makefile writes it, because the lists of headers have it like that.
    programs = os.path.relpath(os.path.dirname(hello), f"{sdk}/template")
    template = f"{sdk}/template", "SDK=..", f"BUILD={programs}"
    for sources, changed, *arguments in (
            (["sys.c", "error.c", "exit.c"], [header], f"{ROOT}/sdk"),
            (["main.c"], ["../include/stdio.h", "../program.mk", "Makefile"], *template)):
        # It is built already. But if the clock was set back, make goes on until it has caught up.
        end = time.monotonic() + 3
        while make(*arguments).returncode or make(*arguments, "-q").returncode:
            check(time.monotonic() < end, "make does not come to an end:", arguments)
            time.sleep(0.1)
        for file in changed:
            plan = make(*arguments, "-n", "-W", file).stdout
            for name in sources:
                check(re.search(rf"-c (\S+/)?{name} ", plan), file, "does not reach", name)
    # The flags of the kernel stay with the kernel.
    plan = make(ROOT, "-n", "-B", "programs", CFLAGS="-O1").stdout
    check("main.c" in plan and "-Isrc" not in plan, "the template gets the kernel's flags")


def elsewhere_test(sdk):
    """The SDK works without this repository, and refuses what Qwerty OS cannot do."""
    with tempfile.TemporaryDirectory() as folder:
        shutil.copytree(sdk, f"{folder}/sdk")
        shutil.copytree(f"{sdk}/template", f"{folder}/mine")
        mine = f"{folder}/mine", "SDK=../sdk"
        built = make(*mine, "NAME=mine")
        # make itself warns when the clock of the computer was set back.
        errors = [line for line in built.stderr.splitlines() if not line.startswith("make")]
        check(built.returncode == 0 and not errors, built.stderr)
        check(run(f"{folder}/mine/build/mine", ["mine"], [], [IS_CONSOLE]) ==
              ("Hello from a program!\n", 0), "it does something else")
        # A file for each: make compares times, and two versions of one file can have the same.
        for i, (code, message) in enumerate((
                ("int x; __attribute__((constructor)) void f(void) { x = 1; }"
                 "int main(void) { return x; }", "Constructors"),
                ("int x; __attribute__((destructor)) void f(void) { x = 1; }"
                 "int main(void) { return x; }", "destructors"),
                ("_Thread_local int x = 1; int main(void) { return x; }", "_Thread_local"),
                # Up to the page that stays free below the stack, and the library's variables.
                (f"char a[0x60000000], b[{TOP} - 0x401000 - 0x60000000];"
                 "int main(void) { return a[5] + b[6]; }", "too large"),
                ("#include <unistd.h>\nint main(void) { return 0; }",
                 "unistd.h: No such file"),
                ("volatile double x; int main(void) { return x * 3; }", "__muldf3"),
                ("int f(int (*volatile g)(void)) { return g(); }"
                 "int main(int n, char **v) { (void)v; int g(void) { return n; } return f(g); }",
                 "trampoline"))):
            with open(f"{folder}/mine/no{i}.c", "w", encoding="utf-8") as f:
                f.write(code + "\n")
            built = make(*mine, f"NAME=no{i}", f"SRC=no{i}.c")
            check(built.returncode != 0 and message in built.stderr, code, built.stderr)
            check(not os.path.exists(f"{folder}/mine/build/no{i}"), "it built", code)


def main():
    sdk, hello, calls = (os.path.abspath(path) for path in sys.argv[1:])
    signal.alarm(LIMIT)                         # ends this test, and the program with it
    for name, test, *arguments in (
            ("the filter below the tracer", filter_test, hello),
            ("the template", hello_test, hello),
            ("every system call", calls_test, calls),
            ("a division by 0", fault_test, calls),
            ("an assert", assert_test, calls),
            ("the file of the template", elf_test, hello),
            ("the file with every call", elf_test, calls),
            ("the file without debug data", strip_test, hello),
            ("no FPU or SSE in the library", instructions_test, f"{sdk}/lib/libc.a"),
            ("no FPU or SSE in a program", instructions_test, calls),
            ("the names in the library", names_test, sdk),
            ("the names in the headers", headers_test, sdk),
            ("the numbers and texts of the kernel", kernel_test),
            ("what a change reaches", changes_test, sdk, hello),
            ("the SDK in another folder", elsewhere_test, sdk)):
        try:
            test(*arguments)
        except (AssertionError, OSError, subprocess.CalledProcessError) as e:
            print(f"FAIL {name}: {e}")
            sys.exit(1)
        print(f"ok   {name}")
    print("All tests of the SDK passed.")


if __name__ == "__main__":
    main()
