// Atlanage 抽象语法树
#pragma once
#include "common.h"
#include "lexer.h"

// AST节点类型
typedef enum {
    AST_INVALID = 0,

    // 顶层声明
    AST_CLASS,          // 类定义
    AST_FUNC,           // 声明 函数
    AST_HOOK,           // 创建引子
    AST_ENUM,           // Token类型{} 枚举
    AST_STRUCT,         // Token结构{} 结构
    AST_PACKAGE,        // 包
    AST_INTERFACE,      // 接口定义

    // 语句
    AST_VARDECL,        // 设 (单/多变量, 存在或初始化)
    AST_ASSIGN,         // 赋值 (= += -=)
    AST_IF,
    AST_SELECT,         // 选择/情况/默认
    AST_LOOP,           // 循环 (5种形式)
    AST_RETURN,         // 返回值
    AST_BREAK,          // 跳出
    AST_CONTINUE,       // 继续
    AST_WAIT,           // 等待 N秒/分/时
    AST_INPUT,          // 输入
    AST_DESTROY,        // 销毁 对象
    AST_SHOW,           // 显示 <<
    AST_LISTEN,         // 监听
    AST_GAMES,          // games
    AST_ASM,            // 汇编(单行/块)
    AST_READFILE,       // 读取文件(路径){块}
    AST_BLOCK,          // 语句块
    AST_ACCESS,         // 公开:/私有:/受保护的: 块
    AST_EXPRSTMT,       // 表达式语句
    AST_TRY,            // 尝试{...}捕获(错误){...}最终{...}
    AST_THROW,          // 抛出 [值];

    // 表达式
    AST_BINARY,         // 二元运算
    AST_UNARY,          // 一元运算 (! * & -)
    AST_LITERAL,        // 字面量
    AST_VAR,            // 变量引用
    AST_MEMBER,         // 成员访问 a.b
    AST_INDEX,          // 索引 a[b]
    AST_CALL,           // 函数调用 f(...)
    AST_METHODCALL,     // 方法调用 obj.m(...)
    AST_LIST_LIT,       // 列表字面量 {1,2,3} 或 []
    AST_DICT_LIT,       // 数组/字典字面量 {} (后续填键值)
    AST_NEW,            // 创建 对象
    AST_REF,            // 取引用 &a
    AST_DEREF,          // 解引用 *p
    AST_HOOKCALL,       // 引子调用 引用.名(args)=变量
    AST_MODCALL,        // 模块调用 网络.获取(...)
    AST_LIST_DECL,      // 列表声明 列表 f[10]={...}
    AST_ARRAY_DECL,     // 数组声明 数组 x={}
    AST_GROUP_DECL,     // 组集声明 设 组集 x=[]
    AST_RANGE,          // 范围 a~b (文件读取)

    // AUI 重构:新表达式节点
    AST_PAIR,           // 尺寸对 (宽:高) 如 (800:600)
    AST_NAMED_ARG,      // 命名实参 名:值
    AST_COLOR_SUFFIX,   // 颜色后缀 expr[颜色] 或 expr[颜色*]
    AST_TRANSFORM,      // 变换 expr >> expr (从...变成...)
    AST_BUTTON_SUFFIX,  // 按钮后缀 expr.按钮 (为绘制的图形赋予按钮属性)
    AST_BUTTON_HANDLER, // 按钮事件 id:N(文字){...}

    // 特殊
    AST_CASE,           // 选择的情况分支
    AST_ACCESS_LABEL,   // 公开:/私有:/受保护的:
    AST_ASM_STMT,       // 汇编块内单条指令

    // 错误占位
    AST_ERROR,          // 解析错误节点（占位，防止表达式层对 NULL 解引用）

    // 监听形态三: 事件订阅
    AST_LISTEN_EVENT,   // 监听(事件:输入.xxx, 键:y){...} 事件订阅

    // 控件层
    AST_WHEN,           // 当.点击{...} 控件事件块(语义层合成 __控件事件 调用)
    AST_UI_BLOCK,       // 行(...){...} 控件构造块(块归属当前容器)
} AstType;

// 字面量子类型
typedef enum {
    LIT_INT, LIT_FLOAT, LIT_STRING, LIT_TRUE, LIT_FALSE, LIT_NULL
} LitKind;

// 循环形式
typedef enum {
    LOOP_INFINITE,  // 循环{...}
    LOOP_COUNT,     // 循环(10){...}
    LOOP_COND,      // 循环(条件){...}
    LOOP_CFOR,      // 循环(设 i=0;i<n;i++){...}
    LOOP_FOREACH,   // 循环(设 项 : 列表){...}
    LOOP_UNTIL,     // 执行{...}直到(条件) do-until
} LoopKind;

