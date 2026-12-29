; Multiboot (v1) entry point. GRUB or `qemu -kernel` loads us at 1 MiB in
; 32-bit protected mode with paging off, EAX = magic, EBX = multiboot info.
;
; The kernel is linked to run at 0xC0000000 above the place where it is loaded. Until paging is
; on, only physical addresses work, so the code in .boot, which is linked where it is loaded, turns
; it on and jumps up.

KERNEL_OFFSET   equ 0xC0000000      ; the same as in kernel/phys.h and linker.ld
DIRECT_MAP_SIZE equ 0x10000000      ; the same as in kernel/phys.h
%define PHYS(symbol) (symbol - KERNEL_OFFSET)

PRESENT_WRITE equ 3                 ; bits of a page directory or page table entry
LARGE         equ 1 << 7
LARGE_SIZE    equ 0x400000

MB_ALIGN    equ 1 << 0              ; align modules on page boundaries
MB_MEMINFO  equ 1 << 1              ; ask for mem_lower/mem_upper + memory map
MB_FLAGS    equ MB_ALIGN | MB_MEMINFO
MB_MAGIC    equ 0x1BADB002
MB_CHECKSUM equ -(MB_MAGIC + MB_FLAGS)

section .multiboot
align 4
    dd MB_MAGIC
    dd MB_FLAGS
    dd MB_CHECKSUM

; The page below the boot stack is its guard: vmm_init leaves it unmapped, so that a stack
; that grows too far faults instead of overwriting what is below it.
section .bss align=4096
global boot_stack_guard
global boot_stack
global boot_stack_end
boot_stack_guard:
    resb 4096
boot_stack:
    resb 16384
boot_stack_end:

section .boot progbits alloc exec nowrite align=16
global _start
extern page_directory
extern low_table

_start:
    mov esi, eax                    ; cpuid changes eax and ebx
    mov edi, ebx

    ; The first 4 MiB of RAM, with the kernel in them, in 4 KiB pages.
    mov eax, PRESENT_WRITE
    xor ecx, ecx
.page:
    mov [PHYS(low_table) + ecx * 4], eax
    add eax, 4096
    inc ecx
    cmp ecx, 1024
    jne .page

    ; They are at 0xC0000000, and for the next few instructions also where they were.
    mov eax, PHYS(low_table) + PRESENT_WRITE
    mov [PHYS(page_directory)], eax
    mov [PHYS(page_directory) + (KERNEL_OFFSET >> 22) * 4], eax

    ; The rest of the direct map in 4 MiB pages, whether there is RAM or not: the boot loader's
    ; data can be anywhere in it. vmm_init reports a CPU that has no such pages.
    mov eax, 1
    cpuid
    test edx, 1 << 3                ; PSE
    jz .paging
    mov eax, cr4
    or eax, 1 << 4                  ; CR4.PSE
    mov cr4, eax
    mov eax, LARGE_SIZE + LARGE + PRESENT_WRITE
    mov ecx, 1
.large:
    mov [PHYS(page_directory) + (KERNEL_OFFSET >> 22) * 4 + ecx * 4], eax
    add eax, LARGE_SIZE
    inc ecx
    cmp ecx, DIRECT_MAP_SIZE / LARGE_SIZE
    jne .large

.paging:
    mov eax, PHYS(page_directory)
    mov cr3, eax
    mov eax, cr0
    or eax, (1 << 31) | (1 << 16)   ; CR0.PG, and CR0.WP: ring 0 honors read-only pages too
    mov cr0, eax
    mov eax, high_start
    jmp eax

section .text
extern kernel_main

high_start:
    mov dword [page_directory], 0   ; nothing is mapped below 0xC0000000 any more
    mov eax, cr3
    mov cr3, eax

    mov esp, boot_stack_end           ; on a page boundary: 16-byte aligned at the call below
    sub esp, 8
    push edi                        ; arg 2: physical address of the multiboot info
    push esi                        ; arg 1: multiboot magic
    call kernel_main

    cli                             ; kernel_main should never return
.hang:
    hlt
    jmp .hang

section .note.GNU-stack noalloc noexec nowrite progbits
