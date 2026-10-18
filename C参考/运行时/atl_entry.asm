global mainCRTStartup
global atl_ffi_call
global atl_throw

extern __atl_main
extern atl_runtime_init
extern atl_toint
extern ExitProcess
extern GetCommandLineA
extern atl_throw_prepare
extern atl_uncaught_exit
extern atl_exc_top
extern otc_dump_if_debug

section .text

mainCRTStartup:

    sub rsp, 40

    call GetCommandLineA
    mov rcx, rax
    call atl_runtime_init

    call __atl_main

    mov rbx, rax
    call otc_dump_if_debug
    mov rax, rbx

    test rax, rax
    jz .entry_exit
    mov rcx, rax
    call atl_toint
    mov eax, [rax + 8]
.entry_exit:
    mov rcx, rax
    call ExitProcess

    hlt

atl_ffi_call:
    sub rsp, 56
    mov rax, rcx
    mov rcx, rdx
    mov rdx, r8
    mov r8, r9

    mov r9, [rsp + 88]
    mov r10, [rsp + 96]
    mov r11, [rsp + 104]
    mov [rsp + 32], r10
    mov [rsp + 40], r11
    call rax
    add rsp, 56
    ret

atl_throw:
    sub rsp, 40
    call atl_throw_prepare
    mov rcx, [rel atl_exc_top]
    test rcx, rcx
    jz .nohandler

    mov rdx, [rcx + 24]
    mov [rel atl_exc_top], rdx

    mov rbp, [rcx + 16]
    mov rsp, [rcx + 0]
    jmp [rcx + 8]
.nohandler:
    mov rcx, rax
    call atl_uncaught_exit
    xor ecx, ecx
    call ExitProcess
    hlt
