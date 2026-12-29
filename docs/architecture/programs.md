# Programs and the SDK

Part of the [architecture guide](../architecture.md). File paths are relative to the root of the
repository here.

Qwerty OS cannot run programs yet: that comes with
[processes](https://github.com/CallMeQwerty/Qwerty-OS/issues/21). What there is already is all that
it takes to build one: the interface between the kernel and the programs, a C library, a linker
script and build rules. `make sdk` puts them together in `build/sdk`, and `make programs` builds the
template with it, `build/programs/hello`. In Qwerty OS that is `/bin/hello`.

> **Never start such a program on Linux.** It is an ELF file that Linux would run, but the numbers
> of the system calls mean something else there: 15 is `mkdir` in Qwerty OS and `chmod` in Linux.
> The [host tests](tests.md#programs) run programs in a way that keeps their calls from Linux. As a
> last net, a program asks at its start whether it is on Linux, and ends with status 126 if it is.

| Path | Contents |
| --- | --- |
| `include/qwerty/abi.h` | The interface: numbers and arguments of the system calls, errors, flags, structs and limits. The only header for both the kernel and the programs |
| `sdk/include/` | The headers of the C library, and `qwerty/sys.h`, the system calls as C functions |
| `sdk/lib/` | The C library, and `crt0.asm`, where a program starts |
| `sdk/program.ld`, `sdk/flags.mk`, `sdk/program.mk` | The linker script, the compiler's flags and the rules for a program's Makefile |
| `sdk/template/` | A program to start from |

## System calls

A program puts the number of a call into `eax` and its arguments into `ebx`, `ecx`, `edx`, `esi` and
`edi`, and executes `int 0x80`. The kernel ignores those that the call does not use. The result is
in `eax` afterwards, and all other registers are as before. A negative result is an error.
`include/qwerty/abi.h` has the list, and `sdk/include/qwerty/sys.h` says what each call does.

- **The kernel has none of the calls yet.** Until it has one, its number and arguments are a plan,
  except for the number of `SYS_GETCWD`, which [each program needs](#how-a-program-starts-and-ends)
  to be 20. A call that the kernel does not know returns `SYS_ERR_BAD_CALL`, so a program can try.
- **After that nothing changes.** A program keeps the numbers that it was built with. A new call
  gets the next number, and a struct keeps its layout. So `sys_stat` and `sys_dirent` have 8 bytes
  left for the time of the last change, which the kernel sets to 0 until it tells it.
- **Waiting has a limit.** A program has one thread. So that it can do something else while another
  program runs, `SYS_WAIT` returns at the latest after the time that it is given: at once with 0,
  and with `SYS_WAIT_FOREVER` only when the other program has ended.
- **Every compiler sees the same structs.** They have fields of a fixed width, and `_Static_assert`
  checks where each one is, for 32 bits in every program and for 64 bits in the host tests.
  Only a `uint64_t` that a call writes to can be at an address that is no multiple of 8, because the
  compiler puts one at a multiple of 4 for the i386.
- **Errors.** Down from -1 they are those of `src/fs/vfs.h`, with the same words. The ones that only
  the calls have start at -100, and the reasons why a file cannot be started at -200, so that all of
  them can grow.

## How a program starts and ends

The kernel puts the arguments and the environment on the stack, as the System V ABI for the i386
says: `argc`, the pointers of `argv`, a NULL, the pointers of the environment, a NULL. `_start` in
`sdk/lib/crt0.asm` first makes the call `SYS_GETCWD` with a size of 0, which is always an error in
Qwerty OS and `getpid` in Linux. Then it clears the direction flag, aligns the stack to 16 bytes and
calls `__start`, which calls `main` and gives its result to `exit`.

A program lies between 0x00400000 and 0xBFFFF000, with 256 KiB of stack at the end and a free page
below it, where a stack that grows too large faults. One more page stays free above it, and then the
[kernel's addresses](memory.md#memory-layout) begin, at 0xC0000000. The code, the constants and the
variables each start on a page of their own, so the kernel can keep the program from writing to the
first two. The linker refuses constructors, destructors and `_Thread_local`, which nobody would set
up or call, and a program that would reach its stack. The compiler refuses a pointer to a nested
function that uses variables of the outer one, because that needs code on the stack.

## Which files the kernel starts

`kernel/elf.c` reads the headers of a program and says what to load, or why the file cannot run.
Nothing calls it yet. It accepts a static program for the i386 that is linked to a fixed address
(`ET_EXEC`), which is what the SDK makes. Everything else has one of these reasons:

| Error | When |
| --- | --- |
| `SYS_ERR_NOT_PROGRAM` | No ELF file, an object file, a core dump, or a file with only what a debugger needs, without the code |
| `SYS_ERR_PROGRAM_OTHER_CPU` | 64 bits, another byte order or another processor |
| `SYS_ERR_PROGRAM_DYNAMIC` | A shared library, a program that can lie anywhere (PIE), or one that needs a dynamic linker |
| `SYS_ERR_PROGRAM_FOREIGN` | A correct file, but the kernel does not load it: outside the addresses above, two segments in one page, one that is writable and executable, more than 8 segments, variables for each thread, or headers beyond the first 4 KiB of the file |
| `SYS_ERR_PROGRAM_DAMAGED` | It contradicts the format: cut off, wrong counts or sizes, segments that overlap or are not in order, or a start that is not in the code |
| `SYS_ERR_PROGRAM_TOO_LARGE` | It would reach the free page below its stack |

A rule can get looser later, but not stricter, because a program that runs today has to run in the
next version too. So some are stricter than the CPU needs:

- **Writable or executable, not both.** Without PAE the CPU runs code in any page. A program that
  relies on that would stop on the day when writable pages cannot be executed.
- **One segment for each page.** Then every page has the rights of one segment, and the loader never
  has to add something to a page.
- **An executable stack is no reason to refuse a program,** although the kernel makes no promise
  that code on the stack works. `ld` asks for one too when assembly has no `.note.GNU-stack`, so
  many programs that never use it would be refused.

## The C library

It is small and has only what works. In it are `assert.h`, `ctype.h`, `errno.h`, `limits.h`,
`stdint.h`, `stdio.h`, `stdlib.h` and `string.h`. `stdarg.h`, `stddef.h` and `stdbool.h` are the
compiler's own.

- **Two kinds of functions.** Those of the C standard set `errno`, whose values are the `SYS_ERR_`
  codes without the minus. The `sys_` functions of `qwerty/sys.h` are the plain system calls: they
  return the negative code and leave `errno` alone.
- **Shared with the kernel.** `memcpy`, `strlen` and their like are `src/lib/kstring.c`, and the
  formats of `printf` are `src/lib/printf.c`, compiled a second time for the library. What the
  kernel does not need is in `sdk/lib/`.
- **Names.** A program may use every name that the C standard leaves to it. So the library's own
  names start with `__` or `sys_`; `parse_uint` of `kstring.c` and `vformat` of `printf.c` get the
  two underscores when they are compiled. The parameters in the headers have them too, because a
  program could have a macro called `size`. Tests look at both.
- **What the compiler calls.** It has no instructions for the division of 64-bit numbers and for some
  of its builtins, such as `__builtin_popcount`, and calls functions of its own library. But the
  compiler of a 64-bit Linux has none for 32-bit programs, so they are in `sdk/lib/divide.c` and
  `sdk/lib/bits.c`.
- **`malloc`** takes areas of 64 KiB from the kernel with `SYS_MAP`, larger ones for larger blocks,
  and divides them into blocks. An area without a block in use goes back to the kernel, except for
  one that it keeps. When it notices a mistake of the program, such as a second `free` or a write
  past the end of a block, it says so on the console and ends the program with status 134.
- **`stdio`** has a buffer of 4 KiB for each file. `stdout` asks the kernel before its first text
  whether it is the console. If so, the text appears at the end of each line and before the program
  reads from the console, and otherwise when the buffer is full. `stderr` writes at the end of each
  call. `exit` writes what is left in the buffers, but does not say if that goes wrong: a program
  that has to know calls `fclose` or `fflush`. After an error, what was in the buffer is lost.
  There is no `scanf`, `freopen`, `setvbuf` or `tmpfile`.
- **No floating point.** The kernel does not save the registers of the FPU and of SSE for each
  program yet ([#160](https://github.com/CallMeQwerty/Qwerty-OS/issues/160)), so it will end a
  program that uses them. `-mgeneral-regs-only` keeps the compiler from it, and a program that
  calculates with `double` does not link. `printf` writes a `%f` as it stands in the format.

## Building a program

`build/sdk` needs nothing else from the repository, so it can be copied to anywhere. Its path must
have no space, because `make` cannot include a file from there then. A program needs `gcc`, `ld` and
`make`, and a Makefile with two settings:

```make
SDK  ?= /path/to/sdk
NAME := hello

include $(SDK)/program.mk
```

It compiles every `.c` file in its folder to `build/hello`. `SRC` names the files instead, `BUILD`
another folder, and `CFLAGS` more flags for the compiler. To start, copy `template/` out of the SDK.

`build/hello` is the file for Qwerty OS. `build/hello.debug` is the same program with the names and
lines of its source, for `gdb`, `objdump` and `addr2line`. It is several times as large.
