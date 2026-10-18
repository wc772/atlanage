#pragma once
#include "common.h"
#include "ast.h"

enum TypeKind {
    T_UNKNOWN = 0,
    T_INT,
    T_FLOAT,
    T_STR,
    T_BOOL,
    T_NULL,
    T_LIST,
};

typedef struct SemClass {
    char* name;
    char* parent;
    struct SemClass* parent_cls;
    Vec   fields;
    Vec   field_types;
    Vec   methods;
    Vec   enum_vals;
    Vec   static_fields;
    Vec   implements;
    int   nfields;
    int   id;
    char* pkg_name;
    int   is_interface;
    int   access;
} SemClass;

typedef struct SemMethod {
    char* name;
    SemClass* owner;
    AstNode* func;
    int  nparams;
    int  id;
    int  kind;
    int  is_ctor;
    int  is_static;
    int  access;
    char* pkg_name;
    int  vararg;
    Vec  param_defaults;
    struct SemFunc* sem_func;
    int  ret_type_kind;
} SemMethod;

typedef struct SemLocal {
    char* name;
    int  offset;
    struct SemClass* type_cls;
    int  type_kind;
    int  is_const;
} SemLocal;

enum { DOM_TOP = 0, DOM_INT = 1 };

typedef struct {
    int no_fastfn;
    int fast_otc;
    int flash;
} CompilerOptions;
extern CompilerOptions g_opt;

typedef struct SemFunc {
    SemClass* owner_cls;
    char* pkg_name;
    int  nparams;
    int  frame_size;
    Vec  locals;

    int  dom_closed;
    int  dom_ret;
    int  dom_line;
    int  n_dom_params;
    int* dom_params;
    char dom_reason[96];
} SemFunc;

typedef struct SemNode {    int kind;
    int offset;
    SemClass* cls;
    int target_id;
    int n_args;
    int builtin_id;
    int strmethod_id;
    int modcall_id;
    int enum_val;
    int type_kind;
    int fast_call;
    int otc_id;
    long long ival;
} SemNode;

enum {
    SN_NONE = 0,

    SN_LOCAL, SN_FIELD, SN_GLOBAL, SN_CLASS, SN_SPECIAL, SN_BUILTIN_VAR, SN_CONST,

    SN_FUNC, SN_METHOD, SN_BUILTIN, SN_LAMBDA, SN_PKGFUNC, SN_STRMETHOD, SN_MODCALL, SN_DISPATCH,

    SN_MEM_FIELD, SN_MEM_STRLEN, SN_MEM_STRMETHOD, SN_MEM_ENUM, SN_MEM_ARGC, SN_MEM_LISTLEN, SN_MEM_BUILTIN,
    SN_MEM_STATIC_FIELD
};

typedef struct {
    SemClass*  cls;
    SemMethod* method;
} SemEntry;

extern Vec g_sem_classes;
extern Vec g_sem_funcs;
extern Vec g_sem_hooks;
extern Vec g_sem_lambdas;
extern Vec g_sem_globals;
extern Vec g_sem_global_decls;
extern Vec g_sem_entries;
extern Vec g_top_exprs;
extern SemFunc g_top_func;

typedef struct FieldInitEntry {
    char* cls;
    char* field;
    AstNode* init;
    int is_static;
} FieldInitEntry;
extern Vec g_field_inits;

void sem_analyze(Vec* decls);
int  sem_dcs_int_provable(AstNode* e, SemFunc* sf);

SemClass*  sem_find_class(const char* name);
SemMethod* sem_find_method(SemClass* cls, const char* name);
SemClass*  sem_resolve_class_name(const char* name);
SemMethod* sem_find_topfunc(const char* name);
SemMethod* sem_find_hook(const char* name);
int        sem_find_field(SemClass* cls, const char* name);
SemClass*  sem_find_field_type(SemClass* cls, int fi);
void       sem_set_field_type(SemClass* cls, int fi, SemClass* type_cls);
int        sem_find_global(const char* name);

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

enum StrMethodId {
    SM_LEN = 1, SM_CONTAINS, SM_SUB, SM_STARTS, SM_ENDS,
    SM_FIND_COUNT, SM_FIND_LINE, SM_FIND_POS, SM_ADD, SM_LIST_ADD,
    SM_BYTE, SM_BYTE_SUB,

    SM_UPPER, SM_LOWER, SM_REPLACE, SM_SPLIT, SM_TRIM, SM_REPEAT, SM_EQUALS,

    SM_LIST_DELETE, SM_LIST_CLEAR, SM_LIST_SORT, SM_LIST_REVERSE,
    SM_LIST_CONTAINS, SM_LIST_FIND, SM_LIST_COUNT,
    SM_DICT_HAS_KEY, SM_DICT_DELETE_KEY, SM_DICT_KEYS, SM_DICT_VALUES,

    SM_LIST_MAP, SM_LIST_FILTER, SM_LIST_REDUCE
};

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

    MC_GFX_WIN_OPEN, MC_GFX_WIN_CLOSE, MC_GFX_PRESENT,
    MC_GFX_POLL, MC_GFX_FB_PIXELS, MC_GFX_FB_SIZE, MC_GFX_CLEAR,
    MC_GFX_FILL_RECT, MC_GFX_DRAW_PIXEL, MC_GFX_DRAW_LINE,
    MC_GFX_DRAW_TEXT, MC_GFX_TEXT_SIZE, MC_GFX_LOAD_BMP,
    MC_GFX_DRAW_BMP, MC_GFX_BEGIN_FRAME, MC_GFX_END_FRAME,

    MC_GFX_WIN_TITLE, MC_GFX_WIN_SIZE, MC_GFX_WIN_FULLSCREEN, MC_GFX_WIN_QUERY,
    MC_GFX_WIN_VSYNC, MC_GFX_WIN_FPS,
    MC_GFX_DRAW_CIRCLE, MC_GFX_DRAW_TRIANGLE, MC_GFX_DRAW_POLYGON, MC_GFX_SET_CURRENT,

    MC_GFX_BUTTON_REG, MC_GFX_BUTTON_RENDER, MC_GFX_BUTTON_HANDLE,

    MC_FILE_LIST_DIR, MC_FILE_DELETE, MC_FILE_RMDIR,
    MC_FILE_LOAD_MEM, MC_FILE_SAVE_MEM, MC_NET_GET_FILE,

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

    MC_GL_TEXT_DRAW, MC_GL_SET_CURRENT, MC_GL_SET_VSYNC,

    MC_INPUT_KEY_DOWN, MC_INPUT_KEY_PRESSED, MC_INPUT_MOUSE_POS,
    MC_INPUT_MOUSE_BUTTON, MC_INPUT_SYNC,

    MC_GL_PRESENT_GDI,
    MC_STR_CONTAINS,
    MC_GL_WIN_SIZE,
    MC_GL_MSG_PUMP,
    MC_GL_EVENT_TAKE
};
