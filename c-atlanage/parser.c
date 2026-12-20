// Atlanage递归下降语法分析器
#include "parser.h"

// 递归下降解析器内部状态
typedef struct {
    Lexer  lex;
    int    had_error;
    Vec*   out_decls;
    int    no_pair;  // 1=禁用 `:` 尺寸对语法(用于选择/情况 上下文,避免吞掉情况标签后的冒号)
    AstNode* last_btn_suffix;
    int    saw_listen_event;  // 监听形态三: 程序含 监听(事件:...) → parse_program 末尾注入事件订阅运行时
} PState;

// 前向声明
static AstNode* parse_call_arg(PState* p);
static AstNode* parse_decl(PState* p);
static AstNode* parse_class(PState* p);
static AstNode* parse_func_decl(PState* p);
static AstNode* parse_func_decl_ctor(PState* p);
static AstNode* parse_statement_inner(PState* p);
static AstNode* parse_statement(PState* p);
static AstNode* parse_block(PState* p);
static AstNode* parse_expr(PState* p);
static AstNode* parse_vardecl(PState* p);
static AstNode* parse_show_node(PState* p);
static AstNode* parse_interface(PState* p);
static int is_ui_ctor(AstNode* node);  // 控件构造器判断(行/列/标签/按钮/输入框 或 界面.*)

// 辅助
static Token* cur(PState* p) { return &p->lex.cur; }
static TokenType cur_type(PState* p) { return p->lex.cur.type; }
static int check(PState* p, TokenType t) { return p->lex.cur.type == t; }
static int accept(PState* p, TokenType t) {
    if (p->lex.cur.type == t) { lexer_next(&p->lex); return 1; }
    return 0;
}
static Token* expect(PState* p, TokenType t, const char* what) {
    if (p->lex.cur.type != t) {
        error_tok(&p->lex.cur, "期望 %s 但得到 '%s'", what, tok_type_name(p->lex.cur.type));
        return &p->lex.cur;
    }
    Token* tok = &p->lex.cur;
    lexer_next(&p->lex);
    return tok;
}
static void advance(PState* p) { lexer_next(&p->lex); }

// 判断token是否可作为"名字"（变量名/参数名/方法名/字段名）
// Atlanage允许某些关键字在特定上下文作名字：设 列表=... / 进程.创建(...)
static int is_name_token(TokenType t) {
    switch (t) {
        case TOK_IDENT:
        case TOK_LIST: case TOK_ARRAY: case TOK_GROUP:
        case TOK_CREATE: case TOK_WAIT: case TOK_FUNC:
        case TOK_TIME_KW: case TOK_SHOW: case TOK_LISTEN:
        case TOK_READFILE: case TOK_ASM: case TOK_RETURN:
        case TOK_PUBLIC: case TOK_PRIVATE: case TOK_PROTECTED:
            return 1;
        default:
            return 0;
    }
}

// 期望一个名字（标识符或允许的关键字）
static char* expect_name(PState* p, const char* what) {
    if (is_name_token(cur_type(p))) {
        char* name = atl_strdup(tok_text(cur(p)));
        advance(p);
        return name;
    }
    error_tok(cur(p), "杂鱼~ 期望 %s 但得到 '%s' 哦~", what, tok_type_name(cur_type(p)));
    return atl_strdup("");
}

// panic mode: 跳到下一个分号或右大括号
static void synchronize(PState* p) {
    while (cur_type(p) != TOK_EOF) {
        if (cur_type(p) == TOK_SEMI) { advance(p); return; }
        if (cur_type(p) == TOK_RBRACE) return;
        advance(p);
    }
}

// 入口
void parse_program(Parser* P, const char* src, size_t len, Vec* out_decls) {
    PState p;
    memset(&p, 0, sizeof(p));
    p.out_decls = out_decls;
    lexer_init(&p.lex, src, len);
    lexer_next(&p.lex);
    while (cur_type(&p) != TOK_EOF) {
        AstNode* d = parse_decl(&p);
        if (d) vec_push(out_decls, d);
        else { synchronize(&p); }
    }
    if (p.saw_listen_event) {
        static const char* inj =
            "设 g_event_subs = [];\n"
            "声明 __事件订阅(事件ID, 键过滤器, 回调, 窗口){ g_event_subs.添加([事件ID, 键过滤器, 回调, 窗口]); 返回值 1; };\n"
            "声明 __输入处理(){ 设 buf = 内存.分配(32); 内存.写字节(buf, 0, 0); 内存.写字节(buf, 4, 0); 设 wins = []; 设 subs = g_event_subs; 设 i = 0; 循环(i < subs.个数()){ 设 win = subs[i][3]; 如果(win > 0){ 设 j = 0; 设 found = 0; 循环(j < wins.个数()){ 如果(wins[j] == win){ found = 1; }; j = j + 1; }; 如果(found == 0){ wins.添加(win); }; }; i = i + 1; }; 设 k = 0; 循环(k < wins.个数()){ 设 win2 = wins[k]; 循环{ 设 r = GL.事件.轮询(win2, buf, 0); 如果(r == 0){ 跳出; }; 设 etype = 内存.读字节(buf, 0); 设 ekey = 内存.读字节(buf, 4); 设 m = 0; 循环(m < subs.个数()){ 设 rec2 = subs[m]; 如果(rec2[3] == win2 && rec2[0] == etype){ 设 fk = rec2[1]; 设 mk = fk; 如果(mk >= 97 && mk <= 122){ mk = mk - 32; }; 如果(fk == 0 || mk == ekey){ 设 cb = rec2[2]; cb(); }; }; m = m + 1; }; 如果(r != 1){ 跳出; }; }; k = k + 1; }; 输入.同步(); 返回值 1; };\n";
        for (size_t ci = 0; ci < out_decls->len; ci++) {
            AstNode* cd = (AstNode*)out_decls->data[ci];
            if (cd->type == AST_FUNC) {
                if (cd->fn_name && (strcmp(cd->fn_name, "__事件订阅") == 0 ||
                                    strcmp(cd->fn_name, "__输入处理") == 0))
                    error_at(cd->line, cd->col, "函数名「%s」是事件订阅运行时保留名", cd->fn_name);
            } else if (cd->type == AST_VARDECL) {
                for (size_t vj = 0; vj < cd->var_names.len; vj++) {
                    const char* vn = (const char*)cd->var_names.data[vj];
                    if (vn && strcmp(vn, "g_event_subs") == 0)
                        error_at(cd->line, cd->col, "全局变量名「g_event_subs」是事件订阅运行时保留名");
                }
            }
        }
        Parser ip; memset(&ip, 0, sizeof(ip));
        Vec extra; vec_init(&extra);
        parse_program(&ip, inj, strlen(inj), &extra);
        for (size_t ei = 0; ei < extra.len; ei++)
            vec_push(out_decls, extra.data[ei]);
    }
    P->had_error = p.had_error;
}

AstNode* parse_file(const char* src, size_t len, Vec* out_decls) {
    Parser P; memset(&P, 0, sizeof(P));
    parse_program(&P, src, len, out_decls);
    return out_decls->len ? (AstNode*)out_decls->data[0] : NULL;
}

