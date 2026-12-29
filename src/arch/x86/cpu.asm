; GDT/IDT loading and the interrupt entry stubs.

section .text

; void gdt_flush(struct gdt_ptr *p)
global gdt_flush
gdt_flush:
    mov eax, [esp + 4]
    lgdt [eax]
    mov ax, 0x10                    ; kernel data selector
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    jmp 0x08:.reload_cs             ; far jump loads the kernel code selector
.reload_cs:
    ret

; void idt_load(struct idt_ptr *p)
global idt_load
idt_load:
    mov eax, [esp + 4]
    lidt [eax]
    ret

; Every stub leaves the stack as: [int_no][err_code][eip][cs][eflags].
; Exceptions that do not push an error code get a dummy 0.
%macro ISR_NOERR 1
isr_stub_%1:
    push dword 0
    push dword %1
    jmp isr_common
%endmacro

%macro ISR_ERR 1
isr_stub_%1:
    push dword %1
    jmp isr_common
%endmacro

; CPU exceptions 0-31 (8, 10-14, 17, 21, 29, 30 push an error code)
ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

; Hardware IRQs 0-15, remapped to vectors 32-47
ISR_NOERR 32
ISR_NOERR 33
ISR_NOERR 34
ISR_NOERR 35
ISR_NOERR 36
ISR_NOERR 37
ISR_NOERR 38
ISR_NOERR 39
ISR_NOERR 40
ISR_NOERR 41
ISR_NOERR 42
ISR_NOERR 43
ISR_NOERR 44
ISR_NOERR 45
ISR_NOERR 46
ISR_NOERR 47

; System calls
global isr_stub_128
ISR_NOERR 128

extern isr_handler
extern user_smap

isr_common:
    pusha                           ; edi..eax
    push ds
    push es
    push fs
    push gs
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    ; A program can set flags that must not count in the kernel. The CPU has cleared TF and NT.
    cld                             ; C code expects DF = 0
    cmp byte [user_smap], 0
    je .call
    clac                            ; with AC = 1 the kernel could touch a program's memory
.call:
    push esp                        ; arg: struct regs *
    call isr_handler
    add esp, 4
isr_return:
    pop gs
    pop fs
    pop es
    pop ds
    popa
    add esp, 8                      ; drop int_no and err_code
    iret

; void regs_load(const struct regs *r)
global regs_load
regs_load:
    mov esp, [esp + 4]
    jmp isr_return

section .rodata
align 4
global isr_stub_table
isr_stub_table:
%assign i 0
%rep 48
    dd isr_stub_%+i
%assign i i + 1
%endrep

section .note.GNU-stack noalloc noexec nowrite progbits
