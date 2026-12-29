# Memory

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

## Memory layout

Paging is on, but it identity-maps RAM: a pointer's virtual address is its physical address, and
the GDT segments are flat. The kernel reaches the VGA memory and the boot loader's data through
plain pointers. The kernel heap, the devices and the threads' stacks are the exceptions: they sit
above RAM, at addresses that are not the physical ones behind them. The addresses that are not
mapped fault: the first 4 KiB, the page below the boot stack, and above RAM everything that the
heap, the devices and the stacks do not use. [Paging](#paging) has the details.

| Address | What is there |
| --- | --- |
| `0x00000000` | Real-mode IVT, and the BIOS data area at `0x400`-`0x4FF`. Not mapped: a null pointer faults |
| `0x000A0000` | VGA plane memory window. Read once at boot to copy the font |
| `0x000B8000` | VGA text buffer: 80x25 cells of character and attribute |
| `0x00100000` (1 MiB) | Kernel `.text`, with the Multiboot header first |
| next 4 KiB boundary | `.rodata` |
| next 4 KiB boundary | `.data` |
| next 4 KiB boundary | `.bss`: the boot stack's guard page, which is not mapped, the 16 KiB boot stack, the 8 KiB [panic stack](boot.md#the-panic-stack), the IDT, the two 128 KiB page frame bitmaps, the page directory and the first page table, the console's 1,025 lines, the font, driver queues |
| `kernel_end` | End of the image, `.bss` included; `linker.ld` defines it and `kernel_start` (1 MiB) |
| end of RAM | With `-m 3G`, `0xBFFE0000`; mapped up to the next 4 MiB boundary, `0xC0000000` |
| `0xC0000000` with `-m 3G` | The kernel heap: the first 4 MiB boundary above RAM, growing up as it needs pages. The desktop's 3 MiB back buffer is its biggest block |
| `0xFB800000` | The devices, 64 MiB. The linear framebuffer is the only one so far; its physical address is PCI BAR 0 of the display adapter, `0xFD000000` in QEMU |
| wherever the boot loader put it | Multiboot information, memory map, command line and boot loader name, read in place. QEMU puts the first two below 1 MiB and the strings in the frame after `kernel_end` |

`linker.ld` aligns every section to 4 KiB and discards `.comment`, `.note` and `.eh_frame`.
`size -A build/kernel.elf` shows how big they are. Most of the image is `.bss`, where the frame
bitmaps take 256 KiB and the console's lines 160 KiB. The image ends below 2 MiB.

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
  [panic that says so](boot.md#double-faults-and-the-task-state-segments) instead of overwriting
  what is below it. The page takes 4 KiB of RAM that nothing uses. A function with more than a
  page of local variables could step over it, so the kernel is built with
  `-Wframe-larger-than=2048`, `-Wvla` and `-Walloca`. The deepest path measured, `cp -r` to a
  FAT32 disk, takes 4,776 bytes. All other RAM, the kernel's code included, is writable.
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
  | Modules, their list and their command lines | A module is the archive with the [initial files](filesystem.md#initial-files) |

- **`pmm_alloc_frame()`** marks the lowest free frame used and returns its address. It scans
  `used` 32 frames at a time, starting at a word below which no frame is free. It returns 0
  when memory runs out (frame 0 is always reserved) and does not clear the frame.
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
  `pmm_ram_end_frame()` is one past the highest frame of RAM; paging maps RAM up to it.
  The shell's `free` and the System window show these counts (see [Shell](shell.md#shell)).
- **Self-test.** `pmm_self_test()` needs every frame free, so `kernel_main` runs it right
  after `pmm_init`. It checks that every range in the table above is reserved, modules
  included, allocates every free frame (each must be aligned, not reserved and above the
  one before), checks that memory has run out, frees them all, and checks that the bitmaps
  and counts are back where they started. Then it checks that an unaligned address inside
  an allocated frame, a double free, frame 0, a kernel frame and a frame of the BIOS ROM are
  refused. It reads and writes only the bitmaps, never the frames, and takes about 0.1 s
  under QEMU without KVM. A failed self-test can leave the bitmaps in any state, so the
  kernel panics.

Any thread may allocate and free: a [mutex](threads.md#locks) protects the bitmaps. Interrupt
handlers must not. Paging identity-maps the kernel, so `kernel_start` and `kernel_end` are
physical addresses too; when the kernel moves to `0xC0000000` in v0.5.0, the allocator has to
subtract that offset from them.

## Paging

`kernel/vmm.c` builds one page directory, the kernel's, and turns paging on right after the
page frame allocator's self-test. It uses 32-bit paging without PAE, with 4 MiB pages (PSE)
where it can. Virtual addresses are `uintptr_t`, physical addresses `uint32_t`.

| Virtual addresses | Mapped to | How |
| --- | --- | --- |
| `0x00000000`-`0x00000FFF` | Not mapped: a null pointer faults | |
| `0x00001000`-`0x003FFFFF` | The same physical addresses: low memory and the start of the kernel. The page below the boot stack is not mapped | 4 KiB pages in `low_table`, a page table in `.bss` |
| `0x00400000` to the end of RAM, rounded up to 4 MiB | The same physical addresses: the rest of the kernel and all RAM | 4 MiB pages, one page directory entry each and no page tables |
| From there to `0xFB7FFFFF`: the free window | The kernel heap's pages from the bottom up, each backed by any free frame; the rest is not mapped | 4 KiB pages through `vmm_map`, with page tables from `pmm_alloc_frame` |
| `0xFB800000`-`0xFF7FFFFF` | Device memory from the bottom up, rounded out to 4 MiB: the framebuffer | 4 MiB pages, uncached, mapped by `gfx_set_mode` through `vmm_map_device` |
| `0xFF800000`-`0xFFBFFFFF` | The [threads' stacks](threads.md#threads), each 16 KiB with at least 16 KiB below it that are not mapped, backed by any free frames | 4 KiB pages through `vmm_map` |
| `0xFFC00000`-`0xFFFFFFFF` | Not mapped | |

With `-m 3G`, RAM is mapped up to `0xC0000000` and the heap from there. Everything is mapped
read/write, for ring 0 only. RAM and the heap are cached as usual; device memory is not. With
`-m 4M`, `low_table` maps all of RAM and the heap starts at `0x00400000`. Less than 3 MiB of
frames is free then, too little for the desktop's 3 MiB back buffer, so the kernel stays in
text mode with the shell; `-m 5M` is enough for the desktop.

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
- **Stack guard.** The page below the boot stack, `boot_stack_guard` in `boot.asm`, is left out
  of `low_table` too; see [Memory layout](#memory-layout).
- **`vmm_init()`** checks CPUID for 4 MiB pages and panics without them, fills `low_table`
  and the page directory, sets `CR4.PSE`, loads `CR3`, puts it in the
  [double fault's TSS](boot.md#double-faults-and-the-task-state-segments) and sets `CR0.PG` and
  `CR0.WP`.
  `CR0.WP` makes read-only pages read-only for ring 0 too; no page is read-only yet. The
  code keeps running after `CR0.PG` because it is identity-mapped.
- **Mapping pages.** `vmm_map(virt, phys, flags)` maps one 4 KiB page, read-only unless
  `flags` has `VMM_WRITE`. When the page's 4 MiB has no page table yet, it takes one from
  `pmm_alloc_frame`; page tables are never given back. It refuses unaligned addresses, the
  first page, a page that is mapped already and an address inside a 4 MiB page, such as the
  RAM map. `vmm_unmap(virt)` removes a 4 KiB page; freeing the frame behind it is the
  caller's job. Both flush their page from the TLB with `invlpg`; `vmm_flush_tlb()` flushes
  it all. `vmm_translate(virt, &phys)` looks an address up.
- **Free window.** `vmm_free_window(&start, &end)` returns the kernel heap's part of the address
  space: from the first 4 MiB boundary above the RAM map up to the devices. The last 4 MiB of the
  address space stay free for the self-test and for temporary mappings later. Other code that maps
  4 KiB pages must put them there and not in the window, or the heap would stop growing at them
  without a message. With `-m 3G` the window is `0xC0000000`-`0xFB7FFFFF`, 952 MiB; with
  `-m 3400M` it starts at `0xD4800000`.
- **Devices.** `vmm_map_device(phys, size)` maps device memory in 4 MiB pages and returns the
  virtual address to use. The devices have 64 MiB of their own, where the heap never gets. At
  their physical addresses they could be in its way: PCI devices often sit right above RAM,
  where the heap starts, as VirtualBox's framebuffer does with 3.5 GiB. The area fills from the
  bottom. Memory that is mapped already keeps its address, and the last mapping can grow in
  place, as the framebuffer does when the resolution goes up; nothing is ever unmapped. When
  the area is full the function returns 0, and the desktop stays in text mode or in the
  resolution it has. The same goes for an address below the end of RAM, such as the 0 of a
  device that the firmware gave none: what is written there would overwrite the kernel. The
  pages are uncached: `PCD` is set and `PWT` clear, which with the default PAT means UC-. Reads
  and writes go straight to the device, but an MTRR can still make the range write-combining,
  as firmware may do for a framebuffer on real hardware. `vm` marks these ranges `uncached`.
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
  Paging: on (CR0.PG = 1, CR4.PSE = 1), page directory at 0x001cc000
    00000000-00000fff  not mapped
    00001000-00146fff -> 00001000  4 KiB pages, read/write
    00147000-00147fff  not mapped
    00148000-003fffff -> 00148000  4 KiB pages, read/write
    00400000-bfffffff -> 00400000  4 MiB pages, read/write
    c0000000-c0000fff -> 001cf000  4 KiB pages, read/write
    c0001000-c0300fff -> 001da000  4 KiB pages, read/write
    c0301000-fb7fffff  not mapped
    fb800000-fbbfffff -> fd000000  4 MiB pages, read/write, uncached
    fbc00000-ff803fff  not mapped
    ff804000-ff804fff -> 001d2000  4 KiB pages, read/write
    ff805000-ff807fff -> 001d4000  4 KiB pages, read/write
    ff808000-ff80bfff  not mapped
    ff80c000-ff80cfff -> 001d1000  4 KiB pages, read/write
    ff80d000-ff80ffff -> 001d7000  4 KiB pages, read/write
    ff810000-ffffffff  not mapped
  ```

  The page at `0x00147000` is the boot stack's guard page. The runs at `0xC0000000` are the heap,
  most of it the desktop's back buffer. The two at `0xFF804000` are the idle thread's stack, and
  the two at `0xFF80C000` the shell's. The frames `0x001D0000` and `0x001D3000` are the page
  tables that `vmm_map` took when it mapped the first page of the heap and of the stacks.

- **Page faults.** Exception 14 panics with the address from `CR2`, the error code's bits in
  words, and the registers, `EIP` included:

  ```text
  *** KERNEL PANIC: Page fault (exception 14) ***
  Address 0x00000000: page not present, read, kernel mode
  err=00000000  eip=00106158  cs=0008  eflags=00000246
  eax=00000000  ebx=00453026  ecx=00107720  edx=0045302a
  esi=00453020  edi=0000000b  ebp=0010deb8  esp=0010deb0  cr2=00000000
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
- **Growing.** When no free block fits, the heap asks `vmm_free_window` for the end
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
  free RAM must return `NULL` and give back every frame it mapped, apart from the page tables it
  took (at most one per 4 MiB); a second try, with the page tables in place, must give back
  every frame. A `krealloc` that large must return `NULL` and leave its block as it was. Then
  64 KiB blocks fill the heap until `kmalloc` returns `NULL`, and freeing them must leave the
  thread's share as it was, the heap's size too (trimmed before and after, as in the stress
  test), and the free frames down by at most the page tables. It is meant for a small `-m`,
  where frames run out before the window: the smoke test runs it with `-m 16M`.

- **Failing on purpose.** After `heap_fail_after(n)` the heap hands out `n` more blocks and then
  none, until `heap_fail_after(-1)`. Only the thread that called it is affected. The [file
  system tests](filesystem.md#tests) use it to run out of memory at every step of a call.

Any thread may use the heap: every function holds a [mutex](threads.md#locks) from start to end.
Interrupt handlers must not. The heap's page tables, like all of `vmm_map`'s, are never given back.
