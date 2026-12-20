// 字体加载、字形度量和位图光栅化接口。
#ifndef ATL_A3_FONT_H
#define ATL_A3_FONT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct A3FONT A3FONT;

typedef struct A3GLYPH {
    unsigned       cp;        // 码位
    int            w, h;      // 位图尺寸
    int            bx, by;    // 相对笔位置：bx = 左边界偏移；by = 基线到顶部的偏移（Y 向上）
    int            advance;   // 横向推进（像素）
    unsigned char* alpha;     // w*h 覆盖率，行优先，row 0 在最上面
} A3GLYPH;

// 生命周期
// data 不被复制，调用方应保证它在 a3f_close 之前一直有效（字体文件通常常驻）。
A3FONT*     a3f_open(const void* data, size_t len);
void        a3f_close(A3FONT* f);

// 查询
int         a3f_has_cp(A3FONT* f, unsigned cp);
int         a3f_advance(A3FONT* f, unsigned cp, int px);   // 只量宽，不建位图
A3GLYPH*    a3f_glyph(A3FONT* f, unsigned cp, int px);     // 建位图（带缓存）
int         a3f_ascent(A3FONT* f, int px);                 // 基线以上高度（像素）
int         a3f_descent(A3FONT* f, int px);                // 基线以下高度（像素，正数）
int         a3f_line_height(A3FONT* f, int px);            // 行高
int         a3f_units_per_em(A3FONT* f);

// 缓存
void        a3f_cache_flush(A3FONT* f);
int         a3f_cache_bytes(A3FONT* f);
int         a3f_cache_count(A3FONT* f);

// 诊断
const char* a3f_last_error(void);
const char* a3f_face_info(A3FONT* f);   // "sfnt/glyf/upem=..." 便于自测断言

// 内存挂钩（产品里替换成 A3 堆）
void        a3f_set_alloc(void* (*malloc_fn)(size_t), void (*free_fn)(void*));

#ifdef __cplusplus
}
#endif

#endif // ATL_A3_FONT_H
