# Drivers

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

Each driver is a `.c`/`.h` pair in `drivers/` (the PIC and the power code are in
`arch/x86/`). The timer, the keyboard and the mouse are interrupt driven. The rest are polled.

| Driver | File | I/O ports and memory | IRQ |
| --- | --- | --- | --- |
| PIT | `timer.c` | `0x40` channel 0 data, `0x43` mode | 0 |
| PS/2 keyboard | `keyboard.c` | `0x60` data, `0x64` status | 1 |
| PS/2 mouse | `mouse.c` | `0x60` data, `0x64` status and command | 12 |
| CMOS real-time clock | `rtc.c` | `0x70` register index, `0x71` data | polled |
| COM1 serial port | `serial.c` | `0x3F8`-`0x3FF` | polled |
| PCI | `pci.c` | `0xCF8` address, `0xCFC` data | none |
| Bochs display adapter | `bga.c` | `0x1CE` index, `0x1CF` data; framebuffer at PCI BAR 0 | none |
| VGA | `vga.c` | `0x3D4`/`0x3D5` CRT controller, `0x3C4` sequencer, `0x3CE` graphics controller; memory at `0xA0000` and `0xB8000` | none |
| IDE disks | `ata.c`, behind `block.c` | `0x1F0`-`0x1F7` and `0x3F6` primary channel, `0x170`-`0x177` and `0x376` secondary | polled |
| 8259 PIC | `arch/x86/pic.c` | `0x20`/`0x21` master, `0xA0`/`0xA1` slave | |
| Reboot and power-off | `arch/x86/power.c` | `0x64` 8042 status and command; `0x604` and `0xB004` ACPI PM1a control | |

