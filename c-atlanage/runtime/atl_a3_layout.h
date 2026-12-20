#pragma once
#include <stdint.h>

// DLL 边界只传 UTF-8、定宽值和同步回调，COM 对象由后端管理。
typedef void (*A3MaskSink)(void*, const unsigned char*, int, int);
// 模式 5 的 context。每个可见片段回调一次，坐标相对于排版框左上角。
typedef struct {
    void (*rect)(void*, int x, int y, int w, int h);
    void* user;
} A3RangeTarget;
typedef struct {
    const char *text, *family;
    int size, weight, width, height, flags;
    int mode, u, v;  // 0 探测，1 度量，2 绘制，3 点→码点，4 码点→点，5 码点区间 [u,v)
    A3MaskSink sink;
    void* context;
} A3LayoutQuery;
typedef int64_t (*A3LayoutProc)(const A3LayoutQuery*);
