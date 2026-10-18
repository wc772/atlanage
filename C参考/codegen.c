#include <stdarg.h>
#include "codegen.h"
#include "lexer.h"
#include "runtime.h"
#include "atl_lib.h"

static FILE* g_out;
static int g_silent_mode;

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

typedef struct { char* data; size_t len; } StrLit;

static StrLit* g_strlits = NULL;
static int g_strlit_count = 0;
static int g_strlit_cap = 0;

static int add_strlit(const char* s, size_t len) {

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
    int id = g_strlit_count + g_fplit_count;
    g_fplits[g_fplit_count].val = v;
    g_fplits[g_fplit_count].id = id;
    g_fplit_count++;
    return id;
}

typedef struct {
    SemFunc* func;
    SemClass* cls;
    int is_method;
    int this_offset;
    int locals_bytes;
    int temp_base;
    int temp_depth;
    int max_temp_depth;
    int frame_size;
    int loop_break;
    int loop_continue;
    int loop_counter_off;
    int ret_type_kind;
    int raw_mode;
    int in_gfx_block;
    int btn_counter;
    Vec btn_handlers;
} Ctx;

static int g_label_id = 0;

static int g_func_uses_r12 = 0;
static AstNode* g_cur_func_body = NULL;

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

static int new_label(Ctx* c) { (void)c; return g_label_id++; }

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
static const char* modcall_fn_name(int mc);

static int compute_div_magic(long long d, unsigned long long* M_out, int* s_out) {
    if (d <= 1) return 0;

    for (int s = 0; s <= 62; s++) {
        __int128 pow = (__int128)1 << (64 + s);
        __int128 m = (pow + d - 1) / d;
        if (m >= ((__int128)1 << 63)) continue;
        unsigned long long M = (unsigned long long)m;

        long long test_vals[] = {0, 1, d-1, d, d+1, 2*d, -1, -d, -d-1, -2*d,
                                  999999, -999999, 9223372036854775807LL, -9223372036854775807LL};
        int ok = 1;
        for (int i = 0; i < 14 && ok; i++) {
            long long n = test_vals[i];
            __int128 prod = (__int128)n * (__int128)M;
            long long q = (long long)(prod >> (64 + s));
            long long sign = n >> 63;
            q = q - sign;
            if (q != n / d) ok = 0;
        }
        if (ok) {
            *M_out = M;
            *s_out = s;
            return 1;
        }
    }
    return 0;
}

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
    if (e->type == AST_VAR || e->type == AST_LITERAL) return 1;
    if (e->type == AST_INDEX) {

        return 0;
    }
    if (e->type == AST_BINARY || e->type == AST_UNARY) {
        if (e->sem == NULL || ((SemNode*)e->sem)->type_kind != T_INT) {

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

        if (e->operand && e->operand->type == AST_VAR && e->operand->sval && strcmp(e->operand->sval, name) == 0) return 0;
        if (e->operand && !check_expr_uses(e->operand, name)) return 0;
        return 1;
    }
    return 1;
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
        if (s->lhs && !check_expr_uses(s->lhs, name)) return 0;
        return 1;
    }
    if (s->type == AST_RETURN || s->type == AST_VARDECL) {
        return 0;
    }
    return 1;
}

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

