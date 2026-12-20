; 任务卡 Card 布局（640B, 与 runtime.c / atl_rt.at 一致）:
;   [0]=tag(12) [8]=fn [16]=handle(0) [24]=result [32]=state
;   [40]=stack_base [48]=wait_next [56]=wait_kind [64]=ready_next
;   [72]=waiters_head [80]=waiters_tail [88]=timer_next [96]=wake_time [104]=refcount
;   [112..528) = Context（416B）
;   [568]=exc_top [576]=last_exc_obj [584]=uncaught_obj(0=正常完成)
;   [592]=running(1=worker 正在执行) [600]=wake_pending
; 工人槽 WorkerSlot（424B）: [0..416) = Context, [416] = cur_card（当前执行卡, 0=空闲）
; 调用约定:
;     保存当前上下文到 from_ctx，恢复 to_ctx。调用后不返回（执行流已切换），
;     被切换方从它自己的 rt_switch 调用点（即 from 那次）继续执行。
; 任务栈布局（VirtualAlloc 基址 S，大小 256KB）:
;   [S+256KB-8] = rt_task_done（任务函数 ret 弹它——返回地址槽, 勿放卡指针）
;   任务函数入口 rsp = S+256KB-8 ≡ 8 mod 16（rt_switch 恢复时 push fn 到 [S+256KB-16] 再 ret）

global rt_switch
global rt_task_done
extern rt_task_complete
extern TlsGetValue
extern g_tls_slot     ; 由 runtime.c / atl_rt.at 定义（TlsAlloc 索引）——勿在 asm 侧重复定义

section .text

; rt_switch: 保存 from 上下文, 恢复 to 上下文
rt_switch:
    ; 保存 GPR (rcx=from_ctx, rdx=to_ctx 全程有效)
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
    ; 保存返回地址之后的 rsp 与返回地址（切回时 push+ret 无缝继续）
    lea rax, [rsp + 8]
    mov [rcx + 120], rax
    mov rax, [rsp]
    mov [rcx + 128], rax
    ; 保存 XMM 与 MXCSR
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
    ; 恢复目标上下文 (rdx=to_ctx)
    mov rax, [rdx + 120]    ; 目标 rsp
    mov rsp, rax
    mov rax, [rdx + 128]    ; 目标返回地址
    push rax                ; 压入返回地址, 随后 ret 跳转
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
    ; 恢复 XMM 与 MXCSR（rdx 仍指向 to_ctx）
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

; rt_task_done: 任务完成蹦床（任务函数 ret 的落点）
; rax=result; 入口 rsp = 任务栈顶(top) ≡ 0 mod 16（ret 弹出返回地址后 rsp=top）
; 卡指针从 工人槽.cur_card 获取（TLS→槽）
rt_task_done:
    sub rsp, 48                 ; 32B shadow + 16B 局部槽，调用点保持 16 字节对齐
    mov [rsp + 32], rax         ; 被调函数可覆盖整个 shadow 区
    mov ecx, [rel g_tls_slot]
    call TlsGetValue            ; rax = 当前工人槽
    mov [rsp + 40], rax         ; 暂存工人槽
    mov rcx, [rax + 416]        ; 卡指针（工人槽.cur_card）
    mov rdx, [rsp + 32]         ; 取回 result
    mov [rcx + 24], rdx         ; 存 result
    mov qword [rcx + 568], 0    ; 正常完成: 清任务异常帧链顶(防 return-in-try 留悬空帧)
    ; 调 rt_task_complete(card): 置 DONE / 唤醒 waiters
    call rt_task_complete
    ; 切回工人: rt_switch(卡+112, 工人槽)
    mov rdx, [rsp + 40]         ; 工人槽（to_ctx, Context@0）
    mov rcx, [rdx + 416]        ; 卡
    add rcx, 112                ; from_ctx = 卡 + 112
    add rsp, 40                 ; 留 8B 可读槽供 rt_switch 保存返回地址
    jmp rt_switch
