#include <stddef.h>
#include <windows.h>
#include "runtime.h"

int    g_argc = 0;
char** g_argv = NULL;
DWORD  g_main_tid = 0;

long long s_stat_pool_overflow = 0;
long long s_stat_str_bytes = 0;
long long s_stat_list_count = 0;
long long s_stat_inst_count = 0;

ExcFrame* atl_exc_top = NULL;
AtlObj*   atl_exc_value_obj = NULL;
