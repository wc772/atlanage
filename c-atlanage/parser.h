// Atlanage 递归下降语法分析器
#pragma once
#include "common.h"
#include "lexer.h"
#include "ast.h"

typedef struct {
    Lexer  lex;
    Vec    tokens;     // 全部token（可选，递归下降可直接用lex）
    int    had_error;
} Parser;

// 解析整个源文件，返回顶层声明列表（AstNode* in Vec）
// 调用者用 vec_init 后传入 out_decls
void parse_program(Parser* P, const char* src, size_t len, Vec* out_decls);

// 便捷：解析并返回顶层节点数组
AstNode* parse_file(const char* src, size_t len, Vec* out_decls);
