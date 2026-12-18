# Architecture

This document describes how Qwerty OS works today: how it boots, where things sit in memory,
how interrupts reach the drivers, and how the console, the graphics code, the window manager
and the shell fit together. File paths are relative to `src/` unless they say otherwise.

Qwerty OS is a single 32-bit kernel image. Everything runs in ring 0 on one CPU, without a
kernel heap and without processes. Physical memory is tracked in 4 KiB frames, and paging
identity-maps RAM with the first page left out, so a null pointer faults. The
[roadmap](../ROADMAP.md) adds the rest; this document will change with it.

## Contents

- [Source tree](#source-tree)
- [Boot flow](#boot-flow)
- [Memory layout](#memory-layout)
- [Physical memory](#physical-memory)
- [Paging](#paging)
- [CPU setup](#cpu-setup)
- [Interrupt path](#interrupt-path)
- [Drivers](#drivers)
- [Console](#console)
- [Graphics](#graphics)
- [Theme](#theme)
- [Window manager and event loop](#window-manager-and-event-loop)
- [Shell](#shell)
- [Test harness](#test-harness)

## Source tree

| Directory | Contents | Depends on |
| --- | --- | --- |
| `arch/x86/` | Multiboot entry, GDT, IDT and interrupt stubs, 8259 PIC, port I/O, reboot and power-off | `kernel/` (panic output only) |
| `drivers/` | One `.c`/`.h` pair per device | `arch/x86/` |
| `lib/` | Freestanding helpers: `mem*`, `str*`, the `printf` engine | nothing |
| `kernel/` | `kernel_main`, the console, the boot memory map, the page frame allocator (`pmm`), paging (`vmm`), `panic` | `arch/x86/`, `drivers/`, `lib/`; `kernel.c` starts every subsystem |
| `gui/` | `gfx` (drawing), `theme` (colors and sizes) and `gui` (window manager, taskbar, event loop) | `drivers/`, `kernel/`, `lib/`, `shell/` |
| `shell/` | Line editor and built-in commands | `arch/x86/`, `drivers/`, `gui/theme`, `kernel/`, `lib/` |

Dependencies point one way: `lib/` at the bottom, then `arch/x86/` and `drivers/`, then the
console, then `gui/` and `shell/` on top, with `kernel_main` starting everything. The one
back edge is the exception handler in `arch/x86/idt.c`, which stops the kernel through
`panic_regs` in `kernel/panic.c`. The shell's `theme` and `accent` commands use
`gui/theme`, which depends on nothing.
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
    vmmtest -->|yes| drivers["timer_init, keyboard_init, mouse_init"]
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
   | 2 | magic check | Without the Multiboot magic, prints an error in white on red and halts |
   | 3 | `gdt_init()` | Loads the flat GDT and reloads every segment register |
   | 4 | `pic_init()` | Moves IRQ 0-15 to vectors 32-47 and masks them all |
   | 5 | `idt_init()` | Points vectors 0-47 at the assembly stubs and loads the IDT |
   | 6 | `pmm_init(mbi)` | Builds the page frame bitmaps from the memory map and reserves low memory, the kernel and the Multiboot data; see [Physical memory](#physical-memory) |
   | 7 | `pmm_self_test()` | Allocates and frees every free frame. It needs every frame free, so it runs before anything else can allocate. If it fails, `panic` prints why and halts |
   | 8 | `vmm_init()` | Builds the page directory, identity-maps RAM without the first page and turns paging on; see [Paging](#paging) |
   | 9 | `vmm_self_test()` | Maps, checks and unmaps a test page. If it fails, `panic` prints why and halts |
   | 10 | `timer_init()` | PIT at 100 Hz, unmasks IRQ 0 |
   | 11 | `keyboard_init()` | Drains the PS/2 output buffer, unmasks IRQ 1 |
   | 12 | `mouse_init()` | Enables the PS/2 aux port and the mouse, unmasks IRQ 12. It polls the controller, so it must run before `sti` |
   | 13 | `sti` | Interrupts on |
   | 14 | `kprintf` | Prints the version, `GDT, IDT, PIC, paging, timer, keyboard and mouse ready.`, the usable memory and `Page frames: <free> of <total> free, self-test passed.` |
   | 15 | `gui_run(mbi)` | Starts the desktop; returns only if there is no usable display adapter |
   | 16 | fallback | Prints that it stays in text mode, starts the shell and feeds it `console_getchar()` forever |

5. **`gui_run`** (`gui/gui.c`) checks for the Bochs display adapter. If there is one, it moves
   the console into a RAM buffer (keeping the boot messages), copies the 8x16 font out of VGA
   memory while the card is still in text mode, maps the framebuffer (`vmm_map_device`) and
   switches to 1024x768x32. If either fails, it moves the console back to the VGA text
   screen and returns. Otherwise it applies the theme (cursor colors), installs the repaint
   hooks for theme switches and for panics, prints the `Graphics:` line, starts the shell,
   paints the whole screen and enters the event loop.

## Memory layout

Paging is on, but it identity-maps everything the kernel uses: a pointer's virtual address
is its physical address, and the GDT segments are flat. The kernel reaches the VGA memory,
the framebuffer and the boot loader's data through plain pointers. The addresses that are
not mapped fault: the first 4 KiB, everything between the end of RAM and the framebuffer,
and everything above the framebuffer. [Paging](#paging) has the details.

| Address | What is there |
| --- | --- |
| `0x00000000` | Real-mode IVT, and the BIOS data area at `0x400`-`0x4FF`. Not mapped: a null pointer faults |
| `0x000A0000` | VGA plane memory window. Read once at boot to copy the font |
| `0x000B8000` | VGA text buffer: 80x25 cells of character and attribute |
| `0x00100000` (1 MiB) | Kernel `.text`, with the Multiboot header first |
| next 4 KiB boundary | `.rodata` |
| next 4 KiB boundary | `.data` |
| next 4 KiB boundary | `.bss`: the 16 KiB boot stack, the IDT, the 3 MiB back buffer, the two 128 KiB page frame bitmaps, the page directory and the first page table, the terminal cells, the font, driver queues |
| `kernel_end` | End of the image, `.bss` included; `linker.ld` defines it and `kernel_start` (1 MiB) |
| end of RAM | With `-m 3G`, `0xBFFE0000`; mapped up to the next 4 MiB boundary, `0xC0000000` |
| PCI BAR 0 of the display adapter | Linear framebuffer, `0xFD000000` in QEMU; the 4 MiB from there are mapped, uncached |
| wherever the boot loader put it | Multiboot information, memory map, command line and boot loader name, read in place. QEMU puts the first two below 1 MiB and the strings in the frame after `kernel_end` |

`linker.ld` aligns every section to 4 KiB and discards `.comment`, `.note` and `.eh_frame`.
In a current build `.text` is about 25 KiB, `.rodata` about 5.5 KiB and `.data` under
1 KiB; `.bss` is about 3.3 MiB, almost all of it the back buffer and the frame bitmaps, so
the image ends at about 4.3 MiB (`size -A build/kernel.elf` shows the exact numbers).

Things to keep in mind:

- **No heap.** Every buffer is a static array sized at compile time. The page frame
  allocator hands out whole frames and keeps the kernel image, the Multiboot data and low
  memory out of them, but nothing allocates yet; the kernel heap comes in v0.2.0.
- **No stack guard page.** The boot stack sits at the start of `.bss`, so a stack overflow
  silently overwrites `.data` and `.rodata` below it. Paging protects only the addresses it
  leaves unmapped; all of RAM, the kernel included, is writable.
- **Usable RAM** comes from the Multiboot memory map (`memory_usable_mib` in
  `kernel/memory.c`): the sum of all type 1 (usable) entries, or `mem_lower + mem_upper` if
  there is no map. With QEMU's `-m 3G` it reports about 3071 MiB.

## Physical memory

`kernel/pmm.c` is the page frame allocator. It hands out physical memory in frames of
4 KiB, the unit that paging maps. Addresses are `uint32_t` physical addresses: without PAE
the CPU cannot reach RAM above 4 GiB, so the allocator ignores it (with `-m 4G` QEMU puts
1 GiB there, which `mem` counts and the allocator does not).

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
  `-m 3G` there are 786,303 frames, and about 1,000 are reserved at boot: 159 of low
  memory, the kernel image, and the frame with QEMU's command line and boot loader name.
  `pmm_ram_end_frame()` is one past the highest frame of RAM; paging maps RAM up to it.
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
| From there up to the framebuffer | Not mapped | |
| The framebuffer, rounded out to 4 MiB | The same physical addresses | 4 MiB pages, uncached, mapped by `gfx_init` through `vmm_map_device` |
| Above the framebuffer | Not mapped | |

With `-m 3G`, RAM is mapped up to `0xC0000000` and the framebuffer from `0xFD000000` to
`0xFD3FFFFF`. Everything is mapped read/write, for ring 0 only. RAM is cached as usual;
device memory is not.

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
  it all. `vmm_translate(virt, &phys)` looks an address up. The kernel heap can map its
  pages with these anywhere outside the RAM map and the devices, for example from the first
  4 MiB boundary above the end of RAM.
- **Devices.** `vmm_map_device(phys, size)` maps device memory in 4 MiB pages and returns
  the virtual address to use. Today that is `phys`; callers use what it returns, so that
  devices can move when the kernel does. The pages are uncached: `PCD` is set and `PWT`
  clear, which with the default PAT means UC-. Reads and writes go straight to the device,
  but an MTRR can still make the range write-combining, as firmware may do for a
  framebuffer on real hardware. `vm` marks these ranges `uncached`.
- **Self-test.** `vmm_self_test()` runs right after `vmm_init`. In the highest 4 MiB that
  has nothing mapped, it maps a frame at a second address and checks that both addresses
  reach the same memory, that `vmm_translate` finds it, and that the first page, unaligned
  addresses, a second mapping of the page and an address in the RAM map are refused. Then
  it unmaps the page, checks that it is gone, and gives back the frame and the page table.
  A failure panics.
- **`vm`** prints whether paging is on, read from `CR0` and `CR4` when it runs, and walks the
  page tables, printing each range of addresses that is mapped alike:

  ```text
  Paging: on (CR0.PG = 1, CR4.PSE = 1), page directory at 0x00452000
    00000000-00000fff  not mapped
    00001000-003fffff -> 00001000  4 KiB pages, read/write
    00400000-bfffffff -> 00400000  4 MiB pages, read/write
    c0000000-fcffffff  not mapped
    fd000000-fd3fffff -> fd000000  4 MiB pages, read/write, uncached
    fd400000-ffffffff  not mapped
  ```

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

`kernel_phys` can then subtract the offset, but `table_at` cannot simply add it. Once user
space takes the lower 3 GiB, the kernel's 1 GiB cannot map all of RAM, so a page table that
`pmm_alloc_frame` hands out may have no kernel address. The move needs another way to reach
page tables, such as a page directory entry that points at the page directory itself, or a
slot where one page table at a time is mapped while it is changed.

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
  letter arrives as 1-26. Keys with the `0xE0` prefix (arrows, right Ctrl, keypad `/`) are
  ignored. The IRQ handler skips bytes that the controller marks as mouse data.
- **Mouse.** `mouse_init` enables the aux port, turns on IRQ 12 in the controller
  configuration byte, and sends "set defaults" (`0xF6`) and "enable streaming" (`0xF4`)
  through the `0xD4` prefix. The IRQ handler assembles 3-byte packets, resynchronizes on bit
  3 of the first byte, drops packets with an overflow bit, sign-extends the 9-bit deltas and
  flips Y so that +Y points down the screen.
- **Input queues.** The keyboard fills a 128-byte ring buffer of characters, the mouse a
  64-entry ring of events. Each has one producer and one consumer: the IRQ handler only
  moves `head`, the reader only moves `tail`, so neither needs a lock. When a queue is full,
  new input is dropped.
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

1. **Mode set.** `gfx_init(1024, 768)` calls `bga_set_mode(1024, 768, 32)`, takes the pitch
   (bytes per row) from the adapter's virtual width times 4, and the framebuffer address from
   `bga_framebuffer`. Pixels are `0x00RRGGBB`.
2. **Back buffer.** All drawing goes to `backbuf`, a static 1024x768 array of 32-bit pixels
   in `.bss` (3 MiB). `gfx_fill` fills rows with `rep stosl`. `gfx_char` and `gfx_text` draw
   8x16 glyphs from the font copied out of VGA memory at boot, either transparent or with a
   background color.
3. **Clipping.** Every drawing call is clipped to the current clip rectangle, which
   `gfx_set_clip` keeps inside the screen. The window manager sets it to the damaged area
   while it repaints, and narrows it to the window's content area while a window draws its
   content.
4. **Present.** `gfx_present(rect)` copies the rows of a rectangle from the back buffer to
   the framebuffer with `rep movsl`.
5. **Cursor.** The 12x19 arrow is drawn straight onto the framebuffer and never into the back
   buffer. To move it, `gfx_cursor_move` presents the old cursor rectangle from the back
   buffer, which erases it, and draws the arrow at the new position. `gfx_present` redraws
   the cursor whenever it overwrites it. Moving the mouse therefore never repaints a window.
   The arrow's outline and fill colors come from the theme through `gfx_set_cursor_colors`,
   so `gfx` keeps no colors of its own.

`gfx.h` also names the glyph size, `GFX_GLYPH_W` by `GFX_GLYPH_H` (8x16), which the window
manager uses for text layout.

## Theme

The desktop's colors and its window and taskbar sizes come from a theme, so that switching
the theme or the accent changes the whole desktop without touching the drawing code.

- **`struct theme`** (`gui/theme.h`) holds the color tokens of the
  [design guidelines](design/README.md), with the token names in snake case (the token
  `surface-text` is the field `surface_text`): the wallpaper gradient and desktop label,
  frames, active and inactive title bars, the focused window's close button, the panel
  surface and its text, the accent and its hover and pressed shades, the taskbar and its
  buttons, the cursor, and the terminal's 16 text and 16 background colors. It also holds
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
- **Switching.** `theme_set_mode()` and `theme_set_accent()` change the theme and call a
  change hook. The GUI's hook sets the cursor colors and invalidates the whole screen, so the
  next `compose` repaints everything in the new colors. Until UI Settings (#11) exists, the
  shell's `theme` and `accent` commands call them. In text mode no hook is set
  (`theme_is_shown()` is 0), and the commands say that the theme applies to the desktop
  only.
- **Drawing and layout code** in `gui/gui.c` reads its colors and its window and taskbar
  metrics from `theme_current()`; there are no color literals left in it. The screen size
  and the glyph size are not part of the theme.

## Window manager and event loop

`gui/gui.c` holds a fixed table of three windows. Each has a title, the position of its
outer frame, the size of its content area, a visible flag and a callback that paints the
content area. The frame around the content comes from the theme: `frame_rect` adds the
border and the title bar to the content size, and `content_rect` and `close_rect` are
computed from the same metrics, so a theme with other sizes lays the windows out correctly.

| Window | Content size | Content |
| --- | --- | --- |
| Terminal | 640x400 (80x25 cells of 8x16) | The console grid, in the theme's terminal colors (the VGA palette, six text colors tuned for contrast) |
| System | 300x112 | Usable memory, screen mode, uptime, clock, boot loader name |
| Welcome | 324x130 | Short usage notes |

In both themes a frame is a 2-pixel border, a 24-pixel title bar (top border included)
with a 16x16 close button, and the content area. The taskbar is the bottom 32 pixels of the
screen.

- **Z-order and focus.** `zorder` lists the windows from bottom to top; at boot the Terminal
  is on top. The topmost visible window has the focus: its title bar, close button and
  taskbar button use the theme's active colors (`title_active`, `danger`,
  `taskbar_button_active`). Other windows draw their close button flat, with the glyph on
  the title bar. Raising a window moves it to the end of `zorder`.
- **Damage.** `invalidate(rect)` grows `dirty`, one bounding rectangle of everything that
  needs repainting. `compose` sets the clip to `dirty`, redraws the wallpaper gradient, the
  visible windows from bottom to top and the taskbar into the back buffer, presents `dirty`
  and clears it. Moving a window invalidates its old and new frame; a focus change
  invalidates the frames of the old and the new top window and the taskbar.
- **Mouse.** `handle_mouse` drains the mouse queue, adds the deltas to the pointer position,
  clamps it to the screen and moves the cursor. A left-button press calls `on_click`:
  - on a taskbar button: shows and raises that window, or hides it if it is already on top;
  - on a window: raises it, then closes it if the press is on the close button, or starts a
    drag if the press is on the title bar.

  While a drag is active, every movement moves the window, clamped so that its title bar
  stays reachable. Releasing the button ends the drag.
- **Keyboard.** Keys go to the shell only while the Terminal has the focus. Serial input
  always goes to the shell; that is how `make test` drives it.
- **Terminal output.** `sync_terminal` turns the console's dirty rows into a damaged
  rectangle inside the Terminal window.
- **Clock.** Once a second the loop invalidates the taskbar clock and the System window
  content, which read the RTC and the tick count when they are drawn.

The event loop never returns:

```c
for (;;) {
    handle_mouse();
    handle_keys();
    sync_terminal();
    /* once a second: invalidate the clock and the System window */
    compose();
    /* cli; if no keyboard or mouse input is waiting: sti; hlt, else sti */
}
```

The idle step uses the same `cli`, check, `sti; hlt` sequence as `console_getchar`, so the
CPU sleeps until the next interrupt without missing input. The timer wakes it at least 100
times a second, which also polls the serial port and updates the clock.

Before a panic halts the CPU, the flush hook (`panic_repaint`) ends any drag, raises the
Terminal and repaints the whole screen.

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

Commands: `help`, `about`, `clear`, `echo`, `uptime`, `mem`, `vm`, `color`, `theme`,
`accent`, `sleep`, `crash`, `reboot`, `halt`. The [README](../README.md#shell) describes
each one.

## Test harness

`make test` runs `tests/smoke-test.sh` with the `QEMU` and `QEMUFLAGS` from the Makefile.
Because the console is mirrored to COM1 and serial input always reaches the shell, the whole
system can be tested without a display:

1. Boot QEMU with `-display none -serial stdio -no-reboot`. The display adapter still
   exists, so the kernel takes the GUI path and the test covers it.
2. Type commands into the serial port through a FIFO, and wait for the `> ` prompt before
   each one. The kernel clears the UART FIFO when it sets up COM1, so nothing is typed before
   the first prompt.
3. Run `help`, `echo`, `mem`, `vm`, `uptime`, a bad `color`, switches of the theme and the
   accent, a bad `theme` and `accent`, an unknown command and `halt`, and wait for QEMU to
   power off.
4. Check the serial log for the version, the init and graphics messages, each command's
   output, about 3 GiB of usable RAM (the test expects `-m 3G`) and the memory map entry at
   1 MiB, and that there was no kernel panic. The `Page frames:` line must report a passed
   allocator self-test and a frame total within 1 MiB of the usable RAM that `mem` reports,
   with between 1 MiB and 64 MiB of it in use at boot. `vm` must report `CR0.PG = 1` and
   the expected map: the first page unmapped, RAM up to `0xc0000000`, nothing up to the
   framebuffer, and the framebuffer's 4 MiB.
5. Boot a second time with a 64 KiB Multiboot module (`-initrd`). The allocator's self-test
   must pass with it, and the free frames must drop by the module's 16 frames (up to 2 more
   for its list entry and command line). Then run `crash` and check for the divide-by-zero
   panic screen.
6. Boot a third time with `-action reboot=reset`, which overrides `-no-reboot`, and run
   `reboot`. The kernel must start again and reach the shell prompt; a power-off or a crash
   would end QEMU instead.
7. Boot a fourth time on a PC without ACPI (`-machine pc,acpi=off`) and run `halt`. It must
   print that it is safe to turn off the computer, and QEMU must still be running afterwards.
8. Boot a fifth time and run `crash null`. It must end in the page-fault panic with
   `Address 0x00000000: page not present, read, kernel mode` and `cr2=00000000`. If the
   first page were mapped, the command would say so and return, and the checks would fail.

Each wait gives up after `SMOKE_TIMEOUT` seconds (default 60) or as soon as QEMU exits. On a
failure the script prints the serial log and exits with status 1. CI runs the same test on
every pull request, after building with `-Werror`; see [Building and running](building.md).
