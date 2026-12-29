; Switching from one kernel stack to another.

section .text

; void context_switch(uintptr_t *save, uintptr_t load)
;
; The registers that a C function must preserve go on the old stack, and its pointer to *save.
; Those on the new stack come back, and ret goes on where that thread had called
; context_switch, or to the entry function that context_new put there.
global context_switch
context_switch:
    mov eax, [esp + 4]
    mov edx, [esp + 8]
    push ebp
    push ebx
    push esi
    push edi
    mov [eax], esp
    mov esp, edx
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

; int registers_kept(uint32_t seed, uint32_t loops)
;
; For the thread test: fills every register with a value of its own made from seed and looks at
; them loops times. Returns 1, or 0 if one changed, which means that an interrupt or another
; thread did not put it back.
global registers_kept
registers_kept:
    push ebp
    push ebx
    push esi
    push edi
    mov eax, [esp + 20]
    lea ebx, [eax + 1]
    lea ecx, [eax + 2]
    lea edx, [eax + 3]
    lea esi, [eax + 4]
    lea edi, [eax + 5]
    lea ebp, [eax + 6]
.look:
    cmp eax, [esp + 20]
    jne .changed
%macro LOOK 2                       ; register, what it is above eax
    sub %1, %2
    cmp %1, eax
    jne .changed
    add %1, %2
%endmacro
    LOOK ebx, 1
    LOOK ecx, 2
    LOOK edx, 3
    LOOK esi, 4
    LOOK edi, 5
    LOOK ebp, 6
    dec dword [esp + 24]
    jnz .look
    mov eax, 1
    jmp .out
.changed:
    xor eax, eax
.out:
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

section .note.GNU-stack noalloc noexec nowrite progbits
