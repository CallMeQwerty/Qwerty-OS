<p align="center">
  <img src="docs/assets/logo.svg" alt="Qwerty OS" width="280">
</p>

<p align="center">
  A small 32-bit x86 operating system, written from scratch in C and NASM.
</p>

<p align="center">
  <a href="https://github.com/CallMeQwerty/Qwerty-OS/actions/workflows/ci.yml"><img src="https://github.com/CallMeQwerty/Qwerty-OS/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI status"></a>
  <a href="https://github.com/CallMeQwerty/Qwerty-OS/releases/latest"><img src="https://img.shields.io/github/v/release/CallMeQwerty/Qwerty-OS?sort=semver" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/CallMeQwerty/Qwerty-OS" alt="License: MIT"></a>
</p>

## What it is

Qwerty OS is a hobby operating system for 32-bit x86 PCs. It is not based on Linux or any
other kernel: everything from the boot entry point to the window manager is in this
repository. A Multiboot boot loader (GRUB, or QEMU's `-kernel` option) starts it, and it
brings up a 1024x768 desktop with a mouse, draggable windows, a start menu, a taskbar and a
terminal that runs its own shell.

It is small and emulator-first. The desktop and its apps run in kernel mode. Programs in user mode
are on their way: the kernel can protect itself from them, but not load them from a file yet. The
[roadmap](ROADMAP.md) has what comes next, one milestone at a time. See [Limits](#limits) before
you try it outside QEMU.

![The Qwerty OS desktop in QEMU right after boot: the Terminal window with the boot messages, the Welcome window beside it, and the taskbar with the Qwerty OS start button, a button per window and a clock](docs/assets/desktop.png)

## Features

### Kernel

- Multiboot v1 kernel, loaded at 1 MiB by GRUB or `qemu -kernel`, and running in the higher half,
  from `0xC0000000` on
- Flat GDT, and an IDT for the 32 CPU exceptions and the 16 hardware IRQs, with the 8259 PIC
  remapped to vectors 32-47
- Panic screen with the exception name and the CPU registers; page faults also show the
  address and the cause
- Usable RAM and the memory map from the boot loader
- Physical page frame allocator: a bitmap of 4 KiB frames, checked by a self-test at boot
- Paging: nothing mapped in the lower 3 GiB, which are for programs, so a null pointer faults; the
  first 256 MiB of RAM, the heap, the framebuffer and the threads' stacks above
- Kernel heap: `kmalloc`, `kzalloc`, `krealloc` and `kfree` with 16-byte alignment, growing
  and shrinking with use; it panics on a double free or a damaged block, and a self-test
  runs at boot
- Threads: a scheduler that switches 100 times a second, locks that check their order, and a
  guard page below every stack
- Virtual file system with mount points, and a RAM file system at `/`, checked by a self-test at
  boot; the [shell](#shell) has the usual commands for files, and the Files app shows them on
  the desktop
- FAT32 disks at `/disk`: files stay after a restart, also when the QEMU window is just closed, and
  other systems can read the same disk image
- Initial files: the kernel unpacks a tar archive that the boot loader brings along into `/`; a
  damaged one never stops the boot
- Text console with `kprintf`, mirrored to the serial port

### Drivers

| Device | What the driver does |
| --- | --- |
| PIT | 100 Hz system tick and sleeping |
| CMOS real-time clock | Wall-clock time for the taskbar, the System window and the files on a disk |
| PS/2 keyboard | US layout with Shift, Ctrl and Caps Lock |
| PS/2 mouse | Movement, at an adjustable speed, and three buttons |
| COM1 serial port | Console mirror and shell input |
| PCI | Configuration space access and device lookup |
| Bochs display adapter (BGA) | 800x600 to 1920x1080 at 32 bits per pixel, linear framebuffer |
| VGA text mode | Boot console, hardware cursor and the 8x16 font |
| IDE disks | Reading and writing sectors (PIO, up to 128 GiB of each disk), behind a block device interface for file systems |

### Desktop

- 1024x768 graphics, or another resolution chosen in Settings, with a back buffer; only the
  areas that change are repainted
- Six wallpapers, gradients and patterns, and a mouse cursor
- Light and dark themes with six accent colors
- Seven apps: Terminal (the shell), Files, Text Editor, System (usable, used and free memory,
  updated live; screen, uptime, clock, boot loader), Welcome, Widgets and Settings. Terminal and
  Welcome open at boot, the others from the start menu
- Terminal: keeps the last 1,000 lines that went past the top, to scroll back to with Page Up,
  Page Down or the scrollbar
- Files: browse the folders, make new ones, rename, and delete after a question, with the mouse
  or the keyboard (arrows, Enter, Backspace, Delete). A double click or Enter opens a text file
  in the Text Editor
- Text Editor: text files up to 1 MiB, with a selection (Shift or the mouse), cut, copy and paste
  (Ctrl+X, Ctrl+C, Ctrl+V), undo and redo (Ctrl+Z, Ctrl+Y). It asks before changes, or the only
  copy of a text, would be lost, and before it writes over a file that something else has changed,
  and keeps every byte that it cannot show
- Settings: the theme, the accent color, the wallpaper (with a preview), the resolution, the
  mouse speed and a 12- or 24-hour clock, applied as they change and
  [saved](docs/architecture/apps.md#saved-settings) in `/disk/settings.txt`. A new resolution goes
  back after 15 seconds unless you keep it
- Start menu that launches the apps, or brings an open one to the front, with the mouse or
  the keyboard (the Windows key or Ctrl+Esc opens it, then arrows, Enter, Escape)
- Drag windows by the title bar and click to bring one to the front; minimize, maximize
  (also by double-clicking the title bar) and close them with the title-bar buttons, and
  resize them from their edges and corners
- Taskbar with the start button, a button per open or minimized window and a 24- or
  12-hour clock
- Widget toolkit: labels, buttons, checkboxes, radio groups, segmented controls, sliders,
  text fields, lists, scrollbars and color swatches, used with the mouse or the keyboard
  (Tab, Shift+Tab, Enter, Space, arrows, Home, End); the Widgets app, from the start menu
  or the `widgets` command, shows all of them

### Shell

| Command | What it does |
| --- | --- |
| `help [files]` | List the commands, or with `files` those for files and directories |
| `about` | Version, hardware summary, boot loader and kernel command line |
| `clear` | Clear the screen and the lines kept above it (also Ctrl+L) |
| `echo <text>` | Print the text |
| `uptime` | Time since boot |
| `mem` | Memory reported by the boot loader, with the memory map and the places of its data and modules. RAM above 4 GiB, which the kernel cannot use, is on a line of its own |
| `free` | Total, used and free memory from the page frame allocator, with the used memory split into reserved at boot and allocated since; then the kernel heap's mapped size, bytes in use and bytes free |
| `vm` | Whether paging is on, and which addresses are mapped where |
| `heaptest [n\|oom]` | Stress-test the kernel heap with n random calls, 20,000 by default, or with `oom` run it out of memory |
| `threads` | List the kernel's threads, with the most stack that each has used |
| `threadtest [n]` | Stress-test threads and locks with n rounds, 200 by default |
| `usertest [n]` | Run small programs in ring 3 that make mistakes, each of which must end only the program. With a number, 1 to 64, run so many programs that compute for 20 seconds, to try the desktop meanwhile |
| `ls [path]...` | List directories, by default the current one, with the size of each file in bytes |
| `cd [directory]` | Change the current directory, or without an argument go to `/` |
| `pwd` | Print the current directory |
| `cat <file>...` | Print files as text, with `?` for bytes that are not |
| `touch <file>...` | Make empty files |
| `mkdir <directory>...` | Make directories |
| `rm [-r] <path>...` | Remove files, or with `-r` also directories and everything in them, for good |
| `cp [-r] <from>... <to>` | Copy a file to another name, or files into a directory; with `-r` also directories. An existing file is replaced |
| `mv <from>... <to>` | Rename a file or directory, or move some into a directory, also to another file system. An existing file is replaced |
| `fstest [/disk\|n\|oom\|files\|shell]` | Stress-test the file systems with n random calls, 20,000 by default, and more, with `/disk` in a directory of its own on the hard disk, or with `oom` fill memory with files; use that with a small `-m`, because it takes long and nothing else gets memory meanwhile. With `files`, list every file with its checksum and size, and with `shell`, test the file commands |
| `color <fg> [bg]` | Set the text colors, 0-15 |
| `theme light\|dark` | Switch the desktop to the light or dark theme |
| `accent <name>` | Set the desktop's accent color: blue, teal, green, purple, orange or pink |
| `wallpaper <name>` | Set the desktop's wallpaper: horizon, dusk, lagoon, blueprint, pegboard or slate |
| `clock 12\|24` | Show the time on the 12-hour clock, with AM and PM, or on the 24-hour clock |
| `mouse <1-10>` | Set the mouse speed: 5, the default, moves the pointer one pixel per count of the mouse, 1 a fifth of that and 10 twice as far |
| `widgets` | Open the Widgets window, which shows every kind of widget |
| `sleep <ms>` | Wait, at most 60 seconds |
| `disks` | List the disks with their model and size, and the space on the one at `/disk` |
| `disktest <disk>` | Check that a disk can be read, and how fast; `write <n>` and `check <n>` after it work only on [test disks](docs/architecture/shell.md#disk-commands) |
| `crash [null\|low\|code\|heap\|stack\|full\|lost\|lock\|call\|program]` | Show the panic screen: divide by zero, with `null` read address 0, with `low` read a low address that is not mapped, with `code` write to the kernel's own code, with `heap` free a block twice, with `stack` use up a thread's stack, with `full` fail when the stack is almost used up, with `lost` use a stack pointer that leads nowhere, with `lock` fail while a lock is held, with `call` make a system call in the kernel, or with `program` read a program's memory by mistake, which only a CPU with SMAP notices (`-cpu max` in QEMU) |
| `reboot [now]` | Restart the machine. While a window holds unsaved text, only say which; with `now`, restart in any case |
| `halt [now]` | Power off (QEMU and Bochs) or stop the CPU, with the same rule |

Paths are relative to the current directory unless they start with `/`. Put quotes around one
with spaces: `cat "to do.txt"`. There are no wildcards yet.

The theme, accent, wallpaper, clock and mouse commands change what the Settings app
changes, and an open Settings window follows them. The line editor supports Backspace,
Ctrl+C to drop the line and Ctrl+L to clear the screen.

You can go on using the desktop while a command runs. The Terminal's title bar names one that takes
longer. What you type meanwhile runs after it. Ctrl+C throws that away and ends the programs of
`usertest`, but does not stop other commands yet.

In the Terminal, Page Up and Page Down scroll back to what has gone past the top, and so does
the scrollbar that shows then. The next key that you type returns to the end.

## Quick start

### Linux or WSL

```sh
sudo apt install build-essential nasm qemu-system-x86
git clone https://github.com/CallMeQwerty/Qwerty-OS.git
cd Qwerty-OS
make          # builds build/kernel.elf and build/initrd.tar, the files in /
make run      # boots the desktop in a QEMU window
make test     # boots without a display and checks the shell over the serial port
make guitest  # drives the desktop and compares screenshots with the references
```

`make run-term` runs the shell in your terminal instead of a window. Quit with Ctrl+A,
then X. The first run makes a hard disk, `disk.img`. In Qwerty OS it is `/disk`, and what you
save there is kept ([The hard disk](docs/building.md#the-hard-disk)).

### Windows

1. Clone the repository on a Windows drive, for example `C:\src\Qwerty-OS`, and build it in
   WSL as above, from `/mnt/c/src/Qwerty-OS`.
2. Install [QEMU for Windows](https://www.qemu.org/download/#windows):
   `winget install SoftwareFreedomConservancy.QEMU`.
3. In PowerShell, in the repository folder, run `.\run-windows.ps1`. A fresh Windows
   install blocks PowerShell scripts; if it says that running scripts is disabled, run
   `powershell -ExecutionPolicy Bypass -File .\run-windows.ps1` instead, which changes no
   settings.

Use this route when `make run` in WSL opens no window.

> [!TIP]
> Click into the QEMU window to hand the mouse and the keyboard to Qwerty OS. Until then the
> Windows key and Ctrl+Esc open the Start menu of Windows, not the one of Qwerty OS. Press
> Ctrl+Alt+G to get both back.

### A release, without building

Download `qwerty-os-X.Y.Z.iso` from the
[latest release](https://github.com/CallMeQwerty/Qwerty-OS/releases/latest) and start it in QEMU:

```sh
qemu-system-i386 -cdrom qwerty-os-X.Y.Z.iso -m 3G -rtc base=localtime
```

From v0.4.0 on, the kernel and its files are attached one by one too:
`-kernel qwerty-os-X.Y.Z-kernel.elf -initrd qwerty-os-X.Y.Z-initrd.tar` instead of `-cdrom`.

[docs/building.md](docs/building.md) covers the build variables, the bootable ISO and
troubleshooting.

## Project layout

| Path | Contents |
| --- | --- |
| `src/arch/x86/` | Boot entry point, GDT, IDT and interrupt stubs, PIC, port I/O, reboot and power-off |
| `src/drivers/` | One driver per device: PIT, RTC, keyboard, mouse, serial, PCI, BGA, VGA, IDE disks; and the block device interface to the disks |
| `src/kernel/` | `kernel_main`, the console, what the boot loader reported, the boot memory map, the page frame allocator, paging, the kernel heap, threads and locks, and the panic screen |
| `src/fs/` | The virtual file system, the RAM file system, FAT32, helpers for paths and whole directory trees, the unpacking of the initial files, and their tests |
| `src/gui/` | Drawing (`gfx`), colors and sizes (`theme`), icons (`icons`), the window manager (`wm`), the widget toolkit (`widget`), the desktop background (`desktop`) and its wallpapers (`wallpaper`), the taskbar (`taskbar`) and its clock format (`clock`), the screen resolution (`display`), the file with the saved settings (`settings_file`), the app registry (`app`) and the start menu (`startmenu`), and start-up and the event loop (`gui`) |
| `src/apps/` | The apps, each with its window: Terminal, Files, Text Editor, System, Welcome, Widgets and Settings |
| `src/shell/` | Line editor, the built-in commands and the disk test |
| `src/lib/` | Freestanding helpers: string functions, the `printf` engine and lists of change listeners |
| `include/qwerty/` | The interface between the kernel and programs: system calls, errors and structs |
| `sdk/` | What it takes to build a program: the C library, the linker script, the build rules and a template. Qwerty OS cannot run programs yet |
| `initrd/` | The files that are in `/` when Qwerty OS starts |
| `tests/` | The smoke test behind `make test`, the GUI tests and their reference screenshots behind `make guitest`, and the host tests behind `make hosttest` |
| `tools/` | The release tool, which opens the release pull requests and tags the releases, and its tests; and the script that makes the disk image |
| `docs/` | Documentation and images |
| `.github/` | CI and release workflows, issue and pull request templates |
| `.githooks/` | Commit message check for Conventional Commits |
| `Makefile` | Build, run, test, SDK and ISO targets |
| `linker.ld` | Kernel memory layout: loaded at 1 MiB, running at `0xC0100000` |
| `run-windows.ps1` | Starts the kernel in QEMU for Windows |
| `version.txt` | Current version, compiled into the kernel |

## Documentation

| Document | What it covers |
| --- | --- |
| [Architecture](docs/architecture.md) | Boot flow, memory layout, interrupts, file systems, drivers, graphics and the window manager |
| [Building and running](docs/building.md) | Toolchain, make targets and variables, QEMU on Linux, WSL and Windows, the ISO |
| [Releasing](docs/releasing.md) | How versions, the changelog and GitHub releases are produced |
| [Design guidelines](docs/design/) | How the desktop and its apps look and behave |
| [Contributing](CONTRIBUTING.md) | Workflow, Conventional Commits and code style |
| [Roadmap](ROADMAP.md) | Milestones from v0.1.0 to v1.0.0 |
| [Security policy](SECURITY.md) | How to report a vulnerability |

## Roadmap

Each milestone is a minor release, and each feature is a GitHub issue. v0.1.0 to v0.4.0
are released. Next up:

| Milestone | Theme |
| --- | --- |
| v0.5.0 | Processes and user space: scheduler, ring 3, system calls, ELF programs |
| v0.6.0 | Audio: sound driver, WAV playback, mixer, Audio Player |
| v0.7.0 | Images and video: BMP and JPEG, Image Viewer, Video Player |

Later milestones add networking and an HTTPS web browser, on the way to v1.0.0. See
[ROADMAP.md](ROADMAP.md) and the
[milestones](https://github.com/CallMeQwerty/Qwerty-OS/milestones).

## Limits

- **Emulator first.** QEMU is the tested target, and CI boots every change in it.
- **The desktop needs a Bochs-compatible display adapter**: QEMU's default `-vga std` or
  Bochs. The kernel also looks for VirtualBox's adapter, but only QEMU is tested. Without
  one, Qwerty OS stays in 80x25 text mode with the shell. Most real PCs have no such adapter;
  booting real hardware is planned for v1.0.0.
- **Little protection.** The desktop and all apps run in ring 0. Paging catches null pointers, stray
  pointers to where nothing is mapped and writes to the kernel's code and constants, but
  everything else that is mapped is writable, so a bug anywhere can take the whole system
  down. Do not use it for anything that matters.
- **Pentium Pro or newer.** The kernel is built for i686 and its paging uses 4 MiB pages, so
  a Pentium or older CPU cannot run it.
- **One of everything.** One CPU core, one screen, a US keyboard layout, and only PS/2 input:
  there is no USB driver.
- **One command at a time.** The desktop goes on while a command runs, but there is one shell,
  and nothing can stop a command yet.

## License

Qwerty OS is released under the [MIT License](LICENSE).
