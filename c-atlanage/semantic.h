// Atlanage 语义分析（v0.1）
#pragma once
#include "common.h"
#include "ast.h"

// 静态类型种类
enum TypeKind {
    T_UNKNOWN = 0,  // 未知/动态
    T_INT,          // 整数（含 bool，因为 bool 运算和 int 类似）
    T_FLOAT,        // 浮点
    T_STR,          // 字符串
    T_BOOL,         // 布尔
    T_NULL,         // 空值
    T_LIST,         // 列表
};

// 类
typedef struct SemClass {
    char* name;            // 类名
    char* parent;          // 父类名（NULL 无）
    struct SemClass* parent_cls;
    Vec   fields;          // char* 字段名（继承字段在前）
    Vec   field_types;     // SemClass* 字段类型（NULL=未知），索引与 fields 对应
    Vec   methods;         // SemMethod*
    Vec   enum_vals;       // char* 枚举成员名（Token类型 专用）
    Vec   static_fields;   // char* 静态字段名（静态: 段内声明的字段）
    Vec   implements;      // char* 实现的接口名
    int   nfields;         // 总字段数（含继承）
    int   id;              // 类 id（用于 __atl_singleton_<id> / __atl_clsname_<id>）
    char* pkg_name;        // 包名（NULL=顶层类）
    int   is_interface;    // 1=接口（不生成实例/单例）
    int   access;          // ACCESS_PUBLIC/ACCESS_PRIVATE/ACCESS_PROTECTED（包内类, 顶层=公开）
} SemClass;

// 方法/函数/引子/lambda 统一表示
typedef struct SemMethod {
    char* name;
    SemClass* owner;       // 定义该方法的类（NULL=顶层函数/引子）
    AstNode* func;         // AST_FUNC
    int  nparams;
    int  id;               // 全局唯一 id（标号 __atl_method_<id> / __atl_func_<id> / __atl_hook_<id> / __atl_lambda_<id>）
    int  kind;             // 0=method 1=topfunc 2=hook 3=lambda
    int  is_ctor;          // 是否是构造函数
    int  is_static;        // 是否 静态: 段内的方法
    int  access;           // ACCESS_PUBLIC/ACCESS_PRIVATE/ACCESS_PROTECTED（默认私有）
    char* pkg_name;        // 所属包名（NULL=顶层; collect_package 设置, 私有可见性检查用）
    int  vararg;           // 是否可变参数
    Vec  param_defaults;   // 参数默认值 AstNode*（NULL=无），与 fn_params 对齐
    struct SemFunc* sem_func;  // 函数语义（局部变量等），避免覆盖 AstNode->sem
    int  ret_type_kind;    // 返回类型 TypeKind
} SemMethod;

// 函数局部信息（挂在 AST_FUNC->sem）
typedef struct SemLocal {
    char* name;
    int  offset;           // rbp 负偏移
    struct SemClass* type_cls;  // 推断的变量类型（来自 创建 类名:变量名），NULL=未知
    int  type_kind;        // TypeKind，流敏感推断的变量类型
    int  is_const;         // 是否 固定 常量（禁止赋值）
} SemLocal;

// DCS 域格（v1：只做 INT）
// 复用 ret_type_kind 的余归纳模式：初始全部乐观为 DOM_INT，只降不升。
enum { DOM_TOP = 0, DOM_INT = 1 };

// 编译器选项
typedef struct {
    int no_fastfn;
    int fast_otc;    // 1=-fastotc（打开 RAI 运行时观测选择；默认 0）
    int flash;       // -1=挡R（只测量）；0=默认；1/2/3=挡位
} CompilerOptions;
extern CompilerOptions g_opt;

typedef struct SemFunc {
    SemClass* owner_cls;
    char* pkg_name;        // 所属包名（NULL=顶层; sem_analyze_func_sm 时从 sm 复制, 私有检查用）
    int  nparams;
    int  frame_size;       // 16 对齐
    Vec  locals;           // SemLocal*
    // DCS 域闭合分析
    int  dom_closed;       // 1=域闭合（可发快入口）；0=不闭合
    int  dom_ret;          // 返回域：DOM_TOP / DOM_INT（DCS 自证，不依赖 ret_type_kind）
    int  dom_line;         // 首个不闭合违例的源码行（调试/报告用）
    int  n_dom_params;     // dom_params 长度（=nparams）
    int* dom_params;       // 每参数域：DOM_TOP / DOM_INT
    char dom_reason[96];   // 首个不闭合原因（调试/挡R报告用）
} SemFunc;

