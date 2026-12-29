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

section .text
global _start
extern kernel_main

_start:
    mov esp, boot_stack_end           ; on a page boundary: 16-byte aligned at the call below
    sub esp, 8
    push ebx                        ; arg 2: physical address of the multiboot info
    push eax                        ; arg 1: multiboot magic
    call kernel_main

    cli                             ; kernel_main should never return
.hang:
    hlt
    jmp .hang

section .note.GNU-stack noalloc noexec nowrite progbits
