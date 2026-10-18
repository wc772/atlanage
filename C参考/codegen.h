#pragma once
#include "common.h"
#include "ast.h"
#include "semantic.h"

void codegen_emit(FILE* out, Vec* decls);
