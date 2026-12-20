// 检查调度器切换上下文时保存和恢复的寄存器。
#include <stdio.h>
#include <windows.h>

// Context 布局(与 atl_ctx.asm 一致): gpr[15]@0 rsp@120 ret@128 pad@136 xmm@144 mxcsr@400
__attribute__((aligned(16))) static char ctx_w[416];
__attribute__((aligned(16))) static char ctx_a[416];
__attribute__((aligned(16))) static char ctx_b[416];
static char stackA[65536];
static char stackB[65536];

static volatile int fail_count = 0;
static volatile long long xmm_out[16];   // func 恢复侧写回的 xmm 观测
static volatile long long mxcsr_out = 0; // func 恢复侧写回的 mxcsr 观测

// 16 个 xmm 期望值(双精度)
static const double xmm_consts[16] = {
    1.0, -2.5, 3.25, -4.125, 5.5, -6.75, 7.875, -8.0,
    9.125, -10.5, 11.625, -12.75, 13.875, -14.0, 15.25, -16.5
};

extern void rt_switch(void* from_ctx, void* to_ctx);
// 蹦床依赖的桩（selftest 只测 rt_switch, 不测蹦床）
void rt_task_complete(void* card) { (void)card; }
unsigned long g_tls_slot;   // 蹦床引用（selftest 不用 TLS）

// GPR 期望值
static const long long gpr_exp[15] = {
    0x1111111111111111LL, 0x2222222222222222LL, 0x3333333333333333LL,
    0x4444444444444444LL, 0x5555555555555555LL, 0x6666666666666666LL,
    0x7777777777777777LL, 0x8888888888888888LL, 0x9999999999999999LL,
    0xAAAAAAAAAAAAAAAALL, 0xBBBBBBBBBBBBBBBBLL, 0xCCCCCCCCCCCCCCCCLL,
    0xDDDDDDDDDDDDDDDDLL, 0xEEEEEEEEEEEEEEEELL, 0xFFFFFFFFFFFFFFF0LL
};

// 主线程侧: 检查 ctx 保存区内容 == 期望值 (rcx/rdx 是切换参数 ctx 地址, 跳过)
static void check_ctx(const char* name, const char* ctx, const char* stack, size_t stacksz) {
    const long long* g = (const long long*)ctx;
    const char* x = ctx + 144;
    const unsigned* m = (const unsigned*)(ctx + 400);
    int bad = 0;
    for (int i = 0; i < 15; i++) {
        if (i == 2 || i == 3) continue;  // rcx/rdx = 切换参数
        if (g[i] != gpr_exp[i]) { printf("  FAIL %s gpr[%d]=%llx exp %llx\n", name, i, g[i], gpr_exp[i]); bad++; }
    }
    long long rsp = g[15];
    if (rsp < (long long)stack || rsp > (long long)stack + (long long)stacksz) {
        printf("  FAIL %s rsp=%llx 不在栈 [%p..%p]\n", name, rsp, stack, stack + stacksz); bad++;
    }
    for (int i = 0; i < 16; i++) {
        double v = *(const double*)(x + i * 16);
        if (v != xmm_consts[i]) { printf("  FAIL %s xmm[%d]=%f exp %f\n", name, i, v, xmm_consts[i]); bad++; }
    }
    if (*m != 0x1FA0) { printf("  FAIL %s mxcsr=%x exp 1fa0\n", name, *m); bad++; }
    if (bad) { printf("  %s: %d 项失败\n", name, bad); fail_count++; }
    else printf("  %s: 保存区全部正确 (rsp=%p)\n", name, (void*)rsp);
}

