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

section .text
_start:
    cld                                 ; compiled code relies on it
    xor ebp, ebp                        ; the first frame, for whoever walks up through them
    mov eax, esp
    and esp, -16                        ; the compiler counts on this at every call
    sub esp, 12
    push eax
    call __start                        ; does not return

section .note.GNU-stack noalloc noexec nowrite progbits