// 访问修饰符
typedef enum {
    ACCESS_PUBLIC, ACCESS_PRIVATE, ACCESS_PROTECTED, ACCESS_STATIC
} AccessKind;

// AST节点结构
typedef struct AstNode {
    AstType type;
    int     line;
    int     col;

    // 通用子节点列表（用于block、args、members、cases等）
    Vec children;

    // 按类型使用的字段（平铺，简化代码）
    // AST_LITERAL
    LitKind    lit_kind;
    long long  ival;
    double     fval;
    char*      sval;       // 字符串值(已解码转义) 或 标识符名

    // AST_VAR / AST_MEMBER / AST_CALL的函数名
    // sval 复用作为名字

    // AST_BINARY / AST_ASSIGN
    int op;                // TokenType of operator
    struct AstNode* lhs;
    struct AstNode* rhs;

    // AST_UNARY
    struct AstNode* operand;

    // AST_MEMBER / AST_INDEX
    struct AstNode* obj;
    char* member;          // 成员名 (AST_MEMBER)
    struct AstNode* index; // 索引表达式 (AST_INDEX)
    int is_null_safe;      // ?. 空安全访问（obj 为空则结果为空）

    // AST_CALL / AST_METHODCALL / AST_HOOKCALL / AST_MODCALL
    struct AstNode* callee; // 被调用的函数/方法表达式
    Vec args;              // 参数列表 AstNode*
    char* mod_name;        // 模块名 (AST_MODCALL: "网络"/"进程"/"内存"...)
    char* method_name;     // 方法名 (AST_METHODCALL/AST_MODCALL)
    struct AstNode* block_arg;  // AST_MODCALL: 可选 {...} 块语法糖
    Vec second_args;       // AST_MODCALL: 第二个参数组 (args1)(args2) 语法

    // AST_VARDECL
    Vec var_names;         // 变量名 char* (多变量声明)
    Vec var_inits;         // 初始化表达式 AstNode*
    int  is_exist;         // 是否"存在"声明
    int  is_group;         // 是否组集声明
    int  var_type_tag;     // 0=普通 1=列表 2=数组 3=组集
    int  is_const;         // 是否"固定"常量声明

    // AST_IF
    struct AstNode* cond;
    struct AstNode* then_block;
    struct AstNode* else_block; // else部分（可能是AST_IF形成链）

    // AST_TRY
    struct AstNode* catch_block;    // 捕获体（可能为空）
    char*           catch_var;      // 捕获变量名（可能为空）
    struct AstNode* finally_block;  // 最终体（可能为空）

    // AST_SELECT
    struct AstNode* subject;// 选择(a)中的a
    int  is_cond_select;    // 是否条件形式 选择(a>0)
    // cases存在children

    // AST_CASE
    int  is_default;        // 是否默认分支
    struct AstNode* case_cond; // 情况 N (expr) 中的条件（条件形式）

    // AST_LOOP
    LoopKind loop_kind;
    struct AstNode* loop_init;  // C风格初始化
    struct AstNode* loop_cond;  // 条件 / foreach时的迭代对象
    struct AstNode* loop_step;  // C风格更新
    struct AstNode* loop_count; // 次数循环的次数
    struct AstNode* loop_item;  // foreach时的元素变量名节点
    struct AstNode* loop_item2; // foreach字典时的键变量名节点（键, 值 : 字典）
    struct AstNode* loop_body;

    // AST_RETURN
    struct AstNode* ret_value;

    // AST_WAIT
    struct AstNode* wait_expr; // 等待的时间值（可能是变量）
    int wait_unit;             // TOK_SEC/TOK_MIN/TOK_HOUR

    // AST_INPUT
    struct AstNode* in_prompt;
    struct AstNode* in_target; // &b 中的b（可能为NULL表示返回值形式）

    // AST_SHOW
    Vec show_args;        // 显示<<的参数列表
    int  show_end;        // 是否带<<end
    int  show_has_size;   // 是否带 (w,h) 尺寸参数
    struct AstNode* show_w_expr;  // 宽（像素）表达式
    struct AstNode* show_h_expr;  // 高（像素）表达式

    // AST_LISTEN
    struct AstNode* listen_cond; // 监听条件（可能是AST_LIST_LIT如[w]）
    struct AstNode* listen_body;

    // AST_LISTEN_EVENT
    struct AstNode* event_expr;  // 事件名表达式(输入.键盘按下 → AST_MODCALL)
    Vec   filters;               // 过滤参数列表(AST_NAMED_ARG*; 可空)
    struct AstNode* lambda_func; // 回调 lambda 包装节点(AST_FUNC, fn_name 空)
    struct AstNode* call_node;   // 语义层合成的 __事件订阅 调用(AST_CALL)

    // AST_GAMES
    struct AstNode* games_body;

    // AST_DESTROY（复用 operand 作为要销毁的实例表达式）

    // AST_ASM
    int  asm_block;       // 0=单行 汇编("nop"); 1=块 汇编{...}
    Vec  asm_stmts;       // 块内指令字符串 char*

    // AST_READFILE
    char* rf_path;        // 文件路径
    struct AstNode* rf_body;

    // AST_CLASS
    char* cls_name;
    char* cls_parent;     // 继承的父类名（NULL=无）
    Vec   cls_members;    // 类成员 AstNode* (字段/方法/访问标签/嵌套类)
    int   cls_access;     // 当前访问修饰符（解析时用）
    Vec   cls_implements; // 实现的接口名 char*

    // AST_INTERFACE
    Vec   if_methods;     // 接口方法声明（AST_FUNC，无 body）
    char* if_parent;      // 继承的父接口名（NULL=无）

    // AST_FUNC
    char* fn_name;
    Vec   fn_params;      // 参数名 char*
    Vec   fn_param_defaults; // 参数默认值 AstNode*（NULL=无默认值）
    int   fn_vararg;      // 是否可变参数（最后一个参数接收任意多个值）
    struct AstNode* fn_body;

    // AST_HOOK
    char* hk_name;
    Vec   hk_param_types; // 参数类型名 char* (如"整数","字符串")

    // AST_ENUM (Token类型)
    char* enum_name;      // 别名 如MyColor
    Vec   enum_members;   // 枚举成员名 char*

    // AST_STRUCT (Token结构)
    char* struct_name;    // 别名 如MyPoint
    Vec   struct_fields;  // 字段名 char*
    Vec   struct_types;   // 字段类型 char* (int/float/string)

    // AST_PACKAGE
    char* pkg_name;
    Vec   pkg_members;

    // AST_ACCESS / AST_ACCESS_LABEL
    int   access_kind;    // AccessKind

    // AST_LIST_DECL / AST_ARRAY_DECL
    int   arr_size;       // 列表 f[10] 中的10
    int   bin_width;      // 二进制写入[位宽](...) 中的位宽（0=未指定）
    struct AstNode* arr_init; // 初始化列表

    // AST_NEW
    char* new_cls_name;   // 创建 类名
    Vec new_args;           // AST_NEW 的构造函数参数（创建 类名(参数)）
    int  is_ctor;           // AST_FUNC: 是否是构造函数

    // AST_HOOKCALL专用 (sval作为目标变量名)
    // hook_name在method_name, args在args, 目标变量在lhs

    // AST_RANGE
    // lhs = 起始, rhs = 结束

    // AST_PAIR (尺寸对 800:600)
    struct AstNode* pair_left;   // 左值(如 800)
    struct AstNode* pair_right;  // 右值(如 600)

    struct AstNode* base_expr;   // 被修饰的基础表达式(通常是 AST_MODCALL)
    struct AstNode* color_expr;  // 颜色表达式(如 红,或 0xFF0000)
    int is_filled;               // 1=填充,0=轮廓
    struct AstNode* alpha_expr;  // 透明度表达式
    Vec   named_args;            // 命名属性列表(AST_NAMED_ARG*; 可空)

    // AST_BUTTON_HANDLER (id:N(文字){...})
    int   button_id;             // 按钮 ID
    int   btn_lbl;               // 处理器 thunk 的全局唯一标号 id（codegen 分配）
    // sval 复用作为按钮显示文字
    // fn_body 复用作为按钮点击回调体

    // AST_TRANSFORM (从...变成... expr >> expr)
    struct AstNode* from_expr;   // 起始值
    struct AstNode* to_expr;     // 目标值

    // AST_LIST_LIT / AST_DICT_LIT
    // 元素在 children

    // AST_ASM_STMT (块内单条)
    char* asm_text;

    // 语义分析附加信息（semantic.c 设置，codegen.c 读取）
    void* sem;
} AstNode;

// AST构造辅助
AstNode* ast_new(AstType type, int line, int col);
AstNode* ast_new_from_tok(Token* tok);
void     ast_add_child(AstNode* parent, AstNode* child);
void     ast_dump(AstNode* node, int indent); // 调试打印
const char* ast_type_name(AstType t);

// 节点构造快捷方式
AstNode* ast_literal_int(long long v, int line, int col);
AstNode* ast_literal_float(double v, int line, int col);
AstNode* ast_literal_str(const char* v, int line, int col);
AstNode* ast_literal_kind(LitKind k, int line, int col);
AstNode* ast_var(const char* name, int line, int col);
AstNode* ast_binary(int op, AstNode* l, AstNode* r, int line, int col);
AstNode* ast_unary(int op, AstNode* operand, int line, int col);
