// codegen.c - Atlanage x86-64 代码生成（v0.1，NASM win64）
// 调用约定：Windows x64 ABI
//   shadow space 32 字节，前 4 个参数 RCX/RDX/R8/R9，其余入栈
//   调用前 rsp 16 字节对齐
// 类方法：RCX = this（实例指针），RDX/R8/R9 = arg0..arg2
// 顶层函数：RCX/RDX/R8/R9 = arg0..arg3
// 引子：和顶层函数一致，但参数1/参数2 是固定名字
// lambda：第一个参数是闭包数据，后续是实际参数
// 所有值都是 AtlObj*（指针），结果统一在 RAX
// AtlObj 布局：tag(0..3) + padding(4..7) + union(8..)
//   ATL_INSTANCE 时 [obj+8] = AtlInstanceData*
// AtlInstanceData 布局：field_names(0) + field_vals(8) + nfields(16) + cls_name(24)
//   field_vals[i] 在 [inst+8] -> [field_vals + i*8]

#include <stdarg.h>
#include "codegen.h"
#include "lexer.h"
#include "runtime.h"
#include "atl_lib.h"  // atl_sys_exit

// 输出文件上下文
static FILE* g_out;
static int g_silent_mode;

// 监听形态三: 窗口创建 {...} 块内当前窗口 ID 的临时槽偏移
static int g_gfx_block_win_off = 0;

static void emit(const char* fmt, ...) {
    if (g_silent_mode) return;
    va_list ap; va_start(ap, fmt);
    vfprintf(g_out, fmt, ap);
    va_end(ap);
    fputc('\n', g_out);
}

static void emit_no_nl(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vfprintf(g_out, fmt, ap);
    va_end(ap);
}

// 字面量表
typedef struct { char* data; size_t len; } StrLit;

static StrLit* g_strlits = NULL;
static int g_strlit_count = 0;
static int g_strlit_cap = 0;

static int add_strlit(const char* s, size_t len) {
    // 去重
    for (int i = 0; i < g_strlit_count; i++) {
        if (g_strlits[i].len == len && memcmp(g_strlits[i].data, s, len) == 0)
            return i;
    }
    if (g_strlit_count == g_strlit_cap) {
        g_strlit_cap = g_strlit_cap ? g_strlit_cap * 2 : 16;
        g_strlits = (StrLit*)atl_realloc(g_strlits, sizeof(StrLit) * g_strlit_cap);
    }
    char* d = (char*)atl_alloc(len + 1);
    memcpy(d, s, len); d[len] = 0;
    g_strlits[g_strlit_count].data = d;
    g_strlits[g_strlit_count].len = len;
    return g_strlit_count++;
}

// 浮点字面量表
typedef struct { double val; int id; } FpLit;
static FpLit* g_fplits = NULL;
static int g_fplit_count = 0;
static int g_fplit_cap = 0;

static int add_fplit(double v) {
    for (int i = 0; i < g_fplit_count; i++) {
        if (g_fplits[i].val == v) return g_fplits[i].id;
    }
    if (g_fplit_count == g_fplit_cap) {
        g_fplit_cap = g_fplit_cap ? g_fplit_cap * 2 : 16;
        g_fplits = (FpLit*)atl_realloc(g_fplits, sizeof(FpLit) * g_fplit_cap);
    }
    int id = g_strlit_count + g_fplit_count;  // 共用 .data 区 id
    g_fplits[g_fplit_count].val = v;
    g_fplits[g_fplit_count].id = id;
    g_fplit_count++;
    return id;
}

// 生成上下文
typedef struct {
    int cleanup, loop_target, value_off;
    int has_return, has_break, has_continue;
} TryExit;

typedef struct {
    SemFunc* func;
    SemClass* cls;
    int is_method;        // 是否是类方法（有 this）
    int this_offset;      // this 在 frame 中的 offset（负值）
    int locals_bytes;     // 局部变量占用字节
    int temp_base;        // 临时槽起始 offset（负值）
    int temp_depth;       // 当前临时深度
    int max_temp_depth;   // 临时深度峰值（用于按需分配 temp_slots）
    int frame_size;       // 16 对齐的 frame
    int loop_break;       // 当前 break 跳转目标
    int loop_continue;    // 当前 continue 跳转目标
    TryExit* try_exit;    // 当前尚需清理的异常帧，生成最终时已切回外层
    int loop_counter_off; // 当前活跃循环计数器的栈槽偏移(0=无, 计数器驻 r12)
    int uses_r12;
    int ret_type_kind;    // 当前函数返回类型（T_INT 时返回 raw long long）
    int raw_mode;         // DCS 快入口：所有局部槽都是 raw int
    int in_gfx_block;     // 是否在 图形.窗口.创建(){...} 块内(绘图命令自动插入 id=0)
    int btn_counter;      // 按钮 ID 自动分配计数器
    Vec btn_handlers;     // 收集的按钮处理器
} Ctx;

// 全局标签计数器：跨函数递增，避免标签重名
static int g_label_id = 0;

static AstNode* g_cur_func_body = NULL;  // 当前函数体 AST(字符串累加器逃逸分析)

static void emit_frame_open(const Ctx* c) {
    emit("    push rbp");
    emit("    mov rbp, rsp");
    // [rbp-8] 已属于第一个局部槽。将非易失寄存器放在帧底，另留 8B 对齐。
    emit("    sub rsp, %d", c->frame_size + (c->uses_r12 ? 16 : 0));
    if (c->uses_r12) emit("    mov [rbp - %d], r12  ; T3 counter save", c->frame_size + 8);
}

static void emit_frame_return(const Ctx* c) {
    if (c->uses_r12) emit("    mov r12, [rbp - %d]  ; T3 counter restore", c->frame_size + 8);
    emit("    mov rsp, rbp");
    emit("    pop rbp");
    emit("    ret");
}

// 临时槽分配
static int temp_alloc(Ctx* c) {
    int off = c->temp_base - c->temp_depth * 8;
    c->temp_depth++;
    if (c->temp_depth > c->max_temp_depth) c->max_temp_depth = c->temp_depth;
    return off;
}
static void temp_free(Ctx* c, int n) {
    c->temp_depth -= n;
    if (c->temp_depth < 0) c->temp_depth = 0;
}

// 新标号 id
static int new_label(Ctx* c) { (void)c; return g_label_id++; }

// 前向声明
static void gen_expr(AstNode* node, Ctx* c);
static void gen_stmt(AstNode* node, Ctx* c);
static void gen_show_node(AstNode* node, Ctx* c);
static void gen_call(AstNode* node, Ctx* c);
static void gen_store(AstNode* lhs, Ctx* c);
static void gen_function(SemMethod* sm);
static void gen_function_fast(SemMethod* sm);
static void gen_int_binary_raw(AstNode* node, Ctx* c);
static void gen_int_transform_shr(AstNode* node, Ctx* c);
static void gen_float_value(AstNode* node, Ctx* c);
static const char* modcall_fn_name(int mc);  // AUI 重构:>> 退化为 SHR

static int compute_div_magic(long long d, unsigned long long* M_out, int* s_out) {
    if (d <= 1) return 0;
    // 尝试 s = 0, 1, 2, ... 找最小的 s 使得 M = ceil(2^(64+s) / d) < 2^63
    for (int s = 0; s <= 62; s++) {
        __int128 pow = (__int128)1 << (64 + s);
        __int128 m = (pow + d - 1) / d;  // ceil(2^(64+s) / d)
        if (m >= ((__int128)1 << 63)) continue;  // M 必须 < 2^63 (fits in 63 bits)
        unsigned long long M = (unsigned long long)m;
        // 验证正确性: 对几个关键值检查
        long long test_vals[] = {0, 1, d-1, d, d+1, 2*d, -1, -d, -d-1, -2*d,
                                  999999, -999999, 9223372036854775807LL, -9223372036854775807LL};
        int ok = 1;
        for (int i = 0; i < 14 && ok; i++) {
            long long n = test_vals[i];
            __int128 prod = (__int128)n * (__int128)M;
            long long q = (long long)(prod >> (64 + s));  // high bits, arithmetic shift
            long long sign = n >> 63;  // 0 or -1
            q = q - sign;  // sign correction
            if (q != n / d) ok = 0;  // C truncation toward zero
        }
        if (ok) {
            *M_out = M;
            *s_out = s;
            return 1;
        }
    }
    return 0;  // 无法找到合适的魔法数,回退到 idiv
}

// 循环计数器寄存器化判定(与 AT 侧 atl_codegen.at 同步镜像)
// 计数器驻 callee-saved r12。判定(保守): 循环内计数器只以"读(T_INT 表达式叶)/
// name +/- const 赋值"出现; 参数/取址(&)/非 T_INT 上下文出现 → 拒绝。
// 内层循环入口必 spill 外层(r12 让位), 外层计数器在内层区域内读写全走槽, 安全。
static SemLocal* cg_find_local(SemFunc* f, const char* name) {
    if (!f || !name) return NULL;
    for (size_t i = 0; i < f->locals.len; i++) {
        SemLocal* l = (SemLocal*)f->locals.data[i];
        if (l && l->name && strcmp(l->name, name) == 0) return l;
    }
    return NULL;
}

static int check_expr_uses(AstNode* e, const char* name) {
    if (!e) return 1;
    if (e->type == AST_VAR || e->type == AST_LITERAL) return 1;  // 读/常量
    if (e->type == AST_INDEX) {
        // 与 AST_CALL 同权拒绝最保守。
        return 0;
    }
    if (e->type == AST_BINARY || e->type == AST_UNARY) {
        if (e->sem == NULL || ((SemNode*)e->sem)->type_kind != T_INT) {
            // 非 T_INT 上下文(装箱读) → 直接叶是计数器 → 拒绝
            if (e->lhs && e->lhs->type == AST_VAR && e->lhs->sval && strcmp(e->lhs->sval, name) == 0) return 0;
            if (e->rhs && e->rhs->type == AST_VAR && e->rhs->sval && strcmp(e->rhs->sval, name) == 0) return 0;
        }
        if (!check_expr_uses(e->lhs, name)) return 0;
        if (e->rhs && !check_expr_uses(e->rhs, name)) return 0;
        return 1;
    }
    if (e->type == AST_CALL) {
        return 0;
    }
    if (e->type == AST_MODCALL) {
        return 0;
    }
    if (e->type == AST_METHODCALL) {
        return 0;
    }
    if (e->type == AST_REF) {
        // 取址 &name → 逃逸 → 拒绝
        if (e->operand && e->operand->type == AST_VAR && e->operand->sval && strcmp(e->operand->sval, name) == 0) return 0;
        if (e->operand && !check_expr_uses(e->operand, name)) return 0;
        return 1;
    }
    return 1;  // FIELD/方法调用等: 漏检(槽恒同步, 读槽正确)
}

static int check_stmt_uses(AstNode* s, const char* name) {
    if (!s) return 1;
    if (s->type == AST_ASSIGN) {
        if (s->lhs && s->lhs->type == AST_VAR && s->lhs->sval && strcmp(s->lhs->sval, name) == 0) {
            AstNode* rr = s->rhs;
            if (rr && rr->type == AST_BINARY && (rr->op == TOK_PLUS || rr->op == TOK_MINUS) &&
                rr->lhs && rr->lhs->type == AST_VAR && rr->lhs->sval && strcmp(rr->lhs->sval, name) == 0 &&
                rr->rhs && rr->rhs->type == AST_LITERAL && rr->rhs->lit_kind == LIT_INT) {
                return 1;
            }
            return 0;
        }
        if (s->rhs) return check_expr_uses(s->rhs, name);
        return 1;
    }
    if (s->type == AST_IF) {
        if (!check_expr_uses(s->cond, name)) return 0;
        if (!check_stmt_uses(s->then_block, name)) return 0;
        if (s->else_block && !check_stmt_uses(s->else_block, name)) return 0;
        return 1;
    }
    if (s->type == AST_BLOCK) {
        for (size_t i = 0; i < s->children.len; i++) {
            if (!check_stmt_uses((AstNode*)s->children.data[i], name)) return 0;
        }
        return 1;
    }
    if (s->type == AST_EXPRSTMT) {
        if (s->lhs && !check_expr_uses(s->lhs, name)) return 0;  // C 侧 EXPRSTMT 存 lhs
        return 1;
    }
    if (s->type == AST_RETURN || s->type == AST_VARDECL || s->type == AST_TRY) {
        return 0;  // 跨函数异常展开只恢复栈，不保证恢复 r12
    }
    return 1;  // BREAK/CONTINUE/嵌套 LOOP: 无 name 副作用(嵌套见头注)
}

// 字符串累加器独占检测(与 AT 侧 atl_codegen.at 同步)
static int str_acc_mentions(AstNode* e, const char* name) {
    if (!e) return 0;
    if (e->type == AST_VAR && e->sval && strcmp(e->sval, name) == 0) return 1;
    if (e->type == AST_BINARY) {
        if (str_acc_mentions(e->lhs, name)) return 1;
        if (e->rhs && str_acc_mentions(e->rhs, name)) return 1;
        return 0;
    }
    if (e->type == AST_UNARY) return str_acc_mentions(e->operand, name);
    if (e->type == AST_CALL || e->type == AST_METHODCALL || e->type == AST_HOOKCALL) {
        if (e->obj && str_acc_mentions(e->obj, name)) return 1;
        for (size_t i = 0; i < e->args.len; i++)
            if (str_acc_mentions((AstNode*)e->args.data[i], name)) return 1;
        return 0;
    }
    if (e->type == AST_INDEX) {
        if (str_acc_mentions(e->obj, name)) return 1;
        if (e->index && str_acc_mentions(e->index, name)) return 1;
        return 0;
    }
    if (e->type == AST_MEMBER) return str_acc_mentions(e->obj, name);
    return 0;
}

static int str_acc_escape_expr(AstNode* e, const char* name) {
    if (!e) return 0;
    if (e->type == AST_VAR || e->type == AST_LITERAL) return 0;
    if (e->type == AST_BINARY) {
        if (str_acc_escape_expr(e->lhs, name)) return 1;
        if (e->rhs && str_acc_escape_expr(e->rhs, name)) return 1;
        return 0;
    }
    if (e->type == AST_UNARY) {
        if (e->op == TOK_AMP && e->operand && e->operand->type == AST_VAR &&
            e->operand->sval && strcmp(e->operand->sval, name) == 0) return 1;
        return str_acc_escape_expr(e->operand, name);
    }
    if (e->type == AST_METHODCALL) {
        if (e->obj && str_acc_escape_expr(e->obj, name)) return 1;
        for (size_t i = 0; i < e->args.len; i++) {
            AstNode* a = (AstNode*)e->args.data[i];
            if (a && a->type == AST_VAR && a->sval && strcmp(a->sval, name) == 0) return 1;
        }
        return 0;
    }
    if (e->type == AST_CALL || e->type == AST_HOOKCALL) {
        for (size_t i = 0; i < e->args.len; i++) {
            AstNode* a = (AstNode*)e->args.data[i];
            if (a && a->type == AST_VAR && a->sval && strcmp(a->sval, name) == 0) return 1;
        }
        return 0;
    }
    if (e->type == AST_INDEX) {
        if (str_acc_escape_expr(e->obj, name)) return 1;
        if (e->index && str_acc_escape_expr(e->index, name)) return 1;
        return 0;
    }
    if (e->type == AST_MEMBER) return str_acc_escape_expr(e->obj, name);
    return 1;
}

static int str_acc_safe_stmt(AstNode* s, const char* name) {
    if (!s) return 1;
    if (s->type == AST_ASSIGN) {
        if (s->lhs && s->lhs->type == AST_VAR && s->lhs->sval && strcmp(s->lhs->sval, name) == 0) {
            AstNode* rr = s->rhs;
            if (rr && rr->type == AST_BINARY && rr->op == TOK_PLUS &&
                rr->lhs && rr->lhs->type == AST_VAR && rr->lhs->sval && strcmp(rr->lhs->sval, name) == 0)
                return 1;
            if (rr && rr->type == AST_LITERAL && rr->lit_kind == LIT_STRING) return 1;
            return 0;
        }
        if (s->lhs && s->lhs->type == AST_VAR) {
            if (s->rhs && str_acc_mentions(s->rhs, name)) return 0;
            return 1;
        }
        if (str_acc_escape_expr(s->lhs, name)) return 0;
        if (str_acc_escape_expr(s->rhs, name)) return 0;
        return 1;
    }
    if (s->type == AST_IF) {
        if (str_acc_escape_expr(s->cond, name)) return 0;
        if (!str_acc_safe_stmt(s->then_block, name)) return 0;
        if (s->else_block && !str_acc_safe_stmt(s->else_block, name)) return 0;
        return 1;
    }
    if (s->type == AST_BLOCK) {
        for (size_t i = 0; i < s->children.len; i++)
            if (!str_acc_safe_stmt((AstNode*)s->children.data[i], name)) return 0;
        return 1;
    }
    if (s->type == AST_EXPRSTMT) {
        if (str_acc_escape_expr(s->lhs, name)) return 0;
        return 1;
    }
    if (s->type == AST_LOOP) {
        if (s->loop_cond && str_acc_escape_expr(s->loop_cond, name)) return 0;
        if (s->loop_init && str_acc_escape_expr(s->loop_init, name)) return 0;
        if (s->loop_step && str_acc_escape_expr(s->loop_step, name)) return 0;
        if (!str_acc_safe_stmt(s->loop_body, name)) return 0;
        return 1;
    }
    if (s->type == AST_RETURN) {
        if (s->ret_value && s->ret_value->type == AST_VAR && s->ret_value->sval &&
            strcmp(s->ret_value->sval, name) == 0) return 0;
        if (str_acc_escape_expr(s->ret_value, name)) return 0;
        return 1;
    }
    if (s->type == AST_VARDECL) {
        for (size_t i = 0; i < s->var_inits.len; i++)
            if (str_acc_mentions((AstNode*)s->var_inits.data[i], name)) return 0;
        return 1;
    }
    if (s->type == AST_SHOW) {
        for (size_t i = 0; i < s->show_args.len; i++)
            if (str_acc_escape_expr((AstNode*)s->show_args.data[i], name)) return 0;
        return 1;
    }
    return 0;
}

// 循环计数器判定: 返回可寄存器化的计数器局部(否则 NULL)
static SemLocal* find_loop_counter(AstNode* n, Ctx* ctx) {
    if (!ctx->func || ctx->func == &g_top_func) return NULL;  // 顶层代码不做
    if (n->loop_kind != LOOP_COND && n->loop_kind != LOOP_CFOR) return NULL;
    const char* cand_name = NULL;
    if (n->loop_cond && n->loop_cond->type == AST_BINARY && n->loop_cond->lhs &&
        n->loop_cond->lhs->type == AST_VAR) {
        int cond_int = 0;
        if (n->loop_cond->sem && ((SemNode*)n->loop_cond->sem)->type_kind == T_INT) cond_int = 1;
        if (!cond_int) {
            int op = n->loop_cond->op;
            if (op == TOK_EQ || op == TOK_NE || op == TOK_LT || op == TOK_GT ||
                op == TOK_LE || op == TOK_GE) cond_int = 1;
        }
        if (cond_int) cand_name = n->loop_cond->lhs->sval;
    }
    if (!cand_name) return NULL;
    SemLocal* cand = cg_find_local(ctx->func, cand_name);
    if (!cand || (cand->type_kind != T_INT && !ctx->raw_mode)) return NULL;
    // 使用形态扫描(条件/体/步)
    if (!check_expr_uses(n->loop_cond, cand_name)) return NULL;
    if (!check_stmt_uses(n->loop_body, cand_name)) return NULL;
    if (n->loop_step && !check_stmt_uses(n->loop_step, cand_name)) return NULL;
    return cand;
}

// T_INT 快路径辅助：生成原始整数值（raw long long）到 RAX
// 跳过装箱/拆箱：字面量直接 mov，T_INT 局部直接读，T_INT 二元直接算，T_INT 调用直接用
static void gen_int_value(AstNode* node, Ctx* c) {
    if (!node) { emit("    xor rax, rax  ; null node (int)"); return; }
    if (node->type == AST_LITERAL) {
        if (node->lit_kind == LIT_INT) {
            emit("    mov rax, %lld  ; int literal", (long long)node->ival);
        } else if (node->lit_kind == LIT_TRUE) {
            emit("    mov rax, 1  ; true as int");
        } else if (node->lit_kind == LIT_FALSE) {
            emit("    xor rax, rax  ; false as int");
        } else {
            gen_expr(node, c);
            emit("    mov rcx, rax");
            emit("    sub rsp, 32");
            emit("    call atl_toint");
            emit("    add rsp, 32");
            emit("    mov rax, [rax + 8]  ; unbox int (safe convert)");
        }
    } else if (node->type == AST_VAR && node->sem) {
        SemNode* s = (SemNode*)node->sem;
        if (s->kind == SN_LOCAL && s->type_kind == T_INT) {
            if (s->offset == c->loop_counter_off) {
                emit("    mov rax, r12  ; %s (counter)", node->sval);
            } else {
                emit("    mov rax, [rbp + %d]  ; %s (unboxed int)", s->offset, node->sval);
            }
        } else if (s->kind == SN_CONST) {
            // AUI 颜色常量:直接使用原始值,跳过装箱/拆箱
            emit("    mov rax, %lld  ; color const %s (raw)", (long long)s->ival, node->sval ? node->sval : "?");
        } else {
            gen_expr(node, c);
            emit("    mov rcx, rax");
            emit("    sub rsp, 32");
            emit("    call atl_toint");
            emit("    add rsp, 32");
            emit("    mov rax, [rax + 8]  ; unbox int (safe convert)");
        }
    } else if (node->type == AST_BINARY && node->sem && ((SemNode*)node->sem)->type_kind == T_INT) {
        gen_int_binary_raw(node, c);  // 原生运算，不装箱
    } else if (node->type == AST_TRANSFORM && node->sem && ((SemNode*)node->sem)->type_kind == T_INT) {
        // AUI 重构:>> 在 T_INT 上下文中退化为位运算 SHR,保持向后兼容
        gen_int_transform_shr(node, c);
    } else if ((node->type == AST_CALL || node->type == AST_METHODCALL || node->type == AST_HOOKCALL)
               && node->sem && ((SemNode*)node->sem)->type_kind == T_INT) {
        // T_INT 函数 raw 返回 → 直接使用（省 unbox）
        gen_call(node, c);
    } else {
        gen_expr(node, c);
        emit("    mov rcx, rax");
        emit("    sub rsp, 32");
        emit("    call atl_toint");
        emit("    add rsp, 32");
        emit("    mov rax, [rax + 8]  ; unbox int (safe convert)");
    }
}

// T_INT 二元运算：生成原生指令，结果为 raw long long in RAX（不装箱）
static void gen_int_binary_raw(AstNode* node, Ctx* c) {
    // LICM: 如果此节点已被外提，直接从临时槽加载
    if (node->ival != 0) {
        emit("    mov rax, [rbp + %lld]  ; hoisted invariant", (long long)node->ival);
        return;
    }
    int op = node->op;
    // 快路径：rhs 是字面量或 T_INT 局部变量时，直接加载到 RCX，跳过临时槽
    int rhs_kind = 0;  // 0=复杂, 1=字面量, 2=局部变量, 3=常量
    if (node->rhs) {
        if (node->rhs->type == AST_LITERAL && node->rhs->lit_kind == LIT_INT) {
            rhs_kind = 1;
        } else if (node->rhs->type == AST_VAR && node->rhs->sem) {
            SemNode* rs = (SemNode*)node->rhs->sem;
            if (rs->kind == SN_LOCAL && rs->type_kind == T_INT) rhs_kind = 2;
            else if (rs->kind == SN_CONST) rhs_kind = 3;
        }
    }
    if (rhs_kind) {
        // lhs → RAX, rhs → RCX（直接加载，无需临时槽）
        gen_int_value(node->lhs, c);
        // Peephole: same-variable self-op (e.g., x*x, x+x) → use 2-operand form, skip rhs load
        if (rhs_kind == 2 && node->lhs->type == AST_VAR && node->lhs->sem) {
            SemNode* ls = (SemNode*)node->lhs->sem;
            SemNode* rs = (SemNode*)node->rhs->sem;
            if (ls->kind == rs->kind && ls->offset == rs->offset && ls->type_kind == rs->type_kind) {
                switch (op) {
                    case TOK_PLUS:  emit("    add rax, rax  ; self-add"); return;
                    case TOK_STAR:  emit("    imul rax, rax  ; self-mul"); return;
                    default: break;
                }
            }
        }
        // Peephole: SLASH/PERCENT with constant divisor skip rcx load (optimized paths don't use it)
        int skip_rcx = (op == TOK_SLASH || op == TOK_PERCENT) && (rhs_kind == 1 || rhs_kind == 3);
        if (!skip_rcx) {
            if (rhs_kind == 1) {
                emit("    mov rcx, %lld", (long long)node->rhs->ival);
            } else if (rhs_kind == 2) {
                SemNode* rs = (SemNode*)node->rhs->sem;
                if (rs->offset == c->loop_counter_off) {
                    emit("    mov rcx, r12  ; %s (counter)", node->rhs->sval);
                } else {
                    emit("    mov rcx, [rbp + %d]  ; %s", rs->offset, node->rhs->sval);
                }
            } else {  // SN_CONST
                SemNode* rs = (SemNode*)node->rhs->sem;
                emit("    mov rcx, %lld  ; const %s", (long long)rs->ival, node->rhs->sval ? node->rhs->sval : "?");
            }
        }
    } else {
        // 通用路径：lhs → 临时槽, rhs → RAX → RCX, lhs → RAX
        gen_int_value(node->lhs, c);
        int t = temp_alloc(c);
        emit("    mov [rbp + %d], rax", t);
        gen_int_value(node->rhs, c);
        emit("    mov rcx, rax");
        emit("    mov rax, [rbp + %d]", t);
        temp_free(c, 1);
    }
    switch (op) {
        case TOK_PLUS:  emit("    add rax, rcx"); break;
        case TOK_MINUS: emit("    sub rax, rcx"); break;
        case TOK_STAR:  emit("    imul rax, rcx"); break;
        case TOK_SLASH: {
            // 强度削弱：除数是常量时优化
            long long divisor = 0;
            if (rhs_kind == 1) divisor = (long long)node->rhs->ival;
            else if (rhs_kind == 3) divisor = ((SemNode*)node->rhs->sem)->ival;
            if (divisor > 0 && (divisor & (divisor - 1)) == 0) {
                // 2 的幂：sar
                int shift = 0;
                long long v = divisor;
                while (v > 1) { shift++; v >>= 1; }
                if (shift == 1) emit("    sar rax, 1");
                else emit("    sar rax, %d", shift);
            } else if (divisor > 1) {
                unsigned long long M = 0;
                int SH = 0;
                if (compute_div_magic(divisor, &M, &SH)) {
                    // n 在 rax, 保存到临时槽, 用 imul 做有符号乘法取高 64 位
                    int t = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", t);
                    emit("    mov rdx, 0x%llX", M);
                    emit("    imul rdx");
                    emit("    mov rax, rdx");
                    if (SH > 0) emit("    sar rax, %d", SH);
                    emit("    mov rcx, [rbp + %d]", t);
                    emit("    sar rcx, 63");
                    emit("    sub rax, rcx");
                    temp_free(c, 1);
                } else {
                    // 回退到 idiv
                    if (rhs_kind == 1) emit("    mov rcx, %lld", (long long)node->rhs->ival);
                    else if (rhs_kind == 3) emit("    mov rcx, %lld", (long long)((SemNode*)node->rhs->sem)->ival);
                    int l_div0 = new_label(c);
                    int l_end = new_label(c);
                    emit("    test rcx, rcx");
                    emit("    jz __atl_L%d", l_div0);
                    emit("    cqo");
                    emit("    idiv rcx");
                    emit("    jmp __atl_L%d", l_end);
                    emit("__atl_L%d:", l_div0);
                    emit("    xor rax, rax  ; div by zero -> 0");
                    emit("__atl_L%d:", l_end);
                }
            } else {
                if (rhs_kind == 1) emit("    mov rcx, %lld", (long long)node->rhs->ival);
                else if (rhs_kind == 3) emit("    mov rcx, %lld", (long long)((SemNode*)node->rhs->sem)->ival);
                int l_div0 = new_label(c);
                int l_end = new_label(c);
                emit("    test rcx, rcx");
                emit("    jz __atl_L%d", l_div0);
                emit("    cqo");
                emit("    idiv rcx");
                emit("    jmp __atl_L%d", l_end);
                emit("__atl_L%d:", l_div0);
                emit("    xor rax, rax  ; div by zero -> 0");
                emit("__atl_L%d:", l_end);
            }
            break;
        }
        case TOK_PERCENT: {
            // 强度削弱：模数是常量时优化
            long long divisor = 0;
            if (rhs_kind == 1) divisor = (long long)node->rhs->ival;
            else if (rhs_kind == 3) divisor = ((SemNode*)node->rhs->sem)->ival;
            if (divisor > 0 && (divisor & (divisor - 1)) == 0) {
                // 2 的幂：rax = rax & (divisor - 1)
                emit("    and rax, %lld", divisor - 1);
            } else if (divisor > 1) {
                // x % d = x - (x / d) * d
                // 复用除法魔法数 (signed imul), 然后乘回 d 并减
                unsigned long long M = 0;
                int SH = 0;
                if (compute_div_magic(divisor, &M, &SH)) {
                    int t_x = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", t_x);
                    emit("    mov rdx, 0x%llX", M);
                    emit("    imul rdx");
                    emit("    mov rax, rdx");
                    if (SH > 0) emit("    sar rax, %d", SH);
                    emit("    mov rcx, [rbp + %d]", t_x);
                    emit("    sar rcx, 63");
                    emit("    sub rax, rcx");
                    emit("    mov rcx, %lld", divisor);
                    emit("    imul rax, rcx");
                    emit("    mov rcx, [rbp + %d]", t_x);
                    emit("    sub rcx, rax");
                    emit("    mov rax, rcx");
                    temp_free(c, 1);
                } else {
                    if (rhs_kind == 1) emit("    mov rcx, %lld", (long long)node->rhs->ival);
                    else if (rhs_kind == 3) emit("    mov rcx, %lld", (long long)((SemNode*)node->rhs->sem)->ival);
                    int l_div0 = new_label(c);
                    int l_end = new_label(c);
                    emit("    test rcx, rcx");
                    emit("    jz __atl_L%d", l_div0);
                    emit("    cqo");
                    emit("    idiv rcx");
                    emit("    mov rax, rdx");
                    emit("    jmp __atl_L%d", l_end);
                    emit("__atl_L%d:", l_div0);
                    emit("    xor rax, rax  ; mod by zero -> 0");
                    emit("__atl_L%d:", l_end);
                }
            } else {
                if (rhs_kind == 1) emit("    mov rcx, %lld", (long long)node->rhs->ival);
                else if (rhs_kind == 3) emit("    mov rcx, %lld", (long long)((SemNode*)node->rhs->sem)->ival);
                int l_div0 = new_label(c);
                int l_end = new_label(c);
                emit("    test rcx, rcx");
                emit("    jz __atl_L%d", l_div0);
                emit("    cqo");
                emit("    idiv rcx");
                emit("    mov rax, rdx");
                emit("    jmp __atl_L%d", l_end);
                emit("__atl_L%d:", l_div0);
                emit("    xor rax, rax  ; mod by zero -> 0");
                emit("__atl_L%d:", l_end);
            }
            break;
        }
        case TOK_AMP:   emit("    and rax, rcx"); break;
        case TOK_BOR:   emit("    or rax, rcx"); break;
        case TOK_BXOR:  emit("    xor rax, rcx"); break;
        case TOK_SHL:   emit("    shl rax, cl"); break;
        case TOK_SHR:   emit("    sar rax, cl"); break;
        default: emit("    ; unknown int op %d", op); break;
    }
}

