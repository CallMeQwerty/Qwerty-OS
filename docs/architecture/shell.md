# Console and shell

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

## Console

`kernel/console.c` owns an 80x25 grid of 16-bit cells, the same format as VGA text memory:
the character in the low byte, the attribute (foreground and background color, 16 colors
each) in the high byte. The grid lives in one of two places:

| Mode | Grid | Cursor |
| --- | --- | --- |
| Text (from boot) | VGA text memory at `0xB8000`, shown by the card | Hardware cursor, set through the CRT controller |
| GUI | The last 25 lines of `ring`, in memory | Drawn by the Terminal window as a 2-pixel underline |

`console_use_memory` copies the text screen into the ring and switches to it, so the boot
messages appear in the Terminal window. `console_use_vga` switches back.

- **Threads.** Any thread may print, and what one `kprintf` prints stays together. There are
  [two locks](threads.md#locks): one for a whole `kprintf` and the serial port, and one for the
  grid, which is held for one character at a time. The color is the console's, not the thread's.
- **Serial mirror.** `console_putchar` writes every character to the grid and to COM1. A
  serial terminal cannot be cleared, so `console_clear` sends it a newline instead.
- **Kept lines.** The last 1,000 lines that scrolled out at the top (`CONSOLE_KEPT`) are kept,
  with their colors. `ring` has room for them and for the grid: 1,025 lines, 160 KiB in `.bss`,
  because the console works before the heap does. The kept lines are those before `grid_top`,
  the grid's first line, so scrolling moves `grid_top` on by one and copies nothing. Once 1,000
  lines are kept, the oldest one becomes the grid's new last line. In text mode the grid is on
  the text screen, where scrolling has to move the cells, and the line that leaves goes into the
  ring, so the desktop can scroll back to the boot messages too. `console_clear` forgets the
  kept lines.
- **View.** The Terminal shows 25 lines in a row, the view: `console_view` says how many lines
  back from the end it is, and `console_view_row` copies the cells of one of its rows. New
  output does not move what a view that is scrolled back shows: each new line puts it one line
  further back. If its lines fall out of the kept ones, it stays on the oldest that are left.
  `console_set_view` and `console_move_view` scroll it, and `console_clear` returns it to the
  end.
- **Dirty rows.** Every change widens a range of changed rows of the view; a change below the
  view does not count. The GUI collects the range with `console_take_dirty` and repaints only
  those rows of the Terminal window.
- **Formatted output.** `kprintf` passes its arguments to `vformat` in `lib/printf.c`, which
  hands each character to an emit function. `ksnprintf` uses the same engine to write into a
  string. Both know `%c %s %d %i %u %x %X %o %p %%` with the flags, the width and the precision
  of C, and its sizes for whole numbers. `%f` and `%n` come out as they stand in the format, without
  their argument, and from a letter that they do not know on, such as the `L` of `%Lf`, so does the
  rest of the format. A [host test](tests.md#printf) compares the engine with the `printf` of the
  machine.
- **Flush hook.** `console_flush` calls a hook that the GUI sets to repaint the screen. The
  panic screen and `halt` call it, so their last words reach the screen before the CPU stops.

## Shell

`shell/shell.c` is a kernel-mode command interpreter with a [thread](threads.md) of its own,
`shell`. It edits the line, echoes what is typed and runs the commands, all in that thread, on
the desktop as in text mode.

- **Input.** `main` reads the keyboard and the serial port, and puts the keys for the shell into
  a queue of 256 (`shell/input.c`): `shell_input(c)` a key that was typed in the Terminal, and
  `shell_input_serial` all that the serial port has. That port has no interrupt, so it is polled
  100 times a second. With a full queue, a key from the keyboard is lost, but the serial port
  waits. The shell takes the next key with `shell_input_next`, which waits for one.
- **Line editor.** Printable ASCII is appended to a 128-byte line buffer (127 characters)
  and echoed. Backspace deletes, Ctrl+C drops the line, Ctrl+L clears the screen and reprints
  the line, Enter runs it. Other control characters are ignored.
- **Commands.** A line is split into the command name and the rest, with spaces trimmed. The
  name is looked up in the static `commands` table of `{ name, help, fn, where }`, then among
  the [file commands](#files-and-directories); an unknown name prints `command not found`.
  `help` prints the table.
- **Adding a command.** Write `static void cmd_name(const char *args)` and add a row to
  `commands`. A command that uses windows, the theme, the screen, the mouse or the settings gets
  `MAIN` there, and runs as a [request to `main`](threads.md#requests-to-main); the others get
  `ANY`. Output goes through `kprintf`. `help` may be longer than the Terminal's 25 rows,
  because it can scroll back. The file commands still take one line of it and have `help files`
  for the rest, so that the list stays easy to read, also in text mode, which cannot scroll
  back.

### While a command runs

One command runs at a time, and the desktop goes on beside it. The Terminal shows the output as it
comes, and has no prompt until the command is over. After half a second its title bar names the
command, as in `Terminal: cp` (`wm_set_note`), so that it does not look stuck.

| The user | What happens |
| --- | --- |
| types in the Terminal | It waits in the queue. When the command is over, it shows after the prompt and runs, as if it was typed then |
| presses Ctrl+C | What waits in the queue is thrown away. The command goes on: nothing can stop one yet, which is why `sleep` is capped at 60 seconds. Over the serial port Ctrl+C does nothing once 256 keys wait, because the port is not read then |
| types `halt` or `reboot` | It waits like any other line. So neither ever finds another command running, and the check for unsaved text needs to know only about windows |
| scrolls back | The view stays on its lines while the command prints below them |
| closes or minimizes the Terminal | The command goes on, and its output is there when the Terminal is back |
| changes the theme or the resolution | It happens at once. The question whether to keep a resolution gets its answer, or runs out, on time |
| deletes or replaces a file that the command reads | The command reads the old file [to its end](filesystem.md#in-use-moved-removed) |
| changes, adds, renames or deletes something in what `cp -r` or `mv` takes, or `rm -r` removes | Files and the Text Editor say "a command is still using it", and nothing changes ([`vfs_keep`](filesystem.md#in-use-moved-removed)). A text stays in the editor, and can be saved once the command is over |
| does that with the copy that `cp` or `mv` is making, `copy0.tmp` | The same. With `mv` it goes on until the original is gone, also when the copy has its name already. So a copy is complete, and `mv` to another file system removes only what it has copied |
| gives another file the name that `cp` or `mv` is going to use | That file stays. At its end the command says `already exists`: the source is whole, and the unfinished copy is removed. Only a file that had the name when the command began is replaced |
| renames or deletes a folder that has one of these in it | The same, and nothing in the folder is deleted |
| deletes something else in Files | It goes, though the command changes files all the time ([Files](apps.md#files)) |

Commands: `help`, `about`, `clear`, `echo`, `uptime`, `mem`, `free`, `vm`, `threads`,
`heaptest`, `threadtest`, `usertest`, `fstest`, `color`, `theme`, `accent`, `wallpaper`, `clock`,
`mouse`, `widgets`, `sleep`, `disks`, `disktest`, `crash`, `reboot`, `halt`, and for files `ls`,
`cd`, `pwd`, `cat`, `touch`, `mkdir`, `rm`, `cp` and `mv`. The [README](../../README.md#shell)
describes each one.

### Leaving

`halt` and `reboot` end the session, so first they ask the windows whether one of them holds
something unsaved (`wm_unsaved` in the [window manager](window-manager.md)), hidden ones too. If
so, they name it and do nothing else:

```text
> halt
one.txt is not saved in the Text Editor. Save it, or use "halt now".
```

A text whose file is no longer there counts too, because the editor has the only copy of it. After
`mv one.txt better.txt` nothing would be lost, but the editor does not follow a file to its new
name, so `halt` names `one.txt` then as well. Saving would make a second file with the old name:
close the window with Don't save, or use `halt now`. If the disk with the file has failed, the text
counts too, because nobody can tell whether the file is still there.

`halt now` and `reboot now` go on in any case. Then both save the
[settings](apps.md#saved-settings), wait until no other thread is in the middle of a change to a
file, and flush the disks (`vfs_stop`). All of it is one request to `main`, so nothing can
become unsaved between the question and the end. Without the desktop there are no windows, so
nothing is in the way. Closing the QEMU window asks nobody.

### Files and directories

`shell/files.c` has the commands for files, on top of `fs/vfs.h`
([File systems](filesystem.md)). They have a table of their own, with how many arguments each
takes and whether it knows `-r`; `files_run` checks both before it calls the command. `cp` and
`mv` are in `shell/transfer.c`, and `shell/path.c` has the shell's current directory. What others
can use too is in `fs/`: `struct path` in `path.c`, current directories in `cwd.c`, and removing a
whole tree in `tree.c`.

```text
> mkdir docs "my files"
> cd docs
> touch a b
> cp a b "../my files"
> cp a ./a
cp: ./a: is the source itself
> mv ../docs ../papers
> pwd
/papers
> ls . "../my files"
.:
         0  a
         0  b

../my files:
         0  a
         0  b
> rm -r ../papers
rm: ../papers: is the current directory or contains it
```

- **Arguments.** Spaces separate them, and `'...'` or `"..."` keeps spaces in one. There is
  no backslash escape. `-r` can stand anywhere, and `--` ends the options, for names that
  start with `-`.
- **Errors** are `<command>: <path>: <reason>`, with the path as it was typed. Most reasons
  come from `vfs_error_text`. A command goes on with its other arguments after an error.
- **Current directory.** The shell keeps an absolute path and puts it in front of relative
  ones. `cd` checks that the path leads to a directory and takes `.` and `..` out of it; `cd`
  alone goes to `/`.
  - `mv` of the current directory, or of one above it, takes it along, so `pwd` prints the
    new path. Together with other sources it is refused, and then nothing moves at all: the
    relative paths after it would lead somewhere else, and `mv` could replace a file that
    nobody named.
  - `rm` refuses to remove it, one above it, or `/`. So does `mv` to another file system.
  - It is a path and not a hold on the directory. If something other than the shell removes
    or renames the directory, `pwd` and every relative path say `no such file or directory`
    until the next `cd` with an absolute path. No command falls back to another directory.
  - `cp` and `mv` with such a relative path do nothing at all and say `the current directory is
    gone`. Otherwise `mv /q/docs b /p` could bring `/p/docs` back, and `b` would suddenly be a
    file in it.
- **`ls`** prints one entry on each line, with the size in bytes, in the file system's order.
  A directory has `-` for its size and a slash after its name. All names are listed, also those
  that start with a dot.
- **`cat`** prints text. A byte that is neither printable ASCII nor a tab or line end becomes
  `?`, because the console mirrors everything to the serial port, where an escape sequence
  would reach the terminal at the other end. `\r\n` is a line end. If the file does not end with
  one, `cat` adds it, so the prompt starts on a new line.
- **`touch`** makes an empty file and leaves one that exists alone: the VFS keeps no times.
- **`cp` and `mv` replace an existing file without asking,** as on Unix. A command has no way
  to ask, and refusing would only teach people to run `rm` first, which is less safe. Instead,
  accidents are caught:
  - A source that is the target itself is refused, whatever the paths look like. `vfs_same`
    tells, so it holds on FAT32 for `Foo` and `foo` too, where `mv Foo foo` changes the
    spelling.
  - Two sources of one command never land on each other. `mv a/x b/x dir` moves the first
    and refuses the second, and `mv a/x dir/x dir` moves neither.
  - Only a file replaces a file. Directories are never replaced or merged.
  - Only a file that was there when the command began is replaced, and not another one that has got
    its name since: whoever typed the command did not know of it. `look_at_targets` opens those
    files before anything changes, because an open file shows which one it is, and
    `vfs_rename_onto` takes the last step: it replaces that file or none. Each is closed as soon as
    it is replaced, so its space is free for the next copy. If a target cannot be looked at, its
    source is refused with that error.
- **Copies are complete or not there.** The copy is made next to the target under a free name,
  `copy0.tmp` or a higher number, and `vfs_rename_onto` gives it the target's name once every byte
  is written. From its first moment nobody else can change it or put something into it. If anything
  fails, the target is what it was, and the unfinished copy is removed. If that fails too, or the
  copy is not found, `cp` says where to look. When QEMU is closed in the middle, only `copy0.tmp`
  is left. The price is that replacing a file needs room for the old and the new one together.
- **`mv` to another file system** copies in the same way, and removes the source only after
  the copy has its name. Until the source is gone, nobody else can change the copy. If the source
  cannot be removed, `mv` says so, and both are there.
- **Whole trees.** `rm -r`, `cp -r` and `mv` keep the path of where they are and nothing else.
  They go down by adding a name and up by cutting it off. Then `rm -r` starts the directory's
  listing again, and a copy goes on after the entry it came from. So stack and descriptors do
  not grow with the depth, only the path does, on the heap. Each step looks its path up from the
  root, so a very deep tree is slow: 300 levels take a fraction of a second, 1,000 some seconds.
  A directory with very many subdirectories is slow to copy as well, because its listing is read
  from the start again after each of them: 500 take a fraction of a second, 1,000 take 2 seconds
  and 2,000 take 15.
  `cp -r` of a directory into itself is refused, also through a mount point.
- **Mounted file systems.** `rm -r`, and `mv` to another file system, refuse a directory with
  another file system mounted on it or below it before they touch anything. `cp -r` copies what
  is in that file system.
- **Memory.** `rm` of a file with a path of up to 255 bytes needs no memory, so files that
  filled it can always be removed.
- **Long copies.** In the RAM file system a copy only moves memory, but with a disk it can take
  seconds. The desktop [goes on](#while-a-command-runs) meanwhile, and waits only when it needs
  a file itself, for [some milliseconds](threads.md#locks).

There are no wildcards, redirection or tab completion.

### Memory statistics

`mem` and `free` show memory from two sides. The System window shows the second.

- **`mem`** is the boot loader's view: lower and upper memory, the usable RAM below 4 GiB, the
  usable RAM above 4 GiB on a line of its own if there is any (the kernel cannot use it without
  PAE), where the boot loader put its own data and the modules, and the memory map.
- **`free`** is the kernel's view, from the page frame allocator: the total, the used
  frames split into those reserved at boot and those allocated since, and the free ones.
  Each is in KiB, which is exact because frames are 4 KiB, and in MiB. The MiB of total,
  used and reserved are rounded down, and those of free and allocated are what is left, so
  the MiB column adds up the way the KiB column does. Then the kernel heap, in bytes: its
  mapped size, the bytes in use in how many allocations, and the bytes free inside it,
  which add up to the mapped size. The heap's pages are allocated frames already, so its
  free bytes are not free RAM.

With `-m 4G`:

```text
> mem
Lower memory: 639 KiB
Upper memory: 3144576 KiB (3070.8 MiB)
Usable RAM:   3145215 KiB (3071.4 MiB) below 4 GiB
Above 4 GiB:  1048576 KiB (1024.0 MiB), which the kernel cannot use
Boot data:    at 0x00009500
Memory map:
  ...
> free
RAM below 4 GiB, in page frames:
  total        3145212 KiB  3071.4 MiB
  used            5352 KiB     5.2 MiB
    reserved      1476 KiB     1.4 MiB  at boot
    allocated     3876 KiB     3.8 MiB  since boot
  free         3139860 KiB  3066.2 MiB
Kernel heap (counted in allocated): 3149824 bytes mapped
  3146352 bytes in use in 6 allocations, 3472 bytes free
```

The allocator's total is 3 KiB lower than the usable RAM of `mem`: QEMU's first usable entry
ends at 639 KiB, and the allocator counts only the 159 whole frames in it. Both read 3071.4
MiB. The allocated memory is the heap's 3076 KiB, almost all of it the desktop's 3 MiB back
buffer, 768 KiB for the [kernel's page tables](memory.md#paging), and the stacks of two threads.
The other five allocations are the root file system, the desktop's windows and those threads.

### Disk commands

`disks` lists the [disks](drivers.md#disks) with their model, size and place. The second line
says how much space there is for files, or why the disk is not mounted
([FAT32 disks](fat32.md#which-disks)):

```text
> disks
Disk 0: QEMU HARDDISK, 512.0 MiB (1048576 sectors), primary master
  FAT32 at /disk, 510.9 MiB, 510.9 MiB free
```

`halt` and `reboot` have the disks write out their own caches first
([Leaving](#leaving)).

`disktest` (`shell/disktest.c`) checks a disk through the block device interface.

- **`disktest <disk>`** only reads, so it is safe on any disk. It checks that requests past the
  end are refused, reads the first 8 MiB and prints how long that took, and names sectors that
  cannot be read.
- **`disktest <disk> write <n>`** writes pattern `n`, 0 to 9999, to up to five areas between the
  second sector and the last, flushes, and prints which sectors it wrote.
- **`disktest <disk> check <n>`** checks that pattern `n` is there, also after a restart.

`write` and `check` refuse every disk whose first sector does not start with the line
`QWERTY OS TEST DISK`. Nothing in Qwerty OS writes that line, and no disk with partitions or a
file system starts with it, so running `write` by accident changes nothing. This makes a
test disk, on Linux:

```sh
truncate -s 64M test.img
printf 'QWERTY OS TEST DISK\n' | dd of=test.img conv=notrunc
make run DISK=test.img
```

Each sector of the pattern is 32 lines of text, `<pattern> <sector> <line>`, the last two in
hexadecimal, so the image can be checked from outside as well.
