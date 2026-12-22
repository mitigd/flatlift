.intel_syntax noprefix
.section .data
.align 4
buffers: .space 96
jump_value: .long 17
.section .text
.global _start
_start:
    mov ebx, 0x11111111
    mov esi, 0x22222222
    mov edi, 0x33333333
    push 0
    call recursive
    add esp, 4
    cmp eax, 17
    jne fail
    cmp ebx, 0x11111111
    jne fail
    cmp esi, 0x22222222
    jne fail
    cmp edi, 0x33333333
    jne fail
    mov DWORD PTR [jump_value], 0
    push 0
    call recursive
    add esp, 4
    cmp eax, 1
    jne fail
    xor ebx, ebx
    jmp exit
fail:
    mov ebx, 1
exit:
    mov eax, 1
    int 0x80

# Recursive calls share the same continuation address. A pending jump must
# pass through the deeper activations and resume only the saved guest frame.
recursive:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    mov eax, DWORD PTR [ebp+8]
    imul eax, eax, 24
    add eax, OFFSET FLAT:buffers
    push eax
    call save_context
    add esp, 4
    test eax, eax
    jne resumed
    mov eax, DWORD PTR [ebp+8]
    cmp eax, 3
    je deepest
    inc eax
    push eax
    call recursive
    add esp, 4
    jmp fail
deepest:
    mov ebx, 0x44444444
    mov esi, 0x55555555
    mov edi, 0x66666666
    push DWORD PTR [jump_value]
    push OFFSET FLAT:buffers
    call tail_jump
    jmp fail
resumed:
    cmp DWORD PTR [ebp+8], 0
    jne fail
    cmp ebx, 0x11111111
    jne fail
    cmp esi, 0x22222222
    jne fail
    cmp edi, 0x33333333
    jne fail
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

save_context:
    mov edx, DWORD PTR [esp+4]
    mov DWORD PTR [edx], ebp
    mov DWORD PTR [edx+4], ebx
    mov DWORD PTR [edx+8], edi
    mov DWORD PTR [edx+12], esi
    mov DWORD PTR [edx+16], esp
    mov eax, DWORD PTR [esp]
    mov DWORD PTR [edx+20], eax
    xor eax, eax
    ret
tail_jump:
    jmp restore_context
restore_context:
    mov edx, DWORD PTR [esp+4]
    mov ebp, DWORD PTR [edx]
    mov ebx, DWORD PTR [edx+4]
    mov edi, DWORD PTR [edx+8]
    mov esi, DWORD PTR [edx+12]
    mov eax, DWORD PTR [esp+8]
    cmp eax, 1
    adc eax, 0
    mov esp, DWORD PTR [edx+16]
    add esp, 4
    jmp DWORD PTR [edx+20]
.section .note.GNU-stack,"",@progbits