- **PIT.** Channel 0 in mode 3 with divisor `1193182 / 100`, so IRQ 0 fires 100 times a second,
  increments `ticks` and lets the [scheduler](threads.md#scheduler) end the current thread's
  turn. `timer_sleep_ms` lets other threads run and never ends too early: it rounds up to whole
  10 ms ticks and waits for one more, because the first can come at once.
- **Keyboard.** Scan code set 1, US layout. Tracks Shift, Ctrl and Caps Lock; Ctrl plus a
  letter arrives as 1-26. Keys that are not characters arrive as codes above `0x7F`, which
  the shell ignores as it ignores every non-ASCII byte: the arrows (`KEY_UP`, `KEY_DOWN`,
  `KEY_LEFT`, `KEY_RIGHT`), `KEY_HOME`, `KEY_END`, `KEY_PAGE_UP`, `KEY_PAGE_DOWN` and
  `KEY_DELETE`, which come with the `0xE0` prefix, and Shift+Tab as `KEY_BACKTAB`. The other
  keys with the prefix, such as keypad `/` and Enter, are ignored, and so is every key
  release after it but those of right Ctrl and the Windows keys. The fake Shift presses and
  releases that keyboards send around the arrows, depending on Num Lock, are dropped before
  anything else looks at them. The IRQ handler skips bytes that the controller marks as mouse
  data.
- **Repeats.** A keyboard repeats a key that is held down by sending its press again. The handler
  keeps a mark for each key that is down (`down`), so a press of a key that is down already is a
  repeat, whatever other keys were tapped since. `keyboard_repeated` says whether the key
  polled last was one. If the release of a key gets lost, its mark would stay and make the next
  press a repeat, which a button ignores. So a press that comes more than 1.25 seconds after the
  key's last code (`REPEAT_TICKS`) is a new one: a keyboard waits at most 1 second before it
  repeats a key.
- **Shift and Ctrl with the keys that move.** The arrows, Home, End, Page Up and Page Down have
  `KEY_SHIFT` and `KEY_CTRL` added to their code while the key is held, so a program can select
  text with Shift+Right. That is decided when the key is pressed, not when it is read. The
  widgets and the start menu leave the two out with `KEY_PLAIN(c)`: Shift+Down moves a list like
  Down. With both keys of a pair held, letting go of one leaves the other.
- **Start menu keys.** `KEY_START` stands for either Windows key and for Ctrl+Esc. A Windows
  key sends it on the release, and only if no other key was pressed since it went down, so
  that a later shortcut can combine it with another key; until then the other key arrives as
  if it were pressed alone. For that the handler remembers the key pressed last
  (`last_pressed`). Ctrl+Esc sends it on the press of Esc, instead of the Escape character.
  What Esc stands for is decided then (`esc_starts`), so while it is held down its repeats do
  nothing, even once Ctrl is let go. Ctrl+Shift+Esc is still Escape. The desktop opens and
  closes the [start menu](apps.md#app-registry-and-start-menu) with the code; in text mode it
  reaches the shell, which ignores it.
- **Mouse.** `mouse_init` enables the aux port, turns on IRQ 12 in the controller
  configuration byte, and sends "set defaults" (`0xF6`) and "enable streaming" (`0xF4`)
  through the `0xD4` prefix. The IRQ handler assembles 3-byte packets, resynchronizes on bit
  3 of the first byte, drops packets with an overflow bit, sign-extends the 9-bit deltas and
  flips Y so that +Y points down the screen. `mouse_poll` scales each movement by the
  pointer speed (see [Settings and change listeners](apps.md#settings-and-change-listeners)).
- **Input queues.** The keyboard fills a 128-entry ring of characters and key codes,
  the mouse a 64-entry ring of events. Each has one producer and one consumer: the IRQ
  handler only moves `head`, the reader only moves `tail`, so neither needs a lock. When a
  queue is full, new input is dropped. Each key and event has the tick when it came, because the
  desktop can be busy for a while before it reads them (`tick` in `struct mouse_event`;
  `mouse_next_tick` and `keyboard_next_tick` say which queue is first). After each key or event
  the handler calls `input_arrived` (`drivers/input.c`), which wakes the thread that waits for
  input.
- **RTC.** Waits for the update-in-progress flag to clear and reads seconds, minutes and
  hours until two reads in a row agree. Converts from BCD and from 12-hour format when
  status register B says so. `rtc_now` also reads the date, for the times of files on a disk, and
  always returns one that exists. QEMU keeps the RTC in UTC unless it runs with
  `-rtc base=localtime`, which the Makefile passes.
- **Serial.** COM1 at 38400 baud, 8N1, FIFOs on, no interrupts. Output turns `\n` into
  CR LF and `\b` into backspace, space, backspace. Input turns CR into `\n` and DEL into `\b`.
  If the line does not drain within 100,000 looks at its status, the character is dropped, and
  so is each one after it at the first look, until the line drains again: a serial port that
  nobody reads slows a command down once and not for every character.
- **PCI.** Configuration mechanism #1. `pci_find_device(vendor, device)` scans all 256
  buses and 32 slots, and functions 1-7 only for multi-function devices.
- **Bochs display adapter.** `bga_detect` accepts IDs `0xB0C2`-`0xB0CF` (versions with
  32-bit color). `bga_set_mode` disables the adapter, writes width, height and depth,
  enables it with the linear framebuffer, and reads the mode back to check it, the enabled
  bit too. `bga_get_limits` asks for the largest width and height (IDs from `0xB0C3`) and
  for the video memory (from `0xB0C5`; VirtualBox answers as `0xB0C4` and uses that register
  for something else). What an adapter does not tell is 0. Asking puts it into text mode. The
  framebuffer address is BAR 0 of PCI device `1234:1111` (QEMU and Bochs) or `80EE:BEEF`
  (VirtualBox), with the flag bits masked off; without either it falls back to `0xE0000000`.
- **VGA.** Moves the text-mode cursor, and copies the 8x16 font out of plane 2 by switching
  the sequencer and graphics controller to flat access for the copy and back afterwards.

## Disks

File systems and the shell reach a disk through the block device interface,
`drivers/block.h`, and never through its driver, so another kind of disk can be added without
changing them. The IDE driver, `drivers/ata.c`, is the only one so far.

### Block devices

A block device is a run of 512-byte sectors with a model name. The driver fills in a
`struct block_device` with its `read`, `write` and `flush` functions and calls
`block_register`. Users call these:

| Function | What it does |
| --- | --- |
| `block_count()`, `block_get(i)` | The disks, in the order they were found |
| `block_read(dev, sector, count, buf)` | Reads 1 to `BLOCK_MAX_SECTORS` (128) sectors |
| `block_write(dev, sector, count, buf)` | Writes them; returns 0 once the disk has accepted them all |
| `block_flush(dev)` | Has the disk write out its own cache |
| `block_error_text(error)` | An error code in words |

```c
struct block_device *disk = block_get(0);       /* NULL without a disk */
uint8_t sector[BLOCK_SECTOR_SIZE];
if (disk && disk->sectors > 100) {
    int error = block_read(disk, 100, 1, sector);
    if (error)
        kprintf("sector 100: %s\n", block_error_text(error));
}
```

Every function returns 0 or a negative code:

| Code | Meaning |
| --- | --- |
| `BLOCK_ERR_INVALID` | No sectors, more than 128, or interrupts are off. Nothing happened |
| `BLOCK_ERR_RANGE` | Past the end of the disk. Nothing happened |
| `BLOCK_ERR_IO` | The disk reported an error, such as a sector it cannot read |
| `BLOCK_ERR_TIMEOUT` | The disk did not answer in time |
| `BLOCK_ERR_GONE` | It did not answer after a reset either, and is not asked again |

- **Finished writes.** The kernel keeps no copy of what it writes. When `block_write` returns
  0, the drive has the data, and closing QEMU's window does not lose it. The drive may still
  hold it in a cache of its own, which only a power cut can lose; `block_flush` returns once
  that cache is written out. In QEMU a flush makes the host write the image to its disk, which
  took 1 to 15 ms, against 1 ms or less for a write of 4 KiB. So `block_write` does not flush by
  itself, and a file system flushes at the points that matter to it.
- **One at a time.** Any thread may call. A [mutex](threads.md#locks) for all disks keeps the
  calls apart, because two drives on a channel share its registers.
- **Long transfers.** Other threads have their turns during a call, but one that needs a disk
  waits for the end of it. A call moves at most 128 sectors, 64 KiB, which is the largest
  cluster of FAT32 and takes about 5 ms in QEMU without KVM (13 to 17 MB/s). Code that moves
  more calls again for each piece.
- **Interrupts stay on** during a transfer, so the clock runs, and keys and mouse movements
  wait in their queues. The drive waits for the CPU between any two words, so an interrupt
  cannot make it lose data. With interrupts off a call is refused: the time limits would
  stand still, and an interrupt handler cannot wait for the mutex.

### IDE driver

`ata_init` asks the four drives that the two legacy channels can have, master and slave of the
primary and the secondary channel, to describe themselves with IDENTIFY. It skips channels and
drives that are not there, CD-ROM drives (ATAPI), which refuse the command, and disks with
sectors of another size than 512 bytes. It prints nothing; the shell's `disks` command lists
what it found. Without a disk everything else works as before.

- **Transfers** use PIO with 28-bit sector numbers, which reach the first 128 GiB of a disk. The
  CPU copies every word through the data port. READ and WRITE MULTIPLE move up to 16 sectors in
  QEMU for each wait, six times as fast as one by one; a drive without them gets READ and
  WRITE SECTORS.
- **Waiting.** The drives' own interrupts are off, and the driver polls the status register.
  Each wait has a limit: 1 second for the answer to IDENTIFY, 10 seconds for a command or a block
  of data, because a disk may have to start spinning, and 30 seconds for a flush. Then the driver
  resets the channel, which ends the command, and the call returns `BLOCK_ERR_TIMEOUT`. The reset
  waits up to 10 seconds for each of the two drives, and one that does not come back is given up.
  So a dead disk holds up the desktop once, for up to 50 seconds, and not on every call.
- **Two drives share a cable** and its registers, and a drive that is busy may miss which of
  them is selected. A command could then reach the wrong drive. So the driver selects the drive
  again when nothing is busy, and gives a command only to a drive that reports ready. Whenever a
  wait runs into its limit, also at boot, it resets the channel, so that a late answer to one
  command is never taken for that to the next. After a reset it leaves the drives alone for
  2 ms, as ATA asks.
- **Slow disks at boot.** A disk that answers IDENTIFY has up to 10 seconds to become ready. One
  that does not is left out. If that was the master, the driver waits up to 10 seconds for it to
  come back from the reset before it asks the slave, which cannot be reached until then. So a dead
  drive holds up the boot for up to 12 seconds, or 21 if it stops right after IDENTIFY.
- **Errors.** When the drive reports an error, the command is over and the next one can start.
  The driver does not try again by itself: drives do that on their own.

The drives in QEMU answer at once, so [`make hosttest`](tests.md#host-tests) tests the driver
with simulated ones that are slow or stop.

## Reboot and power-off

`arch/x86/power.c` restarts and switches off the machine. The shell's `reboot` and `halt`
call it, and so can a power menu later:

- **`power_reboot`** turns interrupts off, waits until the 8042 can take a command and
  writes `0xFE` to `0x64`, which pulses the CPU reset line. If the machine is still running,
  it loads an empty IDT and executes `int3`: the triple fault that follows resets the CPU.
- **`power_off`** writes `0x2000` (`SLP_EN` with sleep type 0, soft off) to the ACPI PM1a
  control register: `0x604` on QEMU's `pc` and `q35` machines, where SeaBIOS puts the power
  management registers at `0x600`, and `0xB004` on Bochs and older QEMU. QEMU switches off a
  moment after the write, so `power_off` waits for 200000 writes to port `0x80` (about 0.2 s
  on real hardware, about 10 ms in QEMU without KVM) and returns only if the machine is still
  running. `halt` then prints `It is now safe to turn off your computer.` and stops the CPU.
  Real hardware needs the port and sleep type from the ACPI tables, which the kernel does not
  read yet.

`io_wait` writes to port `0x80` for a short delay between PIC commands and in `power_off`.