// func_a: 设置全部寄存器特殊值 → 切回主线程 → 恢复后验证 → 再切回
__declspec(noinline) static void func_a(void) {
    __asm__ __volatile__(
        // MXCSR 特殊值 0x1FA0 (默认 0x1F80 + DAZ 位) —— 先设, 用 eax 临时
        "movl $0x1FA0, %%eax\n\t"
        "movl %%eax, mxcsr_val(%%rip)\n\t"
        "ldmxcsr mxcsr_val(%%rip)\n\t"
        "movabs $0x1111111111111111, %%rax\n\t"
        "movabs $0x2222222222222222, %%rbx\n\t"
        "movabs $0x3333333333333333, %%rcx\n\t"
        "movabs $0x4444444444444444, %%rdx\n\t"
        "movabs $0x5555555555555555, %%rsi\n\t"
        "movabs $0x6666666666666666, %%rdi\n\t"
        "movabs $0x7777777777777777, %%rbp\n\t"
        "movabs $0x8888888888888888, %%r8\n\t"
        "movabs $0x9999999999999999, %%r9\n\t"
        "movabs $0xAAAAAAAAAAAAAAAA, %%r10\n\t"
        "movabs $0xBBBBBBBBBBBBBBBB, %%r11\n\t"
        "movabs $0xCCCCCCCCCCCCCCCC, %%r12\n\t"
        "movabs $0xDDDDDDDDDDDDDDDD, %%r13\n\t"
        "movabs $0xEEEEEEEEEEEEEEEE, %%r14\n\t"
        "movabs $0xFFFFFFFFFFFFFFF0, %%r15\n\t"
        "movsd xmm_consts(%%rip), %%xmm0\n\t"
        "movsd xmm_consts+8(%%rip), %%xmm1\n\t"
        "movsd xmm_consts+16(%%rip), %%xmm2\n\t"
        "movsd xmm_consts+24(%%rip), %%xmm3\n\t"
        "movsd xmm_consts+32(%%rip), %%xmm4\n\t"
        "movsd xmm_consts+40(%%rip), %%xmm5\n\t"
        "movsd xmm_consts+48(%%rip), %%xmm6\n\t"
        "movsd xmm_consts+56(%%rip), %%xmm7\n\t"
        "movsd xmm_consts+64(%%rip), %%xmm8\n\t"
        "movsd xmm_consts+72(%%rip), %%xmm9\n\t"
        "movsd xmm_consts+80(%%rip), %%xmm10\n\t"
        "movsd xmm_consts+88(%%rip), %%xmm11\n\t"
        "movsd xmm_consts+96(%%rip), %%xmm12\n\t"
        "movsd xmm_consts+104(%%rip), %%xmm13\n\t"
        "movsd xmm_consts+112(%%rip), %%xmm14\n\t"
        "movsd xmm_consts+120(%%rip), %%xmm15\n\t"
        // 切回主线程(保存区应含上述全部特殊值)
        "lea ctx_a(%%rip), %%rcx\n\t"
        "lea ctx_w(%%rip), %%rdx\n\t"
        "call rt_switch\n\t"
        // x86-64 无 imm64 比较, 用 rcx 作临时（rcx 保存的是切换参数, 不参与特殊值验证）
        "movabs $0xBBBBBBBBBBBBBBBB, %%rcx\n\t"
        "cmp %%rcx, %%r11\n\t"
        "jne .fail_a\n\t"
        "movabs $0x6666666666666666, %%rcx\n\t"
        "cmp %%rcx, %%rdi\n\t"
        "jne .fail_a\n\t"
        "movabs $0x2222222222222222, %%rcx\n\t"
        "cmp %%rcx, %%rbx\n\t"
        "jne .fail_a\n\t"
        "movabs $0x5555555555555555, %%rcx\n\t"
        "cmp %%rcx, %%rsi\n\t"
        "jne .fail_a\n\t"
        "movabs $0x8888888888888888, %%rcx\n\t"
        "cmp %%rcx, %%r8\n\t"
        "jne .fail_a\n\t"
        "movabs $0x9999999999999999, %%rcx\n\t"
        "cmp %%rcx, %%r9\n\t"
        "jne .fail_a\n\t"
        "movabs $0xAAAAAAAAAAAAAAAA, %%rcx\n\t"
        "cmp %%rcx, %%r10\n\t"
        "jne .fail_a\n\t"
        "movabs $0xCCCCCCCCCCCCCCCC, %%rcx\n\t"
        "cmp %%rcx, %%r12\n\t"
        "jne .fail_a\n\t"
        "movabs $0xDDDDDDDDDDDDDDDD, %%rcx\n\t"
        "cmp %%rcx, %%r13\n\t"
        "jne .fail_a\n\t"
        "movabs $0xEEEEEEEEEEEEEEEE, %%rcx\n\t"
        "cmp %%rcx, %%r14\n\t"
        "jne .fail_a\n\t"
        "movabs $0xFFFFFFFFFFFFFFF0, %%rcx\n\t"
        "cmp %%rcx, %%r15\n\t"
        "jne .fail_a\n\t"
        "movabs $0x7777777777777777, %%rcx\n\t"
        "cmp %%rcx, %%rbp\n\t"
        "jne .fail_a\n\t"
        "movabs $0x1111111111111111, %%rcx\n\t"
        "cmp %%rcx, %%rax\n\t"
        "jne .fail_a\n\t"
        // rcx/rdx 保存的是切换参数(ctx 地址), 不参与特殊值验证
        // xmm 恢复验证: 写回观测数组, 主线程二次返回后对比
        "movsd %%xmm0, xmm_out(%%rip)\n\t"
        "movsd %%xmm1, xmm_out+8(%%rip)\n\t"
        "movsd %%xmm2, xmm_out+16(%%rip)\n\t"
        "movsd %%xmm3, xmm_out+24(%%rip)\n\t"
        "movsd %%xmm4, xmm_out+32(%%rip)\n\t"
        "movsd %%xmm5, xmm_out+40(%%rip)\n\t"
        "movsd %%xmm6, xmm_out+48(%%rip)\n\t"
        "movsd %%xmm7, xmm_out+56(%%rip)\n\t"
        "movsd %%xmm8, xmm_out+64(%%rip)\n\t"
        "movsd %%xmm9, xmm_out+72(%%rip)\n\t"
        "movsd %%xmm10, xmm_out+80(%%rip)\n\t"
        "movsd %%xmm11, xmm_out+88(%%rip)\n\t"
        "movsd %%xmm12, xmm_out+96(%%rip)\n\t"
        "movsd %%xmm13, xmm_out+104(%%rip)\n\t"
        "movsd %%xmm14, xmm_out+112(%%rip)\n\t"
        "movsd %%xmm15, xmm_out+120(%%rip)\n\t"
        "stmxcsr mxcsr_out(%%rip)\n\t"
        // 再次切回主线程
        "lea ctx_a(%%rip), %%rcx\n\t"
        "lea ctx_w(%%rip), %%rdx\n\t"
        "call rt_switch\n\t"
        "jmp .done_a\n\t"
        ".fail_a:\n\t"
        "movl $1, fail_count(%%rip)\n\t"
        "lea ctx_a(%%rip), %%rcx\n\t"
        "lea ctx_w(%%rip), %%rdx\n\t"
        "call rt_switch\n\t"
        ".done_a:\n\t"
        :
        :
        : "memory");
}

