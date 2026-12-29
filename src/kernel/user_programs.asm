; The programs of the usertest command (kernel/user_test.c). They run in ring 3, and each one tries
; something that a program may do, or that it must not. The kernel copies all of them to CODE in
; each address space, read-only, and starts one of them. There are also a page of data at DATA, with
; an argument in its first word, and a stack.
;
; A program that finds everything right ends with SYS_EXIT and 0, and otherwise with the number of
; the check that failed. If the table names an exception, that has to end the program, at .wrong.

; The same as in kernel/user_test.c
CODE   equ 0x00400000
DATA   equ 0x00500000
STACK  equ 0xBFFFF000               ; the end of its two pages

KERNEL equ 0xC0100000               ; the kernel's code

; From qwerty/abi.h
SYS_EXIT    equ 1
SYS_WRITE   equ 2
SYS_SLEEP   equ 3
SYS_TIME    equ 4
SYS_WAIT    equ 6
FOREVER     equ 0xFFFFFFFF
BAD_HANDLE  equ -13
BAD_CALL    equ -100
BAD_POINTER equ -101
ENDED_EXIT  equ 0
NOT_YET     equ 3

; Exceptions
DIVIDE     equ 0
DEBUG      equ 1
INVALID    equ 6
NO_FPU     equ 7
BAD_TSS    equ 10
PROTECTION equ 13
PAGE       equ 14

; EFLAGS
TRAP       equ 1 << 8
INTERRUPTS equ 1 << 9
DIRECTION  equ 1 << 10
IOPL       equ 3 << 12
NESTED     equ 1 << 14
ALIGNMENT  equ 1 << 18

USER_DATA equ 0x23                  ; the selector

%define AT(label) (CODE + (label - user_programs))

; PROGRAM name, "what it does"[, exception, address]
; The address is the one of a page fault.
%macro PROGRAM 2-4 -1, 0
    section .rodata.user_text
%%text:
    db %2, 0
    section .rodata.user_table
    dd %%text, AT(%1), %3, %4
%if %3 >= 0
    dd AT(%1.wrong)
%else
    dd 0
%endif
    section .rodata.user_code
%1:
%endmacro

%macro CALL_KERNEL 1
    mov eax, %1
    int 0x80
%endmacro

; FAIL_IF condition, number: ends with that number if the condition holds.
%macro FAIL_IF 2
    j%-1 %%right
    mov ebx, %2
    jmp end
%%right:
%endmacro

; Sets flags. The last instruction is the popf.
%macro SET_FLAGS 1
    pushf
    or dword [esp], %1
    popf
%endmacro

section .rodata.user_text
section .rodata.user_special
align 4
section .rodata.user_table
align 4
global user_program_table
global user_program_table_end
user_program_table:

section .rodata.user_code
align 16
global user_programs
global user_programs_end
user_programs:

right:
    xor ebx, ebx
end:                                ; ebx: the status
    cld
    CALL_KERNEL SYS_EXIT
    ud2                             ; it came back

; ---------- what works ----------

hello:
    db "usertest: this line comes from ring 3", 10
.end:

PROGRAM p_write, "write a line"
    mov ebx, 1
    mov ecx, AT(hello)
    mov edx, hello.end - hello
    CALL_KERNEL SYS_WRITE
    cmp eax, hello.end - hello
    FAIL_IF ne, 1
    mov ebx, 2                      ; the same console
    xor edx, edx
    CALL_KERNEL SYS_WRITE
    test eax, eax
    FAIL_IF ne, 2
    jmp right

; Bytes that would move the cursor of a terminal, or do worse, come out as question marks.
odd_bytes:
    db "usertest: ", 27, "[2J", 0, 7, 127, 0x9B, 255, 10
.end:

PROGRAM p_odd_bytes, "write bytes that are no text"
    mov ebx, 1
    mov ecx, AT(odd_bytes)
    mov edx, odd_bytes.end - odd_bytes
    CALL_KERNEL SYS_WRITE
    cmp eax, odd_bytes.end - odd_bytes
    FAIL_IF ne, 1
    jmp right

