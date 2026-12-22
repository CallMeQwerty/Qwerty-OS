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
| 8259 PIC | `arch/x86/pic.c` | `0x20`/`0x21` master, `0xA0`/`0xA1` slave | |
| Reboot and power-off | `arch/x86/power.c` | `0x64` 8042 status and command; `0x604` and `0xB004` ACPI PM1a control | |

- **PIT.** Channel 0 in mode 3 with divisor `1193182 / 100`, so IRQ 0 fires 100 times a
  second and increments `ticks`. `timer_sleep_ms` rounds up to whole 10 ms ticks and halts
  between them.
- **Keyboard.** Scan code set 1, US layout. Tracks Shift, Ctrl and Caps Lock; Ctrl plus a
  letter arrives as 1-26. Keys that are not characters arrive as codes above `0x7F`, which
  the shell ignores as it ignores every non-ASCII byte: the arrows (`KEY_UP`, `KEY_DOWN`,
  `KEY_LEFT`, `KEY_RIGHT`), `KEY_HOME`, `KEY_END` and `KEY_DELETE`, which come with the
  `0xE0` prefix, and Shift+Tab as `KEY_BACKTAB`. The other keys with the prefix (right
  Ctrl, keypad `/` and Enter, and the fake Shift presses that keyboards send around the
  arrows while Num Lock is on) are ignored, and so is every key release after it but those
  of the Windows keys. The IRQ handler skips bytes that the controller marks as mouse data.
- **Start menu keys.** `KEY_START` stands for either Windows key and for Ctrl+Esc. A Windows
  key sends it on the release, and only if no other key was pressed since it went down, so
  that a later shortcut can combine it with another key; until then the other key arrives as
  if it were pressed alone. For that the handler remembers the key pressed last
  (`last_pressed`). Ctrl+Esc sends it on the press of Esc, instead of the Escape character.
  What Esc stands for is decided then (`esc_starts`), so while it is held down its repeats do
  nothing, even once Ctrl is let go. Ctrl is the left one, the only one the driver tracks,
  and Ctrl+Shift+Esc is still Escape. The desktop opens and closes the
  [start menu](apps.md#app-registry-and-start-menu) with the code; in text mode it reaches
  the shell, which ignores it.
- **Mouse.** `mouse_init` enables the aux port, turns on IRQ 12 in the controller
  configuration byte, and sends "set defaults" (`0xF6`) and "enable streaming" (`0xF4`)
  through the `0xD4` prefix. The IRQ handler assembles 3-byte packets, resynchronizes on bit
  3 of the first byte, drops packets with an overflow bit, sign-extends the 9-bit deltas and
  flips Y so that +Y points down the screen. `mouse_poll` scales each movement by the
  pointer speed (see [Settings and change listeners](apps.md#settings-and-change-listeners)).
- **Input queues.** The keyboard fills a 128-byte ring buffer of characters and key codes,
  the mouse a 64-entry ring of events. Each has one producer and one consumer: the IRQ
  handler only moves `head`, the reader only moves `tail`, so neither needs a lock. When a
  queue is full, new input is dropped.
- **RTC.** Waits for the update-in-progress flag to clear and reads seconds, minutes and
  hours until two reads in a row agree. Converts from BCD and from 12-hour format when
  status register B says so. QEMU keeps the RTC in UTC unless it runs with
  `-rtc base=localtime`, which the Makefile passes.
- **Serial.** COM1 at 38400 baud, 8N1, FIFOs on, no interrupts. Output turns `\n` into
  CR LF and `\b` into backspace, space, backspace. Input turns CR into `\n` and DEL into `\b`.
- **PCI.** Configuration mechanism #1. `pci_find_device(vendor, device)` scans all 256
  buses and 32 slots, and functions 1-7 only for multi-function devices.
- **Bochs display adapter.** `bga_detect` accepts IDs `0xB0C2`-`0xB0CF` (versions with
  32-bit color). `bga_set_mode` disables the adapter, writes width, height and depth,
  enables it with the linear framebuffer, and reads the mode back to check it. The
  framebuffer address is BAR 0 of PCI device `1234:1111` (QEMU and Bochs) or `80EE:BEEF`
  (VirtualBox), with the flag bits masked off; without either it falls back to `0xE0000000`.
- **VGA.** Moves the text-mode cursor, and copies the 8x16 font out of plane 2 by switching
  the sequencer and graphics controller to flat access for the copy and back afterwards.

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