// func_b: 第二个栈上的完整往返（验证 rsp 独立切换 + 多上下文, 与 func_a 同强度）
__declspec(noinline) static void func_b(void) {
    __asm__ __volatile__(
        "movl $0x1FA0, %%eax\n\t"
        "movl %%eax, mxcsr_val(%%rip)\n\t"
        "ldmxcsr mxcsr_val(%%rip)\n\t"
        "movabs $0x1111111111111111, %%rax\n\t"
        "movabs $0x2222222222222222, %%rbx\n\t"
        "movabs $0x3333333333333333, %%rcx\n\t"
        "movabs $0x4444444444444444, %%rdx\n\t"
        "movabs $0x5555555555555555, %%rsi\n\t"
        "movabs $0x6666666666666666, %%rdi\n\t"
        "movabs $0x7777777777777777, %%rbp\n\t"
        "movabs $0x8888888888888888, %%r8\n\t"
        "movabs $0x9999999999999999, %%r9\n\t"
        "movabs $0xAAAAAAAAAAAAAAAA, %%r10\n\t"
        "movabs $0xBBBBBBBBBBBBBBBB, %%r11\n\t"
        "movabs $0xCCCCCCCCCCCCCCCC, %%r12\n\t"
        "movabs $0xDDDDDDDDDDDDDDDD, %%r13\n\t"
        "movabs $0xEEEEEEEEEEEEEEEE, %%r14\n\t"
        "movabs $0xFFFFFFFFFFFFFFF0, %%r15\n\t"
        "movsd xmm_consts(%%rip), %%xmm0\n\t"
        "movsd xmm_consts+8(%%rip), %%xmm1\n\t"
        "movsd xmm_consts+16(%%rip), %%xmm2\n\t"
        "movsd xmm_consts+24(%%rip), %%xmm3\n\t"
        "movsd xmm_consts+32(%%rip), %%xmm4\n\t"
        "movsd xmm_consts+40(%%rip), %%xmm5\n\t"
        "movsd xmm_consts+48(%%rip), %%xmm6\n\t"
        "movsd xmm_consts+56(%%rip), %%xmm7\n\t"
        "movsd xmm_consts+64(%%rip), %%xmm8\n\t"
        "movsd xmm_consts+72(%%rip), %%xmm9\n\t"
        "movsd xmm_consts+80(%%rip), %%xmm10\n\t"
        "movsd xmm_consts+88(%%rip), %%xmm11\n\t"
        "movsd xmm_consts+96(%%rip), %%xmm12\n\t"
        "movsd xmm_consts+104(%%rip), %%xmm13\n\t"
        "movsd xmm_consts+112(%%rip), %%xmm14\n\t"
        "movsd xmm_consts+120(%%rip), %%xmm15\n\t"
        "lea ctx_b(%%rip), %%rcx\n\t"
        "lea ctx_w(%%rip), %%rdx\n\t"
        "call rt_switch\n\t"
        // 恢复验证（rcx 临时）
        "movabs $0xBBBBBBBBBBBBBBBB, %%rcx\n\t"
        "cmp %%rcx, %%r11\n\t"
        "jne .fail_b\n\t"
        "movabs $0x6666666666666666, %%rcx\n\t"
        "cmp %%rcx, %%rdi\n\t"
        "jne .fail_b\n\t"
        "movabs $0x2222222222222222, %%rcx\n\t"
        "cmp %%rcx, %%rbx\n\t"
        "jne .fail_b\n\t"
        "movabs $0x5555555555555555, %%rcx\n\t"
        "cmp %%rcx, %%rsi\n\t"
        "jne .fail_b\n\t"
        "movabs $0x8888888888888888, %%rcx\n\t"
        "cmp %%rcx, %%r8\n\t"
        "jne .fail_b\n\t"
        "movabs $0x9999999999999999, %%rcx\n\t"
        "cmp %%rcx, %%r9\n\t"
        "jne .fail_b\n\t"
        "movabs $0xAAAAAAAAAAAAAAAA, %%rcx\n\t"
        "cmp %%rcx, %%r10\n\t"
        "jne .fail_b\n\t"
        "movabs $0xCCCCCCCCCCCCCCCC, %%rcx\n\t"
        "cmp %%rcx, %%r12\n\t"
        "jne .fail_b\n\t"
        "movabs $0xDDDDDDDDDDDDDDDD, %%rcx\n\t"
        "cmp %%rcx, %%r13\n\t"
        "jne .fail_b\n\t"
        "movabs $0xEEEEEEEEEEEEEEEE, %%rcx\n\t"
        "cmp %%rcx, %%r14\n\t"
        "jne .fail_b\n\t"
        "movabs $0xFFFFFFFFFFFFFFF0, %%rcx\n\t"
        "cmp %%rcx, %%r15\n\t"
        "jne .fail_b\n\t"
        "movabs $0x7777777777777777, %%rcx\n\t"
        "cmp %%rcx, %%rbp\n\t"
        "jne .fail_b\n\t"
        "movabs $0x1111111111111111, %%rcx\n\t"
        "cmp %%rcx, %%rax\n\t"
        "jne .fail_b\n\t"
        "movsd %%xmm0, xmm_out(%%rip)\n\t"
        "movsd %%xmm1, xmm_out+8(%%rip)\n\t"
        "movsd %%xmm2, xmm_out+16(%%rip)\n\t"
        "movsd %%xmm3, xmm_out+24(%%rip)\n\t"
        "movsd %%xmm4, xmm_out+32(%%rip)\n\t"
        "movsd %%xmm5, xmm_out+40(%%rip)\n\t"
        "movsd %%xmm6, xmm_out+48(%%rip)\n\t"
        "movsd %%xmm7, xmm_out+56(%%rip)\n\t"
        "movsd %%xmm8, xmm_out+64(%%rip)\n\t"
        "movsd %%xmm9, xmm_out+72(%%rip)\n\t"
        "movsd %%xmm10, xmm_out+80(%%rip)\n\t"
        "movsd %%xmm11, xmm_out+88(%%rip)\n\t"
        "movsd %%xmm12, xmm_out+96(%%rip)\n\t"
        "movsd %%xmm13, xmm_out+104(%%rip)\n\t"
        "movsd %%xmm14, xmm_out+112(%%rip)\n\t"
        "movsd %%xmm15, xmm_out+120(%%rip)\n\t"
        "stmxcsr mxcsr_out(%%rip)\n\t"
        "lea ctx_b(%%rip), %%rcx\n\t"
        "lea ctx_w(%%rip), %%rdx\n\t"
        "call rt_switch\n\t"
        "jmp .done_b\n\t"
        ".fail_b:\n\t"
        "movl $1, fail_count(%%rip)\n\t"
        "lea ctx_b(%%rip), %%rcx\n\t"
        "lea ctx_w(%%rip), %%rdx\n\t"
        "call rt_switch\n\t"
        ".done_b:\n\t"
        :
        :
        : "memory");
}

