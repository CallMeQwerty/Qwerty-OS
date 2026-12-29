# Test harness

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

There are three suites: the smoke test (`make test`) checks the shell's output over the serial
port, the [GUI tests](#gui-tests) (`make guitest`) check what is on the screen, and the
[host tests](#host-tests) (`make hosttest`) run kernel code, and programs, without the kernel.

## Smoke test

`make test` runs `tests/smoke-test.sh` with the `QEMU` and `QEMUFLAGS` from the Makefile.
Because the console is mirrored to COM1 and serial input always reaches the shell, the whole
system can be tested without a display:

1. Boot QEMU with `-display none -serial stdio -no-reboot`. The display adapter still
   exists, so the kernel takes the GUI path and the test covers it.
2. Type commands into the serial port through a FIFO, and wait for the `> ` prompt before
   each one. The kernel clears the UART FIFO when it sets up COM1, so nothing is typed before
   the first prompt.
3. Run `help`, `echo`, `mem`, `vm`, `free`, `heaptest`, `free` again, `fstest`, `fstest shell`,
   `threadtest`, `threads`, a [session with files](#sessions), [typing during a
   command](#sessions), `help files`, `uptime`, a bad `color`, switches of the theme and the
   accent, a bad `theme` and `accent`, a switch of the wallpaper, a bad `wallpaper`, `clock 12`,
   `clock 24` and a bad `clock`, `mouse 8`, a bad `mouse` and `mouse 5`, `widgets`, `disks`, an
   unknown command, a bad `halt` and `reboot`, and `halt`, and wait for QEMU to power off.
4. Check the serial log for the version, the init and graphics messages, each command's output,
   about 3 GiB of usable RAM below 4 GiB and none above (the test expects `-m 3G`) and the
   memory map entry at 1 MiB, and that there was no kernel panic. The `Page frames:` line must
   report a passed allocator self-test and a frame total within 1 MiB below the usable RAM that
   `mem` reports, with between 512 KiB and 64 MiB of it in use at boot. The heap must report a
   passed self-test at `0xd0000000`. `vm` must report `CR0.PG = 1` and the expected map:
   nothing up to `0xc0000000` and in the page after it, the first 256 MiB of RAM without the
   boot stack's guard page and with the kernel's code and constants read-only, exactly up to
   the first variable (`nm` finds it), the heap's pages from `0xd0000000` with frames from
   above those 256 MiB, nothing up to the devices at `0xfe800000`, the framebuffer's 3 MiB, and
   above it only the stacks of the threads `idle` and `shell`, with nothing mapped around them.
   `heaptest` must print `heaptest: passed`. Both `free` outputs must agree with the boot line:
   the same total, reserved and allocated adding up to used and used and free to the total, in
   KiB and in MiB, reserved 768 to 896 KiB below what was in use at boot (the kernel's page
   tables take 768), free 2 to 16 MiB below what was free then (the desktop's back buffer), and
   the heap's bytes in use and free adding up to its mapped size in whole pages, which must fit
   in the allocated memory. `heaptest` must leave the reserved memory exactly as it was, and
   the heap as it was apart from a short free end, less than 64 KiB, that it may trim before it
   starts: the heap's size must be the one the run started from (A in `heaptest: heap grew from
   A KiB to B KiB`), its bytes in use and allocations as before, and its free bytes lower by
   just what was trimmed. It may keep no frame, not even for a page table. `wallpaper`, `clock`
   and `mouse` must not say that the desktop is missing. `disks` must find none: QEMU's CD-ROM
   drive is not a disk. `clock` must print the time from the RTC in the new format: an hour
   from 1 to 12 with AM or PM, then an hour from 00 to 23 without. `fstest` and `fstest shell`
   must print `fstest: passed`, and the `cat` of a binary file in `fstest shell` must print `?`
   for its control characters. Its `cp` to a disk that fails for good must say that an
   unfinished copy may be left, its `mv` in a directory that is gone must say so, and its `cp` to
   a name that another file takes meanwhile must say that it already exists.
   `threadtest` must print `threadtest: passed`, and the line of each of its threads must come
   whole. Four of them must have used the same addresses with memory of their own. `threads`
   must list `main`, `idle` and `shell`, and none of the threads of `threadtest`. The kernel
   boots without an archive, so `fstest files` must find `/` empty, and there must be no
   message about it.
5. Boot a second time with a 64 KiB Multiboot module of zeros (`-initrd`). The allocator's
   self-test must pass with it, and the free frames must drop by the module's 16 frames (up to 2
   more for its list entry and command line). The kernel must say that the module is not an
   archive. Then run `crash` and check for the divide-by-zero panic screen.
6. Boot a third time with `-action reboot=reset`, which overrides `-no-reboot`, and run
   `reboot`. The kernel must start again and reach the shell prompt; a power-off or a crash
   would end QEMU instead. This machine has two new disks. The kernel must format the first and
   leave the second as it is, byte for byte, in both starts. A directory made on the first must be
   there after `reboot`, and so must the mouse speed that was set right before it, in
   `/disk/settings.txt`. The number of free clusters must be back in FSInfo.
7. Boot a fourth time on a PC without ACPI (`-machine pc,acpi=off`), with the clock 30
   seconds after midnight (`-rtc base=2026-01-01T00:00:30`), and run `clock 12` and
   `halt now`. `clock` must show the time as `12:0x:xx AM`. `halt now` must print that it is safe
   to turn off the computer, and QEMU must still be running afterwards.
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
    start at `0xd0000000`, and the out-of-memory test must pass: failed
    allocations give their frames back, and filling and freeing the heap leaves it as it
    was. The same must hold for files that fill the memory
    ([File systems](filesystem.md#tests)).
11. Boot an eighth time with `-m 4M`, where the direct map has no 4 MiB page, and run `vm`,
    `free`, `heaptest oom`, `wallpaper dusk`, `clock 12` and `mouse 8`. The paging
    self-test must pass and the heap must start at `0xd0000000`. The back buffer does not
    fit, so the kernel must say that setting up graphics failed and start the shell in text
    mode. `vm` must show nothing between the first 4 MiB of the direct map and the heap. `free`
    must show as much free as the `Page frames:` line did, so the failed back buffer gave
    back every frame it took. Then `heaptest oom` must pass. The heap has the short free end
    that the root file system leaves of its first 64 KiB, so this checks that the test trims
    the heap before it compares the heap (#81). Last, `wallpaper`, `clock` and `mouse` must
    say that they apply to the desktop only, and `widgets` that the desktop is not running.
    `halt` must power off without it, too.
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
    mode, and no part of the last one. On a new disk, `clock 12` must be in `/disk/settings.txt`
    right after the command.
15. Boot a twelfth time with `-m 7M` and an archive with more files than fit. Those that the
    kernel says it unpacked must be there and whole, no others, and the desktop must start.
16. Boot a thirteenth time with `-m 5760K` and an archive of 1 MiB, so that the desktop fits only
    once the archive is gone from memory. It must start. The archive has two names twice: the
    second `twice` must replace the first, and the second `note`, which does not fit, must
    leave the first as it was.
17. Boot a fourteenth time with the same archive and `-m 4352K`, too little for the desktop. All
    the files must be there in text mode, the second `note` too.
18. Boot a fifteenth time with two modules, of which the second is the archive. Its files must be
    there, only the first module's 64 KiB may stay reserved, and `mem` must list both.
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
25. Boot a twenty-second time with [settings](apps.md#saved-settings) that another system wrote:
    `SETTINGS.TXT`, with its own spelling, a line that the kernel does not know and a value that
    makes no sense. The desktop must start with the others. A read-only `settings.new` is in the
    way, so after `accent pink`, `halt` must say why it cannot save, and no file may change.
26. Boot a twenty-third time with the same file and a directory `settings.new`. A change must
    leave the file alone until the directory is gone. Then `halt` must save every change, keep the
    other lines and the file's name, and leave a volume without errors.
27. Boot a twenty-fourth time, and run `crash stack`. It must end in the panic `Stack overflow`
    with the name of the thread, and with `CR2` right below its stack. Without the [task for
    double faults](boot.md#double-faults-and-the-task-state-segments) the PC would reset.
28. Boot a twenty-fifth time, and run `crash full`, an invalid instruction with 900 bytes of stack
    left. That must be the only panic, not followed by a stack overflow.
29. Boot a twenty-sixth time, and run `crash lost`, a push with a stack pointer into the first
    page. It must end in the panic `Double fault`, which must not claim a stack overflow.
30. Boot a twenty-seventh time, and run `crash lock`, which fails in the middle of a `kprintf`. The
    panic must print although the thread holds the console's lock.
31. Boot a twenty-eighth time with RAM up to 3.5 GiB and a display adapter whose framebuffer
    comes right behind it, at `0xE0000000` (`-m 3583M -device VGA,vgamem_mb=256`), as in VirtualBox.
    The heap can get to that address, and the desktop must start all the same.
32. Boot a twenty-ninth time, and run `crash low`, which reads the physical address of the kernel,
    `0x100000`. It must end in the page-fault panic, because nothing is mapped there.
33. Boot a thirtieth time with an archive of 256 MiB, which ends where the kernel cannot read it. It
    must say so and start the desktop without the files, with as much memory reserved as without
    an archive.
34. Boot a thirty-first time with that file as the second module, after the usual archive, whose
    files must be there.
35. Boot a thirty-second time with an archive that ends exactly at 256 MiB, so that no memory is
    left below for page tables. The panic must say how much the modules take.
36. Boot a thirty-third time, and run `crash code`, which writes to a function of the kernel's.
    It must end in the page-fault panic, as a protection violation.
37. Boot once with four disks that fail: QEMU's `blkdebug` makes a read, a write and
    a flush return an error (the first of these disks has a file system, away from the bad
    sector), and a `null-co` disk takes 12 seconds for each read, longer than the
    driver waits. Each must end in the right error, and the other disk on the slow one's channel
    must still work after the reset. What was written to the disk whose flush fails must be in
    the image after QEMU was stopped. Because of the wait this boot runs in the background,
    beside all the others, with a temporary folder of its own; the script prints its checks at
    the end, and stops it when it fails or is stopped itself.

The test disks are in the script's temporary folder; `disk.img` is never used.

`make iso-test` boots the CD image instead, with the same script (`--iso`). GRUB must start the
kernel and load the archive: `fstest files` must show the files of `initrd/` there too. `mem`
must show that GRUB put its own data below 1 MiB and the archive below 16 MiB, where the [kernel
can read them](memory.md#paging).

### Sessions

The commands for files are tested with a transcript, `file_session` in the script: lines that
start with `> ` are typed, and the lines between them are what the shell must answer, exactly.
Lines that start with `#` are comments. `session` types all commands at once, so that a long
transcript takes little time; QEMU hands them to the kernel's UART as fast as it reads. On a
difference the test prints the `diff`. To test a new command this way, add lines to the
transcript.

`typing_session` types while `sleep` runs, on the desktop and in text mode: first five long lines,
more than the shell's queue holds, which must all run afterwards in their order, then a line, Ctrl+C
and another line, of which only the last may run.

### Timeouts and CI

Each wait gives up after `SMOKE_TIMEOUT` seconds (default 60) or as soon as QEMU exits. On a
failure the script prints the serial log and exits with status 1. CI runs both on
every pull request, after building with `-Werror`; see [Building and running](../building.md).

## GUI tests

`make guitest` runs `tests/gui/guitest.py` (Python 3, standard library only). It checks the
desktop as a user sees it: it boots the kernel in QEMU without a display, drives it with real
input and compares parts of the screen pixel by pixel with the PNGs in
`tests/gui/reference/`.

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
  50 ms and passes once its regions have matched their reference outside the masks for 1.2
  seconds (`HOLD`). That is longer than a tick of the clock, so a repaint that comes with the
  next second, such as the System window's, cannot undo the match unseen. A check fails once
  its regions have stayed the same for 3 seconds without a match, or after `GUITEST_TIMEOUT`
  seconds (default 30).
- **Regions.** A check compares only the parts of the screen that show what it tests, so a
  change elsewhere leaves its reference alone. `tests/gui/places.py` has them by name: the
  windows (`TERMINAL`, `WELCOME.title_bar`), the taskbar and its buttons, the start menu and
  its rows. They are where the kernel should put things, not where it did, so a window that
  opens in the wrong place fails. A reference shows its regions one below the other, without
  their place on the screen. A region that is empty, not all on the screen or all masked is an
  error before anything boots. See [Choosing the regions](#choosing-the-regions).
- **Determinism.** QEMU runs with `-m 3G -rtc base=2026-01-01T12:00:00,clock=vm`, so the clock
  starts at 12:00:00 in every run. Masks hide the text that still differs from run to run, or
  with the size of the kernel image; every other pixel of a region must match exactly. A mask
  belongs to a region and moves with it:

  | Region | Its masks cover |
  | --- | --- |
  | `CLOCK`, `TASKBAR` | The minutes and seconds of the taskbar clock |
  | `CLOCK_12H` | The same with the 12-hour clock, 24 pixels to the left |
  | `SYSTEM` | The System window's `Used` and `Free` figures, and the minutes and seconds of its `Uptime` and `Clock` |
  | `SETTINGS_ASKING` | The seconds that are left to keep a new resolution. Without the question, compare `SETTINGS` |
  | `TERMINAL`, only in `desktop` | `TERMINAL_FREE_FRAMES`: the free frames on the boot log's `Page frames:` line |
  | `TERMINAL`, only in `panic-page-fault` and `resolution-panic` | `PANIC_REGISTERS`: the three register lines of the panic screen |
  | `TERMINAL`, only in `panic-stack-full` | `PANIC_REGISTERS_SHORT`: the same lines, one row higher because the message has one line |
  | `TERMINAL`, only in `scrollback-panic` | `PANIC_REGISTERS_LAST`: the same lines at the end of a full grid |

- **Failures.** For each failed check the runner prints how many pixels differ and their
  bounding box on the screen, and writes four images to `build/guitest/images/`:
  `NAME.expected.png` and `NAME.actual.png` show the regions, and `NAME.screen.png` and
  `NAME.diff.png` the whole screen. The diff shows it dimmed, with a green line around each
  region, the masks hatched in blue, the changed pixels in magenta and a yellow frame around
  them. The end of the output lists all failures again. When the CI job fails, it uploads these
  images as an artifact. If QEMU ends during a scenario, the error has its exit status or the
  signal that ended it. Before the first prompt, it also has the last 10 lines of the output, in
  which QEMU's own messages are, too; after it, the runner prints all of the output.

Each scenario in `tests/gui/scenarios.py` boots the kernel once and runs its steps: `click`,
`double_click` (two clicks about 0.1 seconds apart), `drag`, `press` and `release` (the
left button held down and let go), `move` (without a button it hovers), `keys` (text,
through `sendkey`), `key` (keys by their `sendkey` names, such as `tab`, `shift-tab` or
`left`), `hold_key` (one key held down until it repeats, also with Ctrl or during a click),
`pause` (a second after the screen has stopped changing, or as long as it says), `serial`,
`nudge`, and `check("name", region, ...)`, which compares the regions with
`reference/name.png`. The mouse steps take a region, for its middle, or x and y, as in
`click(SYSTEM.close)`. `shell(line, ...)` runs commands and waits for the last one to end, for
files that a scenario needs: the tests boot without the
[initial files](filesystem.md#initial-files), so `/` is empty. The shell cannot write contents, so
`FILES_AT_BOOT` has the files for the scenarios that need some, and the runner packs them into an
archive like the one with the initial files. `holds(path, data)` waits until a file has exactly
these bytes, by the checksum that `fstest files` prints; the check before it shows that the file
was saved. `serial(line, until=text)` waits for the command's output before the next step, so that
keys sent next reach the window the command opened, not the one that had the focus before.
`nudge(dx, dy)` moves the mouse by dx, dy counts at another mouse speed:
the pointer goes as far as the speed takes it, and the runner forgets where it is, so the
scenario sets the speed back with `mouse 5` before it moves the mouse otherwise.
`plain_terminal()` replaces the boot messages in the Terminal with one line, before the first
check that shows the Terminal's text, so that a new boot message changes only `desktop`.
System is not open at boot, so the scenarios that need it open it with `*OPEN_SYSTEM`.

Screens are 1024x768 unless a scenario changes the resolution. After the step that does,
`switched_to(SMALL)` waits until the screenshots have the new size, here 800x600, and every check
from then on says which resolution it is for: `check("name", screen(on=SMALL), on=SMALL)`.
`SMALL.low(START_BUTTON)` is where something at the bottom left of the screen is there, and
`LARGE.maximized` a maximized window's frame. Settings asks whether to keep the new resolution, and
goes back after 15 seconds: `KEEP_WITH_KEYS` answers with Keep. After another answer,
`went_back(DEFAULT)` waits like `switched_to`, but fails if it comes more than 10 seconds after
the last switch, because the answer may have been missed. A second check with the name of an
earlier one and `again=True` says that everything looks as it did then; `make guitest-update`
compares it too, instead of writing the reference again. `remember_heap()` and `same_heap()`
compare the bytes and blocks in use that the shell's `free` prints. `MACHINES` gives a scenario
other QEMU options, such as less memory, and `DRIVES` options for its disk, such as a limit for its
speed.

Some input has to come within half a second to mean what a scenario wants: `double_click`,
`quick_clicks`, `click_at_switch` and `quickly(..., within=)`. The kernel goes by when it came, so
only the runner can be too slow for that. It measures its own time, and if a check fails after it
took too long, the failure says so, because that can be why. `make guitest-update` stops
then instead of writing a wrong reference. `slow_disk(1)` makes the disk so slow that the desktop is
busy for two seconds when Files deletes a file, for clicks that have to wait.

`open_folder(i)` double-clicks a folder in Files and waits until its path is on the screen. A click
on a list that comes before the screen shows its new items does nothing, so two double clicks one
after the other would open one folder on a slow computer.

`printed(text)` waits until the serial output has a text, without typing anything: for the end of a
command that a step before it started. A scenario whose checks need a command that still runs is in
`RUNNING`: `make guitest-update` makes no list of uncompared changes for it, because that takes so
long after every step that the command would be over.

A scenario in `DISKS` has a hard disk, a new image in a temporary folder. `restart()` kills QEMU,
as closing its window does, and boots again with the same disk; `restart(on=SMALL)` expects the
desktop in that resolution. With `damage=` it changes bytes in the image in between. `leave("halt")`
runs a shell command that must end QEMU, and only `restart()` can come after it.

| Scenario | Checks |
| --- | --- |
| `windows` | `desktop` after boot, `system-opened` after the start menu opens System, `terminal-focused` after a click on the Terminal's title bar, `welcome-closed` after Welcome's close button destroys it, its taskbar button too, `welcome-reopened` after the start menu opens it again, `terminal-dragged` after dragging the Terminal 100 pixels right and down, over Welcome and System |
| `minimize` | `system-minimized` after System's minimize button, which gives the Terminal the focus, `welcome-raised-from-taskbar` after a click on Welcome's taskbar button, `taskbar-button-hover` with the pointer on System's, `system-unminimized` after a click on it, `system-minimized-from-taskbar` after another click on it, which minimizes the focused window |
| `maximize` | With System open too: `welcome-maximized` and `welcome-unmaximized` after Welcome's maximize and restore buttons; `welcome-maximized-by-double-click` and `welcome-unmaximized-by-double-click` after double clicks on its title bar |
| `second-press` | Quick second presses that find something else than the first one did: `second-press-closed` after a double click on Settings' close button, over the button that deletes a file in Files, which still asks; again after five clicks there, 0.2 seconds apart, after one there 0.2 seconds after a click beside the answers, after one right after a new question, after one 0.2 seconds after a click on the desktop, on the taskbar and beside the open start menu, and after the click on the close button and one 8 pixels lower; `second-press-elsewhere` after a click there that came later, which deletes the file, and the same two quick clicks again, now over New folder: where no question is open, the second one counts, and Files asks for the name; `second-press-maximized` after a double click on Files' maximize button, which does not select the file that comes up there; `second-press-stack` after three clicks, 0.3 seconds apart, on the close buttons of two maximized windows on top of each other: the first and the third close them |
| `second-press-held` | Clicks that end later or elsewhere than they started: `second-press-held` after Settings' close button, over the button that deletes a file in Files, was held for 0.6 seconds and pressed again at once: Files still asks; again with a question that came while the button was held at that place; again after the pointer moved 6 pixels while the button was down, with the second press where it was let go or back where it was pressed, and with the editor's Don't save instead of the close button; `second-press-dragged` after Files was dragged by its title bar and at once dragged again from where it was let go: it moves twice, and is not maximized |
| `slow-clicks` | Clicks and keys that come while Files deletes a file on a slow disk, which takes two seconds: `slow-clicks` after five clicks on Delete, 0.2 seconds apart: New folder, which is there afterwards, gets none of them; `slow-clicks-question` after Delete was pressed on the keyboard meanwhile, and its place clicked 0.8 seconds later, before the question about the next file was on the screen: it still asks; `slow-clicks-order` after the same with a click on Cancel, which comes after the key and counts, two clicks on the title bar 0.7 seconds apart, which do not maximize the window, and the key again: it asks about the last file |
| `second-press-menu` | `second-press-start` after a double click on the start button: the menu stays open; `second-press-menu` after a double click on its Terminal row, with the Terminal's minimize button coming up there: the Terminal stays open; again with the first click held for 0.6 seconds, and with Esc closing the menu while the button was held |
| `second-press-resolution` | `second-press-800` after a double click on 800x600 in Settings, where Welcome's taskbar button is afterwards: it does not raise Welcome; `second-press-1024` after a double click on 1024x768, which goes back and moves Settings away from over the button that deletes a file in Files: Files still asks; again with the first click held for 0.6 seconds, and with the pointer moved 6 pixels between the switch and the release; `second-press-raised` after five clicks there, 0.2 seconds apart, instead of two, and one on Files' title bar: Files still asks |
| `resize` | `system-resized-corner` after dragging System's bottom right corner, `welcome-resized-edge` after dragging Welcome's left edge, `welcome-min-size` after dragging Welcome's corner past the minimum size, `system-min-width-left-edge` after dragging System's left edge past the minimum width, `welcome-left-edge-at-screen-edge` after widening Welcome, dragging it right and its left edge to the screen's right edge, where 60 pixels of its title bar stay |
| `left-edge` | `welcome-dragged-left-edge` after widening Welcome and dragging its title bar past the screen's left edge, where 60 pixels of title bar stay beside its buttons; `welcome-resized-left-edge` after widening it again and dragging its bottom right corner past that edge, where its right edge stops at the same place |
| `title-buttons` | `close-hover` with the pointer on the close button of a window without the focus, `minimize-hover` on the focused Terminal's minimize button, `maximize-pressed` while System's maximize button is held down, `maximize-released-elsewhere` after letting go away from it, which does nothing |
| `terminal-close` | `terminal-closed` after the Terminal's close button hides it and its taskbar button goes, `terminal-reopened` after the start menu shows it again |
| `busy-desktop` | While `sleep` runs: `busy-desktop` after the start menu opened System and Welcome was dragged, with the command's name in the Terminal's title bar and no prompt; `busy-typed` after typing a command, of which nothing shows; `busy-over` after `sleep` ended: the typed command shows and has run |
| `busy-files` | While `cp -r` writes a folder to a slow disk: `busy-files-kept` after Files deleted a file next to that folder, and then could not delete the folder, because "a command is still using it"; `busy-files-copy` after seven double clicks (`open_folder`), which each opened a folder though Files read it again every second, and after it could not delete a file in the unfinished copy, for the same reason; `busy-files-over` after the command's end, when it could delete the folder |
| `busy-terminal` | While `cat` prints 40,000 lines from a slow disk: `busy-closed` after the Terminal was closed; `busy-reopened` after the start menu opened it again, still with the command's name; `busy-800-dark` after it was minimized and shown again, with the dark theme and 800x600 chosen in Settings meanwhile. Then, after Page Up during the output and the command's end: `busy-scrolled-back`, the oldest lines that are kept, and `busy-printed`, the last ones |
| `scrollback` | `scrollback-end`, the Terminal after a file of 100 lines, with no scrollbar; `scrollback-page-up` two pages back, after Page Up and Page Down, also with Shift and Ctrl; `scrollback-end` again after Escape, for which the shell prints nothing; `scrollback-text`, the text two pages back, and again after the shell printed 100 other lines and after a click into the text; `scrollback-output`, the scrollbar then, with its thumb shorter and higher; `scrollback-page-down` after Page Down; `scrollback-held-at-end` with the thumb dragged to the end and still held, where the scrollbar stays; `scrollback-dragged` after the same drag went back up; `scrollback-track` after a click on the track above the thumb; `scrollback-let-go` after the thumb was dragged to the end and let go, with no scrollbar; `scrollback-typed` after Page Up and a letter, which goes to the shell and shows the end; `scrollback-first-line` after Page Up ten times: the first line since `clear`; `scrollback-oldest-dark` after 1,100 more lines, which pushed that out: the oldest line that is left, in the dark theme, with the pointer on the thumb; `scrollback-cleared-dark` after `clear`, and again after Page Up, which finds nothing |
| `scrollback-panic` | `scrollback-panic-held`, the scrollbar with its thumb held; `scrollback-panic`, the panic screen after `crash null` then: the end of the output, without the scrollbar |
| `start-menu` | `start-hover` and `start-pressed`, the start button under the pointer and held down; `start-menu`, the menu open after the release; `start-menu-hover` with a row under the pointer; `start-menu-closed` after a click on Welcome's close button, which only closes the menu; `start-menu-launched` after Widgets is clicked in the menu, `start-menu-app-closed` after its close button, `start-menu-relaunched` after the menu opens it again, and the pointer goes over its OK button and out of the window |
| `start-menu-keys` | `start-menu-keys` after Down twice in the open menu; `start-menu-escape` after Escape; `start-menu-enter` after End, Up, Up and Enter, which raise Welcome; `start-menu-dark`, the menu in the dark theme after Shift+Home |
| `start-menu-shortcut` | Without the mouse: `start-menu-shortcut`, the menu opened with the Windows key, with the first row selected, after the Windows key with Down, which does not open it; `start-menu-shortcut-closed` after the other Windows key, which closes it; `start-menu-shortcut-launched` after Ctrl+Esc, Down five times and Enter, which open Widgets, "hi" typed into its text field, and the menu opened over it with the right Ctrl and Esc and closed with Ctrl+Esc, with an "x" in between that must not reach the field, and with Escape; `start-menu-shortcut-terminal` after the Windows key and Enter held down, which raise the Terminal but put no empty lines there, and `theme dark` typed there |
| `start-menu-shortcut-drag` | `start-menu-shortcut-dragged`, the Terminal while it is dragged by its title bar; `start-menu-shortcut-drag`, the menu opened with the Windows key during the drag, after the pointer went on to the menu's System row and the button was let go there: the Terminal stays where the drag had it, and nothing is launched; `start-menu-shortcut-drag-ended` after the Windows key closes the menu and the pointer moves on, which does not take the drag up again |
| `start-menu-launch-hover` | `start-menu-launch-hover`, the Terminal launched from the menu after it was dragged so that its minimize button is on the menu's Terminal row, and minimized: the button comes up under the pointer and is hovered at once, without another move |
| `dark` | `theme-dark`, after typing `theme dark` on the keyboard, and `theme-dark-hover` with the pointer on System's minimize button |
| `accent` | `accent-orange`, after typing `accent orange` into the serial port |
| `wallpaper` | `wallpaper-dusk`, `wallpaper-lagoon` and `wallpaper-blueprint` after choosing each with `wallpaper` over the serial port; then, after `theme dark`, `wallpaper-blueprint-dark`, `wallpaper-pegboard-dark` and `wallpaper-slate-dark`; last `wallpaper-blueprint-dragged`, after dragging the Terminal 37 pixels right and 23 down over blueprint, so the uncovered strips are repainted in parts and must line up with the grid |
| `widgets-mouse` | `widgets`, the Widgets window as the start menu opens it, over the Terminal and System; `widgets-mouse` after a click on a radio option, a segment, a checkbox's box and another's text, and two quick drags of the slider, the second from where the first ended; `widgets-pressed` with OK held down; `widgets-released-outside` after moving off OK and letting go, which is not a click; `widgets-disabled` after "Disable controls"; `widgets-disabled-dark` in the dark theme; `widgets-pressed-dark` with Cancel held down, after enabling the controls again; `widgets-clicked-dark` after letting go of it; `widgets-pressed-again-dark` with it held down again, without a move in between |
| `widgets-keys` | `widgets-focus-ok` after the `widgets` command, which gives Widgets the focus, and Tab; `widgets-focus-slider` after Shift+Tab, which goes round to the last widget, four more back to the slider, Right twice and End; `widgets-keys` after Shift+Tab and an arrow on the segmented control, with Shift, and on the radio group, with Ctrl, and Space held down on a checkbox, which toggles it once; `widgets-enter` after Enter on that checkbox, which clicks OK, the primary button; `widgets-keys-dark` in the dark theme |
| `widgets-text` | `widgets-text-focused` right after a click on the empty text field, with its caret and border; `widgets-text-typed` after typing, a space included; `widgets-text-edited` after Left, Backspace, typing in the middle, Home, Delete and a capital; `widgets-text-clicked` after a click between two characters and typing there; `widgets-text-full` after End and typing past the field's width and its 40 characters, so it scrolls and drops the rest; `widgets-text-home-dark` after Home, which scrolls back, and the dark theme; `widgets-text-submitted-dark` after End and Enter, which submits, and the gallery empties the buffer behind the field's back; `widgets-text-retyped-dark` after Backspace and typing, with the field's caret still at the old end |
| `widgets-list` | `widgets-list-clicked` after a click on a row, with the pointer on another; `widgets-list-keys` after Down past the last row, which scrolls; `widgets-list-paged` after End, Up and a click on the track above the thumb, which pages up and leaves the selection out of view, with the pointer on the thumb; `widgets-list-dragging` with the thumb dragged; `widgets-list-scrolled-back` after Down, which scrolls the selection back into view; `widgets-list-opened` after Enter, which opens the item; `widgets-scrollbar-paged` after two clicks on the standalone scrollbar's track; `widgets-scrollbar-dragged` after dragging its thumb; `widgets-scrollbar-keys-dark` after Down, End and Down, in the dark theme |
| `widgets-swatches` | `widgets-swatch-clicked` after a click on a swatch, with the pointer on another; `widgets-swatch-pressed` with a third held down, after moving off it and back; `widgets-swatch-keys` after letting go of it elsewhere, which chooses nothing, and Right; `widgets-swatch-keys-dark` after End, Right, which stops at the end, and Left, in the dark theme |
| `settings-mouse` | `settings`, the Settings window as the start menu opens it, over the Terminal and System; `settings-dark` after a click on Dark; `settings-purple` after a click on the purple swatch, with its name beside the swatches; `settings-wallpaper` after a click on the Wallpaper page and on lagoon, with the desktop and the preview; `settings-clock-12h` after the Clock page and 12-hour, with the taskbar's clock and the System window's in the 12-hour format; `settings-speed` after the Mouse page and a click on the slider, which sets the speed to 8 |
| `settings-saved` | With a disk: `settings-saved`, the desktop in 800x600, which was kept, with every setting changed, and the same again after QEMU was killed and started; `settings-saved-damaged`, the Mouse page after the file's line for the accent was damaged, which gives the default accent and nothing else; `settings-saved-removed`, the default desktop after `rm /disk/settings.txt`, typed on the keyboard right after a start |
| `settings-keys` | `settings-keys-pages` after End and Enter in the start menu, which open Settings, Tab and Down on the list of pages; `settings-keys-wallpaper` after Tab and Down three times on the wallpapers; `settings-keys-appearance-dark` after Shift+Tab and Up back to Appearance, Tab and Right on the theme, Tab, End and Left on the swatches; `settings-keys-clock` after the Clock page and Right on the format; `settings-keys-speed` after the Mouse page and End on the slider: speed 10; `settings-pointer-fast` after two nudges of 100 counts right and up, which move the pointer 400 pixels each way, off the start button; `settings-pointer-slow` after `mouse 1` over the serial port, which the slider follows, and a nudge of 25 counts, which moves it 5 pixels |
| `settings-shell` | `settings-shell-appearance` after `theme dark` and `accent green` over the serial port while Settings is open; `settings-shell-wallpaper` after the Wallpaper page and `wallpaper pegboard`; `settings-shell-speed` after the Mouse page and `mouse 8`; `settings-shell-clock-12h` after the Clock page and `clock 12`; `settings-shell-clock-24h` after `clock 24`; `settings-closed` after the window is closed on its Wallpaper page and `wallpaper dusk`, which would repaint the preview through the freed window if the window's listeners stayed |
| `resolution-keys` | Without the mouse, from the start menu to the answer: `resolution-page`, the Display page of Settings; `resolution-1920` after End on its list, and Shift+Tab and Enter for Keep; `resolution-1920-menu`, the start menu in 1920x1080, after Settings was closed; `resolution-back` after Settings was opened again, and Up through all the resolutions in between, without an answer to any of them, to 1024x768 and Keep |
| `resolution-edges` | `resolution-edges`, Welcome over the right edge, the Terminal as low as it goes, and Files larger than 800x600; `resolution-edges-800`, all of them moved in, and Files smaller; then `resolution-edges` again, after ten switches there and back, four of them with Escape, also to 1920x1080 with the pointer in its far corner, and with the same memory in use as before |
| `resolution-maximized` | `resolution-800-maximized`, Welcome maximized and 800x600 chosen with the mouse; `resolution-1920-maximized`, the same window in 1920x1080; `resolution-1920-restored` after its restore button; `resolution-1920-moved` after it was made larger than 800x600 and moved there: it has its size back; `resolution-800-editor`, the Text Editor maximized in 1920x1080 and then in 800x600, scrolled to the caret, with its selection; `resolution-1920-editor`, the same back in 1920x1080 |
| `resolution-800` | `resolution-800-drag` after a switch to 800x600 during a drag, which ends it, with Welcome minimized; `resolution-800-windows` after Welcome was raised, which is on the screen, and System opened, which is moved in and shows the new size; `resolution-800-moved` after System was dragged over the edges, where it stays; `resolution-800-back` in 1024x768, with Welcome back in its place, and System where it was dragged to |
| `resolution-question` | The question whether to keep a new resolution, with the mouse: `resolution-not-asked`, Settings over the right and the bottom edge in 1024x768, and the same again after 800x600 and a click on Go back; `resolution-question`, all of Settings on the desktop in 800x600, still asking after a click on Keep that came right after the switch; `resolution-kept` after a later click on Keep, and the same again after 1024x768 and Go back: Settings does not hang over the edge again |
| `resolution-clicks` | Five clicks, 0.2 seconds apart, on a resolution that brings Keep under the pointer: `resolution-1280`, Settings near the right edge in 1280x720; `resolution-clicks`, 1024x768 after the clicks on it, still asking; `resolution-1280` again after both were kept, with Settings back where it was; `resolution-left`, 800x600 with Settings moved in from over the left edge, and Go back lit under the pointer that rests there |
| `resolution-no-answer` | `resolution-question-closed` after Settings was closed during the question: the desktop is back in 1024x768; `resolution-question-minimized` after it was minimized and shown again: it does not ask any more; the same after Home was held down on the list, also during the question and a click on Go back: it does not choose 800x600 again. The 15 seconds are tested [on the host](#host-tests) |
| `resolution-not-saved` | With a disk: `resolution-question-dark`, the question after `theme dark`; `resolution-not-saved`, the desktop in 1024x768, but dark, after QEMU was killed during the question, and again after `halt` during the next one |
| `resolution-memory` | With 10 MiB of RAM: `resolution-no-memory` after choosing 1920x1080, which fails: the list has 1024x768 selected again, and the line below says why; `resolution-no-memory-gone` after the page was opened again; `resolution-after-no-memory` after 800x600, which works; `resolution-panic`, the panic screen there after `crash null` |
| `files-mouse` | `files`, the Files window as the start menu opens it, with folders and files that the shell made before: folders first, and names in order whatever their letter case; `files-clicked` after a click on a folder, which only selects it, with the pointer on another row; `files-no-app` after a double click on an image, which no app opens yet; `files-folder` after a double click on a folder with a name in it that is too long for its row; `files-up` after a click on a file and on Up, with the folder selected again; `files-list-changed` after a double click on a row that got another folder between the two presses, which selects that folder and does not open it |
| `files-keys` | Without the mouse, up to the last check: `files-keys-empty` after Enter on an empty folder; `files-keys-up` after Backspace, with that folder selected; `files-keys-path` after a path with `..` and `//` typed into the path field; `files-keys-bad-path` after one that does not exist; `files-keys-escape-dark` after a click below the list while Backspace is held down in the path field, which does not go up, and Escape, which brings the old path back, in the dark theme |
| `files-names` | `files-new-folder`, the question for a name, with Create disabled while there is none; `files-new-folder-typed` after Escape, the same question again with Space held down on New folder, which puts no spaces into the name, and a name; `files-new-folder-created` after Enter held down, with the new folder selected in its place and not opened; `files-rename-exists` after renaming a file to a name that another one has, which is refused; `files-renamed` after another name, with both files there; `files-rename-dark`, the question in the dark theme; `files-rename-escaped-dark` after Escape, which leaves the file its name |
| `files-delete` | `files-delete`, the question for a folder with 4 items, two of them in a folder inside it, after the Delete key; `files-delete-cancelled` after Enter, which cancels; `files-delete-quick-clicks` after a click on another row right after Escape, which selects it, and a click on Cancel right after the question appears, which cancels; `files-delete-changed` after a click just below the Delete button and a quick second one on it, which asks, a file that the shell added while the question was open, and a click on Delete, which asks again; `files-deleted` after another click on Delete; `files-delete-dark`, the question for a file in the dark theme; `files-deleted-last-dark` after Shift+Tab and Enter, which delete it and leave the folder empty |
| `files-delete-asks` | That Delete removes only what its question said, while the shell changes the folder: `files-delete-many-clicks` after two more files and three quick clicks on Delete, which ask again once and delete nothing; `files-delete-same-count` after one file went and another came, so that the number is the same, and a click, which asks again; `files-delete-held-button` after a change, with Enter held down on Delete, which asks again, while the mouse button is held down on it, and then their release, which does not answer; `files-delete-held-enter` after Enter held down on Delete, which deletes the folder and does not open the next one; `files-delete-double-click` after a double click on Delete, which deletes and does not press the button that is there afterwards |
| `files-delete-replaced` | The same for a file, when the shell puts something else with its name in its place: `files-delete-longer` after a longer file and a click on Delete, which asks again; `files-delete-other-type` after an empty folder in the place of a file and a click, which asks about the folder |
| `files-follow` | `files-follow-scrolled`, a folder with more files than rows, scrolled to its end; `files-follow` after the shell removed two files and added one: the selected file is still selected, in the same row; `files-follow-removed` after the shell removed the folder: the window shows the one above and says so; `files-follow-renamed` after another name for the file in the row under the pointer, and `files-follow-other-type` after a file came in the place of a folder there: the number of entries is the same, but the row is not lit any more, because the list has new items |
| `files-resize` | `files-maximized`; `files-min-size` after restoring it and dragging its corner past the smallest size, with the selected row still in view; `files-min-size-delete`, the question to delete in the smallest window; `files-min-size-dark`, the same in the dark theme |
| `editor-new` | `editor`, the Text Editor as the start menu opens it, with an empty text; `editor-selected` after typing lines, a Tab and an empty line among them, and a selection over them with Shift; `editor-edited` after Ctrl+X, Ctrl+Home, Ctrl+V, typing, and Delete and Backspace; `editor-new-unsaved`, the question after the close button, as for a file; `editor-save-as` after Escape and Ctrl+S, which asks for a name, with Save disabled while there is none; `editor-save-refused` after a name in a folder that does not exist; `editor-saved` after another name and Enter held down, whose repeats do not go into the text; `editor-held-save` after more typing and Ctrl+S held down, while the shell puts something else into the file: the repeats do not save, nor ask. The file has what was typed, and then what the shell put there |
| `editor-keys` | Without the mouse, with a text that is longer and wider than the window: `editor-opened` after Enter on the file in Files; `editor-page-down` after End and Page Down, with the caret in the same row; `editor-scrolled-right` after End in a long line; `editor-selected-page` after Up, Down and Shift+Page Up, in the column that the caret had in the shorter line, with a selected Tab across the left edge; `editor-end` after Ctrl+End and Up twice; `editor-start` after Shift+Ctrl+Home, Ctrl+C and Ctrl+Home, with nothing selected; `editor-pasted-dark` after Ctrl+A and Ctrl+V, in the dark theme |
| `editor-mouse` | `editor-dragged` after a click into the text, a letter typed there, and a selection dragged over three lines; `editor-replaced` after typing, which replaces it; `editor-dragged-out` after a drag that goes on below the window, where each move scrolls; `editor-scrollbar` after a click on the track below the thumb, which leaves the caret out of view; `editor-scrollbar-end` after dragging the thumb past the end |
| `editor-bytes` | `editor-bytes`, a file with CR LF and LF, no line end at its end, and bytes that the font has no characters for, with some of them selected; `editor-bytes-saved` after Ctrl+S, which writes the same bytes; `editor-bytes-edited` after two Enters, a Backspace and a letter, with the line end of the file; `editor-not-text` after a double click on a file with a zero byte, which is refused; `editor-too-large` after one on a file of 1 MiB and one byte |
| `editor-unsaved` | `editor-held-enter` after Enter held down on a file, which opens it and types nothing into it; `editor-unsaved`, the question after typing and the close button; `editor-unsaved-cancelled` after Enter, which cancels, and Ctrl+S, which saves and does not close the window; `editor-not-saved` after more typing, a double click on another file and Don't save, which opens it and leaves the first one as it was saved; `editor-closed` after typing, the close button and Save, which saves and closes |
| `editor-changed` | With changes by the shell: `editor-changed`, the question after Save, because the file is another one now; `editor-changed-again` after another change and Overwrite, which asks again; `editor-replace` after Save as with the name of a file that exists; `editor-replace-cancelled` after Escape, back at the name; `editor-replaced-file` after Replace; `editor-overwritten-dark` after another change, Ctrl+S, and Shift+Tab twice and Enter, which overwrite it, in the dark theme. No file changes before the answer |
| `editor-gone` | With a file that has no changes in the editor: `editor-gone`, the Text Editor after `rm` and at once `halt`, which must name the file, and again after `mv` without a key or a press; `editor-gone-question` after another file was opened in Files, and after the close button, where Save makes the file again and closes; `editor-there-again` after `mv` back; `editor-other-question` after the close button when another file has got the name, and `editor-other-overwrite` after Save, which must ask before it overwrites that file; `editor-gone-asked-again` after typing, the close button, `rm` and Don't save, which asks once more because the file is gone now; `editor-gone-empty`, an empty text whose file is gone, with which `halt` must power off |
| `editor-disk-gone` | With a disk that is taken away while a file on it is open, without changes: `editor-disk-gone` after `halt`, which must name the file, because nobody can tell whether it is still there; `editor-disk-gone-question` after the close button, and after another file was opened in Files; `editor-disk-gone-not-saved` after Save, which fails and keeps the text; `editor-disk-gone-closed`, the taskbar after Don't save |
| `editor-halt` | With a disk on which the settings cannot be saved: `editor-halt`, the Text Editor with a changed file after `halt` and `reboot`, which must name the file and do nothing, not even try to save the settings; `editor-halt-saved` after Ctrl+S, when `halt` must power off; `editor-halt-minimized`, the Terminal after `halt` with a new text in a minimized Text Editor. Then `halt now` must power off. In the next start `reboot` must name a new text while the Text Editor asks where to save it, and `reboot now` must restart. In the last one, `halt` must name a file whose save failed, because its folder is gone, and power off with a new text that is empty again |
| `editor-undo` | `editor-undo-pasted` after typing, a paste over a selection, and Ctrl+Z and Ctrl+Y during the question of the close button and in the field for a name, where they do nothing to the text; `editor-undone` after Ctrl+Z, with the selection back; `editor-redone` after Ctrl+Y held down, which goes on until there is nothing to redo; `editor-undone-all` after Ctrl+Z held down: the text of the file, which is not unsaved any more. Then the close button must ask nothing. Opened again and closed with Don't save, with steps to undo and to redo, the window must give back all its memory. Last, `halt` must power off after a letter was typed and undone |
| `editor-resize` | `editor-maximized`; `editor-min-size` after restoring it and dragging its corner past the smallest size, with the caret still in view; `editor-min-size-question`, the question about unsaved changes in the smallest window; `editor-min-size-dark`, the same in the dark theme |
| `panic` | `panic-page-fault`, the panic screen after `crash null` with the Terminal minimized and the start menu open: the panic closes the menu and shows the Terminal |
| `panic-stack` | `panic-stack-overflow`, the Terminal with the panic screen after `crash stack`, which the task for double faults paints |
| `panic-full` | `panic-stack-full`, the Terminal with the panic screen after `crash full`: a panic with 900 bytes of stack left, less than it takes to paint the desktop |
| `panic-lock` | `panic-lock-held`, the Terminal with the panic screen after `crash lock`: a thread other than the desktop's failed in the middle of a `kprintf`, with the console's lock held |
| `panic-taskbar` | `panic-taskbar-hover-cleared`, the panic screen after `crash null` with the pointer on Welcome's taskbar button, which the panic draws without the hover |

**Updating the references.** A change that is meant to look different runs
`make guitest-update`. Each check waits until its regions have stayed the same for 1.5
seconds, longer than a check holds its match. Regions that differ from their reference outside
the masks become the new reference: the runner prints how many pixels changed, and where, and
writes `NAME.diff.png`. A new reference is compared with the screen at the scenario's check
before it, so input that changed nothing stands out. Copies with the masks in red go to
`build/guitest/images/NAME.masks.png`. Look at the new PNGs, check that the masks still cover
the right text, and commit the PNGs with the change; the pull request shows them as changed
images. A reference that still shows the rest of a region that is narrower now fails
`make guitest`, and the update writes it again. One that no check uses fails too, and
`make guitest-update` deletes it; other files in `reference/` stay.

**Adding a scenario.** Add an entry to `SCENARIOS` in `tests/gui/scenarios.py`, run
`make guitest-update SCENARIOS=<name>` and commit its references. Do the same after a change to
its steps or regions: with a name, the update also takes a screenshot after every step and lists
what [no region compares](#choosing-the-regions). `SCENARIOS` also limits `make guitest` to the
scenarios it names. Check names are lower case: `a-z`, `0-9` and `-`.
Every scenario needs a check, and each check is a step of its own. Scenarios run at the same
time, so none may depend on another. The runner moves the mouse in PS/2 counts and assumes
that the pointer moves 1:1, the default mouse speed; a scenario that changes the speed moves
the mouse with `nudge` until it sets the speed back.

A new app needs its window and its place in `START_MENU_APPS` in `tests/gui/places.py`, and
another window at boot an entry in `OPEN_AT_BOOT`; the menu's rows and the taskbar's buttons
follow. `taskbar_button(SETTINGS)` is the button of the first window opened after boot; if
others were opened before it, list them all: `taskbar_button(SETTINGS, [*OPEN_AT_BOOT,
SYSTEM])`. A window that a step moves or resizes is `TERMINAL.moved(100, 100)` or
`SYSTEM.resized(right=16, bottom=48)`, masks included, and `.on_screen()` is the part of it
that shows when it is dragged past an edge of the desktop.

### Choosing the regions

- Take the smallest regions that prove what the check is for: `check("close-hover",
  SYSTEM.title_bar)`. Take everything that the step should change, and what it must leave
  alone if it is close by: a click that gives a window the focus changes two title bars and
  the taskbar.
- Take the place where something was as well as where it went: a window's old place after a
  drag, and `CLOSED_START_MENU` after the menu closes. What is left behind shows there.
- **A step that moves the focus** compares the title bar and the taskbar button of the window
  that lost it, and of the one that got it. That can be a window the step does not touch: when
  one is closed or minimized, the next one gets the focus.
- **A step that makes something smaller, or removes it,** compares the area that it used to
  cover: a window's old frame, its taskbar button, the start menu, the 12-hour clock.
- **A step that moves the pointer off something that was hovered** compares the place it left: a
  title-bar button, a button on the taskbar, or a widget, whose highlight must go.
- These three rules may be left out only where the step prepares a check of something else, and
  another check does the same kind of step and compares it all. Opening the window whose widgets
  a scenario tests is such a step: `widgets-focus-ok` shows what the command changes.
- `make guitest-update SCENARIOS=<name>` helps with these rules. Below each check it lists, step
  by step, where the steps before it changed the screen but no region compares it, also if a
  later step undid the change. A place that several steps changed is listed once.
  `NAME.uncompared.png` shows all of them in magenta and hatches what is compared.
  The pointer, the clock and what else the masks hide are left out. Go through the list: each
  place is either a region that is missing or part of a step that only prepares the check. The
  list never fails a run.
- Compare the whole screen, `screen(...)`, for what a region cannot show: something drawn
  where it should not be. It takes the windows that are open, for their masks. Every change
  to the look of the desktop changes these references, so there is one for each thing that
  could reach the rest of the screen:

  | Check | What it watches the whole screen for |
  | --- | --- |
  | `desktop`, `theme-dark`, `panic-page-fault` | The desktop after boot, in the dark theme and in a panic |
  | `terminal-dragged` | A window moved, over two others |
  | `welcome-closed` | A window closed |
  | `welcome-unmaximized`, `welcome-unmaximized-by-double-click` | A window that covered the others, restored; the second leaves out the taskbar |
  | `start-menu` | The menu open over the desktop |
  | `settings-dark`, `widgets-disabled-dark`, `files-min-size-dark`, `editor-min-size-dark` | An app's window after a full repaint |
  | `widgets-enter` | Many keys and changed widgets, without a full repaint |
  | `settings-saved`, `settings-saved-removed` | The desktop after a restart with saved settings, and with the defaults again |
  | `resolution-1920`, `resolution-1920-restored`, `resolution-1920-moved`, `resolution-1280`, `resolution-clicks`, `resolution-800-maximized`, `resolution-800-drag`, `resolution-800-windows`, `resolution-edges-800`, `resolution-question`, `resolution-panic` | A resolution other than the default, where any part of the screen may be wrong |
  | `resolution-back`, `resolution-edges`, `resolution-800-back`, `resolution-not-asked`, `resolution-question-closed`, `resolution-question-minimized` | What another resolution left behind |
  | `resolution-not-saved` | The desktop after a restart, without a resolution that nobody kept |

  A new app gets one such check, after `theme dark`: what a window draws outside its frame is
  clipped when it opens, and shows once the whole screen is repainted.

## Host tests

`make hosttest` compiles kernel code for the machine it is built on and runs it there, for what
QEMU cannot show. It takes about half a minute and needs only `gcc` and Python. The code is
compiled with the address and undefined behavior sanitizers. `tests/host/include/` has the
headers that take the place of the kernel's own: port access goes to the test instead of to the
hardware.

### Threads

`tests/host/thread_test.c` runs `kernel/thread.c` and `kernel/mutex.c` with contexts of the C
library in the place of the kernel's stacks. Interrupts come at random: a tick, or a device that
wakes a thread. GCC calls a function of the test at every branch of the kernel's code
(`-fsanitize-coverage=trace-pc`) and before every access to memory (`-fsanitize=thread`, with the
test in the place of ThreadSanitizer), and there one can come if the kernel has them on. That is
far more often than in QEMU, and in another order with each of the 60 random seeds. With every
second seed they are rare, because a switch can also repair a mistake. An interrupt that wakes a
thread must also end the turn of a busy one at once. Threads count under two mutexes, one inside
the other, pass things on through wait queues, wait for the device, sleep while the ticks start
again from 0, and start and end. One wake-up for all must wake each of three threads that wait,
once. No switch may happen with interrupts on, no interrupt while they are off, and no thread may
free the stack that it runs on. If every thread waits for 100,000 ticks, a wake-up was lost. Then
the test makes each mistake that must panic, such as locks in the wrong order, and compares the
message. AddressSanitizer does not know threads that change stacks, so this test runs with the
other sanitizer only.

Five threads at once ask `main` for something (`kernel/request.c`), which waits as the event loop
does. Each request must run there, one at a time, and be done when its thread goes on, and it must
wake `main` at once and not only with the next tick. When they never stop asking, `main` must still
get back to its events after each request.

Six more parts run code that is only right with its lock, or with interrupts off: several threads
open, use and close the same few handles (`kernel/handles.c`), take and free page frames
(`kernel/pmm.c`), try to map the same pages, map device memory (both `kernel/vmm.c`), use two
disks whose driver counts its callers (`drivers/block.c`), and read the clock (`drivers/rtc.c`).
What a handle leads to must end once, and not while a thread uses it. No frame may be handed out
twice or get lost, those that `pmm_keep_free` keeps must stay free, each page must go to one
thread and lead to its frame, and the clock must always say the same time. The part with the
devices also checks where one can grow, and that a full area refuses the next one and keeps the
others.

The descriptors (`fs/descriptors.c`) are in it with the real VFS and the RAM file system. Five
threads read, copy and close the same three, whose files are removed already, so that the last
hold on one takes its contents along. Memory that is given back is overwritten at once. So a call
that goes on with a file that another thread has closed, without a hold of its own, reads nonsense
or crashes. At the end no memory may be missing, and the file system must let itself be unmounted.

Another part starts paging on a machine with 3 GiB: the heap must have all its addresses, up to
the devices, and page frames must come from above the direct map first, but those for page
tables from inside it, and none when that is used up. The addresses for programs must stay
empty, and so must the guard pages. The kernel's entries in the page directory must stay as
`vmm_init` made them, because every process will have a copy. Among the mistakes that must panic
are a page of the kernel's that has no page table, a pointer for a physical address behind the
direct map or the other way round, a boot loader that puts its data out of the kernel's reach or
reports more modules than can be, and a machine with too little RAM for the page tables. A boot
loader without modules may give any address for their list. A module that ends above the direct
map must take no memory, and nobody may read it (`fs/initrd.c`); one beside it must be unpacked
all the same, and one that leaves too little for the page tables must be named in the panic.

The address spaces of programs (`kernel/space.c`, `kernel/usercopy.c`) have their tests in
`tests/host/space_test.c`, and `tests/host/mmu.c` plays the part of the CPU's paging for them.
What reads or writes an address of a program gets the page that the page tables in the simulated
RAM name. A page that was used stays as it was until `invlpg` or a new `CR3`, so a flush that is
missing shows, also in `vmm_init`. `CR3` may get another page directory only while interrupts are
off. Several threads have different contents at the same addresses, take frames that others gave
back, and must find zeros in new pages. The memory runs out at every step of a mapping, the
memory below 256 MiB also alone, and no frame may get lost. Copies and strings end right before a
page that is missing or read-only, and right before the end of a program's addresses. Behind that
end the test has real pages, which nothing may read or write. Each mistake of the kernel with a
space or a copy must panic, in a process of its own.

For the desktop beside a command there are two more. Two threads print while `main` scrolls and
paints like the Terminal, only the rows that the console names (`kernel/console.c`). In the end
the painted rows must be what the console has, and every line must be there in one piece. The
painted rows must also be right after each single character, and who has scrolled back must stay
at the same line. And keys go from the serial port through the shell's queue (`shell/input.c`),
which is often full or empty: none may be lost or change places, and each must wake the shell at
once. Ctrl+C must empty the queue during a command, and only then.

The other host tests have a single thread, but the kernel's own mutexes
(`tests/host/one_thread.c`): a lock taken twice or in the wrong order, or still held at the end,
fails the test.

### printf

`tests/host/printf_test.c` gives the engine in `lib/printf.c` and the `snprintf` of the machine 2.5
million random formats and values, chosen so that they are often at a limit, and buffers that can be
too small. The text, the result and what is behind the buffer must be the same. A string ends where
its memory ends, also without a NUL if the precision ends it earlier, so the sanitizer notices a
read behind it. What C leaves open, such as `%p` and a string that is NULL, has to be as the kernel
has always printed it. Behind a conversion that the engine does not have, such as `%f`, the next
ones must still get their own arguments. The last test has widths and texts that are too long for an
int.

### IDE disks

`tests/host/ata_test.c` runs `drivers/ata.c` and `drivers/block.c` with a simulated IDE channel
and two drives that have a clock of their own, so a drive can take a minute to answer without
anyone waiting for it. The drives are slow at boot, slow to come back from a reset, idle but not
ready for a command yet, still have data from before the boot, stop for good or are unplugged,
and have sectors that cannot be read or written, reported in the middle of a transfer with and
without the offer to go on. In every case a call that returns 0 must have done its work on the
right drive, a disk must be registered with its own name and size, and every call and the search
at boot must end in time. Nobody may look at the status within 2 ms of a reset. Each test runs
40 times with other random numbers, always the same 40. A failed check prints the seed and the
line.

### Console

`tests/host/console_test.c` runs `kernel/console.c` with a text screen in memory. 40 times it does
3,000 random things: output of every kind, up to thousands of lines at once, scrolling, changes of
the color, `clear`, and going back to text mode. A simple model keeps every line and counts from
the start. The number of kept lines, the place of the view, and every cell and the cursor in it
must be those of the model. The test keeps a picture of the window that it repaints only where
`console_take_dirty` says so, so a row that is missing there shows, and output below the view must
not repaint anything. At the end it checks that it got often enough to what is easy to get wrong,
such as a view whose lines fall out of the ones that are kept.

### Keyboard

`tests/host/keyboard_test.c` plays scan codes to `drivers/keyboard.c` and compares the keys that
come out. It has the ones that QEMU does not send: the Shift presses that keyboards add around the
arrows depending on Num Lock, both keys of a pair held together, bytes of the mouse in between,
the number pad's digits, and a full queue. It also checks which keys count as repeats of one that
is held down, also with other keys tapped in between, that a key whose release got lost works
again, and that a key has the time when it came.

`tests/host/click_test.c` runs the mouse driver, the window manager and the widgets with simulated
time. The desktop can be busy for as long as a test wants, and a repaint can take a while. Clicks at
exactly half a second and one tick later must count or not as they would on a fast computer: double
clicks, second clicks where the first one closed a window or put another button, and answers to a
question that is not on the screen yet, that was hidden, that a new resolution moved, or that
another window or a popup covers until just before. Each test runs from several start times, so
that the ticks start again from 0 at different places in it.

`tests/host/text_test.c` runs the parts of the [Text Editor](apps.md#text-editor) that have no
window, with the VFS and the RAM file system. 60 texts get 1,500 random edits, moves, undos, redos
and saves each, and after each one the text, the caret, the selection, the lines, the columns,
whether it is saved, and the number of steps must be those of a simple model, which counts
everything from the start and keeps the whole text before and after each step. Undoing everything
must give the bytes of the file. In every third text an allocation fails every now and then: the
edit must then change nothing, or be there without a history. Large edits, with undos and redos in
between, fill the history: it must take exactly the memory of the steps that fit into it. More is
typed in a row than fits into it, and memory gets short at each point of a run, also so that the
text can only grow if the history gives its memory back.

It fills a text up to the limit, loads and saves files with every byte but zero and every kind
of line end, and saves while memory runs out at each point in turn, on a disk that gets full
after each number of bytes, and on one that cannot rename: the old file must be whole after a
save that failed, with nothing new left next to it, and a file that had the second name before
must stay. Undoing must lead back to the text that counts as saved, after a save, one that
failed, and one as another file. While a file is loaded or saved, another thread writes to it,
after each of the unlocks in turn. If the file then has something else than the text, the editor
must notice. It also lists and counts a folder of 300 entries (`fs/tree.c`), more than Files
reads at once.

A save beside a full history gets more or less memory: it must work each time, and the history may
be gone only if the save needed its memory. With too little even then, the save fails as above. A
file that is deleted, renamed, moved, or replaced by a folder must count as gone, also if that
happened to the folder above it, and not any more once it is there again. A file with other contents
that has the name then must count as another one, and must not be read if its size already says so.
An error of the disk, in the look or while the file is read, must change nothing, and the next look
must find out. Another thread removes the file after each unlock of a load, a save and a look, and
the next look must notice.

`tests/host/display_test.c` runs `gui/display.c`, `gui/gfx.c` and `drivers/bga.c` with a simulated
display adapter, whose framebuffer it looks at. It has what QEMU's adapter does not do: little
video memory, a small largest mode, not telling its limits, refusing a mode, or setting another
one than it was asked for. The memory for the back buffer or for the mapping can run out at any
switch. Every time the old mode and its picture must be there again, with a reason, and no memory
lost. From 1920x1080, every resolution that is not larger must work without memory for a second
back buffer. Then it switches 100 times and compares the memory in use, the picture and the
pointer. A simulated clock, whose counter starts over, checks that a new mode that nobody keeps goes
after exactly 15 seconds, and what becomes of the trial when another mode is chosen or a switch
fails, there or back.

`tests/host/settings_test.c` runs `gui/settings_file.c` with the real VFS and a RAM file system
in the place of the disk. Every call to that disk, and every allocation, fails once in turn: the
file must be the old one or the new one, never a part, and Settings must know which. It also
checks what each kind of line means, that a save changes nothing else in the file, when it
writes and when it does not, and files that cannot be read. The Settings window, with stand-ins
for the widgets, must say why a save failed, and must not follow any more once it is closed.
While a command uses the disk nothing is saved, and right after it everything is. With
`gui/display.c` it also asks whether to keep a new resolution: only the answer Keep may get one
into the file. Then come thousands of files with random lines, whose meaning the test knows, and
with random bytes.

### ELF files

`tests/host/elf_test.c` gives files to `kernel/elf.c`, which reads the headers of a program and says
what to load. It has the rules a second time, written in another way and in 64 bits, where no sum
overflows. Whatever the file, both must agree on whether it can be loaded, and a reason that the
kernel gives must be true. If it can be loaded, the segments must be those of the file's table, on
pages of their own and between the lowest and the highest address of a program. The reader gets a
copy that ends where the file does, so AddressSanitizer sees every step beyond.

- **Files that gcc makes.** `elf_program.c`, linked with `gcc -m32 -static -nostdlib`, is loaded into
  a model of the memory, where its code, its constant, its variable and its zeros must be in the
  right place with the right rights. It is also cut off after each byte. The same program as one
  that can lie anywhere, as an object file, for 64 bits, and with nothing but what a debugger needs
  must be refused, and the template of the [SDK](programs.md) must be accepted. None of them ever
  runs.
- **One thing wrong.** Over 50 files, each with its reason: sums that overflow, headers and
  segments that the file is too short for, segments that overlap or share a page, that lie in the
  kernel's half or in the stack, an entry that is not in the code. Files that only just fit must be
  accepted.
- **Random changes.** A million files with up to four changed fields, whose values are often close to
  a limit or taken from another field. Each reason, and no reason, must come up often enough.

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
  last one can be missing, and the tests try all combinations, or a part of them if there are too
  many: for formatting, for the first change of a session, for renames, for changes of files, and
  for new files and directories whose names lie in up to three sectors. The first sector of a new
  volume may only be there if all others are, and the number of free clusters must be "unknown" if
  anything has changed. A name must be there in full or not at all, and a rename must be finished
  by the next session or not have begun. A file that is saved safely, through a second one that is
  renamed over it, must have all of its old contents or all of the new ones, also if one of the
  flushes fails.
  For files that are written, cut and removed, and after random calls, the test follows each file
  through all calls: its size and contents must be those after one of the calls since the last
  flush, no file may be missing that none of them made or removed, and the volume must stay
  writable.
- **Renames.** After each sector a file that moves must have its old name, its new one or both, and
  a file that is replaced must have its complete old contents or the complete new ones. The next
  session must finish the rename, also when the number of free clusters was changed in between.
  Before that session, another system removes the file under each of its names, or shortens it and
  writes to it. No name may then lead to clusters that are free, and an empty file that got the
  place of a removed name must stay. A record with an impossible number or a wrong sum must change
  nothing.
- **A disk that fails.** Each read, write and flush fails in turn, once or for good, and so does
  each allocation. The files must be intact, and what the driver shows must be what is on the disk.
  After an error in a FAT the volume must be read-only. The same goes for each step of a change of
  a file that is open: its size and contents must then be the same through the descriptor and on the
  disk, no cluster may be lost, and the change must work the next time.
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

### Programs

`tests/host/libc_test.c` compares the [C library for programs](programs.md#the-c-library) with the
one of the machine. Both get the same random strings and numbers, chosen so that they are often
alike or at a limit, and have to give the same results. Each string ends where its memory ends, so
the sanitizer notices a read behind it. `tests/host/libc_names.h` gives our functions other names.

`tests/host/malloc_test.c` has a kernel of its own for `malloc`. It gives areas that end at a page
that nobody can use, fills them with other bytes than 0, and sometimes has no memory. 400,000 random
calls check what is in the blocks each time, and at the end everything has to be back except for one
area. Each mistake that `malloc` should notice is made in a process of its own.

`tests/host/program_test.py` runs real programs, the template and `tests/host/program/`, which makes
every system call once. The test plays the kernel: it puts the arguments on the stack, looks at the
registers and the memory of each call, and answers. Linux must never see one of these calls, because
the numbers mean something else to it. Three things keep them apart, and the test fails if one of
them is not to be had. It never runs a program without them, and not as root.

- `PTRACE_SYSEMU` stops the program at each `int 0x80` and does not carry it out.
- Below that, a filter (`seccomp`) ends the program at every 32-bit call that gets through. The
  first test makes one, number 1, which only ends a program in Linux too, and expects the filter.
- `PTRACE_O_EXITKILL` ends the program together with the test, which has a minute.

The program starts with a stack that is not aligned, wrong registers and the direction flag set,
none of which may matter to it. When the answer to its first call is that of Linux, it must end at
once. The test also looks at the files: the addresses, the segments and their rights, no instruction
of the FPU, MMX or SSE, and no name in the library or its headers that belongs to the programs. The
error codes, their texts and the other numbers of the [system calls](programs.md#system-calls) must
be those of `fs/vfs.h` and `fs/vfs.c`, and the reasons why a file cannot be started those of
`kernel/elf.h` and `kernel/elf.c`.

After a change in `qwerty/abi.h`, `make` must compile the library and the programs again. Last,
the test copies `build/sdk` to another folder and builds the template there, and tries some programs
that must not link.

The header of the system calls is also compiled for 64 bits, where the compiler aligns some fields
in another way: its own checks must find the same structs there.