PROGRAM p_registers, "find its registers as they were after a call"
    mov ebx, DATA + 8
    mov ecx, 0x11111111
    mov edx, 0x22222222
    mov esi, 0x33333333
    mov edi, 0x44444444
    mov ebp, 0x55555555
    mov [DATA + 16], esp
    CALL_KERNEL SYS_TIME
    pushf
    test eax, eax
    FAIL_IF ne, 1
    cmp ebx, DATA + 8
    FAIL_IF ne, 2
    cmp ecx, 0x11111111
    FAIL_IF ne, 3
    cmp edx, 0x22222222
    FAIL_IF ne, 4
    cmp esi, 0x33333333
    FAIL_IF ne, 5
    cmp edi, 0x44444444
    FAIL_IF ne, 6
    cmp ebp, 0x55555555
    FAIL_IF ne, 7
    pop eax
    cmp esp, [DATA + 16]
    FAIL_IF ne, 8
    and eax, IOPL | INTERRUPTS | DIRECTION
    cmp eax, INTERRUPTS
    FAIL_IF ne, 9
    mov ax, ds
    cmp ax, USER_DATA
    FAIL_IF ne, 10
    mov ax, es
    cmp ax, USER_DATA
    FAIL_IF ne, 11
    mov ax, fs
    cmp ax, USER_DATA
    FAIL_IF ne, 12
    mov ax, gs
    cmp ax, USER_DATA
    FAIL_IF ne, 13
    jmp right

PROGRAM p_sleep, "sleep, and see the time pass"
    mov ebx, DATA + 8
    CALL_KERNEL SYS_TIME
    cmp dword [DATA + 12], 0        ; the high half
    FAIL_IF ne, 1
    mov ebx, 50
    CALL_KERNEL SYS_SLEEP
    test eax, eax
    FAIL_IF ne, 2
    mov ebx, DATA + 16
    CALL_KERNEL SYS_TIME
    mov eax, [DATA + 16]
    sub eax, [DATA + 8]
    cmp eax, 50
    FAIL_IF b, 3
    jmp right

; ---------- those that the test starts in a way of their own ----------

; SPECIAL name: the entry of the next program is in user_program_name, and not in the table.
%macro SPECIAL 1
    section .rodata.user_special
    global user_program_%1
user_program_%1:
    dd AT(p_%1)
    section .rodata.user_code
p_%1:
%endmacro

; Computes for as many milliseconds as DATA says. It asks for the time so seldom that only the tick
; can take the CPU from it.
SPECIAL busy
    mov ebx, DATA + 8
    CALL_KERNEL SYS_TIME
.again:
    mov ecx, 50000000
.spin:
    dec ecx
    jnz .spin
    mov ebx, DATA + 16
    CALL_KERNEL SYS_TIME
    mov eax, [DATA + 16]
    sub eax, [DATA + 8]
    cmp eax, [DATA]
    jb .again
    jmp right

; Never makes a call.
SPECIAL endless
    jmp p_endless

; Several run at once, each with a number of its own at the same address.
SPECIAL alone
    mov esi, [DATA]
    mov ebp, 20
.round:
    mov edi, DATA + 64
    mov ecx, 900
    mov eax, esi
    rep stosd
    mov ecx, 200000
.spin:
    dec ecx
    jnz .spin
    test ebp, 3
    jne .look
    mov ebx, 1
    CALL_KERNEL SYS_SLEEP
.look:
    mov edi, DATA + 64
    mov ecx, 900
    mov eax, esi
    repe scasd
    FAIL_IF ne, 1
    cmp [DATA], esi
    FAIL_IF ne, 2
    dec ebp
    jnz .round
    jmp right

; ---------- calls with mistakes ----------

PROGRAM p_unknown_calls, "make calls that do not exist"
    mov esi, AT(.numbers)
.next:
    mov eax, [esi]
    int 0x80
    cmp eax, BAD_CALL
    FAIL_IF ne, 1
    add esi, 4
    cmp esi, AT(.end)
    jne .next
    jmp right
align 4
.numbers:
    dd 0, 500, 0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFFFFFF
.end:

; Address and size of what cannot be written.
PROGRAM p_bad_memory, "name memory that it does not have"
    mov esi, AT(.ranges)
.next:
    mov ebx, 1
    mov ecx, [esi]
    mov edx, [esi + 4]
    CALL_KERNEL SYS_WRITE
    cmp eax, BAD_POINTER
    FAIL_IF ne, 1
    mov ebx, [esi]
    CALL_KERNEL SYS_TIME                ; it writes 8 bytes there
    cmp eax, BAD_POINTER
    FAIL_IF ne, 2
    add esi, 8
    cmp esi, AT(.end)
    jne .next
    mov ebx, AT(hello)              ; its own code, which is read-only
    CALL_KERNEL SYS_TIME
    cmp eax, BAD_POINTER
    FAIL_IF ne, 3
    cmp byte [AT(hello)], "u"
    FAIL_IF ne, 4
    jmp right
align 4
.ranges:
    dd 0, 1
    dd CODE - 4, 8                  ; into the program
    dd DATA + 4092, 8               ; out of a page of the program
    dd STACK - 4, 8                 ; out of the stack
    dd STACK, 1
    dd KERNEL - 4, 8
    dd KERNEL, 1
    dd 0xD0000000, 16               ; the kernel's heap
    dd 0xFFFFFFFC, 8                ; past the last address
    dd 0xFFFFFFFF, 0xFFFFFFFF
