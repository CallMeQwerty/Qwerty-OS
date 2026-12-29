# Building and running

Qwerty OS builds on Linux or in WSL with the host's GCC, GNU ld and NASM, and runs in QEMU.
This guide covers the toolchain, the make targets and variables, running on Linux, WSL and
Windows, the bootable ISO, and common problems.

## Contents

- [Toolchain](#toolchain)
- [Make targets](#make-targets)
- [Make variables](#make-variables)
- [Running on Linux](#running-on-linux)
- [Running in WSL](#running-in-wsl)
- [Running on Windows](#running-on-windows)
- [Initial files](#initial-files)
- [The hard disk](#the-hard-disk)
- [Bootable ISO](#bootable-iso)
- [Troubleshooting](#troubleshooting)

## Toolchain

On Ubuntu or Debian, including Ubuntu in WSL:

```sh
sudo apt install build-essential nasm qemu-system-x86
```

| Package | Provides | Needed for |
| --- | --- | --- |
| `build-essential` | `gcc`, `ld` (binutils), `make` | Every build |
| `nasm` | The assembler for `src/arch/x86/*.asm` | Every build |
| `qemu-system-x86` | `qemu-system-i386` | `make run`, `make run-term`, `make test`, `make guitest` |
| `tar` (installed with Ubuntu) | GNU tar 1.28 or newer, for the initial files | Every build |
| `python3` (installed with Ubuntu) | Python 3 | `make test`, `make hosttest`, `make guitest` |
| `grub-pc-bin`, `grub-common`, `xorriso`, `mtools` | `grub-mkrescue`, the BIOS GRUB modules, and `mformat` for hosts that also have EFI GRUB modules | `make iso`, `make iso-test` |
| `dosfstools`, `mtools` | `fsck.fat` and `mcopy`, other programs that know FAT32 | Nothing. With them, `make test` and `make hosttest` also check the disks of Qwerty OS with these programs; without them they print `skip` or `SKIPPED` |

CI builds on Ubuntu 24.04 (GCC 13, NASM 2.16, QEMU 8.2) with the same packages.

The host GCC builds the 32-bit kernel with `-m32 -ffreestanding`. No `gcc-multilib` or
32-bit C library is needed: the kernel uses only the compiler's own freestanding headers
(`<stdint.h>`, `<stddef.h>`, `<stdarg.h>`) and links with `-nostdlib`.

### Cross compiler

An `i686-elf` cross compiler works too and keeps the host's defaults out of the build:

```sh
make CROSS=i686-elf-
```

This uses `i686-elf-gcc` and `i686-elf-ld`; NASM stays the same. The
[OSDev wiki](https://wiki.osdev.org/GCC_Cross-Compiler) describes how to build one.

## Make targets

| Command | What it does |
| --- | --- |
| `make` | Builds `build/kernel.elf` and `build/initrd.tar`, the archive with the [initial files](#initial-files) (the default target, `all`) |
| `make run` | Boots the kernel in a QEMU window: the desktop |
| `make run-term` | Boots without a window, with the shell on the serial port in your terminal. Quit with Ctrl+A, then X |
| `make test` | Boots without a display, types shell commands over the serial port and checks the output |
| `make hosttest` | Compares the kernel's `printf` with the one of your machine. Runs the IDE, FAT32 and keyboard drivers on your machine, without QEMU, with simulated disks that are slow, fail or are switched off and the scan codes of real keyboards, the change of the screen resolution with a simulated display adapter, the saved settings with a disk that fails, the Text Editor's text with random edits and files that cannot be saved, and the reader of program files with files that are damaged in many ways. Compares the C library for programs with the one of your machine, tries its `malloc` with mistakes and without memory and its `stdio` with a disk that fails, and runs programs whose system calls the test answers. Also tests the script that makes `disk.img` ([Host tests](architecture/tests.md#host-tests)). Needs Python 3. With PowerShell (`pwsh`) it tests `run-windows.ps1` too |
| `make guitest` | Boots without a display, clicks and types through the QEMU monitor and compares screenshots with `tests/gui/reference/` ([GUI tests](architecture/tests.md#gui-tests)) |
| `make guitest-update` | Like `make guitest`, but writes the screenshots that changed as the new references |
| `make disk` | Makes the [disk image](#the-hard-disk), `disk.img`, if there is none. `run`, `run-term` and `run-iso` do the same |
| `make iso` | Builds a bootable GRUB CD image, `build/qwerty-os.iso` |
| `make run-iso` | Builds the ISO and boots it in a QEMU window |
| `make iso-test` | Builds the CD image, boots it without a display and checks that its files are there |
| `make release-test` | Runs the tests of the release tool, `tools/release.py` ([Releasing](releasing.md#trying-it-out)) |
| `make sdk` | Builds the C library for programs and puts it in `build/sdk`, with all that it takes to [build a program](architecture/programs.md#building-a-program). The folder can be copied to anywhere |
| `make programs` | Builds the SDK and with it the template, `build/programs/hello`. Qwerty OS cannot run it yet. Do not start it on Linux, where its system calls [mean something else](architecture/programs.md) |
| `make clean` | Removes `build/`. The disk image stays |

The build tree mirrors `src/`: `src/drivers/pci.c` becomes `build/drivers/pci.o`, with its
header dependencies in `build/drivers/pci.d`. Editing a header rebuilds only the objects
that include it, and `make -j` is safe. Every C object depends on `version.txt`, because the
version is compiled in as `QWERTY_VERSION`.

## Make variables

Set variables on the command line, for example `make run QEMUFLAGS="-m 512M"`.

| Variable | Default | Meaning |
| --- | --- | --- |
| `CROSS` | empty | Prefix for `gcc` and `ld`, such as `i686-elf-` |
| `CC` | `$(CROSS)gcc` | C compiler |
| `LD` | `$(CROSS)ld` | Linker |
| `HOSTCC` | `gcc` | C compiler for `hosttest`, whose programs run on your machine |
| `QEMU` | `qemu-system-i386` | QEMU binary for `run`, `run-term`, `run-iso`, `test` and `guitest` |
| `QEMUFLAGS` | `-m 3G -rtc base=localtime` | QEMU options for `run`, `run-term`, `run-iso` and `test`: 3 GiB of RAM and the clock in local time |
| `DISK` | `disk.img` | The disk image of `run`, `run-term` and `run-iso`; `DISK=` runs without a disk |
| `DISK_SIZE` | `512M` | The size of a new disk image. It does not change an existing one |
| `SCENARIOS` | empty | The GUI test scenarios that `guitest` and `guitest-update` run, such as `"windows dark"`; all when empty |
| `JOBS` | empty | How many GUI test scenarios run at the same time. When empty, two per CPU, at most 8. `JOBS=2 make guitest` works too |

Two things to know:

- **Adding a compiler flag.** `CFLAGS` is assigned with `:=`, so `make CFLAGS=...` on the
  command line replaces every flag the kernel needs. Put an extra flag into `CC` instead.
  CI builds with warnings as errors this way:

  ```sh
  make CC="gcc -Werror"
  ```

- **`make test` expects 3 GiB.** One check looks for about 3 GiB of usable RAM. If you
  change `QEMUFLAGS` for `make test`, keep `-m 3G`.

The smoke test also reads `SMOKE_TIMEOUT` from the environment: how many seconds each step
may take before the test fails (default 60). The GUI tests read `GUITEST_TIMEOUT` (default
30) and choose their own QEMU options, so `QEMUFLAGS` does not change them.

## Running on Linux

```sh
make run
```

QEMU opens a window with the desktop. Click into it to hand the mouse and the keyboard to
Qwerty OS, and press Ctrl+Alt+G to get them back. Keys reach the shell while the Terminal
window is in front.

```sh
make run-term
```

`run-term` passes `-nographic`: there is no window, and the serial port is your terminal.
The desktop still runs on the virtual display, but you only see and use the shell. Quit
with Ctrl+A, then X.

## Running in WSL

Build and test in WSL exactly as on Linux. `make run-term` and `make test` need no display
and work in any WSL terminal.

`make run` opens the QEMU window through WSLg. When that works, nothing else is needed. If
no window appears, run QEMU for Windows instead, as described in the next section.

## Running on Windows

The build itself needs WSL. QEMU for Windows then boots the kernel that WSL built.

1. Install WSL with Ubuntu and the [toolchain](#toolchain):

   ```powershell
   wsl --install -d Ubuntu-24.04
   ```

2. Install [QEMU for Windows](https://www.qemu.org/download/#windows). It goes to
   `C:\Program Files\qemu`, where `run-windows.ps1` looks for it:

   ```powershell
   winget install SoftwareFreedomConservancy.QEMU
   ```

3. Clone the repository on a Windows drive, for example `C:\src\Qwerty-OS`, and build it
   in WSL, where that folder is `/mnt/c/src/Qwerty-OS`. From PowerShell, in one line:

   ```powershell
   wsl -d Ubuntu-24.04 --cd C:\src\Qwerty-OS make
   ```

4. Boot it from PowerShell in the repository folder:

   ```powershell
   .\run-windows.ps1
   ```

The script runs
`qemu-system-i386.exe -kernel build\kernel.elf -initrd build\initrd.tar -m 3G -rtc base=localtime`
with the window title "Qwerty OS" and the [disk image](#the-hard-disk), which it makes if
there is none. If QEMU is installed somewhere else, change `$qemu` at the
top of the script.

Click into the window before you use the keys that open the start menu, the Windows key and
Ctrl+Esc. Windows opens its own Start menu on both, unless QEMU has grabbed the keyboard. A
click into the window grabs it together with the mouse, and the title bar then says how to
let go of both: Ctrl+Alt+G. Typing works without the grab, as long as the window has the
focus.

## Initial files

What is in the folder `initrd/` is in `/` when Qwerty OS starts. To add a file, put it there and
build again. The [programs](architecture/programs.md) that `PROGRAMS` in the `Makefile` names are in
`/bin`. `make` puts both together in `build/initrd` and packs that into `build/initrd.tar`, and
`make run`, `make run-term`, `run-windows.ps1` and the ISO all load the archive with the kernel. How
the kernel unpacks it is in [File systems](architecture/filesystem.md#initial-files).

- **Same input, same bytes.** The archive is sorted by name and has a fixed owner, mode and time.
  So it does not matter who builds it, when, or whether the checkout is on a Windows drive, where
  every file looks executable. Only another compiler gives other programs.
- **What fits.** Files and directories; links are left out. A path has at most 255 bytes, and at
  most 100 of them in the last name; with a longer one `tar` and so `make` fails. The files take
  memory while Qwerty OS runs, at least 4 KiB each.
- **Another archive.** Make one with `tar --format=ustar -cf my.tar -C folder .` and start QEMU
  with `-initrd my.tar`. QEMU cuts that path at a space or a comma. Without `-initrd` the kernel
  starts with an empty `/`.

The smoke test checks that the files in `initrd/` are plain ASCII with lines under 80 characters,
which is what the Terminal can show.

## The hard disk

`make run`, `make run-term`, `make run-iso` and `run-windows.ps1` attach the same hard disk, the
file `disk.img` in the repository folder. The first of them to run makes it, with 512 MiB, and
Qwerty OS formats it as FAT32 when it starts. In Qwerty OS it is the directory `/disk`. After that
it keeps its contents. No make target changes its size, replaces it or deletes it, `make clean`
included, and git ignores it. The shell's `disks` command shows it.

Qwerty OS formats only such a new image. The scripts mark it with a line of text in its first
sector, `QWERTY OS NEW DISK: FORMAT ME AS FAT32`, and the kernel never formats a disk without it
([Formatting](architecture/fat32.md#formatting)). If `disks` says that there is no FAT32 volume on
your `disk.img`, rename the file and start again: you get a new one. Do not delete the old one
unless you know that it is blank, because a disk with files whose first sector is damaged gives the
same message.

- **Closing the window is safe** for what is saved: it is in the image as soon as the command is
  done. But it ends the session at once, like pulling the plug, and nothing asks about unsaved
  text. Save it first, or leave with the shell's `halt`, which names it instead of going on.
- **Keep a copy.** Your files are in this one file. Close QEMU and copy it to
  back it up. `git clean -x` deletes ignored files, this one too, and so does deleting the
  repository folder. Each clone and each git worktree has a disk of its own.
- **Another disk.** `make run DISK=other.img` uses another file and makes it if there is none;
  add `DISK_SIZE=2G` for another size, at least 33M. `make run DISK=` runs without a disk. To start
  over with an empty disk, rename `disk.img` yourself, or delete it if you need nothing on it.
- **One QEMU at a time.** Two virtual machines that write to one disk destroy its contents. On
  Linux, QEMU locks the image, and the second one stops with `Failed to get "write" lock`. QEMU
  for Windows has no such lock, so `run-windows.ps1` checks that nothing else has the image open
  before it starts, in Windows or in WSL. For the other way round it keeps the file
  `disk.img.lock` open while QEMU runs, and `make run` in WSL stops when it cannot open that file.
  Windows removes it at the end. One that is left over after a power cut does no harm. If you start
  QEMU by hand, nothing checks.
- **Other systems.** The image is raw: byte for byte what is on the disk, a FAT32 volume without
  a partition table. On Linux, `sudo mount -o loop disk.img /mnt` opens it, and with
  [mtools](https://www.gnu.org/software/mtools/) `mdir -i disk.img ::` works without root. On
  Windows, 7-Zip opens it to copy files out. Close QEMU first. It takes up to 512 MiB on your
  drive.

`make test` and `make guitest` never use it. They make disks of their own in a temporary folder.

## Bootable ISO

```sh
sudo apt install grub-pc-bin grub-common xorriso mtools
make iso
```

`make iso` copies the kernel to `build/iso/boot/kernel.elf` and the archive with the initial
files to `build/iso/boot/initrd.tar`, writes a `grub.cfg` that boots them immediately with GRUB's
`multiboot` and `module` commands, and packs everything with `grub-mkrescue` into
`build/qwerty-os.iso`. GRUB loads the kernel through Multiboot, like QEMU's `-kernel`
option; the System window then shows GRUB as the boot loader. To try the image in QEMU, with
the [hard disk](#the-hard-disk) attached:

```sh
make run-iso
```

It passes `-boot d`, so QEMU starts from the CD. Without that the BIOS tries the hard disk first.

Every release also has the ISO attached; see [Releasing](releasing.md).

Boot the ISO in BIOS (legacy) mode, not UEFI: the kernel starts on the VGA text screen that
the BIOS sets up. Outside QEMU, mind the
[limits](../README.md#limits): the desktop needs a Bochs-compatible display adapter, which
real PCs do not have, so on real hardware Qwerty OS stays in text mode with the shell. The
kernel also looks for VirtualBox's display adapter, but only QEMU is tested. Booting real
hardware is planned for v1.0.0.

## Troubleshooting

### `make run` in WSL opens no window

WSLg did not show QEMU's window. Use [QEMU for Windows](#running-on-windows) with
`run-windows.ps1`, or `make run-term` for the shell alone.

### The mouse does not move, or the pointer is in the wrong place

Qwerty OS reads a PS/2 mouse, which reports movement, not positions. The pointer on the
desktop only follows your mouse after QEMU has captured it: click into the window. Press
Ctrl+Alt+G to release the mouse again. Absolute pointing devices such as
`-device usb-tablet` do not work: there is no USB driver.

### Typing does nothing

Keys go to the shell only while the Terminal window is in front. Click it, or its taskbar
button. Also make sure QEMU's window has the keyboard focus on your host.

### The Windows key opens the Start menu of Windows

QEMU for Windows has not grabbed the keyboard, so Windows takes the key, and Ctrl+Esc too.
Click into QEMU's window and press the key again. Ctrl+Alt+G lets go of the keyboard and the
mouse.

With `make run` in WSL, QEMU is a Linux program in a window that Windows shows. Whether the
two shortcuts reach it after a click has not been tried. Use
[QEMU for Windows](#running-on-windows) with `run-windows.ps1` for them.

### `make: warning: Clock skew detected` in WSL

The WSL clock has fallen behind the Windows clock, which stamps the files on the Windows
drive, so make sees files from the future. This happens after the PC sleeps or hibernates.
Fix the clock in one of two ways:

```powershell
wsl --shutdown     # in PowerShell: WSL starts again with the right time
```

```sh
sudo hwclock -s    # in WSL: set the clock from the hardware clock
```

Then rebuild from scratch, so no stale object is left: `make clean && make`.

### The desktop does not appear, only text

The serial log or the screen says `No Bochs/QEMU display adapter found, staying in text
mode.` QEMU's default display adapter (`-vga std`) is the Bochs-compatible one. Remove any
other `-vga` or `-device` display option from `QEMUFLAGS`.

If it says `Display adapter found, but setting up graphics failed` instead, the adapter is
there but the kernel could not map its framebuffer, get the 3 MiB back buffer from the
heap, or switch the mode. `vm` shows what is mapped.

### The desktop is too large for the monitor

Wait: a new resolution goes away after 15 seconds unless you choose Keep. If it was kept, on this
monitor or on another one, close QEMU and start it again; if the desktop is still too large then,
type the two lines from [Saved settings](architecture/apps.md#saved-settings) without seeing them.

### The clock shows the wrong time

QEMU keeps the virtual clock in UTC unless it gets `-rtc base=localtime`. The default
`QEMUFLAGS` and `run-windows.ps1` pass it; keep it when you override `QEMUFLAGS`.

### `run-windows.ps1` does not start

- `No ...\build\kernel.elf or ...\build\initrd.tar yet`: build in WSL first (`make`).
- `running scripts is disabled on this system`: PowerShell's execution policy blocks
  scripts. Run it once without changing the policy:

  ```powershell
  powershell -ExecutionPolicy Bypass -File .\run-windows.ps1
  ```

- The QEMU path is wrong: see [Running on Windows](#running-on-windows).

### `make iso` fails

- `grub-mkrescue: not found`, or a message about a missing `xorriso`: install the ISO
  packages.
- `mformat invocation failed`: the host also has EFI GRUB modules (for example
  `grub-efi-amd64-bin`), and `grub-mkrescue` needs `mtools` to build the EFI part of the
  image.

```sh
sudo apt install grub-pc-bin grub-common xorriso mtools
```

### The Terminal does not answer

A command is still running: the Terminal's title bar has its name, as in `Terminal: cp`. What you
type shows and runs when the command is over. Ctrl+C throws away what you typed, but a command
cannot be stopped yet.
