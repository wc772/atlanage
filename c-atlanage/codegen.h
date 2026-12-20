// Atlanage x86-64 代码生成（v0.1，NASM win64）
#pragma once
#include "common.h"
#include "ast.h"
#include "semantic.h"

// 生成完整汇编到 out，基于已分析的 decls 和 g_sem_* 表
void codegen_emit(FILE* out, Vec* decls);