// 浮点表达式求值到 xmm0(raw double)
static void gen_float_value(AstNode* node, Ctx* c) {
    if (!node) { emit("    xorps xmm0, xmm0  ; null (float 0)"); return; }
    if (node->type == AST_LITERAL) {
        if (node->lit_kind == LIT_FLOAT) {
            int id = add_fplit(node->fval);
            emit("    movsd xmm0, [__atl_fp_%d]  ; float literal", id);
            return;
        } else if (node->lit_kind == LIT_INT) {
            emit("    mov rax, %lld", (long long)node->ival);
            emit("    cvtsi2sd xmm0, rax  ; int literal -> double");
            return;
        }
    }
    if (node->type == AST_VAR && node->sem) {
        SemNode* s = (SemNode*)node->sem;
        if (s->kind == SN_LOCAL && s->type_kind == T_FLOAT) {
            emit("    movsd xmm0, [rbp + %d]  ; %s (float local)", s->offset, node->sval);
            return;
        }
    }
    if (node->type == AST_BINARY) {
        int lt = (node->lhs && node->lhs->sem) ? ((SemNode*)node->lhs->sem)->type_kind : T_UNKNOWN;
        int rt = (node->rhs && node->rhs->sem) ? ((SemNode*)node->rhs->sem)->type_kind : T_UNKNOWN;
        int op = node->op;
        if (!((lt == T_FLOAT || rt == T_FLOAT) &&
              (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR || op == TOK_SLASH))) {
            // 非浮点二元：走默认处理（gen_expr 不会再回叫 gen_float_value，因为上方条件已判）
            gen_expr(node, c);
            emit("    mov rcx, rax");
            emit("    sub rsp, 32");
            emit("    call atl_tofloat");
            emit("    add rsp, 32");
            emit("    movq xmm0, [rax + 8]  ; unbox double");
            return;
        }
        gen_float_value(node->lhs, c);
        int t = temp_alloc(c);
        emit("    movsd [rbp + %d], xmm0  ; lhs double", t);
        gen_float_value(node->rhs, c);
        emit("    movsd xmm1, [rbp + %d]  ; reload lhs", t);
        temp_free(c, 1);
        switch (op) {
            case TOK_PLUS:  emit("    addsd xmm1, xmm0"); break;
            case TOK_MINUS: emit("    subsd xmm1, xmm0"); break;
            case TOK_STAR:  emit("    mulsd xmm1, xmm0"); break;
            case TOK_SLASH: {
                emit("    pxor xmm2, xmm2");
                emit("    comisd xmm0, xmm2");
                int lz = new_label(c);
                int le = new_label(c);
                emit("    jz __atl_L%d", lz);
                emit("    divsd xmm1, xmm0");
                emit("    jmp __atl_L%d", le);
                emit("__atl_L%d:", lz);
                emit("    pxor xmm1, xmm1  ; div by zero -> 0.0");
                emit("__atl_L%d:", le);
                break;
            }
            default: break;
        }
        emit("    movsd xmm0, xmm1  ; result");
        return;
    }
    // 默认处理: 装箱 -> atl_tofloat 安全转换 -> 解箱
    gen_expr(node, c);
    emit("    mov rcx, rax");
    emit("    sub rsp, 32");
    emit("    call atl_tofloat");
    emit("    add rsp, 32");
    emit("    movq xmm0, [rax + 8]  ; unbox double");
}

static void gen_box_int(long long v) {
    emit("    mov rcx, %lld  ; int value", v);
    emit("    sub rsp, 32");
    emit("    call atl_int");
    emit("    add rsp, 32");
}

// AUI 重构:AST_TRANSFORM 在 T_INT 上下文下退化为 SHR 位运算
// 生成与 gen_int_binary_raw(TOK_SHR) 等价的代码,但使用 from_expr/to_expr 字段
static void gen_int_transform_shr(AstNode* node, Ctx* c) {
    gen_int_value(node->from_expr, c);
    int t = temp_alloc(c);
    emit("    mov [rbp + %d], rax", t);
    gen_int_value(node->to_expr, c);
    emit("    mov rcx, rax");
    emit("    mov rax, [rbp + %d]", t);
    temp_free(c, 1);
    emit("    sar rax, cl  ; transform >> as shr");
}

// Peephole: generate cmp with lhs in rax, rhs compared directly when simple
// Skips temp slot + intermediate register moves when rhs is literal/local/const
static void gen_int_cmp(AstNode* lhs, AstNode* rhs, Ctx* c) {
    gen_int_value(lhs, c);  // lhs -> rax
    if (rhs->type == AST_LITERAL && rhs->lit_kind == LIT_INT) {
        emit("    cmp rax, %lld", (long long)rhs->ival);
    } else if (rhs->type == AST_LITERAL && rhs->lit_kind == LIT_TRUE) {
        emit("    cmp rax, 1");
    } else if (rhs->type == AST_LITERAL && rhs->lit_kind == LIT_FALSE) {
        emit("    cmp rax, 0");
    } else if (rhs->type == AST_VAR && rhs->sem) {
        SemNode* rs = (SemNode*)rhs->sem;
        if (rs->kind == SN_LOCAL && rs->type_kind == T_INT) {
            if (rs->offset == c->loop_counter_off) {
                emit("    cmp rax, r12  ; %s (counter)", rhs->sval);
            } else {
                emit("    cmp rax, [rbp + %d]  ; %s", rs->offset, rhs->sval);
            }
        } else if (rs->kind == SN_CONST) {
            emit("    cmp rax, %lld  ; const %s", (long long)rs->ival, rhs->sval);
        } else {
            int t = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t);
            gen_int_value(rhs, c);
            emit("    mov rcx, rax");
            emit("    mov rax, [rbp + %d]", t);
            temp_free(c, 1);
            emit("    cmp rax, rcx");
        }
    } else {
        int t = temp_alloc(c);
        emit("    mov [rbp + %d], rax", t);
        gen_int_value(rhs, c);
        emit("    mov rcx, rax");
        emit("    mov rax, [rbp + %d]", t);
        temp_free(c, 1);
        emit("    cmp rax, rcx");
    }
}

// 条件跳转快路径：若 cond 是 T_INT 比较运算，直接 cmp + jcc 跳转到 l_false
// 跳过 atl_bool + atl_truthy 调用。返回 1 成功，0 需走通用路径
static int gen_cond_jmp_false(AstNode* cond, Ctx* c, int l_false) {
    if (!cond || cond->type != AST_BINARY) return 0;
    int lt = (cond->lhs && cond->lhs->sem) ? ((SemNode*)cond->lhs->sem)->type_kind : T_UNKNOWN;
    int rt = (cond->rhs && cond->rhs->sem) ? ((SemNode*)cond->rhs->sem)->type_kind : T_UNKNOWN;
    if (lt != T_INT || rt != T_INT) return 0;
    const char* jcc = NULL;
    switch (cond->op) {
        case TOK_EQ: jcc = "jne"; break;
        case TOK_NE: jcc = "je";  break;  // != 为假时：相等 → 跳
        case TOK_LT: jcc = "jge"; break;  // <  为假时：>= → 跳
        case TOK_GT: jcc = "jle"; break;
        case TOK_LE: jcc = "jg";  break;  // <= 为假时：>  → 跳
        case TOK_GE: jcc = "jl";  break;
        default: return 0;
    }
    gen_int_cmp(cond->lhs, cond->rhs, c);
    emit("    %s __atl_L%d  ; cond false", jcc, l_false);
    return 1;
}

// 类单例查找
static const char* singleton_label(SemClass* cls) {
    static char buf[256];
    snprintf(buf, sizeof buf, "__atl_singleton_%d", cls->id);
    return buf;
}

// 全局变量标号
static const char* global_label(int idx) {
    static char buf[256];
    snprintf(buf, sizeof buf, "__atl_global_%d", idx);
    return buf;
}

// 方法/函数标号
static const char* method_label(SemMethod* m) {
    static char buf[256];
    const char* prefix = "__atl_method_";
    if (m->kind == 1) prefix = "__atl_func_";
    else if (m->kind == 2) prefix = "__atl_hook_";
    else if (m->kind == 3) prefix = "__atl_lambda_";
    snprintf(buf, sizeof buf, "%s%d", prefix, m->id);
    return buf;
}

// DCS 快入口标号：<原标号>__fast
static const char* method_label_fast(SemMethod* m) {
    static char buf[256];
    const char* prefix = "__atl_method_";
    if (m->kind == 1) prefix = "__atl_func_";
    else if (m->kind == 2) prefix = "__atl_hook_";
    else if (m->kind == 3) prefix = "__atl_lambda_";
    snprintf(buf, sizeof buf, "%s%d__fast", prefix, m->id);
    return buf;
}

// 按方法 id 生成标号（构造函数是 kind=0 method，故用 __atl_method_ 前缀）
static const char* method_label_by_id(int id) {
    static char buf[256];
    snprintf(buf, sizeof buf, "__atl_method_%d", id);
    return buf;
}

// GC 影子栈掩码
// 位 k ↔ 槽 [rbp - 8*(k+1)]；置位 = 该槽可能持盒指针。
static void emit_gc_mask(SemMethod* sm, SemFunc* sf, int is_method,
                         int frame_size, int locals_bytes, int temp_base) {
    int total_slots = frame_size / 8;
    if (total_slots <= 0) return;
    int nwords = (total_slots + 63) / 64;
    if (nwords > 512) nwords = 512;   // 保护：frame 上限内不会达到
    unsigned long long words[512];
    for (int i = 0; i < nwords; i++) words[i] = 0;

    #define SET_GC_BIT(k) do { if ((k) >= 0 && (k) < total_slots) words[(k) >> 6] |= 1ull << ((k) & 63); } while (0)

    // 局部变量槽：按语义类型决定
    for (size_t i = 0; i < sf->locals.len; i++) {
        SemLocal* l = (SemLocal*)sf->locals.data[i];
        int off = l->offset;
        if (off > -8) continue;
        int k = (-off) / 8 - 1;
        if (l->type_kind != T_INT && l->type_kind != T_FLOAT) SET_GC_BIT(k);
        else if (l->type_cls != NULL) SET_GC_BIT(k);
    }
    // this 槽
    if (is_method) {
        int off = -(locals_bytes + 8);
        int k = (-off) / 8 - 1;
        SET_GC_BIT(k);
    }
    // temp 区：全部保守置位
    for (int k = 0; k < total_slots; k++) {
        int off = -8 * (k + 1);
        if (off <= temp_base) SET_GC_BIT(k);
    }
    #undef SET_GC_BIT

    emit("section .data");
    emit("global __gc_mask_%d", sm->id);
    emit("__gc_mask_%d: dq %d  ; %s 帧掩码 (%d slots)", sm->id, nwords, sm->name ? sm->name : "?", total_slots);
    for (int i = 0; i < nwords; i++) {
        emit("    dq %llu", (unsigned long long)words[i]);
    }
    emit("section .text");
}