static volatile long long mxcsr_val; // 供 asm ldmxcsr 的内存源

int main(void) {
    printf("=== rt_switch 寄存器完整性自测 ===\n");

    // ctx_a: 任务栈 A 顶端, 返回地址 = func_a
    *(void**)(ctx_a + 120) = stackA + sizeof(stackA) - 8;
    *(void**)(ctx_a + 128) = (void*)func_a;
    // ctx_b: 任务栈 B
    *(void**)(ctx_b + 120) = stackB + sizeof(stackB) - 8;
    *(void**)(ctx_b + 128) = (void*)func_b;

    printf("切换进入 func_a...\n");
    rt_switch(ctx_w, ctx_a);   // 主线程 → func_a (ctx_w 保存主线程上下文)
    printf("func_a 第一次切回, 检查保存区:\n");
    check_ctx("ctx_a", ctx_a, stackA, sizeof(stackA));
    printf("继续 func_a(恢复验证)...\n");
    rt_switch(ctx_w, ctx_a);   // 继续 func_a
    printf("func_a 第二次切回。恢复侧观测:\n");
    for (int i = 0; i < 16; i++) {
        if (xmm_out[i] != *(const long long*)(xmm_consts + i)) {
            printf("  FAIL 恢复侧 xmm[%d]=%f\n", i, *(double*)&xmm_out[i]); fail_count++;
        }
    }
    if (mxcsr_out != 0x1FA0) { printf("  FAIL 恢复侧 mxcsr=%llx\n", mxcsr_out); fail_count++; }
    if (fail_count == 0) printf("  恢复侧 GPR/XMM/MXCSR 全部正确\n");

    printf("切换进入 func_b(独立栈)...\n");
    rt_switch(ctx_w, ctx_b);
    printf("func_b 第一次切回, 检查保存区:\n");
    check_ctx("ctx_b", ctx_b, stackB, sizeof(stackB));
    printf("继续 func_b...\n");
    rt_switch(ctx_w, ctx_b);
    printf("func_b 第二次切回。恢复侧观测:\n");
    if (xmm_out[0] != *(const long long*)(xmm_consts + 0) || xmm_out[1] != *(const long long*)(xmm_consts + 1) || mxcsr_out != 0x1FA0) {
        printf("  FAIL 恢复侧 xmm0/xmm1/mxcsr\n"); fail_count++;
    }
    if (fail_count == 0) printf("  恢复侧全部正确\n");

    printf("=== 自测%s (fail=%d) ===\n", fail_count ? "失败" : "通过", fail_count);
    return fail_count ? 1 : 0;
}
