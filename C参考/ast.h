#pragma once
#include "common.h"
#include "lexer.h"

typedef enum {
    AST_INVALID = 0,

    AST_CLASS,
    AST_FUNC,
    AST_HOOK,
    AST_ENUM,
    AST_STRUCT,
    AST_PACKAGE,
    AST_INTERFACE,

    AST_VARDECL,
    AST_ASSIGN,
    AST_IF,
    AST_SELECT,
    AST_LOOP,
    AST_RETURN,
    AST_BREAK,
    AST_CONTINUE,
    AST_WAIT,
    AST_INPUT,
    AST_DESTROY,
    AST_SHOW,
    AST_LISTEN,
    AST_GAMES,
    AST_ASM,
    AST_READFILE,
    AST_BLOCK,
    AST_ACCESS,
    AST_EXPRSTMT,
    AST_TRY,
    AST_THROW,

    AST_BINARY,
    AST_UNARY,
    AST_LITERAL,
    AST_VAR,
    AST_MEMBER,
    AST_INDEX,
    AST_CALL,
    AST_METHODCALL,
    AST_LIST_LIT,
    AST_DICT_LIT,
    AST_NEW,
    AST_REF,
    AST_DEREF,
    AST_HOOKCALL,
    AST_MODCALL,
    AST_LIST_DECL,
    AST_ARRAY_DECL,
    AST_GROUP_DECL,
    AST_RANGE,

    AST_PAIR,
    AST_NAMED_ARG,
    AST_COLOR_SUFFIX,
    AST_TRANSFORM,
    AST_BUTTON_SUFFIX,
    AST_BUTTON_HANDLER,

    AST_CASE,
    AST_ACCESS_LABEL,
    AST_ASM_STMT,

    AST_ERROR,

    AST_LISTEN_EVENT,

    AST_WHEN,
    AST_UI_BLOCK,
} AstType;

typedef enum {
    LIT_INT, LIT_FLOAT, LIT_STRING, LIT_TRUE, LIT_FALSE, LIT_NULL
} LitKind;

typedef enum {
    LOOP_INFINITE,
    LOOP_COUNT,
    LOOP_COND,
    LOOP_CFOR,
    LOOP_FOREACH,
    LOOP_UNTIL,
} LoopKind;

typedef enum {
    ACCESS_PUBLIC, ACCESS_PRIVATE, ACCESS_PROTECTED, ACCESS_STATIC
} AccessKind;

typedef struct AstNode {
    AstType type;
    int     line;
    int     col;

    Vec children;

    LitKind    lit_kind;
    long long  ival;
    double     fval;
    char*      sval;

    int op;
    struct AstNode* lhs;
    struct AstNode* rhs;

    struct AstNode* operand;

    struct AstNode* obj;
    char* member;
    struct AstNode* index;
    int is_null_safe;

    struct AstNode* callee;
    Vec args;
    char* mod_name;
    char* method_name;
    struct AstNode* block_arg;
    Vec second_args;

    Vec var_names;
    Vec var_inits;
    int  is_exist;
    int  is_group;
    int  var_type_tag;
    int  is_const;

    struct AstNode* cond;
    struct AstNode* then_block;
    struct AstNode* else_block;

    struct AstNode* catch_block;
    char*           catch_var;
    struct AstNode* finally_block;

    struct AstNode* subject;
    int  is_cond_select;

    int  is_default;
    struct AstNode* case_cond;

    LoopKind loop_kind;
    struct AstNode* loop_init;
    struct AstNode* loop_cond;
    struct AstNode* loop_step;
    struct AstNode* loop_count;
    struct AstNode* loop_item;
    struct AstNode* loop_item2;
    struct AstNode* loop_body;

    struct AstNode* ret_value;

    struct AstNode* wait_expr;
    int wait_unit;

    struct AstNode* in_prompt;
    struct AstNode* in_target;

    Vec show_args;
    int  show_end;
    int  show_has_size;
    struct AstNode* show_w_expr;
    struct AstNode* show_h_expr;

    struct AstNode* listen_cond;
    struct AstNode* listen_body;

    struct AstNode* event_expr;
    Vec   filters;
    struct AstNode* lambda_func;
    struct AstNode* call_node;

    struct AstNode* games_body;

    int  asm_block;
    Vec  asm_stmts;

    char* rf_path;
    struct AstNode* rf_body;

    char* cls_name;
    char* cls_parent;
    Vec   cls_members;
    int   cls_access;
    Vec   cls_implements;

    Vec   if_methods;
    char* if_parent;

    char* fn_name;
    Vec   fn_params;
    Vec   fn_param_defaults;
    int   fn_vararg;
    struct AstNode* fn_body;

    char* hk_name;
    Vec   hk_param_types;

    char* enum_name;
    Vec   enum_members;

    char* struct_name;
    Vec   struct_fields;
    Vec   struct_types;

    char* pkg_name;
    Vec   pkg_members;

    int   access_kind;

    int   arr_size;
    int   bin_width;
    struct AstNode* arr_init;

    char* new_cls_name;
    Vec new_args;
    int  is_ctor;

    struct AstNode* pair_left;
    struct AstNode* pair_right;

    struct AstNode* base_expr;
    struct AstNode* color_expr;
    int is_filled;
    struct AstNode* alpha_expr;
    Vec   named_args;

    int   button_id;
    int   btn_lbl;

    struct AstNode* from_expr;
    struct AstNode* to_expr;

    char* asm_text;

    void* sem;
} AstNode;

AstNode* ast_new(AstType type, int line, int col);
AstNode* ast_new_from_tok(Token* tok);
void     ast_add_child(AstNode* parent, AstNode* child);
void     ast_dump(AstNode* node, int indent);
const char* ast_type_name(AstType t);

AstNode* ast_literal_int(long long v, int line, int col);
AstNode* ast_literal_float(double v, int line, int col);
AstNode* ast_literal_str(const char* v, int line, int col);
AstNode* ast_literal_kind(LitKind k, int line, int col);
AstNode* ast_var(const char* name, int line, int col);
AstNode* ast_binary(int op, AstNode* l, AstNode* r, int line, int col);
AstNode* ast_unary(int op, AstNode* operand, int line, int col);
