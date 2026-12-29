# Boot and interrupts

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

## Boot flow

```mermaid
flowchart TD
    loader["Boot loader: GRUB or qemu -kernel"] -->|"finds the Multiboot header, loads the ELF at 1 MiB"| start["_start in arch/x86/boot.asm"]
    start -->|"maps the kernel at 0xC0000000, paging on, sets up the stack, passes magic and info address"| main["kernel_main in kernel/kernel.c"]
    main --> console["console_init: COM1, clear the VGA text screen"]
    console --> magic{"Multiboot magic correct?"}
    magic -->|no| stop["Print an error and halt"]
    magic -->|yes| cpu["gdt_init, pic_init, idt_init, user_init"]
    cpu --> pmm["pmm_init: frame bitmaps from the memory map"]
    pmm --> selftest{"pmm_self_test passed?"}
    selftest -->|no| pmmstop["Panic: print why and halt"]
    selftest -->|yes| vmm["vmm_init: the kernel's page tables"]
    vmm --> vmmtest{"vmm_self_test passed?"}
    vmmtest -->|no| vmmstop["Panic: print why and halt"]
    vmmtest -->|yes| heap["heap_init: the heap's place"]
    heap --> heaptest{"heap_self_test passed?"}
    heaptest -->|no| heapstop["Panic: print why and halt"]
    heaptest -->|yes| threads["thread_init: the idle thread"]
    threads --> fstest{"fs_self_test passed?"}
    fstest -->|no| fsstop["Panic: print why and halt"]
    fstest -->|yes| root["ramfs_create, vfs_mount: an empty RAM file system at /"]
    root --> drivers["timer_init, keyboard_init, mouse_init"]
    drivers --> sti["sti"]
    sti --> ata["ata_init: find the IDE disks"]
    ata --> messages["Print the boot messages"]
    messages --> shell["shell_start: the shell's thread"]
    shell --> initrd["initrd_unpack: the initial files into /"]
    initrd --> storage["storage_init: the first FAT32 disk at /disk"]
    storage --> settings["settings_file_load: the saved settings"]
    settings --> gui["gui_run"]
    gui --> bga{"Bochs display adapter?"}
    bga -->|yes| desktop["Desktop and event loop, never returns"]
    bga -->|no| text["Text mode: shell_greet, then read keys for the shell forever"]
```

1. **Multiboot header.** `arch/x86/boot.asm` puts a Multiboot v1 header in the `.multiboot`
   section: magic `0x1BADB002`, flags `ALIGN | MEMINFO` (page-aligned modules, and memory
   information in the boot info), and the checksum. `linker.ld` (in the repository root)
   places that section first in `.boot`, so it lands within the first 8 KiB of the file
   where the boot loader looks for it.
2. **Boot loader.** GRUB or QEMU's `-kernel` loader reads the ELF program headers, loads the
   kernel at 1 MiB and jumps to `_start` in 32-bit protected mode with paging off, `EAX` set
   to `0x2BADB002` and `EBX` pointing to the Multiboot information structure. If it was told
   to, it also loads the archive with the initial files, as a module on a page boundary.
