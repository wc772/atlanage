// 基础函数实现
#include "common.h"
#include "lexer.h"
#include "atl_lib.h"

CompileCtx g_ctx = {0};

// 内存
// atl_alloc 是编译器使用的分配器（带错误检查）
void* atl_alloc(size_t n) {
    void* p = atl_malloc(n);
    if (!p) fatal("out of memory (%zu bytes)", n);
    return p;
}
// atl_realloc/atl_strdup/atl_strndup 由 atl_lib.c 提供，不在此重复定义

// 动态字符串 SBuf
static void sbuf_reserve(SBuf* s, size_t extra) {
    if (s->len + extra + 1 <= s->cap) return;
    size_t ncap = s->cap ? s->cap * 2 : 64;
    while (ncap < s->len + extra + 1) ncap *= 2;
    s->data = atl_realloc(s->data, ncap);
    s->cap = ncap;
}
void sbuf_putc(SBuf* s, char c) {
    sbuf_reserve(s, 1);
    s->data[s->len++] = c;
    s->data[s->len] = 0;
}
void sbuf_putn(SBuf* s, const char* str, size_t n) {
    sbuf_reserve(s, n);
    atl_memcpy(s->data + s->len, str, n);
    s->len += n;
    s->data[s->len] = 0;
}
void sbuf_puts(SBuf* s, const char* str) {
    size_t n = atl_strlen(str);
    sbuf_reserve(s, n);
    atl_memcpy(s->data + s->len, str, n);
    s->len += n;
    s->data[s->len] = 0;
}
void sbuf_printf(SBuf* s, const char* fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = atl_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) {
        sbuf_putn(s, buf, (size_t)n);
    }
}
char* sbuf_done(SBuf* s) {
    char* d = s->data ? s->data : atl_strdup("");
    s->data = NULL; s->len = s->cap = 0;
    return d;
}
void sbuf_free(SBuf* s) {
    atl_free(s->data);
    s->data = NULL; s->len = s->cap = 0;
}

// 动态数组 Vec
void vec_push(Vec* v, void* p) {
    if (v->len + 1 > v->cap) {
        v->cap = v->cap ? v->cap * 2 : 8;
        v->data = atl_realloc(v->data, v->cap * sizeof(void*));
    }
    v->data[v->len++] = p;
}
void* vec_pop(Vec* v) {
    if (v->len == 0) return NULL;
    return v->data[--v->len];
}
void vec_free(Vec* v) {
    atl_free(v->data);
    v->data = NULL; v->len = v->cap = 0;
}

// UTF-8
// 解码首字节。s 必须指向 NUL 终止缓冲内的字符。
uint32_t utf8_decode(const char* s, int* bytes) {
    unsigned char c = (unsigned char)s[0];
    if (c < 0x80) { *bytes = 1; return c; }
    if ((c & 0xE0) == 0xC0) {
        if (!s[1]) { *bytes = 1; return c; }  // 截断的 2 字节序列：按 1 字节处理
        *bytes = 2;
        return ((c & 0x1F) << 6) | ((unsigned char)s[1] & 0x3F);
    }
    if ((c & 0xF0) == 0xE0) {
        if (!s[1]) { *bytes = 1; return c; }
        if (!s[2]) { *bytes = 2; return ((c & 0x1F) << 6) | ((unsigned char)s[1] & 0x3F); }
        *bytes = 3;
        return ((c & 0x0F) << 12) | (((unsigned char)s[1] & 0x3F) << 6)
              | ((unsigned char)s[2] & 0x3F);
    }
    if ((c & 0xF8) == 0xF0) {
        if (!s[1]) { *bytes = 1; return c; }
        if (!s[2]) { *bytes = 2; return ((c & 0x1F) << 6) | ((unsigned char)s[1] & 0x3F); }
        if (!s[3]) { *bytes = 3; return ((c & 0x0F) << 12) | (((unsigned char)s[1] & 0x3F) << 6)
                      | ((unsigned char)s[2] & 0x3F); }
        *bytes = 4;
        return ((c & 0x07) << 18) | (((unsigned char)s[1] & 0x3F) << 12)
              | (((unsigned char)s[2] & 0x3F) << 6) | ((unsigned char)s[3] & 0x3F);
    }
    *bytes = 1;
    return c;
}