// 节点语义信息（挂在 node->sem）
typedef struct SemNode {    int kind;              // SN_*
    int offset;            // LOCAL: rbp 偏移；FIELD: 字段索引；GLOBAL: 全局索引
    SemClass* cls;         // SV_CLASS / SC_METHOD 时
    int target_id;         // SC_FUNC/SC_METHOD/PKGFUNC: 方法/函数 id
    int n_args;            // 实参数量
    int builtin_id;        // SC_BUILTIN
    int strmethod_id;      // SC_STRMETHOD
    int modcall_id;        // SC_MODCALL
    int enum_val;          // SM_ENUM
    int type_kind;         // 表达式结果类型 TypeKind
    int fast_call;
    int otc_id;
    long long ival;        // SN_CONST: 常量值 (AUI 颜色常量)
} SemNode;

// SemNode.kind 枚举
enum {
    SN_NONE = 0,
    // AST_VAR
    SN_LOCAL, SN_FIELD, SN_GLOBAL, SN_CLASS, SN_SPECIAL, SN_BUILTIN_VAR, SN_CONST,
    // AST_CALL / AST_METHODCALL
    SN_FUNC, SN_METHOD, SN_BUILTIN, SN_LAMBDA, SN_PKGFUNC, SN_STRMETHOD, SN_MODCALL, SN_DISPATCH,
    // AST_MEMBER
    SN_MEM_FIELD, SN_MEM_STRLEN, SN_MEM_STRMETHOD, SN_MEM_ENUM, SN_MEM_ARGC, SN_MEM_LISTLEN, SN_MEM_BUILTIN,
    SN_MEM_STATIC_FIELD   // 类名.静态字段（offset=静态字段索引, cls=类）
};

// 入口
typedef struct {
    SemClass*  cls;
    SemMethod* method;
} SemEntry;

// 全局表
extern Vec g_sem_classes;     // SemClass*
extern Vec g_sem_funcs;       // SemMethod*（顶层函数，kind=1）
extern Vec g_sem_hooks;       // SemMethod*（引子，kind=2）
extern Vec g_sem_lambdas;     // SemMethod*（lambda，kind=3）
extern Vec g_sem_globals;     // char*（全局变量名，索引=global_idx）
extern Vec g_sem_global_decls; // AstNode*（顶层全局变量声明，含初始化表达式）
extern Vec g_sem_entries;
extern Vec g_top_exprs; // 顶层表达式语句（图形.窗口.创建等）     // SemEntry
extern SemFunc g_top_func; // 顶层虚拟函数帧（顶层 if/loop/select 内局部变量作用域）

// 类字段初始化器注册表（codegen 创建实例时求值写入）
typedef struct FieldInitEntry {
    char* cls;        // 类名
    char* field;      // 字段名
    AstNode* init;    // 初始化表达式（已语义解析）
    int is_static;    // 1=静态字段（__atl_main 中求值写入全局槽）
} FieldInitEntry;
extern Vec g_field_inits;  // FieldInitEntry*

// 入口
void sem_analyze(Vec* decls);
int  sem_dcs_int_provable(AstNode* e, SemFunc* sf);  // 实参严格的 INT 可证性

// 查找
SemClass*  sem_find_class(const char* name);
SemMethod* sem_find_method(SemClass* cls, const char* name);  // 含继承查找
SemClass*  sem_resolve_class_name(const char* name);  // 处理 包.类 形式
SemMethod* sem_find_topfunc(const char* name);
SemMethod* sem_find_hook(const char* name);
int        sem_find_field(SemClass* cls, const char* name);  // 返回索引，-1 不存在
SemClass*  sem_find_field_type(SemClass* cls, int fi);  // 字段类型（NULL=未知）
void       sem_set_field_type(SemClass* cls, int fi, SemClass* type_cls);
int        sem_find_global(const char* name);  // 返回索引，-1 不存在

