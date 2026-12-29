# Processes

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

A program runs in ring 3, where the CPU stops it from touching anything but its own memory. All
that it can do besides is to ask the kernel, with a [system call](programs.md#system-calls). If it
makes a mistake, it ends, and nothing else does. The kernel cannot load a program from a file yet
([#22](https://github.com/CallMeQwerty/Qwerty-OS/issues/22)): the only ones are those of
`usertest`, which are part of the kernel.

| File | What it does |
| --- | --- |
| `kernel/process.c` | Starts programs, ends them, and waits for their end |
| `kernel/syscall.c` | The system calls |
| `arch/x86/user.c`, `user.h` | The way into ring 3, and the CPU's protection |
| `kernel/space.c`, `usercopy.c` | [Address spaces](memory.md#address-spaces), and copies from and to them |
| `kernel/handles.c` | What a program has open |
| `kernel/user_test.c`, `user_programs.asm` | The test behind `usertest`, and its programs |

## Ring 3

- **Into it.** `user_enter(eip, esp)` builds the frame that an interrupt in ring 3 would have left,
  and returns from it with `iret`. Only `EIP` and `ESP` are not 0 then, and interrupts are on.
- **Out of it.** Every interrupt, exception and system call in ring 3 makes the CPU load the stack
  that `esp0` in the task state segment names. `run_next` sets it to the end of the stack of the
  thread that it switches to. That stack is empty while the program runs, so each frame begins at
  its end, wherever the program's `ESP` leads.
- **What the program leaves in the registers does not count.** `isr_common` loads the kernel's
  segments, clears the direction flag and, with SMAP, `AC`. The CPU itself clears `TF`, `NT` and
  `IF` at the gate. The program gets all of them back. `user_check_entry` looks at `DS`, `ES` and
  the flags after every entry from ring 3, and panics if the stub forgot one of them.
- **What a program cannot do.** Its `IOPL` is 0 and the TSS has no I/O map, so `cli`, `in` and `out`
  are exceptions, as `hlt` and changes of a control register are. Only the gate for `int 0x80` is
  open to ring 3; `int` with any other number is a general protection fault. The kernel's pages are
  not for ring 3.
- **No FPU.** The threads share its registers, and nobody saves them yet
  ([#160](https://github.com/CallMeQwerty/Qwerty-OS/issues/160)). So `user_init` sets `CR0.EM`, and
  a program with an FPU or SSE instruction ends.
- **The kernel protects itself from its own mistakes** where the CPU can: with SMEP it cannot run a
  program's code, and with SMAP it can touch a program's memory only between `user_memory_open` and
  `user_memory_close`, which `kernel/usercopy.c` calls around its copies. An interrupt in between
  closes it, and opens it again when it returns, so no other thread runs with it open. QEMU has both
  with `-cpu max`, but not with its usual CPU.

## The life of a process

`process_start(name, load, arg, io, &p)` makes a process: a [thread](threads.md), an address space
and a table of handles, in which `io` gives the first three. The new thread calls `load` in its own
address space. That maps the memory, copies the program there and says where it begins. The caller
waits until then, and gets the error if there is one.

A process is an [object](filesystem.md#vnodes-open-files-and-descriptors), and who holds it keeps
it:

- **It holds itself** until it has ended, so nobody has to wait for it. The one that started it can
  put it back at any time.
- **Its end** comes with `SYS_EXIT`, or with an exception. In its own thread the process closes its
  handles, leaves the address space and gives it back. Then it says how it ended, wakes those that
  wait, and its thread ends.
- **What is left** is the `struct process` with the status, and the stack of its thread. They go
  when nobody holds the process any more, with a `thread_join`. A thread cannot join itself, so a
  process that nobody else holds at its end goes on a list, and `main` joins it (`process_reap` in
  the event loop).
- **At most 64** are there at a time, with those that have ended and are still held. Then a start
  returns `SYS_ERR_TOO_MANY`.

`process_wait(p, milliseconds)` waits for the end, with a limit or without one.

## Stopping a program

Ctrl+C in the shell ends the programs that a command runs. `shell_input` in `main` asks the shell's
thread [to stop](threads.md#waiting). It waits for a program in `process_wait`, which returns
`SYS_ERR_STOPPED` then, and the command calls `process_stop`.

That asks the thread of the program in the same way. `isr_handler` looks at the flag before each
return to ring 3, with interrupts off (`process_end_if_stopped`), and ends the process there with
`SYS_ENDED_STOPPED`. So a program that never makes a call ends at the next tick in its turn. In a
system call the kernel's code goes on until it returns, and holds no lock then. A call that waits
for something that may never come uses `thread_wait_or_stop`, and one with much to do looks at
`thread_stopped()` between two steps. Both return early, with a result that the program never sees.

Programs that a stopped program has started run on.

## Memory for the kernel

A program can ask for all of the memory. The kernel keeps some for itself, so that the desktop goes
on: an eighth of what is free at the start, but not more than 4 MiB (`process_init`). The pages of a
program, its page tables and its page directory come from `pmm_alloc_program_frame` and
`pmm_alloc_program_low_frame`, which return nothing when no more is left than that. The page tables
that stay behind when `space_map` fails count, too.

The kernel's stack for a process, its buffer and its `struct process` are 9 pages from the kernel's
part. `process_start` takes the page directory first, so once programs have had their part, no
process starts any more, and takes nothing.

## System calls

`isr_handler` turns interrupts on and calls `system_call` with the registers of the program, in the
program's thread. So a call can wait, take [locks](threads.md#locks) and use the disk, and a tick
can end its turn. What it returns becomes the program's `eax`. `int 0x80` in the kernel is a panic.

| Call | What the kernel has |
| --- | --- |
| `SYS_EXIT`, `SYS_SLEEP`, `SYS_TIME`, `SYS_WAIT` | All of it. No program can start another one yet, so only `usertest` gives one a handle to wait for |
| `SYS_WRITE` | To the console. Bytes that are neither text nor a new line, a tab, a return or a backspace come out as `?`, because they could steer the terminal at the other end of the serial port |

To add a call, write a function in `kernel/syscall.c` and put it into the table there. Everything
that a program passes can be wrong, and its memory can change at any time:

- An address goes to `copy_in`, `copy_out` or `copy_string`, and nowhere else. Copy an argument
  once, then check the copy. `p->buffer` has 16 KiB for that, for one call at a time.
- Copies panic with a lock held, so copy before the lock, or after it.
- A handle goes to `handle_get`, which holds the object, so `object_put` has to follow.

## Mistakes

An exception in ring 3 ends the program. `process_fault` keeps its number, the instruction and for a
page fault the address, and `SYS_WAIT` returns `SYS_ENDED_FAULT` with the number as the status.
Three exceptions still stop the kernel, whoever runs: a non-maskable interrupt and a machine check
come from the hardware, and a double fault is a mistake in the kernel.

`exception_panic` also stops the kernel after an exception in ring 0, in a system call too: then the
kernel is wrong, not the program. The only one from which it comes back is a page fault in a copy.

## Beside the desktop

A program that computes and never makes a call loses the CPU at the next tick, like any other
thread, and the desktop is one of the threads that take [turns](threads.md#scheduler). So what a key
or the mouse has to wait for depends on how many programs are busy. Measured in QEMU without KVM,
from the interrupt to the time when the event loop goes on, and to the end of its repaint, while a
window is dragged:

| Busy programs | The desktop goes on after | It has painted after |
| --- | --- | --- |
| none | less than 0.1 ms | 5 ms, at most 27 ms |
| 1 | less than 0.1 ms, at most 10 ms | 10 ms, at most 17 ms |
| 4 | 26 ms, at most 32 ms | 31 ms, once in 142 times 76 ms |
| 16 | 102 ms, at most 152 ms | 106 ms, at most 158 ms |

## Tests

- **`usertest`** starts 37 programs, one after the other. Some do what is allowed: they make each
  call, and look whether all registers are as before. The others try what must fail: they name
  addresses, handles and calls that do not exist, make a call with `DF`, `NT` or `AC` set, with
  empty segment registers or without a stack, or do one of the things that must end them, from a
  null pointer to a jump into the kernel. For those the test knows the exception, the instruction
  and the address. Then come a program that computes while the shell has to get its turns, one that
  waits for another, eight at once with different memory at the same addresses, starts that fail
  because the memory runs out at each step, and as many programs as there can be. Programs that
  compute, that sleep and that wait must stop at once when they are asked to, and a start and a wait
  of the shell, too. On a machine with at most 16 MiB one program takes all of the memory that it
  can get, and the kernel must still have its own. In the end the heap, the page frames, the handles
  and the processes must be as before.
- **`usertest <n>`** has `n` programs compute for 20 seconds, to try the desktop meanwhile. The [GUI
  scenario](tests.md#gui-tests) `busy-programs` does that with four, and ends them with Ctrl+C.
- **`crash call`** makes a system call in the kernel, and **`crash program`** reads a program's
  memory without `usercopy.c`, which is a panic if the CPU has SMAP. The smoke test runs both, and
  `usertest` on a CPU with SMAP and one without.
- **The [host test](tests.md#threads)** starts and ends programs in several threads with interrupts
  at random places, and asks programs and those who wait for them to stop at any time. Its programs
  are C functions, so it is about `process.c` and the calls, not about the CPU.

QEMU without KVM does not check everything that a CPU does. It lets code read through an empty
segment register, for example. That is one reason for `user_check_entry`: without it, no test would
notice an `isr_common` that does not load the kernel's segments.

## Later

- Loading a program from a file, and `run` in the shell:
  [#22](https://github.com/CallMeQwerty/Qwerty-OS/issues/22).
