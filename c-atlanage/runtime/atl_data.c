// 独立定义运行时共享数据，供多个目标文件引用。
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

ExcFrame* atl_exc_top = NULL;      // 异常帧链顶 (codegen try 内联 push)
AtlObj*   atl_exc_value_obj = NULL; // 当前异常对象（ATL_ERROR）
