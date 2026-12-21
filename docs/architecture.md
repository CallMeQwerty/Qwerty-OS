# Architecture

This document describes how Qwerty OS works today: how it boots, where things sit in memory,
how interrupts reach the drivers, and how the console, the graphics code, the window manager
and the shell fit together. File paths are relative to `src/` unless they say otherwise.

Qwerty OS is a single 32-bit kernel image. Everything runs in ring 0 on one CPU, without
processes. Physical memory is tracked in 4 KiB frames, paging identity-maps RAM with the
first page left out, so a null pointer faults, and the kernel heap lives in the free address
space above RAM. The
[roadmap](../ROADMAP.md) adds the rest; this document will change with it.

## Contents

- [Source tree](#source-tree)
- [Boot flow](#boot-flow)
- [Memory layout](#memory-layout)
- [Physical memory](#physical-memory)
- [Paging](#paging)
- [Kernel heap](#kernel-heap)
- [CPU setup](#cpu-setup)
- [Interrupt path](#interrupt-path)
- [Drivers](#drivers)
- [Console](#console)
- [Graphics](#graphics)
- [Theme](#theme)
- [Wallpaper](#wallpaper)
- [Window manager and event loop](#window-manager-and-event-loop)
- [App registry and start menu](#app-registry-and-start-menu)
- [Widget toolkit](#widget-toolkit)
- [Settings and change listeners](#settings-and-change-listeners)
- [Shell](#shell)
- [Test harness](#test-harness)

## Source tree

| Directory | Contents | Depends on |
| --- | --- | --- |
| `arch/x86/` | Multiboot entry, GDT, IDT and interrupt stubs, 8259 PIC, port I/O, reboot and power-off | `kernel/` (panic output only) |
| `drivers/` | One `.c`/`.h` pair per device | `arch/x86/` |
| `lib/` | Freestanding helpers: `mem*`, `str*`, the `printf` engine, lists of change listeners (`listeners`) | nothing |
| `kernel/` | `kernel_main`, the console, `bootinfo` (what the boot loader reported), the boot memory map, the page frame allocator (`pmm`), paging (`vmm`), the kernel heap (`heap`, with its stress test in `heap_stress.c`), `panic` | `arch/x86/`, `drivers/`, `lib/`; `kernel.c` starts every subsystem |
| `gui/` | `gfx` (drawing), `theme` (colors and sizes), `icons`, `wm` (window manager), `widget` (widget toolkit), `desktop` (background) and `wallpaper` (its wallpapers), `taskbar` and `clock` (its clock format), `app` (the app registry), `startmenu`, and `gui` (start-up and event loop) | `drivers/`, `kernel/`, `lib/`, `shell/`; `gui.c` also `apps/` |
| `apps/` | The apps, one `.c`/`.h` pair each with the app's window and its `struct app`: Terminal, System, Welcome, Widgets, Settings | `drivers/`, `gui/`, `kernel/`, `lib/`, `shell/` |
| `shell/` | Line editor and built-in commands | `arch/x86/`, `drivers/`, `gui/theme`, `gui/wallpaper`, `gui/clock`, `kernel/`, `lib/`; `apps/widgets` |

Dependencies point one way: `lib/` at the bottom, then `arch/x86/` and `drivers/`, then the
console, then `gui/` and `shell/`, then `apps/` on top, with `kernel_main` starting
everything. There are three back edges. The exception handler in `arch/x86/idt.c` stops the
kernel through `panic_regs` in `kernel/panic.c`. `gui/gui.c` registers the apps and opens
their first windows at boot, and calls `terminal_sync` from the event loop and
`terminal_window` from the panic hook; the rest of `gui/`, the start menu included, knows
the apps only through the registry. The
shell's `widgets` command opens the Widgets window through `apps/widgets`. The shell's
`theme` and `accent` commands use `gui/theme`, which depends only on `lib/`, its
`wallpaper` command uses `gui/wallpaper`, which draws through `gfx` but in text mode only
records the choice, its `clock` command `gui/clock` and its `mouse` command the mouse
driver.
Headers are included by their path from `src/`, for example `#include "drivers/pci.h"`.

## Boot flow

```mermaid
flowchart TD
    loader["Boot loader: GRUB or qemu -kernel"] -->|"finds the Multiboot header, loads the ELF at 1 MiB"| start["_start in arch/x86/boot.asm"]
    start -->|"sets up the stack, passes magic and info pointer"| main["kernel_main in kernel/kernel.c"]
    main --> console["console_init: COM1, clear the VGA text screen"]
    console --> magic{"Multiboot magic correct?"}
    magic -->|no| stop["Print an error and halt"]
    magic -->|yes| cpu["gdt_init, pic_init, idt_init"]
    cpu --> pmm["pmm_init: frame bitmaps from the memory map"]
    pmm --> selftest{"pmm_self_test passed?"}
    selftest -->|no| pmmstop["Panic: print why and halt"]
    selftest -->|yes| vmm["vmm_init: identity-map RAM, paging on"]
    vmm --> vmmtest{"vmm_self_test passed?"}
    vmmtest -->|no| vmmstop["Panic: print why and halt"]
    vmmtest -->|yes| heap["heap_init: the heap's place above RAM"]
    heap --> heaptest{"heap_self_test passed?"}
    heaptest -->|no| heapstop["Panic: print why and halt"]
    heaptest -->|yes| drivers["timer_init, keyboard_init, mouse_init"]
    drivers --> sti["sti, print the boot messages"]
    sti --> gui["gui_run"]
    gui --> bga{"Bochs display adapter?"}
    bga -->|yes| desktop["1024x768 desktop and event loop, never returns"]
    bga -->|no| text["Text mode: shell_init, then read keys forever"]
```

1. **Multiboot header.** `arch/x86/boot.asm` puts a Multiboot v1 header in the `.multiboot`
   section: magic `0x1BADB002`, flags `ALIGN | MEMINFO` (page-aligned modules, and memory
   information in the boot info), and the checksum. `linker.ld` (in the repository root)
   places that section first in `.text`, so it lands within the first 8 KiB of the file
   where the boot loader looks for it.
2. **Boot loader.** GRUB or QEMU's `-kernel` loader reads the ELF program headers, loads the
   kernel at 1 MiB and jumps to `_start` in 32-bit protected mode with paging off, `EAX` set
   to `0x2BADB002` and `EBX` pointing to the Multiboot information structure.
3. **`_start`.** Points `ESP` at the top of a 16 KiB stack in `.bss`, aligns it to 16 bytes,
   pushes `EBX` and `EAX` and calls `kernel_main(magic, mbi)`. If `kernel_main` ever returns,
   `_start` halts with interrupts off.
4. **`kernel_main`** (`kernel/kernel.c`) brings the system up in this order:

   | Step | Call | What it does |
   | --- | --- | --- |
   | 1 | `console_init()` | Sets up COM1 and clears the VGA text screen, so every later message is visible on both |
   | 2 | magic check | Without the Multiboot magic, prints an error in white on red and halts. With it, `bootinfo_save(mbi)` keeps the boot loader's name for the System window |
   | 3 | `gdt_init()` | Loads the flat GDT and reloads every segment register |
   | 4 | `pic_init()` | Moves IRQ 0-15 to vectors 32-47 and masks them all |
   | 5 | `idt_init()` | Points vectors 0-47 at the assembly stubs and loads the IDT |
   | 6 | `pmm_init(mbi)` | Builds the page frame bitmaps from the memory map and reserves low memory, the kernel and the Multiboot data; see [Physical memory](#physical-memory) |
   | 7 | `pmm_self_test()` | Allocates and frees every free frame. It needs every frame free, so it runs before anything else can allocate. If it fails, `panic` prints why and halts |
   | 8 | `vmm_init()` | Builds the page directory, identity-maps RAM without the first page and turns paging on; see [Paging](#paging) |
   | 9 | `vmm_self_test()` | Maps, checks and unmaps a test page. If it fails, `panic` prints why and halts |
   | 10 | `heap_init()` | Places the kernel heap at the start of the free window above RAM; see [Kernel heap](#kernel-heap). Nothing is mapped until something allocates |
   | 11 | `heap_self_test()` | Allocates, resizes and frees a few blocks and checks that damage is detected. If it fails, `panic` prints why and halts |
   | 12 | `timer_init()` | PIT at 100 Hz, unmasks IRQ 0 |
   | 13 | `keyboard_init()` | Drains the PS/2 output buffer, unmasks IRQ 1 |
   | 14 | `mouse_init()` | Enables the PS/2 aux port and the mouse, unmasks IRQ 12. It polls the controller, so it must run before `sti` |
   | 15 | `sti` | Interrupts on |
   | 16 | `kprintf` | Prints the version, `GDT, IDT, PIC, paging, timer, keyboard and mouse ready.`, the usable memory below 4 GiB (and on a line of its own any above it, which the kernel cannot use), `Page frames: <free> of <total> free, self-test passed.` and `Kernel heap at <address>, self-test passed.` |
   | 17 | `gui_run(mbi)` | Starts the desktop; returns only if the desktop cannot run |
   | 18 | fallback | Prints that it stays in text mode, and why: no display adapter, or an adapter whose framebuffer, back buffer or mode switch failed. Then starts the shell and feeds it `console_getchar()` forever |

5. **`gui_run`** (`gui/gui.c`) checks for the Bochs display adapter. If there is one, it moves
   the console into a RAM buffer (keeping the boot messages), copies the 8x16 font out of VGA
   memory while the card is still in text mode, maps the framebuffer (`vmm_map_device`),
   allocates the back buffer from the heap and switches to 1024x768x32. If any of that
   fails, it moves the console back to the VGA text screen and returns. Otherwise it applies
   the theme (cursor colors), registers the apps and opens the Terminal, System and Welcome
   windows, installs the repaint hooks for theme switches and for panics, prints the
   `Graphics:` line, starts the shell, paints the whole screen and enters the event loop.

## Memory layout

Paging is on, but it identity-maps RAM and the devices: a pointer's virtual address is its
physical address, and the GDT segments are flat. The kernel reaches the VGA memory, the
framebuffer and the boot loader's data through plain pointers. The kernel heap is the one
exception: its pages sit above RAM, at addresses that are not the frames behind them. The
addresses that are not mapped fault: the first 4 KiB, the part of the window between RAM and
the framebuffer that the heap does not use, and everything above the framebuffer.
[Paging](#paging) has the details.

| Address | What is there |
| --- | --- |
| `0x00000000` | Real-mode IVT, and the BIOS data area at `0x400`-`0x4FF`. Not mapped: a null pointer faults |
| `0x000A0000` | VGA plane memory window. Read once at boot to copy the font |
| `0x000B8000` | VGA text buffer: 80x25 cells of character and attribute |
| `0x00100000` (1 MiB) | Kernel `.text`, with the Multiboot header first |
| next 4 KiB boundary | `.rodata` |
| next 4 KiB boundary | `.data` |
| next 4 KiB boundary | `.bss`: the 16 KiB boot stack, the IDT, the two 128 KiB page frame bitmaps, the page directory and the first page table, the terminal cells, the font, driver queues |
| `kernel_end` | End of the image, `.bss` included; `linker.ld` defines it and `kernel_start` (1 MiB) |
| end of RAM | With `-m 3G`, `0xBFFE0000`; mapped up to the next 4 MiB boundary, `0xC0000000` |
| `0xC0000000` with `-m 3G` | The kernel heap: the first 4 MiB boundary above RAM, growing up as it needs pages. The desktop's 3 MiB back buffer is its biggest block |
| PCI BAR 0 of the display adapter | Linear framebuffer, `0xFD000000` in QEMU; the 4 MiB from there are mapped, uncached. It ends the heap's window |
| wherever the boot loader put it | Multiboot information, memory map, command line and boot loader name, read in place. QEMU puts the first two below 1 MiB and the strings in the frame after `kernel_end` |

`linker.ld` aligns every section to 4 KiB and discards `.comment`, `.note` and `.eh_frame`.
In a current build `.text` is about 33 KiB, `.rodata` about 8 KiB and `.data` under 1 KiB;
`.bss` is about 300 KiB, most of it the frame bitmaps, so the image ends at about 1.3 MiB
(`size -A build/kernel.elf` shows the exact numbers).

Things to keep in mind:

- **Static or heap.** Buffers whose size depends on what the machine has, such as the back
  buffer sized to the screen mode, come from the [kernel heap](#kernel-heap). What has to
  exist before the heap (the frame bitmaps, the page directory, the boot stack), what
  interrupt handlers use (the keyboard and mouse queues) and what has a fixed size by
  design (the 80x25 terminal cells, the 4 KiB font, the shell's 128-character line, the
  three built-in windows) stays static.
- **No stack guard page.** The boot stack sits at the start of `.bss`, so a stack overflow
  silently overwrites `.data` and `.rodata` below it. Paging protects only the addresses it
  leaves unmapped; all of RAM, the kernel included, is writable.
- **Usable RAM** comes from the Multiboot memory map (`memory_usable` in
  `kernel/memory.c`): the sum of all type 1 (usable) entries, or `mem_lower + mem_upper` if
  there is no map, in KiB and split at 4 GiB. Without PAE the kernel can use only the RAM
  below 4 GiB. With QEMU's `-m 3G` that is 3,145,215 KiB (3071.4 MiB) and nothing above;
  with `-m 4G` the same below and 1 GiB above. `memory_mib_tenths` turns KiB into tenths of
  a MiB, rounded down; the boot line, `mem`, `free` and the System window all show MiB
  through it, so the same amount reads the same everywhere. Where MiB values have to add
  up (used and free to the total), the free part is the total's tenths minus the used
  part's, not rounded on its own.

## Physical memory

`kernel/pmm.c` is the page frame allocator. It hands out physical memory in frames of
4 KiB, the unit that paging maps. Addresses are `uint32_t` physical addresses: without PAE
the CPU cannot reach RAM above 4 GiB, so the allocator ignores it (with `-m 4G` QEMU puts
1 GiB there, which `mem` shows on a line of its own and the allocator does not count).

- **Bitmaps.** Two bitmaps in `.bss` hold one bit for each of the 1,048,576 frames below
  4 GiB. A bit set in `used` means the frame cannot be handed out now: it is allocated,
  reserved or not RAM. A bit set in `reserved` means it can never be handed out. `reserved`
  is a subset of `used`; keeping it apart lets `pmm_free_frame` tell a double free from the
  free of a frame that was never handed out.
- **`pmm_init(mbi)`** starts with every frame marked not RAM. Each available (type 1) entry
  of the memory map frees the frames it covers completely, then every other entry takes back
  each frame it touches, so overlapping entries cannot turn reserved memory into RAM.
  Without a memory map, `mem_lower` and `mem_upper` stand in for it. Then it reserves every
  frame that overlaps:

  | Range | Why |
  | --- | --- |
  | 0 to 1 MiB | Real-mode IVT, BIOS data, EBDA, VGA memory and ROMs |
  | `kernel_start` to `kernel_end` | The kernel image with its `.bss`, which holds the bitmaps themselves |
  | Multiboot information, memory map, command line, boot loader name | The kernel reads them in place long after boot: `mem`, `about`, the System window |
  | Modules, their list and their command lines | Nothing uses modules yet, but a boot loader may pass them |

- **`pmm_alloc_frame()`** marks the lowest free frame used and returns its address. It scans
  `used` 32 frames at a time, starting at a word below which no frame is free. It returns 0
  when memory runs out (frame 0 is always reserved) and does not clear the frame.
- **`pmm_free_frame(addr)`** refuses an address that is not 4 KiB aligned, a reserved frame or
  one that is not RAM, and a frame that is already free: it prints
  `pmm_free_frame: <address> is <reason>`, returns -1 and leaves the bitmaps as they were.
- **Counts.** `pmm_total_frames()` counts the frames of usable RAM, `pmm_used_frames()` the
  ones among them that are reserved or allocated, and `pmm_free_frames()` the rest.
  `pmm_reserved_frames()` is the part of the used frames that `pmm_init` reserved; the rest
  of them are allocated. Holes, ROM and device memory are in none of the counts. With
  `-m 3G` there are 786,303 frames, and about 250 are reserved at boot: 159 of low memory,
  the kernel image, and the frame with QEMU's command line and boot loader name.
  `pmm_ram_end_frame()` is one past the highest frame of RAM; paging maps RAM up to it.
  The shell's `free` and the System window show these counts (see [Shell](#shell)).
- **Self-test.** `pmm_self_test()` needs every frame free, so `kernel_main` runs it right
  after `pmm_init`. It checks that every range in the table above is reserved, modules
  included, allocates every free frame (each must be aligned, not reserved and above the
  one before), checks that memory has run out, frees them all, and checks that the bitmaps
  and counts are back where they started. Then it checks that an unaligned address inside
  an allocated frame, a double free, frame 0, a kernel frame and a frame of the BIOS ROM are
  refused. It reads and writes only the bitmaps, never the frames, and takes about 0.1 s
  under QEMU without KVM. A failed self-test can leave the bitmaps in any state, so the
  kernel panics.

Interrupt handlers do not allocate and there is one CPU, so the allocator has no lock. Paging
identity-maps the kernel, so `kernel_start` and `kernel_end` are physical addresses too;
when the kernel moves to `0xC0000000` in v0.5.0, the allocator has to subtract that offset
from them.

## Paging

`kernel/vmm.c` builds one page directory, the kernel's, and turns paging on right after the
page frame allocator's self-test. It uses 32-bit paging without PAE, with 4 MiB pages (PSE)
where it can. Virtual addresses are `uintptr_t`, physical addresses `uint32_t`.

| Virtual addresses | Mapped to | How |
| --- | --- | --- |
| `0x00000000`-`0x00000FFF` | Not mapped: a null pointer faults | |
| `0x00001000`-`0x003FFFFF` | The same physical addresses: low memory and the start of the kernel | 4 KiB pages in `low_table`, a page table in `.bss` |
| `0x00400000` to the end of RAM, rounded up to 4 MiB | The same physical addresses: the rest of the kernel and all RAM | 4 MiB pages, one page directory entry each and no page tables |
| From there up to the framebuffer: the free window | The kernel heap's pages from the bottom up, each backed by any free frame; the rest is not mapped | 4 KiB pages through `vmm_map`, with page tables from `pmm_alloc_frame` |
| The framebuffer, rounded out to 4 MiB | The same physical addresses | 4 MiB pages, uncached, mapped by `gfx_init` through `vmm_map_device` |
| Above the framebuffer | Not mapped | |

With `-m 3G`, RAM is mapped up to `0xC0000000`, the heap from there, and the framebuffer
from `0xFD000000` to `0xFD3FFFFF`. Everything is mapped read/write, for ring 0 only. RAM
and the heap are cached as usual; device memory is not. With `-m 4M`, `low_table` maps all
of RAM and the heap starts at `0x00400000`. About 2.5 MiB of frames are free then, too few
for the desktop's 3 MiB back buffer, so the kernel stays in text mode with the shell;
`-m 5M` is enough for the desktop.

- **Why all RAM.** Every frame that `pmm_alloc_frame` hands out keeps its own address as
  its virtual address, so the page tables that `vmm_map` takes from it can be written
  directly, and so can the Multiboot strings that QEMU puts right after the kernel. With
  4 MiB pages that costs no page tables: 3 GiB take 767 page directory entries.
- **Null guard.** The first page holds the real-mode IVT and the BIOS data area
  (`0x400`-`0x4FF`). Nothing reads them after boot, so the page is left out, and `vmm_map`
  refuses to map it. `crash null` reads address 0 to show the result. Code that needs the
  BIOS data area must map frame 0 at another address with `vmm_map` while it reads it. The
  first will be an ACPI table search on real hardware: it finds the EBDA through the
  segment stored at `0x40E`.
- **`vmm_init()`** checks CPUID for 4 MiB pages and panics without them, fills `low_table`
  and the page directory, sets `CR4.PSE`, loads `CR3` and sets `CR0.PG` and `CR0.WP`.
  `CR0.WP` makes read-only pages read-only for ring 0 too; no page is read-only yet. The
  code keeps running after `CR0.PG` because it is identity-mapped.
- **Mapping pages.** `vmm_map(virt, phys, flags)` maps one 4 KiB page, read-only unless
  `flags` has `VMM_WRITE`. When the page's 4 MiB has no page table yet, it takes one from
  `pmm_alloc_frame`; page tables are never given back. It refuses unaligned addresses, the
  first page, a page that is mapped already and an address inside a 4 MiB page, such as the
  RAM map. `vmm_unmap(virt)` removes a 4 KiB page; freeing the frame behind it is the
  caller's job. Both flush their page from the TLB with `invlpg`; `vmm_flush_tlb()` flushes
  it all. `vmm_translate(virt, &phys)` looks an address up.
- **Free window.** `vmm_free_window(&start, &end)` returns the kernel heap's part of the
  address space: from the first 4 MiB boundary above the RAM map up to the first device
  mapping above it, or up to the last 4 MiB, which stay free for the self-test and for
  temporary mappings later. Page tables do not end the window, so the heap's own pages do
  not shrink it, but neither would anyone else's: other code that maps 4 KiB pages must put
  them in the last 4 MiB, or the heap would stop growing at them without a message. The end
  moves down when a device is mapped inside the window, so the heap asks again each time it
  grows. With `-m 3G` and the desktop running, the window is
  `0xC0000000`-`0xFCFFFFFF`, 976 MiB; with `-m 3400M` it starts at `0xD4800000`.
- **Devices.** `vmm_map_device(phys, size)` maps device memory in 4 MiB pages and returns
  the virtual address to use. Today that is `phys`; callers use what it returns, so that
  devices can move when the kernel does. The pages are uncached: `PCD` is set and `PWT`
  clear, which with the default PAT means UC-. Reads and writes go straight to the device,
  but an MTRR can still make the range write-combining, as firmware may do for a
  framebuffer on real hardware. `vm` marks these ranges `uncached`.
- **Self-test.** `vmm_self_test()` runs right after `vmm_init`. In the highest 4 MiB that
  has nothing mapped, it maps a frame at a second address and checks that both addresses
  reach the same memory, that `vmm_translate` finds it, and that the first page, unaligned
  addresses, a second mapping of the page and an address in the RAM map's highest 4 MiB
  page are refused. With RAM up to 4 MiB (`-m 4M`) the RAM map has no 4 MiB page, and that
  last check is left out. Then it unmaps the page, checks that it is gone, and gives back
  the frame and the page table. A failure panics.
- **`vm`** prints whether paging is on, read from `CR0` and `CR4` when it runs, and walks the
  page tables, printing each range of addresses that is mapped alike:

  ```text
  Paging: on (CR0.PG = 1, CR4.PSE = 1), page directory at 0x00156000
    00000000-00000fff  not mapped
    00001000-003fffff -> 00001000  4 KiB pages, read/write
    00400000-bfffffff -> 00400000  4 MiB pages, read/write
    c0000000-c0000fff -> 00159000  4 KiB pages, read/write
    c0001000-c0300fff -> 0015b000  4 KiB pages, read/write
    c0301000-fcffffff  not mapped
    fd000000-fd3fffff -> fd000000  4 MiB pages, read/write, uncached
    fd400000-ffffffff  not mapped
  ```

  The two runs at `0xC0000000` are the heap, most of it the desktop's back buffer. The
  frame between them, `0x0015A000`, is the page table that `vmm_map` took when the heap
  mapped its first page.

- **Page faults.** Exception 14 panics with the address from `CR2`, the error code's bits in
  words, and the registers, `EIP` included:

  ```text
  *** KERNEL PANIC: Page fault (exception 14) ***
  Address 0x00000000: page not present, read, kernel mode
  err=00000000  eip=00106158  cs=0008  eflags=00000246
  eax=00000000  ebx=00453026  ecx=00107720  edx=0045302a
  esi=00453020  edi=0000000b  ebp=0010deb8  cr2=00000000
  System halted.
  ```

  The words come from the error code: bit 0 gives `page not present` or
  `protection violation`, bit 1 `read` or `write`, bit 2 `kernel mode` or `user mode`, and
  bit 3 adds `reserved bit set`. Bit 4 would say `instruction fetch` instead of `read` or
  `write`, but with 32-bit paging the CPU sets it only when SMEP, or PAE with NX, is on.
  Neither is on here, so a jump or call to an unmapped address, such as a null function
  pointer, reports `read`. Such a fault has `EIP` at the address in `CR2`, or just below it
  when the instruction starts on the page before.

**The identity map and the move to the higher half.** When the kernel moves to `0xC0000000`
in v0.5.0 (#64), the identity map goes, and more code than paging assumes it:

- In `vmm.c`, two helpers: `table_at`, which turns a page table's physical address into a
  pointer, and `kernel_phys`, which turns a pointer into the kernel image into a physical
  address. They are the only places in `vmm.c` that assume it.
- The page frame allocator reads the Multiboot information, the memory map, the module
  list and the strings through their physical addresses, and takes `kernel_start` and
  `kernel_end` as physical addresses.
- `kernel/memory.c` walks the Multiboot memory map in place.
- The console writes to the VGA text buffer at `0xB8000`, and `vga_font_load` reads the
  font at `0xA0000`.
- The shell (`about`) and the System window read the command line and the boot loader name
  through their physical addresses.
- The kernel heap takes the free window above the RAM map. After the move it needs a fixed
  range in the kernel's part of the address space instead.

`kernel_phys` can then subtract the offset, but `table_at` cannot simply add it. Once user
space takes the lower 3 GiB, the kernel's 1 GiB cannot map all of RAM, so a page table that
`pmm_alloc_frame` hands out may have no kernel address. The move needs another way to reach
page tables, such as a page directory entry that points at the page directory itself, or a
slot where one page table at a time is mapped while it is changed.

## Kernel heap

`kernel/heap.c` gives the kernel memory of any size: `kmalloc(size)`, `kzalloc(size)`
(cleared), `krealloc(p, size)` and `kfree(p)`. Every pointer it hands out is 16-byte
aligned. It is a first-fit allocator with one free list, in the free window of the address
space above RAM ([Paging](#paging)).

- **Place.** `heap_init()` takes the start of `vmm_free_window` as the heap's start,
  `0xC0000000` with `-m 3G`, and maps nothing yet. The address is not fixed: it moves with
  the amount of RAM.
- **Blocks.** The heap is one run of blocks from its start to its end, with no gaps. Each
  block starts with a 16-byte header: a magic number (in use or free), the block's size,
  the size of the block before it, and for a block in use the number of bytes asked for.
  So every block can find both neighbours. A free block keeps the links of the doubly linked
  free list in its first 8 bytes after the header. Block sizes are multiples of 16, at least
  32 bytes.
- **Allocating.** `kmalloc` needs a block of the header, the bytes asked for and at least 4
  canary bytes, rounded up to 16. It takes the first free block that is big enough. If the
  rest is 32 bytes or more, it becomes a new free block; otherwise the allocation keeps it.
  The bytes after the ones asked for are filled with the canary `0xCB`. `kmalloc(0)` and
  requests over 1 GiB return `NULL`.
- **Growing.** When no free block fits, the heap asks `vmm_free_window` for the current end
  of the window, takes frames from `pmm_alloc_frame` and maps them with `vmm_map` at its
  end, at least 64 KiB at a time, or just what it needs when 64 KiB of frames are not to be
  had. A free last block grows; otherwise the new pages become a new free block. If frames
  or address space run out, `kmalloc` returns `NULL` and the pages mapped so far are given
  back; only page tables that `vmm_map` took for them stay. The heap's frames need not be contiguous: each page
  maps whatever frame the allocator hands out.
- **Freeing.** `kfree` checks the block (below), marks it free and merges it with a free
  block before or after it, so two free blocks are never side by side. When the last block
  is free and at least 64 KiB of it lie in whole pages, those pages are unmapped and their
  frames given back; the block keeps its first page or so. So up to 64 KiB of free end can
  stay mapped, more or less of it depending on the order of the frees. `heap_trim()`
  unmaps the pages of a free last block however few there are, apart from the page or two
  that its first 32 bytes sit in, as `kfree` does, and the whole block if it starts on a
  page. Afterwards the heap's size depends only on where its last block in use ends, so
  `heaptest` trims before and after a run to compare it.
- **Resizing.** `krealloc` shrinks a block in place, giving the rest back as a free block.
  To grow, it first takes in a free block right after it, and moves the block (`kmalloc`,
  copy, `kfree`) only if that is not enough. `krealloc(NULL, n)` is `kmalloc(n)`,
  `krealloc(p, 0)` frees `p`, and when memory runs out it returns `NULL` and leaves `p` as
  it was.
- **Checks.** Before `kfree` or `krealloc` touches a block, it checks:

  | Check | Message |
  | --- | --- |
  | The pointer lies in the heap and is 16-byte aligned | `not a pointer from kmalloc` |
  | The header's magic says free | `double free` |
  | The header's magic is valid | `bad header magic` |
  | The size is a multiple of 16, at least 32, and inside the heap | `block size overwritten` |
  | The block before has the size this block's header says | `the block before does not lead here` |
  | The block after has a valid magic and points back | `the block after does not lead back here` |
  | The bytes asked for fit the block | `requested size overwritten` |
  | Every canary byte is still `0xCB` | `canary overwritten` |
  | A free block that is about to be taken, split, merged or grown passes the checks above too: its size and both neighbours | the message of the check that failed |

  The last row runs in `kmalloc` (on the block it found, and on a free last block before
  growing it), in `kfree` (on a free block after the one being freed, before merging) and
  in `krealloc` (on a free block after the one being grown). Without it, a damaged size in
  a free header would make the heap write outside its blocks. Taking a block off the free
  list also checks that its neighbours on the list link back to it. That catches a write
  to freed memory only if it hits the 8 bytes of links right after the header; writes to
  the rest of a free block go unnoticed until the block is handed out again. Any failure
  panics with the message, the function and pointer, the block's header, the address where
  the damage shows and the caller's return address:

  ```text
  *** KERNEL PANIC: Kernel heap: double free: the block is free already ***
  kfree(0xc0300030): block at 0xc0300020, magic f4eeb10c, size 4064, requested 0
  Problem at 0xc0300030, called from 0x0010828c.
  ```

  `addr2line -f -e build/kernel.elf 0x0010828c` names the caller, here `cmd_crash` at the
  second `kfree`. A block merged into the one before it keeps its free magic, so freeing it
  again is still a double free. A block that was freed and then handed out again at the
  same address is not: the second `kfree` frees the new owner's block. `heap_check()` walks
  every block and the free list. It runs the block checks on every block in the heap and
  on every block on the free list, so a list entry that points at a stale header inside a
  merged block shows up too. It also checks that no two free blocks are side by side, that
  the free list holds every free block once, and that the counts match.
- **Counts.** `heap_get_stats` returns the heap's start, its size (mapped bytes), the bytes
  in blocks in use (headers and canaries included), the bytes in free blocks and the
  number of blocks in use. The size is always used plus free. The `free` command shows
  them. The heap's pages are allocated frames, so its free bytes are not free RAM.
- **Self-test.** `heap_self_test()` runs at boot. It starts with `heap_trim()` on the
  empty heap: a short free end after a block in use must shrink to the page that its first
  bytes sit in, a free block that starts on a page after a block in use must go
  completely, and so must the heap's only block, a free one, which leaves the heap empty
  again. Then it allocates four blocks of 1 B to 100 KiB, checks their alignment and that
  `kzalloc` cleared its block, then damages a canary and a neighbour's header, frees a
  block twice and damages the size in that free block's header, and checks that each is
  detected without panicking. Then it shrinks a block in place, grows one into the free
  block after it and moves a third, checking the contents each time. Finally it frees
  everything and checks that the heap is consistent, back to its counts, and has unmapped
  its free end.
- **Stress test.** `heaptest [n]` in the shell (`kernel/heap_stress.c`) makes `n` random
  calls, 20,000 by default, on 128 slots: `kmalloc` or `kzalloc` of 1 B to 64 KiB into an
  empty slot, or `krealloc` or `kfree` of a full one. Every byte of every block holds a
  pattern made from the block's seed and the byte's offset; the whole block is checked
  before it is resized or freed, and the kept part after `krealloc`. `heap_check()` runs
  every 64 calls. At the end everything is freed, and the heap must be back to its blocks
  and bytes in use and have unmapped the pages it grew by. Trimmed with `heap_trim()`
  before the run and after it, the heap must have the same size; without that, a short
  free end from before the run, such as the one a 32 KiB block allocated at boot leaves,
  could be unmapped by the run's last `kfree`. It prints its counts and `heaptest: passed`,
  or what failed. 20,000 calls write and check about 60 MiB and take about a second under
  QEMU without KVM.
- **Out of memory.** `heaptest oom` runs the heap out of memory. A `kmalloc` larger than
  the free RAM must return `NULL` and give back every frame it mapped, apart from the page
  tables it took (at most one per 4 MiB); a second try, with the page tables in place, must
  give back every frame. A `krealloc` that large must return `NULL` and leave its block as
  it was. Then 64 KiB blocks fill the heap until `kmalloc` returns `NULL`, and freeing them
  must leave the heap's counts as they were, its size too (trimmed before and after, as in
  the stress test), and the free frames down by at most the page tables. It is meant for a
  small `-m`, where frames run out before the window:
  the smoke test runs it with `-m 16M`.

There is no lock: interrupt handlers must not allocate, and there is one CPU. The heap's
page tables, like all of `vmm_map`'s, are never given back.

## CPU setup

### GDT

`arch/x86/gdt.c` builds three descriptors and `gdt_flush` in `arch/x86/cpu.asm` loads them:

| Selector | Descriptor | Base | Limit | Access |
| --- | --- | --- | --- | --- |
| `0x00` | Null | | | |
| `0x08` | Kernel code | 0 | 4 GiB (`0xFFFFF` pages of 4 KiB) | `0x9A`: present, ring 0, executable, readable |
| `0x10` | Kernel data | 0 | 4 GiB | `0x92`: present, ring 0, writable |

`gdt_flush` runs `lgdt`, loads `0x10` into `DS`, `ES`, `FS`, `GS` and `SS`, and reloads
`CS` with a far jump to `0x08`. There are no user segments and no TSS yet; they arrive with
user mode in v0.5.0.

### IDT

`arch/x86/idt.c` keeps a 256-entry IDT and fills vectors 0-47 from `isr_stub_table`, a table
of 48 stub addresses generated in `cpu.asm`:

- Vectors 0-31: CPU exceptions.
- Vectors 32-47: hardware IRQ 0-15.
- Vectors 48-255: left empty (not present).

Every gate uses selector `0x08` and flags `0x8E`: present, ring 0, 32-bit interrupt gate. An
interrupt gate clears `IF` on entry, so handlers run with interrupts off and never nest.

### PIC

At power-on the 8259 PIC delivers IRQ 0-7 on vectors 8-15, which clash with CPU exceptions.
`pic_init` in `arch/x86/pic.c` sends the four initialization words to both chips: master
offset 32, slave offset 40, slave cascaded on the master's IRQ 2, 8086 mode. Then it masks
every line.

`irq_install(irq, handler)` stores the handler and unmasks the line; for IRQ 8-15 it also
unmasks the cascade line, IRQ 2. Three lines are in use:

| IRQ | Vector | Device |
| --- | --- | --- |
| 0 | 32 | PIT |
| 1 | 33 | PS/2 keyboard |
| 12 | 44 | PS/2 mouse |

## Interrupt path

```mermaid
sequenceDiagram
    participant Dev as Device
    participant PIC as 8259 PIC
    participant CPU
    participant Stub as isr_stub_N
    participant Common as isr_common
    participant Handler as isr_handler
    participant Driver as Driver IRQ handler
    Dev->>PIC: Raise IRQ n
    PIC->>CPU: Vector 32 + n
    CPU->>Stub: Push EFLAGS, CS, EIP, clear IF
    Stub->>Common: Push 0 as error code, push the vector
    Common->>Handler: Push registers, load kernel segments, call with struct regs pointer
    alt IRQ 7 or 15 with nothing in service (spurious)
        Handler->>PIC: For IRQ 15 only, EOI to the master
        Handler-->>Common: Return
    else Real IRQ
        Handler->>Driver: irq_handlers[n](regs)
        Driver-->>Handler: Return
        Handler->>PIC: EOI, slave first for IRQ 8-15
        Handler-->>Common: Return
    end
    Common->>CPU: Pop registers, drop vector and error code, iret
```

Step by step:

1. **Stub** (`arch/x86/cpu.asm`). The CPU pushes `EFLAGS`, `CS` and `EIP`, and for
   exceptions 8, 10-14, 17, 21, 29 and 30 an error code. Each stub pushes a dummy error code
   of 0 when the CPU did not, so every frame has the same shape, then pushes its vector
   number and jumps to `isr_common`.
2. **`isr_common`** saves the general registers with `pusha`, pushes `DS`, `ES`, `FS` and
   `GS`, loads the kernel data selector `0x10` into them, clears the direction flag for C
   code, and calls `isr_handler` with a pointer to the frame it just built.
3. **`struct regs`** (`arch/x86/cpu.h`) describes that frame, lowest address first: `gs`,
   `fs`, `es`, `ds`, the eight `pusha` registers, `int_no`, `err_code`, then `eip`, `cs` and
   `eflags` from the CPU.
4. **`isr_handler`** (`arch/x86/idt.c`) dispatches on `int_no`:
   - Below 32, a CPU exception: `exception_panic` calls `panic_regs` with the exception name
     and number; for a page fault also with the address and the cause (see
     [Paging](#paging)). No exception is recovered from yet.

     `panic(fmt, ...)` and `panic_regs(regs, fmt, ...)` in `kernel/panic.c` stop the kernel
     for any reason; the self-tests at boot use `panic` too. They turn interrupts off and
     print, in white on red, `*** KERNEL PANIC: <first line of the message> ***` and the
     rest of the message. `panic_regs` adds the error code, `EIP`, `CS`, `EFLAGS`, the
     general registers and `CR2`. Then they print `System halted.`, call `console_flush()`
     so the desktop shows it, and halt.

     A fault while the panic prints or paints, for example in the console's cells or in a
     bad `%s` argument, panics again. That nested panic prints the same text to the serial
     port only and leaves the console and the screen alone, so it does not fault in the
     same place again. A fault in the nested panic halts at once without printing.
     Without these limits each level would fault again until the stack overflowed and the
     CPU reset, with nothing printed.
   - 32-47, an IRQ: `pic_spurious` filters spurious IRQ 7 and 15 by reading the PIC's
     in-service register. A spurious IRQ 7 gets no EOI; a spurious IRQ 15 gets an EOI on the
     master only, which did see the cascade. Otherwise the registered handler runs, if any,
     and `pic_eoi` acknowledges the IRQ: slave then master for IRQ 8-15, master only for
     0-7.
5. **Return.** `isr_common` pops the segment registers and `popa`, drops the vector and the
   error code, and `iret` restores `EIP`, `CS` and `EFLAGS`, including the interrupt flag.

## Drivers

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
  arrows while Num Lock is on) and every key release after it are ignored. The IRQ handler
  skips bytes that the controller marks as mouse data.
- **Mouse.** `mouse_init` enables the aux port, turns on IRQ 12 in the controller
  configuration byte, and sends "set defaults" (`0xF6`) and "enable streaming" (`0xF4`)
  through the `0xD4` prefix. The IRQ handler assembles 3-byte packets, resynchronizes on bit
  3 of the first byte, drops packets with an overflow bit, sign-extends the 9-bit deltas and
  flips Y so that +Y points down the screen. `mouse_poll` scales each movement by the
  pointer speed (see [Settings and change listeners](#settings-and-change-listeners)).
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

## Graphics

`gui/gfx.c` draws; `drivers/bga.c` sets the video mode.

1. **Mode set.** `gfx_init(1024, 768)` maps the framebuffer from `bga_framebuffer`, allocates
   the back buffer, then calls `bga_set_mode(1024, 768, 32)` and takes the pitch (bytes per
   row) from the adapter's virtual width times 4. If any step fails, the card stays in text
   mode. Pixels are `0x00RRGGBB`.
2. **Back buffer.** All drawing goes to `backbuf`, width x height 32-bit pixels from the
   kernel heap, sized to the mode: 3 MiB at 1024x768. `GFX_MAX_PIXELS` (4096 x 4096) only
   keeps the size sane. `gfx_fill` fills rows with `rep stosl`. `gfx_char` and `gfx_text` draw
   8x16 glyphs from the font copied out of VGA memory at boot, either transparent or with a
   background color.
3. **Clipping and origin.** Every drawing call is clipped to the current clip rectangle,
   which `gfx_set_clip` keeps inside the screen. Drawing calls and the clip are relative to
   an origin, the screen's top left corner unless `gfx_set_origin` moves it;
   `gfx_get_origin` reads it, so code that moves it can put it back. `gfx_narrow_clip(rect)`
   narrows the clip to its overlap with a rectangle and returns the old clip to restore, so
   nested drawing never paints outside the area it was given. The window manager sets the
   clip to the damaged area while it repaints. While a window draws its content, it narrows
   the clip to the content area and moves the origin to the content area's corner, so the
   window draws in its own coordinates. `gfx_present` and the cursor always take screen
   coordinates.
4. **Present.** `gfx_present(rect)` copies the rows of a rectangle from the back buffer to
   the framebuffer with `rep movsl`.
5. **Cursor.** The 12x19 arrow is drawn straight onto the framebuffer and never into the back
   buffer. To move it, `gfx_cursor_move` presents the old cursor rectangle from the back
   buffer, which erases it, and draws the arrow at the new position. `gfx_present` redraws
   the cursor whenever it overwrites it. Moving the mouse therefore never repaints a window.
   The arrow's outline and fill colors come from the theme through `gfx_set_cursor_colors`,
   so `gfx` keeps no colors of its own.

`gfx_bitmap` draws the set pixels of a 1-bit bitmap in one color, for small icons such as the
widgets' check mark: each row is `(w + 7) / 8` bytes, the leftmost pixel in the top bit.

`gfx.h` also names the glyph size, `GFX_GLYPH_W` by `GFX_GLYPH_H` (8x16), which the window
manager uses for text layout.

## Theme

The desktop's colors and its window and taskbar sizes come from a theme, so that switching
the theme or the accent changes the whole desktop without touching the drawing code.

- **`struct theme`** (`gui/theme.h`) holds the color tokens of the
  [design guidelines](design/README.md), with the token names in snake case (the token
  `surface-text` is the field `surface_text`): the desktop label (the wallpapers have
  their own colors, see [Wallpaper](#wallpaper)), frames, active and inactive title bars,
  the focused window's close button, the panel surface and its text, the accent and its
  hover and pressed shades, the widgets' colors (`accent_text`, `control` and its hover
  and pressed shades, `control_border`, `field`, `surface_text_muted`, `text_disabled`),
  the taskbar and its buttons, the cursor, and the terminal's 16 text and 16 background
  colors. It also holds
  the metrics: border, title bar height, paddings, close button size, line height, and the
  taskbar's sizes. Colors are `0xRRGGBB`, sizes are pixels.
- **Light and dark.** `gui/theme.c` holds both themes as `static const` structs, written
  from the light and dark columns of the guidelines; the light theme is the desktop's
  original look with the contrast fixes of #58. The sizes and the terminal palettes are the
  same in both and written once (`THEME_SHARED`), because GCC does not warn about a field
  left out of a designated initializer. The terminal's text colors are the VGA palette with
  six colors tuned to reach 4.5:1 on black; its backgrounds keep the classic values.
- **Accent.** The accent is one base color from `theme_accents`, the six options of the
  guidelines (blue, teal, green, purple, orange, pink). The other accent tokens are derived
  from it by the guidelines' rules: `title_active` is the accent; `accent_hover` and
  `taskbar_button_active` are 8 % toward white (blue keeps its original `#3C6EB4`);
  `accent_pressed` is 20 % toward black; `surface_accent` is the accent in the light theme
  and 50 % toward white in the dark one.
- **`theme_current()`** returns the active theme: a copy of the light or dark theme with the
  accent tokens filled in, rebuilt on first use and after every switch. The desktop starts
  with the light theme and the blue accent.
- **Switching.** `theme_set_mode()` and `theme_set_accent()` change the theme and call its
  [listeners](#settings-and-change-listeners). The GUI's listener sets the cursor colors and
  invalidates the whole screen, so the next `wm_compose` repaints everything in the new
  colors. The Settings window and the shell's `theme` and `accent` commands call them. In
  text mode nothing listens (`theme_is_shown()` is 0), and the commands say that the theme
  applies to the desktop only.
- **Drawing and layout code** in `gui/` and `apps/` reads its colors and its window and
  taskbar metrics from `theme_current()`; there are no color literals left in it. The screen
  size and the glyph size are not part of the theme.

## Wallpaper

`gui/wallpaper.c` draws the desktop behind the windows. It holds the table of built-in
wallpapers from the [design guidelines](design/README.md#wallpapers): three gradients
(horizon, dusk, lagoon), two patterns (blueprint, pegboard) and a solid color (slate),
which is a gradient between equal colors. Horizon, the first, is the default.

- **`struct wallpaper`** (`gui/wallpaper.h`) has a name, a kind, and two colors for each
  theme: `base` and `detail`. A gradient blends from `base` at the top to `detail` at the
  bottom; a pattern fills with `base` and draws its marks in `detail`. A pattern also has
  a tile size and its marks: the rectangles of the tile in the detail color, each inside
  the tile. The theme picks the light or the dark colors; the wallpaper reads
  `theme_get_mode()` each time it draws, so a theme switch needs nothing from it.
- **Drawing.** `wallpaper_draw(w, area, r)` draws the part of wallpaper `w` that lies inside
  both `area` and `r`, anchored to `area`. `desktop_draw(r)` in `gui/desktop.c` passes the
  current wallpaper, `desktop_rect()` and the damaged rect. `wm_compose` calls
  `desktop_draw` for every damaged rect, also for each step of a window drag, so the
  wallpaper uses fills only (`rep stosl`):
  - a gradient fills each row of the rect with that row's blend, `base + (detail - base) *
    y / height` per channel, truncated toward zero as the original gradient did;
  - a pattern fills the rect with `base`, then fills each mark of every tile the rect
    touches, clipped to the rect. The tiles are counted from `area`'s corner, so the strips
    that a dragged window uncovers line up with the rest of the desktop.

  In QEMU without KVM, a full-screen repaint of the desktop takes 2.4 ms with a gradient,
  as before there were wallpapers, and 1.1 to 1.3 times as long with a pattern. A whole
  drag step, with the windows, costs the same on every wallpaper. A version that rendered
  patterns into a buffer once and copied rows from it measured slower, and a table of
  precomputed gradient rows gained nothing measurable, so neither is used. Images (v0.7.0)
  will have to be scaled once into a buffer and copied from it. Because `w` and `area` are
  parameters, the Settings window draws a preview of the wallpaper into a small area.
- **Switching.** `wallpaper_set()` changes the wallpaper and calls its
  [listeners](#settings-and-change-listeners). The GUI's is the theme's (`apply_theme` in
  `gui/gui.c`), which repaints the whole screen. The Settings window and the shell's
  `wallpaper` command call it. In text mode nothing listens (`wallpaper_is_shown()` is 0),
  and the command says that the wallpaper applies to the desktop only.

## Window manager and event loop

The desktop is split by job:

| File | Job |
| --- | --- |
| `gui/gui.c` | `gui_run`: sets up the screen, registers the apps, opens the first windows and runs the event loop |
| `gui/wm.c` | The window manager: window objects, stacking order and focus, title bars and their buttons, moving, resizing, maximizing, damage and repainting, the popup layer, and where mouse and keyboard input goes |
| `gui/desktop.c` | The desktop background, painted by `desktop_draw` |
| `gui/taskbar.c` | The taskbar: the start button, a button for each window that is not closed, and the clock |
| `gui/clock.c` | The clock format, 24-hour or 12-hour, and the time formatted in it for the taskbar and the System window |
| `gui/app.c` | The [app registry](#app-registry-and-start-menu): the apps' names, icons and entry points |
| `gui/startmenu.c` | The [start menu](#app-registry-and-start-menu), a popup that launches the apps |
| `gui/icons.c` | The keycap and the apps' 16x16 icons |
| `gui/widget.c` | The [widget toolkit](#widget-toolkit): controls that windows are built from |
| `apps/terminal.c`, `apps/system.c`, `apps/welcome.c`, `apps/widgets.c`, `apps/settings.c` | The apps: what their windows show and what they do with input |

### Windows

A window is a `struct window` (`gui/wm.h`) that `wm_create` allocates from the
[kernel heap](#kernel-heap) and `wm_destroy` frees. It holds its title, the position of its
outer frame, the size of its content area, whether it is shown and whether it is maximized
(with the place to restore), a pointer to the app's own data, and its class: a
`struct window_class` of callbacks that the window manager calls. Only `draw` is required.
Right after `wm_create`, an app can set `resizable` (on by default) and the smallest content
size, `min_w` x `min_h` (`WM_MIN_W` x `WM_MIN_H`, 160x64, by default).

| Callback | When |
| --- | --- |
| `draw(w, damage)` | To paint `damage`, the part of the content area to repaint. `damage`, the clip and the gfx origin are in content coordinates, where (0, 0) is the content area's top left corner, and the area is filled with `surface` already |
| `mouse(w, e)` | The mouse over the content area, with the actions in the next table. The event has the action, the pointer in content coordinates and the buttons |
| `key(w, c)` | A key typed on the keyboard while the window has the focus |
| `every_second(w)` | Once a second, for every window, hidden ones too |
| `destroy(w)` | In `wm_destroy`, just before the window is freed |
| `close(w)` | When the close button is clicked (`wm_close`). Without it, the window is destroyed |
| `resize(w)` | After the content area changed size: by a resize, a maximize or a restore |

The mouse callback gets these actions:

| Action | When |
| --- | --- |
| `WM_MOUSE_MOVE` | The pointer moved over the content area of the top window there, with or without a button (hover), or anywhere while the window holds the mouse |
| `WM_MOUSE_LEAVE` | The pointer left the content area, another window came over it, or the window was hidden. While the window holds the mouse, the leave waits for the release |
| `WM_MOUSE_DOWN` | The left button went down in the content area. The window then holds the mouse: it gets every move and the release, wherever the pointer goes |
| `WM_MOUSE_UP` | The left button went up while the window held the mouse |
| `WM_MOUSE_CANCEL` | The window was hidden or destroyed while it held the mouse: instead of the release, so that a button under the pointer does not take it for a click |

The 4-pixel resize band along a resizable window's edges is not part of the content area for
the mouse. The callbacks run one at a time, inside the event loop, and follow a few rules:

- `draw` only paints. It does not create, destroy, raise, hide, move or resize windows, and
  it does not invalidate, which would repaint the window again on every pass. A focus change
  repaints the whole window, content included, so `draw` may look at `wm_focused() == w`,
  for example for a focus ring.
- `mouse` and `key` may hide or destroy their own window, as long as they do not touch it
  afterwards. A window must not destroy itself in reply to `WM_MOUSE_CANCEL`.
- `every_second` does not create or destroy windows, and `resize` does not create, destroy
  or resize them.

The frame around the content comes from the theme: `wm_frame_rect` adds the border and the
title bar to the content size, and `wm_content_rect` and the title-bar buttons are computed
from the same metrics, so a theme with other sizes lays the windows out correctly. In both
themes a frame is a 2-pixel border, a 24-pixel title bar (top border included) and the
content area. The title bar ends in three 16x16 buttons, 4 pixels apart: minimize, maximize
(restore while maximized) and close. A window that is not resizable has no maximize button.
The title is clipped 4 pixels before the first button. The taskbar is the bottom 32 pixels
of the screen.

Each app opens its window with `terminal_open`, `system_open`, `welcome_open`,
`widgets_open` or `settings_open`, the `open` of its `struct app` (see
[App registry and start menu](#app-registry-and-start-menu)). An app keeps at most one window
and returns it if it is open already; `widgets_open` also raises it. `gui_run` opens the
first three at boot, and the start menu opens any of them, as does the shell's `widgets`
command for the fourth:

| Window | Content size | Resizable | Close button | Content |
| --- | --- | --- | --- | --- |
| Terminal | 640x400 (80x25 cells of 8x16) | No: the console is a fixed grid | Hides it as closed (`wm_hide_closed`) | The console grid, in the theme's terminal colors (the VGA palette, six text colors tuned for contrast) |
| System | 300x148 | Yes, down to 300x148: its labels have a fixed layout | Destroys it | Labels: usable memory, used and free memory, screen mode, uptime, clock, boot loader name |
| Welcome | 324x130 | Yes, down to 324x130: its labels have a fixed layout | Destroys it | Labels: short usage notes |
| Widgets | 776x276 | No: a fixed layout of widgets | Destroys it | Every kind of widget, a status line that shows the last change, and a checkbox that disables the rest |
| Settings | 488x220 | No: a fixed layout of widgets | Destroys it | A list of pages and the page shown: the theme and the accent, the wallpaper with a preview, the mouse speed, the clock format |

The Terminal's close callback hides it instead of destroying it. The shell runs whether the
window is open or not, so destroying it would free little, and the panic screen needs the
window to show in without allocating one. It hides it with `wm_hide_closed`, which sets the
window's `closed` flag: the taskbar leaves the window out, as if it were destroyed, until
`wm_raise` shows it again and clears the flag. The start menu raises it like any open app.

### Window manager

- **Lists.** The window manager links the windows into two lists: every window, oldest
  first (`wm_first`, `wm_next`), and the stacking order from bottom to top. A new window goes
  on top. At boot the Terminal is raised once the others are open, so it starts on top.
- **Taskbar.** `wm.c` and `taskbar.c` call each other: the window manager paints the
  taskbar, passes it the mouse with `taskbar_mouse` and tells it with `taskbar_forget` when
  a window is destroyed; the taskbar reads the list of windows and raises and hides them.
  It has the start button, which opens the start menu, then a button for every window that
  is not closed, oldest first: a destroyed window, or one hidden with `wm_hide_closed`,
  has none. A window's button raises it, or minimizes it if it has the focus already. The
  buttons act on the release over the button they went down on, and show hover and pressed
  states. They share the room between the start button and the clock: 120 pixels each
  while they fit (six), then narrower, down to 64 pixels on the 4-pixel grid; from the
  twelfth window on, the windows after the first eleven have no button until others close.
  The title is clipped 12 pixels before the button's end.
- **Z-order and focus.** The topmost visible window has the focus (`wm_focused`): its title
  bar, close button and taskbar button use the theme's active colors (`title_active`,
  `danger`, `taskbar_button_active`). Other windows draw their close button flat, with the
  glyph on the title bar. `wm_raise` shows a window and moves it to the top.
- **Title-bar buttons.** A press on a button raises the window and holds the button down;
  the button acts when the left button goes up, and only if the pointer is still over it.
  The button under the pointer is drawn hovered: close fills with `danger`, also on a window
  without the focus, and minimize and maximize with `accent_hover`. A held button fills with
  `danger_pressed` or `accent_pressed`.
- **Minimize.** `wm_hide` hides a window but keeps it in both lists, so its taskbar button
  stays and shows it again. `wm_hide_closed` hides it the same way but as closed, so the
  button goes.
- **Maximize.** `wm_maximize` saves the window's place in `normal` and makes its frame fill
  `desktop_rect()`, the 1024x736 above the taskbar; `wm_restore` puts it back. The maximize
  button, and a double click on the title bar, toggle between the two. A double click is a
  second press on the same title bar within half a second (`TIMER_HZ / 2` ticks) and 4
  pixels. A maximized window cannot be dragged or resized with the mouse; `wm_move` and
  `wm_resize` change where and how big `wm_restore` puts it back, kept on the screen too.
- **Resize.** A press within 4 pixels of a resizable window's outer edge (the 2-pixel border
  and 2 pixels inside it) drags that edge; within 12 pixels of a corner, along either edge,
  it drags both edges of the corner. The window keeps at least `min_w` x `min_h` of content
  (`wm_create` starts every window at `WM_MIN_W` x `WM_MIN_H` or more), and its title bar
  stays where it can be grabbed, as when it is dragged: at least 60 pixels of title bar on
  the desktop sideways (`GRAB_MIN`), and the top edge on the desktop. At the right edge
  that is the frame's first 60 pixels. At the left edge it is 60 pixels beside the
  title-bar buttons (`grab_min_left`): 122 pixels of a frame with three buttons, 102 of one
  without a maximize button. `wm_resize` sets a size from code and moves the window in if
  the title bar would leave the screen. The window's `resize` callback runs after every
  change of size.
- **Close.** `wm_close`, which the close button calls, runs the window's `close` callback,
  or `wm_destroy` without one. `wm_destroy` ends a hold on the mouse with
  `WM_MOUSE_CANCEL`, tells the taskbar, calls the `destroy` callback, repaints what the
  window covered and frees it.
- **Damage.** `wm_invalidate(rect)` adds a rectangle, in screen coordinates, to the damage:
  up to 8 rectangles. A new one takes in every rectangle it overlaps; when all 8 are taken,
  it merges with the one whose union with it grows least. `wm_invalidate_content(w, rect)`
  does the same for a rectangle in a window's content coordinates, and nothing while the
  window is hidden. `wm_compose` takes the damage, so whatever is invalidated while it paints
  waits for the next pass, and puts the gfx origin back at the screen's corner, in case a
  panic inside a `draw` left it moved. For each rectangle it sets the clip and starts from
  the top window whose frame covers the whole rectangle, since everything below is hidden,
  or else with `desktop_draw`. Then it paints the visible windows from there up that overlap
  the rectangle, the taskbar if it overlaps, and last the open popup if it overlaps; a
  rectangle that the popup covers whole is painted from the popup alone. For each window it
  draws the frame, then
  narrows the clip to the damage inside the content area, fills it with `surface`, moves the
  gfx origin to the content area's corner and calls `draw`. Then it presents each rectangle.
  Moving or resizing a window invalidates its old and new frame; a focus change invalidates
  the frames of the window that had the focus and the one that has it now, and the taskbar;
  the hovered and pressed title-bar buttons invalidate only themselves.
- **Desktop background.** `desktop_draw(rect)` in `gui/desktop.c` is the one place that
  paints the background: the [wallpaper](#wallpaper) and the version label. The window
  manager calls it in a repaint that no window covers, with the clip set to the damaged
  area. `desktop_rect()` is the area above the taskbar, where the background shows, where
  windows are kept and what a maximized window fills.
- **Mouse.** The pointer starts in the middle of the screen; `gui_run` tells the window
  manager with `wm_set_pointer`. `handle_mouse` in `gui/gui.c` drains the mouse queue, adds
  the deltas to the pointer position and clamps it to the screen. After every packet it
  passes the position and the buttons to `wm_mouse`, and at the end it moves the cursor.
  After every packet, and again after a release, the window manager works out which
  title-bar button is under the pointer and which window's content area is: that window
  gets the hover moves and its `WM_MOUSE_LEAVE`. The taskbar gets the same: `taskbar_mouse`
  takes `struct wm_mouse_event` in screen coordinates. While a popup is open it takes the
  mouse instead, as the next section says. A left-button press:
  - on the taskbar goes to `taskbar_mouse` as `WM_MOUSE_DOWN`, and the taskbar holds the
    mouse until the release;
  - on a window raises it, then, by where it lands, holds a title-bar button down, starts a
    resize on an edge or a corner, starts a drag on the title bar or maximizes or restores
    the window on a double click, or goes to the window's `mouse` callback in the content
    area.

  While a drag is active, every movement moves the window (`wm_move`), clamped so that 60
  pixels of its title bar, beside its buttons, stay on the desktop, above the taskbar (see
  **Resize** above). Releasing the button ends the drag or the resize.
- **Keyboard.** `wm_key` passes keys from the keyboard to the open popup, if there is one,
  or else to the focused window's `key` callback; the Terminal's passes them to the shell.
  Serial input always goes to the shell; that is how `make test` drives it.
- **Terminal output.** `terminal_sync` turns the console's dirty rows into damage inside the
  Terminal window.
- **Once a second** `second_passed` repaints what changes with time, and only that: the
  taskbar clock (`taskbar_every_second`) and whatever the windows' `every_second` callbacks
  invalidate (`wm_every_second`), as separate rectangles in one `wm_compose`. The System
  window's formats its lines from the tick count, the RTC and `pmm_used_frames()`, and gives
  a new text only to the labels whose text changed: the uptime and the clock every second,
  the used and free memory when a frame was allocated or freed, so only those labels are
  repainted. A label shows the text it was given, so every repaint until the next second
  shows the same numbers. The lines are formatted while the window is hidden too, so a
  window that is shown again shows them at most a second old. The memory lines round the
  way `free` does, so both show the same MiB, and Used plus Free is always Memory. The
  clock line is in the [clock format](#settings-and-change-listeners), and the window
  formats its lines again at once when the format changes.

### Event loop

The event loop in `gui_run` never returns:

```c
for (;;) {
    handle_mouse();
    handle_keys();
    terminal_sync();
    wm_compose();
    /* once a second: second_passed() */
    /* cli; if no keyboard or mouse input is waiting: sti; hlt, else sti */
}
```

The idle step uses the same `cli`, check, `sti; hlt` sequence as `console_getchar`, so the
CPU sleeps until the next interrupt without missing input. The timer wakes it at least 100
times a second, which also polls the serial port and updates the clock.

Before a panic halts the CPU, the flush hook (`panic_repaint`) forgets any drag, resize,
pressed title-bar button, hovered window and window's or taskbar's hold on the mouse with
`wm_cancel_mouse`, which calls no window back: the panic may have come from that window's
code. With `taskbar_cancel_mouse` it forgets the taskbar button under the pointer or held
down, so that none is drawn hovered or pressed. It closes the start menu with
`wm_cancel_popup`, which does not call the popup either, so the menu cannot cover the
Terminal. Then it raises the Terminal and repaints the whole screen, which runs the windows'
`draw` callbacks and nothing else of theirs.

### Popups

A popup (`struct wm_popup` in `gui/wm.h`) is a box without a frame above the windows and
the taskbar; only the mouse cursor is above it. The start menu is the only one so far. It
is a layer of its own, not a window, so the window lists, the focus and the taskbar do not
know about it: the focused window keeps its active title bar while a popup is open. The
caller owns the struct, sets its `rect` in screen coordinates and calls `wm_open_popup`; at
most one is open, and opening another closes the first. The callbacks are those of a
window, in the popup's coordinates:

| Callback | When |
| --- | --- |
| `draw(p, damage)` | To paint; it paints the whole box, background and border included, with the origin and the clip in the popup's coordinates. Required |
| `mouse(p, e)` | The moves while the pointer is over the popup, `WM_MOUSE_LEAVE` when it leaves, `WM_MOUSE_DOWN` for a press inside, then every move and the `WM_MOUSE_UP` wherever the pointer is |
| `key(p, c)` | Every key from the keyboard while the popup is open |
| `closed(p)` | After it closed: by `wm_close_popup`, a press outside it or another popup opening |

While a popup is open it takes the input. Keys from the keyboard go to it, not to the
focused window. Nothing below it is hovered: opening it ends the hover of the window, the
title-bar button and the taskbar under the pointer, and ends any drag, resize or held
button, a window's hold on the mouse with `WM_MOUSE_CANCEL`. A left-button press outside it
closes it and goes no further, so the press that closes a menu does not also click what is
under it, and a press on the start button closes the start menu instead of opening it
again. When it closes, the window manager works out the hover under the pointer again.
`wm_invalidate_popup` repaints part of it, and the `mouse` and `key` callbacks may close it.
In `wm.c` the layer is a check at the top of `wm_mouse` and `wm_key`, the popup painted last
in `compose_rect`, and the popup functions at the end of the file.

## App registry and start menu

An app is a `struct app` (`gui/app.h`): a name, a 16x16 icon and an entry point, `open`,
which takes nothing and returns the app's window. Every app defines its own next to its
code, for example `system_app` at the end of `apps/system.c`, and its header declares it.
`gui_run` registers them in the start menu's order with `app_register`: Terminal, System,
Welcome, Widgets, Settings. The registry keeps up to `APP_MAX` (16) pointers; `app_count`
and `app_at` list them, and `app_launch` opens an app and raises its window, which brings a
window that is open already, or minimized or closed, to the front. Since `open` takes no
arguments, an app asks the kernel for anything else it needs: the System window reads the
boot loader's name from `bootinfo_loader_name` (`kernel/bootinfo.h`), which `kernel_main`
saves before anything else runs, instead of being handed the Multiboot information.

The start menu (`gui/startmenu.c`) is a popup above the start button with a row for each
registered app, its icon and its name. Its look and sizes are in the
[design guidelines](design/README.md#start-menu). The start button opens it with
`startmenu_open`, on the release over the button, and draws itself pressed while
`startmenu_is_open`. The row under the pointer is selected, and Up, Down, Home and End move
the selection; a click on a row, or Enter, calls `app_launch` and then closes the menu, so
that the hover is worked out with the app's window up: a window that comes up under the
pointer is hovered at once. Escape or a press outside closes it.

A taskbar button stands for a window that is open or minimized; every app, open or not, is
in the start menu. So a closed app has no button, and the start menu opens it again.

## Widget toolkit

`gui/widget.c` draws controls in the theme's colors and handles their mouse and keyboard
input, so an app builds a window from widgets instead of drawing it by hand.
[Components](design/README.md#components) in the design guidelines describes how each widget
looks; this section describes how they work.

| Widget | Constructor | `value` |
| --- | --- | --- |
| Label | `widget_label(p, wd, x, y, w, text)` | - |
| Button | `widget_button(p, wd, x, y, w, text)` | - |
| Checkbox | `widget_checkbox(p, wd, x, y, text, checked)` | 1 checked, 0 not |
| Radio group | `widget_radio(p, wd, x, y, options, count, selected)` | Index of the chosen option |
| Segmented control | `widget_segmented(p, wd, x, y, options, count, selected)` | Index of the chosen option |
| Slider | `widget_slider(p, wd, x, y, w, min, max, value)` | `min` to `max` |
| Text field | `widget_textfield(p, wd, x, y, w, buf, max_len)` | The caret, 0 to the text's length |
| List | `widget_list(p, wd, x, y, w, rows, items, count, selected)` | Index of the selected item |
| Scrollbar | `widget_scrollbar(p, wd, x, y, h, total, page, value)` | The first line in view, 0 to `total - page` |
| Swatch group | `widget_swatches(p, wd, x, y, colors, count, selected)`, `widget_accent_swatches(p, wd, x, y, selected)` | Index of the chosen color |

- **Panels.** A window's widgets live in a `struct widget_panel`, a list in the order they
  were added, which is also the order Tab moves the focus in. The app owns the memory of the
  panel and the widgets, usually as static variables, so the toolkit allocates nothing.
  `widget_panel_init(p, win)` empties a panel and ties it to its window, after `wm_create`;
  the window's `destroy` callback calls it with `NULL`, so that nothing repaints through
  the freed window. Where widgets overlap, the one added last is painted on top and takes
  the mouse.
- **Constructors.** Each fills in a `struct widget` and adds it to the end of the panel,
  enabled, visible and without callbacks. Positions are content coordinates. A width of 0
  or less fits the text; the other sizes come from the design guidelines, as constants in
  `widget.c`. Texts, option and item arrays and color lists are not copied. A radio group,
  segmented control, list or swatch group without options takes no input, and a slider
  takes any `int` range: its arithmetic, and a scrollbar's, uses a 64-bit product and the
  CPU's 64-by-32-bit `div`, as there is no libgcc.
- **Text fields.** The app owns the text: `buf` holds up to `max_len` characters and the
  NUL, and the field edits it in place, so the app reads the text there. The field keeps
  the caret (`value`) and the first character in view (`scroll`). If the app shortens the
  text in place without `widget_set_text`, the field draws and edits within the text's
  length all the same, and puts the caret right on the next key.
  `widget_set_placeholder` sets what it shows while it is empty.
- **Lists and scrollbars.** A list shows `rows` of its `count` items from `scroll` on.
  With more items than rows it draws a scrollbar inside its right border, from the same
  code as a standalone scrollbar, which `bar_of` describes for both: the track, the first
  line in view, the lines in view and in all. A standalone scrollbar only reports where
  the user scrolled to; the app scrolls its view from `on_change`. With nothing to scroll it
  takes no input, as a list without items does. A thumb that fills its track, as in a list
  of one row, cannot be dragged, so a list that may overflow needs at least 2 rows.
- **Swatch groups.** `widget_accent_swatches` shows the accent options of
  `theme_accents`, so `value` indexes that table; `widget_swatches` takes any array of
  `0xRRGGBB` colors.
- **Window callbacks.** A window whose `data` is its panel uses `widget_window_draw`,
  `widget_window_mouse` and `widget_window_key` as its class's callbacks. A window that
  draws more than its widgets, or has its own keys, calls `widget_panel_draw`,
  `widget_panel_mouse` and `widget_panel_key` from its own callbacks instead;
  `widget_panel_key` returns 0 for a key that no widget used.

```c
static struct widget_panel panel;
static struct widget title, dark, accent, name_field, apply;
static char name[16] = "qwerty";

static void apply_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    theme_set_mode(dark.value ? THEME_DARK : THEME_LIGHT);
    theme_set_accent(&theme_accents[accent.value]);
}

static const struct window_class appearance_class = {
    .draw = widget_window_draw,
    .mouse = widget_window_mouse,
    .key = widget_window_key,
};

void appearance_open(void)
{
    struct window *w = wm_create(&appearance_class, "Appearance", 100, 100, 240, 172, &panel);
    if (!w)
        return;
    widget_panel_init(&panel, w);
    widget_label(&panel, &title, 12, 12, 0, "Appearance");
    widget_set_style(&title, WIDGET_HEADING);
    widget_checkbox(&panel, &dark, 12, 36, "Dark theme", 0);
    widget_accent_swatches(&panel, &accent, 12, 64, 0);
    widget_textfield(&panel, &name_field, 12, 100, 216, name, sizeof(name) - 1);
    widget_button(&panel, &apply, 148, 136, 80, "Apply");
    widget_set_style(&apply, WIDGET_PRIMARY);
    widget_on_click(&apply, apply_clicked, NULL);
}
```

- **Callbacks.** `widget_on_click(wd, fn, user)` sets what a button runs when it is
  clicked, with the mouse, Space or Enter. `widget_on_change(wd, fn, user)` sets what runs
  after the user changed the value of any other widget, with `wd->value` already the new
  value: for a text field, after each edit of its text, and for a list, after the
  selection changed, not after a scroll. `widget_on_submit(wd, fn, user)` sets what Enter
  runs in a text field; without it, Enter there runs the primary button. Each gets the
  widget and the `user` pointer given with it. A callback is the last thing an input path
  does, so it may change widgets and hide or destroy its window.
- **Changes from the app.** `widget_set_text`, `widget_set_style` (`WIDGET_HEADING` and
  `WIDGET_MUTED` for labels, `WIDGET_PRIMARY` for the one default button),
  `widget_set_value` (kept in range, without `on_change`; a list scrolls the item into
  view), `widget_set_placeholder`, `widget_set_enabled`, `widget_set_visible` and
  `widget_focus`. On a text field, `widget_set_text` copies the text into the buffer, cut
  to `max_len`, and puts the caret at the end; after changing the buffer in place, the app
  passes the buffer itself. A disabled or hidden widget loses the focus, the hover and a
  press, and Tab and the mouse skip it.
- **Repainting.** Every change, from the app or from input, repaints only the widget that
  changed: `wm_invalidate_content` on its bounds, 4 pixels wider on each side for a widget
  that can show the focus ring. `widget_panel_draw(p, damage)` draws the visible widgets
  that overlap the damage, each with the clip narrowed to that area, and reads their colors
  from the theme, so a theme switch needs nothing from the apps.
- **Mouse.** The panel tracks the widget under the pointer and the widget that got the
  press, each with its part there: the option of a radio group, segmented control or
  swatch group, the item of a list, or a scrollbar's thumb or track. A press moves the
  focus to the widget, or clears it on empty space, and shows the widget pressed. Some
  widgets act on the press: a slider's thumb jumps under the pointer and follows it from
  then on, a text field puts its caret in the nearest gap between characters, a list
  selects the item, a scrollbar's track scrolls a page, and its thumb follows the pointer
  from where it was grabbed (`grab`). While the button is held, the widget looks pressed
  only while the pointer is over it, over the same part. The release is a click, toggle
  or choice only over the widget and part that got the press. `WM_MOUSE_CANCEL` ends the
  press without one. When a list scrolls or a scrollbar moves, the hover of that widget
  goes until the next move, because a different item or no thumb is under the pointer
  now.
- **Hover.** A move without a button, or a release, makes the widget under the pointer
  hovered. `WM_MOUSE_LEAVE`, which the window manager sends when the pointer leaves the
  content area or the window is hidden under it, ends the hover; `WM_MOUSE_CANCEL` ends
  the hover and any press.
- **Keyboard.** `widget_panel_key` takes the keys from the [keyboard driver](#drivers). A
  focused text field gets them first: it inserts the characters from space to `~` at the
  caret, up to `max_len`, deletes with Backspace and `KEY_DELETE`, moves the caret with
  Left, Right, Home and End, and runs `on_submit` on Enter. Then Tab and Shift+Tab move the
  focus round the widgets that can take it; Space clicks the focused button or toggles the
  focused checkbox; Enter clicks the focused button, else the primary button (a disabled
  one takes Enter and does nothing), else acts like Space; the arrows, Home and End step
  through the values of the focused radio group, segmented control, slider, list,
  scrollbar or swatch group, and stop at the ends. The design guidelines'
  [shared rules](design/README.md#components) list them by widget.
- **Focus ring.** Each panel has one focused widget. Its ring shows once a key has been
  used and while the window has the focus: `draw` checks `wm_focused()`, and a focus change
  repaints the whole window. A click moves the focus but hides the ring until the next key;
  a click between widgets leaves none focused. A list shows the focus with a 2 px border
  instead of the ring, under the same rule. A text field shows its border and its caret
  whenever it has the focus in the focused window, after a click too.

The System and Welcome windows are columns of labels. The Widgets window
(`apps/widgets.c`), which the start menu and the shell's `widgets` command open, shows
every widget: a text field that takes 40 characters, more than it shows, and that its
submit action empties in place, a list of the twelve months with six rows, a scrollbar on
its own and the accent swatches. Its status line shows the last change, and its "Disable
controls" checkbox disables the rest. The [GUI tests](#gui-tests) drive it.

## Settings and change listeners

The Settings window (`apps/settings.c`) changes the desktop's settings, and each setting
lives in the module that uses it:

| Setting | Module | Read and set with | Default |
| --- | --- | --- | --- |
| Theme and accent | `gui/theme` | `theme_get_mode`, `theme_set_mode`, `theme_get_accent`, `theme_set_accent` | Light, blue |
| Wallpaper | `gui/wallpaper` | `wallpaper_get`, `wallpaper_set` | Horizon |
| Clock format | `gui/clock` | `clock_get_format`, `clock_set_format` | 24-hour |
| Mouse speed | `drivers/mouse` | `mouse_get_speed`, `mouse_set_speed` | 5 |

- **Listeners.** Each module calls its listeners after every change, whoever made it:
  `theme_add_listener`, `wallpaper_add_listener`, `clock_add_listener` and
  `mouse_add_listener` add one, and the `_remove_` functions take it out again. A
  `struct listeners` (`lib/listeners.h`) is a short array of functions, up to
  `LISTENERS_MAX` (4), and a function is added once. `listeners_add` returns -1 when the
  list is full, or while it is being called, and is marked `warn_unused_result`, as the four
  `_add_listener` functions that return its result are, so a caller cannot ignore it.
  `lib/` cannot panic, so every caller does: a listener that went missing would leave a
  window out of date without a word. A listener may invalidate and change widgets and remove
  listeners, but not add any: `listeners_call` counts the calls in progress in `calling`, and
  a removal during a call empties the slot, which is skipped from then on and closed up when
  the call ends. `gui_run` adds the desktop's: a theme or wallpaper change repaints the
  whole screen (`apply_theme`), and a clock format change the whole taskbar
  (`apply_clock_format`), because the clock's width changes and the window buttons share
  what is left. The System window adds one to the clock format while it is open, and the
  Settings window one to all four.
- **Settings window.** A list of pages (Appearance, Wallpaper, Mouse, Clock) on the left,
  and the page shown beside it; every page's widgets are in the one panel, and a page
  switch shows that page's widgets and hides the others with `widget_set_visible`, so Tab
  skips the hidden ones. The window's `draw` calls `widget_panel_draw` and then draws the
  wallpaper preview with `wallpaper_draw`. Each widget's `on_change` calls the setter: the
  theme's segmented control `theme_set_mode`, the swatches `theme_set_accent`, the
  wallpaper list `wallpaper_set`, the slider `mouse_set_speed` and the clock's segmented
  control `clock_set_format`. Its listener, `follow_settings`, sets every widget from the
  settings as they are with `widget_set_value` and `widget_set_text`, which do not call
  `on_change`, so a change from the window comes back to it without a loop, and a change
  from the shell's `theme`, `accent`, `wallpaper`, `clock` or `mouse` command shows in the
  window at once. The window adds its listener when it opens and removes it in `destroy`.
  The wallpapers' and accents' names are the lower-case names that the shell takes, with
  the first letter in upper case.
- **Clock format.** `clock_format_time(buf, size, h, m, s)` writes the time from
  `rtc_time` in the current format: `14:05:09`, or ` 2:05:09 PM`, with the hour padded to
  two characters so the width stays the same all day (`CLOCK_LEN_24H` 8 and
  `CLOCK_LEN_12H` 11 characters). The taskbar's clock area is `clock_w` wide for the
  24-hour time and as many characters wider, to the left, as the 12-hour time is longer,
  so the text keeps its right edge.
- **Mouse speed.** From `MOUSE_SPEED_MIN` (1) to `MOUSE_SPEED_MAX` (10). `mouse_poll`
  scales each movement by speed / `MOUSE_SPEED_DEFAULT` (5): `d * speed + rest`, divided by
  5, where `rest` is what the division left over the last time, per axis, with the sign of
  its direction. So 5 moves the pointer one pixel per count, as before there was a setting,
  and a slow speed loses no movement. A new speed clears the remainders. The scaling is in
  the reader, not in the IRQ handler, so the handler and the queue stay as they were.
- **Not saved.** The settings are kept in memory only and are back to their defaults at the
  next boot. Saving them needs the file system (v0.4.0).
- **Screen resolution** is not a setting yet: changing the mode at run time needs a new
  `gfx_init`, a back buffer of the new size and the windows moved onto the new screen.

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
`color`, `theme`, `accent`, `wallpaper`, `clock`, `mouse`, `widgets`, `sleep`, `crash`,
`reboot`, `halt`. The [README](../README.md#shell) describes each one.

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
  used            4080 KiB     3.9 MiB
    reserved      1000 KiB     0.9 MiB  at boot
    allocated     3080 KiB     3.0 MiB  since boot
  free         3141132 KiB  3067.5 MiB
Kernel heap (counted in allocated): 3149824 bytes mapped
  3146096 bytes in use in 4 allocations, 3728 bytes free
```

The allocator's total is 3 KiB lower than the usable RAM of `mem`: QEMU's first usable entry
ends at 639 KiB, and the allocator counts only the 159 whole frames in it. Both read
3071.4 MiB. The allocated memory is the heap's 3076 KiB, almost all of it the desktop's
3 MiB back buffer, and the page table that maps it. The other three allocations are the
desktop's windows.

## Test harness

There are two suites: the smoke test (`make test`) checks the shell's output over the serial
port, and the [GUI tests](#gui-tests) (`make guitest`) check what is on the screen.

`make test` runs `tests/smoke-test.sh` with the `QEMU` and `QEMUFLAGS` from the Makefile.
Because the console is mirrored to COM1 and serial input always reaches the shell, the whole
system can be tested without a display:

1. Boot QEMU with `-display none -serial stdio -no-reboot`. The display adapter still
   exists, so the kernel takes the GUI path and the test covers it.
2. Type commands into the serial port through a FIFO, and wait for the `> ` prompt before
   each one. The kernel clears the UART FIFO when it sets up COM1, so nothing is typed before
   the first prompt.
3. Run `help`, `echo`, `mem`, `vm`, `free`, `heaptest`, `free` again, `uptime`, a bad
   `color`, switches of the theme and the accent, a bad `theme` and `accent`, a switch of
   the wallpaper, a bad `wallpaper`, `clock 12`, `clock 24` and a bad `clock`, `mouse 8`,
   a bad `mouse` and `mouse 5`, `widgets`, an unknown command and `halt`, and wait for QEMU
   to power off.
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
   `wallpaper`, `clock` and `mouse` must not say that the desktop is missing. `clock` must
   print the time from the RTC in the new format: an hour from 1 to 12 with AM or PM, then
   an hour from 00 to 23 without.
5. Boot a second time with a 64 KiB Multiboot module (`-initrd`). The allocator's self-test
   must pass with it, and the free frames must drop by the module's 16 frames (up to 2 more
   for its list entry and command line). Then run `crash` and check for the divide-by-zero
   panic screen.
6. Boot a third time with `-action reboot=reset`, which overrides `-no-reboot`, and run
   `reboot`. The kernel must start again and reach the shell prompt; a power-off or a crash
   would end QEMU instead.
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
10. Boot a seventh time with `-m 16M` and run `heaptest oom`. The heap must start at
    `0x01000000`, right above RAM, and the out-of-memory test must pass: failed
    allocations give their frames back, and filling and freeing the heap leaves it as it
    was.
11. Boot an eighth time with `-m 4M`, where the RAM map has no 4 MiB page, and run `vm`,
    `free`, `heaptest oom`, `wallpaper dusk`, `clock 12` and `mouse 8`. The paging
    self-test must pass and the heap must start at `0x00400000`. The back buffer does not
    fit, so the kernel must say that setting up graphics failed and start the shell in text
    mode. `vm` must show 4 KiB pages right above the first 4 MiB, where the heap is, not a
    4 MiB page of RAM. `free`
    must show as much free as the `Page frames:` line did, so the failed back buffer gave
    back every frame it took. Then `heaptest oom` must pass. The heap still has the short free end
    that its self-test leaves, so this checks that the test trims the heap before it
    compares the heap (#81). Last, `wallpaper`, `clock` and `mouse` must say that they
    apply to the desktop only, and `widgets` that the desktop is not running.

Each wait gives up after `SMOKE_TIMEOUT` seconds (default 60) or as soon as QEMU exits. On a
failure the script prints the serial log and exits with status 1. CI runs the same test on
every pull request, after building with `-Werror`; see [Building and running](building.md).

### GUI tests

`make guitest` runs `tests/gui/guitest.py` (Python 3, standard library only). It checks the
desktop as a user sees it: it boots the kernel in QEMU without a display, drives it with real
input and compares screenshots pixel by pixel with the PNGs in `tests/gui/reference/`. The
102 checks take about 165 seconds, plus the build of their kernel.

- **Kernel.** The tests boot their own kernel, `build/guitest/kernel.elf`, built with the
  version `0.0.0`: the version is on the desktop, and a release must not change the
  screenshots.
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
  blue, the changed pixels in magenta and a yellow frame around them. When the CI job fails,
  it uploads these images as an artifact.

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
If a window opens elsewhere, change its corner (`TERMINAL_AT`, `SYSTEM_AT`), and its masks
move with it. If a step moves a window, pass its masks moved with it, as `terminal-dragged`
does with `TERMINAL_FREE_FRAMES.moved(100, 150)`. The runner moves the mouse in PS/2 counts
and assumes that the pointer moves 1:1, the default mouse speed; a scenario that changes the
speed moves the mouse with `nudge` until it sets the speed back.