static SemLocal* find_loop_counter(AstNode* n, Ctx* ctx) {
    if (!ctx->func) return NULL;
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

    if (!check_expr_uses(n->loop_cond, cand_name)) return NULL;
    if (!check_stmt_uses(n->loop_body, cand_name)) return NULL;
    if (n->loop_step && !check_stmt_uses(n->loop_step, cand_name)) return NULL;
    return cand;
}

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
        gen_int_binary_raw(node, c);
    } else if (node->type == AST_TRANSFORM && node->sem && ((SemNode*)node->sem)->type_kind == T_INT) {

        gen_int_transform_shr(node, c);
    } else if ((node->type == AST_CALL || node->type == AST_METHODCALL || node->type == AST_HOOKCALL)
               && node->sem && ((SemNode*)node->sem)->type_kind == T_INT) {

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

static void gen_int_binary_raw(AstNode* node, Ctx* c) {

    if (node->ival != 0) {
        emit("    mov rax, [rbp + %lld]  ; hoisted invariant", (long long)node->ival);
        return;
    }
    int op = node->op;

    int rhs_kind = 0;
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

        gen_int_value(node->lhs, c);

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
            } else {
                SemNode* rs = (SemNode*)node->rhs->sem;
                emit("    mov rcx, %lld  ; const %s", (long long)rs->ival, node->rhs->sval ? node->rhs->sval : "?");
            }
        }
    } else {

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

            long long divisor = 0;
            if (rhs_kind == 1) divisor = (long long)node->rhs->ival;
            else if (rhs_kind == 3) divisor = ((SemNode*)node->rhs->sem)->ival;
            if (divisor > 0 && (divisor & (divisor - 1)) == 0) {

                int shift = 0;
                long long v = divisor;
                while (v > 1) { shift++; v >>= 1; }
                if (shift == 1) emit("    sar rax, 1");
                else emit("    sar rax, %d", shift);
            } else if (divisor > 1) {

                unsigned long long M = 0;
                int SH = 0;
                if (compute_div_magic(divisor, &M, &SH)) {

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

            long long divisor = 0;
            if (rhs_kind == 1) divisor = (long long)node->rhs->ival;
            else if (rhs_kind == 3) divisor = ((SemNode*)node->rhs->sem)->ival;
            if (divisor > 0 && (divisor & (divisor - 1)) == 0) {

                emit("    and rax, %lld", divisor - 1);
            } else if (divisor > 1) {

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

    gen_expr(node, c);
    emit("    mov rcx, rax");
    emit("    sub rsp, 32");
    emit("    call atl_tofloat");
    emit("    add rsp, 32");
    emit("    movq xmm0, [rax + 8]  ; unbox double");
}

static void gen_box_int_inline(long long v, Ctx* c) {
    int ls = new_label(c);
    int ld = new_label(c);
    emit("    mov rcx, %lld  ; int value", v);
    emit("    mov rax, [atl_gc_bump]");
    emit("    lea rdx, [rax + 24]");
    emit("    cmp rdx, [atl_gc_next]");
    emit("    ja __atl_ialloc_slow_%d", ls);
    emit("    mov [atl_gc_bump], rdx");
    emit("    mov dword [rax], 2  ; ATL_INT");
    emit("    mov dword [rax + 4], 0");
    emit("    mov [rax + 8], rcx");

    emit("    mov r8d, [atl_gc_cur_slot]");
    emit("    lea r9d, [r8d + 1]");
    emit("    mov [atl_gc_cur_slot], r9d");
    emit("    mov r11d, r8d");
    emit("    shr r11d, 6");
    emit("    mov ecx, r8d");
    emit("    and ecx, 63");
    emit("    mov edx, 1");
    emit("    shl rdx, cl");
    emit("    mov r10, [atl_gc_cur_alloc]");
    emit("    or [r10 + r11*8], rdx");
    emit("    mov r10, [atl_gc_cur_mark]");
    emit("    or [r10 + r11*8], rdx");

    emit("    add qword [atl_gc_boxes_alloc], 1");
    emit("    add qword [atl_gc_alloc_since_full], 24");
    emit("    add qword [atl_gc_live_est], 24");
    emit("    jmp __atl_ialloc_done_%d", ld);
    emit("__atl_ialloc_slow_%d:", ls);
    emit("    mov rdx, rcx");
    emit("    mov rcx, 2  ; ATL_INT");
    emit("    sub rsp, 32");
    emit("    call gc_alloc_box_slow");
    emit("    add rsp, 32");
    emit("__atl_ialloc_done_%d:", ld);
}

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

static void gen_int_cmp(AstNode* lhs, AstNode* rhs, Ctx* c) {
    gen_int_value(lhs, c);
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

static int gen_cond_jmp_false(AstNode* cond, Ctx* c, int l_false) {
    if (!cond || cond->type != AST_BINARY) return 0;
    int lt = (cond->lhs && cond->lhs->sem) ? ((SemNode*)cond->lhs->sem)->type_kind : T_UNKNOWN;
    int rt = (cond->rhs && cond->rhs->sem) ? ((SemNode*)cond->rhs->sem)->type_kind : T_UNKNOWN;
    if (lt != T_INT || rt != T_INT) return 0;
    const char* jcc = NULL;
    switch (cond->op) {
        case TOK_EQ: jcc = "jne"; break;
        case TOK_NE: jcc = "je";  break;
        case TOK_LT: jcc = "jge"; break;
        case TOK_GT: jcc = "jle"; break;
        case TOK_LE: jcc = "jg";  break;
        case TOK_GE: jcc = "jl";  break;
        default: return 0;
    }
    gen_int_cmp(cond->lhs, cond->rhs, c);
    emit("    %s __atl_L%d  ; cond false", jcc, l_false);
    return 1;
}

static const char* singleton_label(SemClass* cls) {
    static char buf[256];
    snprintf(buf, sizeof buf, "__atl_singleton_%d", cls->id);
    return buf;
}

static const char* global_label(int idx) {
    static char buf[256];
    snprintf(buf, sizeof buf, "__atl_global_%d", idx);
    return buf;
}

static const char* method_label(SemMethod* m) {
    static char buf[256];
    const char* prefix = "__atl_method_";
    if (m->kind == 1) prefix = "__atl_func_";
    else if (m->kind == 2) prefix = "__atl_hook_";
    else if (m->kind == 3) prefix = "__atl_lambda_";
    snprintf(buf, sizeof buf, "%s%d", prefix, m->id);
    return buf;
}

static const char* method_label_fast(SemMethod* m) {
    static char buf[256];
    const char* prefix = "__atl_method_";
    if (m->kind == 1) prefix = "__atl_func_";
    else if (m->kind == 2) prefix = "__atl_hook_";
    else if (m->kind == 3) prefix = "__atl_lambda_";
    snprintf(buf, sizeof buf, "%s%d__fast", prefix, m->id);
    return buf;
}

static const char* method_label_by_id(int id) {
    static char buf[256];
    snprintf(buf, sizeof buf, "__atl_method_%d", id);
    return buf;
}

static void emit_gc_mask(SemMethod* sm, SemFunc* sf, int is_method,
                         int frame_size, int locals_bytes, int temp_base,
                         int uses_r12) {
    int total_slots = (uses_r12 ? 1 : 0) + frame_size / 8;
    if (total_slots <= 0) return;
    int nwords = (total_slots + 63) / 64;
    if (nwords > 512) nwords = 512;
    unsigned long long words[512];
    for (int i = 0; i < nwords; i++) words[i] = 0;

    #define SET_GC_BIT(k) do { if ((k) >= 0 && (k) < total_slots) words[(k) >> 6] |= 1ull << ((k) & 63); } while (0)

    for (size_t i = 0; i < sf->locals.len; i++) {
        SemLocal* l = (SemLocal*)sf->locals.data[i];
        int off = l->offset;
        if (off > -8) continue;
        int k = (-off) / 8 - 1;
        if (l->type_kind != T_INT && l->type_kind != T_FLOAT) SET_GC_BIT(k);
        else if (l->type_cls != NULL) SET_GC_BIT(k);
    }

    if (is_method) {
        int off = -(locals_bytes + 8);
        int k = (-off) / 8 - 1;
        SET_GC_BIT(k);
    }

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

static void gen_expr(AstNode* node, Ctx* c) {
    if (!node) { emit("    xor rax, rax  ; null node"); return; }
    switch (node->type) {
        case AST_LITERAL: {
            switch (node->lit_kind) {
                case LIT_INT: {
                    long long v = (long long)node->ival;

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
                        gen_box_int_inline(v, c);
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

                        emit("    mov rcx, [rbp + %d]  ; %s (int local)", s->offset, node->sval);
                        emit("    sub rsp, 32");
                        emit("    call atl_int");
                        emit("    add rsp, 32");
                    } else if (s->type_kind == T_FLOAT) {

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

                    if (node->sval && strcmp(node->sval, "时间") == 0) {
                        emit("    sub rsp, 32");
                        emit("    call atl_time_str");
                        emit("    add rsp, 32");
                    } else {
                        emit("    xor rax, rax  ; builtin var %s", node->sval ? node->sval : "?");
                    }
                    break;
                case SN_CONST: {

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

            int op = node->op;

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
                    default: goto no_fold;
                }
                emit("    mov rcx, %lld", r);
                emit("    sub rsp, 32");
                emit("    call %s", is_bool ? "atl_bool" : "atl_int");
                emit("    add rsp, 32");
                break;
            }
            no_fold:;

            int lt = (node->lhs && node->lhs->sem) ? ((SemNode*)node->lhs->sem)->type_kind : T_UNKNOWN;
            int rt = (node->rhs && node->rhs->sem) ? ((SemNode*)node->rhs->sem)->type_kind : T_UNKNOWN;

            if (lt == T_INT && rt == T_INT) {
                int is_arith = (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR ||
                                op == TOK_SLASH || op == TOK_PERCENT);
                int is_bit = (op == TOK_AMP || op == TOK_BOR || op == TOK_BXOR ||
                              op == TOK_SHL || op == TOK_SHR);
                int is_cmp = (op == TOK_EQ || op == TOK_NE || op == TOK_LT ||
                              op == TOK_GT || op == TOK_LE || op == TOK_GE);

                if (is_arith || is_bit) {
                    gen_int_binary_raw(node, c);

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

            if ((lt == T_FLOAT || rt == T_FLOAT) &&
                (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR || op == TOK_SLASH)) {
                gen_float_value(node, c);
                emit("    movq rcx, xmm0");
                emit("    sub rsp, 32");
                emit("    call atl_float");
                emit("    add rsp, 32");
                break;
            }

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
                case TOK_AMP:     fn = "atl_band"; break;
                case TOK_BOR:     fn = "atl_bor"; break;
                case TOK_BXOR:    fn = "atl_bxor"; break;
                case TOK_SHL:     fn = "atl_shl"; break;
                case TOK_SHR:     fn = "atl_shr"; break;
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

                            int t_old = temp_alloc(c);
                            emit("    mov rax, %s  ; %s (int)", addr, operand->sval);
                            emit("    mov [rbp + %d], rax  ; save old", t_old);
                            if (op == TOK_INC) emit("    inc rax");
                            else                 emit("    dec rax");
                            emit("    mov %s, rax  ; %s %s (int)", addr, operand->sval, op == TOK_INC ? "++" : "--");

                            emit("    mov rcx, [rbp + %d]  ; return old (int)", t_old);
                            emit("    sub rsp, 32");
                            emit("    call atl_int");
                            emit("    add rsp, 32");
                            temp_free(c, 1);
                            break;
                        }

                        int t_old = temp_alloc(c);
                        emit("    mov rax, %s  ; %s", addr, operand->sval);
                        emit("    mov [rbp + %d], rax  ; save old", t_old);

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

                        emit("    mov rax, [rbp + %d]  ; return old", t_old);
                        temp_free(c, 1);
                        break;
                    }
                }

                emit("    xor rax, rax  ; ++ unresolvable");
                break;
            }
            gen_expr(node->operand, c);
            const char* fn = NULL;
            switch (op) {
                case TOK_NOT:   fn = "atl_not"; break;
                case TOK_MINUS: fn = "atl_neg"; break;
                case TOK_STAR:  fn = "atl_deref"; break;
                case TOK_TILDE: fn = "atl_bnot"; break;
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

            SemNode* s = (SemNode*)node->sem;
            if (!s) {
                gen_expr(node->obj, c);

                break;
            }

            if (node->is_null_safe && s->kind == SN_MEM_FIELD) {
                gen_expr(node->obj, c);
                int t_obj = temp_alloc(c);
                emit("    mov [rbp + %d], rax  ; ?. obj", t_obj);
                int l_null = new_label(c);
                int l_end = new_label(c);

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

                    emit("    movsxd rcx, dword [g_argc]");
                    emit("    sub rsp, 32");
                    emit("    call atl_int");
                    emit("    add rsp, 32");
                    break;
                }
                case SN_MEM_ENUM: {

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

                    if (s->offset >= 0) {

                        if (node->obj && node->obj->type == AST_VAR &&
                            ((SemNode*)node->obj->sem) && ((SemNode*)node->obj->sem)->kind == SN_CLASS) {

                            emit("    xor rax, rax");
                        } else {
                            gen_expr(node->obj, c);
                            emit("    mov rax, [rax + 8]   ; inst");
                            emit("    mov rax, [rax + 8]   ; field_vals");
                            emit("    mov rax, [rax + %d]  ; field %s", s->offset * 8, node->member);
                        }
                    } else {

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

                    emit("    mov rax, [__atl_static_%d_%d]  ; static field %s", s->cls->id, s->offset, node->member ? node->member : "?");
                    break;
                }
                case SN_GLOBAL: {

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

            if (node->obj && node->obj->type == AST_VAR && node->obj->sval &&
                strcmp(node->obj->sval, "参数") == 0) {
                gen_expr(node->index, c);
                emit("    mov rax, [rax + 8]   ; index (int)");
                emit("    mov rcx, rax");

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

                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call atl_str");
                emit("    add rsp, 32");
                emit("__atl_L%d:", l_end);
                break;
            }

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

            gen_call(node, c);
            if (node->sem && ((SemNode*)node->sem)->type_kind == T_INT) {
                emit("    mov rcx, rax");
                emit("    sub rsp, 32");
                emit("    call atl_int");
                emit("    add rsp, 32");
            }
            break;
        case AST_MODCALL:

            gen_call(node, c);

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

                int id = add_strlit(s->cls->name, strlen(s->cls->name));
                emit("    lea rcx, [__atl_str_%d_data]", id);
                emit("    mov rdx, %d", s->cls->nfields);
                emit("    sub rsp, 32");
                emit("    call atl_instance_new");
                emit("    add rsp, 32");

                int t = temp_alloc(c);
                emit("    mov [rbp + %d], rax  ; save instance", t);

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

                    int* slots = (int*)atl_alloc(sizeof(int) * (nargs + 1));
                    for (int i = 0; i < nargs; i++) {
                        gen_expr((AstNode*)node->new_args.data[i], c);
                        slots[i] = temp_alloc(c);
                        emit("    mov [rbp + %d], rax  ; ctor arg%d", slots[i], i);
                    }

                    emit("    mov rcx, [rbp + %d]  ; this", t);

                    const char* regs[] = {"rdx", "r8", "r9"};
                    for (int i = 0; i < nargs && i < 3; i++) {
                        emit("    mov %s, [rbp + %d]  ; arg%d", regs[i], slots[i], i+1);
                    }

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

            break;
        case AST_DEREF:

            gen_expr(node->operand, c);
            break;
        case AST_RANGE:

            gen_expr(node->lhs, c);
            break;
        case AST_FUNC: {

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

            gen_show_node(node, c);
            break;
        }

        case AST_PAIR: {

            gen_expr(node->pair_left, c);
            break;
        }
        case AST_COLOR_SUFFIX: {

            AstNode* base = node->base_expr;
            if (base && base->type == AST_MODCALL) {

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

                        AstNode* nm = ast_literal_str(na->sval, na->line, na->col);
                        vec_push(&base->args, nm);
                        vec_push(&base->args, na->lhs);
                    }
                }
                gen_expr(base, c);

                base->args.len = orig_len;
            } else {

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

            int btn_id = node->button_id;
            int reg_n_args = 6;
            int reg_slots[6] = {0};

            int id_slot = temp_alloc(c);
            emit("    mov qword [rbp + %d], %d  ; btn id", id_slot, btn_id);
            reg_slots[0] = id_slot;

            for (int i = 0; i < n_args && i < 4; i++) {
                reg_slots[i+1] = slots[i];
            }

            if (n_args > 4) {
                reg_slots[5] = slots[4];
            } else {

                int clr_slot = temp_alloc(c);
                emit("    mov qword [rbp + %d], 0  ; btn color fallback", clr_slot);
                reg_slots[5] = clr_slot;
            }
            if (n_args > 5) {
                reg_slots[6 <= 5 ? 6 : 5] = slots[5];
            }

            {
                const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
                int total = 32 + 16;
                if (total % 16 != 0) total = (total + 15) & ~15;
                emit("    sub rsp, %d", total);

                for (int i = 0; i < reg_n_args && i < 4; i++) {
                    emit("    mov %s, [rbp + %d]", regs[i], reg_slots[i]);
                }

                emit("    mov qword [rsp + 32], 0  ; text = NULL");
                emit("    call atl_gfx_button_reg");
                emit("    add rsp, %d", total);
            }

            for (int i = 0; i < sp; i++) temp_free(c, 1);
            temp_free(c, 1);
            if (n_args <= 4) temp_free(c, 1);
            free(slots);
            break;
        }
        case AST_TRANSFORM: {

            int tk = (node->sem) ? ((SemNode*)node->sem)->type_kind : T_UNKNOWN;
            if (tk == T_INT) {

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

                    gen_int_transform_shr(node, c);
                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_int");
                    emit("    add rsp, 32");
                }
            } else {

                gen_expr(node->to_expr, c);
            }
            break;
        }
        default:
            emit("    xor rax, rax  ; unhandled expr %d", node->type);
            break;
    }
}

static void gen_store(AstNode* lhs, Ctx* c) {
    if (!lhs) return;
    if (lhs->type == AST_VAR) {
        SemNode* s = (SemNode*)lhs->sem;
        if (!s) { emit("    ; store: no sem"); return; }
        switch (s->kind) {
            case SN_LOCAL:
                if (s->type_kind == T_INT) {

                    emit("    mov rcx, rax");
                    emit("    sub rsp, 32");
                    emit("    call atl_toint");
                    emit("    add rsp, 32");
                    emit("    mov rax, [rax + 8]  ; unbox int for store");
                    emit("    mov [rbp + %d], rax  ; %s (int)", s->offset, lhs->sval);
                } else if (s->type_kind == T_FLOAT) {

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

            emit("    mov [__atl_static_%d_%d], rax  ; static field %s", s->cls->id, s->offset, lhs->member ? lhs->member : "?");
        } else if (s && s->kind == SN_GLOBAL) {

            emit("    mov [%s], rax  ; pkg global %s", global_label(s->offset), lhs->member ? lhs->member : "?");
        } else {
            emit("    ; store member: unhandled");
        }
        return;
    }
    emit("    ; store: unhandled lhs %d", lhs->type);
}

static void gen_call_seq(Ctx* c, const char* target_label, int n_args, int* arg_slots, int is_method) {

    int stack_args = n_args > 4 ? n_args - 4 : 0;
    int stack_bytes = stack_args * 8;
    int total = 32 + stack_bytes;

    if (total % 16 != 0) total = (total + 15) & ~15;
    emit("    sub rsp, %d", total);

    for (int i = 4; i < n_args; i++) {
        emit("    mov rax, [rbp + %d]", arg_slots[i]);
        emit("    mov [rsp + %d], rax", 32 + (i - 4) * 8);
    }

    const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
    for (int i = 0; i < n_args && i < 4; i++) {
        emit("    mov %s, [rbp + %d]", regs[i], arg_slots[i]);
    }
    (void)is_method;
    emit("    call %s", target_label);
    emit("    add rsp, %d", total);
}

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
        gen_int_value((AstNode*)node->args.data[i], c);
        slots[i] = temp_alloc(c);
        emit("    mov [rbp + %d], rax  ; fast arg %d", slots[i], i);
    }
    if (callee->kind == 0) {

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
        gen_expr((AstNode*)node->args.data[i], c);
        slots[i] = temp_alloc(c);
        emit("    mov [rbp + %d], rax  ; otc arg %d", slots[i], i);
    }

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
        case MC_MOD_IMPORT:       return "atl_module_import";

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

        case MC_GL_TEXT_DRAW:    return "atl_gl_text_draw";
        case MC_GL_SET_CURRENT:  return "atl_gl_set_current";
        case MC_GL_SET_VSYNC:    return "atl_gl_set_vsync";
    case MC_GL_PRESENT_GDI: return "atl_gl_present_gdi";
        case MC_GL_WIN_SIZE:       return "atl_gl_window_size";
        case MC_GL_MSG_PUMP:       return "atl_gl_msg_pump";
        case MC_GL_EVENT_TAKE:     return "atl_gl_event_take";
        case MC_STR_CONTAINS:      return "atl_contains";

        case MC_INPUT_KEY_DOWN:    return "atl_input_key_down";
        case MC_INPUT_KEY_PRESSED:  return "atl_input_key_pressed";
        case MC_INPUT_MOUSE_POS:    return "atl_input_mouse_pos";
        case MC_INPUT_MOUSE_BUTTON: return "atl_input_mouse_button";
        case MC_INPUT_SYNC:         return "atl_input_sync";

        case MC_GPU_MEM_WRITE:   return "atl_gpu_mem_write";
        case MC_GPU_MEM_READ:    return "atl_gpu_mem_read";
        case MC_GPU_MEM_ZERO:    return "atl_gpu_mem_zero";
        case MC_GPU_MEM_WRITEF:  return "atl_gpu_mem_writef";
        case MC_GPU_MEM_PUTS:    return "atl_gpu_mem_puts";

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

        SemFunc* hsf = h->sem_func;
        int* slots = (int*)atl_alloc(sizeof(int) * (n_args + 1));
        for (int i = 0; i < n_args; i++) {
            int param_kind = T_UNKNOWN;
            if (hsf && i < hsf->nparams && i < (int)hsf->locals.len) {
                SemLocal* pl = (SemLocal*)hsf->locals.data[i];
                param_kind = pl->type_kind;
            }
            AstNode* arg = (AstNode*)node->args.data[i];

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

    if (node->type == AST_MODCALL && (!s || s->kind == SN_MODCALL)) {

        if (!s) { emit("    xor rax, rax  ; modcall no sem"); return; }

        int n_second = (int)node->second_args.len;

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

        int* slots = (int*)atl_alloc(sizeof(int) * (total_n_args + 1));
        int slot_pos = 0;

        for (int i = 0; i < n_second; i++) {
            gen_expr((AstNode*)node->second_args.data[i], c);
            slots[slot_pos] = temp_alloc(c);
            emit("    mov [rbp + %d], rax", slots[slot_pos]);
            slot_pos++;
        }

        if (need_implicit_id) {
            emit("    lea rax, [__atl_int_0]  ; implicit window id = 0 (use current)");
            slots[slot_pos] = temp_alloc(c);
            emit("    mov [rbp + %d], rax", slots[slot_pos]);
            slot_pos++;
        }

        for (int i = 0; i < n_args; i++) {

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

        const char* fn = modcall_fn_name(s->modcall_id);
        int is_list_arg = (s->modcall_id == MC_MATH_AVG || s->modcall_id == MC_MATH_MAX || s->modcall_id == MC_MATH_MIN);
        int is_proc_create = (s->modcall_id == MC_PROC_CREATE);
        int is_polygon = (s->modcall_id == MC_GFX_DRAW_POLYGON);
        if (fn) {
            if (is_list_arg || is_proc_create || is_polygon) {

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

                    emit("    mov rcx, [rbp + %d]  ; fn name", slots[main_start + 0]);
                    emit("    mov rdx, [rbp + %d]  ; args list", t_list);
                } else if (is_polygon) {

                    emit("    mov rcx, [rbp + %d]", slots[0]);
                    emit("    mov rdx, [rbp + %d]  ; coords list", t_list);
                    emit("    xor r8, r8  ; color = NULL");
                    emit("    xor r9, r9  ; filled = NULL");
                    emit("    sub rsp, 32");
                    emit("    call %s", fn);
                    emit("    add rsp, 32");
                    for (int i = 0; i < total_n_args; i++) temp_free(c, 1);
                    free(slots);
                    if (node->block_arg) {   }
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

                const char* regs[4] = { "rcx", "rdx", "r8", "r9" };
                int stack_args = total_n_args > 4 ? total_n_args - 4 : 0;
                int total = 32 + stack_args * 8;
                if (total % 16 != 0) total = (total + 15) & ~15;
                emit("    sub rsp, %d", total);

                for (int i = 4; i < total_n_args; i++) {
                    emit("    mov rax, [rbp + %d]", slots[i]);
                    emit("    mov [rsp + %d], rax", 32 + (i - 4) * 8);
                }

                for (int i = 0; i < total_n_args && i < 4; i++) {
                    emit("    mov %s, [rbp + %d]", regs[i], slots[i]);
                }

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

        for (int i = 0; i < total_n_args; i++) temp_free(c, 1);
        free(slots);

        if (node->block_arg) {
            int saved_ret = temp_alloc(c);
            int saved_old = temp_alloc(c);
            emit("    mov [rbp + %d], rax", saved_ret);

            emit("    mov rcx, rax");
            emit("    sub rsp, 32");
            emit("    call atl_gfx_set_current");
            emit("    add rsp, 32");
            emit("    mov [rbp + %d], rax", saved_old);

            {
                int saved_block_win = g_gfx_block_win_off;
                if (s->modcall_id == MC_GL_WIN_CREATE)
                    g_gfx_block_win_off = saved_ret;

                c->in_gfx_block = 1;
                gen_stmt(node->block_arg, c);
                c->in_gfx_block = 0;
                g_gfx_block_win_off = saved_block_win;
            }

            emit("    mov rcx, [rbp + %d]", saved_old);
            emit("    sub rsp, 32");
            emit("    call atl_gfx_set_current");
            emit("    add rsp, 32");

            emit("    mov rax, [rbp + %d]", saved_ret);
            temp_free(c, 2);
        }
        return;
    }

    if (!s) { emit("    xor rax, rax  ; call no sem"); return; }

    int has_this = (s->kind == SN_METHOD);
    int total_args = n_args + (has_this ? 1 : 0);

    int* slots = (int*)atl_alloc(sizeof(int) * (total_args + 1 + 32));
    int slot_idx = 0;

    SemFunc* target_sf = NULL;
    if (s->kind == SN_METHOD || s->kind == SN_FUNC || s->kind == SN_PKGFUNC) {
        SemMethod* target_m = find_target_method_by_id(s->target_id);
        if (target_m) target_sf = target_m->sem_func;
    }

    if (has_this) {
        if (node->type == AST_METHODCALL && node->obj) {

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

            emit("    mov rax, [rbp + %d]  ; this (implicit)", c->this_offset);
        } else if (s->cls) {

            emit("    mov rax, [%s]  ; this", singleton_label(s->cls));
        } else {
            emit("    xor rax, rax  ; no this");
        }
        slots[slot_idx++] = temp_alloc(c);
        emit("    mov [rbp + %d], rax", slots[slot_idx - 1]);
    }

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
            total_args = slot_idx;
        }

        if (dm && dm->vararg && (int)n_args > dm->nparams) {

            int fixed = dm->nparams - 1;
            int extra = (int)n_args - fixed;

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

            for (int i = fixed + 1; i < (int)n_args; i++) temp_free(c, 1);
            total_args = has_this + fixed + 1;
        }
    }

    if (s->kind == SN_BUILTIN) {

        const char* fn = NULL;
        int is_void = 0;
        int special_arg_setup = 0;
        int input_ref_done = 0;
        switch (s->builtin_id) {
            case B_PRINT:   fn = "atl_print"; is_void = 1; special_arg_setup = 1; break;
            case B_ERRPRINT: fn = "atl_errprint"; is_void = 1; special_arg_setup = 1; break;
            case B_INPUT:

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

        } else if (special_arg_setup) {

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

        temp_free(c, total_args);
        free(slots);
        return;
    }

    if (s->kind == SN_STRMETHOD) {
        const char* fn = NULL;
        switch (s->strmethod_id) {
            case SM_LEN:        fn = "atl_str_len"; break;
            case SM_CONTAINS:   fn = "atl_contains"; break;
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

            case SM_UPPER:      fn = "atl_str_upper"; break;
            case SM_LOWER:      fn = "atl_str_lower"; break;
            case SM_REPLACE:    fn = "atl_str_replace"; break;
            case SM_SPLIT:      fn = "atl_str_split"; break;
            case SM_TRIM:       fn = "atl_str_trim"; break;
            case SM_REPEAT:     fn = "atl_str_repeat"; break;
            case SM_EQUALS:     fn = "atl_str_equals"; break;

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

            case SM_LIST_MAP:      fn = "atl_list_map"; break;
            case SM_LIST_FILTER:   fn = "atl_list_filter"; break;
            case SM_LIST_REDUCE:   fn = "atl_list_reduce"; break;
            default: fn = NULL; break;
        }
        if (fn) {

            int new_n = n_args + 1;
            int* new_slots = (int*)atl_alloc(sizeof(int) * (new_n + 1));

            gen_expr(node->obj, c);
            new_slots[0] = temp_alloc(c);
            emit("    mov [rbp + %d], rax", new_slots[0]);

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
            temp_free(c, 1);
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

    if (s->kind == SN_LAMBDA) {

        emit("    mov rax, [rbp + %d]  ; lambda var", s->offset);
        emit("    mov rax, [rax + 8]   ; fn_addr");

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

    if (s->kind == SN_DISPATCH) {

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

            const char* mname = node->type == AST_METHODCALL ? node->method_name : NULL;
            int mid = mname ? add_strlit(mname, strlen(mname)) : -1;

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

        gen_expr(node->type == AST_METHODCALL ? node->obj : node->callee, c);
        int t_obj = temp_alloc(c);
        emit("    mov [rbp + %d], rax", t_obj);

        const char* mname = node->type == AST_METHODCALL ? node->method_name : NULL;
        int mid = mname ? add_strlit(mname, strlen(mname)) : -1;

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
        return;
    }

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
        const char* cname = NULL;
        if (node->type == AST_METHODCALL) cname = node->method_name;
        else if (node->callee && node->callee->type == AST_VAR) cname = node->callee->sval;
        warn_at(node->line, node->col, "调用目标未找到「%s」(kind=%d id=%d)，返回空",
                cname ? cname : "?", s->kind, s->target_id);
        emit("    xor rax, rax  ; call target not found: kind=%d id=%d", s->kind, s->target_id);
    }

    if (node->block_arg) gen_stmt(node->block_arg, c);
    temp_free(c, total_args);
    free(slots);
}

static void gen_show_node(AstNode* node, Ctx* c) {
    if (node->show_end) {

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

        int t_w = temp_alloc(c);
        int t_h = temp_alloc(c);
        emit("    mov qword [rbp + %d], 0", t_w);
        emit("    mov qword [rbp + %d], 0", t_h);
        if (node->show_has_size && node->show_w_expr) {
            gen_expr(node->show_w_expr, c);
            emit("    mov rax, [rax + 8]");
            emit("    mov [rbp + %d], rax", t_w);
        }
        if (node->show_has_size && node->show_h_expr) {
            gen_expr(node->show_h_expr, c);
            emit("    mov rax, [rax + 8]");
            emit("    mov [rbp + %d], rax", t_h);
        }

        emit("    mov rcx, [rbp + %d]", t_list);
        emit("    mov rdx, [rbp + %d]", t_w);
        emit("    mov r8, [rbp + %d]", t_h);
        emit("    sub rsp, 32");
        emit("    call atl_show_input");
        emit("    add rsp, 32");
        temp_free(c, 3);
    } else {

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

static void licm_collect_assigned(AstNode* node, Vec* names) {
    if (!node) return;
    switch (node->type) {
        case AST_ASSIGN:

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
            licm_collect_assigned(node->lhs, names);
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

            if (node->block_arg) licm_collect_assigned(node->block_arg, names);
            break;
        case AST_FUNC:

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

static int licm_name_in_set(const char* name, Vec* names) {
    if (!name) return 0;
    for (size_t i = 0; i < names->len; i++) {
        if (strcmp((char*)names->data[i], name) == 0) return 1;
    }
    return 0;
}

static int licm_is_invariant(AstNode* node, Vec* assigned) {
    if (!node) return 1;
    switch (node->type) {
        case AST_LITERAL:
            return 1;
        case AST_VAR:

            return !licm_name_in_set(node->sval, assigned);
        case AST_BINARY: {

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
            if (op == TOK_MINUS || op == TOK_NOT)
                return licm_is_invariant(node->operand, assigned);
            return 0;
        }
        default:

            return 0;
    }
}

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

            licm_find_hoistable(node->loop_cond, assigned, hoist_list);
            licm_find_hoistable(node->loop_body, assigned, hoist_list);
            licm_find_hoistable(node->loop_step, assigned, hoist_list);
            return;
        case AST_BINARY:

            if (node->ival == 0 &&
                node->sem && ((SemNode*)node->sem)->type_kind == T_INT &&
                licm_is_invariant(node, assigned)) {

                int op = node->op;
                if (op == TOK_SLASH || op == TOK_PERCENT || op == TOK_STAR) {
                    vec_push(hoist_list, node);
                    return;
                }
            }

            licm_find_hoistable(node->lhs, assigned, hoist_list);
            licm_find_hoistable(node->rhs, assigned, hoist_list);
            return;
        case AST_CALL:
        case AST_METHODCALL:
        case AST_HOOKCALL:
        case AST_MODCALL:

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

static int licm_hoist_loop(AstNode* loop_body, AstNode* loop_cond, AstNode* loop_step,
                           AstNode* loop_init, Ctx* c) {
    Vec assigned;
    vec_init(&assigned);

    licm_collect_assigned(loop_body, &assigned);
    licm_collect_assigned(loop_cond, &assigned);
    licm_collect_assigned(loop_step, &assigned);
    licm_collect_assigned(loop_init, &assigned);

    Vec hoist_list;
    vec_init(&hoist_list);
    licm_find_hoistable(loop_body, &assigned, &hoist_list);
    licm_find_hoistable(loop_cond, &assigned, &hoist_list);

    int count = 0;
    for (size_t i = 0; i < hoist_list.len; i++) {
        AstNode* expr = (AstNode*)hoist_list.data[i];
        if (count >= 16) break;

        int slot = temp_alloc(c);
        if (!g_silent_mode) {

            gen_int_value(expr, c);
            emit("    mov [rbp + %d], rax  ; hoisted invariant", slot);
            expr->ival = slot;
        }
        count++;
    }

    vec_free(&assigned);
    vec_free(&hoist_list);
    return count;
}

static void gen_stmt(AstNode* node, Ctx* c) {
    if (!node) return;
    switch (node->type) {
        case AST_BLOCK:
            for (size_t i = 0; i < node->children.len; i++)
                gen_stmt((AstNode*)node->children.data[i], c);
            break;
        case AST_VARDECL: {

            for (size_t i = 0; i < node->var_names.len; i++) {
                char* vn = (char*)node->var_names.data[i];
                if (i < node->var_inits.len) {
                    AstNode* init = (AstNode*)node->var_inits.data[i];
                    if (init) {

                        SemLocal* l = NULL;
                        for (size_t k = 0; k < (c->func ? c->func->locals.len : 0); k++) {
                            SemLocal* ll = (SemLocal*)c->func->locals.data[k];
                            if (strcmp(ll->name, vn) == 0) { l = ll; break; }
                        }
                        if (l && (l->type_kind == T_INT ||
                                  (c->raw_mode && l->type_kind != T_FLOAT))) {
                            gen_int_value(init, c);
                            emit("    mov [rbp + %d], rax  ; 设 %s (int)", l->offset, vn);
                        } else if (l && l->type_kind == T_FLOAT) {
                            gen_float_value(init, c);
                            emit("    movsd [rbp + %d], xmm0  ; 设 %s (float)", l->offset, vn);
                        } else if (l) {
                            gen_expr(init, c);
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

                if (node->lhs && (node->lhs->type == AST_HOOKCALL || node->lhs->type == AST_CALL ||
                                  node->lhs->type == AST_MODCALL)) {
                    gen_expr(node->lhs, c);
                    gen_store(node->rhs, c);
                } else if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sem &&
                           ((SemNode*)node->lhs->sem)->kind == SN_LOCAL &&
                           ((SemNode*)node->lhs->sem)->type_kind == T_FLOAT) {

                    gen_float_value(node->rhs, c);
                    emit("    movsd [rbp + %d], xmm0  ; %s (float)",
                         ((SemNode*)node->lhs->sem)->offset, node->lhs->sval);
                } else if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sem &&
                           ((SemNode*)node->lhs->sem)->kind == SN_LOCAL &&
                           (((SemNode*)node->lhs->sem)->type_kind == T_INT || c->raw_mode)) {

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

                    gen_int_value(node->rhs, c);
                    emit("    mov [rbp + %d], rax  ; %s (int)",
                         ((SemNode*)node->lhs->sem)->offset, node->lhs->sval);
                } else {

                    if (node->rhs && node->rhs->type == AST_CALL &&
                        node->rhs->args.len == 1 && node->rhs->callee &&
                        strcmp(node->rhs->callee->sval, "写入文件") == 0) {
                        gen_expr(node->rhs->args.data[0], c);
                        int t_p2 = temp_alloc(c);
                        emit("    mov [rbp + %d], rax  ; 路径", t_p2);
                        emit("    mov rcx, rax");
                        emit("    sub rsp, 32");
                        emit("    call atl_file_create");
                        emit("    add rsp, 32");
                        int t_h2 = temp_alloc(c);
                        emit("    mov [rbp + %d], rax  ; 句柄", t_h2);
                        gen_expr(node->lhs, c);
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

                    gen_expr(node->rhs, c);
                    gen_store(node->lhs, c);
                }
            } else if (op == TOK_PLUSEQ || op == TOK_MINUSEQ) {

                if (node->lhs && node->lhs->type == AST_VAR && node->lhs->sem &&
                    ((SemNode*)node->lhs->sem)->kind == SN_LOCAL &&
                    (((SemNode*)node->lhs->sem)->type_kind == T_INT || c->raw_mode)) {
                    int off = ((SemNode*)node->lhs->sem)->offset;

                    if (off == c->loop_counter_off && node->rhs &&
                        node->rhs->type == AST_LITERAL && node->rhs->lit_kind == LIT_INT) {
                        emit("    %s r12, %lld  ; %s (counter)",
                             op == TOK_PLUSEQ ? "add" : "sub",
                             (long long)node->rhs->ival, node->lhs->sval);
                        emit("    mov [rbp + %d], r12  ; 保存点", off);
                        break;
                    }
                    gen_int_value(node->rhs, c);
                    emit("    mov rcx, rax");
                    emit("    mov rax, [rbp + %d]  ; %s (int)", off, node->lhs->sval);
                    if (op == TOK_PLUSEQ) emit("    add rax, rcx");
                    else                   emit("    sub rax, rcx");
                    emit("    mov [rbp + %d], rax  ; %s (int)", off, node->lhs->sval);
                } else {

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

            int l_end = new_label(c);

            if (node->subject) {
                gen_expr(node->subject, c);
                int t_subj = temp_alloc(c);
                emit("    mov [rbp + %d], rax", t_subj);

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

            int saved_counter = c->loop_counter_off;
            if (saved_counter != 0) {
                emit("    mov [rbp + %d], r12  ; spill outer counter", saved_counter);
            }
            SemLocal* ctr = find_loop_counter(node, c);
            if (ctr) {
                c->loop_counter_off = ctr->offset;
                g_func_uses_r12 = 1;
            } else {
                c->loop_counter_off = 0;
            }

            switch (node->loop_kind) {
                case LOOP_INFINITE: {
                    int n_hoisted = licm_hoist_loop(node->loop_body, NULL, NULL, NULL, c);
                    emit("__atl_L%d:", l_start);
                    gen_stmt(node->loop_body, c);
                    emit("    jmp __atl_L%d", l_start);
                    emit("__atl_L%d:", l_continue);
                    emit("__atl_L%d:", l_break);
                    temp_free(c, n_hoisted);
                    break;
                }
                case LOOP_COUNT: {

                    int t_count = temp_alloc(c);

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

                    gen_expr(node->loop_cond, c);
                    int t_list = temp_alloc(c);
                    emit("    mov [rbp + %d], rax", t_list);

                    emit("    mov rcx, [rbp + %d]", t_list);
                    emit("    sub rsp, 32");
                    emit("    call atl_str_len");
                    emit("    add rsp, 32");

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

                    if (node->loop_item && node->loop_item->sval) {
                        const char* iname = node->loop_item->sval;
                        SemLocal* l = NULL;
                        for (size_t k = 0; k < (c->func ? c->func->locals.len : 0); k++) {
                            SemLocal* ll = (SemLocal*)c->func->locals.data[k];
                            if (strcmp(ll->name, iname) == 0) { l = ll; break; }
                        }
                        if (l) {
                            if (node->loop_item2 && node->loop_item2->sval) {

                                int t_pair = temp_alloc(c);
                                emit("    mov [rbp + %d], rax  ; pair", t_pair);
                                emit("    mov rax, [rax + 8]   ; pair->as.list");
                                emit("    mov rax, [rax]       ; items (AtlObj**)");
                                emit("    mov rax, [rax]       ; items[0] = key");
                                emit("    mov [rbp + %d], rax  ; %s (key)", l->offset, iname);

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

                    int n_hoisted = licm_hoist_loop(node->loop_body, node->loop_cond, NULL, NULL, c);
                    emit("__atl_L%d:", l_start);
                    gen_stmt(node->loop_body, c);
                    emit("__atl_L%d:", l_continue);
                    if (node->loop_cond) {
                        if (!gen_cond_jmp_false(node->loop_cond, c, l_start)) {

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
                    gen_int_value(node->ret_value, c);
                } else {
                    gen_expr(node->ret_value, c);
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

            if (!c->raw_mode) {
                int t_ret = temp_alloc(c);
                emit("    mov [rbp + %d], rax  ; save return value", t_ret);
                emit("    sub rsp, 32");
                emit("    call gc_pop_frame");
                emit("    add rsp, 32");
                emit("    mov rax, [rbp + %d]  ; restore return value", t_ret);
                temp_free(c, 1);
            }
            emit("    mov rsp, rbp");

            if (g_func_uses_r12) {
                emit("    sub rsp, 8");
                emit("    pop r12  ; T3 counter restore");
            }
            emit("    pop rbp");
            emit("    ret");
            break;
        }
        case AST_BREAK:
            emit("    jmp __atl_L%d", c->loop_break);
            break;
        case AST_CONTINUE:
            emit("    jmp __atl_L%d", c->loop_continue);
            break;
        case AST_WAIT: {

            gen_expr(node->wait_expr, c);
            int t_wait = temp_alloc(c);
            emit("    mov [rbp + %d], rax  ; wait value", t_wait);
            emit("    mov rcx, rax");
            emit("    sub rsp, 32");
            emit("    call atl_truthy");
            emit("    add rsp, 32");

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

            gen_expr(node, c);
            if (node->in_target) {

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

            SemNode* s = (SemNode*)node->sem;
            SemClass* cls = s ? s->cls : NULL;
            if (node->operand) gen_expr(node->operand, c);
            else emit("    xor rax, rax");
            int t_obj = temp_alloc(c);
            emit("    mov [rbp + %d], rax  ; destroy target", t_obj);

            if (s && s->target_id != 0) {
                emit("    mov rcx, [rbp + %d]  ; this", t_obj);
                emit("    sub rsp, 32");
                emit("    call %s", method_label_by_id(s->target_id));
                emit("    add rsp, 32");
            }

            emit("    mov rcx, [rbp + %d]", t_obj);
            emit("    sub rsp, 32");
            emit("    call atl_instance_destroy");
            emit("    add rsp, 32");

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
        case AST_TRY: {

            int t_jb = temp_alloc(c);
            for (int i = 1; i < 4; i++) temp_alloc(c);
            int t_flag = temp_alloc(c);
            int l_ret = new_label(c);
            int l_branch = new_label(c);
            int l_catch = new_label(c);
            int l_fin = new_label(c);
            int l_done = new_label(c);

            emit("    lea rax, [rbp + %d]  ; ExcFrame", t_jb);
            emit("    mov [rax + 0], rsp");
            emit("    lea rcx, [__atl_L%d]", l_ret);
            emit("    mov [rax + 8], rcx");
            emit("    mov [rax + 16], rbp");
            emit("    mov rdx, [rel atl_exc_top]");
            emit("    mov [rax + 24], rdx");
            emit("    mov [rel atl_exc_top], rax");
            emit("    xor eax, eax  ; 首次进入");
            emit("    jmp __atl_L%d  ; → 分支点", l_branch);
            emit("__atl_L%d:  ; 异常返回点（atl_throw 恢复 rsp 后跳回这里）", l_ret);
            emit("    mov eax, 1  ; 异常到达");
            emit("__atl_L%d:  ; 分支点", l_branch);
            if (node->catch_block) {

                emit("    test eax, eax");
                emit("    jnz __atl_L%d  ; 异常 → 捕获", l_catch);
            } else {

                emit("    mov [rbp + %d], eax  ; exc flag", t_flag);
                emit("    test eax, eax");
                emit("    jnz __atl_L%d  ; 异常 → 跳过 body", l_catch);
            }
            if (node->then_block) gen_stmt(node->then_block, c);
            emit("    sub rsp, 32");
            emit("    call atl_exc_pop  ; 正常退出 try");
            emit("    add rsp, 32");
            if (node->catch_block) {
                if (node->finally_block) {
                    emit("    jmp __atl_L%d  ; 正常路径 → 最终", l_fin);
                } else {
                    emit("    jmp __atl_L%d  ; 正常路径 → 结束", l_done);
                }
            }
            emit("__atl_L%d:  ; 捕获/异常路径", l_catch);
            if (node->catch_block) {

                if (node->catch_var && node->sem) {
                    SemNode* ts = (SemNode*)node->sem;
                    if (ts->kind == SN_LOCAL) {
                        emit("    sub rsp, 32");
                        emit("    call atl_exc_value");
                        emit("    add rsp, 32");
                        emit("    mov [rbp + %d], rax  ; %s = 错误对象", ts->offset, node->catch_var);
                    }
                }
                if (node->catch_block) gen_stmt(node->catch_block, c);
            }
            if (node->finally_block) {
                emit("__atl_L%d:  ; 最终", l_fin);
                if (node->finally_block) gen_stmt(node->finally_block, c);
            }
            if (!node->catch_block) {

                emit("    mov eax, [rbp + %d]", t_flag);
                emit("    test eax, eax");
                emit("    jz __atl_L%d  ; 正常路径", l_done);
                emit("    sub rsp, 32");
                emit("    call atl_rethrow  ; 异常 → 重抛");
                emit("    add rsp, 32");
            }
            emit("__atl_L%d:  ; try 语句结束", l_done);
            temp_free(c, 5);
            break;
        }
        case AST_LISTEN: {

            if (node->listen_cond && node->listen_cond->type == AST_LIST_LIT) {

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

            int l_skip = new_label(c);
            emit("    test rax, rax");
            emit("    jz __atl_L%d  ; 条件为假跳过 body", l_skip);
            if (node->listen_body) gen_stmt(node->listen_body, c);
            emit("__atl_L%d:", l_skip);
            break;
        }
        case AST_LISTEN_EVENT: {

            AstNode* cc = node->call_node;
            if (!cc) { emit("    xor rax, rax  ; listen event no call node"); break; }
            SemNode* cs = (SemNode*)cc->sem;

            int nargs = (int)cc->args.len;
            int* slots = (int*)atl_alloc(sizeof(int) * (nargs > 0 ? nargs : 1));
            for (int ai = 0; ai < nargs; ai++) {
                AstNode* arg = (AstNode*)cc->args.data[ai];

                if (ai == 3 && g_gfx_block_win_off != 0)
                    emit("    mov rax, [rbp + %d]  ; block window id", g_gfx_block_win_off);
                else
                    gen_expr(arg, c);
                slots[ai] = temp_alloc(c);
                emit("    mov [rbp + %d], rax", slots[ai]);
            }

            SemMethod* tm = NULL;
            if (cs && cs->kind == SN_FUNC) tm = find_target_method_by_id(cs->target_id);
            if (tm) gen_call_seq(c, method_label(tm), nargs, slots, 0);
            else emit("    xor rax, rax  ; 事件订阅目标 __事件订阅 未找到");
            for (int i = 0; i < nargs; i++) temp_free(c, 1);
            free(slots);
            break;
        }
        case AST_WHEN: {

            AstNode* cw = node->call_node;
            if (!cw) { emit("    xor rax, rax  ; when no call node"); break; }
            SemNode* csw = (SemNode*)cw->sem;

            int nargs_w = (int)cw->args.len;
            int* slots_w = (int*)atl_alloc(sizeof(int) * (nargs_w > 0 ? nargs_w : 1));
            for (int ai = 0; ai < nargs_w; ai++) {
                gen_expr((AstNode*)cw->args.data[ai], c);
                slots_w[ai] = temp_alloc(c);
                emit("    mov [rbp + %d], rax", slots_w[ai]);
            }

            SemMethod* tmw = NULL;
            if (csw && csw->kind == SN_FUNC) tmw = find_target_method_by_id(csw->target_id);
            if (tmw) gen_call_seq(c, method_label(tmw), nargs_w, slots_w, 0);
            else emit("    xor rax, rax  ; 控件事件目标 __控件事件 未找到");
            for (int i = 0; i < nargs_w; i++) temp_free(c, 1);
            free(slots_w);
            break;
        }
        case AST_GAMES: {

            int l_start = new_label(c);
            int saved_break = c->loop_break;
            int saved_continue = c->loop_continue;

            c->loop_break = l_start + 1;
            c->loop_continue = l_start;
            emit("__atl_L%d:  ; games frame loop", l_start);
            if (node->games_body) gen_stmt(node->games_body, c);
            c->loop_break = saved_break;
            c->loop_continue = saved_continue;
            emit("    sub rsp, 32");
            emit("    call atl_games_tick");
            emit("    add rsp, 32");
            emit("    jmp __atl_L%d", l_start);
            emit("__atl_L%d:  ; games end", l_start + 1);
            break;
        }
        case AST_ASM: {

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

            if (!node->rf_path || !node->rf_body) break;

            int path_id = add_strlit(node->rf_path, strlen(node->rf_path));
            emit("    lea rcx, [__atl_str_%d_data]", path_id);
            emit("    sub rsp, 32");
            emit("    call atl_str");
            emit("    add rsp, 32");
            emit("    mov rcx, rax  ; path (AtlObj*)");

            emit("    sub rsp, 32");
            emit("    call atl_file_read");
            emit("    add rsp, 32");
            int t_content = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_content);

            emit("    mov rcx, [rbp + %d]", t_content);
            emit("    sub rsp, 32");
            emit("    call atl_str_split_lines");
            emit("    add rsp, 32");
            int t_list = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_list);

            emit("    mov rcx, [rbp + %d]", t_list);
            emit("    sub rsp, 32");
            emit("    call atl_list_len");
            emit("    add rsp, 32");
            emit("    mov rax, [rax + 8]  ; 取整数值");
            int t_len = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_len);

            emit("    xor rax, rax");
            int t_idx = temp_alloc(c);
            emit("    mov [rbp + %d], rax", t_idx);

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

            if (c->func) {
                for (size_t k = 0; k < (c->func ? c->func->locals.len : 0); k++) {
                    SemLocal* ll = (SemLocal*)c->func->locals.data[k];
                    if (strcmp(ll->name, "s") == 0) {
                        emit("    mov [rbp + %d], rax  ; s", ll->offset);
                        break;
                    }
                }
            }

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

            AstNode* inner = node->operand;
            if (inner &&
                (inner->type == AST_CALL || inner->type == AST_METHODCALL ||
                 inner->type == AST_HOOKCALL || inner->type == AST_MODCALL)) {
                gen_call(inner, c);

            } else {
                gen_expr(inner, c);
            }
            break;
        }
        case AST_HOOKCALL: {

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

                gen_store(node->lhs, c);
            }
            break;
        }
        case AST_LIST_DECL:
        case AST_ARRAY_DECL:
        case AST_GROUP_DECL: {

            if (node->arr_init) {
                gen_expr(node->arr_init, c);
            } else {

                emit("    sub rsp, 32");
                emit("    call atl_list_new");
                emit("    add rsp, 32");
            }

            if (node->arr_size > 0 && node->type == AST_LIST_DECL) {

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

            vec_push(&c->btn_handlers, node);
            break;
        }
        default:

            if ((node->type == AST_CALL || node->type == AST_METHODCALL ||
                 node->type == AST_HOOKCALL || node->type == AST_MODCALL) &&
                node->sem && ((SemNode*)node->sem)->type_kind == T_INT) {
                gen_call(node, c);

            } else if ((node->type == AST_CALL || node->type == AST_METHODCALL ||
                        node->type == AST_HOOKCALL || node->type == AST_MODCALL) &&
                       node->sem && ((SemNode*)node->sem)->type_kind != T_INT) {

                gen_call(node, c);
            } else {
                gen_expr(node, c);
            }
            break;
    }
}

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

    g_func_uses_r12 = 0;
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
    emit("    push rbp");
    emit("    mov rbp, rsp");
    if (g_func_uses_r12) emit("    push r12  ; T3 counter save (fast)");
    emit("    sub rsp, %d", c.frame_size);

    int nparams = sf->nparams;
    if (c.is_method) {

        emit("    mov [rbp + %d], rcx  ; this (fast passthrough)", c.this_offset);
        const char* regs4[4] = { "rdx", "r8", "r9", "r10" };
        for (int i = 0; i < nparams && i < 4; i++) {
            SemLocal* l = (SemLocal*)sf->locals.data[i];
            emit("    mov [rbp + %d], %s  ; fast param %s", l->offset, regs4[i], l->name);
        }
    } else {

        const char* regs4[4] = { "rcx", "rdx", "r8", "r9" };
        for (int i = 0; i < nparams && i < 4; i++) {
            SemLocal* l = (SemLocal*)sf->locals.data[i];
            emit("    mov [rbp + %d], %s  ; fast param %s", l->offset, regs4[i], l->name);
        }
    }

    emit("    sub rsp, 32");
    emit("    call atl_stack_guard");
    emit("    add rsp, 32");

    gen_stmt(func->fn_body, &c);

    emit("    xor rax, rax  ; fast default return 0");
    emit("    mov rsp, rbp");
    if (g_func_uses_r12) {
        emit("    sub rsp, 8");
        emit("    pop r12  ; T3 counter restore (fast)");
    }
    emit("    pop rbp");
    emit("    ret");
    emit("");
}

static void gen_function(SemMethod* sm) {
    AstNode* func = sm->func;
    SemFunc* sf = sm->sem_func;
    if (!sf) {
        sf = (SemFunc*)func->sem;
    }
    if (!sf) return;

    g_func_uses_r12 = 0;

    Ctx c;
    memset(&c, 0, sizeof(c));
    c.func = sf;
    c.cls = sm->owner;
    c.is_method = (sm->kind == 0);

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
    g_cur_func_body = func->fn_body;
    gen_stmt(func->fn_body, &c);

    for (size_t i = 0; i < c.btn_handlers.len; i++) {
        AstNode* h = (AstNode*)c.btn_handlers.data[i];
        if (h->fn_body) gen_stmt(h->fn_body, &c);
    }
    g_silent_mode = old_silent;

    int temp_slots = c.max_temp_depth;
    if (temp_slots < 1) temp_slots = 1;
    if (temp_slots > 4096) {
        fprintf(stderr, "错误: 函数 %s 表达式嵌套过深 (temp_slots=%d > 4096)\n",
                sm->name ? sm->name : "<匿名>", temp_slots);
        atl_sys_exit(1);
    }

    int frame = c.locals_bytes + (c.is_method ? 8 : 0) + temp_slots * 8;
    frame = (frame + 15) & ~15;
    c.frame_size = frame;

    memset(&c, 0, sizeof(c));
    c.func = sf;
    c.cls = sm->owner;
    c.is_method = (sm->kind == 0);
    c.ret_type_kind = sm->ret_type_kind;
    c.locals_bytes = (int)sf->locals.len * 8;
    if (c.is_method) {
        c.this_offset = -(c.locals_bytes + 8);
        c.temp_base = c.this_offset - 8;
    } else {
        c.this_offset = 0;
        c.temp_base = -(c.locals_bytes + 8);
    }
    c.frame_size = frame;

    emit_gc_mask(sm, sf, c.is_method, c.frame_size, c.locals_bytes, c.temp_base, g_func_uses_r12);

    emit("; ===== %s %s (temp_slots=%d) =====", sm->kind == 0 ? "method" : (sm->kind == 1 ? "func" : (sm->kind == 2 ? "hook" : "lambda")), sm->name ? sm->name : "<anon>", temp_slots);
    emit("global %s", method_label(sm));
    emit("%s:", method_label(sm));
    emit("    push rbp");
    emit("    mov rbp, rsp");

    if (g_func_uses_r12) emit("    push r12  ; T3 counter save");
    emit("    sub rsp, %d", c.frame_size);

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

    emit("    sub rsp, 32");
    emit("    call atl_stack_guard");
    emit("    add rsp, 32");
    emit("    mov rcx, rbp");
    emit("    lea rdx, [__gc_mask_%d]", sm->id);
    emit("    sub rsp, 32");
    emit("    call gc_push_frame");
    emit("    add rsp, 32");

    gen_stmt(func->fn_body, &c);

    if (c.btn_handlers.len > 0) {
        int lbl_skip = new_label(&c);
        emit("    jmp __atl_btn_done_%d  ; skip button handlers", lbl_skip);
        for (size_t i = 0; i < c.btn_handlers.len; i++) {
            AstNode* h = (AstNode*)c.btn_handlers.data[i];
            emit("__atl_btn_handler_L%d:", h->btn_lbl);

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

    if (c.ret_type_kind == T_INT) {
        emit("    xor rax, rax  ; default return 0 (int)");
    } else {
        emit("    sub rsp, 32");
        emit("    call atl_null");
        emit("    add rsp, 32");
    }
    emit("    sub rsp, 32");
    emit("    call gc_pop_frame");
    emit("    add rsp, 32");
    emit("    mov rsp, rbp");

    if (g_func_uses_r12) {
        emit("    sub rsp, 8");
        emit("    pop r12  ; T3 counter restore");
    }
    emit("    pop rbp");
    emit("    ret");
    emit("");

    if (!g_opt.no_fastfn && g_opt.flash != -1 &&
        sf->dom_closed && sf->nparams <= 4 &&
        sm->kind != 2 && sm->kind != 3 && !sm->is_ctor) {
        gen_function_fast(sm);
    }
}

static void gen_main(void) {
    emit("; ===== __atl_main =====");
    emit("global __atl_main");
    emit("__atl_main:");
    emit("    push rbp");
    emit("    mov rbp, rsp");

    int top_locals = (int)g_top_func.locals.len;
    int frame = 32 + top_locals * 8;
    if (g_sem_global_decls.len > 0 || g_top_exprs.len > 0) {
        Ctx measure;
        memset(&measure, 0, sizeof(measure));
        measure.func = &g_top_func;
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

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        if (cls->is_interface) continue;
        int id = add_strlit(cls->name, strlen(cls->name));
        emit("    lea rcx, [__atl_str_%d_data]  ; %s", id, cls->name);
        emit("    mov rdx, %d  ; nfields", cls->nfields);

        emit("    sub rsp, 32");
        emit("    call atl_instance_new");
        emit("    add rsp, 32");
        emit("    mov [%s], rax", singleton_label(cls));
    }

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        if (cls->is_interface) continue;
        int cid = add_strlit(cls->name, strlen(cls->name));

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

        if (cls->nfields > 0) {
            emit("    lea rcx, [__atl_str_%d_data]", cid);
            emit("    lea rdx, [__atl_fields_%zu]", i);
            emit("    mov r8, %d  ; nfields", cls->nfields);
            emit("    sub rsp, 32");
            emit("    call atl_class_fields_register");
            emit("    add rsp, 32");
        }
    }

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

    for (size_t i = 0; i < g_sem_entries.len; i++) {
        SemEntry* e = (SemEntry*)g_sem_entries.data[i];
        if (!e || !e->cls || !e->method) continue;
        emit("    mov rcx, [%s]  ; this", singleton_label(e->cls));

        emit("    sub rsp, 32");
        emit("    call %s", method_label(e->method));
        emit("    add rsp, 32");
    }

    if (g_top_exprs.len > 0) {
        Ctx tctx;
        memset(&tctx, 0, sizeof(tctx));
        tctx.func = &g_top_func;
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

void codegen_emit(FILE* out, Vec* decls) {
    (void)decls;
    g_out = out;

    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        if (m->name) add_strlit(m->name, strlen(m->name));
    }

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        for (size_t j = 0; j < cls->fields.len; j++) {
            char* fn = (char*)cls->fields.data[j];
            if (fn) add_strlit(fn, strlen(fn));
        }
    }

    emit("; Atlanage v0.1 generated assembly (NASM win64)");
    emit("default rel");
    emit("");

    emit("section .text");
    emit("");

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        if (cls->is_interface) continue;
        for (size_t j = 0; j < cls->methods.len; j++) {
            SemMethod* m = (SemMethod*)cls->methods.data[j];
            gen_function(m);
        }
    }

    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        gen_function(m);
    }

    for (size_t i = 0; i < g_sem_hooks.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_hooks.data[i];
        gen_function(m);
    }

    for (size_t i = 0; i < g_sem_lambdas.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_lambdas.data[i];
        gen_function(m);
    }

    gen_main();

    emit("section .data");
    for (int i = 0; i < g_strlit_count; i++) {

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

        emit_no_nl(", 0");

        fputs("  ;", g_out);
        for (size_t k = 0; k < len; k++) {
            fprintf(g_out, " %02X", (unsigned char)s[k]);
        }
        fputc('\n', g_out);
    }

    for (int i = 0; i < g_fplit_count; i++) {

        union { double d; uint64_t u; } u;
        u.d = g_fplits[i].val;
        emit("__atl_fp_%d: dq 0x%016llx  ; %g", g_fplits[i].id, (unsigned long long)u.u, g_fplits[i].val);
    }

    if (!g_opt.no_fastfn && g_opt.flash != -1) {
        for (int v = -128; v <= 127; v++) {
            if (v < 0) emit("__atl_int_neg%d: dq 2, %d  ; ATL_INT %d", -v, v, v);
            else       emit("__atl_int_%d: dq 2, %d  ; ATL_INT %d", v, v, v);
        }
    } else {
        emit("__atl_int_0: dq 2, 0  ; ATL_INT tag=2, value=0");
        emit("__atl_int_1: dq 2, 1  ; ATL_INT tag=2, value=1");
    }

    emit("__atl_bool_true: dq 1, 1  ; ATL_BOOL tag=1, value=1");
    emit("__atl_bool_false: dq 1, 0  ; ATL_BOOL tag=1, value=0");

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

    emit("global __atl_functab");
    emit("__atl_functab:");
    for (size_t i = 0; i < g_sem_funcs.len; i++) {
        SemMethod* m = (SemMethod*)g_sem_funcs.data[i];
        if (!m->name) continue;

        int id = add_strlit(m->name, strlen(m->name));
        emit("    dq %s, __atl_str_%d_data  ; %s", method_label(m), id, m->name);
    }
    emit("    dq 0, 0  ; 表尾");
    emit("");

    emit("section .bss");
    emit("__atl_global_0: resq 1  ; fallback global (null)");
    for (size_t i = 0; i < g_sem_globals.len; i++) {
        emit("__atl_global_%d: resq 1  ; global var %s", (int)i + 1, (char*)g_sem_globals.data[i]);
    }
    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        if (cls->is_interface) continue;
        emit("%s: resq 1  ; singleton %s", singleton_label(cls), cls->name);
    }

    for (size_t i = 0; i < g_sem_classes.len; i++) {
        SemClass* cls = (SemClass*)g_sem_classes.data[i];
        for (size_t j = 0; j < cls->static_fields.len; j++) {
            emit("__atl_static_%d_%d: resq 1  ; static field %s.%s", cls->id, (int)j, cls->name, (char*)cls->static_fields.data[j]);
        }
    }
    emit("");

    {
        long long nglobals = (long long)g_sem_globals.len + 1;
        emit("section .data");
        emit("global __atl_gc_roots");
        emit("__atl_gc_roots:");
        emit("    dq __atl_global_0, %lld  ; 全局槽区间 (%d 个)", nglobals * 8, (int)nglobals);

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

    emit("extern atl_stack_guard");
    if (g_opt.fast_otc) emit("extern otc_learn");
    emit("extern gc_push_frame");
    emit("extern gc_pop_frame");
    emit("extern gc_alloc_box_slow");
    emit("extern atl_gc_bump");
    emit("extern atl_gc_next");
    emit("extern atl_gc_cur_alloc");
    emit("extern atl_gc_cur_mark");
    emit("extern atl_gc_cur_slot");
    emit("extern atl_gc_boxes_alloc");
    emit("extern atl_gc_alloc_since_full");
    emit("extern atl_gc_live_est");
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
    emit("extern atl_tofloat");
    emit("extern atl_str_append_self");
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

    emit("extern atl_str_upper");
    emit("extern atl_str_lower");
    emit("extern atl_str_replace");
    emit("extern atl_str_split");
    emit("extern atl_str_trim");
    emit("extern atl_str_repeat");
    emit("extern atl_str_equals");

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
    emit("extern atl_exc_top");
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