// 顶层声明
static AstNode* parse_decl(PState* p) {
    TokenType t = cur_type(p);
    switch (t) {
        case TOK_CLASS:    return parse_class(p);
        case TOK_INTERFACE: return parse_interface(p);
        case TOK_DECLARE:  return parse_func_decl(p);
        case TOK_PACKAGE: {
            AstNode* n = ast_new(AST_PACKAGE, cur(p)->line, cur(p)->col);
            advance(p);
            // 包名（标识符）
            n->pkg_name = atl_strdup(tok_text(cur(p)));
            expect_name(p, "包名");
            expect(p, TOK_LBRACE, "{");
            while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                TokenType mt = cur_type(p);
                // 包内访问修饰符标签: 公开: / 私有: / 受保护的:
                if (mt == TOK_PUBLIC || mt == TOK_PRIVATE || mt == TOK_PROTECTED) {
                    AstNode* al = ast_new(AST_ACCESS_LABEL, cur(p)->line, cur(p)->col);
                    al->access_kind = (mt == TOK_PUBLIC) ? ACCESS_PUBLIC :
                                      (mt == TOK_PRIVATE) ? ACCESS_PRIVATE : ACCESS_PROTECTED;
                    advance(p);
                    accept(p, TOK_COLON);
                    vec_push(&n->pkg_members, al);
                    continue;
                }
                AstNode* d = parse_decl(p);
                if (d) vec_push(&n->pkg_members, d);
            }
            expect(p, TOK_RBRACE, "}");
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_HOOK: {
            // 创建引子 名(类型,类型){...}
            AstNode* n = ast_new(AST_HOOK, cur(p)->line, cur(p)->col);
            advance(p);
            n->hk_name = atl_strdup(tok_text(cur(p)));
            expect(p, TOK_IDENT, "引子名");
            expect(p, TOK_LPAREN, "(");
            while (!check(p, TOK_RPAREN)) {
                // 参数类型名（标识符）
                char* tn = atl_strdup(tok_text(cur(p)));
                expect(p, TOK_IDENT, "类型名");
                vec_push(&n->hk_param_types, tn);
                if (!accept(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RPAREN, ")");
            n->fn_body = parse_block(p);
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_ENUM_KW: {
            AstNode* n = ast_new(AST_ENUM, cur(p)->line, cur(p)->col);
            advance(p);
            expect(p, TOK_LBRACE, "{");
            while (!check(p, TOK_RBRACE)) {
                char* m = atl_strdup(tok_text(cur(p)));
                expect(p, TOK_IDENT, "枚举成员");
                vec_push(&n->enum_members, m);
                accept(p, TOK_COMMA);
            }
            expect(p, TOK_RBRACE, "}");
            n->enum_name = atl_strdup(tok_text(cur(p)));
            expect(p, TOK_IDENT, "枚举别名");
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_STRUCT_KW: {
            AstNode* n = ast_new(AST_STRUCT, cur(p)->line, cur(p)->col);
            advance(p);
            expect(p, TOK_LBRACE, "{");
            while (!check(p, TOK_RBRACE)) {
                // 类型名
                char* ty = atl_strdup(tok_text(cur(p)));
                expect(p, TOK_IDENT, "字段类型");
                vec_push(&n->struct_types, ty);
                char* fn = atl_strdup(tok_text(cur(p)));
                expect(p, TOK_IDENT, "字段名");
                vec_push(&n->struct_fields, fn);
                accept(p, TOK_COMMA);
            }
            expect(p, TOK_RBRACE, "}");
            n->struct_name = atl_strdup(tok_text(cur(p)));
            expect(p, TOK_IDENT, "结构别名");
            accept(p, TOK_SEMI);
            return n;
        }
        default:
            // 顶层语句（如介绍.md中类体内直接写语句的形式）
            return parse_statement(p);
    }
}

// 类定义
static AstNode* parse_class(PState* p) {
    AstNode* n = ast_new(AST_CLASS, cur(p)->line, cur(p)->col);
    advance(p); // 消费"类"
    n->cls_name = atl_strdup(tok_text(cur(p)));
    expect(p, TOK_IDENT, "类名");
    if (accept(p, TOK_EXTENDS)) {
        n->cls_parent = atl_strdup(tok_text(cur(p)));
        expect(p, TOK_IDENT, "父类名");
    }
    // 实现接口：类 名 [继承 父] 实现 接口1, 接口2 { ... }
    if (accept(p, TOK_IMPLEMENTS)) {
        vec_init(&n->cls_implements);
        do {
            vec_push(&n->cls_implements, atl_strdup(tok_text(cur(p))));
            expect(p, TOK_IDENT, "接口名");
        } while (accept(p, TOK_COMMA));
    }
    expect(p, TOK_LBRACE, "{");
    n->cls_access = ACCESS_PRIVATE; // 默认私有
    while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
        TokenType t = cur_type(p);
        if (t == TOK_PUBLIC || t == TOK_PRIVATE || t == TOK_PROTECTED || t == TOK_STATIC) {
            AstNode* al = ast_new(AST_ACCESS_LABEL, cur(p)->line, cur(p)->col);
            al->access_kind = (t == TOK_PUBLIC) ? ACCESS_PUBLIC :
                              (t == TOK_PRIVATE) ? ACCESS_PRIVATE :
                              (t == TOK_PROTECTED) ? ACCESS_PROTECTED : ACCESS_STATIC;
            n->cls_access = al->access_kind;
            advance(p);
            accept(p, TOK_COLON);
            vec_push(&n->cls_members, al);
            continue;
        }
        if (t == TOK_CTOR) {
            // 构造函数: 构造(参数){body}
            AstNode* f = parse_func_decl_ctor(p);
            if (f) { vec_push(&n->cls_members, f); }
            continue;
        }
        if (t == TOK_DECLARE) {
            AstNode* f = parse_func_decl(p);
            if (f) { vec_push(&n->cls_members, f); }
            continue;
        }
        if (t == TOK_CLASS) {
            // 嵌套类
            AstNode* c = parse_class(p);
            if (c) vec_push(&n->cls_members, c);
            continue;
        }
        // 字段声明: 设 x 存在; 或 列表/数组声明 或 固定 常量
        if (t == TOK_SET || t == TOK_CONST || t == TOK_LIST || t == TOK_ARRAY || t == TOK_GROUP) {
            AstNode* s = parse_statement(p);
            if (s) vec_push(&n->cls_members, s);
            continue;
        }
        // 其他语句
        AstNode* s = parse_statement(p);
        if (s) vec_push(&n->cls_members, s);
    }
    expect(p, TOK_RBRACE, "}");
    accept(p, TOK_SEMI);
    return n;
}

static AstNode* parse_interface(PState* p) {
    AstNode* n = ast_new(AST_INTERFACE, cur(p)->line, cur(p)->col);
    advance(p); // 消费"接口"
    n->cls_name = atl_strdup(tok_text(cur(p)));  // 复用 cls_name 存接口名
    expect(p, TOK_IDENT, "接口名");
    if (accept(p, TOK_EXTENDS)) {
        n->if_parent = atl_strdup(tok_text(cur(p)));
        expect(p, TOK_IDENT, "父接口名");
    }
    expect(p, TOK_LBRACE, "{");
    vec_init(&n->if_methods);
    while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
        // 接口方法声明：声明 名(参数);  （无实现体）
        if (check(p, TOK_DECLARE)) {
            AstNode* f = ast_new(AST_FUNC, cur(p)->line, cur(p)->col);
            advance(p); // 消费 声明
            f->fn_name = atl_strdup(tok_text(cur(p)));
            expect(p, TOK_IDENT, "方法名");
            expect(p, TOK_LPAREN, "(");
            vec_init(&f->fn_params);
            vec_init(&f->fn_param_defaults);
            while (!check(p, TOK_RPAREN)) {
                char* pname = atl_strdup(tok_text(cur(p)));
                expect(p, TOK_IDENT, "参数名");
                vec_push(&f->fn_params, pname);
                if (accept(p, TOK_ASSIGN)) {
                    vec_push(&f->fn_param_defaults, parse_expr(p));
                } else {
                    vec_push(&f->fn_param_defaults, NULL);
                }
                if (!accept(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RPAREN, ")");
            f->fn_body = NULL;  // 接口方法无实现
            accept(p, TOK_SEMI);
            vec_push(&n->if_methods, f);
            continue;
        }
        // 未知内容：跳过到分号或 }
        if (check(p, TOK_SEMI)) { advance(p); continue; }
        advance(p);
    }
    expect(p, TOK_RBRACE, "}");
    accept(p, TOK_SEMI);
    return n;
}

// 函数声明: 声明 名(参数){body}
// 支持析构函数: 声明 ~类名(参数){body}
static AstNode* parse_func_decl(PState* p) {
    AstNode* n = ast_new(AST_FUNC, cur(p)->line, cur(p)->col);
    advance(p); // 消费"声明"
    // 析构函数: ~ 类名 (
    if (check(p, TOK_TILDE)) {
        advance(p);  // 消费 ~
        char* name = atl_strdup(tok_text(cur(p)));
        expect(p, TOK_IDENT, "析构函数名");
        SBuf sb; sbuf_init(&sb);
        sbuf_putc(&sb, '~');
        sbuf_puts(&sb, name);
        n->fn_name = sbuf_done(&sb);
        free(name);
        n->is_ctor = 2;  // 标记为析构函数
    } else {
        n->fn_name = atl_strdup(tok_text(cur(p)));
        expect(p, TOK_IDENT, "函数名");
    }
    expect(p, TOK_LPAREN, "(");
    vec_init(&n->fn_param_defaults);
    while (!check(p, TOK_RPAREN)) {
        char* pname = atl_strdup(tok_text(cur(p)));
        expect(p, TOK_IDENT, "参数名");
        vec_push(&n->fn_params, pname);
        // 默认参数：名 = 默认值
        if (accept(p, TOK_ASSIGN)) {
            vec_push(&n->fn_param_defaults, parse_expr(p));
        } else {
            vec_push(&n->fn_param_defaults, NULL);
        }
        // 可变参数：名...
        if (accept(p, TOK_DOT)) {
            if (accept(p, TOK_DOT)) accept(p, TOK_DOT);  // 消费 ... (1-3个点)
            n->fn_vararg = 1;
        }
        if (!accept(p, TOK_COMMA)) break;
    }
    expect(p, TOK_RPAREN, ")");
    n->fn_body = parse_block(p);
    accept(p, TOK_SEMI);
    return n;
}

// 构造函数: 构造(参数){body}
static AstNode* parse_func_decl_ctor(PState* p) {
    AstNode* n = ast_new(AST_FUNC, cur(p)->line, cur(p)->col);
    advance(p); // 消费"构造"
    n->fn_name = atl_strdup("构造");
    n->is_ctor = 1;  // 标记为构造函数
    vec_init(&n->fn_param_defaults);
    expect(p, TOK_LPAREN, "(");
    while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
        char* pname = atl_strdup(tok_text(cur(p)));
        expect(p, TOK_IDENT, "参数名");
        vec_push(&n->fn_params, pname);
        if (accept(p, TOK_ASSIGN)) {
            vec_push(&n->fn_param_defaults, parse_expr(p));
        } else {
            vec_push(&n->fn_param_defaults, NULL);
        }
        if (accept(p, TOK_DOT)) {
            if (accept(p, TOK_DOT)) accept(p, TOK_DOT);
            n->fn_vararg = 1;
        }
        if (!accept(p, TOK_COMMA)) break;
    }
    expect(p, TOK_RPAREN, ")");
    n->fn_body = parse_block(p);
    accept(p, TOK_SEMI);
    return n;
}

// 语句块
static AstNode* parse_block(PState* p) {
    AstNode* n = ast_new(AST_BLOCK, cur(p)->line, cur(p)->col);
    expect(p, TOK_LBRACE, "{");
    while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
        AstNode* s = parse_statement(p);
        if (s) vec_push(&n->children, s);
        else synchronize(p);
    }
    expect(p, TOK_RBRACE, "}");
    return n;
}

// 设语句
static AstNode* parse_vardecl(PState* p) {
    AstNode* n = ast_new(AST_VARDECL, cur(p)->line, cur(p)->col);
    int is_const = check(p, TOK_CONST);
    advance(p); // 消费"设"或"固定"
    if (is_const) {
        n->is_const = 1;
        if (check(p, TOK_GROUP)) { n->is_group = 1; n->var_type_tag = 3; advance(p); }
    }
    // 类型前缀: 组集
    if (check(p, TOK_GROUP)) { n->is_group = 1; n->var_type_tag = 3; advance(p); }
    // 解析变量名列表: a=1, b=2, c=3  或  a, b, c 存在
    // 第一个变量
    while (1) {
        char* name = expect_name(p, "变量名");
        vec_push(&n->var_names, name);
        if (check(p, TOK_ASSIGN)) {
            advance(p);
            AstNode* init = parse_expr(p);
            vec_push(&n->var_inits, init);
        } else {
            vec_push(&n->var_inits, NULL);
        }
        if (!accept(p, TOK_COMMA)) break;
    }
    if (accept(p, TOK_EXIST)) {
        n->is_exist = 1;
    }
    accept(p, TOK_SEMI);
    return n;
}

// 解析 显示<<...  语法节点（语句和表达式共用）
// 形式:  显示<<expr<<expr[<<end]
//        显示(宽,高)<<expr<<expr<<end
static AstNode* parse_show_node(PState* p) {
    AstNode* n = ast_new(AST_SHOW, cur(p)->line, cur(p)->col);
    advance(p);  // 消费 '显示'
    // 可选 (宽, 高) 尺寸参数（仅 <<end 弹窗时生效）
    if (check(p, TOK_LPAREN)) {
        advance(p);
        n->show_w_expr = parse_expr(p);
        expect(p, TOK_COMMA, ",");
        n->show_h_expr = parse_expr(p);
        expect(p, TOK_RPAREN, ")");
        n->show_has_size = 1;
    }
    vec_init(&n->show_args);
    while (accept(p, TOK_SHL)) {
        if (check(p, TOK_END)) { n->show_end = 1; advance(p); break; }
        vec_push(&n->show_args, parse_expr(p));
    }
    return n;
}

static AstNode* parse_statement(PState* p) {
    AstNode* n = parse_statement_inner(p);
    if (n && n->type == AST_BUTTON_SUFFIX) {
        p->last_btn_suffix = n;
    } else {
        p->last_btn_suffix = NULL;
    }
    return n;
}

static AstNode* parse_statement_inner(PState* p) {
    TokenType t = cur_type(p);
    switch (t) {
        case TOK_SET:     return parse_vardecl(p);
        case TOK_CONST:   return parse_vardecl(p);  // 固定 常量声明
        case TOK_DECLARE: return parse_func_decl(p);  // 函数体内嵌套声明
        case TOK_LBRACE:  return parse_block(p);
        case TOK_IF:      {
            AstNode* n = ast_new(AST_IF, cur(p)->line, cur(p)->col);
            advance(p);
            expect(p, TOK_LPAREN, "(");
            n->cond = parse_expr(p);
            expect(p, TOK_RPAREN, ")");
            n->then_block = parse_block(p);
            accept(p, TOK_SEMI);
            // else链
            if (check(p, TOK_ELIF)) {
                n->else_block = parse_statement(p);
            } else if (accept(p, TOK_ELSE)) {
                n->else_block = parse_block(p);
                accept(p, TOK_SEMI);
            }
            return n;
        }
        case TOK_ELIF: {
            // 又如果(...) {...}
            AstNode* n = ast_new(AST_IF, cur(p)->line, cur(p)->col);
            advance(p);
            expect(p, TOK_LPAREN, "(");
            n->cond = parse_expr(p);
            expect(p, TOK_RPAREN, ")");
            n->then_block = parse_block(p);
            accept(p, TOK_SEMI);
            if (check(p, TOK_ELIF)) n->else_block = parse_statement(p);
            else if (accept(p, TOK_ELSE)) { n->else_block = parse_block(p); accept(p, TOK_SEMI); }
            return n;
        }
        case TOK_SELECT: {
            AstNode* n = ast_new(AST_SELECT, cur(p)->line, cur(p)->col);
            advance(p);
            expect(p, TOK_LPAREN, "(");
            n->subject = parse_expr(p);
            expect(p, TOK_RPAREN, ")");
            expect(p, TOK_LBRACE, "{");
            while (!check(p, TOK_RBRACE)) {
                AstNode* c = ast_new(AST_CASE, cur(p)->line, cur(p)->col);
                if (accept(p, TOK_DEFAULT)) {
                    c->is_default = 1;
                    expect(p, TOK_COLON, ":");
                } else {
                    expect(p, TOK_CASE, "情况");
                    // 情况 N 或 情况 N (cond)
                    // 第一个表达式: 情况标签（可能是值或索引）
                    // 禁用 `:` 尺寸对语法,避免吞掉情况标签后的冒号
                    p->no_pair = 1;
                    c->case_cond = parse_expr(p);
                    p->no_pair = 0;
                    if (accept(p, TOK_LPAREN)) {
                        n->is_cond_select = 1;
                        c->lhs = parse_expr(p);
                        expect(p, TOK_RPAREN, ")");
                    }
                    expect(p, TOK_COLON, ":");
                }
                // 语句直到跳出或下一个情况/默认/}
                while (!check(p, TOK_BREAK) && !check(p, TOK_CASE) &&
                       !check(p, TOK_DEFAULT) && !check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                    AstNode* s = parse_statement(p);
                    if (s) vec_push(&c->children, s);
                }
                if (accept(p, TOK_BREAK)) accept(p, TOK_SEMI);
                vec_push(&n->children, c);
            }
            expect(p, TOK_RBRACE, "}");
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_LOOP: {
            AstNode* n = ast_new(AST_LOOP, cur(p)->line, cur(p)->col);
            advance(p);
            if (accept(p, TOK_LBRACE)) {
                // 无限循环 循环{...}
                n->loop_kind = LOOP_INFINITE;
                while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                    AstNode* s = parse_statement(p);
                    if (s) vec_push(&n->children, s);
                    else synchronize(p);
                }
                expect(p, TOK_RBRACE, "}");
                n->loop_body = ast_new(AST_BLOCK, n->line, n->col);
                // 把children移到body
                n->loop_body->children = n->children;
                vec_init(&n->children);
                accept(p, TOK_SEMI);
                return n;
            }
            expect(p, TOK_LPAREN, "(");
            // 判断循环形式
            // 形式5: 循环(设 项 : 列表)  foreach
            // 形式4: 循环(设 i=0; i<n; i++) C风格
            // 形式3: 循环(条件)
            // 形式2: 循环(10) 次数
            if (check(p, TOK_SET)) {
                Token peek = lexer_peek(&p->lex);
                // 设 项 : 列表 → foreach
                // 设 i=0; → C风格
                if (peek.type == TOK_IDENT) {
                }
            }
            // 通用解析：先尝试C风格或foreach
            if (check(p, TOK_SET)) {
                // 消费"设"，看变量名后是:还是=
                advance(p); // 消费设
                char* vname = atl_strdup(tok_text(cur(p)));
                expect(p, TOK_IDENT, "循环变量");
                // 双变量 foreach：设 键, 值 : 字典
                if (check(p, TOK_COMMA)) {
                    advance(p);
                    char* vname2 = atl_strdup(tok_text(cur(p)));
                    expect(p, TOK_IDENT, "循环变量");
                    expect(p, TOK_COLON, ":");
                    n->loop_kind = LOOP_FOREACH;
                    n->loop_item = ast_var(vname, n->line, n->col);
                    n->loop_item2 = ast_var(vname2, n->line, n->col);
                    n->loop_cond = parse_expr(p); // 迭代对象
                    expect(p, TOK_RPAREN, ")");
                    n->loop_body = parse_block(p);
                    accept(p, TOK_SEMI);
                    return n;
                }
                if (accept(p, TOK_COLON)) {
                    // foreach: 设 项 : 列表
                    n->loop_kind = LOOP_FOREACH;
                    n->loop_item = ast_var(vname, n->line, n->col);
                    n->loop_cond = parse_expr(p); // 迭代对象
                    expect(p, TOK_RPAREN, ")");
                    n->loop_body = parse_block(p);
                    accept(p, TOK_SEMI);
                    return n;
                } else {
                    // C风格: 设 i=0; i<n; i++
                    n->loop_kind = LOOP_CFOR;
                    AstNode* init = ast_new(AST_VARDECL, n->line, n->col);
                    vec_push(&init->var_names, vname);
                    expect(p, TOK_ASSIGN, "=");
                    vec_push(&init->var_inits, parse_expr(p));
                    n->loop_init = init;
                    expect(p, TOK_SEMI, ";");
                    n->loop_cond = parse_expr(p);
                    expect(p, TOK_SEMI, ";");
                    n->loop_step = parse_expr(p);
                    expect(p, TOK_RPAREN, ")");
                    n->loop_body = parse_block(p);
                    accept(p, TOK_SEMI);
                    return n;
                }
            }
            // C风格循环(无设): i=0; i<n; i++  或  次数/条件循环
            AstNode* lhs = parse_expr(p);
            if (check(p, TOK_ASSIGN)) {
                // C风格循环: i=2; i<=9; i++
                n->loop_kind = LOOP_CFOR;
                advance(p); // 消费=
                AstNode* asgn = ast_new(AST_ASSIGN, lhs->line, lhs->col);
                asgn->op = TOK_ASSIGN;
                asgn->lhs = lhs;
                asgn->rhs = parse_expr(p);
                n->loop_init = asgn;
                expect(p, TOK_SEMI, ";");
                n->loop_cond = parse_expr(p);
                expect(p, TOK_SEMI, ";");
                n->loop_step = parse_expr(p);
                expect(p, TOK_RPAREN, ")");
                n->loop_body = parse_block(p);
                accept(p, TOK_SEMI);
                return n;
            }
            // 次数或条件循环: 循环(10) 或 循环(i<5)
            expect(p, TOK_RPAREN, ")");
            if (lhs && lhs->type == AST_LITERAL && lhs->lit_kind == LIT_INT) {
                n->loop_kind = LOOP_COUNT;
                n->loop_count = lhs;
            } else {
                n->loop_kind = LOOP_COND;
                n->loop_cond = lhs;
            }
            n->loop_body = parse_block(p);
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_RETURN: {
            AstNode* n = ast_new(AST_RETURN, cur(p)->line, cur(p)->col);
            advance(p);
            if (!check(p, TOK_SEMI) && !check(p, TOK_RBRACE))
                n->ret_value = parse_expr(p);
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_BREAK: {
            AstNode* n = ast_new(AST_BREAK, cur(p)->line, cur(p)->col);
            advance(p); accept(p, TOK_SEMI);
            return n;
        }
        case TOK_CONTINUE: {
            AstNode* n = ast_new(AST_CONTINUE, cur(p)->line, cur(p)->col);
            advance(p); accept(p, TOK_SEMI);
            return n;
        }
        case TOK_DESTROY: {
            // 销毁 对象;
            AstNode* n = ast_new(AST_DESTROY, cur(p)->line, cur(p)->col);
            advance(p);  // 消费 销毁
            n->operand = parse_expr(p);
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_THROW: {
            AstNode* n = ast_new(AST_THROW, cur(p)->line, cur(p)->col);
            advance(p);  // 消费 抛出
            if (!check(p, TOK_SEMI) && !check(p, TOK_RBRACE))
                n->operand = parse_expr(p);
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_TRY: {
            AstNode* n = ast_new(AST_TRY, cur(p)->line, cur(p)->col);
            advance(p);  // 消费 尝试
            n->then_block = parse_block(p);   // 复用 then_block 存 try 体
            if (accept(p, TOK_CATCH)) {
                expect(p, TOK_LPAREN, "(");
                n->catch_var = atl_strdup(tok_text(cur(p)));
                expect(p, TOK_IDENT, "捕获变量名");
                expect(p, TOK_RPAREN, ")");
                n->catch_block = parse_block(p);
            }
            if (accept(p, TOK_FINALLY)) {
                n->finally_block = parse_block(p);
            }
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_WAIT: {
            // 等待 10秒 / 等待 a分
            AstNode* n = ast_new(AST_WAIT, cur(p)->line, cur(p)->col);
            advance(p);
            n->wait_expr = parse_expr(p);
            if (check(p, TOK_SEC)) { n->wait_unit = TOK_SEC; advance(p); }
            else if (check(p, TOK_MIN)) { n->wait_unit = TOK_MIN; advance(p); }
            else if (check(p, TOK_HOUR)) { n->wait_unit = TOK_HOUR; advance(p); }
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_SHOW: {
            // 显示<<expr<<expr[<<end]  /  显示(宽,高)<<...<<end
            AstNode* n = parse_show_node(p);
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_LISTEN: {
            // 形态三: 监听(事件:输入.xxx, 键:y){...} 事件订阅
            advance(p);
            expect(p, TOK_LPAREN, "(");
            if (is_name_token(cur_type(p)) && strcmp(tok_text(cur(p)), "事件") == 0 &&
                lexer_peek(&p->lex).type == TOK_COLON) {
                AstNode* e = ast_new(AST_LISTEN_EVENT, cur(p)->line, cur(p)->col);
                advance(p);  // 消费 事件
                expect(p, TOK_COLON, ":");
                e->event_expr = parse_expr(p);  // 输入.键盘按下 → AST_MODCALL(输入, 键盘按下)
                // 可选过滤参数列表(名:值, 复用 AST_NAMED_ARG 解析)
                vec_init(&e->filters);
                if (accept(p, TOK_COMMA)) {
                    for (;;) {
                        vec_push(&e->filters, parse_call_arg(p));
                        if (!accept(p, TOK_COMMA)) break;
                    }
                }
                expect(p, TOK_RPAREN, ")");
                e->listen_body = parse_block(p);
                accept(p, TOK_SEMI);
                // 块体包装为匿名函数(lambda): fn_name 空 → resolve 注册 kind=3,
                // codegen AST_FUNC → atl_func_wrap 生成函数对象, 作为 __事件订阅 回调实参
                AstNode* lf = ast_new(AST_FUNC, e->line, e->col);
                lf->fn_name = atl_strdup("");
                vec_init(&lf->fn_params);
                lf->fn_body = e->listen_body;
                e->lambda_func = lf;
                p->saw_listen_event = 1;
                return e;
            }
            // 形态一/二: 监听(表达式){...} / 监听([w]){...}（原有实现不动）
            AstNode* n = ast_new(AST_LISTEN, cur(p)->line, cur(p)->col);
            n->listen_cond = parse_expr(p);
            expect(p, TOK_RPAREN, ")");
            n->listen_body = parse_block(p);
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_GAMES: {
            // games(){...} / 每帧{...}
            AstNode* n = ast_new(AST_GAMES, cur(p)->line, cur(p)->col);
            advance(p);
            if (accept(p, TOK_LPAREN)) expect(p, TOK_RPAREN, ")");
            n->games_body = parse_block(p);
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_WHEN: {
            // 控件事件块: 当.点击{...} / 当.选择(项){...}
            advance(p);  // 消费 当
            expect(p, TOK_DOT, ".");
            AstNode* w = ast_new(AST_WHEN, cur(p)->line, cur(p)->col);
            w->method_name = expect_name(p, "事件名");
            // 可选 (参数名列表): 当.选择(项) —— 回调 lambda 形参(事件载荷, 如选中项)
            vec_init(&w->fn_params);
            if (accept(p, TOK_LPAREN)) {
                while (is_name_token(cur_type(p))) {
                    vec_push(&w->fn_params, atl_strdup(tok_text(cur(p))));
                    advance(p);
                    if (!accept(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, ")");
            }
            w->then_block = parse_block(p);
            accept(p, TOK_SEMI);
            // 块体包装为匿名函数(lambda): 复用监听形态三机制(kind=3)
            AstNode* wlf = ast_new(AST_FUNC, w->line, w->col);
            wlf->fn_name = atl_strdup("");
            wlf->fn_params = w->fn_params;
            wlf->fn_body = w->then_block;
            w->lambda_func = wlf;
            return w;
        }
        case TOK_ASM: {
            // 汇编("nop"); 或 汇编{ nop; ...; }
            AstNode* n = ast_new(AST_ASM, cur(p)->line, cur(p)->col);
            advance(p);
            if (accept(p, TOK_LBRACE)) {
                n->asm_block = 1;
                vec_init(&n->asm_stmts);
                while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                    // 每条指令直到分号
                    SBuf sb; sbuf_init(&sb);
                    while (!check(p, TOK_SEMI) && !check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                        if (sb.len > 0) sbuf_putc(&sb, ' ');
                        sbuf_puts(&sb, tok_text(cur(p)));
                        advance(p);
                    }
                    accept(p, TOK_SEMI);
                    vec_push(&n->asm_stmts, sbuf_done(&sb));
                }
                expect(p, TOK_RBRACE, "}");
            } else {
                // 汇编("nop"); 字符串参数
                expect(p, TOK_LPAREN, "(");
                if (check(p, TOK_STRING)) {
                    vec_init(&n->asm_stmts);
                    vec_push(&n->asm_stmts, atl_strdup(cur(p)->sval ? cur(p)->sval : ""));
                    advance(p);
                }
                expect(p, TOK_RPAREN, ")");
            }
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_READFILE: {
            // 读取文件(路径){块}
            AstNode* n = ast_new(AST_READFILE, cur(p)->line, cur(p)->col);
            advance(p);
            expect(p, TOK_LPAREN, "(");
            // 路径可能是不带引号的标识符序列（文件路径特殊语法）
            // 根据 token 在源码中是否相邻决定是否加空格
            SBuf path; sbuf_init(&path);
            const char* prev_end = NULL;
            while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                Token* tk = cur(p);
                const char* txt = tok_text(tk);
                if (path.len > 0 && prev_end && tk->start == prev_end) {
                    // 相邻，不加空格
                } else if (path.len > 0) {
                    sbuf_putc(&path, ' ');
                }
                sbuf_puts(&path, txt);
                prev_end = tk->start + tk->length;
                advance(p);
            }
            n->rf_path = sbuf_done(&path);
            expect(p, TOK_RPAREN, ")");
            n->rf_body = parse_block(p);
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_LIST: {
            AstNode* n = ast_new(AST_LIST_DECL, cur(p)->line, cur(p)->col);
            advance(p);
            n->sval = atl_strdup(tok_text(cur(p)));
            expect(p, TOK_IDENT, "列表名");
            expect(p, TOK_LBRACKET, "[");
            // 大小
            if (check(p, TOK_INT)) { n->arr_size = (int)cur(p)->ival; advance(p); }
            expect(p, TOK_RBRACKET, "]");
            if (accept(p, TOK_ASSIGN)) {
                n->arr_init = parse_expr(p);
            }
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_ARRAY: {
            AstNode* n = ast_new(AST_ARRAY_DECL, cur(p)->line, cur(p)->col);
            advance(p);
            n->sval = atl_strdup(tok_text(cur(p)));
            expect(p, TOK_IDENT, "数组名");
            if (accept(p, TOK_ASSIGN)) {
                n->arr_init = parse_expr(p);
            }
            accept(p, TOK_SEMI);
            return n;
        }
        case TOK_IDENT: {
            // 检查 执行{...}直到(条件) — do-until 循环（执行 非保留字，按文本识别）
            if (strcmp(tok_text(cur(p)), "执行") == 0) {
                Token pk = lexer_peek(&p->lex);
                if (pk.type == TOK_LBRACE) {
                    AstNode* n = ast_new(AST_LOOP, cur(p)->line, cur(p)->col);
                    n->loop_kind = LOOP_UNTIL;
                    advance(p); // 消费 执行
                    // 解析循环体
                    expect(p, TOK_LBRACE, "{");
                    while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                        AstNode* s = parse_statement(p);
                        if (s) vec_push(&n->children, s);
                        else synchronize(p);
                    }
                    expect(p, TOK_RBRACE, "}");
                    n->loop_body = ast_new(AST_BLOCK, n->line, n->col);
                    n->loop_body->children = n->children;
                    vec_init(&n->children);
                    // 直到(条件)
                    expect(p, TOK_UNTIL, "直到");
                    expect(p, TOK_LPAREN, "(");
                    n->loop_cond = parse_expr(p);
                    expect(p, TOK_RPAREN, ")");
                    accept(p, TOK_SEMI);
                    return n;
                }
            }
            // 检查 id:N(文字){...} 按钮处理模式
            const char* id_name = tok_text(cur(p));
            if (strcmp(id_name, "id") == 0) {                Token pk = lexer_peek(&p->lex);
                if (pk.type == TOK_COLON) {
                    Token* id_tok = cur(p);
                    advance(p); // 消费 id
                    expect(p, TOK_COLON, ":");
                    if (check(p, TOK_INT)) {
                        AstNode* n = ast_new(AST_BUTTON_HANDLER, id_tok->line, id_tok->col);
                        n->button_id = (int)cur(p)->ival;
                        // 与前面的 .按钮 后缀语句关联：注册与处理器使用同一按钮 ID
                        if (p->last_btn_suffix) {
                            p->last_btn_suffix->button_id = n->button_id;
                        }
                        advance(p); // 消费 INT
                        if (check(p, TOK_LPAREN)) {
                            advance(p);
                            // 收集内部所有 token 作为显示文字(不需要引号)
                            SBuf txt; sbuf_init(&txt);
                            while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                                if (txt.len > 0) sbuf_putc(&txt, ' ');
                                sbuf_puts(&txt, tok_text(cur(p)));
                                advance(p);
                            }
                            n->sval = sbuf_done(&txt);
                            expect(p, TOK_RPAREN, ")");
                        }
                        n->fn_body = parse_block(p);
                        accept(p, TOK_SEMI);
                        return n;
                    }
                }
            }
        }
        // fall through to default
        default: {
            // 表达式语句或赋值
            AstNode* e = parse_expr(p);
            if (!e) { advance(p); return NULL; }
            // 创建 猫:cat — 对象创建并绑定变量
            if (check(p, TOK_COLON) && e && e->type == AST_NEW) {
                advance(p);
                char* varname = atl_strdup(tok_text(cur(p)));
                expect(p, TOK_IDENT, "变量名");
                // 可选构造函数参数: 创建 类名:变量名(参数)
                if (check(p, TOK_LPAREN)) {
                    advance(p);
                    while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                        vec_push(&e->new_args, parse_expr(p));
                        if (!accept(p, TOK_COMMA)) break;
                    }
                    expect(p, TOK_RPAREN, ")");
                }
                AstNode* asgn = ast_new(AST_ASSIGN, e->line, e->col);
                asgn->op = TOK_ASSIGN;
                asgn->lhs = ast_var(varname, e->line, e->col);
                asgn->rhs = e;
                accept(p, TOK_SEMI);
                return asgn;
            }
            if (check(p, TOK_ASSIGN) || check(p, TOK_PLUSEQ) || check(p, TOK_MINUSEQ)) {
                AstNode* n = ast_new(AST_ASSIGN, cur(p)->line, cur(p)->col);
                n->op = cur_type(p);
                n->lhs = e;
                advance(p);
                n->rhs = parse_expr(p);
                accept(p, TOK_SEMI);
                return n;
            }
            if (check(p, TOK_INC) || check(p, TOK_DEC)) {
                AstNode* n = ast_new(AST_ASSIGN, cur(p)->line, cur(p)->col);
                n->op = cur_type(p);
                n->lhs = e;
                advance(p);
                accept(p, TOK_SEMI);
                return n;
            }
            accept(p, TOK_SEMI);
            AstNode* s = ast_new(AST_EXPRSTMT, e->line, e->col);
            s->operand = e;
            return s;
        }
    }
}

// 表达式（按优先级）
static AstNode* parse_primary(PState* p);
static AstNode* parse_postfix(PState* p);
static AstNode* parse_unary_expr(PState* p);
static AstNode* parse_mul(PState* p);
static AstNode* parse_add(PState* p);
static AstNode* parse_cmp(PState* p);
static AstNode* parse_eq(PState* p);
static AstNode* parse_shift(PState* p);
static AstNode* parse_band(PState* p);
static AstNode* parse_bxor(PState* p);
static AstNode* parse_bor(PState* p);
static AstNode* parse_and(PState* p);
static AstNode* parse_or(PState* p);

static AstNode* parse_expr(PState* p) {
    return parse_or(p);
}

static AstNode* parse_or(PState* p) {
    AstNode* l = parse_and(p);
    while (check(p, TOK_OR)) {
        int op = cur_type(p); advance(p);
        AstNode* r = parse_and(p);
        l = ast_binary(op, l, r, l->line, l->col);
    }
    return l;
}
static AstNode* parse_and(PState* p) {
    AstNode* l = parse_bor(p);
    while (check(p, TOK_AND)) {
        int op = cur_type(p); advance(p);
        AstNode* r = parse_bor(p);
        l = ast_binary(op, l, r, l->line, l->col);
    }
    return l;
}
// 按位或 |
static AstNode* parse_bor(PState* p) {
    AstNode* l = parse_bxor(p);
    while (check(p, TOK_BOR)) {
        int op = cur_type(p); advance(p);
        AstNode* r = parse_bxor(p);
        l = ast_binary(op, l, r, l->line, l->col);
    }
    return l;
}
// 按位异或 ^
static AstNode* parse_bxor(PState* p) {
    AstNode* l = parse_band(p);
    while (check(p, TOK_BXOR)) {
        int op = cur_type(p); advance(p);
        AstNode* r = parse_band(p);
        l = ast_binary(op, l, r, l->line, l->col);
    }
    return l;
}
// 按位与 & （二元位置使用 TOK_AMP）
static AstNode* parse_band(PState* p) {
    AstNode* l = parse_shift(p);
    while (check(p, TOK_AMP)) {
        int op = TOK_AMP; advance(p);
        AstNode* r = parse_shift(p);
        l = ast_binary(op, l, r, l->line, l->col);
    }
    return l;
}
// 位移 << >>
static AstNode* parse_shift(PState* p) {
    AstNode* l = parse_eq(p);
    while (check(p, TOK_SHL) || check(p, TOK_SHR)) {
        // 显示<<expr<<end 中的 << 是分隔符，不是位移左移
        // 当 << 后面紧跟 end 时，不作为位移处理
        if (check(p, TOK_SHL)) {
            Token pk = lexer_peek(&p->lex);
            if (pk.type == TOK_END) break;
        }
        int op = cur_type(p); advance(p);
        AstNode* r = parse_eq(p);
        if (op == TOK_SHR) {
            // AUI 重构:`>>` 作为变换操作符 (从...变成...),创建 AST_TRANSFORM
            AstNode* n = ast_new(AST_TRANSFORM, l->line, l->col);
            n->from_expr = l;
            n->to_expr = r;
            l = n;
        } else {
            l = ast_binary(op, l, r, l->line, l->col);
        }
    }
    return l;
}
static AstNode* parse_eq(PState* p) {
    AstNode* l = parse_cmp(p);
    while (check(p, TOK_EQ) || check(p, TOK_NE)) {
        int op = cur_type(p); advance(p);
        AstNode* r = parse_cmp(p);
        l = ast_binary(op, l, r, l->line, l->col);
    }
    return l;
}
static AstNode* parse_cmp(PState* p) {
    AstNode* l = parse_add(p);
    while (check(p, TOK_GT) || check(p, TOK_LT) || check(p, TOK_GE) || check(p, TOK_LE)) {
        int op = cur_type(p); advance(p);
        AstNode* r = parse_add(p);
        l = ast_binary(op, l, r, l->line, l->col);
    }
    return l;
}
static AstNode* parse_add(PState* p) {
    AstNode* l = parse_mul(p);
    while (check(p, TOK_PLUS) || check(p, TOK_MINUS)) {
        int op = cur_type(p); advance(p);
        AstNode* r = parse_mul(p);
        l = ast_binary(op, l, r, l->line, l->col);
    }
    return l;
}
static AstNode* parse_mul(PState* p) {
    AstNode* l = parse_unary_expr(p);
    while (check(p, TOK_STAR) || check(p, TOK_SLASH) || check(p, TOK_PERCENT)) {
        int op = cur_type(p); advance(p);
        AstNode* r = parse_unary_expr(p);
        l = ast_binary(op, l, r, l->line, l->col);
    }
    return l;
}
static AstNode* parse_unary_expr(PState* p) {
    if (check(p, TOK_NOT) || check(p, TOK_MINUS) || check(p, TOK_AMP) || check(p, TOK_TILDE)) {
        int op = cur_type(p); advance(p);
        AstNode* operand = parse_unary_expr(p);
        AstType kind = (op == TOK_AMP) ? AST_REF : AST_UNARY;
        AstNode* n = ast_new(kind, operand->line, operand->col);
        n->op = op; n->operand = operand;
        return n;
    }
    // 解引用 *expr
    if (check(p, TOK_STAR)) {
        // 区分乘号和解引用：如果*前面没有左操作数，则是解引用
        // 在unary位置出现的*一定是解引用
        advance(p);
        AstNode* operand = parse_unary_expr(p);
        AstNode* n = ast_new(AST_DEREF, operand->line, operand->col);
        n->operand = operand;
        return n;
    }
    return parse_postfix(p);
}

static AstNode* parse_postfix(PState* p) {
    AstNode* e = parse_primary(p);
    while (1) {
        int null_safe = 0;
        if (check(p, TOK_DOT) || check(p, TOK_OPT_ACCESS)) {
            if (check(p, TOK_OPT_ACCESS)) null_safe = 1;
            advance(p);
            char* name = expect_name(p, "成员名");
            if (check(p, TOK_LPAREN)) {
                // 方法调用 obj.m(...) / obj?.m(...)
                advance(p);
                AstNode* n = ast_new(AST_METHODCALL, e->line, e->col);
                n->obj = e;
                n->method_name = name;
                n->is_null_safe = null_safe;
                while (!check(p, TOK_RPAREN)) {
                    vec_push(&n->args, parse_call_arg(p));
                    if (!accept(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, ")");
                e = n;
            } else {
                AstNode* n = ast_new(AST_MEMBER, e->line, e->col);
                n->obj = e; n->member = name;
                n->is_null_safe = null_safe;
                e = n;
            }
        } else if (check(p, TOK_LBRACKET)) {
            // AUI 重构:AST_MODCALL 后的 [...] 是颜色后缀,其他表达式的 [...] 是数组索引
            if (e->type == AST_MODCALL || (e->type == AST_CALL && is_ui_ctor(e))) {
                // 颜色后缀:modcall(...)[颜色] / [颜色*] / [颜色, 透明度] / [颜色*, 透明度, 名:值...]
                advance(p);  // 消费 [
                AstNode* color = parse_primary(p);  // 用 parse_primary 避免 * 被解析为乘法
                // 颜色引用支持 名.名(主题.主色) → AST_MODCALL(语义层映射到 主题_主色())
                if (check(p, TOK_DOT)) {
                    advance(p);
                    AstNode* cmod = ast_new(AST_MODCALL, cur(p)->line, cur(p)->col);
                    cmod->mod_name = color->sval ? atl_strdup(color->sval) : NULL;
                    cmod->method_name = expect_name(p, "颜色名");
                    color = cmod;
                }
                int is_filled = 0;
                if (accept(p, TOK_STAR)) {
                    is_filled = 1;  // [颜色*] 表示填充
                }
                AstNode* alpha = NULL;
                Vec named_args; vec_init(&named_args);
                while (check(p, TOK_COMMA)) {
                    advance(p);  // 消费 ,
                    if (check(p, TOK_INT) || check(p, TOK_FLOAT)) {
                        // 裸数字字面量 → 透明度表达式(0.0~1.0; 语义约定, 解析层不强制范围)
                        alpha = parse_primary(p);
                    } else if (is_name_token(cur_type(p)) && lexer_peek(&p->lex).type == TOK_COLON) {
                        // `名:值` → 命名属性
                        vec_push(&named_args, parse_call_arg(p));
                    } else {
                        // 既非数字也非 名: 形式 → 语法错误, 交由 expect(]) 报错
                        break;
                    }
                }
                expect(p, TOK_RBRACKET, "]");
                AstNode* n = ast_new(AST_COLOR_SUFFIX, e->line, e->col);
                n->base_expr = e;
                n->color_expr = color;
                n->is_filled = is_filled;
                n->alpha_expr = alpha;
                n->named_args = named_args;
                e = n;
            } else {
                // 数组索引 arr[i] (可能带文件范围 a~b)
                advance(p);
                AstNode* idx = parse_expr(p);
                // 文件范围 a~b
                if (accept(p, TOK_TILDE)) {
                    AstNode* end = parse_expr(p);
                    AstNode* r = ast_new(AST_RANGE, e->line, e->col);
                    r->lhs = idx; r->rhs = end;
                    idx = r;
                }
                expect(p, TOK_RBRACKET, "]");
                AstNode* n = ast_new(AST_INDEX, e->line, e->col);
                n->obj = e; n->index = idx;
                e = n;
            }
        } else if (check(p, TOK_LPAREN)) {
            // AUI 重构:AST_MODCALL 后紧跟的 `(args2)` 是第二个参数组,其他表达式的 `(...)` 是函数调用
            if (e->type == AST_MODCALL) {
                // 双括号连续调用:modcall(args1)(args2)
                advance(p);
                while (!check(p, TOK_RPAREN)) {
                    vec_push(&e->second_args, parse_expr(p));
                    if (!accept(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, ")");
                // e 保持为 AST_MODCALL,second_args 已填充
            } else {
                // 函数调用 f(...)
                advance(p);
                AstNode* n = ast_new(AST_CALL, e->line, e->col);
                n->callee = e;
                while (!check(p, TOK_RPAREN)) {
                    vec_push(&n->args, parse_call_arg(p));
                    if (!accept(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, ")");
                e = n;
            }
        } else if (check(p, TOK_LBRACE) && e->type == AST_MODCALL) {
            e->block_arg = parse_block(p);
        } else if (check(p, TOK_LBRACE) && e->type == AST_CALL && is_ui_ctor(e)) {
            // 控件构造块: 行(...){...} 等 —— 块体归属当前容器(语义层追加 __控件块结束)
            e->block_arg = parse_block(p);
        } else if (check(p, TOK_LBRACE) && e->type == AST_COLOR_SUFFIX && e->base_expr &&
                   (e->base_expr->type == AST_CALL || e->base_expr->type == AST_MODCALL) &&
                   is_ui_ctor(e->base_expr)) {
            // 控件构造块 + 属性后缀: 按钮(...)[主题.主色*]{...} —— 块挂到基调用
            e->base_expr->block_arg = parse_block(p);
        } else if (check(p, TOK_INC) || check(p, TOK_DEC)) {
            // 后缀++/--
            AstNode* n = ast_new(AST_UNARY, e->line, e->col);
            n->op = cur_type(p);
            n->operand = e;
            advance(p);
            e = n;
        } else {
            break;
        }
    }
    // AUI 重构:尺寸对语法 expr:expr
    if (check(p, TOK_COLON) && !p->no_pair && e && e->type != AST_NEW) {
        advance(p);  // 消费 :
        AstNode* rhs = parse_mul(p);
        AstNode* n = ast_new(AST_PAIR, e->line, e->col);
        n->pair_left = e;
        n->pair_right = rhs;
        e = n;
    }
    return e;
}

// 命名实参解析: 调用实参上下文中 标识符:表达式 → AST_NAMED_ARG
static AstNode* parse_call_arg(PState* p) {
    if (check(p, TOK_IDENT) && lexer_peek(&p->lex).type == TOK_COLON) {
        char* name = expect_name(p, "参数名");
        expect(p, TOK_COLON, ":");
        AstNode* val = parse_expr(p);
        AstNode* n = ast_new(AST_NAMED_ARG, val->line, val->col);
        n->sval = name;
        n->lhs = val;
        return n;
    }
    return parse_expr(p);
}

// 内置函数名表（标识符形式，需在primary识别）
static int is_builtin_call(const char* name) {
    return !strcmp(name,"打印") || !strcmp(name,"输入") || !strcmp(name,"错误打印") ||
           !strcmp(name,"格式化") || !strcmp(name,"数值") || !strcmp(name,"字符") ||
           !strcmp(name,"文件") || !strcmp(name,"打开文件") || !strcmp(name,"关闭文件") ||
           !strcmp(name,"写入文件") || !strcmp(name,"创建") || !strcmp(name,"创建文件夹") || !strcmp(name,"毫秒时间") ||
           !strcmp(name,"二进制写入") || !strcmp(name,"字节读取") || !strcmp(name,"汇编") ||
           !strcmp(name,"字符串构建");
}

// 文件操作内置函数：第一个参数是文件路径（无引号标识符序列）
static int is_file_builtin(const char* name) {
    return !strcmp(name,"文件") || !strcmp(name,"打开文件") ||
           !strcmp(name,"写入文件") || !strcmp(name,"关闭文件") ||
           !strcmp(name,"创建文件夹");
}

// 文件内置函数歧义消解: 含逗号 = 多参调用(写入文件(h, 内容)), 按普通表达式解析;
// 无逗号 = 单路径形式(创建(abc.txt)), 按 raw 路径拼接 (与 AT 侧 args_has_comma 一致)
static int args_have_comma(PState* p) {
    Lexer L = p->lex;  // 复制 lexer 状态做前瞻, 不影响真实解析
    while (L.cur.type != TOK_RPAREN && L.cur.type != TOK_EOF) {
        if (L.cur.type == TOK_COMMA) return 1;
        lexer_next(&L);
    }
    return 0;
}

// 裸路径 token 拼接辅助: 分隔符(/ \ . :) 与前/后 token 相邻时不加空格
static void path_append(SBuf* sb, const char* prev, const char* cur) {
    size_t prev_len = prev ? strlen(prev) : 0;
    size_t cur_len = cur ? strlen(cur) : 0;
    if (sb->len > 0) {
        int prev_sep = 0, cur_sep = 0;
        if (prev_len > 0) {
            char pch = prev[prev_len - 1];
            if (pch == '/' || pch == '\\' || pch == '.' || pch == ':') prev_sep = 1;
        }
        if (cur_len > 0) {
            char cch = cur[0];
            if (cch == '/' || cch == '\\' || cch == '.' || cch == ':') cur_sep = 1;
        }
        if (!prev_sep && !cur_sep) sbuf_putc(sb, ' ');
    }
    if (cur) sbuf_puts(sb, cur);
}

// 模块名表
static const char* module_names[] = {"网络","进程","同步","原子","内存","系统","数学","JSON","正则","字符串构建","字符串","文件","图形","图像","GL","VK","输入","界面","主题",NULL};
static int is_module_name(const char* name) {
    for (int i = 0; module_names[i]; i++)
        if (!strcmp(name, module_names[i])) return 1;
    return 0;
}

// 控件构造器判断: 行/列/标签/按钮/输入框(裸函数调用) 或 界面.xxx(modcall)
static int is_ui_ctor(AstNode* node) {
    if (!node) return 0;
    if (node->type == AST_CALL && node->callee && node->callee->type == AST_VAR) {
        const char* s = node->callee->sval;
        if (s) {
            if (strcmp(s, "行") == 0 || strcmp(s, "列") == 0 || strcmp(s, "标签") == 0 ||
                strcmp(s, "按钮") == 0 || strcmp(s, "输入框") == 0) return 1;
        }
    }
    if (node->type == AST_MODCALL && node->mod_name && strcmp(node->mod_name, "界面") == 0) return 1;
    return 0;
}

static AstNode* parse_primary(PState* p) {
    Token* t = cur(p);
    if (t->type == TOK_BACKSLASH) {
        advance(p);
        return parse_primary(p);
    }
    switch (t->type) {
        case TOK_INT: {
            AstNode* n = ast_literal_int(t->ival, t->line, t->col);
            advance(p); return n;
        }
        case TOK_FLOAT: {
            AstNode* n = ast_literal_float(t->fval, t->line, t->col);
            advance(p); return n;
        }
        case TOK_STRING: {
            AstNode* n = ast_literal_str(t->sval ? t->sval : "", t->line, t->col);
            advance(p); return n;
        }
        case TOK_TRUE:  { AstNode* n = ast_literal_kind(LIT_TRUE, t->line, t->col); advance(p); return n; }
        case TOK_FALSE: { AstNode* n = ast_literal_kind(LIT_FALSE, t->line, t->col); advance(p); return n; }
        case TOK_NULL:  { AstNode* n = ast_literal_kind(LIT_NULL, t->line, t->col); advance(p); return n; }
        case TOK_SHOW: {
            // 显示<<...<<end 作为表达式（带 <<end 时返回输入字符串，否则返回 null）
            return parse_show_node(p);
        }
        case TOK_TIME_KW: {
            // 时间 作为表达式（当前时间字符串）
            AstNode* n = ast_var("时间", t->line, t->col);
            advance(p);
            return n;
        }
        case TOK_LIST: case TOK_ARRAY: case TOK_GROUP: {
            AstNode* n = ast_var(tok_text(t), t->line, t->col);
            advance(p);
            return n;
        }
        case TOK_FUNC: {
            // 匿名函数: 函数(参数){body}
            advance(p);
            AstNode* n = ast_new(AST_FUNC, t->line, t->col);
            n->fn_name = atl_strdup("");
            expect(p, TOK_LPAREN, "(");
            while (!check(p, TOK_RPAREN)) {
                char* pname = expect_name(p, "参数名");
                vec_push(&n->fn_params, pname);
                if (!accept(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RPAREN, ")");
            n->fn_body = parse_block(p);
            return n;
        }
        case TOK_CREATE: {
            // 创建 可能是: 创建(路径) 文件创建 / 创建 类名 对象创建 / 创建 包名.类名 对象创建
            advance(p);
            if (check(p, TOK_LPAREN)) {
                // 创建(路径) — 文件创建函数调用，路径作为字符串参数
                advance(p);
                AstNode* n = ast_new(AST_CALL, t->line, t->col);
                n->callee = ast_var("创建", t->line, t->col);
                // 单标识符参数(创建(文件名) 变量路径)按表达式解析
                int cr_single = 0;
                if (cur_type(p) == TOK_IDENT) {
                    Token cr_nk = lexer_peek(&p->lex);
                    if (cr_nk.type == TOK_RPAREN || cr_nk.type == TOK_COMMA) cr_single = 1;
                }
                if (cr_single) {
                    while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                        vec_push(&n->args, parse_expr(p));
                        if (!accept(p, TOK_COMMA)) break;
                    }
                } else {
                SBuf path; sbuf_init(&path);
                const char* prev_cr_tok = NULL;
                while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    // 分隔符(/ \ . :) 相邻不加空格(与 AT path_append 一致)
                    const char* txt = tok_text(cur(p));
                    path_append(&path, prev_cr_tok, txt);
                    prev_cr_tok = txt;
                    advance(p);
                }
                AstNode* s = ast_literal_str(path.data ? path.data : "", t->line, t->col);
                vec_push(&n->args, s);
                free(path.data);
                }
                expect(p, TOK_RPAREN, ")");
                return n;
            }
            // 创建 类名 或 创建 包名.类名 — 对象创建
            AstNode* n = ast_new(AST_NEW, t->line, t->col);
            char* cls = expect_name(p, "类名");
            if (check(p, TOK_DOT)) {
                // 创建 包名.类名
                advance(p);
                char* cls2 = expect_name(p, "类名");
                SBuf full; sbuf_init(&full);
                sbuf_printf(&full, "%s.%s", cls, cls2);
                n->new_cls_name = sbuf_done(&full);
                free(cls); free(cls2);
            } else {
                n->new_cls_name = cls;
            }
            // 可选参数列表: 创建 类名(参数)
            if (check(p, TOK_LPAREN)) {
                advance(p);
                while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    vec_push(&n->new_args, parse_expr(p));
                    if (!accept(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, ")");
        }
        return n;
        }
        case TOK_IDENT: {
            char* name = atl_strdup(t->sval ? t->sval : "");
            advance(p);
            // 引用.名(...) — 引子调用或模块导入，支持多级点: 引用.数学.加
            if (!strcmp(name, "引用") && check(p, TOK_DOT)) {
                advance(p); // 消费第一个.
                // 收集所有.分隔的部分: 引用.数学.加 → "数学.加"
                SBuf full; sbuf_init(&full);
                sbuf_puts(&full, tok_text(cur(p)));
                expect_name(p, "引用名");
                while (check(p, TOK_DOT)) {
                    advance(p);
                    sbuf_putc(&full, '.');
                    sbuf_puts(&full, tok_text(cur(p)));
                    expect_name(p, "引用名");
                }
                char* m = sbuf_done(&full);
                if (!strcmp(m, "模块导入")) {
                    AstNode* n = ast_new(AST_MODCALL, t->line, t->col);
                    n->mod_name = atl_strdup("引用");
                    n->method_name = m;
                    expect(p, TOK_LPAREN, "(");
                    while (!check(p, TOK_RPAREN)) {
                        vec_push(&n->args, parse_expr(p));
                        if (!accept(p, TOK_COMMA)) break;
                    }
                    expect(p, TOK_RPAREN, ")");
                    return n;
                }
                // 引子调用: 引用.数学.加(args) = 变量  或  引用.模块; (无参数导入)
                if (check(p, TOK_LPAREN)) {
                    AstNode* n = ast_new(AST_HOOKCALL, t->line, t->col);
                    n->method_name = m;
                    advance(p);
                    while (!check(p, TOK_RPAREN)) {
                        vec_push(&n->args, parse_expr(p));
                        if (!accept(p, TOK_COMMA)) break;
                    }
                    expect(p, TOK_RPAREN, ")");
                    return n;
                }
                AstNode* n = ast_new(AST_MODCALL, t->line, t->col);
                n->mod_name = atl_strdup("引用");
                n->method_name = m;
                return n;
            }
            // 模块调用: 网络.获取(...) / 内存.分配(...) / 进程.创建(...)
            if (check(p, TOK_DOT) && is_module_name(name)) {
                advance(p); // 消费.
                // 收集多级点: 内存.分配可执行 等
                SBuf mbuf; sbuf_init(&mbuf);
                sbuf_puts(&mbuf, tok_text(cur(p)));
                expect_name(p, "方法名");
                while (check(p, TOK_DOT)) {
                    advance(p);
                    sbuf_putc(&mbuf, '.');
                    sbuf_puts(&mbuf, tok_text(cur(p)));
                    expect_name(p, "方法名");
                }
                AstNode* n = ast_new(AST_MODCALL, t->line, t->col);
                n->mod_name = name;
                n->method_name = sbuf_done(&mbuf);
                if (check(p, TOK_LPAREN)) {
                    advance(p);
                    int saved_no_pair = p->no_pair;
                    p->no_pair = 1;  // 禁用 `:` pair 语法,使其作为参数分隔符
                    while (!check(p, TOK_RPAREN)) {
                        vec_push(&n->args, parse_call_arg(p));
                        // 支持 : 和 , 作为参数分隔符
                        if (accept(p, TOK_COMMA)) continue;
                        if (accept(p, TOK_COLON)) continue;
                        break;
                    }
                    p->no_pair = saved_no_pair;
                    expect(p, TOK_RPAREN, ")");
                }
                // [颜色] 后缀语法:图形.绘制.像素(23,54:10)[红]
                if (check(p, TOK_LBRACKET)) {
                    advance(p); // 消费 [
                    vec_push(&n->args, parse_primary(p)); // 颜色表达式(用 parse_primary 避免 * 被解析为乘法)
                    if (accept(p, TOK_STAR)) {
                        // * 标记 = 填充
                        vec_push(&n->args, ast_literal_int(1, t->line, t->col));
                    } else {
                        vec_push(&n->args, ast_literal_int(0, t->line, t->col));
                    }
                    AstNode* alpha = NULL;
                    Vec named_args; vec_init(&named_args);
                    while (check(p, TOK_COMMA)) {
                        advance(p); // 消费 ,
                        if (check(p, TOK_INT) || check(p, TOK_FLOAT)) {
                            // 裸数字字面量 → 透明度表达式(0.0~1.0; 语义约定, 解析层不强制范围)
                            alpha = parse_primary(p);
                        } else if (is_name_token(cur_type(p)) && lexer_peek(&p->lex).type == TOK_COLON) {
                            // `名:值` → 命名属性
                            vec_push(&named_args, parse_call_arg(p));
                        } else {
                            // 既非数字也非 名: 形式 → 语法错误, 交由 expect(]) 报错
                            break;
                        }
                    }
                    if (alpha || named_args.len > 0) {
                        // 有透明度/命名属性: 补传透明度(默认 1.0) + 每属性 2 参(名, 值)
                        vec_push(&n->args, alpha ? alpha : ast_literal_float(1.0, t->line, t->col));
                        for (size_t i = 0; i < named_args.len; i++) {
                            AstNode* na = (AstNode*)named_args.data[i];
                            vec_push(&n->args, ast_literal_str(na->sval, na->line, na->col));
                            vec_push(&n->args, na->lhs);
                        }
                    }
                    expect(p, TOK_RBRACKET, "]");
                }
                // 双括号语法 (...)(...):图形.窗口.创建(1024:768)(2000)
                // 第二组参数作为 second_args 存放(常用于指定窗口 ID)
                if (check(p, TOK_LPAREN)) {
                    advance(p);
                    int saved_no_pair2 = p->no_pair;
                    p->no_pair = 1;  // 禁用 `:` pair 语法
                    while (!check(p, TOK_RPAREN)) {
                        vec_push(&n->second_args, parse_call_arg(p));
                        if (accept(p, TOK_COMMA)) continue;
                        if (accept(p, TOK_COLON)) continue;
                        break;
                    }
                    p->no_pair = saved_no_pair2;
                    expect(p, TOK_RPAREN, ")");
                }
                // 模块调用 {...} 块语法糖:图形.窗口.创建(...){ 绘制代码 }
                if (check(p, TOK_LBRACE)) {
                    n->block_arg = parse_block(p);
                }
                if (n->method_name) {
                    size_t mlen = strlen(n->method_name);
                    // 后缀 .按钮 为 4 字节 ".按钮" (UTF-8: 2E E6 8C 89 E9 92 AE = 7 字节)
                    if (mlen >= 7 && strcmp(n->method_name + mlen - 7, ".按钮") == 0) {
                        // 截断 .按钮 后缀
                        n->method_name[mlen - 7] = '\0';
                        AstNode* btn = ast_new(AST_BUTTON_SUFFIX, n->line, n->col);
                        btn->base_expr = n;
                        return btn;
                    }
                }
                return n;
            }
            // 文件操作内置函数：文件/打开文件/关闭文件/写入文件/二进制写入/字节读取
            // 支持二进制写入[位宽](...) 位宽语法：8/16/32/64/128
            if (is_file_builtin(name)) {
                int bin_width = 0;
                if (check(p, TOK_LBRACKET) && strcmp(name, "二进制写入") == 0) {
                    advance(p);  // 消费 [
                    bin_width = (int)cur(p)->ival;
                    expect(p, TOK_INT, "位宽");
                    expect(p, TOK_RBRACKET, "]");
                }
                if (check(p, TOK_LPAREN)) {
                advance(p);  // 消费 (
                AstNode* n = ast_new(AST_CALL, t->line, t->col);
                n->callee = ast_var(name, t->line, t->col);
                n->bin_width = bin_width;
                // 判断第一个参数是否为带引号的字符串字面量
                // 若是，按普通表达式解析所有参数；否则按 raw 路径拼接
                if (check(p, TOK_STRING)) {
                    // 二进制写入("data.bin", 0, "hello") 等带引号字符串路径
                    while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                        vec_push(&n->args, parse_expr(p));
                        if (!accept(p, TOK_COMMA)) break;
                    }
                } else if (args_have_comma(p)) {
                    while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                        vec_push(&n->args, parse_expr(p));
                        if (!accept(p, TOK_COMMA)) break;
                    }
                } else if (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    // 无引号路径：write_test.txt 或 W:\date\abc.txt 或 abc.txt[0~200]
                    int single_ident = 0;
                    if (cur(p)->type == TOK_IDENT && strcmp(name, "创建文件夹") != 0) {
                        Token nk = lexer_peek(&p->lex);
                        if (nk.type == TOK_RPAREN || nk.type == TOK_COMMA) single_ident = 1;
                    }
                    if (single_ident) {
                        // 单标识符(句柄/变量路径) → 按普通表达式解析
                        while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                            vec_push(&n->args, parse_expr(p));
                            if (!accept(p, TOK_COMMA)) break;
                        }
                    } else {
                    // 检查路径末尾是否有 [start~end] 行范围
                    // 格式: path[start~end]，提取行范围并从路径中去掉
                    SBuf path; sbuf_init(&path);
                    const char* prev_path_tok = NULL;
                    // 收集直到逗号或右括号的 token 作为路径字符串
                    while (!check(p, TOK_COMMA) && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                        const char* txt = tok_text(cur(p));
                        path_append(&path, prev_path_tok, txt);
                        prev_path_tok = txt;
                        advance(p);
                    }
                    int has_range = 0, range_start = 0, range_end = -1;
                    if (path.data && path.len > 0) {
                        char* bracket = strrchr(path.data, '[');
                        if (bracket) {
                            char* tilde = strchr(bracket, '~');
                            char* close = strchr(bracket, ']');
                            if (tilde && close && close > tilde && close == path.data + path.len - 1) {
                                // 解析 start 和 end
                                *tilde = 0; *close = 0;
                                range_start = atoi(bracket + 1);
                                range_end = atoi(tilde + 1);
                                *bracket = 0;  // 截断路径
                                path.len = strlen(path.data);
                                has_range = 1;
                            }
                        }
                    }
                    AstNode* s = ast_literal_str(path.data ? path.data : "", t->line, t->col);
                    vec_push(&n->args, s);
                    if (has_range) {
                        vec_push(&n->args, ast_literal_int(range_start, t->line, t->col));
                        vec_push(&n->args, ast_literal_int(range_end, t->line, t->col));
                    }
                    free(path.data);
                    // 其余参数：按正常表达式解析
                    if (accept(p, TOK_COMMA)) {
                        while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                            vec_push(&n->args, parse_expr(p));
                            if (!accept(p, TOK_COMMA)) break;
                        }
                    }
                    }
                }
                expect(p, TOK_RPAREN, ")");
                free(name);
                return n;
                }
            }
            // 普通变量
            return ast_var(name, t->line, t->col);
        }
        case TOK_LPAREN: {
            advance(p);
            AstNode* e = parse_expr(p);
            if (check(p, TOK_COMMA)) {
                AstNode* tup = ast_new(AST_LIST_LIT, t->line, t->col);
                vec_push(&tup->children, e);
                while (accept(p, TOK_COMMA)) {
                    if (check(p, TOK_RPAREN)) {
                        error_tok(t, "元组元素缺失(逗号后需要表达式)");
                        break;
                    }
                    vec_push(&tup->children, parse_expr(p));
                }
                expect(p, TOK_RPAREN, ")");
                return tup;
            }
            expect(p, TOK_RPAREN, ")");
            return e;
        }
        case TOK_LBRACE: {
            // 列表字面量 {1,2,3}
            advance(p);
            AstNode* n = ast_new(AST_LIST_LIT, t->line, t->col);
            while (!check(p, TOK_RBRACE)) {
                vec_push(&n->children, parse_expr(p));
                if (!accept(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RBRACE, "}");
            return n;
        }
        case TOK_LBRACKET: {
            advance(p);
            AstNode* n = ast_new(AST_LIST_LIT, t->line, t->col);
            while (!check(p, TOK_RBRACKET)) {
                vec_push(&n->children, parse_expr(p));
                if (!accept(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RBRACKET, "]");
            return n;
        }
        default:
            error_tok(t, "意外的token '%s'", tok_type_name(t->type));
            advance(p);
            return ast_new(AST_ERROR, t->line, t->col);
    }
}
