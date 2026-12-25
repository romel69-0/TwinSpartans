; The two places where C++ cannot say what it needs: a call with any mix of whole and float arguments, and the
; landing of a hooked function.
EXTERN hook_enter:PROC
.code

; u64 invoke12(void* fn, const u64* ints, const u64* floats, u64* xmm0_out): twelve arguments; the first four go to
; both the whole and the float registers, so either kind arrives
invoke12 PROC FRAME
    push rbp
    .pushreg rbp
    push rsi
    .pushreg rsi
    push rdi
    .pushreg rdi
    push rbx
    .pushreg rbx
    sub rsp, 68h
    .allocstack 68h
    .endprolog
    mov rax, rcx
    mov rsi, rdx
    mov rdi, r8
    mov rbx, r9
    mov rcx, 4
more:
    mov rdx, [rsi + rcx*8]
    mov [rsp + rcx*8], rdx
    inc rcx
    cmp rcx, 12
    jb more
    movsd xmm0, qword ptr [rdi]
    movsd xmm1, qword ptr [rdi + 8]
    movsd xmm2, qword ptr [rdi + 16]
    movsd xmm3, qword ptr [rdi + 24]
    mov rcx, [rsi]
    mov rdx, [rsi + 8]
    mov r8, [rsi + 16]
    mov r9, [rsi + 24]
    call rax
    movsd qword ptr [rbx], xmm0
    add rsp, 68h
    pop rbx
    pop rdi
    pop rsi
    pop rbp
    ret
invoke12 ENDP

; every hooked function lands here with its hook in r11: hook_enter(hook, the arguments' home, xmm0-3, the result)
hook_landing PROC FRAME
    mov [rsp + 8], rcx
    mov [rsp + 16], rdx
    mov [rsp + 24], r8
    mov [rsp + 32], r9
    sub rsp, 58h
    .allocstack 58h
    .endprolog
    movsd qword ptr [rsp + 20h], xmm0
    movsd qword ptr [rsp + 28h], xmm1
    movsd qword ptr [rsp + 30h], xmm2
    movsd qword ptr [rsp + 38h], xmm3
    mov rcx, r11
    lea rdx, [rsp + 60h]
    lea r8, [rsp + 20h]
    lea r9, [rsp + 40h]
    call hook_enter
    mov rax, [rsp + 40h]
    movsd xmm0, qword ptr [rsp + 48h]
    add rsp, 58h
    ret
hook_landing ENDP
END
