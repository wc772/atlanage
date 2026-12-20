// Atlanage编译器v0.1 公共基础定义
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

// 动态字符串
typedef struct {
    char*  data;
    size_t len;
    size_t cap;
} SBuf;

static inline void sbuf_init(SBuf* s) { s->data = NULL; s->len = s->cap = 0; }
void sbuf_putc(SBuf* s, char c);
void sbuf_putn(SBuf* s, const char* str, size_t n);
void sbuf_puts(SBuf* s, const char* str);
void sbuf_printf(SBuf* s, const char* fmt, ...);
char* sbuf_done(SBuf* s);   // 释放所有权，返回data
void sbuf_free(SBuf* s);

// 动态指针数组
typedef struct {
    void** data;
    size_t len;
    size_t cap;
} Vec;

static inline void vec_init(Vec* v) { v->data = NULL; v->len = v->cap = 0; }
void vec_push(Vec* v, void* p);
void* vec_pop(Vec* v);
void vec_free(Vec* v);

// 内存
void* atl_alloc(size_t n);
void* atl_realloc(void* p, size_t n);
char* atl_strdup(const char* s);
char* atl_strndup(const char* s, size_t n);

// UTF-8辅助
// 读取一个UTF-8字符，返回码点，*bytes消费的字节数
uint32_t utf8_decode(const char* s, int* bytes);
// 判断字节是否UTF-8多字节序列首字节
static inline int utf8_islead(unsigned char c) {
    return (c & 0xC0) != 0x80;
}
// 返回一个UTF-8 lexeme的字节数（从p开始，到非标识符字符止）
size_t utf8_ident_len(const char* p);
// 判断码点是否标识符起始/标识符字符（供lexer使用）
int utf8_is_ident_start(uint32_t cp);
int utf8_is_ident_char(uint32_t cp);

// 错误报告
typedef struct {
    const char* filename;
    const char* src;
    size_t      srclen;
    int         error_count;
} CompileCtx;

extern CompileCtx g_ctx;

// 前向声明Token（定义在lexer.h）
struct Token;

void fatal(const char* fmt, ...);
void error_at(int line, int col, const char* fmt, ...);
void error_tok(struct Token* tok, const char* fmt, ...);
void warn_at(int line, int col, const char* fmt, ...);  // 警告，不计入错误数

// 计算 line/col（基于src中的偏移offset）
void src_offset_to_linecol(size_t offset, int* line, int* col);
