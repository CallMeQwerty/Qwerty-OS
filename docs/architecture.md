# Architecture

This guide describes how Qwerty OS works today: how it boots, where things sit in memory,
how interrupts reach the drivers, and how the console, the graphics code, the window manager
and the shell fit together. File paths are relative to `src/` unless they say otherwise.

Qwerty OS is a single 32-bit kernel image. The kernel, the desktop and its apps run in ring 0 on
one CPU, in threads that share the kernel's memory. [Programs](architecture/processes.md) run in
ring 3, each with memory of its own, but the kernel cannot load one from a file yet. Physical
memory is tracked in 4 KiB frames. The kernel, its heap and the devices have the addresses from
`0xC0000000` on, and nothing is mapped below but the memory of programs, so a null pointer faults.
The [roadmap](../ROADMAP.md) adds the rest; this guide will change with it.

## Parts

Each part of the kernel has a file of its own in `docs/architecture/`. A change to a part
updates that file.

- [Boot and interrupts](architecture/boot.md): the way from the boot loader to the desktop,
  the GDT, the IDT and the PIC, the path of an interrupt, and panics
- [Memory](architecture/memory.md): the memory layout, the page frame allocator, paging and
  the kernel heap
- [Threads and locks](architecture/threads.md): the scheduler, waiting, the locks and their
  order, and which thread owns what
- [Processes](architecture/processes.md): ring 3, how a program starts and ends, the system calls
  in the kernel, and what happens to a program that makes a mistake
- [File systems](architecture/filesystem.md): the virtual file system with its paths, mounts
  and descriptors, and the RAM file system
- [FAT32 disks](architecture/fat32.md): the files on the hard disk, the order of writes that
  keeps them safe when QEMU is closed, and formatting
- [Drivers](architecture/drivers.md): the devices, their ports and IRQs, the disks and the block
  device interface, reboot and power-off
- [Console and shell](architecture/shell.md): the text console with its serial mirror, the
  line editor and the commands
- [Graphics and theme](architecture/graphics.md): drawing, the theme and the wallpapers
- [Window manager and event loop](architecture/window-manager.md): windows, input, damage and
  repainting, the taskbar and popups
- [Widget toolkit](architecture/widgets.md): the controls that windows are built from
- [Apps and settings](architecture/apps.md): the app registry, the start menu, the apps'
  windows, and the settings with their change listeners
- [Programs and the SDK](architecture/programs.md): the system calls, the C library and how a
  program is built
- [Test harness](architecture/tests.md): the smoke test, the GUI tests and the host tests

A new subsystem gets a new file there and a line in this list.

## Source tree

| Directory | Contents | Depends on |
| --- | --- | --- |
| `arch/x86/` | Multiboot entry, GDT, IDT and interrupt stubs, 8259 PIC, port I/O, the switch between threads, the way into ring 3 (`user`), reboot and power-off | `kernel/thread`, `kernel/panic`, `kernel/usercopy`, `kernel/process` and `kernel/syscall` |
| `drivers/` | One `.c`/`.h` pair per device, `block`, the interface to the disks, and `input`, the wait for keys and the mouse | `arch/x86/`, `kernel/thread`, `kernel/mutex`, `kernel/phys` |
| `lib/` | Freestanding helpers: `mem*`, `str*`, the `printf` engine, lists of change listeners (`listeners`) | nothing |
| `kernel/` | `kernel_main`, the console, `bootinfo` (what the boot loader reported), the boot memory map, the page frame allocator (`pmm`), paging (`vmm`), the address spaces of programs (`space`) and copies from and to them (`usercopy`), the programs that run (`process`, with its test in `user_test.c` and `user_programs.asm`) and their system calls (`syscall`), physical addresses as pointers (`phys`), the kernel heap (`heap`, with its stress test in `heap_stress.c`), threads (`thread`, with its test in `thread_stress.c` and `space_stress.c`, and `kstack` for their stacks), locks (`mutex`), what other threads have `main` do (`request`), handles for what is open (`handles`), the headers of program files (`elf`, which nothing uses yet), `panic` | `arch/x86/`, `drivers/`, `lib/`; `kernel.c` starts every subsystem |
| `fs/` | The virtual file system (`vfs`), its open files (`file.h`, `descriptors`), what a file system implements (`filesystem.h`), the RAM file system (`ramfs`), the text of paths (`path`), current directories (`cwd`), whole directory trees (`tree`), the initial files (`initrd`, `ustar`), FAT32 (`fat32/`) and which disk is mounted (`storage`), and the tests (`fs_selftest`, `fs_stress`, `fs_files`) | `drivers/`, `kernel/`, `lib/` |
| `gui/` | `gfx` (drawing), `theme` (colors and sizes), `icons`, `wm` (window manager), `widget` (widget toolkit), `desktop` (background) and `wallpaper` (its wallpapers), `taskbar` and `clock` (its clock format), `app` (the app registry), `startmenu`, and `gui` (start-up and event loop) | `drivers/`, `fs/`, `kernel/`, `lib/`, `shell/`; `gui.c` also `apps/` |
| `apps/` | The apps, one `.c`/`.h` pair each with the app's window and its `struct app`, and the parts of the Text Editor without a window (`text`, `text_file`) | `drivers/`, `fs/`, `gui/`, `kernel/`, `lib/`, `shell/` |
| `shell/` | Line editor and built-in commands (`shell`), the keys that `main` reads for it (`input`), the commands for files (`files`, and `transfer` for `cp` and `mv`) with their test (`files_test`), the current directory (`path`), and the disk test (`disktest`) | `arch/x86/`, `drivers/`, `fs/`, `gui/clock`, `gui/gfx`, `gui/settings_file`, `gui/theme`, `gui/wallpaper`, `gui/widget`, `gui/wm`, `kernel/`, `lib/`; `apps/widgets` |

Dependencies point one way: `lib/` at the bottom, then `arch/x86/` and `drivers/`, then the
console and the heap, then `fs/`, then `gui/` and `shell/`, then `apps/` on top, with
`kernel_main` starting everything. There are four back edges. The exception handler in
`arch/x86/idt.c` stops the kernel through `panic_regs` in `kernel/panic.c`, after it has asked
`kernel/usercopy.c` whether the fault was a copy's. For a program it calls `kernel/process.c` after
an exception, and `kernel/syscall.c` for a system call. Threads and locks, `kernel/thread` and
`kernel/mutex`, are for everybody: the interrupt handler lets the scheduler switch, and drivers
wait and lock. `gui/gui.c` registers the apps and opens their first windows at boot, and calls
`terminal_sync` from the event loop, and `terminal_window` and `terminal_show_end` from the
panic hook; the rest of `gui/`, the start menu included, knows the apps only through the
registry. The shell's `widgets` command opens the Widgets window through `apps/widgets`. The
shell's `theme` and `accent` commands use `gui/theme`, which depends only on `lib/`, its
`wallpaper` command uses `gui/wallpaper`, which draws through `gfx` but in text mode only
records the choice, its `clock` command `gui/clock` and its `mouse` command the mouse driver.
`halt` and `reboot` ask `gui/wm` whether a window holds unsaved text. Everything that uses
files includes `fs/vfs.h`; `fs/filesystem.h` is for file systems only. Headers are included by
their path from `src/`, for example `#include "drivers/pci.h"`.
