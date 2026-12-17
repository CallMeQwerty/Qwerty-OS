; Multiboot (v1) entry point. GRUB or `qemu -kernel` loads us at 1 MiB in
; 32-bit protected mode with paging off, EAX = magic, EBX = multiboot info.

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

section .bss
align 16
stack_bottom:
    resb 16384
stack_top:

section .text
global _start
extern kernel_main

_start:
    mov esp, stack_top
    and esp, 0xFFFFFFF0             ; 16-byte align at the call below
    sub esp, 8
    push ebx                        ; arg 2: multiboot info pointer
    push eax                        ; arg 1: multiboot magic
    call kernel_main

    cli                             ; kernel_main should never return
.hang:
    hlt
    jmp .hang

section .note.GNU-stack noalloc noexec nowrite progbits