.end:

PROGRAM p_bad_handles, "use handles that are not open"
    mov esi, AT(.handles)
.next:
    mov ebx, [esi]
    mov ecx, AT(hello)
    mov edx, 1
    CALL_KERNEL SYS_WRITE
    cmp eax, BAD_HANDLE
    FAIL_IF ne, 1
    mov ebx, [esi]
    xor ecx, ecx
    xor edx, edx
    CALL_KERNEL SYS_WAIT
    cmp eax, BAD_HANDLE
    FAIL_IF ne, 2
    add esi, 4
    cmp esi, AT(.end)
    jne .next
    mov ebx, 1                      ; the console is no program
    CALL_KERNEL SYS_WAIT
    cmp eax, BAD_HANDLE
    FAIL_IF ne, 3
    jmp right
align 4
.handles:
    dd 0, 3, 63, 64, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF
.end:

SPECIAL child
    mov ebx, [DATA]
    CALL_KERNEL SYS_SLEEP
    mov ebx, 7
    jmp end

; Its handle 0 is that child.
SPECIAL wait
    mov dword [DATA + 4], 99
    xor ebx, ebx                    ; is it a file?
    mov ecx, AT(hello)
    mov edx, 1
    CALL_KERNEL SYS_WRITE
    cmp eax, BAD_HANDLE
    FAIL_IF ne, 1
    mov ecx, DATA + 4
    xor edx, edx                    ; only look
    CALL_KERNEL SYS_WAIT
    cmp eax, NOT_YET
    FAIL_IF ne, 2
    mov edx, 20
    CALL_KERNEL SYS_WAIT
    cmp eax, NOT_YET
    FAIL_IF ne, 3
    cmp dword [DATA + 4], 99
    FAIL_IF ne, 4
    mov ecx, KERNEL                 ; the end, but no place for the status
    mov edx, FOREVER
    CALL_KERNEL SYS_WAIT
    cmp eax, BAD_POINTER
    FAIL_IF ne, 5
    mov ecx, DATA + 4
    CALL_KERNEL SYS_WAIT
    cmp eax, ENDED_EXIT
    FAIL_IF ne, 6
    cmp dword [DATA + 4], 7
    FAIL_IF ne, 7
    CALL_KERNEL SYS_WAIT                ; the handle is gone
    cmp eax, BAD_HANDLE
    FAIL_IF ne, 8
    jmp right

; ---------- registers that must not matter to the kernel ----------

PROGRAM p_direction, "make a call with DF set"
    mov dword [DATA + 4], 0xEEEEEEEE
    mov dword [DATA + 16], 0xEEEEEEEE
    mov ebx, DATA + 8
    std
    CALL_KERNEL SYS_TIME                ; copied backwards, it would hit what is before it
    pushf
    cld
    pop ecx
    test ecx, DIRECTION
    FAIL_IF e, 1
    cmp dword [DATA + 4], 0xEEEEEEEE
    FAIL_IF ne, 2
    cmp dword [DATA + 16], 0xEEEEEEEE
    FAIL_IF ne, 3
    cmp dword [DATA + 12], 0
    FAIL_IF ne, 4
    jmp right

PROGRAM p_nested, "make a call with NT set"
    mov ebx, DATA + 8
    SET_FLAGS NESTED
    CALL_KERNEL SYS_TIME                ; an iret in the kernel with NT set would switch tasks
    pushf
    and dword [esp], ~NESTED
    popf
    test eax, eax
    FAIL_IF ne, 1
    jmp right

PROGRAM p_alignment, "make a call with AC set"
    mov ebx, DATA + 9
    SET_FLAGS ALIGNMENT
    CALL_KERNEL SYS_TIME
    test eax, eax
    FAIL_IF ne, 1
    pushf
    pop ecx
    test ecx, ALIGNMENT
    FAIL_IF e, 2
    xor ebx, ebx
    CALL_KERNEL SYS_SLEEP           ; this one copies nothing
    test eax, eax
    FAIL_IF ne, 3
    jmp right

PROGRAM p_segments, "make a call with empty segment registers"
    mov ebx, DATA + 8
    xor ecx, ecx
    mov ds, cx
    mov es, cx
    mov fs, cx
    mov gs, cx
    CALL_KERNEL SYS_TIME
    mov cx, ds
    mov dx, es
    or cx, dx
    mov dx, fs
    or cx, dx
    mov dx, gs
    or cx, dx
    mov dx, USER_DATA
    mov ds, dx
    mov es, dx
    test eax, eax
    FAIL_IF ne, 1
    test cx, cx
    FAIL_IF ne, 2
    jmp right