// 判断UTF-8字符是否"标识符字符"
static int is_ident_char_code(uint32_t cp) {
    if (cp == '_') return 1;
    if (cp >= 'a' && cp <= 'z') return 1;
    if (cp >= 'A' && cp <= 'Z') return 1;
    if (cp >= '0' && cp <= '9') return 1;
    if (cp >= 0x4E00 && cp <= 0x9FFF) return 1;  // CJK统一汉字
    if (cp >= 0x3400 && cp <= 0x4DBF) return 1;  // CJK扩展A
    if (cp >= 0xF900 && cp <= 0xFAFF) return 1;  // CJK兼容
    if (cp >= 0xFF00 && cp <= 0xFFEF) return 1;  // 全角
    if (cp >= 0x20000 && cp <= 0x2FA1F) return 1; // CJK扩展B-F
    return 0;
}

static int is_ident_start_code(uint32_t cp) {
    if (cp == '_') return 1;
    if (cp >= 'a' && cp <= 'z') return 1;
    if (cp >= 'A' && cp <= 'Z') return 1;
    if (cp >= 0x4E00 && cp <= 0x9FFF) return 1;
    if (cp >= 0x3400 && cp <= 0x4DBF) return 1;
    if (cp >= 0xF900 && cp <= 0xFAFF) return 1;
    if (cp >= 0xFF00 && cp <= 0xFFEF) return 1;
    if (cp >= 0x20000 && cp <= 0x2FA1F) return 1;
    return 0;
}

size_t utf8_ident_len(const char* p) {
    size_t total = 0;
    while (p[total]) {
        int b;
        uint32_t cp = utf8_decode(p + total, &b);
        if (!is_ident_char_code(cp)) break;
        total += b;
    }
    return total;
}

int utf8_is_ident_start(uint32_t cp) { return is_ident_start_code(cp); }
int utf8_is_ident_char(uint32_t cp) { return is_ident_char_code(cp); }

// 错误报告
void src_offset_to_linecol(size_t offset, int* line, int* col) {
    *line = 1; *col = 1;
    for (size_t i = 0; i < offset && i < g_ctx.srclen; i++) {
        if (g_ctx.src[i] == '\n') { (*line)++; *col = 1; }
        else (*col)++;
    }
}

void fatal(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    atl_fprintf_stderr("atlanage: 致命错误: ");
    atl_vfprintf_stderr(fmt, ap);
    atl_fprintf_stderr("\n");
    va_end(ap);
    atl_sys_exit(1);
}

void error_at(int line, int col, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    atl_fprintf_stderr("%s:%d:%d: 杂鱼~ ", g_ctx.filename, line, col);
    atl_vfprintf_stderr(fmt, ap);
    atl_fprintf_stderr(" 哦~\n");
    va_end(ap);
    g_ctx.error_count++;
}

void error_tok(struct Token* tok, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    atl_fprintf_stderr("%s:%d:%d: 杂鱼~ ", g_ctx.filename, tok ? tok->line : 0, tok ? tok->col : 0);
    atl_vfprintf_stderr(fmt, ap);
    atl_fprintf_stderr(" 哦~\n");
    va_end(ap);
    g_ctx.error_count++;
}

// 与 error_at 同格式，但不计入 error_count（不阻断编译）
void warn_at(int line, int col, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    atl_fprintf_stderr("%s:%d:%d: 警告~ ", g_ctx.filename, line, col);
    atl_vfprintf_stderr(fmt, ap);
    atl_fprintf_stderr(" 哦~\n");
    va_end(ap);
}
