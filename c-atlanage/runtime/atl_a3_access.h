#pragma once
#include <stdint.h>

// 进程内传输的快照。仅 UI 线程发布，COM 客户端不直接进入 AT 执行栈。
typedef struct {
    int32_t depth, type, enabled, x, y, w, h;
    char name[128], help[64], aid[32];
    int32_t id, flags, value, min, max, step;
    char text[1024];
} A3UiaElem;
typedef struct {
    int32_t id, kind, value;
    char text[1024];
} A3UiaAction;
typedef intptr_t (*A3Access)(void*, int, intptr_t, intptr_t, void*);