// 求值表达式到 RAX
static void gen_expr(AstNode* node, Ctx* c) {
    if (!node) { emit("    xor rax, rax  ; null node"); return; }
    switch (node->type) {
        case AST_LITERAL: {
            switch (node->lit_kind) {
                case LIT_INT: {
                    long long v = (long long)node->ival;
                    // 只在 DCS 模式启用，保证 -nofastfn 仍逐字节等于改动前基线。
                    if (!g_opt.no_fastfn && g_opt.flash != -1 && v >= -128 && v <= 127) {
                        if (v < 0)
                            emit("    lea rax, [__atl_int_neg%lld]  ; int %lld (static singleton)", -v, v);
                        else
                            emit("    lea rax, [__atl_int_%lld]  ; int %lld (static singleton)", v, v);
                    } else if (v == 0) {
                        emit("    lea rax, [__atl_int_0]  ; int 0 (static singleton)");
                    } else if (v == 1) {
                        emit("    lea rax, [__atl_int_1]  ; int 1 (static singleton)");
                    } else {
                        gen_box_int(v);
                    }
                    break;
                }
                case LIT_FLOAT: {
                    int id = add_fplit(node->fval);
                    emit("    movsd xmm0, [__atl_fp_%d]", id);
                    emit("    movq rcx, xmm0");
                    emit("    sub rsp, 32");
                    emit("    call atl_float");
                    emit("    add rsp, 32");
                    break;
                }
                case LIT_STRING: {
                    int id = add_strlit(node->sval ? node->sval : "", node->sval ? strlen(node->sval) : 0);
                    emit("    lea rax, [__atl_str_%d]", id);
                    break;
                }
                case LIT_TRUE:
                    emit("    lea rax, [__atl_bool_true]  ; bool true (static singleton)");
                    break;
                case LIT_FALSE:
                    emit("    lea rax, [__atl_bool_false]  ; bool false (static singleton)");
                    break;
                case LIT_NULL:
                    emit("    sub rsp, 32");
                    emit("    call atl_null");
                    emit("    add rsp, 32");
                    break;
            }
            break;
        }
        case AST_VAR: {
            SemNode* s = (SemNode*)node->sem;
            if (!s) { emit("    xor rax, rax  ; unresolved var"); break; }
            switch (s->kind) {
                case SN_LOCAL:
                    if (c->raw_mode && s->type_kind != T_INT && s->type_kind != T_FLOAT) {
                        emit("    mov rcx, [rbp + %d]  ; %s (raw in fast)", s->offset, node->sval);
                        emit("    sub rsp, 32");
                        emit("    call %s", s->type_kind == T_BOOL ? "atl_bool" : "atl_int");
                        emit("    add rsp, 32");
                    } else if (s->type_kind == T_INT) {
                        // T_INT 局部存储 raw long long，gen_expr 需装箱维持 AtlObj* 契约
                        emit("    mov rcx, [rbp + %d]  ; %s (int local)", s->offset, node->sval);
                        emit("    sub rsp, 32");
                        emit("    call atl_int");
                        emit("    add rsp, 32");
                    } else if (s->type_kind == T_FLOAT) {
                        // T_FLOAT 局部存储 raw double，gen_expr 装箱维持 AtlObj* 契约
                        emit("    movsd xmm0, [rbp + %d]  ; %s (float local)", s->offset, node->sval);
                        emit("    movq rcx, xmm0");
                        emit("    sub rsp, 32");
                        emit("    call atl_float");
                        emit("    add rsp, 32");
                    } else {
                        emit("    mov rax, [rbp + %d]  ; %s", s->offset, node->sval);
                    }
                    break;
                case SN_FIELD: {
                    int off = c->this_offset;
                    emit("    mov rax, [rbp + %d]  ; this", off);
                    emit("    mov rax, [rax + 8]   ; inst");
                    emit("    mov rax, [rax + 8]   ; field_vals");
                    emit("    mov rax, [rax + %d]  ; field %s", s->offset * 8, node->sval);
                    break;
                }
                case SN_GLOBAL:
                    emit("    mov rax, [%s]  ; %s", global_label(s->offset), node->sval);
                    break;
                case SN_CLASS:
                    emit("    mov rax, [%s]  ; class %s singleton", singleton_label(s->cls), node->sval);
                    break;
                case SN_SPECIAL:
                    emit("    xor rax, rax  ; special var");
                    break;
                case SN_BUILTIN_VAR:
                    // 时间 -> atl_time_str()
                    if (node->sval && strcmp(node->sval, "时间") == 0) {
                        emit("    sub rsp, 32");
                        emit("    call atl_time_str");
                        emit("    add rsp, 32");
                    } else {
                        emit("    xor rax, rax  ; builtin var %s", node->sval ? node->sval : "?");
                    }
                    break;
                case SN_CONST: {
                    // AUI 颜色常量:直接装箱为整数 AtlObj
                    long long v = s->ival;
                    if (v == 0) {
                        emit("    lea rax, [__atl_int_0]  ; color const %s (0)", node->sval ? node->sval : "?");
                    } else if (v == 1) {
                        emit("    lea rax, [__atl_int_1]  ; color const %s (1)", node->sval ? node->sval : "?");
                    } else {
                        emit("    mov rcx, %lld  ; color const %s", v, node->sval ? node->sval : "?");
                        emit("    sub rsp, 32");
                        emit("    call atl_int");
                        emit("    add rsp, 32");
                    }
                    break;
                }
                default:
                    emit("    xor rax, rax  ; var kind %d", s->kind);
                    break;
            }
            break;
        }
        case AST_BINARY: {
            // 后序求值
            int op = node->op;
            // 短路运算
            if (op == TOK_AND || op == TOK_OR) {
                int l_false = new_label(c);
                int l_end = new_label(c);
                gen_expr(node->lhs, c);
                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call atl_truthy");
                emit("    add rsp, 32");
                if (op == TOK_AND) {
                    emit("    test eax, eax");
                    emit("    jz __atl_L%d", l_false);
                    gen_expr(node->rhs, c);
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_truthy");
                    emit("    add rsp, 32");
                    emit("    test eax, eax");
                    emit("    jz __atl_L%d", l_false);
                    // 真：构造 atl_bool(1)
                    emit("    mov rcx, 1");
                    emit("    sub rsp, 32");
                    emit("    call atl_bool");
                    emit("    add rsp, 32");
                    emit("    jmp __atl_L%d", l_end);
                    emit("__atl_L%d:", l_false);
                    emit("    xor rcx, rcx");
                    emit("    sub rsp, 32");
                    emit("    call atl_bool");
                    emit("    add rsp, 32");
                    emit("__atl_L%d:", l_end);
                } else {
                    // OR
                    emit("    test eax, eax");
                    emit("    jnz __atl_L%d", l_false);
                    gen_expr(node->rhs, c);
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_truthy");
                    emit("    add rsp, 32");
                    emit("    test eax, eax");
                    emit("    jnz __atl_L%d", l_false);
                    emit("    xor rcx, rcx");
                    emit("    sub rsp, 32");
                    emit("    call atl_bool");
                    emit("    add rsp, 32");
                    emit("    jmp __atl_L%d", l_end);
                    emit("__atl_L%d:", l_false);
                    emit("    mov rcx, 1");
                    emit("    sub rsp, 32");
                    emit("    call atl_bool");
                    emit("    add rsp, 32");
                    emit("__atl_L%d:", l_end);
                }
                break;
            }
            // 常量折叠：两边都是整数字面量
            if (node->lhs && node->lhs->type == AST_LITERAL && node->lhs->lit_kind == LIT_INT &&
                node->rhs && node->rhs->type == AST_LITERAL && node->rhs->lit_kind == LIT_INT) {
                long long a = node->lhs->ival;
                long long b = node->rhs->ival;
                long long r = 0;
                int is_bool = 0;
                switch (op) {
                    case TOK_PLUS:    r = a + b; break;
                    case TOK_MINUS:   r = a - b; break;
                    case TOK_STAR:    r = a * b; break;
                    case TOK_SLASH:   r = (b != 0) ? a / b : 0; break;
                    case TOK_PERCENT: r = (b != 0) ? a % b : 0; break;
                    case TOK_AMP:     r = a & b; break;
                    case TOK_BOR:     r = a | b; break;
                    case TOK_BXOR:    r = a ^ b; break;
                    case TOK_SHL:     r = a << b; break;
                    case TOK_SHR:     r = a >> b; break;
                    case TOK_EQ:  r = (a == b); is_bool = 1; break;
                    case TOK_NE:  r = (a != b); is_bool = 1; break;
                    case TOK_LT:  r = (a < b);  is_bool = 1; break;
                    case TOK_GT:  r = (a > b);  is_bool = 1; break;
                    case TOK_LE:  r = (a <= b); is_bool = 1; break;
                    case TOK_GE:  r = (a >= b); is_bool = 1; break;
                    default: goto no_fold;  // 无法折叠，走原路径
                }
                emit("    mov rcx, %lld", r);
                emit("    sub rsp, 32");
                emit("    call %s", is_bool ? "atl_bool" : "atl_int");
                emit("    add rsp, 32");
                break;
            }
            no_fold:;
            // 获取操作数静态类型
            int lt = (node->lhs && node->lhs->sem) ? ((SemNode*)node->lhs->sem)->type_kind : T_UNKNOWN;
            int rt = (node->rhs && node->rhs->sem) ? ((SemNode*)node->rhs->sem)->type_kind : T_UNKNOWN;
            // 整数算术运算快路径
            if (lt == T_INT && rt == T_INT) {
                int is_arith = (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR ||
                                op == TOK_SLASH || op == TOK_PERCENT);
                int is_bit = (op == TOK_AMP || op == TOK_BOR || op == TOK_BXOR ||
                              op == TOK_SHL || op == TOK_SHR);
                int is_cmp = (op == TOK_EQ || op == TOK_NE || op == TOK_LT ||
                              op == TOK_GT || op == TOK_LE || op == TOK_GE);

                if (is_arith || is_bit) {
                    gen_int_binary_raw(node, c);  // RAX = raw long long
                    // 装箱结果（gen_expr 契约：返回 AtlObj*）
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_int");
                    emit("    add rsp, 32");
                    break;
                }

                if (is_cmp) {
                    gen_int_cmp(node->lhs, node->rhs, c);
                    switch (op) {
                        case TOK_EQ: emit("    sete al"); break;
                        case TOK_NE: emit("    setne al"); break;
                        case TOK_LT: emit("    setl al"); break;
                        case TOK_GT: emit("    setg al"); break;
                        case TOK_LE: emit("    setle al"); break;
                        case TOK_GE: emit("    setge al"); break;
                    }
                    emit("    movzx eax, al");
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_bool");
                    emit("    add rsp, 32");
                    break;
                }
            }
            // 浮点算术快路径(浮点 op 浮点 → addsd 等直算 + 装箱)
            if ((lt == T_FLOAT || rt == T_FLOAT) &&
                (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR || op == TOK_SLASH)) {
                gen_float_value(node, c);
                emit("    movq rcx, xmm0");
                emit("    sub rsp, 32");
                emit("    call atl_float");
                emit("    add rsp, 32");
                break;
            }
            // 普通二元运算：求 lhs → 临时槽，求 rhs → 临时槽，调 helper
            gen_expr(node->lhs, c);
            int t_lhs = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_lhs);
            gen_expr(node->rhs, c);
            int t_rhs = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_rhs);
            emit("    mov rcx, [rbp + %d]", t_lhs);
            emit("    mov rdx, [rbp + %d]", t_rhs);
            temp_free(c, 2);
            const char* fn = NULL;
            switch (op) {
                case TOK_PLUS:    fn = "atl_add"; break;
                case TOK_MINUS:   fn = "atl_sub"; break;
                case TOK_STAR:    fn = "atl_mul"; break;
                case TOK_SLASH:   fn = "atl_div"; break;
                case TOK_PERCENT: fn = "atl_mod"; break;
                case TOK_EQ:      fn = "atl_eq"; break;
                case TOK_NE:      fn = "atl_ne"; break;
                case TOK_LT:      fn = "atl_lt"; break;
                case TOK_GT:      fn = "atl_gt"; break;
                case TOK_LE:      fn = "atl_le"; break;
                case TOK_GE:      fn = "atl_ge"; break;
                case TOK_AMP:     fn = "atl_band"; break;   // 按位与（二元位置）
                case TOK_BOR:     fn = "atl_bor"; break;
                case TOK_BXOR:    fn = "atl_bxor"; break;
                case TOK_SHL:     fn = "atl_shl"; break;    // 左移
                case TOK_SHR:     fn = "atl_shr"; break;    // 右移
                default: fn = NULL; break;
            }
            if (fn) {
                emit("    sub rsp, 32");
                emit("    call %s", fn);
                emit("    add rsp, 32");
            } else {
                emit("    xor rax, rax  ; unknown op %d", op);
            }
            break;
        }
        case AST_UNARY: {
            int op = node->op;
            if (op == TOK_AMP) {
                // 取引用 &a
                AstNode* operand = node->operand;
                if (operand && operand->type == AST_VAR) {
                    SemNode* s = (SemNode*)operand->sem;
                    if (s && s->kind == SN_LOCAL) {
                        emit("    lea rax, [rbp + %d]", s->offset);
                        emit("    sub rsp, 32");
                        emit("    call atl_ref_new");
                        emit("    add rsp, 32");
                        break;
                    }
                }
                emit("    xor rax, rax  ; & unresolvable");
                break;
            }
            if (op == TOK_INC || op == TOK_DEC) {
                // 后缀 ++ / --：读旧值返回，新值写回
                AstNode* operand = node->operand;
                if (operand && operand->type == AST_VAR) {
                    SemNode* s = (SemNode*)operand->sem;
                    if (s && (s->kind == SN_LOCAL || s->kind == SN_GLOBAL)) {
                        char addr[64];
                        if (s->kind == SN_GLOBAL)
                            snprintf(addr, sizeof addr, "[__atl_global_%d]", s->offset);
                        else
                            snprintf(addr, sizeof addr, "[rbp + %d]", s->offset);
                        if (s->kind == SN_LOCAL && (s->type_kind == T_INT || c->raw_mode)) {
                            // T3 计数器: 寄存器增量 + 槽保存点(与 AST_ASSIGN/PLUSEQ 写点同权)
                            if (s->offset == c->loop_counter_off) {
                                emit("    mov rcx, r12  ; return old (counter)");
                                if (op == TOK_INC) emit("    inc r12");
                                else                emit("    dec r12");
                                emit("    mov [rbp + %d], r12  ; 保存点", s->offset);
                                emit("    sub rsp, 32");
                                emit("    call atl_int");
                                emit("    add rsp, 32");
                                break;
                            }
                            // T_INT 局部：原生 ++ / --
                            int t_old = temp_alloc(c);
                            emit("    mov rax, %s  ; %s (int)", addr, operand->sval);
                            emit("    mov [rbp + %d], rax  ; save old", t_old);
                            if (op == TOK_INC) emit("    inc rax");
                            else                 emit("    dec rax");
                            emit("    mov %s, rax  ; %s %s (int)", addr, operand->sval, op == TOK_INC ? "++" : "--");
                            // 返回旧值（需装箱维持 AtlObj* 契约）
                            emit("    mov rcx, [rbp + %d]  ; return old (int)", t_old);
                            emit("    sub rsp, 32");
                            emit("    call atl_int");
                            emit("    add rsp, 32");
                            temp_free(c, 1);
                            break;
                        }
                        // 非 T_INT：AtlObj* 路径
                        int t_old = temp_alloc(c);
                        emit("    mov rax, %s  ; %s", addr, operand->sval);
                        emit("    mov [rbp + %d], rax  ; save old", t_old);
                        // 新值 = 旧值 + 1（或 - 1）
                        emit("    mov rcx, 1");
                        emit("    sub rsp, 32");
                        emit("    call atl_int");
                        emit("    add rsp, 32");
                        emit("    mov rdx, rax  ; rdx = AtlInt(1)");
                        emit("    mov rcx, [rbp + %d]  ; rcx = old val", t_old);
                        emit("    sub rsp, 32");
                        emit("    call %s", op == TOK_INC ? "atl_add" : "atl_sub");
                        emit("    add rsp, 32");
                        emit("    mov %s, rax  ; %s %s", addr, operand->sval, op == TOK_INC ? "++" : "--");
                        // 返回旧值
                        emit("    mov rax, [rbp + %d]  ; return old", t_old);
                        temp_free(c, 1);
                        break;
                    }
                }
                // 字段或其他：默认处理
                emit("    xor rax, rax  ; ++ unresolvable");
                break;
            }
            gen_expr(node->operand, c);
            const char* fn = NULL;
            switch (op) {
                case TOK_NOT:   fn = "atl_not"; break;
                case TOK_MINUS: fn = "atl_neg"; break;
                case TOK_STAR:  fn = "atl_deref"; break;
                case TOK_TILDE: fn = "atl_bnot"; break;  // 按位取反 ~
                default: break;
            }
            if (fn) {
                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call %s", fn);
                emit("    add rsp, 32");
            } else {
                emit("    xor rax, rax  ; unknown unary %d", op);
            }
            break;
        }
        case AST_MEMBER: {
            // obj.member 作为表达式读取
            SemNode* s = (SemNode*)node->sem;
            if (!s) {
                gen_expr(node->obj, c);
                break;
            }
            // ?. 空安全字段访问：obj 为空则短路返回 空
            if (node->is_null_safe && s->kind == SN_MEM_FIELD) {
                gen_expr(node->obj, c);
                int t_obj = temp_alloc(c);
                emit("    mov [rbp + %d], rax  ; ?. obj", t_obj);
                int l_null = new_label(c);
                int l_end = new_label(c);
                // 空值包括空指针和 ATL_NULL 单例。
                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call atl_is_null");
                emit("    add rsp, 32");
                emit("    test eax, eax");
                emit("    jnz __atl_L%d", l_null);
                if (s->offset >= 0) {
                    emit("    mov rax, [rbp + %d]", t_obj);
                    emit("    mov rax, [rax + 8]   ; inst");
                    emit("    mov rax, [rax + 8]   ; field_vals");
                    emit("    mov rax, [rax + %d]  ; field %s", s->offset * 8, node->member ? node->member : "?");
                } else {
                    int nid = add_strlit(node->member ? node->member : "",
                                         node->member ? strlen(node->member) : 0);
                    emit("    mov rcx, [rbp + %d]", t_obj);
                    emit("    lea rdx, [__atl_str_%d_data]  ; field %s", nid, node->member ? node->member : "?");
                    emit("    sub rsp, 32");
                    emit("    call atl_field_get");
                    emit("    add rsp, 32");
                }
                emit("    jmp __atl_L%d", l_end);
                emit("__atl_L%d:", l_null);
                emit("    sub rsp, 32");
                emit("    call atl_null");
                emit("    add rsp, 32");
                emit("__atl_L%d:", l_end);
                temp_free(c, 1);
                break;
            }
            switch (s->kind) {
                case SN_MEM_ARGC: {
                    // g_argc 是 int(4字节)，只加载低 4 字节，避免带上相邻全局的低 4 字节
                    emit("    movsxd rcx, dword [g_argc]");
                    emit("    sub rsp, 32");
                    emit("    call atl_int");
                    emit("    add rsp, 32");
                    break;
                }
                case SN_MEM_ENUM: {
                    // 枚举成员：返回声明顺序值
                    emit("    mov rcx, %d  ; enum member %s", s->enum_val, node->member ? node->member : "?");
                    emit("    sub rsp, 32");
                    emit("    call atl_int");
                    emit("    add rsp, 32");
                    break;
                }
                case SN_MEM_STRLEN:
                case SN_MEM_LISTLEN: {
                    gen_expr(node->obj, c);
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_str_len");
                    emit("    add rsp, 32");
                    break;
                }
                case SN_MEM_FIELD: {
                    // 字段访问
                    if (s->offset >= 0) {
                        // 已知字段索引
                        if (node->obj && node->obj->type == AST_VAR &&
                            ((SemNode*)node->obj->sem) && ((SemNode*)node->obj->sem)->kind == SN_CLASS) {
                            // 类名.字段 不合理（取静态字段）— 简化返回 null
                            emit("    xor rax, rax");
                        } else {
                            gen_expr(node->obj, c);
                            emit("    mov rax, [rax + 8]   ; inst");
                            emit("    mov rax, [rax + 8]   ; field_vals");
                            emit("    mov rax, [rax + %d]  ; field %s", s->offset * 8, node->member);
                        }
                    } else {
                        // 动态字段访问（对象类型未知）：atl_field_get(obj, "字段名")
                        gen_expr(node->obj, c);
                        int t_obj = temp_alloc(c);
                        emit("    mov [rbp + %d], rax  ; obj", t_obj);
                        int nid = add_strlit(node->member ? node->member : "",
                                             node->member ? strlen(node->member) : 0);
                        emit("    mov rcx, [rbp + %d]", t_obj);
                        emit("    lea rdx, [__atl_str_%d_data]  ; field %s", nid, node->member ? node->member : "?");
                        emit("    sub rsp, 32");
                        emit("    call atl_field_get");
                        emit("    add rsp, 32");
                        temp_free(c, 1);
                    }
                    break;
                }
                case SN_MEM_STATIC_FIELD: {
                    // 类名.静态字段 → 独立全局槽 __atl_static_<clsid>_<idx>
                    emit("    mov rax, [__atl_static_%d_%d]  ; static field %s", s->cls->id, s->offset, node->member ? node->member : "?");
                    break;
                }
                case SN_GLOBAL: {
                    // 包内全局变量: 包名.变量（语义层已解析为 SN_GLOBAL）
                    emit("    mov rax, [%s]  ; pkg global %s", global_label(s->offset), node->member ? node->member : "?");
                    break;
                }
                default:
                    gen_expr(node->obj, c);
                    break;
            }
            break;
        }
        case AST_INDEX: {
            // 参数[下标] → g_argv[下标]
            if (node->obj && node->obj->type == AST_VAR && node->obj->sval &&
                strcmp(node->obj->sval, "参数") == 0) {
                gen_expr(node->index, c);
                emit("    mov rax, [rax + 8]   ; index (int)");
                emit("    mov rcx, rax");
                // 边界检查：0 <= i < argc，越界返回空值（与 atl_list_get 越界语义一致）
                int l_out = new_label(c);
                int l_ok = new_label(c);
                int l_end = new_label(c);
                emit("    movsxd rdx, dword [g_argc]  ; argc");
                emit("    test rcx, rcx");
                emit("    js __atl_L%d", l_out);
                emit("    cmp rcx, rdx");
                emit("    jl __atl_L%d", l_ok);
                emit("__atl_L%d:", l_out);
                emit("    xor rcx, rcx");
                emit("    sub rsp, 32");
                emit("    call atl_null");
                emit("    add rsp, 32");
                emit("    jmp __atl_L%d", l_end);
                emit("__atl_L%d:", l_ok);
                emit("    mov rax, [g_argv]");
                emit("    mov rax, [rax + rcx*8]  ; argv[i]");
                // 包装成字符串 AtlObj*
                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call atl_str");
                emit("    add rsp, 32");
                emit("__atl_L%d:", l_end);
                break;
            }
            // a[i] → atl_list_get(a, i)
            gen_expr(node->obj, c);
            int t_obj = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_obj);
            gen_expr(node->index, c);
            emit("    mov rdx, rax");
            emit("    mov rcx, [rbp + %d]", t_obj);
            temp_free(c, 1);
            emit("    sub rsp, 32");
            emit("    call atl_list_get");
            emit("    add rsp, 32");
            break;
        }
        case AST_CALL:
        case AST_METHODCALL:
        case AST_HOOKCALL:
            // T_INT 函数 raw 返回 → 装箱维持 AtlObj* 契约
            gen_call(node, c);
            if (node->sem && ((SemNode*)node->sem)->type_kind == T_INT) {
                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call atl_int");
                emit("    add rsp, 32");
            }
            break;
        case AST_MODCALL:
            // 模块调用(C 运行时函数)仍装箱返回
            gen_call(node, c);
            // 包内引子回退(sem=SN_FUNC)且 T_INT → raw 返回, 装箱维持 AtlObj* 契约
            if (node->sem && ((SemNode*)node->sem)->kind == SN_FUNC &&
                ((SemNode*)node->sem)->type_kind == T_INT) {
                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call atl_int");
                emit("    add rsp, 32");
            }
            break;
        case AST_LIST_LIT:
        case AST_DICT_LIT: {
            // 构造列表
            emit("    sub rsp, 32");
            emit("    call atl_list_new");
            emit("    add rsp, 32");
            int t_list = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_list);
            for (size_t i = 0; i < node->children.len; i++) {
                AstNode* el = (AstNode*)node->children.data[i];
                gen_expr(el, c);
                emit("    mov rdx, rax");
                emit("    mov rcx, [rbp + %d]", t_list);
                emit("    sub rsp, 32");
                emit("    call atl_list_add");
                emit("    add rsp, 32");
            }
            emit("    mov rax, [rbp + %d]", t_list);
            temp_free(c, 1);
            break;
        }
        case AST_NEW: {
            SemNode* s = (SemNode*)node->sem;
            if (s && s->cls) {
                // 类名作为字符串字面量
                int id = add_strlit(s->cls->name, strlen(s->cls->name));
                emit("    lea rcx, [__atl_str_%d_data]", id);
                emit("    mov rdx, %d", s->cls->nfields);
                emit("    sub rsp, 32");
                emit("    call atl_instance_new");
                emit("    add rsp, 32");
                // 保存实例到临时槽
                int t = temp_alloc(c);
                emit("    mov [rbp + %d], rax  ; save instance", t);
                // 字段初始化器（类体里的 设 x=expr 声明）：创建后、构造函数前求值写入
                for (size_t fi_i = 0; fi_i < g_field_inits.len; fi_i++) {
                    FieldInitEntry* fe = (FieldInitEntry*)g_field_inits.data[fi_i];
                    if (!fe || !fe->init || strcmp(fe->cls, s->cls->name) != 0) continue;
                    int fi = sem_find_field(s->cls, fe->field);
                    if (fi < 0) continue;
                    gen_expr(fe->init, c);
                    emit("    mov rdx, rax  ; init val");
                    emit("    mov rax, [rbp + %d]  ; this", t);
                    emit("    mov rax, [rax + 8]   ; inst");
                    emit("    mov rax, [rax + 8]   ; field_vals");
                    emit("    mov [rax + %d], rdx  ; field %s (init)", fi * 8, fe->field);
                }
                if (s->target_id) {
                    int nargs = (int)node->new_args.len;
                    // 先求值参数到临时槽（避免 gen_expr 覆盖 RCX/RDX 等寄存器）
                    int* slots = (int*)atl_alloc(sizeof(int) * (nargs + 1));
                    for (int i = 0; i < nargs; i++) {
                        gen_expr((AstNode*)node->new_args.data[i], c);
                        slots[i] = temp_alloc(c);
                        emit("    mov [rbp + %d], rax  ; ctor arg%d", slots[i], i);
                    }
                    // this 在 RCX
                    emit("    mov rcx, [rbp + %d]  ; this", t);
                    // 前 3 个参数到 RDX/R8/R9
                    const char* regs[] = {"rdx", "r8", "r9"};
                    for (int i = 0; i < nargs && i < 3; i++) {
                        emit("    mov %s, [rbp + %d]  ; arg%d", regs[i], slots[i], i+1);
                    }
                    // 栈参数（第 4 个起）+ shadow space 32
                    int stack_args = nargs > 3 ? nargs - 3 : 0;
                    int stack_bytes = stack_args * 8;
                    int total = 32 + stack_bytes;
                    if (total % 16 != 0) total = (total + 15) & ~15;
                    emit("    sub rsp, %d", total);
                    for (int i = 3; i < nargs; i++) {
                        emit("    mov rax, [rbp + %d]", slots[i]);
                        emit("    mov [rsp + %d], rax", 32 + (i - 3) * 8);
                    }
                    emit("    call %s", method_label_by_id(s->target_id));
                    emit("    add rsp, %d", total);
                    free(slots);
                    temp_free(c, nargs);
                }
                emit("    mov rax, [rbp + %d]  ; restore instance", t);
                temp_free(c, 1);
            } else {
                emit("    xor rax, rax  ; new unknown class");
            }
            break;
        }
        case AST_REF:
            gen_expr(node->operand, c);
            // operand 的值就是被引用的对象，但 & 在 unary 处理
            break;
        case AST_DEREF:
            gen_expr(node->operand, c);
            break;
        case AST_RANGE:
            // a~b 范围表达式：求 lhs 后忽略（用于文件读取的行范围）
            gen_expr(node->lhs, c);
            break;
        case AST_FUNC: {
            // 匿名函数：包装成 ATL_FUNC
            SemNode* s = (SemNode*)node->sem;
            if (s && s->target_id) {
                emit("    lea rcx, [__atl_lambda_%d]", s->target_id);
                int id = add_strlit("<lambda>", 8);
                emit("    lea rdx, [__atl_str_%d_data]", id);
                emit("    sub rsp, 32");
                emit("    call atl_func_wrap");
                emit("    add rsp, 32");
            } else {
                emit("    xor rax, rax  ; lambda no id");
            }
            break;
        }
        case AST_INPUT: {
            // 输入(prompt) -> 返回值（不存到 target）
            if (node->in_prompt) {
                gen_expr(node->in_prompt, c);
                emit("    mov rcx, rax");
            } else {
                emit("    xor rcx, rcx");
            }
            emit("    sub rsp, 32");
            emit("    call atl_input");
            emit("    add rsp, 32");
            break;
        }
        case AST_SHOW: {
            // 显示<<...<<end 作为表达式（返回输入字符串或 null）
            gen_show_node(node, c);
            break;
        }
        // AUI 重构:新节点类型的代码生成
        case AST_PAIR: {
            // 尺寸对 (宽:高):简化为返回左值到 rax
            gen_expr(node->pair_left, c);
            break;
        }
        case AST_COLOR_SUFFIX: {
            // 颜色后缀:把 颜色/填充/透明度/命名属性 作为额外参数附加到 base_expr(AST_MODCALL)的 args 末尾
            // 仅在显式给出透明度或命名属性时发生, 现有 [红]/[红*] 调用点参数个数完全不变。
            AstNode* base = node->base_expr;
            if (base && base->type == AST_MODCALL) {
                // 临时附加到 base->args 末尾
                size_t orig_len = base->args.len;
                vec_push(&base->args, node->color_expr);
                AstNode* fill_node = ast_literal_int(node->is_filled, node->line, node->col);
                vec_push(&base->args, fill_node);
                int has_extra = (node->alpha_expr != NULL) || (node->named_args.len > 0);
                if (has_extra) {
                    vec_push(&base->args, node->alpha_expr ? node->alpha_expr
                                                           : ast_literal_float(1.0, node->line, node->col));
                    for (size_t i = 0; i < node->named_args.len; i++) {
                        AstNode* na = (AstNode*)node->named_args.data[i];
                        // 每命名属性 2 参: 属性名字符串, 属性值表达式
                        AstNode* nm = ast_literal_str(na->sval, na->line, na->col);
                        vec_push(&base->args, nm);
                        vec_push(&base->args, na->lhs);
                    }
                }
                gen_expr(base, c);
                // 恢复 args 长度,避免影响后续遍历
                base->args.len = orig_len;
            } else {
                // 非 modcall 基础表达式:仅求值 base
                gen_expr(base, c);
            }
            break;
        }
        case AST_BUTTON_SUFFIX: {
            AstNode* base = node->base_expr;
            if (!base || base->type != AST_MODCALL) { gen_expr(base, c); break; }
            
            SemNode* s = (SemNode*)base->sem;
            int n_args = (int)base->args.len;
            int n_second = (int)base->second_args.len;
            
            // 先求值所有参数到临时槽
            int* slots = (int*)atl_alloc(sizeof(int) * (n_args + n_second + 1));
            int sp = 0;
            for (int i = 0; i < n_second; i++) {
                gen_expr((AstNode*)base->second_args.data[i], c);
                slots[sp] = temp_alloc(c);
                emit("    mov [rbp + %d], rax", slots[sp]);
                sp++;
            }
            for (int i = 0; i < n_args; i++) {
                gen_expr((AstNode*)base->args.data[i], c);
                slots[sp] = temp_alloc(c);
                emit("    mov [rbp + %d], rax", slots[sp]);
                sp++;
            }
            
            // 生成基础绘制调用
            int total_args = n_args + n_second;
            const char* fn = modcall_fn_name(s->modcall_id);
            if (fn) {
                const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
                int stack_args = total_args > 4 ? total_args - 4 : 0;
                int total = 32 + stack_args * 8;
                if (total % 16 != 0) total = (total + 15) & ~15;
                emit("    sub rsp, %d", total);
                for (int i = 4; i < total_args; i++) {
                    emit("    mov rax, [rbp + %d]", slots[i]);
                    emit("    mov [rsp + %d], rax", 32 + (i - 4) * 8);
                }
                for (int i = 0; i < total_args && i < 4; i++) {
                    emit("    mov %s, [rbp + %d]", regs[i], slots[i]);
                }
                for (int i = total_args; i < 4; i++) {
                    emit("    xor %s, %s", regs[i], regs[i]);
                }
                emit("    call %s", fn);
                emit("    add rsp, %d", total);
            }
            
            // 控件和点击处理器共用编号。
            int btn_id = node->button_id;
            int reg_n_args = 6; // id, x, y, w, h, color (text = NULL)
            int reg_slots[6] = {0};
            // id is literal int
            int id_slot = temp_alloc(c);
            emit("    mov qword [rbp + %d], %d  ; btn id", id_slot, btn_id);
            reg_slots[0] = id_slot;
            // x, y, w, h from the draw args (slots 0..3)
            for (int i = 0; i < n_args && i < 4; i++) {
                reg_slots[i+1] = slots[i];
            }
            // color is the next arg if available - use a literal blue if not
            if (n_args > 4) {
                reg_slots[5] = slots[4];
            } else {
                // fallback color
                int clr_slot = temp_alloc(c);
                emit("    mov qword [rbp + %d], 0  ; btn color fallback", clr_slot);
                reg_slots[5] = clr_slot;
            }
            if (n_args > 5) {
                reg_slots[6 <= 5 ? 6 : 5] = slots[5];
            }
            
            // Generate button reg call
            {
                const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
                int total = 32 + 16; // 6 args: 4 reg + 2 stack
                if (total % 16 != 0) total = (total + 15) & ~15;
                emit("    sub rsp, %d", total);
                // registers
                for (int i = 0; i < reg_n_args && i < 4; i++) {
                    emit("    mov %s, [rbp + %d]", regs[i], reg_slots[i]);
                }
                // stack: text = NULL (last arg)
                emit("    mov qword [rsp + 32], 0  ; text = NULL");
                emit("    call atl_gfx_button_reg");
                emit("    add rsp, %d", total);
            }
            
            for (int i = 0; i < sp; i++) temp_free(c, 1);
            temp_free(c, 1); // id_slot
            if (n_args <= 4) temp_free(c, 1); // color fallback slot
            free(slots);
            break;
        }
        case AST_TRANSFORM: {
            // AUI 重构:>> 兼容两种语义
            int tk = (node->sem) ? ((SemNode*)node->sem)->type_kind : T_UNKNOWN;
            if (tk == T_INT) {
                // 常量折叠:两侧均为整数字面量
                if (node->from_expr && node->from_expr->type == AST_LITERAL && node->from_expr->lit_kind == LIT_INT &&
                    node->to_expr && node->to_expr->type == AST_LITERAL && node->to_expr->lit_kind == LIT_INT) {
                    long long a = node->from_expr->ival;
                    long long b = node->to_expr->ival;
                    long long r = a >> b;
                    emit("    mov rcx, %lld", r);
                    emit("    sub rsp, 32");
                    emit("    call atl_int");
                    emit("    add rsp, 32");
                } else {
                    // 原生位运算 + 装箱
                    gen_int_transform_shr(node, c);  // RAX = raw long long
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_int");
                    emit("    add rsp, 32");
                }
            } else {
                // 变换语义:返回 to_expr 的值
                gen_expr(node->to_expr, c);
            }
            break;
        }
        default:
            emit("    xor rax, rax  ; unhandled expr %d", node->type);
            break;
    }
}

// 赋值写回：lhs 已被 sem 解析，值在 RAX
static void gen_store(AstNode* lhs, Ctx* c) {
    if (!lhs) return;
    if (lhs->type == AST_VAR) {
        SemNode* s = (SemNode*)lhs->sem;
        if (!s) { emit("    ; store: no sem"); return; }
        switch (s->kind) {
            case SN_LOCAL:
                if (s->type_kind == T_INT) {
                    // T_INT 局部：调用 atl_toint 安全转换为ATL_INT（处理float/bool/string等），再unbox
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_toint");
                    emit("    add rsp, 32");
                    emit("    mov rax, [rax + 8]  ; unbox int for store");
                    emit("    mov [rbp + %d], rax  ; %s (int)", s->offset, lhs->sval);
                } else if (s->type_kind == T_FLOAT) {
                    // T_FLOAT 局部槽存 raw double；装箱对象 → atl_tofloat 安全转换 → 解箱
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_tofloat");
                    emit("    add rsp, 32");
                    emit("    movq xmm0, [rax + 8]  ; unbox double for store");
                    emit("    movsd [rbp + %d], xmm0  ; %s (float)", s->offset, lhs->sval);
                } else {
                    emit("    mov [rbp + %d], rax  ; %s", s->offset, lhs->sval);
                }
                break;
            case SN_FIELD: {
                int off = c->this_offset;
                emit("    mov rdx, rax  ; save val");
                emit("    mov rax, [rbp + %d]  ; this", off);
                emit("    mov rax, [rax + 8]   ; inst");
                emit("    mov rax, [rax + 8]   ; field_vals");
                emit("    mov [rax + %d], rdx  ; field %s", s->offset * 8, lhs->sval);
                break;
            }
            case SN_GLOBAL:
                emit("    mov [%s], rax  ; %s", global_label(s->offset), lhs->sval);
                break;
            default:
                emit("    ; store: unhandled kind %d", s->kind);
                break;
        }
        return;
    }
    if (lhs->type == AST_INDEX) {
        // a[i] = val（值在 rax）
        // 求值 a → t_obj；求值 i → t_idx；调 atl_list_set(a, i, val)
        int t_val = temp_alloc(c);
        emit("    mov [rbp + %d], rax", t_val);
        gen_expr(lhs->obj, c);
        int t_obj = temp_alloc(c);
        emit("    mov [rbp + %d], rax", t_obj);
        gen_expr(lhs->index, c);
        int t_idx = temp_alloc(c);
        emit("    mov [rbp + %d], rax", t_idx);
        emit("    mov r9, [rbp + %d]  ; val", t_val);
        emit("    mov r8, [rbp + %d]  ; idx", t_idx);
        emit("    mov rdx, [rbp + %d] ; obj", t_obj);
        emit("    mov rcx, rdx");
        emit("    mov rdx, r8");
        emit("    mov r8, r9");
        temp_free(c, 3);
        emit("    sub rsp, 32");
        emit("    call atl_list_set");
        emit("    add rsp, 32");
        return;
    }
    if (lhs->type == AST_MEMBER) {
        // obj.field = val（值在 rax）
        SemNode* s = (SemNode*)lhs->sem;
        if (s && s->kind == SN_MEM_FIELD && s->offset >= 0) {
            int t_val = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_val);
            gen_expr(lhs->obj, c);
            emit("    mov rdx, [rbp + %d]  ; val", t_val);
            emit("    mov rax, [rax + 8]   ; inst");
            emit("    mov rax, [rax + 8]   ; field_vals");
            emit("    mov [rax + %d], rdx  ; field %s", s->offset * 8, lhs->member);
            temp_free(c, 1);
        } else if (s && s->kind == SN_MEM_FIELD && s->offset < 0) {
            // 动态字段写（对象类型未知）：atl_field_set(obj, "字段名", val)
            int t_val = temp_alloc(c);
            emit("    mov [rbp + %d], rax  ; val", t_val);
            gen_expr(lhs->obj, c);
            int t_obj = temp_alloc(c);
            emit("    mov [rbp + %d], rax  ; obj", t_obj);
            int nid = add_strlit(lhs->member ? lhs->member : "",
                                 lhs->member ? strlen(lhs->member) : 0);
            emit("    mov rcx, [rbp + %d]  ; obj", t_obj);
            emit("    lea rdx, [__atl_str_%d_data]  ; field %s", nid, lhs->member ? lhs->member : "?");
            emit("    mov r8, [rbp + %d]  ; val", t_val);
            emit("    sub rsp, 32");
            emit("    call atl_field_set");
            emit("    add rsp, 32");
            temp_free(c, 2);
        } else if (s && s->kind == SN_MEM_STATIC_FIELD) {
            // 类名.静态字段 = val → 写全局槽
            emit("    mov [__atl_static_%d_%d], rax  ; static field %s", s->cls->id, s->offset, lhs->member ? lhs->member : "?");
        } else if (s && s->kind == SN_GLOBAL) {
            // 包内全局变量: 包名.变量 = val → 写全局槽
            emit("    mov [%s], rax  ; pkg global %s", global_label(s->offset), lhs->member ? lhs->member : "?");
        } else {
            emit("    ; store member: unhandled");
        }
        return;
    }
    emit("    ; store: unhandled lhs %d", lhs->type);
}

// 准备一次调用：参数已求值到临时槽，生成 call + 返回值在 RAX
// n_args: 实参数量
// is_method: 是否有 this（this 在 args[0]）
// target_label: 调用目标标号
// arg_slots[]: 临时槽 offset 数组
static void gen_call_seq(Ctx* c, const char* target_label, int n_args, int* arg_slots, int is_method) {
    // Windows x64: 前 4 参数 RCX/RDX/R8/R9，剩余入栈
    // shadow space 32 字节
    int stack_args = n_args > 4 ? n_args - 4 : 0;
    int stack_bytes = stack_args * 8;
    int total = 32 + stack_bytes;
    // 16 对齐
    if (total % 16 != 0) total = (total + 15) & ~15;
    emit("    sub rsp, %d", total);
    // 栈参数（从第 5 个开始）
    for (int i = 4; i < n_args; i++) {
        emit("    mov rax, [rbp + %d]", arg_slots[i]);
        emit("    mov [rsp + %d], rax", 32 + (i - 4) * 8);
    }
    // 前 4 个参数
    const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
    for (int i = 0; i < n_args && i < 4; i++) {
        emit("    mov %s, [rbp + %d]", regs[i], arg_slots[i]);
    }
    (void)is_method;
    emit("    call %s", target_label);
    emit("    add rsp, %d", total);
}

// 通过 target_id 查找 SemMethod（用于获取参数类型信息）
static SemMethod* find_target_method_by_id(int target_id) {
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        for (size_t j = 0; j < cls->methods.len; j++) {
            SemMethod* m = (SemMethod*)cls->methods.data[j];
            if (m->id == target_id) return m;
        }
    }
    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        if (m->id == target_id) return m;
    }
    for (size_t i = 0; i < g_sem_hooks.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
        if (m->id == target_id) return m;
    }
    return NULL;
}

// 前置：sem->fast_call=1（语义侧已证明 callee 闭合、实参严格 INT、返回 raw）。
static void gen_fast_call(AstNode* node, Ctx* c) {
    SemNode* s = (SemNode*)node->sem;
    SemMethod* callee = find_target_method_by_id(s->target_id);
    if (!callee || !callee->sem_func) {
        emit("    xor rax, rax  ; fast call target missing");
        return;
    }
    int n = (int)node->args.len;
    int* slots = (int*)atl_alloc(sizeof(int) * (n + 1));
    for (int i = 0; i < n; i++) {
        gen_int_value((AstNode*)node->args.data[i], c);   // 求值为 raw
        slots[i] = temp_alloc(c);
        emit("    mov [rbp + %d], rax  ; fast arg %d", slots[i], i);
    }
    if (callee->kind == 0) {
        // 方法快 ABI：rcx=this（透传），形参 rdx/r8/r9/r10
        if (c->is_method && c->this_offset != 0)
            emit("    mov rcx, [rbp + %d]  ; this (fast passthrough)", c->this_offset);
        else
            emit("    xor rcx, rcx  ; fast this = 0");
        const char* regs[4] = { "rdx", "r8", "r9", "r10" };
        for (int i = 0; i < n && i < 4; i++)
            emit("    mov %s, [rbp + %d]", regs[i], slots[i]);
    } else {
        const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
        for (int i = 0; i < n && i < 4; i++)
            emit("    mov %s, [rbp + %d]", regs[i], slots[i]);
    }
    emit("    sub rsp, 32");
    emit("    call %s", method_label_fast(callee));
    emit("    add rsp, 32");
    for (int i = 0; i < n; i++) temp_free(c, 1);
    free(slots);
}

static void gen_otc_call(AstNode* node, Ctx* c) {
    SemNode* s = (SemNode*)node->sem;
    SemMethod* callee = find_target_method_by_id(s->target_id);
    if (!callee || !callee->sem_func) {
        emit("    xor rax, rax  ; otc target missing");
        return;
    }
    int n = (int)node->args.len;
    int* slots = (int*)atl_alloc(sizeof(int) * (n + 1));
    for (int i = 0; i < n; i++) {
        gen_expr((AstNode*)node->args.data[i], c);   // 动态 ABI：盒对象
        slots[i] = temp_alloc(c);
        emit("    mov [rbp + %d], rax  ; otc arg %d", slots[i], i);
    }
    // 槽只定义一次：动态入口先发；若同一函数还有 __fast 第二份发射，快入口只引用。
    if (!c->raw_mode) {
        emit("section .data");
        emit("global __otc_%d", s->otc_id);
        emit("__otc_%d: dq 0, 0  ; RAI belief: state(0/2/-1), target", s->otc_id);
        emit("section .text");
    }

    int l_miss = new_label(c);
    int l_fast = new_label(c);
    int l_dyn = new_label(c);
    int l_done = new_label(c);

    emit("    cmp dword [__otc_%d], -1", s->otc_id);
    emit("    je __atl_L%d", l_dyn);
    for (int i = 0; i < n; i++) {
        emit("    mov rax, [rbp + %d]", slots[i]);
        emit("    cmp dword [rax], 2  ; ATL_INT?");
        emit("    jne __atl_L%d", l_miss);
    }
    // 单态热：直接快路径，不再进学习器；冷（0）才学习
    emit("    cmp dword [__otc_%d], 2", s->otc_id);
    emit("    je __atl_L%d", l_fast);
    emit("    lea rcx, [__otc_%d]", s->otc_id);
    emit("    mov edx, 2");
    emit("    lea r8, [%s]", method_label_fast(callee));
    emit("    lea r9, [%s]", method_label(callee));
    emit("    sub rsp, 32");
    emit("    call otc_learn");
    emit("    add rsp, 32");
    emit("    jmp __atl_L%d", l_fast);

    emit("__atl_L%d:", l_miss);
    emit("    lea rcx, [__otc_%d]", s->otc_id);
    emit("    mov edx, -1");
    emit("    lea r8, [%s]", method_label_fast(callee));
    emit("    lea r9, [%s]", method_label(callee));
    emit("    sub rsp, 32");
    emit("    call otc_learn");
    emit("    add rsp, 32");

    emit("__atl_L%d:", l_dyn);
    {
        const char* dregs[4] = { "rcx", "rdx", "r8", "r9" };
        for (int i = 0; i < n; i++) emit("    mov %s, [rbp + %d]", dregs[i], slots[i]);
    }
    emit("    sub rsp, 32");
    emit("    call %s", method_label(callee));
    emit("    add rsp, 32");
    emit("    jmp __atl_L%d", l_done);

    emit("__atl_L%d:", l_fast);
    {
        const char* fregs[4] = { "rcx", "rdx", "r8", "r9" };
        for (int i = 0; i < n; i++) {
            emit("    mov rax, [rbp + %d]", slots[i]);
            emit("    mov %s, [rax + 8]", fregs[i]);
        }
    }
    emit("    sub rsp, 32");
    emit("    call %s", method_label_fast(callee));
    emit("    add rsp, 32");

    emit("__atl_L%d:", l_done);
    for (int i = 0; i < n; i++) temp_free(c, 1);
    free(slots);
}