3. **`_start`.** The kernel is linked to run at `0xC0000000` above the place where it is
   loaded, so first of all paging has to be on. `_start` is linked at its physical address,
   in the section `.boot`, and uses physical addresses only. It fills in the kernel's page
   directory: the first 4 MiB of RAM in 4 KiB pages, and the rest of the [direct
   map](memory.md#paging), 256 MiB, in 4 MiB pages, whether there is RAM or not, because the
   boot loader's data can be anywhere in it. The first 4 MiB are mapped at address 0 as
   well, for the instructions between turning paging on and the jump to `high_start`, which
   is at `0xC0101000`. There that second mapping goes away. `high_start` points `ESP` at the
   top of a 16 KiB stack in `.bss`, which starts and ends on a page boundary and has a
   [guard page](memory.md#paging) below it, and calls `kernel_main(magic, info)`. If
   `kernel_main` ever returns, it halts with interrupts off.
4. **`kernel_main`** (`kernel/kernel.c`) brings the system up in this order:

   | Call | What it does |
   | --- | --- |
   | `console_init()` | Sets up COM1 and clears the VGA text screen, so every later message is visible on both |
   | magic check | Without the Multiboot magic, prints an error in white on red and halts. With it, `bootinfo_init(info)` checks that the kernel can reach [what the boot loader left](memory.md#paging), and keeps the boot loader's name for the System window |
   | `gdt_init()` | Loads the flat GDT with the task state segments and reloads every segment register and the task register |
   | `pic_init()` | Moves IRQ 0-15 to vectors 32-47 and masks them all |
   | `idt_init()` | Points vectors 0-47 and `0x80` at the assembly stubs, except the double fault's, and loads the IDT. A fault before that resets the PC without a message, again and again. Paging is on from the start, so a stray pointer is enough: be careful with changes to what runs above |
   | `user_init()` | Prepares the CPU for [programs](processes.md#ring-3): an FPU instruction is an exception, and SMEP and SMAP are on if it has them |
   | `pmm_init(mbi)` | Builds the page frame bitmaps from the memory map and reserves low memory, the kernel and the Multiboot data; see [Physical memory](memory.md#physical-memory) |
   | `pmm_self_test()` | Allocates and frees every free frame. It needs every frame free, so it runs before anything else can allocate. If it fails, `panic` prints why and halts |
   | `vmm_init()` | Takes the first page, the boot stack's guard page and what is above the end of RAM out of the direct map, and makes all of the kernel's page tables; see [Paging](memory.md#paging) |
   | `vmm_self_test()` | Maps, checks and unmaps a test page. If it fails, `panic` prints why and halts |
   | `heap_init()` | Places the kernel heap at the start of its part of the address space; see [Kernel heap](memory.md#kernel-heap). Nothing is mapped until something allocates |
   | `heap_self_test()` | Allocates, resizes and frees a few blocks and checks that damage is detected. If it fails, `panic` prints why and halts |
   | `thread_init()` | Makes the idle thread. The code that runs is the thread `main` from now on; see [Threads and locks](threads.md) |
   | `fs_self_test()` | Mounts, uses and unmounts file systems of its own; see [File systems](filesystem.md#tests). If it fails, `panic` prints why and halts |
   | `vfs_mount("/", ...)` | Mounts an empty RAM file system as the root. Without memory for it, the kernel panics |
   | `timer_init()` | PIT at 100 Hz, unmasks IRQ 0 |
   | `keyboard_init()` | Drains the PS/2 output buffer, unmasks IRQ 1 |
   | `mouse_init()` | Enables the PS/2 aux port and the mouse, unmasks IRQ 12. It polls the controller, so it must run before `sti` |
   | `sti` | Interrupts on |
   | `ata_init()` | Finds the IDE disks; see [Disks](drivers.md#disks). Its time limits need the timer, so it runs after `sti`. It prints nothing, and no disk is not an error |
   | `kprintf` | Prints the version, `GDT, IDT, PIC, paging, timer, keyboard and mouse ready.`, the usable memory below 4 GiB (and on a line of its own any above it, which the kernel cannot use), `Page frames: <free> of <total> free, self-test passed.` and `Kernel heap at <address>, self-test passed.` |
   | `shell_start()` | Creates the shell's [thread](shell.md#shell), which waits for its first key. It comes before the initial files, which could take the memory for its stack. If there is none all the same, `shell_greet` says so in the place of the first prompt |
   | `initrd_unpack(mbi, ...)` | Unpacks the archive that the boot loader loaded as a module, if there is one, into `/` and frees its memory; see [Initial files](filesystem.md#initial-files). It prints only what goes wrong, and never stops the boot |
   | `storage_init()` | Mounts the first FAT32 disk at `/disk`, and before that formats a disk that a script has just made; see [FAT32 disks](fat32.md). It runs after `initrd_unpack`, so that no initial file lands on a disk. It prints nothing; `disks` does |
   | `settings_file_load()` | Reads `/disk/settings.txt` and applies it, so that the desktop starts with the [saved settings](apps.md#saved-settings). It prints nothing |
   | `gui_run(mbi)` | Starts the desktop; returns only if the desktop cannot run |
   | fallback | Prints that it stays in text mode, and why: no display adapter, or an adapter whose framebuffer, back buffer or mode switch failed. Then `shell_greet` prints the first prompt, and `run_text_mode` reads the keys for the shell forever |

5. **`gui_run`** (`gui/gui.c`) checks for the Bochs display adapter. If there is one, it moves
   the console into a RAM buffer (keeping the boot messages), copies the 8x16 font out of VGA
   memory while the card is still in text mode, and calls `display_start`, which maps the
   framebuffer (`vmm_map_device`), allocates the back buffer from the heap and switches to
   1024x768x32, or to the saved [resolution](graphics.md#resolution). If that
   fails, it moves the console back to the VGA text screen and returns. Otherwise it applies
   the theme (cursor colors), registers the apps and opens the Terminal and Welcome
   windows, installs the repaint hooks for theme switches and for panics, prints the
   `Graphics:` line and the shell's first prompt, paints the whole screen and enters the event loop.

## CPU setup

### GDT

`arch/x86/gdt.c` builds seven descriptors and `gdt_flush` in `arch/x86/cpu.asm` loads them:

| Selector | Descriptor | Base | Limit | Access |
| --- | --- | --- | --- | --- |
| `0x00` | Null | | | |
| `0x08` | Kernel code | 0 | 4 GiB (`0xFFFFF` pages of 4 KiB) | `0x9A`: present, ring 0, executable, readable |
| `0x10` | Kernel data | 0 | 4 GiB | `0x92`: present, ring 0, writable |
| `0x18` | Code of programs | 0 | 4 GiB | `0xFA`: as the kernel's, but ring 3. Programs have `0x1B` in `CS`: the lowest two bits are the ring |
| `0x20` | Data of programs | 0 | 4 GiB | `0xF2`: as the kernel's, but ring 3. Programs have `0x23` |
| `0x28` | Task state segment | `cpu_tss` | 104 bytes | `0x89`: present, ring 0, a 32-bit TSS that no task uses |
| `0x30` | Task state segment of the double fault | `double_fault_tss` | 104 bytes | `0x89` |

`gdt_flush` runs `lgdt`, loads `0x10` into `DS`, `ES`, `FS`, `GS` and `SS`, and reloads
`CS` with a far jump to `0x08`. Then `gdt_init` loads the task register with `0x28`. The
segments of programs also reach over the kernel's addresses: the page tables keep programs out.

### Double faults and the task state segments

When the stack has grown into its guard page, the CPU raises a page fault, but cannot push the
frame for it on that same stack. It raises a double fault (exception 8) instead, and if it
cannot push that either, it resets the PC without a word. So vector 8 must not use the stack
that failed. In 32-bit mode only a task gate does that: the CPU stores its registers in the TSS
that the task register names, `cpu_tss`, and loads all of them from another one,
`double_fault_tss` (`arch/x86/tss.c`). That one has the [panic stack](#the-panic-stack), the
kernel's page directory and the entry point `double_fault`, which makes a `struct regs` of what is
in `cpu_tss` and calls `exception_panic`. With `CR2` in the guard page, the panic says `Stack
overflow`:

```text
*** KERNEL PANIC: Stack overflow ***
The thread "deep" ran into the guard page below its stack.
err=00000000  eip=001320e6  cs=0008  eflags=00000282
eax=000000cc  ebx=00000000  ecx=00000000  edx=ff80ffe8
esi=00000000  edi=00000000  ebp=ff80c018  esp=ff80bfd0  cr2=ff80bfcc
System halted. Thread: deep
```

`crash stack` shows it, in a thread of its own. A stack pointer that leads to any other address that
is not mapped ends in `Double fault (exception 8)`, as `crash lost` shows. There is no way back from
a double fault, and no other task switch in hardware. The other use of `cpu_tss` is its `esp0`, the
stack that the CPU loads when an interrupt comes in [ring 3](processes.md#ring-3).

### The panic stack

Every panic runs on `panic_stack` in `arch/x86/tss.c`, 8 KiB that nothing else uses.
`run_on_panic_stack` moves there before anything is printed; the double fault's task starts there.
Printing and painting the desktop takes about 1.3 KiB, and the code that failed may have less left
on its own stack (`crash full` leaves 900 bytes). The panic would then run into the guard page and
end in a second one, which could not go to the screen. The way to the panic stack takes less than
250 bytes. If not even those are left, a stack overflow is the first panic, and it is painted like
any other.

### IDT

`arch/x86/idt.c` keeps a 256-entry IDT and fills vectors 0-47 from `isr_stub_table`, a table
of 48 stub addresses generated in `cpu.asm`:

- Vectors 0-31: CPU exceptions.
- Vectors 32-47: hardware IRQ 0-15.
- Vector 128 (`0x80`): [system calls](processes.md#system-calls).
- The others: left empty (not present).

Most gates use selector `0x08` and flags `0x8E`: present, ring 0, 32-bit interrupt gate. An
interrupt gate clears `IF` on entry, so handlers run with interrupts off and never nest. Vector
8, the double fault, is a task gate (`0x85`) with selector `0x30`, so its stub is not used. Vector
128 has the flags `0xEE`, which let ring 3 use it. A program that tries another one with `int`
gets a general protection fault.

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
        Note over Handler: Other threads may run here
        Handler-->>Common: Return
    end
    Common->>CPU: Pop registers, drop vector and error code, iret
```

Step by step:

1. **Stub** (`arch/x86/cpu.asm`). In ring 3 the CPU first loads the stack that `esp0` in the TSS
   names, and pushes the program's `SS` and `ESP`. It pushes `EFLAGS`, `CS` and `EIP`, and for
   exceptions 8, 10-14, 17, 21, 29 and 30 an error code. Each stub pushes a dummy error code
   of 0 when the CPU did not, so every frame has the same shape, then pushes its vector
   number and jumps to `isr_common`.
2. **`isr_common`** saves the general registers with `pusha`, pushes `DS`, `ES`, `FS` and
   `GS`, loads the kernel data selector `0x10` into them, clears the direction flag for C
   code and with SMAP the flag `AC`, and calls `isr_handler` with a pointer to the frame it just
   built.
3. **`struct regs`** (`arch/x86/cpu.h`) describes that frame, lowest address first: `gs`,
   `fs`, `es`, `ds`, the eight `pusha` registers, `int_no`, `err_code`, then `eip`, `cs` and
   `eflags` from the CPU. Behind it are `esp` and `ss` if it came from ring 3, `struct user_regs` in
   `arch/x86/user.h`.
4. **`isr_handler`** (`arch/x86/idt.c`) dispatches on `int_no`:
   - `0x80`, a system call: `system_call` does it, with interrupts on
     ([Processes](processes.md#system-calls)). In the kernel it is a panic.
   - Below 32, a CPU exception. In ring 3 it [ends the program](processes.md#mistakes). In ring 0
     `exception_panic` calls `panic_regs` with the exception name and number; for a page fault also
     with the address and the cause (see [Paging](memory.md#paging)). Only one exception is
     recovered from: a page fault in a [copy from or to a program](memory.md#address-spaces), which
     returns an error then. A double fault comes here from its own task, not through a stub.

     `panic(fmt, ...)` and `panic_regs(regs, fmt, ...)` in `kernel/panic.c` stop the kernel
     for any reason; the self-tests at boot use `panic` too. They turn interrupts off and
     print, in white on red, `*** KERNEL PANIC: <first line of the message> ***` and the
     rest of the message. `panic_regs` adds the error code, `EIP`, `CS`, `EFLAGS`, the
     general registers, `ESP` as it was before the exception, and `CR2`. Then they print
     `System halted.` with the name of the thread that ran, call `console_flush()` so the
     desktop shows it, and halt. All of this happens on the [panic stack](#the-panic-stack).
     It works from any thread, and [locks](threads.md#locks) do not stop it.

     A fault while the panic prints or paints, for example in the console's cells or in a
     bad `%s` argument, panics again. That nested panic prints the same text to the serial
     port only and leaves the console and the screen alone, so it does not fault in the
     same place again. A fault in the nested panic halts at once without printing.
     Without these limits each level would fault again, and the panic would never end.
   - 32-47, an IRQ: `pic_spurious` filters spurious IRQ 7 and 15 by reading the PIC's
     in-service register. A spurious IRQ 7 gets no EOI; a spurious IRQ 15 gets an EOI on the
     master only, which did see the cascade. Otherwise the registered handler runs, if any,
     and `pic_eoi` acknowledges the IRQ: slave then master for IRQ 8-15, master only for
     0-7. If the handler woke a thread, or the timer ended a turn,
     `thread_leave_interrupt` then [switches to another thread](threads.md#scheduler), and
     this one goes on from here when its turn comes.
5. **Return.** `isr_common` pops the segment registers and `popa`, drops the vector and the
   error code, and `iret` restores `EIP`, `CS` and `EFLAGS`, including the interrupt flag.
