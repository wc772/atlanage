// AST辅助构造与调试
#include "ast.h"

AstNode* ast_new(AstType type, int line, int col) {
    AstNode* n = atl_alloc(sizeof(AstNode));
    memset(n, 0, sizeof(AstNode));
    n->type = type;
    n->line = line;
    n->col = col;
    vec_init(&n->children);
    return n;
}

AstNode* ast_new_from_tok(Token* tok) {
    return ast_new(AST_INVALID, tok ? tok->line : 0, tok ? tok->col : 0);
}

void ast_add_child(AstNode* parent, AstNode* child) {
    vec_push(&parent->children, child);
}

AstNode* ast_literal_int(long long v, int line, int col) {
    AstNode* n = ast_new(AST_LITERAL, line, col);
    n->lit_kind = LIT_INT; n->ival = v;
    return n;
}
AstNode* ast_literal_float(double v, int line, int col) {
    AstNode* n = ast_new(AST_LITERAL, line, col);
    n->lit_kind = LIT_FLOAT; n->fval = v;
    return n;
}
AstNode* ast_literal_str(const char* v, int line, int col) {
    AstNode* n = ast_new(AST_LITERAL, line, col);
    n->lit_kind = LIT_STRING; n->sval = atl_strdup(v);
    return n;
}
AstNode* ast_literal_kind(LitKind k, int line, int col) {
    AstNode* n = ast_new(AST_LITERAL, line, col);
    n->lit_kind = k;
    return n;
}
AstNode* ast_var(const char* name, int line, int col) {
    AstNode* n = ast_new(AST_VAR, line, col);
    n->sval = atl_strdup(name);
    return n;
}
AstNode* ast_binary(int op, AstNode* l, AstNode* r, int line, int col) {
    AstNode* n = ast_new(AST_BINARY, line, col);
    n->op = op; n->lhs = l; n->rhs = r;
    return n;
}
AstNode* ast_unary(int op, AstNode* operand, int line, int col) {
    AstNode* n = ast_new(AST_UNARY, line, col);
    n->op = op; n->operand = operand;
    return n;
}

const char* ast_type_name(AstType t) {
    switch (t) {
        case AST_CLASS: return "CLASS";
        case AST_INTERFACE: return "INTERFACE";
        case AST_FUNC: return "FUNC";
        case AST_HOOK: return "HOOK";
        case AST_ENUM: return "ENUM";
        case AST_STRUCT: return "STRUCT";
        case AST_PACKAGE: return "PACKAGE";
        case AST_VARDECL: return "VARDECL";
        case AST_ASSIGN: return "ASSIGN";
        case AST_IF: return "IF";
        case AST_SELECT: return "SELECT";
        case AST_LOOP: return "LOOP";
        case AST_RETURN: return "RETURN";
        case AST_BREAK: return "BREAK";
        case AST_CONTINUE: return "CONTINUE";
        case AST_WAIT: return "WAIT";
        case AST_INPUT: return "INPUT";
        case AST_DESTROY: return "DESTROY";
        case AST_SHOW: return "SHOW";
        case AST_LISTEN: return "LISTEN";
        case AST_LISTEN_EVENT: return "LISTEN_EVENT";
        case AST_GAMES: return "GAMES";
        case AST_WHEN: return "WHEN";
        case AST_UI_BLOCK: return "UI_BLOCK";
        case AST_ASM: return "ASM";
        case AST_READFILE: return "READFILE";
        case AST_BLOCK: return "BLOCK";
        case AST_ACCESS: return "ACCESS";
        case AST_EXPRSTMT: return "EXPRSTMT";
        case AST_TRY: return "TRY";
        case AST_THROW: return "THROW";
        case AST_BINARY: return "BINARY";
        case AST_UNARY: return "UNARY";
        case AST_LITERAL: return "LITERAL";
        case AST_VAR: return "VAR";
        case AST_MEMBER: return "MEMBER";
        case AST_INDEX: return "INDEX";
        case AST_CALL: return "CALL";
        case AST_METHODCALL: return "METHODCALL";
        case AST_LIST_LIT: return "LIST_LIT";
        case AST_DICT_LIT: return "DICT_LIT";
        case AST_NEW: return "NEW";
        case AST_REF: return "REF";
        case AST_DEREF: return "DEREF";
        case AST_HOOKCALL: return "HOOKCALL";
        case AST_MODCALL: return "MODCALL";
        case AST_LIST_DECL: return "LIST_DECL";
        case AST_ARRAY_DECL: return "ARRAY_DECL";
        case AST_GROUP_DECL: return "GROUP_DECL";
        case AST_RANGE: return "RANGE";
        case AST_PAIR: return "PAIR";
        case AST_COLOR_SUFFIX: return "COLOR_SUFFIX";
        case AST_TRANSFORM: return "TRANSFORM";
        case AST_BUTTON_SUFFIX: return "BUTTON_SUFFIX";
        case AST_BUTTON_HANDLER: return "BUTTON_HANDLER";
        case AST_CASE: return "CASE";
        case AST_ACCESS_LABEL: return "ACCESS_LABEL";
        case AST_ASM_STMT: return "ASM_STMT";
        case AST_ERROR: return "ERROR";
        default: return "?";
    }
}