; Long enough for a tick, whose frame must not go to that stack.
PROGRAM p_stack, "make calls without a stack"
    mov esi, AT(.stacks)
.next:
    mov esp, [esi]
    mov ecx, 3000000
.spin:
    dec ecx
    jnz .spin
    mov ebx, DATA + 8
    CALL_KERNEL SYS_TIME
    test eax, eax
    FAIL_IF ne, 1
    cmp esp, [esi]
    FAIL_IF ne, 2
    add esi, 4
    cmp esi, AT(.end)
    jne .next
    jmp right
align 4
.stacks:
    dd 0, 1, DATA, KERNEL, 0xD0000000, 0xFFFFFFFF
.end:

PROGRAM p_flags, "try to turn interrupts off with popf"
    pushf
    and dword [esp], ~INTERRUPTS
    or dword [esp], IOPL
    popf
    pushf
    pop eax
    and eax, IOPL | INTERRUPTS
    cmp eax, INTERRUPTS
    FAIL_IF ne, 1
    jmp right

; ---------- mistakes that end a program ----------

PROGRAM p_null, "read address 0", PAGE, 0
.wrong:
    mov eax, [0]
    jmp right

PROGRAM p_null_write, "write near address 0", PAGE, 0x1000
.wrong:
    mov [0x1000], eax
    jmp right

PROGRAM p_code_write, "write to its code", PAGE, CODE
.wrong:
    mov [CODE], eax
    jmp right

PROGRAM p_kernel_read, "read the kernel's memory", PAGE, KERNEL
.wrong:
    mov eax, [KERNEL]
    jmp right

PROGRAM p_kernel_write, "write to the kernel's memory", PAGE, 0xD0000000
.wrong:
    mov [0xD0000000], eax
    jmp right

PROGRAM p_kernel_jump, "jump into the kernel", PAGE, KERNEL
    mov eax, KERNEL
    jmp eax
.wrong equ user_programs + KERNEL - CODE

PROGRAM p_overflow, "use up its stack", PAGE, STACK - 0x2004
    mov esp, STACK
.wrong:
    push eax
    jmp .wrong

PROGRAM p_divide, "divide by zero", DIVIDE
    xor ecx, ecx
.wrong:
    div ecx
    jmp right

PROGRAM p_invalid, "run an invalid instruction", INVALID
.wrong:
    ud2
    jmp right

PROGRAM p_fpu, "use the FPU", NO_FPU
.wrong:
    fninit
    jmp right

PROGRAM p_sse, "use SSE", INVALID
.wrong:
    xorps xmm0, xmm0
    jmp right

PROGRAM p_cli, "turn interrupts off", PROTECTION
.wrong:
    cli
    jmp right

PROGRAM p_halt, "halt the CPU", PROTECTION
.wrong:
    hlt
    jmp right

PROGRAM p_in, "read a port", PROTECTION
.wrong:
    in al, 0x64
    jmp right

PROGRAM p_out, "write to a port", PROTECTION
    mov al, 0xFE                    ; to the keyboard controller: restarts the machine
.wrong:
    out 0x64, al
    jmp right

PROGRAM p_paging, "turn paging off", PROTECTION
    xor eax, eax
.wrong:
    mov cr0, eax
    jmp right

PROGRAM p_int_timer, "pretend to be the timer", PROTECTION
.wrong:
    int 0x20
    jmp right

PROGRAM p_int_double_fault, "pretend to be a double fault", PROTECTION
.wrong:
    int 8
    jmp right

PROGRAM p_int_last, "raise an interrupt that nobody has", PROTECTION
.wrong:
    int 0xFF
    jmp right

PROGRAM p_kernel_segment, "load the kernel's data segment", PROTECTION
    mov ax, 0x10
.wrong:
    mov ds, ax
    jmp right

PROGRAM p_kernel_code, "jump into ring 0", PROTECTION
.wrong:
    jmp 0x08:KERNEL
    jmp right

PROGRAM p_task, "switch to another task", PROTECTION
.wrong:
    jmp 0x30:0                      ; the task of a double fault
    jmp right

; The trap comes after the first instruction that runs with TF set, or later. A call clears TF for
; the kernel, and gives it back.
PROGRAM p_trap, "make a call with TF set", DEBUG
    mov ebx, DATA + 8
    mov eax, SYS_TIME
    SET_FLAGS TRAP
    int 0x80
    nop
.wrong:
    nop
    jmp right

; An iret with NT set returns to the task before, and there is none.
PROGRAM p_nested_return, "return from a task", BAD_TSS
    SET_FLAGS NESTED
.wrong:
    iret
    jmp right

user_programs_end:

section .rodata.user_table
user_program_table_end:

section .note.GNU-stack noalloc noexec nowrite progbits