// 根据 modcall_id 返回对应 C 运行时函数名
static const char* modcall_fn_name(int mc) {
    switch (mc) {
        case MC_MATH_ADD: return "atl_math_add";
        case MC_MATH_SUB: return "atl_math_sub";
        case MC_MATH_MUL: return "atl_math_mul";
        case MC_MATH_DIV: return "atl_math_div";
        case MC_MATH_ABS: return "atl_math_abs";
        case MC_MATH_FLOOR: return "atl_math_floor";
        case MC_MATH_MOD: return "atl_math_mod";
        case MC_MATH_AVG: return "atl_math_avg";
        case MC_MATH_MAX: return "atl_math_max";
        case MC_MATH_MIN: return "atl_math_min";
        case MC_NET_GET: return "atl_net_get";
        case MC_NET_POST: return "atl_net_post";
        case MC_NET_RESOLVE: return "atl_net_resolve";
        case MC_NET_PING: return "atl_net_ping";
        case MC_NET_ALIVE: return "atl_net_alive";
        case MC_PROC_CREATE: return "atl_proc_create";
        case MC_PROC_WAIT: return "atl_proc_wait";
        case MC_PROC_JOIN: return "atl_proc_join";
        case MC_SYNC_LOCK_CREATE: return "atl_sync_lock_create";
        case MC_SYNC_LOCK: return "atl_sync_lock";
        case MC_SYNC_UNLOCK: return "atl_sync_unlock";
        case MC_ATOMIC_INC: return "atl_atomic_inc";
        case MC_ATOMIC_DEC: return "atl_atomic_dec";
        case MC_THREAD_ID: return "atl_thread_id";
        case MC_SB_APPEND: return "atl_sb_append";
        case MC_SB_BUILD: return "atl_sb_build";
        case MC_SB_CLEAR: return "atl_sb_clear";
        case MC_MEM_ALLOC: return "atl_mem_alloc";
        case MC_MEM_FREE: return "atl_mem_free";
        case MC_MEM_REALLOC: return "atl_mem_realloc";
        case MC_MEM_ALLOC_EXEC: return "atl_mem_alloc_exec";
        case MC_MEM_SET_EXEC: return "atl_mem_set_exec";
        case MC_MEM_READBYTE: return "atl_mem_readbyte";
        case MC_MEM_WRITEBYTE: return "atl_mem_writebyte";
        case MC_MEM_EXEC: return "atl_mem_exec";
        case MC_SYS_EXEC: return "atl_sys_exec";
        case MC_SYS_GETFN: return "atl_sys_getfn";
        case MC_SYS_CALL: return "atl_sys_call";
        case MC_SYS_CHDIR: return "atl_chdir";
        case MC_SYS_GETCWD: return "atl_getcwd";
        case MC_JSON_PARSE: return "atl_json_parse";
        case MC_JSON_SER: return "atl_json_serialize";
        case MC_REGEX_MATCH: return "atl_regex_match";
        case MC_FILE_CREATE: return "atl_file_create";
        case MC_FILE_OPEN: return "atl_file_open";
        case MC_FILE_CLOSE: return "atl_file_close";
        case MC_FILE_WRITE: return "atl_file_write";
        case MC_FILE_READ: return "atl_file_read";
        case MC_BIN_WRITE: return "atl_bin_write";
        case MC_BIN_READ: return "atl_bin_read";
        case MC_FILE_LIST_DIR: return "atl_dir_list";
        case MC_FILE_DELETE: return "atl_file_delete";
        case MC_FILE_RMDIR: return "atl_dir_delete";
        case MC_FILE_LOAD_MEM: return "atl_file_load_mem";
        case MC_FILE_SAVE_MEM: return "atl_file_save_mem";
        case MC_NET_GET_FILE: return "atl_net_get_file";
        case MC_STR_FROM_MEM: return "atl_str_from_mem";
        // 图形模块(AUI) - 按 介绍.md 多级点分命名
        case MC_GFX_WIN_OPEN:      return "atl_gfx_win_create";
        case MC_GFX_WIN_CLOSE:     return "atl_gfx_win_close";
        case MC_GFX_WIN_TITLE:     return "atl_gfx_win_title";
        case MC_GFX_WIN_SIZE:      return "atl_gfx_win_size";
        case MC_GFX_WIN_FULLSCREEN:return "atl_gfx_win_fullscreen";
        case MC_GFX_WIN_VSYNC:     return "atl_gfx_win_vsync";
        case MC_GFX_WIN_FPS:       return "atl_gfx_win_fps";
        case MC_GFX_WIN_QUERY:     return "atl_gfx_win_query";
        case MC_GFX_PRESENT:       return "atl_gfx_present";
        case MC_GFX_POLL:          return "atl_gfx_poll";
        case MC_GFX_FB_PIXELS:     return "atl_gfx_fb_pixels";
        case MC_GFX_FB_SIZE:       return "atl_gfx_fb_size";
        case MC_GFX_CLEAR:         return "atl_gfx_clear";
        case MC_GFX_FILL_RECT:     return "atl_gfx_draw_rect";
        case MC_GFX_DRAW_PIXEL:    return "atl_gfx_draw_pixel";
        case MC_GFX_DRAW_LINE:     return "atl_gfx_draw_line";
        case MC_GFX_DRAW_CIRCLE:   return "atl_gfx_draw_circle";
        case MC_GFX_DRAW_TRIANGLE: return "atl_gfx_draw_triangle";
        case MC_GFX_DRAW_POLYGON:  return "atl_gfx_draw_polygon";
        case MC_GFX_DRAW_TEXT:     return "atl_gfx_draw_text";
        case MC_GFX_TEXT_SIZE:     return "atl_gfx_text_size";
        case MC_GFX_LOAD_BMP:      return "atl_gfx_load_bmp";
        case MC_GFX_DRAW_BMP:      return "atl_gfx_draw_bmp";
        case MC_GFX_BEGIN_FRAME:   return "atl_gfx_begin_frame";
        case MC_GFX_END_FRAME:     return "atl_gfx_end_frame";
        case MC_GFX_SET_CURRENT:  return "atl_gfx_set_current";
        case MC_GFX_BUTTON_REG:   return "atl_gfx_button_reg";
        case MC_GFX_BUTTON_RENDER:return "atl_gfx_button_render";
        case MC_GFX_BUTTON_HANDLE:return "atl_gfx_button_handle";
        case MC_MOD_IMPORT:       return "atl_module_import";  // 声明性导入，运行期 no-op
        // GPU 渲染后端: GL 模块
        case MC_GL_WIN_CREATE:   return "atl_gl_window_create";
        case MC_GL_WIN_CLOSE:    return "atl_gl_window_close";
        case MC_GL_WIN_SHOW:     return "atl_gl_window_show";
        case MC_GL_WIN_TITLE:    return "atl_gl_window_title";
        case MC_GL_PRESENT:      return "atl_gl_present";
        case MC_GL_CLEAR:        return "atl_gl_clear";
        case MC_GL_POLL:         return "atl_gl_poll";
        case MC_GL_VERSION:      return "atl_gl_version";
        case MC_GL_RENDERER:     return "atl_gl_renderer";
        case MC_GL_GETPROC:      return "atl_gl_getproc";
        case MC_GL_CALL:         return "atl_gl_call";
        case MC_GL_CALL_RAW:     return "atl_gl_call_raw";
        case MC_GL_BEGIN:        return "atl_gl_begin";
        case MC_GL_END:          return "atl_gl_end";
        case MC_GL_VERTEX:       return "atl_gl_vertex";
        case MC_GL_COLOR:        return "atl_gl_color";
        case MC_GL_MATRIX_MODE:  return "atl_gl_matrix_mode";
        case MC_GL_LOAD_IDENTITY:return "atl_gl_load_identity";
        case MC_GL_ORTHO:        return "atl_gl_ortho";
        case MC_GL_ROTATE:       return "atl_gl_rotate";
        case MC_GL_TRANSLATE:    return "atl_gl_translate";
        case MC_GL_SCALE:        return "atl_gl_scale";
        case MC_GL_DRAW_ARRAYS:  return "atl_gl_draw_arrays";
        // 新一代 AUI 基础: 文本绘制 / 设置当前 / 垂直同步
        case MC_GL_TEXT_DRAW:    return "atl_gl_text_draw";
        case MC_GL_SET_CURRENT:  return "atl_gl_set_current";
        case MC_GL_SET_VSYNC:    return "atl_gl_set_vsync";
    case MC_GL_PRESENT_GDI: return "atl_gl_present_gdi";
        case MC_GL_WIN_SIZE:       return "atl_gl_window_size";
        case MC_GL_MSG_PUMP:       return "atl_gl_msg_pump";
        case MC_GL_EVENT_TAKE:     return "atl_gl_event_take";
        case MC_STR_CONTAINS:      return "atl_contains";
        // 输入状态查询: 输入.* 模块
        case MC_INPUT_KEY_DOWN:    return "atl_input_key_down";
        case MC_INPUT_KEY_PRESSED:  return "atl_input_key_pressed";
        case MC_INPUT_MOUSE_POS:    return "atl_input_mouse_pos";
        case MC_INPUT_MOUSE_BUTTON: return "atl_input_mouse_button";
        case MC_INPUT_SYNC:         return "atl_input_sync";
        // GPU 内存助手(GL/VK 共用)
        case MC_GPU_MEM_WRITE:   return "atl_gpu_mem_write";
        case MC_GPU_MEM_READ:    return "atl_gpu_mem_read";
        case MC_GPU_MEM_ZERO:    return "atl_gpu_mem_zero";
        case MC_GPU_MEM_WRITEF:  return "atl_gpu_mem_writef";
        case MC_GPU_MEM_PUTS:    return "atl_gpu_mem_puts";
        // GPU 渲染后端: VK 模块
        case MC_VK_LOAD:         return "atl_vk_load";
        case MC_VK_VERSION:      return "atl_vk_version";
        case MC_VK_GETPROC:      return "atl_vk_getproc";
        case MC_VK_GETPROC_LDR:  return "atl_vk_getproc_ldr";
        case MC_VK_MODULE_HANDLE:return "atl_vk_module_handle";
        case MC_VK_CALL:         return "atl_vk_call";
        case MC_VK_CALL_RAW:     return "atl_vk_call_raw";
        case MC_VK_CALL_ADDR:    return "atl_vk_call_addr";
        case MC_VK_WIN_CREATE:   return "atl_vk_window_create";
        case MC_VK_WIN_CLOSE:    return "atl_vk_window_close";
        case MC_VK_WIN_SHOW:     return "atl_vk_window_show";
        case MC_VK_POLL:         return "atl_vk_poll";
        default: return NULL;
    }
}

