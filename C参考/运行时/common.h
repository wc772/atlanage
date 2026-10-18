#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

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
char* sbuf_done(SBuf* s);
void sbuf_free(SBuf* s);

typedef struct {
    void** data;
    size_t len;
    size_t cap;
} Vec;

static inline void vec_init(Vec* v) { v->data = NULL; v->len = v->cap = 0; }
void vec_push(Vec* v, void* p);
void* vec_pop(Vec* v);
void vec_free(Vec* v);

void* atl_alloc(size_t n);
void* atl_realloc(void* p, size_t n);
char* atl_strdup(const char* s);
char* atl_strndup(const char* s, size_t n);

uint32_t utf8_decode(const char* s, int* bytes);

static inline int utf8_islead(unsigned char c) {
    return (c & 0xC0) != 0x80;
}

size_t utf8_ident_len(const char* p);

int utf8_is_ident_start(uint32_t cp);
int utf8_is_ident_char(uint32_t cp);

typedef struct {
    const char* filename;
    const char* src;
    size_t      srclen;
    int         error_count;
} CompileCtx;

extern CompileCtx g_ctx;

struct Token;

void fatal(const char* fmt, ...);
void error_at(int line, int col, const char* fmt, ...);
void error_tok(struct Token* tok, const char* fmt, ...);
void warn_at(int line, int col, const char* fmt, ...);

void src_offset_to_linecol(size_t offset, int* line, int* col);
