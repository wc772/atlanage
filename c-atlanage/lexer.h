// Atlanage词法分析器
#pragma once
#include "common.h"

// Token类型
typedef enum {
    TOK_EOF = 0,

    // 字面量
    TOK_INT,        // 123
    TOK_FLOAT,      // 3.14
    TOK_STRING,     // "..."
    TOK_TRUE,       // 真 / True
    TOK_FALSE,      // 假 / False
    TOK_NULL,       // 空

    // 标识符
    TOK_IDENT,      // 变量名/函数名（中文或英文）

    // 语法关键字
    TOK_SET,        // 设
    TOK_EXIST,      // 存在
    TOK_IF,
    TOK_ELIF,       // 又如果
    TOK_ELSE,
    TOK_SELECT,     // 选择
    TOK_CASE,       // 情况
    TOK_DEFAULT,    // 默认
    TOK_BREAK,      // 跳出
    TOK_CONTINUE,   // 继续
    TOK_LOOP,       // 循环
    TOK_RETURN,     // 返回值
    TOK_DECLARE,    // 声明
    TOK_CTOR,       // 构造（构造函数关键字）
    TOK_FUNC,       // 函数
    TOK_CLASS,      // 类
    TOK_EXTENDS,    // 继承
    TOK_CREATE,     // 创建
    TOK_PUBLIC,     // 公开
    TOK_PRIVATE,    // 私有 / 私有的
    TOK_PROTECTED,  // 受保护的
    TOK_LIST,       // 列表
    TOK_ARRAY,      // 数组
    TOK_GROUP,      // 组集
    TOK_PACKAGE,    // 包
    TOK_ENUM_KW,    // Token类型
    TOK_STRUCT_KW,  // Token结构
    TOK_LISTEN,     // 监听
    TOK_GAMES,      // games / 每帧
    TOK_WHEN,       // 当
    TOK_SHOW,       // 显示
    TOK_REF,        // 引用
    TOK_ASM,        // 汇编
    TOK_HOOK,       // 创建引子
    TOK_READFILE,   // 读取文件
    TOK_TIME_KW,    // 时间
    TOK_WAIT,       // 等待
    TOK_SEC,        // 秒
    TOK_MIN,        // 分
    TOK_HOUR,       // 时
    TOK_END,        // end
    TOK_DESTROY,    // 销毁
    TOK_THROW,      // 抛出
    TOK_TRY,        // 尝试
    TOK_CATCH,      // 捕获
    TOK_FINALLY,    // 最终
    TOK_CONST,      // 固定
    TOK_INTERFACE,  // 接口
    TOK_IMPLEMENTS, // 实现
    TOK_STATIC,     // 静态
    TOK_UNTIL,      // 直到

    // 运算符
    TOK_PLUS,
    TOK_MINUS,      // -
    TOK_STAR,       // * (乘号或解引用，parser区分)
    TOK_SLASH,      // /
    TOK_PERCENT,    // %
    TOK_EQ,
    TOK_NE,         // !=
    TOK_GT,
    TOK_LT,         // <
    TOK_GE,
    TOK_LE,         // <=
    TOK_AND,        // && (且)
    TOK_OR,         // || (或)
    TOK_NOT,        // ! (非)
    TOK_ASSIGN,     // =
    TOK_PLUSEQ,
    TOK_MINUSEQ,    // -=
    TOK_INC,
    TOK_DEC,
    TOK_AMP,        // & (取引用)
    TOK_DOT,
    TOK_OPT_ACCESS, // ?. (空安全访问)
    TOK_COMMA,
    TOK_SEMI,       // ;
    TOK_COLON,
    TOK_LPAREN,     // (
    TOK_RPAREN,     // )
    TOK_LBRACE,     // {
    TOK_RBRACE,     // }
    TOK_LBRACKET,   // [
    TOK_RBRACKET,   // ]
    TOK_SHL,        // << (显示<<，也用于位移左移)
    TOK_TILDE,      // ~ (用于0~200行范围，也作为一元按位取反)
    TOK_BAND,       // & (按位与，二元；TOK_AMP保留为取引用一元)
    TOK_BOR,        // | (按位或)
    TOK_BXOR,       // ^ (按位异或)
    TOK_SHR,
    TOK_BACKSLASH,
} TokenType;

// Token结构
typedef struct Token {
    TokenType   type;
    const char* start;   // 指向源码的指针
    int         length;  // lexeme长度（字节）
    int         line;
    int         col;
    // 字面量值（按类型）
    long long   ival;    // TOK_INT
    double      fval;    // TOK_FLOAT
    char*       sval;    // TOK_STRING（已解码转义）
} Token;

// 词法分析器
typedef struct {
    const char* src;
    size_t      pos;
    size_t      end;
    int         line;
    int         col;
    Token       cur;     // 当前token
    Token       peek;    // 预读token（用于两字符运算符）
    int         has_peek;
    int         bad_char; // 本字符非法（已报错并跳过），lexer_next 需继续扫描
} Lexer;

void lexer_init(Lexer* L, const char* src, size_t len);
void lexer_next(Lexer* L);              // 前进到下一个token，结果在L->cur
Token lexer_peek(Lexer* L);             // 预读，不前进
const char* tok_type_name(TokenType t); // 调试用
const char* tok_text(Token* t);         // 返回lexeme文本（不归 caller 所有）

// 关键字表查找（中文/英文lexeme → TokenType）
TokenType keyword_lookup(const char* s, int len);
