# Test harness

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

There are three suites: the smoke test (`make test`) checks the shell's output over the serial
port, the [GUI tests](#gui-tests) (`make guitest`) check what is on the screen, and the
[host tests](#host-tests) (`make hosttest`) run kernel code without the kernel.

## Smoke test

`make test` runs `tests/smoke-test.sh` with the `QEMU` and `QEMUFLAGS` from the Makefile.
Because the console is mirrored to COM1 and serial input always reaches the shell, the whole
system can be tested without a display:

1. Boot QEMU with `-display none -serial stdio -no-reboot`. The display adapter still
   exists, so the kernel takes the GUI path and the test covers it.
2. Type commands into the serial port through a FIFO, and wait for the `> ` prompt before
   each one. The kernel clears the UART FIFO when it sets up COM1, so nothing is typed before
   the first prompt.
3. Run `help`, `echo`, `mem`, `vm`, `free`, `heaptest`, `free` again, `fstest`,
   `fstest shell`, a [session with files](#sessions), `help files`, `uptime`, a bad `color`,
   switches of the theme and the accent, a bad `theme` and `accent`, a switch of the
   wallpaper, a bad `wallpaper`, `clock 12`, `clock 24` and a bad `clock`, `mouse 8`, a bad
   `mouse` and `mouse 5`, `widgets`, `disks`, an unknown command and `halt`, and wait for
   QEMU to power off.
4. Check the serial log for the version, the init and graphics messages, each command's
   output, about 3 GiB of usable RAM below 4 GiB and none above (the test expects
   `-m 3G`) and the memory map entry at 1 MiB, and that there was no kernel panic. The
   `Page frames:` line must report a passed allocator self-test and a frame total within
   1 MiB below the usable RAM that `mem` reports, with between 512 KiB and 64 MiB of it in
   use at boot. The heap must report a passed self-test at `0xc0000000`. `vm` must report
   `CR0.PG = 1` and the expected map: the first page unmapped, RAM up to `0xc0000000`, the
   heap's pages from there, nothing up to the framebuffer, the framebuffer's 4 MiB, and
   nothing above it. `heaptest` must print `heaptest: passed`. Both `free` outputs must
   agree with the boot line: the same total, reserved and allocated adding up to used and
   used and free to the total, in KiB and in MiB, reserved at most 128 KiB below what was
   in use at boot, free 2 to 16 MiB below what was free then (the desktop's back buffer),
   and the heap's bytes in use and free adding up to its mapped size in whole pages, which
   must fit in the allocated memory. `heaptest` must leave the reserved memory exactly as
   it was, and the heap as it was apart from a short free end, less than 64 KiB, that it
   may trim before it starts: the heap's size must be the one the run started from (A in
   `heaptest: heap grew from A KiB to B KiB`), its bytes in use and allocations as before,
   and its free bytes lower by just what was trimmed. It may keep allocated frames only as
   page tables, one for each 4 MiB span the heap grew into (the heap starts on a 4 MiB
   boundary), and free must drop by just as much, after the trimmed pages came back.
   `wallpaper`, `clock` and `mouse` must not say that the desktop is missing. `disks` must find
   none: QEMU's CD-ROM drive is not a disk. `clock` must
   print the time from the RTC in the new format: an hour from 1 to 12 with AM or PM, then
   an hour from 00 to 23 without. `fstest` and `fstest shell` must print `fstest: passed`,
   and the `cat` of a binary file in `fstest shell` must print `?` for its control characters.
   Its `cp` to a disk that fails for good must say that an unfinished copy may be left,
   and its `mv` in a directory that is gone must say so.
   The kernel boots without an archive, so `fstest files` must find `/` empty, and there must be
   no message about it.
5. Boot a second time with a 64 KiB Multiboot module of zeros (`-initrd`). The allocator's
   self-test must pass with it, and the free frames must drop by the module's 16 frames (up to 2
   more for its list entry and command line). The kernel must say that the module is not an
   archive. Then run `crash` and check for the divide-by-zero panic screen.
6. Boot a third time with `-action reboot=reset`, which overrides `-no-reboot`, and run
   `reboot`. The kernel must start again and reach the shell prompt; a power-off or a crash
   would end QEMU instead. This machine has two new disks. The kernel must format the first and
   leave the second as it is, byte for byte, in both starts. A directory made on the first must be
   there after `reboot`, and the number of free clusters must be back in FSInfo.
7. Boot a fourth time on a PC without ACPI (`-machine pc,acpi=off`), with the clock 30
   seconds after midnight (`-rtc base=2026-01-01T00:00:30`), and run `clock 12` and `halt`.
   `clock` must show the time as `12:0x:xx AM`. `halt` must print that it is safe to turn
   off the computer, and QEMU must still be running afterwards.
8. Boot a fifth time with `-m 4G`, which puts 1 GiB above 4 GiB, and run `mem` and `free`.
   The boot line and `mem` must show that 1 GiB on a line of its own, about 3 GiB below
   4 GiB, and the memory map entry above 4 GiB. The `Page frames:` line and `free` must pass
   the same checks as in the first boot, so they count only the RAM below 4 GiB. Then run
   `crash null`. It must end in the page-fault panic with
   `Address 0x00000000: page not present, read, kernel mode` and `cr2=00000000`. If the
   first page were mapped, the command would say so and return, and the checks would fail.
9. Boot a sixth time and run `crash heap`, which frees a block twice. It must end in the
   panic `Kernel heap: double free` with the `kfree(...)` line naming the block and the
   caller's address. If the heap missed it, the command would say so and return.
10. Boot a seventh time with `-m 16M` and run `heaptest oom` and `fstest oom`. The heap must
    start at `0x01000000`, right above RAM, and the out-of-memory test must pass: failed
    allocations give their frames back, and filling and freeing the heap leaves it as it
    was. The same must hold for files that fill the memory
    ([File systems](filesystem.md#tests)).
11. Boot an eighth time with `-m 4M`, where the RAM map has no 4 MiB page, and run `vm`,
    `free`, `heaptest oom`, `wallpaper dusk`, `clock 12` and `mouse 8`. The paging
    self-test must pass and the heap must start at `0x00400000`. The back buffer does not
    fit, so the kernel must say that setting up graphics failed and start the shell in text
    mode. `vm` must show 4 KiB pages right above the first 4 MiB, where the heap is, not a
    4 MiB page of RAM. `free`
    must show as much free as the `Page frames:` line did, so the failed back buffer gave
    back every frame it took. Then `heaptest oom` must pass. The heap has the short free end
    that the root file system leaves of its first 64 KiB, so this checks that the test trims
    the heap before it compares the heap (#81). Last, `wallpaper`, `clock` and `mouse` must
    say that they apply to the desktop only, and `widgets` that the desktop is not running.
12. Boot a ninth time with `build/initrd.tar`, and run `fstest`, `fstest files` and `free`. The
    files in `/` must be those of the folder `initrd/`, with the same `cksum`, and nothing about
    them may be printed at boot. As much memory must be reserved as without the archive. The
    files must be plain ASCII with lines under 80 characters.
13. Boot a tenth time with an archive made to do harm: a name that starts with `/`, one with
    `..`, a file inside a file, a link, a pax header, an entry of an unusual type, a path of 255
    bytes, and a header with a wrong checksum. The good files before that header must be in `/`
    and nothing else. The first five bad entries must have their lines and all of them must be
    counted, and the desktop must start.
14. Boot an eleventh time with an archive cut off in its last file, and with a display adapter
    that the desktop cannot use (`-vga cirrus`). The files before the cut must be there in text
    mode, and no part of the last one.
15. Boot a twelfth time with `-m 7M` and an archive with more files than fit. Those that the
    kernel says it unpacked must be there and whole, no others, and the desktop must start.
16. Boot a thirteenth time with `-m 5500K` and an archive of 1 MiB, so that the desktop fits only
    once the archive is gone from memory. It must start. The archive has two names twice: the
    second `twice` must replace the first, and the second `note`, which does not fit, must
    leave the first as it was.
17. Boot a fourteenth time with the same archive and `-m 4M`, too little for the desktop. All the
    files must be there in text mode, the second `note` too.
18. Boot a fifteenth time with two modules, of which the second is the archive. Its files must be
    there, and only the first module's 64 KiB may stay reserved.
19. Boot a sixteenth time with three disks and a CD. `disks` must list the disks and not the CD
    drive. [`disktest`](shell.md#disk-commands) writes to two of them. The images must then hold
    what the kernel says it wrote, compared with the same pattern made by the test script, and
    nothing else may have changed in the smaller one. The larger one has 9 GiB, in a sparse
    file, so that its last sector numbers need more than 24 bits, which the drive gets in a
    separate register. The third disk is not a test disk: `disktest` must read it and refuse to
    write to it.
20. Boot a seventeenth time, a new virtual machine with the same two disks, and read back what the
    sixteenth boot wrote.
21. Boot an eighteenth time with a [new disk](fat32.md#formatting) and one of zeros, and the
    initial files. The new one must be formatted and mounted at `/disk`, and the other one must
    not change. Run `fstest /disk` and a session with files on the disk, where upper and lower
    case are the same, and `halt`. `tests/host/fat32_image.py`, a reader that shares no code with
    the kernel, must find nothing wrong with the volume and the right contents in every file. So
    must `fsck.fat` and `mcopy`; if they are not installed, the script says that it skips them.
22. Boot a nineteenth time with the same disk, start `fstest /disk` and kill QEMU in the middle of
    it. The volume must be sound.
23. Boot a twentieth time. The files of the eighteenth boot must be there. `fstest /disk` must
    refuse to start because of what is left of the last one, and pass after
    `rm -r /disk/fstest`.
24. Boot a twenty-first time with a disk that `fat32_image.py` made, with a partition and with
    files in pieces, and with an archive that has a directory `disk`. The files on the disk must
    be in `/disk`, those of the archive must not, and the image must not change at all.
25. Boot once with four disks that fail: QEMU's `blkdebug` makes a read, a write and
    a flush return an error (the first of these disks has a file system, away from the bad
    sector), and a `null-co` disk takes 12 seconds for each read, longer than the
    driver waits. Each must end in the right error, and the other disk on the slow one's channel
    must still work after the reset. What was written to the disk whose flush fails must be in
    the image after QEMU was stopped. Because of the wait this boot runs in the background,
    beside all the others, with a temporary folder of its own; the script prints its checks at
    the end, and stops it when it fails or is stopped itself.

The test disks are in the script's temporary folder; `disk.img` is never used.

`make iso-test` boots the CD image instead, with the same script (`--iso`). GRUB must start the
kernel and load the archive: `fstest files` must show the files of `initrd/` there too.

### Sessions

The commands for files are tested with a transcript, `file_session` in the script: lines that
start with `> ` are typed, and the lines between them are what the shell must answer, exactly.
Lines that start with `#` are comments. `session` types all commands at once, so that a long
transcript takes little time; QEMU hands them to the kernel's UART as fast as it reads. On a
difference the test prints the `diff`. To test a new command this way, add lines to the
transcript.

### Timeouts and CI

Each wait gives up after `SMOKE_TIMEOUT` seconds (default 60) or as soon as QEMU exits. On a
failure the script prints the serial log and exits with status 1. CI runs both on
every pull request, after building with `-Werror`; see [Building and running](../building.md).

## GUI tests

`make guitest` runs `tests/gui/guitest.py` (Python 3, standard library only). It checks the
desktop as a user sees it: it boots the kernel in QEMU without a display, drives it with real
input and compares screenshots pixel by pixel with the PNGs in `tests/gui/reference/`.

- **Kernel.** The tests boot their own kernel, `build/guitest/kernel.elf`, built with the
  version `0.0.0`: the version is on the desktop, and a release must not change the
  screenshots. QEMU loads a copy of it from the run's temporary directory and opens nothing in
  the checkout. In WSL the checkout is usually on the Windows drive, and killing QEMUs while
  they read from there, as Ctrl+C does, can hang the drive for everything in WSL.
- **Parallel runs.** Each scenario has a QEMU of its own, and several run at the same time: two
  per CPU, at most 8, or as many as `JOBS` says (`JOBS=2 make guitest`). They mostly wait, so
  the CPUs have room for more than one each. The scenarios with the most checks start first, so
  that no long one runs alone at the end. The runner prints each scenario in one piece, in the
  order they started, with its time. Ctrl+C, SIGTERM and SIGHUP stop every QEMU and delete the
  temporary directory.
- **Input.** Over QMP, QEMU's monitor protocol on a Unix socket, the runner sends the monitor
  commands `mouse_move`, `mouse_button` and `sendkey`, which reach the kernel as PS/2 input.
  Mouse moves go in steps of at most 100 pixels, because QEMU puts at most 127 into a PS/2
  packet and keeps the rest until its queue has room. The first move pushes the pointer into
  the top left corner, where the kernel stops it, so the runner knows where it is. That
  takes the default mouse speed, 5, at which the pointer moves one pixel per count. Lines
  typed into the serial port reach the shell whichever window has the focus.
- **Screenshots.** QMP's `screendump` writes the screen as a PPM file. A check takes one every
  50 ms and passes once the screen has matched its reference outside the masks for 1.2
  seconds (`HOLD`). That is longer than a tick of the clock, so a repaint that comes with the
  next second, such as the System window's, cannot undo the match unseen. A check fails once
  the screen has stayed the same for 3 seconds without a match, or after `GUITEST_TIMEOUT`
  seconds (default 30).
- **Determinism.** QEMU runs with `-m 3G -rtc base=2026-01-01T12:00:00,clock=vm`, so the clock
  starts at 12:00:00 in every run. Masks hide the text that still differs from run to run, or
  with the size of the kernel image; every other pixel must match exactly. They are listed
  in `tests/gui/scenarios.py`, those in a window from the corner where the kernel opens it:

  | Mask | Covers |
  | --- | --- |
  | `TASKBAR_CLOCK` | The minutes and seconds of the taskbar clock |
  | `TASKBAR_CLOCK_12H` | The same with the 12-hour clock, 24 pixels to the left; `DESKTOP_12H` has it instead of `TASKBAR_CLOCK` |
  | `SHELL_CLOCK_LINES` | The minutes and seconds of the time that the shell's `clock` command prints, in the rows where `settings-shell` has it |
  | `SYSTEM_UPTIME`, `SYSTEM_CLOCK` | The minutes and seconds of the System window's `Uptime` and `Clock` |
  | `SYSTEM_MEMORY` | The System window's `Used` and `Free` figures |
  | `TERMINAL_FREE_FRAMES` | The free frames on the boot log's `Page frames:` line |
  | `PANIC_REGISTERS` | The three register lines of the panic screen |

- **Failures.** For each failed check the runner prints how many pixels differ and their
  bounding box, and writes `NAME.expected.png`, `NAME.actual.png` and `NAME.diff.png` to
  `build/guitest/images/`. The diff shows the expected screen dimmed, the masks hatched in
  blue, the changed pixels in magenta and a yellow frame around them. The end of the output
  lists all failures again. When the CI job fails, it uploads these images as an artifact.

Each scenario in `tests/gui/scenarios.py` boots the kernel once and runs its steps: `click`,
`double_click` (two clicks about 0.1 seconds apart), `drag`, `press` and `release` (the
left button held down and let go), `move` (without a button it hovers), `keys` (text,
through `sendkey`), `key` (keys by their `sendkey` names, such as `tab`, `shift-tab` or
`left`), `serial`, `nudge`, and `check("name")`, which compares the screen with
`reference/name.png`. `serial(line, until=text)` waits for the command's output before the
next step, so that keys sent next reach the window the command opened, not the one that had
the focus before. `nudge(dx, dy)` moves the mouse by dx, dy counts at another mouse speed:
the pointer goes as far as the speed takes it, and the runner forgets where it is, so the
scenario sets the speed back with `mouse 5` before it moves the mouse otherwise.
`scenarios.py` also names where the title-bar and taskbar buttons are at boot, the start
menu's rows, and the Settings window's pages and controls.

| Scenario | Checks |
| --- | --- |
| `windows` | `desktop` after boot, `system-focused` after a click on System's title bar, `welcome-closed` after Welcome's close button destroys it, its taskbar button too, `welcome-reopened` after the start menu opens it again, `terminal-dragged` after dragging the Terminal 100 pixels right and 150 down |
| `minimize` | `system-minimized` after System's minimize button, `taskbar-button-hover` with the pointer on its taskbar button, `system-unminimized` after a click on it |
| `maximize` | `welcome-maximized` and `welcome-unmaximized` after Welcome's maximize and restore buttons; `welcome-maximized-by-double-click` and `welcome-unmaximized-by-double-click` after double clicks on its title bar |
| `resize` | `system-resized-corner` after dragging System's bottom right corner, `welcome-resized-edge` after dragging Welcome's left edge, `welcome-min-size` after dragging Welcome's corner past the minimum size, `system-min-width-left-edge` after dragging System's left edge past the minimum width, `welcome-left-edge-at-screen-edge` after widening Welcome, dragging it right and its left edge to the screen's right edge, where 60 pixels of its title bar stay |
| `left-edge` | `welcome-dragged-left-edge` after widening Welcome and dragging its title bar past the screen's left edge, where 60 pixels of title bar stay beside its buttons; `welcome-resized-left-edge` after widening it again and dragging its bottom right corner past that edge, where its right edge stops at the same place |
| `title-buttons` | `close-hover` with the pointer on the close button of a window without the focus, `minimize-hover` on the focused Terminal's minimize button, `maximize-pressed` while System's maximize button is held down, `maximize-released-elsewhere` after letting go away from it, which does nothing |
| `terminal-close` | `terminal-closed` after the Terminal's close button hides it and its taskbar button goes, `terminal-reopened` after the start menu shows it again |
| `start-menu` | `start-hover` and `start-pressed`, the start button under the pointer and held down; `start-menu`, the menu open after the release; `start-menu-hover` with a row under the pointer; `start-menu-closed` after a click on Welcome's close button, which only closes the menu; `start-menu-launched` after Widgets is clicked in the menu, `start-menu-app-closed` after its close button, `start-menu-relaunched` after the menu opens it again |
| `start-menu-keys` | `start-menu-keys` after Down twice in the open menu; `start-menu-escape` after Escape; `start-menu-enter` after End, Up, Up and Enter, which raise Welcome; `start-menu-dark`, the menu in the dark theme after Home |
| `start-menu-shortcut` | Without the mouse: `start-menu-shortcut`, the menu opened with the Windows key, with the first row selected, after the Windows key with Down, which does not open it; `start-menu-shortcut-closed` after the other Windows key: the desktop as after boot; `start-menu-shortcut-launched` after Ctrl+Esc, Down three times and Enter, which open Widgets, "hi" typed into its text field, and the menu opened and closed over it with Ctrl+Esc and with Escape; `start-menu-shortcut-terminal` after the Windows key and Enter, which raise the Terminal, and `theme dark` typed there |
| `start-menu-shortcut-drag` | `start-menu-shortcut-drag`, the menu opened with the Windows key while the Terminal is dragged by its title bar, after the pointer went on to the menu's System row and the button was let go there: the Terminal stays where the drag had it, and nothing is launched; `start-menu-shortcut-drag-ended` after the Windows key closes the menu and the pointer moves on, which does not take the drag up again |
| `start-menu-launch-hover` | `start-menu-launch-hover`, the Terminal launched from the menu after it was dragged so that its minimize button is on the menu's Terminal row, and minimized: the button comes up under the pointer and is hovered at once, without another move |
| `dark` | `theme-dark`, after typing `theme dark` on the keyboard, and `theme-dark-hover` with the pointer on System's minimize button |
| `accent` | `accent-orange`, after typing `accent orange` into the serial port |
| `wallpaper` | `wallpaper-dusk`, `wallpaper-lagoon` and `wallpaper-blueprint` after choosing each with `wallpaper` over the serial port; then, after `theme dark`, `wallpaper-blueprint-dark`, `wallpaper-pegboard-dark` and `wallpaper-slate-dark`; last `wallpaper-blueprint-dragged`, after dragging the Terminal 37 pixels right and 23 down over blueprint, so the uncovered strips are repainted in parts and must line up with the grid |
| `widgets-mouse` | `widgets`, the Widgets window as the `widgets` command opens it; `widgets-mouse` after a click on a radio option, a segment, a checkbox's box and another's text, and a drag of the slider; `widgets-pressed` with OK held down; `widgets-released-outside` after moving off OK and letting go, which is not a click; `widgets-disabled` after "Disable controls"; `widgets-disabled-dark` in the dark theme; `widgets-pressed-dark` with Cancel held down, after enabling the controls again; `widgets-clicked-dark` after letting go of it |
| `widgets-keys` | `widgets-focus-ok` after Tab; `widgets-focus-slider` after Shift+Tab, which goes round to the last widget, four more back to the slider, Right twice and End; `widgets-keys` after Shift+Tab and an arrow on the segmented control and on the radio group, and Space on a checkbox; `widgets-enter` after Enter on that checkbox, which clicks OK, the primary button; `widgets-keys-dark` in the dark theme |
| `widgets-text` | `widgets-text-focused` right after a click on the empty text field, with its caret and border; `widgets-text-typed` after typing, a space included; `widgets-text-edited` after Left, Backspace, typing in the middle, Home, Delete and a capital; `widgets-text-clicked` after a click between two characters and typing there; `widgets-text-full` after End and typing past the field's width and its 40 characters, so it scrolls and drops the rest; `widgets-text-home-dark` after Home, which scrolls back, and the dark theme; `widgets-text-submitted-dark` after End and Enter, which submits, and the gallery empties the buffer behind the field's back; `widgets-text-retyped-dark` after Backspace and typing, with the field's caret still at the old end |
| `widgets-list` | `widgets-list-clicked` after a click on a row, with the pointer on another; `widgets-list-keys` after Down past the last row, which scrolls; `widgets-list-paged` after End, Up and a click on the track above the thumb, which pages up and leaves the selection out of view, with the pointer on the thumb; `widgets-list-dragging` with the thumb dragged; `widgets-list-scrolled-back` after Down, which scrolls the selection back into view; `widgets-scrollbar-paged` after two clicks on the standalone scrollbar's track; `widgets-scrollbar-dragged` after dragging its thumb; `widgets-scrollbar-keys-dark` after Down, End and Down, in the dark theme |
| `widgets-swatches` | `widgets-swatch-clicked` after a click on a swatch, with the pointer on another; `widgets-swatch-pressed` with a third held down; `widgets-swatch-keys` after letting go of it elsewhere, which chooses nothing, and Right; `widgets-swatch-keys-dark` after End, Right, which stops at the end, and Left, in the dark theme |
| `settings-mouse` | `settings`, the Settings window as the start menu opens it; `settings-dark` after a click on Dark; `settings-purple` after a click on the purple swatch, with its name beside the swatches; `settings-wallpaper` after a click on the Wallpaper page and on lagoon, with the desktop and the preview; `settings-clock-12h` after the Clock page and 12-hour, with the taskbar's clock and the System window's in the 12-hour format; `settings-speed` after the Mouse page and a click on the slider, which sets the speed to 8 |
| `settings-keys` | `settings-keys-pages` after End and Enter in the start menu, which open Settings, Tab and Down on the list of pages; `settings-keys-wallpaper` after Tab and Down three times on the wallpapers; `settings-keys-appearance-dark` after Shift+Tab and Up back to Appearance, Tab and Right on the theme, Tab, End and Left on the swatches; `settings-keys-clock` after the Clock page and Right on the format; `settings-keys-speed` after the Mouse page and End on the slider: speed 10; `settings-pointer-fast` after two nudges of 100 counts right and up, which move the pointer 400 pixels each way; `settings-pointer-slow` after `mouse 1` over the serial port, which the slider follows, and a nudge of 25 counts, which moves it 5 pixels |
| `settings-shell` | `settings-shell-appearance` after `theme dark` and `accent green` over the serial port while Settings is open; `settings-shell-wallpaper` after the Wallpaper page and `wallpaper pegboard`; `settings-shell-speed` after the Mouse page and `mouse 8`; `settings-shell-clock-12h` after the Clock page and `clock 12`; `settings-shell-clock-24h` after `clock 24`; `settings-closed` after the window is closed on its Wallpaper page and `wallpaper dusk`, which would repaint the preview through the freed window if the window's listeners stayed |
| `panic` | `panic-page-fault`, the panic screen after `crash null` with the start menu open, which the panic closes |
| `panic-taskbar` | `panic-taskbar-hover-cleared`, the panic screen after `crash null` with the pointer on System's taskbar button, which the panic draws without the hover |

**Updating the references.** A change that is meant to look different runs
`make guitest-update`. Each check waits until the screen has stayed the same for 1.5 seconds,
longer than a check holds its match. A screenshot that differs from its reference outside the
masks becomes the new reference: the runner prints how many pixels changed, and where, and
writes `NAME.diff.png`. A new reference is compared with the scenario's check before it, so a
screen the input did not change stands out. Copies with the masks in red go to
`build/guitest/images/NAME.masks.png`. Look at the new PNGs, check that the masks still cover
the right text, and commit the PNGs with the change; the pull request shows them as changed
images. A reference that no check uses fails `make guitest`, and `make guitest-update`
deletes it; other files in `reference/` stay.

**Adding a scenario.** Add an entry to `SCENARIOS` in `tests/gui/scenarios.py`, run
`make guitest-update SCENARIOS=<name>` and commit its references. `SCENARIOS` also limits
`make guitest` to the scenarios it names. Check names are lower case: `a-z`, `0-9` and `-`.
Every scenario needs a check, and each check is a step of its own. Scenarios run at the same
time, so none may depend on another.
If a window opens elsewhere, change its corner (`TERMINAL_AT`, `SYSTEM_AT`), and its masks
move with it. If a step moves a window, pass its masks moved with it, as `terminal-dragged`
does with `TERMINAL_FREE_FRAMES.moved(100, 150)`. The runner moves the mouse in PS/2 counts
and assumes that the pointer moves 1:1, the default mouse speed; a scenario that changes the
speed moves the mouse with `nudge` until it sets the speed back.

## Host tests

`make hosttest` compiles kernel code for the machine it is built on and runs it there, for what
QEMU cannot show. It takes about ten seconds and needs only `gcc` and Python. The code is
compiled with the address and undefined behavior sanitizers. `tests/host/include/` has the
headers that take the place of the kernel's own: port access goes to the test instead of to the
hardware.

### IDE disks

`tests/host/ata_test.c` runs `drivers/ata.c` and `drivers/block.c`
with a simulated IDE channel and two drives that have a clock of their own, so a drive can take
a minute to answer without anyone waiting for it. The drives are slow at boot, slow to come back
from a reset, idle but not ready for a command yet, still have data from before the boot, stop
for good or are unplugged, and have sectors that cannot be read or written, reported in the middle
of a transfer with and without the offer to go on. In every case a call that returns 0 must have
done its work on the right drive, a disk must be registered with its own name and size, and every
call and the search at boot must end in time. Each test runs 40 times with other random numbers,
always the same 40. A failed check prints the seed and the line.

### FAT32

`tests/host/fat32_test.py` loads the [FAT32 driver](fat32.md) and the VFS as a library
(`fat32_lib.c`) and gives them a disk in memory. `fat32_image.py` has a reader and a writer of
FAT32 images that share nothing with the driver but the format. The reader is strict: each cluster
must belong to one file, each name must be there once, and nothing may be left over after a call
that returned.

- **Stopping after each write.** The disk records every sector that the driver writes. After each
  of them the test looks at the image as if the machine had been switched off there. The volume
  must be sound, and the file that was changed must be as before or as after; every other file
  must be as it was. For a part of these images a second copy of the driver mounts the disk, adds
  a file and must find everything else in place. This runs for random calls, compared with a model,
  for a file whose clusters are all over the disk, and for entries at each place in a sector.
- **Power cuts.** The disk also records the flushes. After a power cut any of the sectors since the
  last one can be missing, in any combination. Tests build such images for formatting, for the
  first change of a session and for renames. The first sector of a new volume may only be there if
  all others are, the number of free clusters must be "unknown" if anything has changed, and a
  rename must be finished by the next session or not have begun.
- **Renames.** After each sector a file that moves must have its old name, its new one or both, and
  a file that is replaced must have its complete old contents or the complete new ones. The next
  session must finish the rename, also when the number of free clusters was changed in between.
  Before that session, another system removes the file under each of its names, or shortens it and
  writes to it. No name may then lead to clusters that are free, and an empty file that got the
  place of a removed name must stay. A record with an impossible number or a wrong sum must change
  nothing.
- **A disk that fails.** Each read, write and flush fails in turn, once or for good, and so does
  each allocation. The files must be intact, and what the driver shows must be what is on the disk.
  After an error in a FAT the volume must be read-only.
- **Damaged disks.** 1,200 images with random damage where it hurts, and chains and directories
  that lead into themselves. Every call must return, and none may go past the end of the disk. A
  file whose entry and chain are not damaged must have its contents before and after the calls. A
  file whose chain is broken or too short must not be removed or replaced, and none of its
  clusters freed. Entries with a first cluster that the volume does not have: whatever is done
  with such a file, no other one may change. The functions for the FAT get such numbers directly,
  too. Directories with two entries, and directories whose chains meet: what is in them is held
  through one of them and changed through the other.
- **Damaged entries.** 900 small volumes with one to three wrong entries: a first cluster that is
  outside the volume, free or somebody else's, a second entry for a file or directory, a wrong size
  or type, a chain that leads elsewhere. Random calls then open, write, move and remove what is
  damaged, and make new files beside it. A call may fail, but after each of them everything that has
  no cluster in common with the damage must be the same, byte for byte: its entry, its chain in both
  FATs and its contents. New files must keep their contents, too, unless they got a cluster that
  something damaged leads to. The test counts those and fails if they are more than a fifth.
- **Never formatted.** 48 disks that are almost new, among them zeros, a mark with one byte
  changed, and a mark with something behind it. The driver must not write a single sector to any of
  them. Formatting must write the first sector last, and when it is stopped before that, the next
  try must give the same volume as one that was never stopped.
- **Tools of others.** `fsck.fat` checks volumes that the driver made and changed, mtools read
  the files in them, apart from names with an emoji, and the driver reads and changes a volume of
  `mkfs.fat`. Without dosfstools and mtools this test says that it was skipped. CI has both.

At most three tests run at the same time (`JOBS`). Words after the library's name choose tests:
`python3 tests/host/fat32_test.py build/hosttest/fat32.so names`.

### The disk image

`tests/host/make_disk_test.sh` checks `tools/make-disk.sh` and `run-windows.ps1`. A new image gets
the mark that lets the kernel format it. An image that exists must stay as it is, byte for byte,
one of zeros too, and the scripts must not read it: one has 1 TiB, in a sparse file. The mark must
be the same in the kernel and in both scripts. `run-windows.ps1` runs in PowerShell, without its
QEMU; if there is no `pwsh`, the test says that it skips it. CI has it.
