global rt_switch
global rt_task_done
extern rt_task_complete
extern TlsGetValue
extern g_tls_slot

section .text

rt_switch:

    mov [rcx + 0*8],  rax
    mov [rcx + 1*8],  rbx
    mov [rcx + 2*8],  rcx
    mov [rcx + 3*8],  rdx
    mov [rcx + 4*8],  rsi
    mov [rcx + 5*8],  rdi
    mov [rcx + 6*8],  rbp
    mov [rcx + 7*8],  r8
    mov [rcx + 8*8],  r9
    mov [rcx + 9*8],  r10
    mov [rcx + 10*8], r11
    mov [rcx + 11*8], r12
    mov [rcx + 12*8], r13
    mov [rcx + 13*8], r14
    mov [rcx + 14*8], r15

    lea rax, [rsp + 8]
    mov [rcx + 120], rax
    mov rax, [rsp]
    mov [rcx + 128], rax

    movups [rcx + 144 + 0*16],  xmm0
    movups [rcx + 144 + 1*16],  xmm1
    movups [rcx + 144 + 2*16],  xmm2
    movups [rcx + 144 + 3*16],  xmm3
    movups [rcx + 144 + 4*16],  xmm4
    movups [rcx + 144 + 5*16],  xmm5
    movups [rcx + 144 + 6*16],  xmm6
    movups [rcx + 144 + 7*16],  xmm7
    movups [rcx + 144 + 8*16],  xmm8
    movups [rcx + 144 + 9*16],  xmm9
    movups [rcx + 144 + 10*16], xmm10
    movups [rcx + 144 + 11*16], xmm11
    movups [rcx + 144 + 12*16], xmm12
    movups [rcx + 144 + 13*16], xmm13
    movups [rcx + 144 + 14*16], xmm14
    movups [rcx + 144 + 15*16], xmm15
    stmxcsr [rcx + 400]

    mov rax, [rdx + 120]
    mov rsp, rax
    mov rax, [rdx + 128]
    push rax

    mov rbx, [rdx + 1*8]
    mov rsi, [rdx + 4*8]
    mov rdi, [rdx + 5*8]
    mov rbp, [rdx + 6*8]
    mov r8,  [rdx + 7*8]
    mov r9,  [rdx + 8*8]
    mov r10, [rdx + 9*8]
    mov r11, [rdx + 10*8]
    mov r12, [rdx + 11*8]
    mov r13, [rdx + 12*8]
    mov r14, [rdx + 13*8]
    mov r15, [rdx + 14*8]

    movups xmm0,  [rdx + 144 + 0*16]
    movups xmm1,  [rdx + 144 + 1*16]
    movups xmm2,  [rdx + 144 + 2*16]
    movups xmm3,  [rdx + 144 + 3*16]
    movups xmm4,  [rdx + 144 + 4*16]
    movups xmm5,  [rdx + 144 + 5*16]
    movups xmm6,  [rdx + 144 + 6*16]
    movups xmm7,  [rdx + 144 + 7*16]
    movups xmm8,  [rdx + 144 + 8*16]
    movups xmm9,  [rdx + 144 + 9*16]
    movups xmm10, [rdx + 144 + 10*16]
    movups xmm11, [rdx + 144 + 11*16]
    movups xmm12, [rdx + 144 + 12*16]
    movups xmm13, [rdx + 144 + 13*16]
    movups xmm14, [rdx + 144 + 14*16]
    movups xmm15, [rdx + 144 + 15*16]
    ldmxcsr [rdx + 400]

    mov rax, [rdx + 0*8]
    mov rcx, [rdx + 2*8]
    mov rdx, [rdx + 3*8]
    ret

rt_task_done:
    mov [rsp - 8], rax
    mov ecx, [rel g_tls_slot]
    sub rsp, 32
    call TlsGetValue
    add rsp, 32
    mov [rsp - 16], rax
    mov rcx, [rax + 416]
    mov rdx, [rsp - 8]
    mov [rcx + 24], rdx

    sub rsp, 32
    call rt_task_complete
    add rsp, 32

    mov rdx, [rsp - 16]
    mov rcx, [rdx + 416]
    add rcx, 112
    sub rsp, 8
    jmp rt_switch
