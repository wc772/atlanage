#pragma once
#include <stdint.h>

// 节点 0 是画布快照，后续节点只可引用排在它前面的节点。
enum { A3_FX_MAX = 32 };
typedef struct { int32_t op, src, aux, p, q, r, s; } A3FxNode;
// mode: 0 自动，1 仅硬件，2 仅 WARP，-1 释放设备。
typedef int (*A3FxProc)(int mode, int w, int h, uint32_t* data, const A3FxNode* graph, int count);
