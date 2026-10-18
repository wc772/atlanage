#pragma once
#include "common.h"
#include "lexer.h"
#include "ast.h"

typedef struct {
    Lexer  lex;
    Vec    tokens;
    int    had_error;
} Parser;

void parse_program(Parser* P, const char* src, size_t len, Vec* out_decls);

AstNode* parse_file(const char* src, size_t len, Vec* out_decls);
