; uint32_t call_kept(void* fn, void* inv, uint8_t raw, uintptr_t* ret): calls fn(inv, raw) the way 0x7d462f does, with values
; in r8-r11 and xmm0-xmm5 it needs again. Its answer, or 0xdead when one of them was changed. *ret: the call's return address.
.code
call_kept proc
    push rbx
    push rsi
    push rdi
    sub rsp, 32
    mov rax, rcx
    mov rsi, r9
    lea rbx, back
    mov [rsi], rbx
    mov rcx, rdx
    mov rdi, rcx
    movzx edx, r8b
    mov r8, 1111h
    mov r9, 2222h
    mov r10, 3333h
    mov r11, 4444h
    movq xmm0, r8
    movq xmm1, r9
    movq xmm2, r10
    movq xmm3, r11
    movq xmm4, r8
    movq xmm5, r9
    punpcklqdq xmm5, xmm4
    call rax
back:
    cmp rcx, rdi
    jne bad
    cmp r8, 1111h
    jne bad
    cmp r9, 2222h
    jne bad
    cmp r10, 3333h
    jne bad
    cmp r11, 4444h
    jne bad
    movq rbx, xmm0
    cmp rbx, 1111h
    jne bad
    movq rbx, xmm1
    cmp rbx, 2222h
    jne bad
    movq rbx, xmm2
    cmp rbx, 3333h
    jne bad
    movq rbx, xmm3
    cmp rbx, 4444h
    jne bad
    movq rbx, xmm4
    cmp rbx, 1111h
    jne bad
    psrldq xmm5, 8
    movq rbx, xmm5
    cmp rbx, 1111h
    jne bad
done:
    add rsp, 32
    pop rdi
    pop rsi
    pop rbx
    ret
bad:
    mov eax, 0DEADh
    jmp done
call_kept endp
end
