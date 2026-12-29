; The first instructions of a program. The kernel starts it at _start with this on the stack, as in
; the System V ABI for the i386:
;
;   esp      the number of arguments, argc
;   esp + 4  argv: that many pointers, and a NULL
;            env: pointers, and a NULL
;            their strings
;
; What is in the other registers does not matter.
bits 32

global _start
extern __start

SYS_EXIT   equ 1                        ; as in qwerty/abi.h
SYS_GETCWD equ 20

section .text
_start:
    ; Is this Qwerty OS? Linux would run the program too, after a wrong double click for example,
    ; but the numbers of the calls mean something else there: sys_mkdir would take all rights from
    ; a file, and others can empty one. Number 20 with a size of 0 is always an error here, also if
    ; the kernel does not have the call yet. On Linux it is getpid, which is always above 0. Number
    ; 1 ends the program on both.
    mov eax, SYS_GETCWD
    xor ebx, ebx
    xor ecx, ecx
    int 0x80
    test eax, eax
    js .start
    mov eax, SYS_EXIT
    mov ebx, 126                        ; what a shell says for a file that cannot be run
    int 0x80

.start:
    cld                                 ; compiled code relies on it
    xor ebp, ebp                        ; the first frame, for whoever walks up through them
    mov eax, esp
    and esp, -16                        ; the compiler counts on this at every call
    sub esp, 12
    push eax
    call __start                        ; does not return

section .note.GNU-stack noalloc noexec nowrite progbits
