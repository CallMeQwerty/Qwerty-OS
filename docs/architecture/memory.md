# Memory

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

## Memory layout

The kernel has the addresses from `0xC0000000` on, the upper quarter of the address space.
Below that nothing is mapped: those 3 GiB are for programs. The GDT segments are flat, so
paging alone decides where an address leads. The first 256 MiB of RAM are mapped at
`0xC0000000`, in the same order: that is the direct map, through which the kernel reaches
itself, the VGA memory, the boot loader's data and the page tables. The heap, the devices and
the threads' stacks have addresses of their own above it. Everything else faults.
[Paging](#paging) has the details.

| Physical address | Virtual address | What is there |
| --- | --- | --- |
| `0x00000000` | Not mapped | Real-mode IVT, and the BIOS data area at `0x400`-`0x4FF` |
| `0x000A0000` | `0xC00A0000` | VGA plane memory window. Read once at boot to copy the font |
| `0x000B8000` | `0xC00B8000` | VGA text buffer: 80x25 cells of character and attribute |
| `0x00100000` (1 MiB) | `0x00100000` until paging is on | `.boot`: the Multiboot header and `_start` |
| next 4 KiB boundary | `0xC0101000` | Kernel `.text`, read-only |
| next 4 KiB boundary | the same + `0xC0000000` | `.rodata`, read-only |
| next 4 KiB boundary | the same + `0xC0000000` | `.data` |
| next 4 KiB boundary | the same + `0xC0000000` | `.bss`: the boot stack's guard page, which is not mapped, the 16 KiB boot stack, the 8 KiB [panic stack](boot.md#the-panic-stack), the IDT, the two 128 KiB page frame bitmaps, the page directory and the first page table, the console's 1,025 lines, the font, driver queues |
| wherever the boot loader put it | the same + `0xC0000000` | Multiboot information, memory map, command line and boot loader name, read in place. QEMU puts the first two below 1 MiB and the strings in the frame after the kernel |
| any frames, above 256 MiB if there are any | from `0xD0000000` | The kernel heap, growing up as it needs pages. The desktop's 3 MiB back buffer is its biggest block |
| PCI BAR 0 of the display adapter, `0xFD000000` in QEMU | `0xFE800000` | The linear framebuffer, the only device with memory so far |

`linker.ld` links the kernel at its virtual addresses and has it loaded at 1 MiB (`AT`). Only
`.boot` is linked where it is loaded, because it runs before paging is on. `kernel_start` and
`kernel_end` are the virtual addresses of the image's first byte and of the one after its last,
`.bss` included.

`linker.ld` aligns every section but `.boot` to 4 KiB and discards `.comment`, `.note` and
`.eh_frame`. `size -A build/kernel.elf` shows how big they are. Most of the image is `.bss`,
where the frame bitmaps take 256 KiB and the console's lines 160 KiB. The image ends below 2
MiB.

Things to keep in mind:

- **Static or heap.** Buffers whose size depends on what the machine has, such as the back
  buffer sized to the screen mode, come from the [kernel heap](#kernel-heap). What has to
  exist before the heap (the frame bitmaps, the page directory, the boot stack), what
  interrupt handlers use (the keyboard and mouse queues) and what has a fixed size by
  design (the 4 KiB font, the shell's 128-character line, the three built-in windows) stays
  static. So do the console's grid and the 1,000 lines that it keeps (160 KiB), because the
  console works before the heap does.
- **Stack guard page.** The page below the boot stack is not mapped, as below every [thread's
  stack](threads.md#threads), so a stack that grows out of its 16 KiB stops the kernel with a
  [panic that says so](boot.md#double-faults-and-the-task-state-segments) instead of
  overwriting what is below it. The page takes 4 KiB of RAM that nothing uses. A function with
  more than a page of local variables could step over it, so the kernel is built with
  `-Wframe-larger-than=2048`, `-Wvla` and `-Walloca`. The deepest path measured, `cp -r` to a
  FAT32 disk, takes 4,776 bytes.
- **Read-only code.** `.text` and `.rodata` cannot be written to, not by the kernel either: a
  stray write there is a [page fault](#paging) instead of a mistake that shows much later.
  `.boot` before them is read-only too. All other RAM that is mapped is writable. `kernel_data`
  in `linker.ld` is the first address after the read-only pages.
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
  reserved or not RAM. A bit set in `reserved` means it can never be handed out, unless
  `pmm_release_module` clears it. `reserved` is a subset of `used`; keeping it apart lets
  `pmm_free_frame` tell a double free from the free of a frame that was never handed out.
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
  | Modules that end below 256 MiB, the list of modules and all their command lines | A module is the archive with the [initial files](filesystem.md#initial-files). One that ends above cannot be read, so its frames are free RAM |

- **`pmm_alloc_frame()`** marks a free frame used and returns its address. It takes the lowest
  one above 256 MiB, and only when there is none left the lowest one below. The direct map ends
  there, so the low frames stay for what the kernel must reach without mapping it first. The
  heap and the threads' stacks map whatever frame they get. It scans `used` 32 frames at a
  time, in each of the two parts from a word on below which no frame is free. It returns 0 when
  memory runs out (frame 0 is always reserved) and does not clear the frame.
- **`pmm_alloc_low_frame()`** takes a frame below 256 MiB, which `phys_to_virt` reaches, and
  returns 0 if none is left there. The kernel's page tables need such frames, and so will the
  page directories and page tables of programs, and buffers that a device reads by itself.
- **`pmm_keep_free(n)`** makes both return 0 while no more than `n` frames are free, until
  `pmm_keep_free(0)`. The [initial files](filesystem.md#initial-files) are unpacked with it, so
  that they leave enough for the desktop.
- **`pmm_free_frame(addr)`** refuses an address that is not 4 KiB aligned, a reserved frame or
  one that is not RAM, and a frame that is already free: it prints
  `pmm_free_frame: <address> is <reason>`, returns -1 and leaves the bitmaps as they were.
- **`pmm_release_module(index)`** makes the frames of a boot module free RAM once its contents
  are no longer needed, the last frame too, which the module may fill only in part. That is safe
  only if nothing else is in those frames. `pmm_init` finds out: it reserves the modules last,
  and if they reserve exactly as many frames as they touch, all of those were free RAM and none
  was shared. The kernel asks the boot loader for modules on page boundaries, and QEMU and GRUB
  do that. If a boot loader ever put a module elsewhere, its memory would stay reserved.
  `pmm_module_frames(index)` tells beforehand how many frames will come back.
- **Counts.** `pmm_total_frames()` counts the frames of usable RAM, `pmm_used_frames()` the
  ones among them that are reserved or allocated, and `pmm_free_frames()` the rest.
  `pmm_reserved_frames()` is the part of the used frames that `pmm_init` reserved; the rest
  of them are allocated. Holes, ROM and device memory are in none of the counts. With
  `-m 3G` there are 786,303 frames. Reserved at boot are 159 of low memory, those of the
  kernel image, and the frame with QEMU's command line and boot loader name.
  `pmm_ram_end_frame()` is one past the highest frame of RAM; the direct map ends there if it is
  below 256 MiB, and no device can be below it.
  The shell's `free` and the System window show these counts (see [Shell](shell.md#shell)).
- **Self-test.** `pmm_self_test()` needs every frame free, so `kernel_main` runs it right
  after `pmm_init`. It checks that every range in the table above is reserved, modules
  included, allocates every free frame, the low ones first (each must be aligned, not reserved and
  above the one before), checks that memory has run out, frees them all, and checks that the bitmaps
  and counts are back where they started. Then it checks that an unaligned address inside
  an allocated frame, a double free, frame 0, a kernel frame and a frame of the BIOS ROM are
  refused. It reads and writes only the bitmaps, never the frames, and takes about 0.1 s
  under QEMU without KVM. A failed self-test can leave the bitmaps in any state, so the
  kernel panics.

Any thread may allocate and free: a [mutex](threads.md#locks) protects the bitmaps. Interrupt
handlers must not. `kernel_start` and `kernel_end` are virtual addresses, so the allocator turns
them into physical ones ([Paging](#paging)).

## Paging

`kernel/vmm.c` has one page directory, the kernel's; [programs](#address-spaces) have others.
It is 32-bit paging without PAE, with 4 MiB pages (PSE) for most of the direct map. `_start`
turns it on before any C code runs ([Boot flow](boot.md#boot-flow)), and `vmm_init` completes
it right after the page frame allocator's self-test. Virtual addresses are `uintptr_t`,
physical addresses `uint32_t`.

| Virtual addresses | Mapped to | How |
| --- | --- | --- |
| `0x00000000`-`0xBFFFFFFF` | Not mapped here, for [programs](#address-spaces). A null pointer faults, and so does a physical address used as a pointer | |
| `0xC0000000`-`0xC03FFFFF` | The first 4 MiB of RAM, with the kernel. The first page and the one below the boot stack are not mapped | 4 KiB pages in `low_table`, a page table in `.bss` |
| `0xC0400000`-`0xCFFFFFFF` | RAM from 4 MiB up to 256 MiB, or up to its end, rounded up to 4 MiB | 4 MiB pages, one page directory entry each and no page tables |
| `0xD0000000`-`0xFE7FFFFF` | The kernel heap's pages from the bottom up, each backed by any free frame; up to 744 MiB | 4 KiB pages through `vmm_map` |
| `0xFE800000`-`0xFF7FFFFF` | Device memory from the bottom up: the framebuffer; up to 16 MiB | 4 KiB pages, uncached, through `vmm_map_device` |
| `0xFF800000`-`0xFFBFFFFF` | The [threads' stacks](threads.md#threads), each 16 KiB with at least 16 KiB below it that are not mapped, backed by any free frames | 4 KiB pages through `vmm_map` |
| `0xFFC00000`-`0xFFFFFFFF` | Not mapped, for mappings that are soon gone again, such as the self-test's | 4 KiB pages through `vmm_map` |

Everything is mapped for ring 0 only, and read/write apart from the kernel's code and
constants. RAM and the heap are cached as usual; device memory is not. With `-m 4M`,
`low_table` maps all of RAM. Less than 3 MiB of frames is free then, too little for the
desktop's 3 MiB back buffer, so the kernel stays in text mode with the shell. The desktop needs
a little more than 5 MiB of RAM; `-m 5M` is just too little.

- **Why 256 MiB.** The kernel has 1 GiB of addresses, too few to map 3 GiB of RAM and have room
  for the heap. What has to be in the direct map is little: the kernel image, what the boot
  loader left, and the page tables. The heap got most of the rest.
- **What the boot loader left** is read in place, so it must be in the direct map, and it is,
  however much RAM there is. GRUB puts its data between `0x10000` and `0xA0000`: the Multiboot
  information, the memory map, the list of modules and the strings. The modules get the lowest
  free place from 1 MiB up (`grub-core/loader/multiboot.c` and `i386/multiboot_mbi.c` in GRUB's
  source). With 3 GiB of RAM that is `0x10000` for the data, and for the archive `0x2DE000`,
  about 1 MiB behind the kernel. QEMU puts the modules right behind the kernel. `mem` shows
  both places, and `make iso-test` checks them with GRUB and 3 GiB of RAM. Should another boot
  loader put its data above 256 MiB, the kernel panics and says which part is out of reach
  (`bootinfo_init`).
- **A module that ends above 256 MiB** is a different matter. That takes an archive with the
  initial files of over 253 MiB. The kernel cannot read it, says so and starts without the
  files. `pmm_init` does not even reserve its memory (`pmm_keeps_module`), because it can cover
  all of the direct map, where the page tables have to be. If an archive ends just below 256
  MiB and leaves less than the page tables need, 768 KiB with 3 GiB of RAM, the kernel panics
  and says how much memory the modules take.
- **Page tables.** `vmm_init` makes all page tables that the kernel will ever have: two for the
  stacks and the last 4 MiB, four for the devices, and one for each 4 MiB of RAM for the heap,
  which can never need more addresses than that, up to 186. That is 768 KiB with 3 GiB of RAM
  and 28 KiB with 4 MiB. So the kernel's part of the page directory never changes again. Each
  program's page directory has a copy of it, and no copy can become out of date. `vmm_map`
  panics if a page above `0xC0000000` has no page table.
- **Null guard.** Nothing is mapped at address 0. `crash null` reads address 0 to show the
  result, `crash low` the address `0x100000`, where the kernel is in physical memory. The first
  page of the direct map is left out as well, for a physical address of 0 that became a
  pointer. It holds the real-mode IVT and the BIOS data area (`0x400`-`0x4FF`), which nothing
  reads after boot. Code that needs the BIOS data area must map frame 0 at another address with
  `vmm_map` while it reads it. The first will be an ACPI table search on real hardware: it
  finds the EBDA through the segment stored at `0x40E`.
- **Stack guard.** The page below the boot stack, `boot_stack_guard` in `boot.asm`, is left out
  of `low_table` too; see [Memory layout](#memory-layout). `linker.ld` checks that it is in the
  first 4 MiB.
- **`vmm_init()`** checks CPUID for 4 MiB pages and panics without them. It takes the two guard
  pages and everything above the end of RAM out of the direct map, which `_start` mapped whole,
  makes the kernel's code and constants read-only (from `kernel_start` to `kernel_data`), makes
  the page tables and flushes the TLB. `CR3` stays the same from `_start` on. `CR0.WP`, which
  `_start` sets with `CR0.PG`, makes read-only pages read-only for ring 0 too.
- **Mapping pages.** `vmm_map(virt, phys, flags)` maps one 4 KiB page, read-only unless `flags`
  has `VMM_WRITE`. It refuses unaligned addresses, a page that is mapped already, and
  everything below the heap. Up to `0xC0000000` those addresses are for programs, which have
  page directories of their own, and stay empty in the kernel's. Then comes the direct map,
  where the pages that are not mapped are left out on purpose. It also refuses the guard below
  each thread's stack. `vmm_unmap(virt)` removes a 4 KiB page; freeing the frame behind it is
  the caller's job. Both flush their page from the TLB with `invlpg`; `vmm_flush_tlb()` flushes
  it all. `vmm_translate(virt, &phys)` looks an address up.
- **The heap's addresses.** `vmm_heap_window(&start, &end)` returns the kernel heap's part of
  the address space: `0xD0000000` to `0xFE7FFFFF`, or as many addresses from there as there is
  RAM. Nothing else may map pages there, or the heap would stop growing at them without a
  message.
- **Devices.** `vmm_map_device(phys, size)` maps device memory and returns the virtual address
  to use. The devices have 16 MiB of their own, where the heap never gets. The area fills from
  the bottom. Memory that is mapped already keeps its address, and the last mapping can grow in
  place, as the framebuffer does when the resolution goes up. Once another device is mapped
  after it, a higher resolution gives it a new place, so the area must hold the largest
  framebuffer twice, 8 MiB each in 1920x1080. Nothing is ever unmapped. When the area is full
  the function returns 0, and the desktop stays in text mode or in the resolution it has. For a
  driver that needs more, `VMM_DEVICES_START` and `VMM_HEAP_END` in `vmm.h` can be lowered;
  each 4 MiB take 4 KiB of RAM for a page table. An address below the end of RAM is refused as
  well, such as the 0 of a device that the firmware gave none: what is written there would
  overwrite the kernel. The pages are uncached: `PCD` is set and `PWT` clear, which with the
  default PAT means UC-. Reads and writes go straight to the device, but an MTRR can still make
  the range write-combining, as firmware may do for a framebuffer on real hardware. `vm` marks
  these ranges `uncached`.
- **Self-test.** `vmm_self_test()` runs right after `vmm_init`. In the last 4 MiB it maps a
  frame at a second address and checks that both addresses reach the same memory, that
  `vmm_translate` finds it, and that pages below `0xC0000000`, in the direct map and in the
  guard below a thread's stack, unaligned addresses and a second mapping of the page are
  refused. Then it unmaps the page, checks that it is gone, and gives back the frame. A failure
  panics.
- **`vm`** prints whether paging is on, read from `CR0` and `CR4` when it runs, and walks the
  page tables, printing each range of addresses that is mapped alike:

  ```text
  Paging: on (CR0.PG = 1, CR4.PSE = 1), page directory at 0x001cf000
    00000000-c0000fff  not mapped
    c0001000-c00fffff -> 00001000  4 KiB pages, read/write
    c0100000-c0149fff -> 00100000  4 KiB pages, read-only
    c014a000-c014afff -> 0014a000  4 KiB pages, read/write
    c014b000-c014bfff  not mapped
    c014c000-c03fffff -> 0014c000  4 KiB pages, read/write
    c0400000-cfffffff -> 00400000  4 MiB pages, read/write
    d0000000-d0000fff -> 10000000  4 KiB pages, read/write
    d0001000-d0300fff -> 10009000  4 KiB pages, read/write
    d0301000-fe7fffff  not mapped
    fe800000-feafffff -> fd000000  4 KiB pages, read/write, uncached
    feb00000-ff803fff  not mapped
    ff804000-ff807fff -> 10002000  4 KiB pages, read/write
    ff808000-ff80bfff  not mapped
    ff80c000-ff80cfff -> 10001000  4 KiB pages, read/write
    ff80d000-ff80ffff -> 10006000  4 KiB pages, read/write
    ff810000-ffffffff  not mapped
  ```

  The page at `0xC014B000` is the boot stack's guard page. The runs at `0xD0000000` are the
  heap, most of it the desktop's back buffer. The one at `0xFF804000` is the idle thread's stack,
  and the two at `0xFF80C000` are the shell's. Their frames come from above 256 MiB, `0x10000000`.

- **Page faults.** Exception 14 panics with the address from `CR2`, the error code's bits in
  words, and the registers, `EIP` included:

  ```text
  *** KERNEL PANIC: Page fault (exception 14) ***
  Address 0x00000000: page not present, read, kernel mode
  err=00000000  eip=c0133610  cs=0008  eflags=00000246
  eax=00000000  ebx=c01d41a6  ecx=c013a1eb  edx=c01d41aa
  esi=c01d41a0  edi=c0145400  ebp=c014bee8  esp=c014bee0  cr2=00000000
  System halted.
  ```

  The words come from the error code: bit 0 gives `page not present` or
  `protection violation`, bit 1 `read` or `write`, bit 2 `kernel mode` or `user mode`, and
  bit 3 adds `reserved bit set`. Bit 4 would say `instruction fetch` instead of `read` or
  `write`, but with 32-bit paging the CPU sets it only when SMEP, or PAE with NX, is on.
  Neither is on here, so a jump or call to an unmapped address, such as a null function
  pointer, reports `read`. Such a fault has `EIP` at the address in `CR2`, or just below it
  when the instruction starts on the page before.

**Physical addresses and pointers.** `kernel/phys.h` has the only two functions that turn one
into the other: `phys_to_virt(phys)` and `virt_to_phys(pointer)`, which add and subtract
`KERNEL_OFFSET`, `0xC0000000`. They are for the direct map only: the page tables, the kernel
image, the VGA memory and what the boot loader left, which is the Multiboot information, the
memory map, the modules and the strings. For any other address they panic, with the address and
the place in the code that asked: right behind the direct map is the heap, which a wrong
pointer would overwrite. A frame from `pmm_alloc_frame` is usually above it. Whoever wants to
use a frame without mapping it takes it from `pmm_alloc_low_frame`. For the heap, the stacks
and the devices, `vmm_translate` finds the physical address.

## Address spaces

`kernel/space.c` makes the address spaces for programs. There are no programs yet
([#21](https://github.com/CallMeQwerty/Qwerty-OS/issues/21)), only the tests use it. Each space
has a page directory of its own. The addresses from `0x00400000` to `0xBFFFF000`
(`SPACE_START`, `SPACE_END`) belong to the program. The entries from `0xC0000000` on are a copy
of the kernel's, which never change, so the kernel's code, its data and all stacks are the same
in every space, and interrupts can come in any of them.

- **Using one.** `thread_use_space(s)` puts the calling thread into a space, and every
  [switch](threads.md#scheduler) to the thread loads its page directory. A thread without a
  space has the kernel's, where a program's addresses fault. `CR3` is written only if it
  changes, because that empties the TLB. In QEMU without KVM a switch between two threads takes
  0.3 µs, and 4 µs if the page directory changes.
- **Changing one.** `space_map(start, pages, flags)`, `space_unmap` and `space_protect` change
  the space of the calling thread, so they need no lock. They panic if a second thread uses it:
  one can enter only for a copy, while the other waits. New pages are zeros, and read-only
  without `VMM_WRITE`. The range can come from a program: if a page is outside the program's
  addresses, is mapped already, or is not mapped and should be, they return -1 and change
  nothing. `space_map` first compares what it needs with the free frames, so a program that
  asks for 3 GiB does not take, and clear, all of the memory before it gets its error.
- **Frames.** The pages can have any frames, also those above 256 MiB. The page tables and the
  page directory need `pmm_alloc_low_frame`. Page tables stay until the space ends, also after
  `space_unmap`, or when `space_map` runs out of memory halfway. So a program can hold up to 3
  MiB of the memory below 256 MiB with them, and next to no pages. `frames` in `struct space`
  counts all of them. `space_destroy` gives them back, and panics if the count is not 0 then,
  if a thread still uses the space, or if the kernel's entries in it are not the kernel's.
- **Copies.** `kernel/usercopy.c` has the only code that touches a program's memory: `copy_in`,
  `copy_out` and `copy_string`. The address comes from the program and can be anything. They
  compare it with `SPACE_START` and `SPACE_END` before the first access, because in ring 0 an
  address of the kernel's would not fault. If a page is missing or read-only, the CPU faults in
  the middle of the copy. The addresses of the copying instructions are in a list that
  `linker.ld` puts together, and the page fault handler looks there: it lets the copy go on
  behind the instruction, which returns -1. Every other fault is a panic, also one in a copy on
  the kernel's side. So is a copy with a lock held, in an interrupt handler, in a thread
  without a space, or with a kernel's pointer below `0xC0000000`.

## Kernel heap

`kernel/heap.c` gives the kernel memory of any size: `kmalloc(size)`, `kzalloc(size)`
(cleared), `krealloc(p, size)` and `kfree(p)`. Every pointer it hands out is 16-byte
aligned. It is a first-fit allocator with one free list, in its own part of the address space
([Paging](#paging)).

- **Place.** `heap_init()` takes the start of `vmm_heap_window` as the heap's start,
  `0xD0000000`, and maps nothing yet.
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
- **Growing.** When no free block fits, the heap asks `vmm_heap_window` for the end
  of its addresses, takes frames from `pmm_alloc_frame` and maps them with `vmm_map` at its
  end, at least 64 KiB at a time, or just what it needs when 64 KiB of frames are not to be
  had. A free last block grows; otherwise the new pages become a new free block. If frames
  or addresses run out, `kmalloc` returns `NULL` and the pages mapped so far are given
  back. The heap's frames need not be contiguous: each page maps whatever frame the allocator
  hands out.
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
  kfree(0xd0300210): block at 0xd0300200, magic f4eeb10c, size 3584, requested 0
  Problem at 0xd0300210, called from 0xc0133644.
  ```

  `addr2line -f -e build/kernel.elf 0xc0133644` names the caller, here `cmd_crash` at the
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
- **Each thread's share.** The heap also counts for each thread what it took less what it gave
  back; `thread_join` adds the count of the thread that ended to that of the caller.
  `heap_get_stats` returns the caller's share, and how often the other threads used the heap. So
  a test can tell whether something gave back all its memory, also while the desktop allocates:
  it compares its share. The size of the heap and the free page frames only say something if no
  other thread used the heap, so the tests compare them only then. A block that one thread takes
  and another one frees is missing in the one's share and too much in the other's. That can only
  happen to a test if a window shows a folder of the test meanwhile.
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
- **Stress test.** `heaptest [n]` in the shell (`kernel/heap_stress.c`) makes `n` random calls,
  20,000 by default, on 128 slots: `kmalloc` or `kzalloc` of 1 B to 64 KiB into an empty slot,
  or `krealloc` or `kfree` of a full one. Every byte of every block holds a pattern made from
  the block's seed and the byte's offset; the whole block is checked before it is resized or
  freed, and the kept part after `krealloc`. `heap_check()` runs every 64 calls. At the end
  everything is freed, and no block or byte may be left of the thread's share, and the heap must
  have unmapped the pages it grew by. Trimmed with `heap_trim()` before the run and after it,
  the heap must have the same size; without that, a short free end from before the run, such as
  the one a 32 KiB block allocated at boot leaves, could be unmapped by the run's last `kfree`.
  It prints its counts and `heaptest: passed`, or what failed. 20,000 calls write and check
  about 60 MiB and take about a second under QEMU without KVM.
- **Out of memory.** `heaptest oom` runs the heap out of memory. A `kmalloc` larger than the
  free RAM and what is free in the heap together must return `NULL` and give back every frame it
  mapped. A `krealloc` that large must return `NULL` and leave its block as it was. Then 64 KiB
  blocks fill the heap until `kmalloc` returns `NULL`, and freeing them must leave the thread's
  share as it was, the heap's size too (trimmed before and after, as in the stress test), and as
  many frames free as before. It is meant for a small `-m`, where frames run out before the
  window: the smoke test runs it with `-m 16M`.

- **Failing on purpose.** After `heap_fail_after(n)` the heap hands out `n` more blocks and then
  none, until `heap_fail_after(-1)`. Only the thread that called it is affected. The [file
  system tests](filesystem.md#tests) use it to run out of memory at every step of a call.

Any thread may use the heap: every function holds a [mutex](threads.md#locks) from start to end.
Interrupt handlers must not. Its page tables are there from the start, so it takes frames only
for its pages.