// 函数/方法/引子/模块调用
static void gen_call(AstNode* node, Ctx* c) {
    SemNode* s = (SemNode*)node->sem;
    int n_args = (int)node->args.len;

    if (s && s->fast_call) {
        gen_fast_call(node, c);
        return;
    }
    if (s && s->otc_id) {
        gen_otc_call(node, c);
        return;
    }

    if (node->type == AST_HOOKCALL) {
        if (s && s->kind == SN_MODCALL && s->modcall_id != 0) {
            int is_list_arg = (s->modcall_id == MC_MATH_AVG || s->modcall_id == MC_MATH_MAX || s->modcall_id == MC_MATH_MIN);
            int* slots = (int*)atl_alloc(sizeof(int) * (n_args + 1));
            for (int i = 0; i < n_args; i++) {
                gen_expr((AstNode*)node->args.data[i], c);
                slots[i] = temp_alloc(c);
                emit("    mov [rbp + %d], rax", slots[i]);
            }
            const char* fn = modcall_fn_name(s->modcall_id);
            if (fn) {
                if (is_list_arg) {
                    emit("    sub rsp, 32");
                    emit("    call atl_list_new");
                    emit("    add rsp, 32");
                    int t_list = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", t_list);
                    for (int i = 0; i < n_args; i++) {
                        emit("    mov rdx, [rbp + %d]", slots[i]);
                        emit("    mov rcx, [rbp + %d]", t_list);
                        emit("    sub rsp, 32");
                        emit("    call atl_list_add");
                        emit("    add rsp, 32");
                    }
                    emit("    mov rcx, [rbp + %d]", t_list);
                    temp_free(c, 1);
                    emit("    sub rsp, 32");
                    emit("    call %s", fn);
                    emit("    add rsp, 32");
                } else {
                    const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
                    int stack_args = n_args > 4 ? n_args - 4 : 0;
                    int total = 32 + stack_args * 8;
                    if (total % 16 != 0) total = (total + 15) & ~15;
                    emit("    sub rsp, %d", total);
                    for (int i = 4; i < n_args; i++) {
                        emit("    mov rax, [rbp + %d]", slots[i]);
                        emit("    mov [rsp + %d], rax", 32 + (i - 4) * 8);
                    }
                    for (int i = 0; i < n_args && i < 4; i++) {
                        emit("    mov %s, [rbp + %d]", regs[i], slots[i]);
                    }
                    for (int i = n_args; i < 4; i++) {
                        emit("    xor %s, %s  ; unused arg = NULL", regs[i], regs[i]);
                    }
                    emit("    call %s", fn);
                    emit("    add rsp, %d", total);
                }
            } else {
                warn_at(node->line, node->col, "内置模块调用未实现「%s.%s」(id=%d)，返回空",
                        node->mod_name ? node->mod_name : "?",
                        node->method_name ? node->method_name : "?", s->modcall_id);
                emit("    xor rax, rax  ; builtin modcall not implemented: %d", s->modcall_id);
            }
            for (int i = 0; i < n_args; i++) temp_free(c, 1);
            free(slots);
            return;
        }
        // 用户引子调用
        SemMethod* h = NULL;
        for (size_t i = 0; i < g_sem_hooks.len; i++) {
            SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
            if (m->name && strcmp(m->name, node->method_name) == 0) { h = m; break; }
        }
        if (!h) {
            warn_at(node->line, node->col, "引子未定义: 引用.%s，调用返回空",
                    node->method_name ? node->method_name : "?");
            emit("    xor rax, rax  ; hook not found");
            return;
        }
        // 求值参数（检查 T_INT 参数走快路径）
        SemFunc* hsf = h->sem_func;
        int* slots = (int*)atl_alloc(sizeof(int) * (n_args + 1));
        for (int i = 0; i < n_args; i++) {
            int param_kind = T_UNKNOWN;
            if (hsf && i < hsf->nparams && i < (int)hsf->locals.len) {
                SemLocal* pl = (SemLocal*)hsf->locals.data[i];
                param_kind = pl->type_kind;
            }
            AstNode* arg = (AstNode*)node->args.data[i];
            // 字符串形参 + 未定义裸标识符 → 字符串字面量(无引号约定, 65 拼接三)
            if (param_kind == T_STR && arg->type == AST_VAR && arg->sval &&
                arg->sem && ((SemNode*)arg->sem)->kind == SN_GLOBAL &&
                ((SemNode*)arg->sem)->offset == 0) {
                int sid = add_strlit(arg->sval, strlen(arg->sval));
                emit("    lea rax, [__atl_str_%d]  ; hook 字符串参数(裸标识符)", sid);
            } else if (param_kind == T_INT) {
                gen_int_value(arg, c);
            } else {
                gen_expr(arg, c);
            }
            slots[i] = temp_alloc(c);
            emit("    mov [rbp + %d], rax", slots[i]);
        }
        gen_call_seq(c, method_label(h), n_args, slots, 0);
        free(slots);
        return;
    }

    // 监听形态三/包内引子回退: 语义层把命中 __输入处理/包引子的 MODCALL 节点 sem
    if (node->type == AST_MODCALL && (!s || s->kind == SN_MODCALL)) {
        // 模块调用 网络.获取(...) 等
        if (!s) { emit("    xor rax, rax  ; modcall no sem"); return; }
        // AUI 重构:合并 args 和 second_args 作为完整参数列表
        // 例如 图形.窗口.大小(1024:768)(2000) → atl_gfx_win_size(2000, 1024, 768)
        int n_second = (int)node->second_args.len;
        // 块内绘图命令自动插入 id=0(用 g_current_window)
        // 介绍.md 示例:图形.窗口.创建(800:600,"标题"){ 图形.绘制.像素(23,54:10)[红]; }
        // 块内不写窗口 ID,系统自动使用当前窗口
        int need_implicit_id = 0;
        if (c->in_gfx_block && n_second == 0) {
            switch (s->modcall_id) {
                case MC_GFX_DRAW_PIXEL: case MC_GFX_FILL_RECT:
                case MC_GFX_DRAW_LINE:  case MC_GFX_DRAW_CIRCLE:
                case MC_GFX_DRAW_TRIANGLE: case MC_GFX_DRAW_TEXT:
                case MC_GFX_CLEAR: case MC_GFX_PRESENT:
                case MC_GFX_BEGIN_FRAME: case MC_GFX_END_FRAME:
                    need_implicit_id = 1;
                    break;
                default: break;
            }
        }
        int total_n_args = n_args + n_second + (need_implicit_id ? 1 : 0);
        // 求值参数:second_args 在前,然后(可选)隐式 id=0,最后主参数
        int* slots = (int*)atl_alloc(sizeof(int) * (total_n_args + 1));
        int slot_pos = 0;
        // 先求值 second_args(窗口 ID 等上下文参数)
        for (int i = 0; i < n_second; i++) {
            gen_expr((AstNode*)node->second_args.data[i], c);
            slots[slot_pos] = temp_alloc(c);
            emit("    mov [rbp + %d], rax", slots[slot_pos]);
            slot_pos++;
        }
        // 块内绘图命令:自动插入 id=0(表示用 g_current_window)
        if (need_implicit_id) {
            emit("    lea rax, [__atl_int_0]  ; implicit window id = 0 (use current)");
            slots[slot_pos] = temp_alloc(c);
            emit("    mov [rbp + %d], rax", slots[slot_pos]);
            slot_pos++;
        }
        // 再求值主参数
        for (int i = 0; i < n_args; i++) {
            // 原子操作：参数为变量，传变量槽的原始地址（装箱为整数）
            if ((s->modcall_id == MC_ATOMIC_INC || s->modcall_id == MC_ATOMIC_DEC) && i == 0) {
                AstNode* a = (AstNode*)node->args.data[i];
                int is_slot = 0;
                if (a && a->type == AST_VAR && a->sem) {
                    SemNode* as = (SemNode*)a->sem;
                    if (as->kind == SN_LOCAL) {
                        emit("    lea rax, [rbp + %d]  ; atomic slot %s", as->offset, a->sval);
                        is_slot = 1;
                    } else if (as->kind == SN_GLOBAL) {
                        emit("    lea rax, [%s]  ; atomic slot %s", global_label(as->offset), a->sval);
                        is_slot = 1;
                    }
                }
                if (is_slot) {
                    // 装箱地址（运行时按整数取出变量槽指针）
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_int");
                    emit("    add rsp, 32");
                } else {
                    gen_expr(a, c);
                }
            } else {
                gen_expr((AstNode*)node->args.data[i], c);
            }
            slots[slot_pos] = temp_alloc(c);
            emit("    mov [rbp + %d], rax", slots[slot_pos]);
            slot_pos++;
        }
        // 根据 modcall_id 选目标
        const char* fn = modcall_fn_name(s->modcall_id);
        int is_list_arg = (s->modcall_id == MC_MATH_AVG || s->modcall_id == MC_MATH_MAX || s->modcall_id == MC_MATH_MIN);
        int is_proc_create = (s->modcall_id == MC_PROC_CREATE);
        int is_polygon = (s->modcall_id == MC_GFX_DRAW_POLYGON);
        if (fn) {
            if (is_list_arg || is_proc_create || is_polygon) {
                // 打包成列表：数学聚合(全部)/进程.创建(跳过函数名)/多边形(全部坐标)
                emit("    sub rsp, 32");
                emit("    call atl_list_new");
                emit("    add rsp, 32");
                int t_list = temp_alloc(c);
                emit("    mov [rbp + %d], rax", t_list);
                int main_start = slot_pos - n_args;
                int pack_first = is_proc_create ? 1 : 0;
                for (int i = pack_first; i < n_args; i++) {
                    emit("    mov rdx, [rbp + %d]", slots[main_start + i]);
                    emit("    mov rcx, [rbp + %d]", t_list);
                    emit("    sub rsp, 32");
                    emit("    call atl_list_add");
                    emit("    add rsp, 32");
                }
                if (is_proc_create) {
                    // 进程.创建(函数名, 参数列表)
                    emit("    mov rcx, [rbp + %d]  ; fn name", slots[main_start + 0]);
                    emit("    mov rdx, [rbp + %d]  ; args list", t_list);
                } else if (is_polygon) {
                    // 多边形: (id, coords, color=NULL, filled=NULL)
                    // id 已在 slots[0..n_second-1]（或隐式 0）
                    emit("    mov rcx, [rbp + %d]", slots[0]);
                    emit("    mov rdx, [rbp + %d]  ; coords list", t_list);
                    emit("    xor r8, r8  ; color = NULL");
                    emit("    xor r9, r9  ; filled = NULL");
                    emit("    sub rsp, 32");
                    emit("    call %s", fn);
                    emit("    add rsp, 32");
                    for (int i = 0; i < total_n_args; i++) temp_free(c, 1);
                    free(slots);
                    if (node->block_arg) { /* 多边形无块语法 */ }
                    return;
                } else {
                    emit("    mov rcx, [rbp + %d]", t_list);
                }
                temp_free(c, 1);
                emit("    sub rsp, 32");
                emit("    call %s", fn);
                emit("    add rsp, 32");
            } else if (s->modcall_id == MC_SYS_CALL || s->modcall_id == MC_GL_CALL ||
                       s->modcall_id == MC_GL_CALL_RAW || s->modcall_id == MC_VK_CALL ||
                       s->modcall_id == MC_VK_CALL_RAW || s->modcall_id == MC_VK_CALL_ADDR) {
                int want = 7;
                if (s->modcall_id == MC_GL_CALL || s->modcall_id == MC_VK_CALL ||
                    s->modcall_id == MC_VK_CALL_ADDR) want = 13;
                if (s->modcall_id == MC_GL_CALL_RAW || s->modcall_id == MC_VK_CALL_RAW) want = 14;
                int have = total_n_args;
                const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
                int stack_args = want > 4 ? want - 4 : 0;
                int total = 32 + stack_args * 8;
                if (total % 16 != 0) total = (total + 15) & ~15;
                emit("    sub rsp, %d", total);
                for (int i = 4; i < want; i++) {
                    if (i < have) emit("    mov rax, [rbp + %d]", slots[i]);
                    else emit("    xor rax, rax  ; pad arg");
                    emit("    mov [rsp + %d], rax", 32 + (i - 4) * 8);
                }
                for (int i = 0; i < want && i < 4; i++) {
                    if (i < have) emit("    mov %s, [rbp + %d]", regs[i], slots[i]);
                    else emit("    xor %s, %s  ; pad arg", regs[i], regs[i]);
                }
                for (int i = want; i < 4; i++) {
                    emit("    xor %s, %s  ; unused arg = NULL", regs[i], regs[i]);
                }
                emit("    call %s", fn);
                emit("    add rsp, %d", total);
            } else {
                // 简化:参数按位置传,最大 4 个寄存器,其余走栈
                const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
                int stack_args = total_n_args > 4 ? total_n_args - 4 : 0;
                int total = 32 + stack_args * 8;
                if (total % 16 != 0) total = (total + 15) & ~15;
                emit("    sub rsp, %d", total);
                // 栈参数(第5个起)
                for (int i = 4; i < total_n_args; i++) {
                    emit("    mov rax, [rbp + %d]", slots[i]);
                    emit("    mov [rsp + %d], rax", 32 + (i - 4) * 8);
                }
                // 寄存器参数:实际参数
                for (int i = 0; i < total_n_args && i < 4; i++) {
                    emit("    mov %s, [rbp + %d]", regs[i], slots[i]);
                }
                // 未使用的寄存器参数置零(NULL),避免函数读到垃圾值
                for (int i = total_n_args; i < 4; i++) {
                    emit("    xor %s, %s  ; unused arg = NULL", regs[i], regs[i]);
                }
                emit("    call %s", fn);
                emit("    add rsp, %d", total);
            }
        } else {
            warn_at(node->line, node->col, "模块调用未实现「%s.%s」(id=%d)，返回空",
                    node->mod_name ? node->mod_name : "?",
                    node->method_name ? node->method_name : "?", s->modcall_id);
            emit("    xor rax, rax  ; modcall not implemented: %d", s->modcall_id);
        }
        // 释放临时槽(主参数 + 第二参数组)
        for (int i = 0; i < total_n_args; i++) temp_free(c, 1);
        free(slots);
        // {...} 块语法糖:在 modcall 调用后执行块代码
        // 对于 图形.窗口.创建,自动设置当前窗口上下文
        if (node->block_arg) {
            int saved_ret = temp_alloc(c);
            int saved_old = temp_alloc(c);
            emit("    mov [rbp + %d], rax", saved_ret);  // 保存返回值(窗口ID)
            // 调用 atl_gfx_set_current(id) 设置当前窗口,返回旧值
            emit("    mov rcx, rax");
            emit("    sub rsp, 32");
            emit("    call atl_gfx_set_current");
            emit("    add rsp, 32");
            emit("    mov [rbp + %d], rax", saved_old);  // 保存旧当前窗口
            {
                int saved_block_win = g_gfx_block_win_off;
                if (s->modcall_id == MC_GL_WIN_CREATE)
                    g_gfx_block_win_off = saved_ret;
                // 执行块代码(块内绘图命令自动用 g_current_window)
                c->in_gfx_block = 1;
                gen_stmt(node->block_arg, c);
                c->in_gfx_block = 0;
                g_gfx_block_win_off = saved_block_win;
            }
            // 恢复旧当前窗口
            emit("    mov rcx, [rbp + %d]", saved_old);
            emit("    sub rsp, 32");
            emit("    call atl_gfx_set_current");
            emit("    add rsp, 32");
            // 恢复返回值
            emit("    mov rax, [rbp + %d]", saved_ret);
            temp_free(c, 2);
        }
        return;
    }

    // AST_CALL / AST_METHODCALL
    if (!s) { emit("    xor rax, rax  ; call no sem"); return; }

    // 准备参数列表（包括 this 如果是方法）
    int has_this = (s->kind == SN_METHOD);
    int total_args = n_args + (has_this ? 1 : 0);
    int* slots = (int*)atl_alloc(sizeof(int) * (total_args + 1 + 32));
    int slot_idx = 0;

    // 查找目标函数的参数类型（用于 T_INT 快路径）
    SemFunc* target_sf = NULL;
    if (s->kind == SN_METHOD || s->kind == SN_FUNC || s->kind == SN_PKGFUNC) {
        SemMethod* target_m = find_target_method_by_id(s->target_id);
        if (target_m) target_sf = target_m->sem_func;
    }

    // 方法调用：先准备 this
    if (has_this) {
        if (node->type == AST_METHODCALL && node->obj) {
            // 实例方法调用：用 obj 作为 this
            if (node->is_null_safe) {
                int l_skip = new_label(c);
                int l_end = new_label(c);
                gen_expr(node->obj, c);
                slots[slot_idx++] = temp_alloc(c);
                emit("    mov [rbp + %d], rax  ; ?. obj", slots[slot_idx - 1]);
                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call atl_is_null");
                emit("    add rsp, 32");
                emit("    test eax, eax");
                emit("    jnz __atl_L%d", l_skip);
                // 求值实参
                for (int i = 0; i < n_args; i++) {
                    int param_kind = T_UNKNOWN;
                    if (target_sf && i < target_sf->nparams && i < (int)target_sf->locals.len) {
                        SemLocal* pl = (SemLocal*)target_sf->locals.data[i];
                        param_kind = pl->type_kind;
                    }
                    if (param_kind == T_INT) {
                        gen_int_value((AstNode*)node->args.data[i], c);
                    } else {
                        gen_expr((AstNode*)node->args.data[i], c);
                    }
                    slots[slot_idx++] = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", slots[slot_idx - 1]);
                }
                // 解析目标标号（同下方普通路径）
                const char* target = NULL;
                if (s->kind == SN_METHOD || s->kind == SN_FUNC || s->kind == SN_PKGFUNC) {
                    SemMethod* target_m = NULL;
                    for (size_t i = 0; i < g_sem_classes.len; i++) {
                        SemClass* cls = (SemClass*)g_sem_classes.data[i];
                        for (size_t j = 0; j < cls->methods.len; j++) {
                            SemMethod* m = (SemMethod*)cls->methods.data[j];
                            if (m->id == s->target_id) { target_m = m; break; }
                        }
                        if (target_m) break;
                    }
                    if (!target_m) {
                        for (size_t i = 0; i < g_sem_funcs.len; i++) {
                            SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
                            if (m->id == s->target_id) { target_m = m; break; }
                        }
                    }
                    if (!target_m) {
                        for (size_t i = 0; i < g_sem_hooks.len; i++) {
                            SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
                            if (m->id == s->target_id) { target_m = m; break; }
                        }
                    }
                    if (target_m) target = method_label(target_m);
                }
                if (target) {
                    gen_call_seq(c, target, total_args, slots, has_this);
                } else {
                    emit("    xor rax, rax  ; ?. call target not found");
                }
                temp_free(c, total_args);
                emit("    jmp __atl_L%d", l_end);
                emit("__atl_L%d:", l_skip);
                emit("    sub rsp, 32");
                emit("    call atl_null");
                emit("    add rsp, 32");
                emit("__atl_L%d:", l_end);
                free(slots);
                return;
            }
            gen_expr(node->obj, c);
        } else if (c->is_method && c->this_offset != 0) {
            // 类方法内部的无 obj 调用（AST_CALL → SN_METHOD）：用当前 this
            emit("    mov rax, [rbp + %d]  ; this (implicit)", c->this_offset);
        } else if (s->cls) {
            // 静态方法调用：取类单例作为 this
            emit("    mov rax, [%s]  ; this", singleton_label(s->cls));
        } else {
            emit("    xor rax, rax  ; no this");
        }
        slots[slot_idx++] = temp_alloc(c);
        emit("    mov [rbp + %d], rax", slots[slot_idx - 1]);
    }

    // 查找目标函数的参数类型（用于 T_INT 快路径）已在上方提前声明
    // 求值实参
    for (int i = 0; i < n_args; i++) {
        int param_kind = T_UNKNOWN;
        if (target_sf && i < target_sf->nparams && i < (int)target_sf->locals.len) {
            SemLocal* pl = (SemLocal*)target_sf->locals.data[i];
            param_kind = pl->type_kind;
        }
        if (param_kind == T_INT) {
            gen_int_value((AstNode*)node->args.data[i], c);  // raw long long
        } else {
            gen_expr((AstNode*)node->args.data[i], c);  // AtlObj*
        }
        slots[slot_idx++] = temp_alloc(c);
        emit("    mov [rbp + %d], rax", slots[slot_idx - 1]);
    }

    if (s->kind == SN_METHOD || s->kind == SN_FUNC || s->kind == SN_PKGFUNC) {
        SemMethod* dm = NULL;
        for (size_t i = 0; i < g_sem_classes.len; i++) {
            SemClass* cls = (SemClass*)g_sem_classes.data[i];
            for (size_t j = 0; j < cls->methods.len; j++) {
                SemMethod* m = (SemMethod*)cls->methods.data[j];
                if (m->id == s->target_id) { dm = m; break; }
            }
            if (dm) break;
        }
        if (!dm) {
            for (size_t i = 0; i < g_sem_funcs.len; i++) {
                SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
                if (m->id == s->target_id) { dm = m; break; }
            }
        }
        if (dm && dm->param_defaults.len > 0) {
            for (size_t i = n_args; i < dm->param_defaults.len; i++) {
                AstNode* def = (AstNode*)dm->param_defaults.data[i];
                if (!def) continue;
                gen_expr(def, c);
                slots[slot_idx++] = temp_alloc(c);
                emit("    mov [rbp + %d], rax  ; default arg %d", slots[slot_idx - 1], (int)i);
            }
            total_args = slot_idx;  // 更新实际参数数（含 this）
        }
        // 可变参数：多余实参打包成列表传给最后一个参数
        if (dm && dm->vararg && (int)n_args > dm->nparams) {
            // 最后一个参数是收集列表：把 dm->nparams-1 之后的实参打包
            int fixed = dm->nparams - 1;  // 固定参数数（不含收集参数）
            int extra = (int)n_args - fixed;
            // 构造列表
            emit("    sub rsp, 32");
            emit("    call atl_list_new");
            emit("    add rsp, 32");
            int t_vlist = temp_alloc(c);
            emit("    mov [rbp + %d], rax  ; vararg list", t_vlist);
            for (int i = 0; i < extra; i++) {
                emit("    mov rdx, [rbp + %d]  ; arg %d", slots[has_this + fixed + i], fixed + i);
                emit("    mov rcx, [rbp + %d]", t_vlist);
                emit("    sub rsp, 32");
                emit("    call atl_list_add");
                emit("    add rsp, 32");
            }
            emit("    mov rax, [rbp + %d]", t_vlist);
            slots[has_this + fixed] = temp_alloc(c);
            emit("    mov [rbp + %d], rax  ; vararg list", slots[has_this + fixed]);
            // 释放多余实参槽
            for (int i = fixed + 1; i < (int)n_args; i++) temp_free(c, 1);
            total_args = has_this + fixed + 1;
        }
    }

    // 内置函数
    if (s->kind == SN_BUILTIN) {
        // 内置函数分派
        const char* fn = NULL;
        int is_void = 0;  // 是否无返回值（如 打印）
        int special_arg_setup = 0;  // 特殊参数处理
        int input_ref_done = 0;  // 输入(&b) 已特例处理
        switch (s->builtin_id) {
            case B_PRINT:   fn = "atl_print"; is_void = 1; special_arg_setup = 1; break;
            case B_ERRPRINT: fn = "atl_errprint"; is_void = 1; special_arg_setup = 1; break;
            case B_INPUT:
                // 输入(prompt[, &var])：第二参是 &变量 → atl_input_ref 写回变量槽
                if (n_args >= 2 && node->args.len >= 2) {
                    AstNode* ref = (AstNode*)node->args.data[1];
                    if (ref && ref->type == AST_REF && ref->operand &&
                        ref->operand->type == AST_VAR && ref->operand->sem) {
                        SemNode* vs = (SemNode*)ref->operand->sem;
                        emit("    mov rcx, [rbp + %d]  ; prompt", slots[has_this + 0]);
                        if (vs->kind == SN_LOCAL) {
                            emit("    lea rdx, [rbp + %d]  ; &%s", vs->offset, ref->operand->sval);
                        } else if (vs->kind == SN_GLOBAL && vs->offset > 0) {
                            emit("    lea rdx, [%s]  ; &%s", global_label(vs->offset), ref->operand->sval);
                        } else {
                            fn = "atl_input";
                            break;
                        }
                        emit("    sub rsp, 32");
                        emit("    call atl_input_ref");
                        emit("    add rsp, 32");
                        input_ref_done = 1;
                        break;
                    }
                }
                fn = "atl_input";
                break;
            case B_NUM:     fn = "atl_num"; break;
            case B_CHR:     fn = "atl_chr"; break;
            case B_FORMAT:  fn = "atl_format"; special_arg_setup = 1; break;
            case B_MILLIS:  fn = "atl_millis"; break;
            case B_MICROS:  fn = "atl_micros"; break;
            case B_FILE_CREATE: fn = "atl_file_create"; break;
            case B_MKDIR: fn = "atl_mkdir"; break;
            case B_FILE_OPEN: fn = "atl_file_open"; break;
            case B_FILE_CLOSE: fn = "atl_file_close"; break;
            case B_FILE_WRITE: fn = "atl_file_write"; break;
            case B_FILE_READ: fn = "atl_file_read"; break;
            case B_FILE_READ_LINES: fn = "atl_file_read_lines"; break;
            case B_BIN_WRITE: fn = (node->bin_width != 0) ? "atl_bin_write_width" : "atl_bin_write"; break;
            case B_BIN_READ: fn = "atl_bin_read"; break;
            case B_WRITE_BYTES: fn = "atl_write_bytes"; break;
            case B_READ_BYTES: fn = "atl_read_bytes"; break;
            case B_FILE_SIZE: fn = "atl_file_size"; break;
            case B_SB_CLEAR: fn = "atl_sb_clear"; is_void = 1; break;
            case B_SB_APPEND: fn = "atl_sb_append"; is_void = 1; break;
            case B_SB_BUILD: fn = "atl_sb_build"; break;
            case B_MEM_ALLOC: fn = "atl_mem_alloc"; break;
            case B_MEM_FREE: fn = "atl_mem_free"; is_void = 1; break;
            case B_MEM_REALLOC: fn = "atl_mem_realloc"; break;
            case B_MEM_ALLOC_EXEC: fn = "atl_mem_alloc_exec"; break;
            case B_MEM_SET_EXEC: fn = "atl_mem_set_exec"; is_void = 1; break;
            case B_CODEPOINT: fn = "atl_codepoint"; break;
            case B_TOINT:     fn = "atl_toint"; break;
            case B_SPLIT_LINES: fn = "atl_str_split_lines"; break;
            case B_MEM_REPORT: fn = "atl_mem_report"; is_void = 1; break;
            case B_FIND_FROM: fn = "atl_str_find_from"; break;
            case B_DICT_GET: fn = "atl_dict_get"; break;
            case B_DICT_SET: fn = "atl_dict_set"; break;
            case B_FP_BITS:  fn = "atl_fp_bits"; break;
            default: fn = NULL; break;
        }
        if (input_ref_done) {
            // 输入(&b) 已在上面的 case 中处理完
        } else if (special_arg_setup) {
            // 打印/格式化：参数列表打包成 AtlObj 列表
            // 构造 list，逐个 add
            emit("    sub rsp, 32");
            emit("    call atl_list_new");
            emit("    add rsp, 32");
            int t_list = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_list);
            for (int i = 0; i < n_args; i++) {
                emit("    mov rdx, [rbp + %d]", slots[has_this + i]);
                emit("    mov rcx, [rbp + %d]", t_list);
                emit("    sub rsp, 32");
                emit("    call atl_list_add");
                emit("    add rsp, 32");
            }
            emit("    mov rcx, [rbp + %d]", t_list);
            temp_free(c, 1);
            emit("    sub rsp, 32");
            emit("    call %s", fn);
            emit("    add rsp, 32");
            if (is_void) emit("    xor rax, rax");
        } else if (fn) {
            // 二进制写入[位宽](...)：附加位宽参数（装箱的整数）
            int width_slot = -1;
            int pass_n = n_args;
            if (s->builtin_id == B_BIN_WRITE && node->bin_width != 0) {
                width_slot = temp_alloc(c);
                emit("    mov rcx, %d  ; bin width", node->bin_width);
                emit("    sub rsp, 32");
                emit("    call atl_int");
                emit("    add rsp, 32");
                emit("    mov [rbp + %d], rax", width_slot);
                pass_n = n_args + 1;
            }
            // 直接按位置传参
            const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
            int stack_args = pass_n > 4 ? pass_n - 4 : 0;
            int total = 32 + stack_args * 8;
            if (total % 16 != 0) total = (total + 15) & ~15;
            emit("    sub rsp, %d", total);
            for (int i = 4; i < pass_n; i++) {
                if (i < n_args) emit("    mov rax, [rbp + %d]", slots[has_this + i]);
                else emit("    mov rax, [rbp + %d]", width_slot);
                emit("    mov [rsp + %d], rax", 32 + (i - 4) * 8);
            }
            for (int i = 0; i < pass_n && i < 4; i++) {
                if (i < n_args) emit("    mov %s, [rbp + %d]", regs[i], slots[has_this + i]);
                else emit("    mov %s, [rbp + %d]", regs[i], width_slot);
            }
            emit("    call %s", fn);
            emit("    add rsp, %d", total);
            if (is_void) emit("    xor rax, rax");
            if (width_slot >= 0) temp_free(c, 1);
        } else {
            const char* cname = (node->callee && node->callee->type == AST_VAR) ? node->callee->sval : NULL;
            warn_at(node->line, node->col, "内置函数未实现「%s」(id=%d)，返回空",
                    cname ? cname : "?", s->builtin_id);
            emit("    xor rax, rax  ; builtin not implemented: %d", s->builtin_id);
        }
        // 释放临时槽
        temp_free(c, total_args);
        free(slots);
        return;
    }

    // 字符串方法调用
    if (s->kind == SN_STRMETHOD) {
        const char* fn = NULL;
        switch (s->strmethod_id) {
            case SM_LEN:        fn = "atl_str_len"; break;
            case SM_CONTAINS:   fn = "atl_contains"; break;   // 通用：字符串子串/列表元素
            case SM_SUB:        fn = "atl_str_sub"; break;
            case SM_STARTS:     fn = "atl_str_starts"; break;
            case SM_ENDS:       fn = "atl_str_ends"; break;
            case SM_FIND_COUNT: fn = "atl_str_find_count"; break;
            case SM_FIND_LINE:  fn = "atl_str_find_line"; break;
            case SM_FIND_POS:   fn = "atl_str_find_pos"; break;
            case SM_ADD:        fn = "atl_list_add"; break;
            case SM_LIST_ADD:   fn = (n_args == 2) ? "atl_list_add_kv" : "atl_list_add"; break;
            case SM_BYTE:       fn = "atl_str_byte"; break;
            case SM_BYTE_SUB:   fn = "atl_str_byte_sub"; break;
            // 字符串方法扩容（介绍2.md）
            case SM_UPPER:      fn = "atl_str_upper"; break;
            case SM_LOWER:      fn = "atl_str_lower"; break;
            case SM_REPLACE:    fn = "atl_str_replace"; break;
            case SM_SPLIT:      fn = "atl_str_split"; break;
            case SM_TRIM:       fn = "atl_str_trim"; break;
            case SM_REPEAT:     fn = "atl_str_repeat"; break;
            case SM_EQUALS:     fn = "atl_str_equals"; break;
            // 容器方法扩容（介绍2.md）
            case SM_LIST_DELETE:   fn = "atl_list_delete"; break;
            case SM_LIST_CLEAR:    fn = "atl_list_clear"; break;
            case SM_LIST_SORT:     fn = "atl_list_sort"; break;
            case SM_LIST_REVERSE:  fn = "atl_list_reverse"; break;
            case SM_LIST_CONTAINS: fn = "atl_contains"; break;
            case SM_LIST_FIND:     fn = "atl_list_find"; break;
            case SM_LIST_COUNT:    fn = "atl_list_len"; break;
            case SM_DICT_HAS_KEY:      fn = "atl_dict_has_key"; break;
            case SM_DICT_DELETE_KEY:   fn = "atl_dict_delete_key"; break;
            case SM_DICT_KEYS:         fn = "atl_dict_keys"; break;
            case SM_DICT_VALUES:       fn = "atl_dict_values"; break;
            // 函数式方法（介绍2.md）
            case SM_LIST_MAP:      fn = "atl_list_map"; break;
            case SM_LIST_FILTER:   fn = "atl_list_filter"; break;
            case SM_LIST_REDUCE:   fn = "atl_list_reduce"; break;
            default: fn = NULL; break;
        }
        if (fn) {
            // obj 在 slots[0]，参数从 slots[1] 开始
            int new_n = n_args + 1;
            int* new_slots = (int*)atl_alloc(sizeof(int) * (new_n + 1));
            // 求 callee（AST_METHODCALL 的对象存在 obj 字段）
            gen_expr(node->obj, c);
            new_slots[0] = temp_alloc(c);
            emit("    mov [rbp + %d], rax", new_slots[0]);
            // 已有的 args 在 slots[0..n_args-1]
            for (int i = 0; i < n_args; i++) {
                new_slots[i + 1] = slots[i];
            }
            const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
            int stack_args = new_n > 4 ? new_n - 4 : 0;
            int total = 32 + stack_args * 8;
            if (total % 16 != 0) total = (total + 15) & ~15;
            emit("    sub rsp, %d", total);
            for (int i = 4; i < new_n; i++) {
                emit("    mov rax, [rbp + %d]", new_slots[i]);
                emit("    mov [rsp + %d], rax", 32 + (i - 4) * 8);
            }
            for (int i = 0; i < new_n && i < 4; i++) {
                emit("    mov %s, [rbp + %d]", regs[i], new_slots[i]);
            }
            for (int i = new_n; i < 4; i++) {
                emit("    xor %s, %s  ; missing arg", regs[i], regs[i]);
            }
            emit("    call %s", fn);
            emit("    add rsp, %d", total);
            temp_free(c, 1);  // 释放 callee 槽
            free(new_slots);
        } else {
            emit("    xor rax, rax  ; strmethod not implemented: %d", s->strmethod_id);
            warn_at(node->line, node->col, "字符串方法未实现「.%s」(id=%d)，返回空",
                    node->method_name ? node->method_name : "?", s->strmethod_id);
        }
        temp_free(c, total_args);
        free(slots);
        return;
    }

    // lambda 调用：通过局部变量持有的 ATL_FUNC
    if (s->kind == SN_LAMBDA) {
        // s->offset 是局部变量 offset
        // 取出 fn_addr，调用
        emit("    mov rax, [rbp + %d]  ; lambda var", s->offset);
        emit("    mov rax, [rax + 8]   ; fn_addr");
        // 直接 call rax
        // 准备参数（已在 slots 里）
        const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
        int stack_args = n_args > 4 ? n_args - 4 : 0;
        int total = 32 + stack_args * 8;
        if (total % 16 != 0) total = (total + 15) & ~15;
        emit("    sub rsp, %d", total);
        for (int i = 4; i < n_args; i++) {
            emit("    mov rax, [rbp + %d]", slots[i]);
            emit("    mov [rsp + %d], rax", 32 + (i - 4) * 8);
        }
        for (int i = 0; i < n_args && i < 4; i++) {
            emit("    mov %s, [rbp + %d]", regs[i], slots[i]);
        }
        emit("    mov rax, [rbp + %d]  ; lambda var", s->offset);
        emit("    mov rax, [rax + 8]   ; fn_addr");
        emit("    call rax");
        emit("    add rsp, %d", total);
        temp_free(c, total_args);
        free(slots);
        return;
    }

    // 默认处理 dispatch
    if (s->kind == SN_DISPATCH) {
        // ?. 空安全：obj 为空则跳过调用，结果返回 空
        if (node->is_null_safe) {
            int l_skip = new_label(c);
            int l_end = new_label(c);
            gen_expr(node->type == AST_METHODCALL ? node->obj : node->callee, c);
            int t_obj = temp_alloc(c);
            emit("    mov [rbp + %d], rax  ; ?. obj", t_obj);
            emit("    mov rcx, rax");
            emit("    sub rsp, 32");
            emit("    call atl_is_null");
            emit("    add rsp, 32");
            emit("    test eax, eax");
            emit("    jnz __atl_L%d", l_skip);
            // method name 字符串
            const char* mname = node->type == AST_METHODCALL ? node->method_name : NULL;
            int mid = mname ? add_strlit(mname, strlen(mname)) : -1;
            // 构造 args list
            emit("    sub rsp, 32");
            emit("    call atl_list_new");
            emit("    add rsp, 32");
            int t_args = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_args);
            for (int i = 0; i < n_args; i++) {
                emit("    mov rdx, [rbp + %d]  ; arg %d", slots[i], i);
                emit("    mov rcx, [rbp + %d]", t_args);
                emit("    sub rsp, 32");
                emit("    call atl_list_add");
                emit("    add rsp, 32");
            }
            emit("    mov r8, [rbp + %d]  ; args_list", t_args);
            if (mid >= 0) {
                emit("    lea rdx, [__atl_str_%d_data]  ; method name", mid);
            } else {
                emit("    xor rdx, rdx");
            }
            emit("    mov rcx, [rbp + %d]  ; obj", t_obj);
            temp_free(c, 2);
            emit("    sub rsp, 32");
            emit("    call atl_method_call");
            emit("    add rsp, 32");
            temp_free(c, total_args);
            free(slots);
            emit("    jmp __atl_L%d", l_end);
            emit("__atl_L%d:", l_skip);
            emit("    sub rsp, 32");
            emit("    call atl_null");
            emit("    add rsp, 32");
            emit("__atl_L%d:", l_end);
            return;
        }
        // atl_method_call(obj, method_name, args_list)
        // 求值 callee 作为 obj（AST_METHODCALL 的对象存在 obj 字段，AST_CALL 存在 callee 字段）
        gen_expr(node->type == AST_METHODCALL ? node->obj : node->callee, c);
        int t_obj = temp_alloc(c);
        emit("    mov [rbp + %d], rax", t_obj);
        // method name 字符串
        const char* mname = node->type == AST_METHODCALL ? node->method_name : NULL;
        int mid = mname ? add_strlit(mname, strlen(mname)) : -1;
        // 构造 args list
        emit("    sub rsp, 32");
        emit("    call atl_list_new");
        emit("    add rsp, 32");
        int t_args = temp_alloc(c);
        emit("    mov [rbp + %d], rax", t_args);
        for (int i = 0; i < n_args; i++) {
            emit("    mov rdx, [rbp + %d]  ; arg %d", slots[i], i);
            emit("    mov rcx, [rbp + %d]", t_args);
            emit("    sub rsp, 32");
            emit("    call atl_list_add");
            emit("    add rsp, 32");
        }
        // atl_method_call(obj, method_name_str, args_list)
        emit("    mov r8, [rbp + %d]  ; args_list", t_args);
        if (mid >= 0) {
            emit("    lea rdx, [__atl_str_%d_data]  ; method name", mid);
        } else {
            emit("    xor rdx, rdx");
        }
        emit("    mov rcx, [rbp + %d]  ; obj", t_obj);
        temp_free(c, 2);
        emit("    sub rsp, 32");
        emit("    call atl_method_call");
        emit("    add rsp, 32");
        // 释放之前的 slots
        temp_free(c, total_args);
        free(slots);
        return;
    }

    // 普通方法/函数调用
    const char* target = NULL;
    if (s->kind == SN_METHOD || s->kind == SN_FUNC || s->kind == SN_PKGFUNC) {
        SemMethod* target_m = NULL;
        // 在所有方法里找
        for (size_t i = 0; i < g_sem_classes.len; i++) {
            SemClass* cls = (SemClass*)g_sem_classes.data[i];
            for (size_t j = 0; j < cls->methods.len; j++) {
                SemMethod* m = (SemMethod*)cls->methods.data[j];
                if (m->id == s->target_id) { target_m = m; break; }
            }
            if (target_m) break;
        }
        if (!target_m) {
            for (size_t i = 0; i < g_sem_funcs.len; i++) {
                SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
                if (m->id == s->target_id) { target_m = m; break; }
            }
        }
        if (!target_m) {
            for (size_t i = 0; i < g_sem_hooks.len; i++) {
                SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
                if (m->id == s->target_id) { target_m = m; break; }
            }
        }
        if (target_m) target = method_label(target_m);
    }
    if (target) {
        gen_call_seq(c, target, total_args, slots, has_this);
    } else {
        const char* cname = NULL;
        if (node->type == AST_METHODCALL) cname = node->method_name;
        else if (node->callee && node->callee->type == AST_VAR) cname = node->callee->sval;
        warn_at(node->line, node->col, "调用目标未找到「%s」(kind=%d id=%d)，返回空",
                cname ? cname : "?", s->kind, s->target_id);
        emit("    xor rax, rax  ; call target not found: kind=%d id=%d", s->kind, s->target_id);
    }
    // 控件构造块: 行(...){...} / 界面.创建(...){...} 等。
    if (node->block_arg) gen_stmt(node->block_arg, c);
    temp_free(c, total_args);
    free(slots);
}

// 生成 AST_SHOW 节点的代码：结果在 RAX 中
// show_end=1 时：弹窗输入框，RAX = 输入字符串 AtlObj*
// show_end=0 时：控制台输出，RAX = atl_null()
static void gen_show_node(AstNode* node, Ctx* c) {
    if (node->show_end) {
        // 显示 << a << b << end  →  弹窗输入框，返回输入字符串
        // 1. 构造 args_list（AtlObj 列表）
        emit("    sub rsp, 32");
        emit("    call atl_list_new");
        emit("    add rsp, 32");
        int t_list = temp_alloc(c);
        emit("    mov [rbp + %d], rax", t_list);
        for (size_t i = 0; i < node->show_args.len; i++) {
            gen_expr((AstNode*)node->show_args.data[i], c);
            int t_arg = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_arg);
            emit("    mov rcx, [rbp + %d]", t_list);
            emit("    mov rdx, [rbp + %d]", t_arg);
            emit("    sub rsp, 32");
            emit("    call atl_list_add");
            emit("    add rsp, 32");
            temp_free(c, 1);
        }
        // 2. 准备 w/h 参数（默认 0，表示用 runtime 默认尺寸）
        int t_w = temp_alloc(c);
        int t_h = temp_alloc(c);
        emit("    mov qword [rbp + %d], 0", t_w);
        emit("    mov qword [rbp + %d], 0", t_h);
        if (node->show_has_size && node->show_w_expr) {
            gen_expr(node->show_w_expr, c);  // rax = AtlObj*
            emit("    mov rax, [rax + 8]");  // as.i (long long) at offset 8
            emit("    mov [rbp + %d], rax", t_w);
        }
        if (node->show_has_size && node->show_h_expr) {
            gen_expr(node->show_h_expr, c);
            emit("    mov rax, [rax + 8]");
            emit("    mov [rbp + %d], rax", t_h);
        }
        // 3. 调用 atl_show_input(args_list, w, h) → RAX = 输入字符串
        emit("    mov rcx, [rbp + %d]", t_list);
        emit("    mov rdx, [rbp + %d]", t_w);
        emit("    mov r8, [rbp + %d]", t_h);
        emit("    sub rsp, 32");
        emit("    call atl_show_input");
        emit("    add rsp, 32");
        temp_free(c, 3);  // t_list, t_w, t_h
    } else {
        // 显示 << a << b  →  控制台输出，RAX = null
        for (size_t i = 0; i < node->show_args.len; i++) {
            gen_expr((AstNode*)node->show_args.data[i], c);
            emit("    mov rcx, rax");
            emit("    sub rsp, 32");
            emit("    call atl_show_one");
            emit("    add rsp, 32");
        }
        emit("    sub rsp, 32");
        emit("    call atl_null");
        emit("    add rsp, 32");
    }
}

// 循环不变量外提 (LICM)
// 收集子树中所有被赋值的变量名（AST_VAR 的 sval）
static void licm_collect_assigned(AstNode* node, Vec* names) {
    if (!node) return;
    switch (node->type) {
        case AST_ASSIGN:
            // lhs 可能是 AST_VAR / AST_INDEX / AST_MEMBER
            if (node->lhs) {
                if (node->lhs->type == AST_VAR && node->lhs->sval) {
                    vec_push(names, node->lhs->sval);
                } else if (node->lhs->type == AST_INDEX && node->lhs->obj &&
                           node->lhs->obj->type == AST_VAR && node->lhs->obj->sval) {
                    vec_push(names, node->lhs->obj->sval);
                } else if (node->lhs->type == AST_MEMBER && node->lhs->obj &&
                           node->lhs->obj->type == AST_VAR && node->lhs->obj->sval) {
                    vec_push(names, node->lhs->obj->sval);
                }
            }
            licm_collect_assigned(node->rhs, names);
            break;
        case AST_VARDECL:
            for (size_t i = 0; i < node->var_names.len; i++) {
                char* vn = (char*)node->var_names.data[i];
                if (vn) vec_push(names, vn);
            }
            for (size_t i = 0; i < node->var_inits.len; i++)
                licm_collect_assigned((AstNode*)node->var_inits.data[i], names);
            break;
        case AST_LOOP:
            if (node->loop_kind == LOOP_CFOR) {
                licm_collect_assigned(node->loop_init, names);
                licm_collect_assigned(node->loop_step, names);
            } else if (node->loop_kind == LOOP_FOREACH) {
                if (node->loop_item && node->loop_item->sval)
                    vec_push(names, node->loop_item->sval);
                licm_collect_assigned(node->loop_cond, names);
            } else if (node->loop_kind == LOOP_COUNT) {
                licm_collect_assigned(node->loop_count, names);
            }
            licm_collect_assigned(node->loop_body, names);
            licm_collect_assigned(node->loop_cond, names);
            break;
        case AST_IF:
            licm_collect_assigned(node->cond, names);
            licm_collect_assigned(node->then_block, names);
            licm_collect_assigned(node->else_block, names);
            break;
        case AST_BLOCK:
            for (size_t i = 0; i < node->children.len; i++)
                licm_collect_assigned((AstNode*)node->children.data[i], names);
            break;
        case AST_EXPRSTMT:
            licm_collect_assigned(node->lhs, names);  // exprstmt stores expr in lhs
            break;
        case AST_TRY:
            licm_collect_assigned(node->then_block, names);
            if (node->catch_var) vec_push(names, node->catch_var);
            licm_collect_assigned(node->catch_block, names);
            licm_collect_assigned(node->finally_block, names);
            break;
        case AST_THROW:
            licm_collect_assigned(node->operand, names);
            break;
        case AST_RETURN:
            licm_collect_assigned(node->ret_value, names);
            break;
        case AST_BINARY:
            licm_collect_assigned(node->lhs, names);
            licm_collect_assigned(node->rhs, names);
            break;
        case AST_CALL:
        case AST_METHODCALL:
        case AST_HOOKCALL:
        case AST_MODCALL:
            // 函数调用：不递归参数（参数求值不会赋值给局部变量）
            // 但 block_arg 可能含赋值
            if (node->block_arg) licm_collect_assigned(node->block_arg, names);
            break;
        case AST_FUNC:
            // 嵌套函数/lambda：不递归函数体（独立作用域）
            break;
        case AST_SELECT:
            licm_collect_assigned(node->subject, names);
            for (size_t i = 0; i < node->children.len; i++)
                licm_collect_assigned((AstNode*)node->children.data[i], names);
            break;
        case AST_CASE:
            licm_collect_assigned(node->case_cond, names);
            for (size_t i = 0; i < node->children.len; i++)
                licm_collect_assigned((AstNode*)node->children.data[i], names);
            break;
        default:
            break;
    }
}

// 检查变量名是否在赋值集合中
static int licm_name_in_set(const char* name, Vec* names) {
    if (!name) return 0;
    for (size_t i = 0; i < names->len; i++) {
        if (strcmp((char*)names->data[i], name) == 0) return 1;
    }
    return 0;
}

