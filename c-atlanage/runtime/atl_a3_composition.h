#pragma once
#include <stdint.h>

// 源画布是 top-down、直通道 ARGB；目标区域偏移以 AUI 左下角为原点。
typedef struct {
    int32_t cw, ch, pw, ph;
    int32_t dx, dy, dw, dh;
    int32_t alpha, reserved[3];
} A3CanvasView;
typedef int (*A3CanvasPresent)(void**, void*, const A3CanvasView*, const uint32_t*, uint32_t*);
typedef int64_t (*A3CanvasPixel)(void*, int, int);
