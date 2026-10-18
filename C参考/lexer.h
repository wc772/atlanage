#pragma once
#include "common.h"

typedef enum {
    TOK_EOF = 0,

    TOK_INT,
    TOK_FLOAT,
    TOK_STRING,
    TOK_TRUE,
    TOK_FALSE,
    TOK_NULL,

    TOK_IDENT,

    TOK_SET,
    TOK_EXIST,
    TOK_IF,
    TOK_ELIF,
    TOK_ELSE,
    TOK_SELECT,
    TOK_CASE,
    TOK_DEFAULT,
    TOK_BREAK,
    TOK_CONTINUE,
    TOK_LOOP,
    TOK_RETURN,
    TOK_DECLARE,
    TOK_CTOR,
    TOK_FUNC,
    TOK_CLASS,
    TOK_EXTENDS,
    TOK_CREATE,
    TOK_PUBLIC,
    TOK_PRIVATE,
    TOK_PROTECTED,
    TOK_LIST,
    TOK_ARRAY,
    TOK_GROUP,
    TOK_PACKAGE,
    TOK_ENUM_KW,
    TOK_STRUCT_KW,
    TOK_LISTEN,
    TOK_GAMES,
    TOK_WHEN,
    TOK_SHOW,
    TOK_REF,
    TOK_ASM,
    TOK_HOOK,
    TOK_READFILE,
    TOK_TIME_KW,
    TOK_WAIT,
    TOK_SEC,
    TOK_MIN,
    TOK_HOUR,
    TOK_END,
    TOK_DESTROY,
    TOK_THROW,
    TOK_TRY,
    TOK_CATCH,
    TOK_FINALLY,
    TOK_CONST,
    TOK_INTERFACE,
    TOK_IMPLEMENTS,
    TOK_STATIC,
    TOK_UNTIL,

    TOK_PLUS,
    TOK_MINUS,
    TOK_STAR,
    TOK_SLASH,
    TOK_PERCENT,
    TOK_EQ,
    TOK_NE,
    TOK_GT,
    TOK_LT,
    TOK_GE,
    TOK_LE,
    TOK_AND,
    TOK_OR,
    TOK_NOT,
    TOK_ASSIGN,
    TOK_PLUSEQ,
    TOK_MINUSEQ,
    TOK_INC,
    TOK_DEC,
    TOK_AMP,
    TOK_DOT,
    TOK_OPT_ACCESS,
    TOK_COMMA,
    TOK_SEMI,
    TOK_COLON,
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_LBRACE,
    TOK_RBRACE,
    TOK_LBRACKET,
    TOK_RBRACKET,
    TOK_SHL,
    TOK_TILDE,
    TOK_BAND,
    TOK_BOR,
    TOK_BXOR,
    TOK_SHR,
    TOK_BACKSLASH,
} TokenType;

typedef struct Token {
    TokenType   type;
    const char* start;
    int         length;
    int         line;
    int         col;

    long long   ival;
    double      fval;
    char*       sval;
} Token;

typedef struct {
    const char* src;
    size_t      pos;
    size_t      end;
    int         line;
    int         col;
    Token       cur;
    Token       peek;
    int         has_peek;
    int         bad_char;
} Lexer;

void lexer_init(Lexer* L, const char* src, size_t len);
void lexer_next(Lexer* L);
Token lexer_peek(Lexer* L);
const char* tok_type_name(TokenType t);
const char* tok_text(Token* t);

TokenType keyword_lookup(const char* s, int len);
