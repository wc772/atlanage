#pragma once
#include <stdint.h>

// 采样区按左下到右上的顺序存储。origin 和 hot 相对采样区，允许玻璃部分超出画布。
typedef struct {
    int32_t sw, sh, x, y;
    int32_t w, h, corner, bend;
    int32_t tint, density, light, blur;
    int32_t hot_x, hot_y, radius, axis;
} A3Glass;
// 输入预乘 ARGB，输出直通道 ARGB（含圆角覆盖率）；失败不改输入。
typedef int (*A3GlassProc)(int mode, const A3Glass* params, uint32_t* pixels);