// 判断表达式是否为循环不变量（纯计算，不依赖被赋值变量）
static int licm_is_invariant(AstNode* node, Vec* assigned) {
    if (!node) return 1;
    switch (node->type) {
        case AST_LITERAL:
            return 1;
        case AST_VAR:
            // 不在赋值集合中即为不变量
            return !licm_name_in_set(node->sval, assigned);
        case AST_BINARY: {
            // 纯算术/位运算且两个操作数都是不变量
            int op = node->op;
            int is_pure = (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR ||
                           op == TOK_SLASH || op == TOK_PERCENT ||
                           op == TOK_AMP || op == TOK_BOR || op == TOK_BXOR ||
                           op == TOK_SHL || op == TOK_SHR);
            if (!is_pure) return 0;
            return licm_is_invariant(node->lhs, assigned) &&
                   licm_is_invariant(node->rhs, assigned);
        }
        case AST_UNARY: {
            int op = node->op;
            if (op == TOK_MINUS || op == TOK_NOT)  // 一元负号/逻辑非
                return licm_is_invariant(node->operand, assigned);
            return 0;  // & * 等有副作用风险
        }
        default:
            // 调用、成员访问、索引等不做外提（保守安全）
            return 0;
    }
}

// 递归查找可外提的 T_INT 二元表达式，存入 hoist_list
static void licm_find_hoistable(AstNode* node, Vec* assigned, Vec* hoist_list) {
    if (!node) return;
    switch (node->type) {
        case AST_BLOCK:
            for (size_t i = 0; i < node->children.len; i++)
                licm_find_hoistable((AstNode*)node->children.data[i], assigned, hoist_list);
            return;
        case AST_EXPRSTMT:
            licm_find_hoistable(node->lhs, assigned, hoist_list);
            return;
        case AST_VARDECL:
            for (size_t i = 0; i < node->var_inits.len; i++)
                licm_find_hoistable((AstNode*)node->var_inits.data[i], assigned, hoist_list);
            return;
        case AST_ASSIGN:
            licm_find_hoistable(node->rhs, assigned, hoist_list);
            return;
        case AST_RETURN:
            licm_find_hoistable(node->ret_value, assigned, hoist_list);
            return;
        case AST_IF:
            licm_find_hoistable(node->cond, assigned, hoist_list);
            licm_find_hoistable(node->then_block, assigned, hoist_list);
            licm_find_hoistable(node->else_block, assigned, hoist_list);
            return;
        case AST_LOOP:
            // 嵌套循环：收集可外提到外层的表达式
            licm_find_hoistable(node->loop_cond, assigned, hoist_list);
            licm_find_hoistable(node->loop_body, assigned, hoist_list);
            licm_find_hoistable(node->loop_step, assigned, hoist_list);
            return;
        case AST_BINARY:
            if (node->ival == 0 &&  // 未被外提
                node->sem && ((SemNode*)node->sem)->type_kind == T_INT &&
                licm_is_invariant(node, assigned)) {
                // 只外提"有成本"的运算：除法/模数/乘法
                int op = node->op;
                if (op == TOK_SLASH || op == TOK_PERCENT || op == TOK_STAR) {
                    vec_push(hoist_list, node);
                    return;  // 不递归子节点（整个子树一起外提）
                }
            }
            licm_find_hoistable(node->lhs, assigned, hoist_list);
            licm_find_hoistable(node->rhs, assigned, hoist_list);
            return;
        case AST_CALL:
        case AST_METHODCALL:
        case AST_HOOKCALL:
        case AST_MODCALL:
            // 递归参数中可能有不变量子表达式
            for (size_t i = 0; i < node->args.len; i++)
                licm_find_hoistable((AstNode*)node->args.data[i], assigned, hoist_list);
            if (node->block_arg)
                licm_find_hoistable(node->block_arg, assigned, hoist_list);
            return;
        case AST_MEMBER:
            licm_find_hoistable(node->obj, assigned, hoist_list);
            return;
        case AST_INDEX:
            licm_find_hoistable(node->obj, assigned, hoist_list);
            licm_find_hoistable(node->index, assigned, hoist_list);
            return;
        case AST_UNARY:
            licm_find_hoistable(node->operand, assigned, hoist_list);
            return;
        case AST_SELECT:
            licm_find_hoistable(node->subject, assigned, hoist_list);
            for (size_t i = 0; i < node->children.len; i++)
                licm_find_hoistable((AstNode*)node->children.data[i], assigned, hoist_list);
            return;
        case AST_CASE:
            licm_find_hoistable(node->case_cond, assigned, hoist_list);
            for (size_t i = 0; i < node->children.len; i++)
                licm_find_hoistable((AstNode*)node->children.data[i], assigned, hoist_list);
            return;
        default:
            return;
    }
}

// 对循环执行 LICM：外提不变量子表达式到循环前
// 在生成循环体之前调用，hoisted_count 返回外提的数量
static int licm_hoist_loop(AstNode* loop_body, AstNode* loop_cond, AstNode* loop_step,
                           AstNode* loop_init, Ctx* c) {
    Vec assigned;
    vec_init(&assigned);
    // 收集循环体内所有被赋值的变量名
    licm_collect_assigned(loop_body, &assigned);
    licm_collect_assigned(loop_cond, &assigned);
    licm_collect_assigned(loop_step, &assigned);
    licm_collect_assigned(loop_init, &assigned);

    // 查找可外提的 T_INT 二元表达式
    Vec hoist_list;
    vec_init(&hoist_list);
    licm_find_hoistable(loop_body, &assigned, &hoist_list);
    licm_find_hoistable(loop_cond, &assigned, &hoist_list);

    int count = 0;
    for (size_t i = 0; i < hoist_list.len; i++) {
        AstNode* expr = (AstNode*)hoist_list.data[i];
        if (count >= 16) break;  // 限制外提数量，避免过多临时槽
        // 分配临时槽（两趟都执行，确保 max_temp_depth 一致）
        int slot = temp_alloc(c);
        if (!g_silent_mode) {
            // 仅在正常生成趟中生成代码和标记节点
            gen_int_value(expr, c);  // 此时 expr->ival 仍为 0，正常生成
            emit("    mov [rbp + %d], rax  ; hoisted invariant", slot);
            expr->ival = slot;  // 标记节点为已外提
        }
        count++;
    }

    vec_free(&assigned);
    vec_free(&hoist_list);
    return count;
}

static void gen_control_exit(Ctx* c, AstType kind) {
    TryExit* scope = c->try_exit;
    // 在尝试内部进入的循环不跨越本层边界。
    if (scope && (kind == AST_RETURN || scope->loop_target == c->loop_break)) {
        if (kind == AST_RETURN) {
            scope->has_return = 1;
            emit("    mov [rbp + %d], rax  ; pending return", scope->value_off);
        } else if (kind == AST_BREAK) scope->has_break = 1;
        else scope->has_continue = 1;
        emit("    mov eax, %d", kind);
        emit("    jmp __atl_L%d", scope->cleanup);
        return;
    }
    if (kind != AST_RETURN) {
        emit("    jmp __atl_L%d", kind == AST_BREAK ? c->loop_break : c->loop_continue);
        return;
    }
    if (!c->raw_mode && c->func && c->func != &g_top_func) {
        int t_ret = temp_alloc(c);
        emit("    mov [rbp + %d], rax  ; save return value", t_ret);
        emit("    sub rsp, 32");
        emit("    call gc_pop_frame");
        emit("    add rsp, 32");
        emit("    mov rax, [rbp + %d]  ; restore return value", t_ret);
        temp_free(c, 1);
    }
    emit_frame_return(c);
}

static void emit_try_push(int frame, int target) {
    emit("    lea rax, [rbp + %d]  ; ExcFrame", frame);
    emit("    mov [rax + 0], rsp");
    emit("    lea rcx, [__atl_L%d]", target);
    emit("    mov [rax + 8], rcx");
    emit("    mov [rax + 16], rbp");
    emit("    mov rcx, rax");
    emit("    sub rsp, 32");
    emit("    call atl_exc_push");
    emit("    add rsp, 32");
}

static void emit_try_resume(Ctx* c, const TryExit* scope, AstType kind) {
    int skip = new_label(c);
    emit("    cmp eax, %d", kind);
    emit("    jne __atl_L%d", skip);
    if (kind == AST_RETURN) emit("    mov rax, [rbp + %d]", scope->value_off);
    gen_control_exit(c, kind);
    emit("__atl_L%d:", skip);
}

static void gen_try(AstNode* node, Ctx* c) {
    // ExcFrame 的四个字段按正偏移写入，临时槽向低地址生长，基址取最后一槽。
    for (int i = 0; i < 3; i++) temp_alloc(c);
    int frame = temp_alloc(c);
    int action = temp_alloc(c);
    TryExit* outer = c->try_exit;
    TryExit scope = { .cleanup = new_label(c), .loop_target = c->loop_break,
                      .value_off = temp_alloc(c) };
    int l_catch = new_label(c), l_throw = new_label(c), l_fin = new_label(c), l_done = new_label(c);
    int can_rethrow = !node->catch_block || node->finally_block;
    emit_try_push(frame, node->catch_block ? l_catch : l_throw);
    c->try_exit = &scope;
    gen_stmt(node->then_block, c);
    emit("    xor eax, eax  ; fallthrough");
    if (node->catch_block) {
        emit("    jmp __atl_L%d", scope.cleanup);
        emit("__atl_L%d:  ; catch", l_catch);
        if (node->finally_block) emit_try_push(frame, l_throw);
        else c->try_exit = outer;
        SemNode* ts = (SemNode*)node->sem;
        if (node->catch_var && ts && ts->kind == SN_LOCAL) {
            emit("    sub rsp, 32");
            emit("    call atl_exc_value");
            emit("    add rsp, 32");
            emit("    mov [rbp + %d], rax  ; %s = 错误对象", ts->offset, node->catch_var);
        }
        gen_stmt(node->catch_block, c);
        if (node->finally_block) emit("    xor eax, eax");
        else emit("    jmp __atl_L%d", l_done);
    }
    c->try_exit = outer;
    emit("__atl_L%d:", scope.cleanup);
    emit("    mov [rbp + %d], eax  ; pending exit", action);
    emit("    sub rsp, 32");
    emit("    call atl_exc_pop");
    emit("    add rsp, 32");
    if (can_rethrow) {
        emit("    jmp __atl_L%d", l_fin);
        emit("__atl_L%d:", l_throw);
        // 最终可能捕获其他异常。暂存原对象在 GC 可见的槽里，保留消息和行号。
        emit("    sub rsp, 32");
        emit("    call atl_exc_value");
        emit("    add rsp, 32");
        emit("    mov [rbp + %d], rax  ; pending error", scope.value_off);
        emit("    mov dword [rbp + %d], %d", action, AST_THROW);
        emit("__atl_L%d:", l_fin);
    }
    gen_stmt(node->finally_block, c);
    emit("    mov eax, [rbp + %d]", action);
    if (scope.has_return) emit_try_resume(c, &scope, AST_RETURN);
    if (scope.has_break) emit_try_resume(c, &scope, AST_BREAK);
    if (scope.has_continue) emit_try_resume(c, &scope, AST_CONTINUE);
    if (can_rethrow) {
        emit("    cmp eax, %d", AST_THROW);
        emit("    jne __atl_L%d", l_done);
        emit("    mov rax, [rbp + %d]", scope.value_off);
        emit("    mov rcx, [rax + 8]  ; original message");
        emit("    mov rdx, [rax + 16]  ; original line");
        emit("    sub rsp, 32");
        emit("    call atl_throw");
        emit("    add rsp, 32");
    }
    emit("__atl_L%d:  ; try 语句结束", l_done);
    temp_free(c, 6);
}

