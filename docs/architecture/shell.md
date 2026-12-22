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
| GUI | `term_cells`, a RAM buffer in `gui/gui.c` | Drawn by the Terminal window as a 2-pixel underline |

`console_use_buffer` copies the text screen into the RAM buffer and switches to it, so the
boot messages appear in the Terminal window. `console_use_vga` switches back.

- **Serial mirror.** `console_putchar` writes every character to the grid and to COM1. A
  serial terminal cannot be cleared, so `console_clear` sends it a newline instead.
- **Dirty rows.** Every change widens a range of changed rows. The GUI collects the range
  with `console_take_dirty` and repaints only those rows of the Terminal window.
- **Formatted output.** `kprintf` passes its arguments to `vformat` in `lib/printf.c`, which
  hands each character to an emit function. `ksnprintf` uses the same engine to write into a
  string. Both support `%c %s %d %i %u %x %p %%` with the `0` flag and a width.
- **Input.** `console_getchar` (text mode only) returns the next key from the keyboard queue
  or the serial port. While there is none, it runs `cli` (`irq_disable`), checks the keyboard
  queue again and then `sti; hlt` (`irq_enable_and_halt`). `sti` takes effect after the next
  instruction, so an IRQ cannot slip in between the check and `hlt`. The serial port has no
  IRQ; the 100 Hz timer wakes the CPU to poll it. These helpers and `irq_enable` are in
  `arch/x86/cpu.h`, so the console, the GUI, the timer and `kernel_main` have no inline
  `cli`, `sti` or `hlt`.
- **Flush hook.** `console_flush` calls a hook that the GUI sets to repaint the screen. The
  panic screen and `halt` call it, so their last words reach the screen before the CPU stops.

## Shell

`shell/shell.c` is a kernel-mode command interpreter. It does not read input itself:
`shell_input(c)` takes one character at a time, from the GUI event loop or from
`console_getchar` in text mode.

- **Line editor.** Printable ASCII is appended to a 128-byte line buffer (127 characters)
  and echoed. Backspace deletes, Ctrl+C drops the line, Ctrl+L clears the screen and reprints
  the line, Enter runs it. Other control characters are ignored.
- **Commands.** A line is split into the command name and the rest, with spaces trimmed.
  The name is looked up in the static `commands` table of `{ name, help, fn }`; an unknown
  name prints `command not found`. `help` prints the table.
- **Adding a command.** Write `static void cmd_name(const char *args)` and add a row to
  `commands`. Output goes through `kprintf`.
- **Blocking.** A command runs inside the event loop, so the desktop stops until it
  returns. That is why `sleep` is capped at 60 seconds until the scheduler arrives in
  v0.5.0.

Commands: `help`, `about`, `clear`, `echo`, `uptime`, `mem`, `free`, `vm`, `heaptest`,
`fstest`, `color`, `theme`, `accent`, `wallpaper`, `clock`, `mouse`, `widgets`, `sleep`,
`crash`, `reboot`, `halt`. The [README](../../README.md#shell) describes each one.

### Memory statistics

`mem` and `free` show memory from two sides. The System window shows the second.

- **`mem`** is the boot loader's view: lower and upper memory, the usable RAM below 4 GiB,
  the usable RAM above 4 GiB on a line of its own if there is any (the kernel cannot use it
  without PAE), and the memory map.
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
Memory map:
  ...
> free
RAM below 4 GiB, in page frames:
  total        3145212 KiB  3071.4 MiB
  used            4164 KiB     4.0 MiB
    reserved      1084 KiB     1.0 MiB  at boot
    allocated     3080 KiB     3.0 MiB  since boot
  free         3141048 KiB  3067.4 MiB
Kernel heap (counted in allocated): 3149824 bytes mapped
  3146208 bytes in use in 5 allocations, 3616 bytes free
```

The allocator's total is 3 KiB lower than the usable RAM of `mem`: QEMU's first usable entry
ends at 639 KiB, and the allocator counts only the 159 whole frames in it. Both read
3071.4 MiB. The allocated memory is the heap's 3076 KiB, almost all of it the desktop's
3 MiB back buffer, and the page table that maps it. The other four allocations are the root
file system and the desktop's windows.