// 内置函数 id
enum BuiltinId {
    B_PRINT = 1, B_ERRPRINT, B_INPUT, B_NUM, B_CHR, B_FORMAT,
    B_MILLIS, B_TIME,
    B_FILE_CREATE, B_FILE_OPEN, B_FILE_CLOSE, B_FILE_WRITE, B_FILE_READ, B_FILE_READ_LINES,
    B_BIN_WRITE, B_BIN_READ, B_WRITE_BYTES, B_READ_BYTES, B_FILE_SIZE,
    B_SB_CLEAR, B_SB_APPEND, B_SB_BUILD,
    B_LISTEN, B_GAMES, B_SHOW_ONE, B_SHOW_END, B_MEM_ALLOC, B_MEM_FREE,
    B_MEM_REALLOC, B_MEM_ALLOC_EXEC, B_MEM_SET_EXEC,
    B_NET_GET, B_NET_POST, B_NET_RESOLVE, B_NET_PING, B_NET_ALIVE,
    B_PROC_CREATE, B_PROC_WAIT, B_PROC_JOIN, B_SYNC_LOCK, B_SYNC_UNLOCK,
    B_ATOMIC_INC, B_ATOMIC_DEC, B_THREAD_ID,
    B_SYS_EXEC, B_SYS_GETFN, B_SYS_CALL,
    B_JSON_PARSE, B_JSON_SER, B_REGEX_MATCH,
    B_CODEPOINT, B_TOINT, B_SPLIT_LINES, B_MEM_REPORT, B_FIND_FROM,
    B_DICT_GET, B_DICT_SET, B_FP_BITS, B_MKDIR,
    B_MICROS = 62
};

// 字符串/容器方法 id
enum StrMethodId {
    SM_LEN = 1, SM_CONTAINS, SM_SUB, SM_STARTS, SM_ENDS,
    SM_FIND_COUNT, SM_FIND_LINE, SM_FIND_POS, SM_ADD, SM_LIST_ADD,
    SM_BYTE, SM_BYTE_SUB,
    // 字符串方法扩容（介绍2.md）
    SM_UPPER, SM_LOWER, SM_REPLACE, SM_SPLIT, SM_TRIM, SM_REPEAT, SM_EQUALS,
    // 容器方法扩容（介绍2.md）
    SM_LIST_DELETE, SM_LIST_CLEAR, SM_LIST_SORT, SM_LIST_REVERSE,
    SM_LIST_CONTAINS, SM_LIST_FIND, SM_LIST_COUNT,
    SM_DICT_HAS_KEY, SM_DICT_DELETE_KEY, SM_DICT_KEYS, SM_DICT_VALUES,
    // 函数式方法（介绍2.md）
    SM_LIST_MAP, SM_LIST_FILTER, SM_LIST_REDUCE
};

