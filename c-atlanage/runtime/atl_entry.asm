; Windows x64 ABI:
;   入口点没有参数（不像 main 有 argc/argv）
;   命令行通过 GetCommandLineA 获取，由运行时解析成 argc/argv
; 编译: nasm -f win64 atl_entry.asm -o atl_entry.obj

global mainCRTStartup
global atl_ffi_call
global atl_throw
global rt_gc_capture
global rt_panic_overflow
extern atl_panic_overflow

extern __atl_main
extern atl_runtime_init
extern atl_toint
extern ExitProcess
extern GetCommandLineA
extern atl_throw_prepare
extern atl_uncaught_exit
extern atl_exc_top
extern rt_exc_top_ptr
extern rt_cur_card
extern rt_task_complete
extern rt_cur_slot
extern rt_switch
extern otc_dump_if_debug

section .text

; 保存 Win64 调用点仍可能持有根的非易失寄存器，返回调用者的栈下界。
; rcx = u64 regs[28]。调用者在恢复执行前一直保留此帧。
rt_gc_capture:
    mov [rcx], rbx
    mov [rcx + 8], rbp
    mov [rcx + 16], rsi
    mov [rcx + 24], rdi
    mov [rcx + 32], r12
    mov [rcx + 40], r13
    mov [rcx + 48], r14
    mov [rcx + 56], r15
%assign reg 6
%rep 10
    movups [rcx + 64 + (reg - 6)*16], xmm%+reg
%assign reg reg+1
%endrep
    lea rax, [rsp + 8]
    ret

; 程序入口点
; gcc -nostdlib 链接时，默认入口是 mainCRTStartup
mainCRTStartup:
    ; Windows x64 ABI: 调用前 rsp 必须 16 字节对齐
    sub rsp, 40

    ; 获取命令行字符串，传给 atl_runtime_init 解析成 argc/argv
    call GetCommandLineA
    mov rcx, rax        ; lpCmdLine
    call atl_runtime_init

    ; 调用 Atlanage 主函数
    call __atl_main
    mov rbx, rax
    call otc_dump_if_debug
    mov rax, rbx

    ; 退出进程（退出码 = __atl_main 的返回值，rax）
    test rax, rax
    jz .entry_exit
    mov rcx, rax
    call atl_toint      ; 任意对象 → 装箱 int
    mov eax, [rax + 8]  ; unbox 值（低 32 位）
.entry_exit:
    mov rcx, rax      ; exit code = __atl_main 返回值
    call ExitProcess

    hlt

; FFI 蹦床
; long long atl_ffi_call(void* fn, long long a1, long long a2, long long a3,
;                        long long a4, long long a5, long long a6)
; 用微软 x64 调用约定调用任意函数指针：
;   入参: rcx=fn, rdx=a1, r8=a2, r9=a3, [rsp+32]=a4, [rsp+40]=a5, [rsp+48]=a6
; 目标函数: rcx=a1, rdx=a2, r8=a3, r9=a4, [rsp+32]=a5, [rsp+40]=a6
; 入口 rsp%16=8，sub 56(≡8) 后 rsp%16=0，满足调用前对齐
atl_ffi_call:
    sub rsp, 56            ; 32 shadow + 16 栈参数 + 8 对齐
    mov rax, rcx           ; 保存 fn
    mov rcx, rdx           ; rcx = a1
    mov rdx, r8            ; rdx = a2
    mov r8, r9             ; r8  = a3
    ; sub rsp,56 后，入参 a4/a5/a6 位于 [rsp+88]/[rsp+96]/[rsp+104]
    mov r9, [rsp + 88]     ; r9  = a4（原 [rsp+32] 栈参数）
    mov r10, [rsp + 96]    ; a5（原 [rsp+40]）
    mov r11, [rsp + 104]   ; a6（原 [rsp+48]）
    mov [rsp + 32], r10    ; 目标函数第5参数
    mov [rsp + 40], r11    ; 目标函数第6参数
    call rax
    add rsp, 56
    ret

rt_panic_overflow:
    and rsp, -16
    sub rsp, 32
    call atl_panic_overflow
    ud2

; 异常抛出
; void atl_throw(AtlObj* val /*rcx*/, long long line /*rdx*/)
; 2) 沿帧链恢复：rbp=[f+16] rsp=[f+0] 跳回 [f+8]（try 语句内联保存点）
;    必须恢复 rbp：跨函数抛出时被调函数已改 rbp（如 除 的 prologue push rbp）
atl_throw:
    sub rsp, 40            ; 32 shadow + 8 对齐（入口 rsp%16=8）
    call atl_throw_prepare ; rcx=val, rdx=line 已就位；返回 rax=错误对象(已写当前上下文+576)
    mov [rsp + 32], rax    ; 安全局部: shadow 区之上、返回地址之下的 8B
    call rt_exc_top_ptr    ; rax = 当前上下文异常链顶地址
    mov r8, rax
    mov rcx, [r8]
    test rcx, rcx
    jz .nohandler
    ; 出栈：当前上下文顶 = f->prev（异常由本层处理或重抛给外层）
    mov rdx, [rcx + 24]
    mov [r8], rdx
    ; 恢复 rsp 并跳回保存点
    mov rbp, [rcx + 16]
    mov rsp, [rcx + 0]
    jmp [rcx + 8]
.nohandler:
    call rt_cur_card
    test rax, rax
    jz .th_main_nohandler
    mov rdx, [rsp + 32]
    mov [rax + 576], rdx   ; last_exc_obj
    mov [rax + 584], rdx   ; uncaught_obj
    mov qword [rax + 24], 0
    mov rcx, rax
    call rt_task_complete  ; DONE + 唤醒全部等待者
    call rt_cur_slot
    mov [rsp + 32], rax    ; to_ctx = 工人槽（rt_cur_card 会破坏 rdx）
    call rt_cur_card
    add rax, 112           ; from_ctx = card+112
    mov rcx, rax
    mov rdx, [rsp + 32]
    sub rsp, 8             ; 与 rt_task_done 相同: 让 rt_switch 保存段有可读 [rsp]
    jmp rt_switch          ; 不返回; worker_loop 看到 DONE 后回收任务栈
.th_main_nohandler:
    mov rcx, [rsp + 32]    ; 错误对象
    call atl_uncaught_exit ; 打印并退出（不返回）
    xor ecx, ecx
    call ExitProcess       ; 保险
    hlt