// 语句生成
static void gen_stmt(AstNode* node, Ctx* c) {
    if (!node) return;
    switch (node->type) {
        case AST_BLOCK:
            for (size_t i = 0; i < node->children.len; i++)
                gen_stmt((AstNode*)node->children.data[i], c);
            break;
        case AST_VARDECL: {
            // 设 a, b, c 存在  或  设 a=expr, b=expr
            for (size_t i = 0; i < node->var_names.len; i++) {
                char* vn = (char*)node->var_names.data[i];
                if (i < node->var_inits.len) {
                    AstNode* init = (AstNode*)node->var_inits.data[i];
                    if (init) {
                        // 先找局部，决定用 int 快路径还是通用路径
                        SemLocal* l = NULL;
                        for (size_t k = 0; k < (c->func ? c->func->locals.len : 0); k++) {
                            SemLocal* ll = (SemLocal*)c->func->locals.data[k];
                            if (strcmp(ll->name, vn) == 0) { l = ll; break; }
                        }
                        if (l && (l->type_kind == T_INT ||
                                  (c->raw_mode && l->type_kind != T_FLOAT))) {
                            gen_int_value(init, c);  // raw long long
                            emit("    mov [rbp + %d], rax  ; 设 %s (int)", l->offset, vn);
                        } else if (l && l->type_kind == T_FLOAT) {
                            gen_float_value(init, c);  // xmm0 = raw double
                            emit("    movsd [rbp + %d], xmm0  ; 设 %s (float)", l->offset, vn);
                        } else if (l) {
                            gen_expr(init, c);  // AtlObj*
                            emit("    mov [rbp + %d], rax  ; 设 %s", l->offset, vn);
                        } else if (c->cls) {
                            gen_expr(init, c);
                            int fi = sem_find_field(c->cls, vn);
                            if (fi >= 0) {
                                emit("    mov rdx, rax  ; save val");
                                emit("    mov rax, [rbp + %d]  ; this", c->this_offset);
                                emit("    mov rax, [rax + 8]   ; inst");
                                emit("    mov rax, [rax + 8]   ; field_vals");
                                emit("    mov [rax + %d], rdx  ; field %s", fi * 8, vn);
                            }
                        }
                    }
                } else if (node->is_exist) {
                    // 设 x 存在 - 初始化为 null
                    SemLocal* l = NULL;
                    for (size_t k = 0; k < (c->func ? c->func->locals.len : 0); k++) {
                        SemLocal* ll = (SemLocal*)c->func->locals.data[k];
                        if (strcmp(ll->name, vn) == 0) { l = ll; break; }
                    }
                    if (l) {
                        if (c->raw_mode) {
                            emit("    xor rax, rax  ; fast: raw 0 init");
                        } else {
                            emit("    sub rsp, 32");
                            emit("    call atl_null");
                            emit("    add rsp, 32");
                        }
                        emit("    mov [rbp + %d], rax  ; 设 %s 存在", l->offset, vn);
                    }
                }
            }
            break;
        }
        case AST_ASSIGN: {
            int op = node->op;
            if (op == TOK_ASSIGN) {
                if (node->lhs && node->lhs->type == AST_VAR && node->rhs && node->rhs->type == AST_BINARY &&
                    node->rhs->op == TOK_PLUS && node->rhs->lhs && node->rhs->lhs->type == AST_VAR &&
                    node->rhs->lhs->sval && node->lhs->sval &&
                    strcmp(node->rhs->lhs->sval, node->lhs->sval) == 0 &&
                    node->rhs->rhs && node->rhs->rhs->type == AST_LITERAL &&
                    node->rhs->rhs->lit_kind == LIT_STRING) {
                    SemLocal* sacc = cg_find_local(c->func, node->lhs->sval);
                    if (sacc && sacc->type_kind != T_INT && sacc->type_kind != T_FLOAT &&
                        g_cur_func_body && str_acc_safe_stmt(g_cur_func_body, node->lhs->sval)) {
                        gen_expr(node->rhs->rhs, c);
                        emit("    mov rdx, rax  ; suffix");
                        emit("    mov rcx, [rbp + %d]  ; s (累加器)", sacc->offset);
                        emit("    sub rsp, 32");
                        emit("    call atl_str_append_self");
                        emit("    add rsp, 32");
                        emit("    mov [rbp + %d], rax  ; s = 追加后", sacc->offset);
                        break;
                    }
                }
                // 特殊处理: 引用.引子名(args) = 变量 / 函数调用() = 变量(67 取PI()=pi)
                if (node->lhs && (node->lhs->type == AST_HOOKCALL || node->lhs->type == AST_CALL ||
                                  node->lhs->type == AST_MODCALL)) {
                    gen_expr(node->lhs, c);    // 调用引子, 结果在 rax
                    gen_store(node->rhs, c);  // 存到目标变量
                } else if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sem &&
                           ((SemNode*)node->lhs->sem)->kind == SN_LOCAL &&
                           ((SemNode*)node->lhs->sem)->type_kind == T_FLOAT) {
                    // T_FLOAT 局部赋值 → 浮点直算 + 槽存 raw double
                    gen_float_value(node->rhs, c);
                    emit("    movsd [rbp + %d], xmm0  ; %s (float)",
                         ((SemNode*)node->lhs->sem)->offset, node->lhs->sval);
                } else if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sem &&
                           ((SemNode*)node->lhs->sem)->kind == SN_LOCAL &&
                           (((SemNode*)node->lhs->sem)->type_kind == T_INT || c->raw_mode)) {
                    // T3 计数器: rhs 必为 name +/- const(判定保证) → 寄存器增量
                    if (((SemNode*)node->lhs->sem)->offset == c->loop_counter_off &&
                        node->rhs && node->rhs->type == AST_BINARY &&
                        (node->rhs->op == TOK_PLUS || node->rhs->op == TOK_MINUS) &&
                        node->rhs->rhs && node->rhs->rhs->type == AST_LITERAL &&
                        node->rhs->rhs->lit_kind == LIT_INT) {
                        emit("    %s r12, %lld  ; %s (counter)",
                             node->rhs->op == TOK_PLUS ? "add" : "sub",
                             (long long)node->rhs->rhs->ival, node->lhs->sval);
                        emit("    mov [rbp + %d], r12  ; 保存点",
                             ((SemNode*)node->lhs->sem)->offset);
                        break;
                    }
                    // T_INT 局部赋值：用 gen_int_value 避免装箱
                    gen_int_value(node->rhs, c);
                    emit("    mov [rbp + %d], rax  ; %s (int)",
                         ((SemNode*)node->lhs->sem)->offset, node->lhs->sval);
                } else {
                    if (node->rhs && node->rhs->type == AST_CALL &&
                        node->rhs->args.len == 1 && node->rhs->callee &&
                        strcmp(node->rhs->callee->sval, "写入文件") == 0) {
                        gen_expr(node->rhs->args.data[0], c);  // 路径 → rax
                        int t_p2 = temp_alloc(c);
                        emit("    mov [rbp + %d], rax  ; 路径", t_p2);
                        emit("    mov rcx, rax");
                        emit("    sub rsp, 32");
                        emit("    call atl_file_create");
                        emit("    add rsp, 32");
                        int t_h2 = temp_alloc(c);
                        emit("    mov [rbp + %d], rax  ; 句柄", t_h2);
                        gen_expr(node->lhs, c);  // x 的当前值 → rax
                        emit("    mov rcx, [rbp + %d]", t_h2);
                        emit("    mov rdx, rax");
                        emit("    sub rsp, 32");
                        emit("    call atl_file_write");
                        emit("    add rsp, 32");
                        int t_w2 = temp_alloc(c);
                        emit("    mov [rbp + %d], rax  ; 写入返回值", t_w2);
                        emit("    mov rcx, [rbp + %d]", t_h2);
                        emit("    sub rsp, 32");
                        emit("    call atl_file_close");
                        emit("    add rsp, 32");
                        emit("    mov rax, [rbp + %d]", t_w2);
                        temp_free(c, 3);
                        gen_store(node->lhs, c);
                        break;
                    }
                    // 普通 = 赋值
                    gen_expr(node->rhs, c);
                    gen_store(node->lhs, c);
                }
            } else if (op == TOK_PLUSEQ || op == TOK_MINUSEQ) {
                if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sem &&
                    ((SemNode*)node->lhs->sem)->kind == SN_LOCAL &&
                    (((SemNode*)node->lhs->sem)->type_kind == T_INT || c->raw_mode)) {
                    int off = ((SemNode*)node->lhs->sem)->offset;
                    // T3 计数器: i += const → 寄存器增量
                    if (off == c->loop_counter_off && node->rhs &&
                        node->rhs->type == AST_LITERAL && node->rhs->lit_kind == LIT_INT) {
                        emit("    %s r12, %lld  ; %s (counter)",
                             op == TOK_PLUSEQ ? "add" : "sub",
                             (long long)node->rhs->ival, node->lhs->sval);
                        emit("    mov [rbp + %d], r12  ; 保存点", off);
                        break;
                    }
                    gen_int_value(node->rhs, c);  // RAX = rhs raw int
                    emit("    mov rcx, rax");
                    emit("    mov rax, [rbp + %d]  ; %s (int)", off, node->lhs->sval);
                    if (op == TOK_PLUSEQ) emit("    add rax, rcx");
                    else                   emit("    sub rax, rcx");
                    emit("    mov [rbp + %d], rax  ; %s (int)", off, node->lhs->sval);
                } else {
                    // 通用路径：AtlObj* 运算
                    gen_expr(node->lhs, c);
                    int t_lhs = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", t_lhs);
                    gen_expr(node->rhs, c);
                    emit("    mov rdx, rax");
                    emit("    mov rcx, [rbp + %d]", t_lhs);
                    temp_free(c, 1);
                    const char* fn = (op == TOK_PLUSEQ) ? "atl_add" : "atl_sub";
                    emit("    sub rsp, 32");
                    emit("    call %s", fn);
                    emit("    add rsp, 32");
                    gen_store(node->lhs, c);
                }
            }
            break;
        }
        case AST_IF: {
            int l_else = new_label(c);
            int l_end = new_label(c);
            if (!gen_cond_jmp_false(node->cond, c, l_else)) {
                gen_expr(node->cond, c);
                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call atl_truthy");
                emit("    add rsp, 32");
                emit("    test eax, eax");
                emit("    jz __atl_L%d", l_else);
            }
            gen_stmt(node->then_block, c);
            emit("    jmp __atl_L%d", l_end);
            emit("__atl_L%d:", l_else);
            if (node->else_block) gen_stmt(node->else_block, c);
            emit("__atl_L%d:", l_end);
            break;
        }
        case AST_SELECT: {
            // 选择(a) / 选择(a>0)
            int l_end = new_label(c);
            // 求值 subject
            if (node->subject) {
                gen_expr(node->subject, c);
                int t_subj = temp_alloc(c);
                emit("    mov [rbp + %d], rax", t_subj);
                // 遍历 cases
                for (size_t i = 0; i < node->children.len; i++) {
                    AstNode* cs = (AstNode*)node->children.data[i];
                    int l_next = new_label(c);
                    if (cs->is_default) {
                        // 默认分支：直接执行
                        for (size_t j = 0; j < cs->children.len; j++)
                            gen_stmt((AstNode*)cs->children.data[j], c);
                        emit("    jmp __atl_L%d", l_end);
                        break;
                    }
                    // 比较 subject == case_cond
                    if (cs->case_cond) {
                        gen_expr(cs->case_cond, c);
                        emit("    mov rdx, rax");
                        emit("    mov rcx, [rbp + %d]", t_subj);
                        emit("    sub rsp, 32");
                        emit("    call atl_eq");
                        emit("    add rsp, 32");
                        emit("    mov rcx, rax");
                        emit("    sub rsp, 32");
                        emit("    call atl_truthy");
                        emit("    add rsp, 32");
                        emit("    test eax, eax");
                        emit("    jz __atl_L%d", l_next);
                        for (size_t j = 0; j < cs->children.len; j++)
                            gen_stmt((AstNode*)cs->children.data[j], c);
                        emit("    jmp __atl_L%d", l_end);
                        emit("__atl_L%d:", l_next);
                    }
                }
                temp_free(c, 1);
            } else {
                // 选择(...) 条件形式
                for (size_t i = 0; i < node->children.len; i++) {
                    AstNode* cs = (AstNode*)node->children.data[i];
                    int l_next = new_label(c);
                    if (cs->is_default) {
                        for (size_t j = 0; j < cs->children.len; j++)
                            gen_stmt((AstNode*)cs->children.data[j], c);
                        emit("    jmp __atl_L%d", l_end);
                        break;
                    }
                    if (cs->case_cond) {
                        gen_expr(cs->case_cond, c);
                        emit("    mov rcx, rax");
                        emit("    sub rsp, 32");
                        emit("    call atl_truthy");
                        emit("    add rsp, 32");
                        emit("    test eax, eax");
                        emit("    jz __atl_L%d", l_next);
                        for (size_t j = 0; j < cs->children.len; j++)
                            gen_stmt((AstNode*)cs->children.data[j], c);
                        emit("    jmp __atl_L%d", l_end);
                        emit("__atl_L%d:", l_next);
                    }
                }
            }
            emit("__atl_L%d:", l_end);
            break;
        }
        case AST_LOOP: {
            int l_break = new_label(c);
            int l_continue = new_label(c);
            int l_start = new_label(c);
            int saved_break = c->loop_break;
            int saved_continue = c->loop_continue;
            c->loop_break = l_break;
            c->loop_continue = l_continue;

            // 循环计数器寄存器化(段1: 入口 spill/判定/登记)
            // 计数器驻 callee-saved r12, 栈槽作保存点(写点每步同步, 读点重定向 r12)。
            // 嵌套: 内层入口 spill 外层 → 外层计数器在内层区域内读写全走槽(安全);
            // 内层无计数器时置 0 同样防"r12 已让位仍被读"。
            int saved_counter = c->loop_counter_off;
            if (saved_counter != 0) {
                emit("    mov [rbp + %d], r12  ; spill outer counter", saved_counter);
            }
            SemLocal* ctr = find_loop_counter(node, c);
            if (ctr) {
                c->loop_counter_off = ctr->offset;
                c->uses_r12 = 1;
            } else {
                c->loop_counter_off = 0;
            }

            switch (node->loop_kind) {
                case LOOP_INFINITE: {
                    int n_hoisted = licm_hoist_loop(node->loop_body, NULL, NULL, NULL, c);
                    emit("__atl_L%d:", l_start);
                    gen_stmt(node->loop_body, c);
                    emit("__atl_L%d:", l_continue);
                    emit("    jmp __atl_L%d", l_start);
                    emit("__atl_L%d:", l_break);
                    temp_free(c, n_hoisted);
                    break;
                }
                case LOOP_COUNT: {
                    // 循环(10){...}
                    // 临时存储 count 到临时槽
                    int t_count = temp_alloc(c);
                    // 求值 count 并取整数值
                    gen_expr(node->loop_count, c);
                    emit("    mov rax, [rax + 8]  ; 取整数值");
                    emit("    mov [rbp + %d], rax", t_count);
                    emit("    xor rax, rax  ; i = 0");
                    int t_i = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", t_i);
                    int n_hoisted = licm_hoist_loop(node->loop_body, NULL, NULL, NULL, c);
                    emit("__atl_L%d:", l_start);
                    emit("    mov rax, [rbp + %d]", t_i);
                    emit("    cmp rax, [rbp + %d]", t_count);
                    emit("    jge __atl_L%d", l_break);
                    gen_stmt(node->loop_body, c);
                    emit("__atl_L%d:", l_continue);
                    emit("    mov rax, [rbp + %d]", t_i);
                    emit("    inc rax");
                    emit("    mov [rbp + %d], rax", t_i);
                    emit("    jmp __atl_L%d", l_start);
                    emit("__atl_L%d:", l_break);
                    temp_free(c, n_hoisted);
                    temp_free(c, 2);
                    break;
                }
                case LOOP_COND: {
                    int n_hoisted = licm_hoist_loop(node->loop_body, node->loop_cond, NULL, NULL, c);
                    // T3 段2: 计数器从槽装载入 r12(槽恒同步, 循环内 continue 回跳 r12 恒活)
                    if (c->loop_counter_off != 0) {
                        emit("    mov r12, [rbp + %d]  ; load counter", c->loop_counter_off);
                    }
                    emit("__atl_L%d:", l_start);
                    if (!gen_cond_jmp_false(node->loop_cond, c, l_break)) {
                        gen_expr(node->loop_cond, c);
                        emit("    mov rcx, rax");
                        emit("    sub rsp, 32");
                        emit("    call atl_truthy");
                        emit("    add rsp, 32");
                        emit("    test eax, eax");
                        emit("    jz __atl_L%d", l_break);
                    }
                    gen_stmt(node->loop_body, c);
                    emit("__atl_L%d:", l_continue);
                    emit("    jmp __atl_L%d", l_start);
                    emit("__atl_L%d:", l_break);
                    temp_free(c, n_hoisted);
                    break;
                }
                case LOOP_CFOR: {
                    if (node->loop_init) gen_stmt(node->loop_init, c);
                    if (c->loop_counter_off != 0) {
                        emit("    mov r12, [rbp + %d]  ; load counter", c->loop_counter_off);
                    }
                    int n_hoisted = licm_hoist_loop(node->loop_body, node->loop_cond, node->loop_step, node->loop_init, c);
                    emit("__atl_L%d:", l_start);
                    if (node->loop_cond) {
                        if (!gen_cond_jmp_false(node->loop_cond, c, l_break)) {
                            gen_expr(node->loop_cond, c);
                            emit("    mov rcx, rax");
                            emit("    sub rsp, 32");
                            emit("    call atl_truthy");
                            emit("    add rsp, 32");
                            emit("    test eax, eax");
                            emit("    jz __atl_L%d", l_break);
                        }
                    }
                    gen_stmt(node->loop_body, c);
                    emit("__atl_L%d:", l_continue);
                    if (node->loop_step) gen_stmt(node->loop_step, c);
                    emit("    jmp __atl_L%d", l_start);
                    emit("__atl_L%d:", l_break);
                    temp_free(c, n_hoisted);
                    break;
                }
                case LOOP_FOREACH: {
                    // 循环(设 项 : 列表){...}
                    // 简化：用索引遍历
                    gen_expr(node->loop_cond, c);
                    int t_list = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", t_list);
                    // 取 list 长度
                    emit("    mov rcx, [rbp + %d]", t_list);
                    emit("    sub rsp, 32");
                    emit("    call atl_str_len");  // 兼容列表
                    emit("    add rsp, 32");
                    // 转整数
                    emit("    mov rax, [rax + 8]  ; 取整数值");
                    int t_len = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", t_len);
                    emit("    xor rax, rax");
                    int t_idx = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", t_idx);
                    int n_hoisted = licm_hoist_loop(node->loop_body, NULL, NULL, NULL, c);
                    emit("__atl_L%d:", l_start);
                    emit("    mov rax, [rbp + %d]", t_idx);
                    emit("    cmp rax, [rbp + %d]", t_len);
                    emit("    jge __atl_L%d", l_break);
                    // 取 list[idx]
                    emit("    mov rax, [rbp + %d]", t_idx);
                    emit("    mov rcx, rax  ; idx for atl_int");
                    emit("    sub rsp, 32");
                    emit("    call atl_int");
                    emit("    add rsp, 32");
                    emit("    mov rdx, rax  ; idx");
                    emit("    mov rcx, [rbp + %d]  ; list", t_list);
                    emit("    sub rsp, 32");
                    emit("    call atl_list_get");
                    emit("    add rsp, 32");
                    // 存到迭代变量
                    if (node->loop_item && node->loop_item->sval) {
                        const char* iname = node->loop_item->sval;
                        SemLocal* l = NULL;
                        for (size_t k = 0; k < (c->func ? c->func->locals.len : 0); k++) {
                            SemLocal* ll = (SemLocal*)c->func->locals.data[k];
                            if (strcmp(ll->name, iname) == 0) { l = ll; break; }
                        }
                        if (l) {
                            if (node->loop_item2 && node->loop_item2->sval) {
                                // 双变量（字典键值）：item 是 pair 列表，pair[0]=键 存 loop_item，pair[1]=值 存 loop_item2
                                int t_pair = temp_alloc(c);
                                emit("    mov [rbp + %d], rax  ; pair", t_pair);
                                emit("    mov rax, [rax + 8]   ; pair->as.list");
                                emit("    mov rax, [rax]       ; items (AtlObj**)");
                                emit("    mov rax, [rax]       ; items[0] = key");
                                emit("    mov [rbp + %d], rax  ; %s (key)", l->offset, iname);
                                // 值
                                const char* iname2 = node->loop_item2->sval;
                                SemLocal* l2 = NULL;
                                for (size_t k = 0; k < (c->func ? c->func->locals.len : 0); k++) {
                                    SemLocal* ll = (SemLocal*)c->func->locals.data[k];
                                    if (strcmp(ll->name, iname2) == 0) { l2 = ll; break; }
                                }
                                if (l2) {
                                    emit("    mov rax, [rbp + %d]", t_pair);
                                    emit("    mov rax, [rax + 8]   ; pair->as.list");
                                    emit("    mov rax, [rax]       ; items (AtlObj**)");
                                    emit("    mov rax, [rax + 8]   ; items[1] = value");
                                    emit("    mov [rbp + %d], rax  ; %s (value)", l2->offset, iname2);
                                }
                                temp_free(c, 1);
                            } else {
                                emit("    mov [rbp + %d], rax  ; %s", l->offset, iname);
                            }
                        }
                    }
                    gen_stmt(node->loop_body, c);
                    emit("__atl_L%d:", l_continue);
                    emit("    mov rax, [rbp + %d]", t_idx);
                    emit("    inc rax");
                    emit("    mov [rbp + %d], rax", t_idx);
                    emit("    jmp __atl_L%d", l_start);
                    emit("__atl_L%d:", l_break);
                    temp_free(c, n_hoisted);
                    temp_free(c, 3);
                    break;
                }
                case LOOP_UNTIL: {
                    // 执行{...}直到(条件)：先执行 body，条件为真则退出，为假则继续循环
                    int n_hoisted = licm_hoist_loop(node->loop_body, node->loop_cond, NULL, NULL, c);
                    emit("__atl_L%d:", l_start);
                    gen_stmt(node->loop_body, c);
                    emit("__atl_L%d:", l_continue);
                    if (node->loop_cond) {
                        if (!gen_cond_jmp_false(node->loop_cond, c, l_start)) {
                            // 条件为假 → 继续循环；条件为真 → 退出
                            gen_expr(node->loop_cond, c);
                            emit("    mov rcx, rax");
                            emit("    sub rsp, 32");
                            emit("    call atl_truthy");
                            emit("    add rsp, 32");
                            emit("    test eax, eax");
                            emit("    jz __atl_L%d", l_start);
                        }
                    } else {
                        emit("    jmp __atl_L%d", l_start);
                    }
                    emit("    jmp __atl_L%d", l_break);
                    emit("__atl_L%d:", l_break);
                    temp_free(c, n_hoisted);
                    break;
                }
            }
            // 段4 = break 出口回写 + 恢复外层计数器
            // 写点已每步同步槽, 此处回写为防御(break/自然退出同路径均执行);
            // 嵌套: 外层 spill 在此 reload 回 r12, 恢复 loop_counter_off。
            if (c->loop_counter_off != 0) {
                emit("    mov [rbp + %d], r12  ; counter writeback", c->loop_counter_off);
            }
            if (saved_counter != 0) {
                emit("    mov r12, [rbp + %d]  ; restore outer counter", saved_counter);
                c->loop_counter_off = saved_counter;
            } else {
                c->loop_counter_off = 0;
            }
            c->loop_break = saved_break;
            c->loop_continue = saved_continue;
            break;
        }
        case AST_RETURN: {
            if (node->ret_value) {
                if (c->ret_type_kind == T_INT) {
                    gen_int_value(node->ret_value, c);  // raw long long
                } else {
                    gen_expr(node->ret_value, c);  // AtlObj*
                }
            } else {
                if (c->raw_mode) {
                    emit("    xor rax, rax  ; fast bare return -> raw 0");
                } else {
                    emit("    sub rsp, 32");
                    emit("    call atl_null");
                    emit("    add rsp, 32");
                }
            }
            gen_control_exit(c, AST_RETURN);
            break;
        }
        case AST_BREAK:
        case AST_CONTINUE:
            gen_control_exit(c, node->type);
            break;
        case AST_WAIT: {
            gen_expr(node->wait_expr, c);
            int t_wait = temp_alloc(c);
            emit("    mov [rbp + %d], rax  ; wait value", t_wait);
            emit("    mov rcx, rax");
            emit("    sub rsp, 32");
            emit("    call atl_truthy");
            emit("    add rsp, 32");
            // 取整数值乘以单位
            emit("    mov rax, [rbp + %d]", t_wait);
            emit("    mov rax, [rax + 8]  ; int value");
            long long mul = 1000;
            if (node->wait_unit == TOK_SEC) mul = 1000;
            else if (node->wait_unit == TOK_MIN) mul = 60000;
            else if (node->wait_unit == TOK_HOUR) mul = 3600000;
            emit("    imul rcx, rax, %lld", mul);
            emit("    sub rsp, 32");
            emit("    call atl_sleep_ms");
            emit("    add rsp, 32");
            temp_free(c, 1);
            break;
        }
        case AST_SHOW: {
            gen_show_node(node, c);
            break;
        }
        case AST_INPUT: {
            // 输入(prompt) &b
            gen_expr(node, c);  // 求值（包含 prompt 调用 atl_input）
            if (node->in_target) {
                // 存到 target
                AstNode* t = node->in_target;
                if (t->type == AST_VAR) {
                    SemLocal* l = NULL;
                    for (size_t k = 0; k < (c->func ? c->func->locals.len : 0); k++) {
                        SemLocal* ll = (SemLocal*)c->func->locals.data[k];
                        if (strcmp(ll->name, t->sval) == 0) { l = ll; break; }
                    }
                    if (l) emit("    mov [rbp + %d], rax  ; 输入 %s", l->offset, t->sval);
                }
            }
            break;
        }
        case AST_DESTROY: {
            // 销毁 对象：调用析构函数（若有）→ atl_instance_destroy → 变量槽置空
            SemNode* s = (SemNode*)node->sem;
            SemClass* cls = s ? s->cls : NULL;
            if (node->operand) gen_expr(node->operand, c);
            else emit("    xor rax, rax");
            int t_obj = temp_alloc(c);
            emit("    mov [rbp + %d], rax  ; destroy target", t_obj);
            // 调用析构函数
            if (s && s->target_id != 0) {
                emit("    mov rcx, [rbp + %d]  ; this", t_obj);
                emit("    sub rsp, 32");
                emit("    call %s", method_label_by_id(s->target_id));
                emit("    add rsp, 32");
            }
            // 释放实例内存
            emit("    mov rcx, [rbp + %d]", t_obj);
            emit("    sub rsp, 32");
            emit("    call atl_instance_destroy");
            emit("    add rsp, 32");
            // 若操作数是局部/全局变量，槽位置空（防悬垂）
            if (node->operand && node->operand->type == AST_VAR && node->operand->sem) {
                SemNode* os = (SemNode*)node->operand->sem;
                if (os->kind == SN_LOCAL && os->offset != 0) {
                    emit("    mov qword [rbp + %d], 0  ; %s = 空", os->offset, node->operand->sval);
                } else if (os->kind == SN_GLOBAL) {
                    emit("    mov qword [%s], 0  ; %s = 空", global_label(os->offset), node->operand->sval);
                }
            }
            temp_free(c, 1);
            (void)cls;
            break;
        }
        case AST_THROW: {
            // 抛出 [值]; —— 包装成 ATL_ERROR 并沿异常帧链 longjmp
            if (node->operand) gen_expr(node->operand, c);
            else emit("    xor rax, rax  ; 抛出 空");
            emit("    mov rcx, rax");
            emit("    mov rdx, %d  ; 抛出行号", node->line);
            emit("    sub rsp, 32");
            emit("    call atl_throw");
            emit("    add rsp, 32");
            emit("    xor rax, rax  ; 不可达（atl_throw 不返回）");
            break;
        }
        case AST_TRY:
            gen_try(node, c);
            break;
        case AST_LISTEN: {
            // 监听(条件){body}：求值条件，为真才执行 body
            // 键盘监听 监听([w])：查询按键状态
            if (node->listen_cond && node->listen_cond->type == AST_LIST_LIT) {
                // 监听([键名]) → atl_key_pressed("键名")
                AstNode* lit = node->listen_cond;
                if (lit->children.len >= 1) {
                    AstNode* key = (AstNode*)lit->children.data[0];
                    gen_expr(key, c);
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_key_pressed");
                    emit("    add rsp, 32");
                } else {
                    emit("    xor rax, rax");
                }
            } else if (node->listen_cond) {
                gen_expr(node->listen_cond, c);
                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call atl_truthy");
                emit("    add rsp, 32");
            } else {
                emit("    mov eax, 1  ; 无条件监听恒真");
            }
            // 条件为真才执行 body
            int l_skip = new_label(c);
            emit("    test rax, rax");
            emit("    jz __atl_L%d  ; 条件为假跳过 body", l_skip);
            if (node->listen_body) gen_stmt(node->listen_body, c);
            emit("__atl_L%d:", l_skip);
            break;
        }
        case AST_LISTEN_EVENT: {
            // 监听形态三: 事件订阅 → 发射为对注入函数 __事件订阅 的调用
            // AST_FUNC → atl_func_wrap 生成函数对象。
            AstNode* cc = node->call_node;
            if (!cc) { emit("    xor rax, rax  ; listen event no call node"); break; }
            SemNode* cs = (SemNode*)cc->sem;
            // 求值 4 个实参到临时槽
            int nargs = (int)cc->args.len;
            int* slots = (int*)atl_alloc(sizeof(int) * (nargs > 0 ? nargs : 1));
            for (int ai = 0; ai < nargs; ai++) {
                AstNode* arg = (AstNode*)cc->args.data[ai];
                // 窗口实参: 在 窗口.创建{...} 块内 → 取块窗口 ID(临时槽), 否则 0(分发器跳过轮询)
                if (ai == 3 && g_gfx_block_win_off != 0)
                    emit("    mov rax, [rbp + %d]  ; block window id", g_gfx_block_win_off);
                else
                    gen_expr(arg, c);
                slots[ai] = temp_alloc(c);
                emit("    mov [rbp + %d], rax", slots[ai]);
            }
            // 目标: __事件订阅(语义层已把 cc->sem 解析为 SN_FUNC, target_id)
            SemMethod* tm = NULL;
            if (cs && cs->kind == SN_FUNC) tm = find_target_method_by_id(cs->target_id);
            if (tm) gen_call_seq(c, method_label(tm), nargs, slots, 0);
            else emit("    xor rax, rax  ; 事件订阅目标 __事件订阅 未找到");
            for (int i = 0; i < nargs; i++) temp_free(c, 1);
            free(slots);
            break;
        }
        case AST_WHEN: {
            // 控件事件块: 当.点击{...}
            // 发射为对 __控件事件(事件名, 回调lambda) 的调用(控件库 界面.at 定义)。
            AstNode* cw = node->call_node;
            if (!cw) { emit("    xor rax, rax  ; when no call node"); break; }
            SemNode* csw = (SemNode*)cw->sem;
            // 求值 2 个实参(事件名, 回调 lambda)到临时槽
            int nargs_w = (int)cw->args.len;
            int* slots_w = (int*)atl_alloc(sizeof(int) * (nargs_w > 0 ? nargs_w : 1));
            for (int ai = 0; ai < nargs_w; ai++) {
                gen_expr((AstNode*)cw->args.data[ai], c);
                slots_w[ai] = temp_alloc(c);
                emit("    mov [rbp + %d], rax", slots_w[ai]);
            }
            // 目标: __控件事件(语义层已把 cw->sem 解析为 SN_FUNC, target_id)
            SemMethod* tmw = NULL;
            if (csw && csw->kind == SN_FUNC) tmw = find_target_method_by_id(csw->target_id);
            if (tmw) gen_call_seq(c, method_label(tmw), nargs_w, slots_w, 0);
            else emit("    xor rax, rax  ; 控件事件目标 __控件事件 未找到");
            for (int i = 0; i < nargs_w; i++) temp_free(c, 1);
            free(slots_w);
            break;
        }
        case AST_GAMES: {
            // games(){body}：每帧执行一次 body（无限帧循环，结尾呈现+回收帧池）
            int l_start = new_label(c);
            int l_end = new_label(c);
            int saved_break = c->loop_break;
            int saved_continue = c->loop_continue;
            // body 内 跳出/继续 针对帧循环
            c->loop_break = l_end;
            c->loop_continue = l_start;      // 循环头
            emit("__atl_L%d:  ; games frame loop", l_start);
            if (node->games_body) gen_stmt(node->games_body, c);
            c->loop_break = saved_break;
            c->loop_continue = saved_continue;
            emit("    sub rsp, 32");
            emit("    call atl_games_tick");
            emit("    add rsp, 32");
            emit("    jmp __atl_L%d", l_start);
            emit("__atl_L%d:  ; games end", l_end);
            break;
        }
        case AST_ASM: {
            // 汇编("nop") 或 汇编{...}
            // Atlanage 伪指令翻译：cpu->cpuid, time->rdtsc
            if (node->asm_block) {
                for (size_t i = 0; i < node->asm_stmts.len; i++) {
                    char* s = (char*)node->asm_stmts.data[i];
                    if (!s) continue;
                    if (strcmp(s, "cpu") == 0) emit("    cpuid");
                    else if (strcmp(s, "time") == 0) emit("    rdtsc");
                    else emit("    %s", s);
                }
            } else if (node->asm_stmts.len > 0) {
                char* s = (char*)node->asm_stmts.data[0];
                if (s) {
                    if (strcmp(s, "cpu") == 0) emit("    cpuid");
                    else if (strcmp(s, "time") == 0) emit("    rdtsc");
                    else emit("    %s", s);
                }
            }
            break;
        }
        case AST_READFILE: {
            // 读取文件(路径){块} — 读文件、分行、遍历每行(s=行内容)
            if (!node->rf_path || !node->rf_body) break;
            // 路径转 AtlObj 字符串
            int path_id = add_strlit(node->rf_path, strlen(node->rf_path));
            emit("    lea rcx, [__atl_str_%d_data]", path_id);
            emit("    sub rsp, 32");
            emit("    call atl_str");
            emit("    add rsp, 32");
            emit("    mov rcx, rax  ; path (AtlObj*)");
            // atl_file_read(path) → 内容
            emit("    sub rsp, 32");
            emit("    call atl_file_read");
            emit("    add rsp, 32");
            int t_content = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_content);
            // atl_str_split_lines(content) → 行列表
            emit("    mov rcx, [rbp + %d]", t_content);
            emit("    sub rsp, 32");
            emit("    call atl_str_split_lines");
            emit("    add rsp, 32");
            int t_list = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_list);
            // 取列表长度
            emit("    mov rcx, [rbp + %d]", t_list);
            emit("    sub rsp, 32");
            emit("    call atl_list_len");
            emit("    add rsp, 32");
            emit("    mov rax, [rax + 8]  ; 取整数值");
            int t_len = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_len);
            // i = 0
            emit("    xor rax, rax");
            int t_idx = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_idx);
            // 循环
            int l_start = new_label(c);
            int l_break = new_label(c);
            int l_continue = new_label(c);
            int saved_break = c->loop_break;
            int saved_continue = c->loop_continue;
            c->loop_break = l_break;
            c->loop_continue = l_continue;
            emit("__atl_L%d:", l_start);
            emit("    mov rax, [rbp + %d]", t_idx);
            emit("    cmp rax, [rbp + %d]", t_len);
            emit("    jge __atl_L%d", l_break);
            // s = list[idx]
            emit("    mov rax, [rbp + %d]", t_idx);
            emit("    mov rcx, rax");
            emit("    sub rsp, 32");
            emit("    call atl_int");
            emit("    add rsp, 32");
            emit("    mov rdx, rax  ; idx");
            emit("    mov rcx, [rbp + %d]  ; list", t_list);
            emit("    sub rsp, 32");
            emit("    call atl_list_get");
            emit("    add rsp, 32");
            // 存到 s 局部变量
            if (c->func) {
                for (size_t k = 0; k < (c->func ? c->func->locals.len : 0); k++) {
                    SemLocal* ll = (SemLocal*)c->func->locals.data[k];
                    if (strcmp(ll->name, "s") == 0) {
                        emit("    mov [rbp + %d], rax  ; s", ll->offset);
                        break;
                    }
                }
            }
            // 执行块
            gen_stmt(node->rf_body, c);
            emit("__atl_L%d:", l_continue);
            emit("    mov rax, [rbp + %d]", t_idx);
            emit("    inc rax");
            emit("    mov [rbp + %d], rax", t_idx);
            emit("    jmp __atl_L%d", l_start);
            emit("__atl_L%d:", l_break);
            c->loop_break = saved_break;
            c->loop_continue = saved_continue;
            temp_free(c, 4);
            break;
        }
        case AST_EXPRSTMT: {
            // 表达式语句：T_INT 调用作为语句时跳过装箱（结果被丢弃）
            AstNode* inner = node->operand;
            if (inner &&
                (inner->type == AST_CALL || inner->type == AST_METHODCALL ||
                 inner->type == AST_HOOKCALL || inner->type == AST_MODCALL)) {
                gen_call(inner, c);
                // 不装箱，直接丢弃 RAX
            } else {
                gen_expr(inner, c);
            }
            break;
        }
        case AST_HOOKCALL: {
            // 引子调用作为语句：引用.名(args) = lhs
            // 求值调用，结果存到 lhs
            SemMethod* h = NULL;
            for (size_t i = 0; i < g_sem_hooks.len; i++) {
                SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
                if (m->name && strcmp(m->name, node->method_name) == 0) { h = m; break; }
            }
            if (h) {
                int n_args = (int)node->args.len;
                int* slots = (int*)atl_alloc(sizeof(int) * (n_args + 1));
                for (int i = 0; i < n_args; i++) {
                    gen_expr((AstNode*)node->args.data[i], c);
                    slots[i] = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", slots[i]);
                }
                gen_call_seq(c, method_label(h), n_args, slots, 0);
                free(slots);
                // 结果在 rax，存到 lhs
                gen_store(node->lhs, c);
            }
            break;
        }
        case AST_LIST_DECL:
        case AST_ARRAY_DECL:
        case AST_GROUP_DECL: {
            // 列表 f[10]={1,1} / 数组 x={} / 组集 y=[]
            // 求值初始化列表（如果有），存到变量
            if (node->arr_init) {
                gen_expr(node->arr_init, c);
            } else {
                // 无初始化：创建空列表
                emit("    sub rsp, 32");
                emit("    call atl_list_new");
                emit("    add rsp, 32");
            }
            // 固定大小列表：预填空值到声明长度（列表 f[10] 语义）
            if (node->arr_size > 0 && node->type == AST_LIST_DECL) {
                // 先保存列表到临时槽，再把尺寸装箱为 AtlObj*（atl_int 会破坏 RAX）
                int slot = temp_alloc(c);
                emit("    mov [rbp + %d], rax  ; list (save)", slot);
                emit("    mov rcx, %d", node->arr_size);
                emit("    sub rsp, 32");
                emit("    call atl_int");
                emit("    add rsp, 32");
                emit("    mov rdx, rax  ; size obj");
                emit("    mov rcx, [rbp + %d]  ; list", slot);
                emit("    sub rsp, 32");
                emit("    call atl_list_resize");
                emit("    add rsp, 32");
                temp_free(c, 1);
            }
            if (node->sval) {
                // 找局部 offset
                SemLocal* l = NULL;
                for (size_t k = 0; k < (c->func ? c->func->locals.len : 0); k++) {
                    SemLocal* ll = (SemLocal*)c->func->locals.data[k];
                    if (strcmp(ll->name, node->sval) == 0) { l = ll; break; }
                }
                if (l) {
                    emit("    mov [rbp + %d], rax  ; %s", l->offset, node->sval);
                } else if (c->cls) {
                    int fi = sem_find_field(c->cls, node->sval);
                    if (fi >= 0) {
                        emit("    mov rdx, rax  ; save val");
                        emit("    mov rax, [rbp + %d]  ; this", c->this_offset);
                        emit("    mov rax, [rax + 8]   ; inst");
                        emit("    mov rax, [rax + 8]   ; field_vals");
                        emit("    mov [rax + %d], rdx  ; field %s", fi * 8, node->sval);
                    }
                }
            }
            break;
        }
        case AST_BUTTON_HANDLER: {
            int btn_id = node->button_id;
            int text_id = -1;
            if (node->sval) {
                text_id = add_strlit(node->sval, strlen(node->sval));
            }
            if (text_id >= 0) {
                emit("    mov rcx, %d  ; button id", btn_id);
                emit("    lea rdx, [__atl_str_%d]  ; text", text_id);
                emit("    sub rsp, 32");
                emit("    call atl_gfx_button_set_text");
                emit("    add rsp, 32");
            }
            int h_lbl = new_label(c);
            node->btn_lbl = h_lbl;
            emit("    mov rcx, %d  ; button id", btn_id);
            emit("    lea rdx, [__atl_btn_handler_L%d]  ; handler fn addr", h_lbl);
            emit("    sub rsp, 32");
            emit("    call atl_gfx_button_set_handler");
            emit("    add rsp, 32");
            // 收集处理器,稍后在函数尾生成派发
            vec_push(&c->btn_handlers, node);
            break;
        }
        default:
            // 表达式作为语句
            // 优化：T_INT 调用作为语句时跳过装箱（结果被丢弃）
            if ((node->type == AST_CALL || node->type == AST_METHODCALL ||
                 node->type == AST_HOOKCALL || node->type == AST_MODCALL) &&
                node->sem && ((SemNode*)node->sem)->type_kind == T_INT) {
                gen_call(node, c);
                // 不装箱，直接丢弃 RAX
            } else if ((node->type == AST_CALL || node->type == AST_METHODCALL ||
                        node->type == AST_HOOKCALL || node->type == AST_MODCALL) &&
                       node->sem && ((SemNode*)node->sem)->type_kind != T_INT) {
                // 非 T_INT 调用，正常生成（结果在 RAX，被丢弃）
                gen_call(node, c);
            } else {
                gen_expr(node, c);
            }
            break;
    }
}

// DCS 快入口
// 前置：调用方保证 sm->sem_func->dom_closed=1、nparams<=4、非 lambda/引子/构造。
static void gen_function_fast(SemMethod* sm) {
    AstNode* func = sm->func;
    SemFunc* sf = sm->sem_func;
    if (!func || !sf) return;

    Ctx c;
    memset(&c, 0, sizeof(c));
    c.func = sf;
    c.cls = sm->owner;
    c.is_method = (sm->kind == 0);
    c.ret_type_kind = T_INT;
    c.raw_mode = 1;
    c.locals_bytes = (int)sf->locals.len * 8;
    if (c.is_method) {
        c.this_offset = -(c.locals_bytes + 8);
        c.temp_base = c.this_offset - 8;
    } else {
        c.this_offset = 0;
        c.temp_base = -(c.locals_bytes + 8);
    }

    g_cur_func_body = func->fn_body;
    int old_silent = g_silent_mode;
    g_silent_mode = 1;
    gen_stmt(func->fn_body, &c);
    g_silent_mode = old_silent;

    int temp_slots = c.max_temp_depth;
    if (temp_slots < 1) temp_slots = 1;
    if (temp_slots > 4096) {
        fprintf(stderr, "错误: 快入口 %s 表达式嵌套过深 (temp_slots=%d > 4096)\n",
                sm->name ? sm->name : "<匿名>", temp_slots);
                atl_sys_exit(1);
    }
    int frame = c.locals_bytes + (c.is_method ? 8 : 0) + temp_slots * 8;
    frame = (frame + 15) & ~15;
    c.frame_size = frame;

    emit("; ===== %s %s __fast (raw_mode, temp_slots=%d) =====",
         sm->kind == 0 ? "method" : (sm->kind == 1 ? "func" : "hook"),
         sm->name ? sm->name : "<anon>", temp_slots);
    emit("global %s", method_label_fast(sm));
    emit("%s:", method_label_fast(sm));
    emit_frame_open(&c);

    int nparams = sf->nparams;
    if (c.is_method) {
        // 快 ABI：rcx=this（透传，快体只在"同族裸方法调用"边界用它），
        // 形参依次 rdx/r8/r9/r10。
        emit("    mov [rbp + %d], rcx  ; this (fast passthrough)", c.this_offset);
        const char* regs4[4] = { "rdx", "r8", "r9", "r10" };
        for (int i = 0; i < nparams && i < 4; i++) {
            SemLocal* l = (SemLocal*)sf->locals.data[i];
            emit("    mov [rbp + %d], %s  ; fast param %s", l->offset, regs4[i], l->name);
        }
    } else {
        // 顶层函数/静函数快 ABI：rcx/rdx/r8/r9
        const char* regs4[4] = { "rcx", "rdx", "r8", "r9" };
        for (int i = 0; i < nparams && i < 4; i++) {
            SemLocal* l = (SemLocal*)sf->locals.data[i];
            emit("    mov [rbp + %d], %s  ; fast param %s", l->offset, regs4[i], l->name);
        }
    }

    emit("    sub rsp, 32");
    emit("    call atl_stack_guard");
    emit("    add rsp, 32");
    // 刻意不发 gc_push_frame：快帧内只有 raw 值；动态调用边界的临时盒
    // 由保守默认处理扫描覆盖。

    gen_stmt(func->fn_body, &c);

    emit("    xor rax, rax  ; fast default return 0");
    emit_frame_return(&c);
    emit("");
}