// 调试打印
static void ast_dump_rec(AstNode* n, int indent, FILE* f) {
    if (!n) { fprintf(f, "%*s<null>\n", indent, ""); return; }
    fprintf(f, "%*s%s", indent, "", ast_type_name(n->type));
    switch (n->type) {
        case AST_LITERAL:
            switch (n->lit_kind) {
                case LIT_INT: fprintf(f, " int=%lld", n->ival); break;
                case LIT_FLOAT: fprintf(f, " float=%g", n->fval); break;
                case LIT_STRING: fprintf(f, " str=\"%s\"", n->sval ? n->sval : ""); break;
                case LIT_TRUE: fprintf(f, " true"); break;
                case LIT_FALSE: fprintf(f, " false"); break;
                case LIT_NULL: fprintf(f, " null"); break;
            }
            break;
        case AST_VAR: fprintf(f, " %s", n->sval ? n->sval : ""); break;
        case AST_BINARY: fprintf(f, " op=%s", tok_type_name((TokenType)n->op)); break;
        case AST_MEMBER: fprintf(f, " .%s", n->member ? n->member : ""); break;
        case AST_CALL: case AST_METHODCALL: case AST_MODCALL:
            if (n->mod_name) fprintf(f, " %s.%s", n->mod_name, n->method_name ? n->method_name : "");
            else if (n->method_name) fprintf(f, " .%s", n->method_name);
            break;
        case AST_CLASS: fprintf(f, " %s", n->cls_name ? n->cls_name : ""); break;
        case AST_FUNC: fprintf(f, " %s", n->fn_name ? n->fn_name : ""); break;
        case AST_HOOK: fprintf(f, " %s", n->hk_name ? n->hk_name : ""); break;
        case AST_HOOKCALL: fprintf(f, " ->%s", n->method_name ? n->method_name : ""); break;
        case AST_BUTTON_HANDLER: fprintf(f, " id=%d text=\"%s\"", n->button_id, n->sval ? n->sval : ""); break;
        default: break;
    }
    fprintf(f, " @%d:%d\n", n->line, n->col);
    for (size_t i = 0; i < n->children.len; i++)
        ast_dump_rec((AstNode*)n->children.data[i], indent + 2, f);
    if (n->lhs) { fprintf(f, "%*s lhs:\n", indent+2, ""); ast_dump_rec(n->lhs, indent+4, f); }
    if (n->rhs) { fprintf(f, "%*s rhs:\n", indent+2, ""); ast_dump_rec(n->rhs, indent+4, f); }
    if (n->operand) { fprintf(f, "%*s op:\n", indent+2, ""); ast_dump_rec(n->operand, indent+4, f); }
    if (n->obj) { fprintf(f, "%*s obj:\n", indent+2, ""); ast_dump_rec(n->obj, indent+4, f); }
    if (n->index) { fprintf(f, "%*s idx:\n", indent+2, ""); ast_dump_rec(n->index, indent+4, f); }
    if (n->cond) { fprintf(f, "%*s cond:\n", indent+2, ""); ast_dump_rec(n->cond, indent+4, f); }
    if (n->then_block) { fprintf(f, "%*s then:\n", indent+2, ""); ast_dump_rec(n->then_block, indent+4, f); }
    if (n->else_block) { fprintf(f, "%*s else:\n", indent+2, ""); ast_dump_rec(n->else_block, indent+4, f); }
    if (n->loop_body) { fprintf(f, "%*s body:\n", indent+2, ""); ast_dump_rec(n->loop_body, indent+4, f); }
    if (n->ret_value) { fprintf(f, "%*s ret:\n", indent+2, ""); ast_dump_rec(n->ret_value, indent+4, f); }
    if (n->fn_body) { fprintf(f, "%*s body:\n", indent+2, ""); ast_dump_rec(n->fn_body, indent+4, f); }
    if (n->base_expr) { fprintf(f, "%*s base:\n", indent+2, ""); ast_dump_rec(n->base_expr, indent+4, f); }
}

void ast_dump(AstNode* n, int indent) {
    ast_dump_rec(n, indent, stdout);
}