// 模块方法 id
enum ModCallId {
    MC_MATH_ADD = 1, MC_MATH_SUB, MC_MATH_MUL, MC_MATH_DIV, MC_MATH_ABS,
    MC_MATH_FLOOR, MC_MATH_MOD, MC_MATH_AVG, MC_MATH_MAX, MC_MATH_MIN,
    MC_NET_GET, MC_NET_POST, MC_NET_RESOLVE, MC_NET_PING, MC_NET_ALIVE,
    MC_PROC_CREATE, MC_PROC_WAIT, MC_PROC_JOIN,
    MC_SYNC_LOCK_CREATE, MC_SYNC_LOCK, MC_SYNC_UNLOCK, MC_ATOMIC_INC, MC_ATOMIC_DEC, MC_THREAD_ID,
    MC_SB_APPEND, MC_SB_BUILD, MC_SB_CLEAR,
    MC_MEM_ALLOC, MC_MEM_FREE, MC_MEM_REALLOC, MC_MEM_ALLOC_EXEC, MC_MEM_SET_EXEC,
    MC_MEM_READBYTE, MC_MEM_WRITEBYTE, MC_MEM_EXEC,
    MC_SYS_EXEC, MC_SYS_GETFN, MC_SYS_CALL, MC_SYS_CHDIR, MC_SYS_GETCWD,
    MC_JSON_PARSE, MC_JSON_SER, MC_REGEX_MATCH,
    MC_FILE_CREATE, MC_FILE_OPEN, MC_FILE_CLOSE, MC_FILE_WRITE, MC_FILE_READ,
    MC_BIN_WRITE, MC_BIN_READ,
    MC_STR_FROM_MEM,
    MC_MOD_IMPORT, MC_LISTEN, MC_GAMES,
    // 图形模块(AUI)
    MC_GFX_WIN_OPEN, MC_GFX_WIN_CLOSE, MC_GFX_PRESENT,
    MC_GFX_POLL, MC_GFX_FB_PIXELS, MC_GFX_FB_SIZE, MC_GFX_CLEAR,
    MC_GFX_FILL_RECT, MC_GFX_DRAW_PIXEL, MC_GFX_DRAW_LINE,
    MC_GFX_DRAW_TEXT, MC_GFX_TEXT_SIZE, MC_GFX_LOAD_BMP,
    MC_GFX_DRAW_BMP, MC_GFX_BEGIN_FRAME, MC_GFX_END_FRAME,
    // 多级点分 API
    MC_GFX_WIN_TITLE, MC_GFX_WIN_SIZE, MC_GFX_WIN_FULLSCREEN, MC_GFX_WIN_QUERY,
    MC_GFX_WIN_VSYNC, MC_GFX_WIN_FPS,
    MC_GFX_DRAW_CIRCLE, MC_GFX_DRAW_TRIANGLE, MC_GFX_DRAW_POLYGON, MC_GFX_SET_CURRENT,
    // 图形.按钮.* (AUI 按钮控件)
    MC_GFX_BUTTON_REG, MC_GFX_BUTTON_RENDER, MC_GFX_BUTTON_HANDLE,
    // 包管理基础设施: 目录枚举/删除 + 二进制原语
    MC_FILE_LIST_DIR, MC_FILE_DELETE, MC_FILE_RMDIR,
    MC_FILE_LOAD_MEM, MC_FILE_SAVE_MEM, MC_NET_GET_FILE,
    // GPU 渲染后端: GL 模块 + VK 模块
    MC_GL_WIN_CREATE, MC_GL_WIN_CLOSE, MC_GL_WIN_SHOW, MC_GL_WIN_TITLE,
    MC_GL_PRESENT, MC_GL_CLEAR, MC_GL_POLL, MC_GL_VERSION, MC_GL_RENDERER,
    MC_GL_GETPROC, MC_GL_CALL, MC_GL_CALL_RAW,
    MC_GL_BEGIN, MC_GL_END, MC_GL_VERTEX, MC_GL_COLOR,
    MC_GL_MATRIX_MODE, MC_GL_LOAD_IDENTITY, MC_GL_ORTHO, MC_GL_ROTATE,
    MC_GL_TRANSLATE, MC_GL_SCALE, MC_GL_DRAW_ARRAYS,
    MC_GPU_MEM_WRITE, MC_GPU_MEM_READ, MC_GPU_MEM_ZERO, MC_GPU_MEM_WRITEF, MC_GPU_MEM_PUTS,
    MC_VK_LOAD, MC_VK_VERSION, MC_VK_GETPROC, MC_VK_GETPROC_LDR, MC_VK_MODULE_HANDLE,
    MC_VK_CALL, MC_VK_CALL_RAW, MC_VK_CALL_ADDR,
    MC_VK_WIN_CREATE, MC_VK_WIN_CLOSE, MC_VK_WIN_SHOW, MC_VK_POLL,
    // 新一代 AUI 基础: 文本绘制 / 设置当前 / 垂直同步
    MC_GL_TEXT_DRAW, MC_GL_SET_CURRENT, MC_GL_SET_VSYNC,
    // 输入状态查询: 输入.* 模块
    MC_INPUT_KEY_DOWN, MC_INPUT_KEY_PRESSED, MC_INPUT_MOUSE_POS,
    MC_INPUT_MOUSE_BUTTON, MC_INPUT_SYNC,
    // 控件层: 数值与 AT 链对齐(atl_semantic.at)
    MC_GL_PRESENT_GDI,
    MC_STR_CONTAINS,     // =139 字符串.包含(字符串,子串) — 命名空间形式
    MC_GL_WIN_SIZE,      // =140 GL.窗口.大小(窗口,缓冲) — 查询客户区尺寸
    MC_GL_MSG_PUMP,      // =141 GL.消息泵(窗口) — 仅泵消息不进队
    MC_GL_EVENT_TAKE     // =142 GL.事件.取出(窗口,缓冲) — 仅出队不泵
};