// 生成单个函数
static void gen_function(SemMethod* sm) {
    AstNode* func = sm->func;
    SemFunc* sf = sm->sem_func;
    if (!sf) {
        sf = (SemFunc*)func->sem;
    }
    if (!sf) return;


    Ctx c;
    memset(&c, 0, sizeof(c));
    c.func = sf;
    c.cls = sm->owner;
    c.is_method = (sm->kind == 0);
    // 所有方法/函数/引子都启用 unboxed 返回（AT 是静态分派，无 vtable，安全）
    c.ret_type_kind = sm->ret_type_kind;
    c.locals_bytes = (int)sf->locals.len * 8;
    if (c.is_method) {
        c.this_offset = -(c.locals_bytes + 8);
        c.temp_base = c.this_offset - 8;
    } else {
        c.this_offset = 0;
        c.temp_base = -(c.locals_bytes + 8);
    }

    int old_silent = g_silent_mode;
    g_silent_mode = 1;
    g_cur_func_body = func->fn_body;  // 函数体 AST(字符串累加器逃逸分析)
    gen_stmt(func->fn_body, &c);
    // 按钮处理器体也要计入临时深度峰值：处理器在运行时被调用，
    // 使用同一栈帧（rbp 保持），若帧过小其临时槽会越界写坏调用者栈
    for (size_t i = 0; i < c.btn_handlers.len; i++) {
        AstNode* h = (AstNode*)c.btn_handlers.data[i];
        if (h->fn_body) gen_stmt(h->fn_body, &c);
    }
    g_silent_mode = old_silent;

    // 根据峰值计算 temp_slots，至少 1 个（防止除零）
    int temp_slots = c.max_temp_depth;
    if (temp_slots < 1) temp_slots = 1;
    if (temp_slots > 4096) {
        fprintf(stderr, "错误: 函数 %s 表达式嵌套过深 (temp_slots=%d > 4096)\n",
                sm->name ? sm->name : "<匿名>", temp_slots);
        atl_sys_exit(1);
    }

    // frame_size = locals_bytes + (this?8:0) + temp_slots*8, 16 对齐
    int frame = c.locals_bytes + (c.is_method ? 8 : 0) + temp_slots * 8;
    frame = (frame + 15) & ~15;
    c.frame_size = frame;

    // 第二趟：正常生成代码
    int uses_r12 = c.uses_r12;
    memset(&c, 0, sizeof(c));
    c.uses_r12 = uses_r12;
    c.func = sf;
    c.cls = sm->owner;
    c.is_method = (sm->kind == 0);
    c.ret_type_kind = sm->ret_type_kind;  // 所有方法/函数都启用 unboxed 返回
    c.locals_bytes = (int)sf->locals.len * 8;
    if (c.is_method) {
        c.this_offset = -(c.locals_bytes + 8);
        c.temp_base = c.this_offset - 8;
    } else {
        c.this_offset = 0;
        c.temp_base = -(c.locals_bytes + 8);
    }
    c.frame_size = frame;

    // GC 影子栈掩码（先切 .data 发射掩码，再回 .text 发函数体）
    emit_gc_mask(sm, sf, c.is_method, c.frame_size, c.locals_bytes, c.temp_base);

    emit("; ===== %s %s (temp_slots=%d) =====", sm->kind == 0 ? "method" : (sm->kind == 1 ? "func" : (sm->kind == 2 ? "hook" : "lambda")), sm->name ? sm->name : "<anon>", temp_slots);
    emit("global %s", method_label(sm));
    emit("%s:", method_label(sm));
    emit_frame_open(&c);

    int nparams = sf->nparams;
    int is_method = c.is_method;
    if (is_method) {
        emit("    mov [rbp + %d], rcx  ; this", c.this_offset);
        for (int i = 0; i < nparams && i < 3; i++) {
            SemLocal* l = (SemLocal*)sf->locals.data[i];
            const char* reg = (i == 0) ? "rdx" : (i == 1) ? "r8" : "r9";
            emit("    mov [rbp + %d], %s  ; param %s", l->offset, reg, l->name);
        }
        for (int i = 3; i < nparams; i++) {
            SemLocal* l = (SemLocal*)sf->locals.data[i];
            int stack_off = 48 + (i - 3) * 8;
            emit("    mov rax, [rbp + %d]", stack_off);
            emit("    mov [rbp + %d], rax  ; param %s", l->offset, l->name);
        }
    } else {
        for (int i = 0; i < nparams && i < 4; i++) {
            SemLocal* l = (SemLocal*)sf->locals.data[i];
            const char* reg = (i == 0) ? "rcx" : (i == 1) ? "rdx" : (i == 2) ? "r8" : "r9";
            emit("    mov [rbp + %d], %s  ; param %s", l->offset, reg, l->name);
        }
        for (int i = 4; i < nparams; i++) {
            SemLocal* l = (SemLocal*)sf->locals.data[i];
            int stack_off = 48 + (i - 4) * 8;
            emit("    mov rax, [rbp + %d]", stack_off);
            emit("    mov [rbp + %d], rax  ; param %s", l->offset, l->name);
        }
    }

    // GC 安全点 + 影子栈帧：参数已入槽后再压帧，保证 GC 时本帧可精确扫描
    emit("    sub rsp, 32");
    emit("    call atl_stack_guard");
    emit("    add rsp, 32");
    emit("    mov rcx, rbp");
    emit("    lea rdx, [__gc_mask_%d]", sm->id);
    emit("    sub rsp, 32");
    emit("    call gc_push_frame");
    emit("    add rsp, 32");

    gen_stmt(func->fn_body, &c);

    // 按钮处理器派发: 在函数尾生成处理器标号和派发代码
    if (c.btn_handlers.len > 0) {
        int lbl_skip = new_label(&c);
        emit("    jmp __atl_btn_done_%d  ; skip button handlers", lbl_skip);
        for (size_t i = 0; i < c.btn_handlers.len; i++) {
            AstNode* h = (AstNode*)c.btn_handlers.data[i];
            emit("__atl_btn_handler_L%d:", h->btn_lbl);
            // 处理器是独立执行体：内部 跳出/继续 不应影响函数主体的循环状态
            int saved_b = c.loop_break;
            int saved_c = c.loop_continue;
            c.loop_break = 0;
            c.loop_continue = 0;
            if (h->fn_body) {
                gen_stmt(h->fn_body, &c);
            }
            c.loop_break = saved_b;
            c.loop_continue = saved_c;
            emit("    sub rsp, 32");
            emit("    call gc_pop_frame");
            emit("    add rsp, 32");
            emit("    ret  ; button handler %d end", h->button_id);
        }
        emit("__atl_btn_done_%d:", lbl_skip);
    }

    emit("    sub rsp, 32");
    emit("    call gc_pop_frame");
    emit("    add rsp, 32");
    if (c.ret_type_kind == T_INT) {
        emit("    xor rax, rax  ; default return 0 (int)");
    } else {
        emit("    sub rsp, 32");
        emit("    call atl_null");
        emit("    add rsp, 32");
    }
    emit_frame_return(&c);
    emit("");

    // 为域闭合函数追加第二份发射（快入口），原入口一字不动。
    // -Flash=R 只测量，不发快入口；-nofastfn 完全关闭 DCS。
    if (!g_opt.no_fastfn && g_opt.flash != -1 &&
        sf->dom_closed && sf->nparams <= 4 &&
        sm->kind != 2 && sm->kind != 3 && !sm->is_ctor) {
        gen_function_fast(sm);
    }
}

// 生成 __atl_main
static void gen_main(void) {
    emit("; ===== __atl_main =====");
    emit("global __atl_main");
    emit("__atl_main:");
    emit("    push rbp");
    emit("    mov rbp, rsp");

    int top_locals = (int)g_top_func.locals.len;
    int frame = 32 + top_locals * 8;  // shadow space + 顶层局部槽
    if (g_sem_global_decls.len > 0 || g_top_exprs.len > 0) {
        Ctx measure;
        memset(&measure, 0, sizeof(measure));
        measure.func = &g_top_func;   // 顶层虚拟帧（VARDECL/循环变量查找用）
        measure.temp_base = -(top_locals * 8 + 8);
        int old_silent = g_silent_mode;
        g_silent_mode = 1;
        for (size_t i = 0; i < g_sem_global_decls.len; i++) {
            AstNode* decl = (AstNode*)g_sem_global_decls.data[i];
            for (size_t j = 0; j < decl->var_inits.len; j++) {
                AstNode* init = (AstNode*)decl->var_inits.data[j];
                if (init) gen_expr(init, &measure);
            }
        }
        for (size_t i = 0; i < g_top_exprs.len; i++) {
            AstNode* expr = (AstNode*)g_top_exprs.data[i];
            gen_stmt(expr, &measure);
        }
        g_silent_mode = old_silent;
        if (measure.max_temp_depth > 0) {
            frame = top_locals * 8 + (measure.max_temp_depth + 1) * 8 + 8;
        }
    }
    if (frame % 16 != 0) frame = (frame + 15) & ~15;
    emit("    sub rsp, %d", frame);

    // 注册顶层函数符号（供 进程.创建 运行时按名查找线程函数）
    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        if (!m->name) continue;
        int id = add_strlit(m->name, strlen(m->name));
        emit("    lea rcx, [__atl_str_%d_data]  ; func name %s", id, m->name);
        emit("    lea rdx, [%s]", method_label(m));
        emit("    sub rsp, 32");
        emit("    call atl_func_register");
        emit("    add rsp, 32");
    }

    // 为每个类创建单例（接口不创建）
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        if (cls->is_interface) continue;  // 接口是编译期契约，无运行时实例
        int id = add_strlit(cls->name, strlen(cls->name));
        emit("    lea rcx, [__atl_str_%d_data]  ; %s", id, cls->name);
        emit("    mov rdx, %d  ; nfields", cls->nfields);
        // 必须有 32 字节影子空间：gcc 编译的被调函数把寄存器参数存到 [rsp..rsp+32)
        emit("    sub rsp, 32");
        emit("    call atl_instance_new");
        emit("    add rsp, 32");
        emit("    mov [%s], rax", singleton_label(cls));
    }

    // 注册类信息/方法表/字段名表（供运行时动态分派 obj.方法 / obj.字段）
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        if (cls->is_interface) continue;  // 接口是编译期契约，不注册运行时
        int cid = add_strlit(cls->name, strlen(cls->name));
        // atl_class_register(cls, parent)
        emit("    lea rcx, [__atl_str_%d_data]  ; class %s", cid, cls->name);
        if (cls->parent) {
            int pid = add_strlit(cls->parent, strlen(cls->parent));
            emit("    lea rdx, [__atl_str_%d_data]  ; parent %s", pid, cls->parent);
        } else {
            emit("    xor rdx, rdx  ; no parent");
        }
        emit("    sub rsp, 32");
        emit("    call atl_class_register");
        emit("    add rsp, 32");
        // 方法表
        for (size_t j = 0; j < cls->methods.len; j++) {
            SemMethod* m = (SemMethod*)cls->methods.data[j];
            if (!m->name) continue;
            int mid = add_strlit(m->name, strlen(m->name));
            emit("    lea rcx, [__atl_str_%d_data]", cid);
            emit("    lea rdx, [__atl_str_%d_data]  ; method %s", mid, m->name);
            emit("    lea r8, [%s]", method_label(m));
            emit("    sub rsp, 32");
            emit("    call atl_method_register");
            emit("    add rsp, 32");
        }
        // 字段名表（__atl_fields_%zu 在数据段发射）
        if (cls->nfields > 0) {
            emit("    lea rcx, [__atl_str_%d_data]", cid);
            emit("    lea rdx, [__atl_fields_%zu]", i);
            emit("    mov r8, %d  ; nfields", cls->nfields);
            emit("    sub rsp, 32");
            emit("    call atl_class_fields_register");
            emit("    add rsp, 32");
        }
    }

    // 初始化全局变量（顶层 设 x=expr）
    if (g_sem_global_decls.len > 0) {
        Ctx gctx;
        memset(&gctx, 0, sizeof(gctx));
        gctx.temp_base = -8;
        gctx.frame_size = frame;
        for (size_t i = 0; i < g_sem_global_decls.len; i++) {
            AstNode* decl = (AstNode*)g_sem_global_decls.data[i];
            for (size_t j = 0; j < decl->var_names.len; j++) {
                char* vn = (char*)decl->var_names.data[j];
                int gi = sem_find_global(vn);
                if (gi < 0) continue;
                if (j < decl->var_inits.len) {
                    AstNode* init = (AstNode*)decl->var_inits.data[j];
                    if (init) {
                        gen_expr(init, &gctx);
                        emit("    mov [%s], rax  ; 全局 %s", global_label(gi), vn);
                    }
                }
            }
        }
    }

    // 初始化静态字段（类体 静态: 段里的 设 x=expr）
    {
        Ctx sctx;
        memset(&sctx, 0, sizeof(sctx));
        sctx.temp_base = -8;
        sctx.frame_size = frame;
        for (size_t i = 0; i < g_field_inits.len; i++) {
            FieldInitEntry* fe = (FieldInitEntry*)g_field_inits.data[i];
            if (!fe || !fe->init || !fe->is_static) continue;
            SemClass* cls = sem_resolve_class_name(fe->cls);
            if (!cls) continue;
            int fidx = -1;
            for (size_t j = 0; j < cls->static_fields.len; j++) {
                if (strcmp((char*)cls->static_fields.data[j], fe->field) == 0) { fidx = (int)j; break; }
            }
            if (fidx < 0) continue;
            gen_expr(fe->init, &sctx);
            emit("    mov [__atl_static_%d_%d], rax  ; static %s.%s init", cls->id, fidx, fe->cls, fe->field);
        }
    }

    // 按顺序调用入口方法
    for (size_t i = 0; i < g_sem_entries.len; i++) {
        SemEntry* e = (SemEntry*)g_sem_entries.data[i];
        if (!e || !e->cls || !e->method) continue;
        emit("    mov rcx, [%s]  ; this", singleton_label(e->cls));
        // 必须有 32 字节影子空间（被调函数把寄存器参数存到 [rsp..rsp+32)）
        emit("    sub rsp, 32");
        emit("    call %s", method_label(e->method));
        emit("    add rsp, 32");
    }

    // 顶层表达式语句（如 图形.窗口.创建 等）
    if (g_top_exprs.len > 0) {
        Ctx tctx;
        memset(&tctx, 0, sizeof(tctx));
        tctx.func = &g_top_func;   // 顶层虚拟帧：if/loop 内 设 变量可定位
        tctx.locals_bytes = top_locals * 8;
        tctx.temp_base = -(top_locals * 8 + 8);
        tctx.frame_size = frame;
        for (size_t i = 0; i < g_top_exprs.len; i++) {
            AstNode* expr = (AstNode*)g_top_exprs.data[i];
            gen_stmt(expr, &tctx);
        }
    }

    emit("    add rsp, %d", frame);
    emit("    pop rbp");
    emit("    ret");
    emit("");
}

// 主入口
void codegen_emit(FILE* out, Vec* decls) {
    (void)decls;
    g_out = out;

    // 预注册顶层函数名（供 __atl_functab 引用，须在字符串字面量生成前）
    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        if (m->name) add_strlit(m->name, strlen(m->name));
    }
    // 预注册类字段名（供数据段 __atl_fields_%zu 表引用）
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        for (size_t j = 0; j < cls->fields.len; j++) {
            char* fn = (char*)cls->fields.data[j];
            if (fn) add_strlit(fn, strlen(fn));
        }
    }

    // 文件头
    emit("; Atlanage v0.1 generated assembly (NASM win64)");
    emit("default rel");
    emit("");

    emit("section .text");
    emit("");

    // 生成所有函数
    // 类方法（接口方法无实现，跳过）
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        if (cls->is_interface) continue;  // 接口是编译期契约
        for (size_t j = 0; j < cls->methods.len; j++) {
            SemMethod* m = (SemMethod*)cls->methods.data[j];
            gen_function(m);
        }
    }
    // 顶层函数
    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        gen_function(m);
    }
    // 引子
    for (size_t i = 0; i < g_sem_hooks.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
        gen_function(m);
    }
    // lambda
    for (size_t i = 0; i < g_sem_lambdas.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_lambdas.data[i];
        gen_function(m);
    }

    // __atl_main
    gen_main();

    // 数据段
    emit("section .data");
    for (int i = 0; i < g_strlit_count; i++) {
        // 字符串字面量：静态 AtlObj 包装（tag=4 + 指向数据），LIT_STRING 直接引用，
        // 避免每次求值 atl_str 复制；裸数据另发 _data 标签供 char* 参数（类名/字段名/方法名）使用
        emit("__atl_str_%d: dq 4, __atl_str_%d_data  ; ATL_STRING tag=4", i, i);
        emit_no_nl("__atl_str_%d_data: db ", i);
        const char* s = g_strlits[i].data;
        size_t len = g_strlits[i].len;
        if (len == 0) {
            emit_no_nl("0");
        } else {
            for (size_t k = 0; k < len; k++) {
                unsigned char ch = (unsigned char)s[k];
                char buf[16];
                snprintf(buf, sizeof buf, "%d", (int)ch);
                if (k > 0) emit_no_nl(",");
                emit_no_nl(buf);
            }
        }
        // 末尾 0 终止
        emit_no_nl(", 0");
        // 注释附原始字节 hex，便于调试
        fputs("  ;", g_out);
        for (size_t k = 0; k < len; k++) {
            fprintf(g_out, " %02X", (unsigned char)s[k]);
        }
        fputc('\n', g_out);
    }
    // 浮点字面量：8 字节 little-endian
    for (int i = 0; i < g_fplit_count; i++) {
        // 把 double 转 uint64
        union { double d; uint64_t u; } u;
        u.d = g_fplits[i].val;
        emit("__atl_fp_%d: dq 0x%016llx  ; %g", g_fplits[i].id, (unsigned long long)u.u, g_fplits[i].val);
    }
    // 小整数静态单例（DCS 模式：[-128,127]；否则仅 0/1，保持旧基线）
    if (!g_opt.no_fastfn && g_opt.flash != -1) {
        for (int v = -128; v <= 127; v++) {
            if (v < 0) emit("__atl_int_neg%d: dq 2, %d  ; ATL_INT %d", -v, v, v);
            else       emit("__atl_int_%d: dq 2, %d  ; ATL_INT %d", v, v, v);
        }
    } else {
        emit("__atl_int_0: dq 2, 0  ; ATL_INT tag=2, value=0");
        emit("__atl_int_1: dq 2, 1  ; ATL_INT tag=2, value=1");
    }
    // 布尔静态单例（ATL_BOOL tag=1）
    emit("__atl_bool_true: dq 1, 1  ; ATL_BOOL tag=1, value=1");
    emit("__atl_bool_false: dq 1, 0  ; ATL_BOOL tag=1, value=0");
    // 类字段名表（供 atl_class_fields_register）
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        if (cls->nfields <= 0) continue;
        emit("__atl_fields_%zu:", i);
        for (size_t j = 0; j < cls->fields.len; j++) {
            char* fn = (char*)cls->fields.data[j];
            int fid = fn ? add_strlit(fn, strlen(fn)) : -1;
            emit("    dq __atl_str_%d_data  ; field %s", fid, fn ? fn : "?");
        }
        emit("    dq 0  ; 表尾");
    }
    // 顶层函数符号表（供 进程.创建 运行时按名查找线程函数）
    emit("global __atl_functab");
    emit("__atl_functab:");
    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        if (!m->name) continue;
        // 名字字符串已在 codegen_emit 开头预注册
        int id = add_strlit(m->name, strlen(m->name));
        emit("    dq %s, __atl_str_%d_data  ; %s", method_label(m), id, m->name);
    }
    emit("    dq 0, 0  ; 表尾");
    emit("");

    // BSS 段：全局变量 + 类单例
    // __atl_global_0 始终保留（用于未解析的全局引用，作为 null 占位）
    emit("section .bss");
    emit("__atl_global_0: resq 1  ; fallback global (null)");
    for (size_t i = 0; i < g_sem_globals.len; i++) {
        emit("__atl_global_%d: resq 1  ; global var %s", (int)i + 1, (char*)g_sem_globals.data[i]);
    }
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        if (cls->is_interface) continue;  // 接口无 singleton
        emit("%s: resq 1  ; singleton %s", singleton_label(cls), cls->name);
    }
    // 静态字段槽（静态: 段声明的字段，独立全局变量）
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        for (size_t j = 0; j < cls->static_fields.len; j++) {
            emit("__atl_static_%d_%d: resq 1  ; static field %s.%s", cls->id, (int)j, cls->name, (char*)cls->static_fields.data[j]);
        }
    }
    emit("");

    // GC 根区间表（运行时 atl_runtime_init 注册）：全局槽 + 类单例 + 静态字段槽
    // 格式：成对 dq base, byte_len，0,0 结束（全部为 .bss 连续区间）
    {
        long long nglobals = (long long)g_sem_globals.len + 1;  // __atl_global_0..N
        emit("section .data");
        emit("global __atl_gc_roots");
        emit("__atl_gc_roots:");
        emit("    dq __atl_global_0, %lld  ; 全局槽区间 (%d 个)", nglobals * 8, (int)nglobals);
        // 单例/静态字段逐类发射，避免"首标签不存在"的假设
        for (size_t i = 0; i < g_sem_classes.len; i++) {
            SemClass* cls = (SemClass*)g_sem_classes.data[i];
            if (!cls->is_interface) emit("    dq %s, 8  ; singleton %s", singleton_label(cls), cls->name);
        }
        for (size_t i = 0; i < g_sem_classes.len; i++) {
            SemClass* cls = (SemClass*)g_sem_classes.data[i];
            if (cls->static_fields.len > 0) {
                emit("    dq __atl_static_%d_0, %lld  ; static fields %s", cls->id, (long long)cls->static_fields.len * 8, cls->name);
            }
        }
        emit("    dq 0, 0  ; 表尾");
        emit("");
        emit("section .bss");
    }

    // extern 声明
    emit("extern atl_stack_guard");   // GC 安全点/栈守卫
    if (g_opt.fast_otc) emit("extern otc_learn");
    emit("extern gc_push_frame");     // GC 影子栈压帧
    emit("extern gc_pop_frame");      // GC 影子栈弹帧
    emit("extern atl_null");
    emit("extern atl_is_null");
    emit("extern atl_bool");
    emit("extern atl_int");
    emit("extern atl_float");
    emit("extern atl_str");
    emit("extern atl_str_take");
    emit("extern atl_list_new");
    emit("extern atl_instance_new");
    emit("extern atl_ref_new");
    emit("extern atl_func_wrap");
    emit("extern atl_truthy");
    emit("extern atl_to_cstr");
    emit("extern atl_to_str");
    emit("extern atl_add");
    emit("extern atl_sub");
    emit("extern atl_mul");
    emit("extern atl_div");
    emit("extern atl_mod");
    emit("extern atl_neg");
    emit("extern atl_not");
    emit("extern atl_band");
    emit("extern atl_bor");
    emit("extern atl_bxor");
    emit("extern atl_bnot");
    emit("extern atl_shl");
    emit("extern atl_shr");
    emit("extern atl_eq");
    emit("extern atl_ne");
    emit("extern atl_lt");
    emit("extern atl_gt");
    emit("extern atl_le");
    emit("extern atl_ge");
    emit("extern atl_deref");
    emit("extern atl_deref_set");
    emit("extern atl_list_get");
    emit("extern atl_list_set");
    emit("extern atl_list_add");
    emit("extern atl_list_resize");
    emit("extern atl_list_len");
    emit("extern atl_instance_get");
    emit("extern atl_instance_set");
    emit("extern atl_print");
    emit("extern atl_errprint");
    emit("extern atl_input");
    emit("extern atl_num");
    emit("extern atl_chr");
    emit("extern atl_codepoint");
    emit("extern atl_toint");
    emit("extern atl_tofloat");   // T5 浮点解箱默认处理
    emit("extern atl_str_append_self");  // T6 字符串累加器原地追加
    emit("extern atl_str_split_lines");
    emit("extern atl_mem_report");
    emit("extern atl_str_find_from");
    emit("extern atl_dict_get");
    emit("extern atl_dict_set");
    emit("extern atl_fp_bits");
    emit("extern atl_str_from_mem");
    emit("extern atl_format");
    emit("extern atl_millis");
    emit("extern atl_micros");
    emit("extern atl_time_str");
    emit("extern atl_show_one");
    emit("extern atl_show_end");
    emit("extern atl_show_input");
    emit("extern atl_sleep_ms");
    emit("extern atl_str_len");
    emit("extern atl_str_contains");
    emit("extern atl_str_sub");
    emit("extern atl_str_starts");
    emit("extern atl_str_ends");
    emit("extern atl_str_find_count");
    emit("extern atl_str_find_line");
    emit("extern atl_str_find_pos");
    emit("extern atl_str_byte");
    emit("extern atl_str_byte_sub");
    // 字符串方法扩容（介绍2.md）
    emit("extern atl_str_upper");
    emit("extern atl_str_lower");
    emit("extern atl_str_replace");
    emit("extern atl_str_split");
    emit("extern atl_str_trim");
    emit("extern atl_str_repeat");
    emit("extern atl_str_equals");
    // 容器方法扩容（介绍2.md）
    emit("extern atl_list_delete");
    emit("extern atl_list_clear");
    emit("extern atl_list_sort");
    emit("extern atl_list_reverse");
    emit("extern atl_list_contains");
    emit("extern atl_list_find");
    emit("extern atl_contains");
    emit("extern atl_dict_has_key");
    emit("extern atl_dict_delete_key");
    emit("extern atl_dict_keys");
    emit("extern atl_dict_values");
    emit("extern atl_list_map");
    emit("extern atl_list_filter");
    emit("extern atl_list_reduce");
    emit("extern atl_exc_push");
    emit("extern atl_exc_pop");
    emit("extern atl_exc_value");
    emit("extern atl_throw");
    emit("extern atl_rethrow");
    emit("extern atl_sb_clear");
    emit("extern atl_sb_append");
    emit("extern atl_sb_build");
    emit("extern atl_file_create");
    emit("extern atl_mkdir");
    emit("extern atl_file_open");
    emit("extern atl_file_close");
    emit("extern atl_file_write");
    emit("extern atl_file_read");
    emit("extern atl_file_read_lines");
    emit("extern atl_bin_write");
    emit("extern atl_bin_read");
    emit("extern atl_write_bytes");
    emit("extern atl_read_bytes");
    emit("extern atl_file_size");
    emit("extern atl_dir_list");
    emit("extern atl_file_delete");
    emit("extern atl_dir_delete");
    emit("extern atl_file_load_mem");
    emit("extern atl_file_save_mem");
    emit("extern atl_mem_alloc");
    emit("extern atl_mem_free");
    emit("extern atl_mem_realloc");
    emit("extern atl_mem_alloc_exec");
    emit("extern atl_mem_set_exec");
    emit("extern atl_mem_readbyte");
    emit("extern atl_mem_writebyte");
    emit("extern atl_mem_exec");
    emit("extern atl_net_get");
    emit("extern atl_net_post");
    emit("extern atl_net_resolve");
    emit("extern atl_net_ping");
    emit("extern atl_net_alive");
    emit("extern atl_net_get_file");
    emit("extern atl_proc_create");
    emit("extern atl_func_register");
    emit("extern atl_proc_wait");
    emit("extern atl_proc_join");
    emit("extern atl_sync_lock_create");
    emit("extern atl_sync_lock");
    emit("extern atl_sync_unlock");
    emit("extern atl_atomic_inc");
    emit("extern atl_atomic_dec");
    emit("extern atl_thread_id");
    emit("extern atl_sys_exec");
    emit("extern atl_sys_getfn");
    emit("extern atl_sys_call");
    emit("extern atl_chdir");
    emit("extern atl_getcwd");
    emit("extern atl_instance_destroy");
    emit("extern atl_list_add_kv");
    emit("extern atl_bin_write_width");
    emit("extern atl_games_tick");
    emit("extern atl_key_pressed");
    emit("extern atl_json_parse");
    emit("extern atl_json_serialize");
    emit("extern atl_regex_match");
    emit("extern atl_math_add");
    emit("extern atl_math_sub");
    emit("extern atl_math_mul");
    emit("extern atl_math_div");
    emit("extern atl_math_abs");
    emit("extern atl_math_floor");
    emit("extern atl_math_mod");
    emit("extern atl_math_avg");
    emit("extern atl_math_max");
    emit("extern atl_math_min");
    emit("extern atl_listen");
    emit("extern atl_games_run");
    emit("extern atl_method_call");
    // 图形模块(AUI) - 按 介绍.md 命名
    emit("extern atl_gfx_win_create");
    emit("extern atl_gfx_win_close");
    emit("extern atl_gfx_win_title");
    emit("extern atl_gfx_win_size");
    emit("extern atl_gfx_win_fullscreen");
    emit("extern atl_gfx_win_vsync");
    emit("extern atl_gfx_win_fps");
    emit("extern atl_gfx_win_query");
    emit("extern atl_gfx_present");
    emit("extern atl_gfx_poll");
    emit("extern atl_gfx_fb_pixels");
    emit("extern atl_gfx_fb_size");
    emit("extern atl_gfx_clear");
    emit("extern atl_gfx_draw_rect");
    emit("extern atl_gfx_draw_pixel");
    emit("extern atl_gfx_draw_line");
    emit("extern atl_gfx_draw_circle");
    emit("extern atl_gfx_draw_triangle");
    emit("extern atl_gfx_draw_polygon");
    emit("extern atl_gfx_draw_text");
    emit("extern atl_gfx_text_size");
    emit("extern atl_gfx_load_bmp");
    emit("extern atl_gfx_draw_bmp");
    emit("extern atl_gfx_begin_frame");
    emit("extern atl_gfx_end_frame");
    emit("extern atl_gfx_set_current");
    emit("extern atl_gfx_button_reg");
    emit("extern atl_gfx_button_set_text");
    emit("extern atl_gfx_button_set_handler");
    emit("extern atl_gfx_button_render");
    emit("extern atl_gfx_button_handle");
    emit("extern atl_gfx_button_check");
    // GPU 渲染后端: GL 模块 + 内存助手 + VK 模块
    emit("extern atl_gl_window_create");
    emit("extern atl_gl_window_close");
    emit("extern atl_gl_window_show");
    emit("extern atl_gl_window_title");
    emit("extern atl_gl_present");
    emit("extern atl_gl_clear");
    emit("extern atl_gl_poll");
    emit("extern atl_gl_version");
    emit("extern atl_gl_renderer");
    emit("extern atl_gl_getproc");
    emit("extern atl_gl_call");
    emit("extern atl_gl_call_raw");
    emit("extern atl_gl_begin");
    emit("extern atl_gl_end");
    emit("extern atl_gl_vertex");
    emit("extern atl_gl_color");
    emit("extern atl_gl_matrix_mode");
    emit("extern atl_gl_load_identity");
    emit("extern atl_gl_ortho");
    emit("extern atl_gl_rotate");
    emit("extern atl_gl_translate");
    emit("extern atl_gl_scale");
    emit("extern atl_gl_draw_arrays");
    emit("extern atl_gl_text_draw");
    emit("extern atl_gl_set_current");
    emit("extern atl_gl_set_vsync");
    emit("extern atl_gl_present_gdi");
    emit("extern atl_gl_window_size");
    emit("extern atl_gl_msg_pump");
    emit("extern atl_gl_event_take");
    emit("extern atl_gpu_mem_write");
    emit("extern atl_gpu_mem_read");
    emit("extern atl_gpu_mem_zero");
    emit("extern atl_gpu_mem_writef");
    emit("extern atl_gpu_mem_puts");
    emit("extern atl_vk_load");
    emit("extern atl_vk_version");
    emit("extern atl_vk_getproc");
    emit("extern atl_vk_getproc_ldr");
    emit("extern atl_vk_module_handle");
    emit("extern atl_vk_call");
    emit("extern atl_vk_call_raw");
    emit("extern atl_vk_call_addr");
    emit("extern atl_vk_window_create");
    emit("extern atl_vk_window_close");
    emit("extern atl_vk_window_show");
    emit("extern atl_vk_poll");
    emit("extern atl_input_key_down");
    emit("extern atl_input_key_pressed");
    emit("extern atl_input_mouse_pos");
    emit("extern atl_input_mouse_button");
    emit("extern atl_input_sync");
    emit("extern atl_class_register");
    emit("extern atl_method_register");
    emit("extern atl_class_fields_register");
    emit("extern atl_field_get");
    emit("extern atl_field_set");
    emit("extern atl_input_ref");
    emit("extern atl_module_import");
    emit("extern g_argc");
    emit("extern g_argv");
}
