// Windows x64 运行时。系统服务通过 Win32 API 调用。
#include "atl_lib.h"
#include "runtime.h"
#include "common.h"
#include "gc.h"

// kernel32 API 直接声明（不依赖 windows.h）
#define WINAPI __stdcall
typedef void*    HANDLE;
typedef void*    HMODULE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef int32_t  LONG;
typedef int64_t  LONG64;
typedef uint16_t WORD;
typedef void*    LPVOID;
typedef size_t   SIZE_T;
typedef uint64_t ULONG_PTR;   // GetCurrentThreadStackLimits 签名需要(x64 = unsigned long long)
typedef DWORD*   LPDWORD;
typedef LONG*    PLONG;

// 前向声明
static long long to_int(AtlObj* v);
static void* atl_find_method(const char* cls, const char* name);
// 异常链全局仅用于主线程，任务和独立线程各自持有异常上下文。
extern ExcFrame* atl_exc_top;
extern AtlObj*   atl_exc_value_obj;

typedef struct {
    WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME;

#ifndef MEM_COMMIT
#define MEM_COMMIT  0x1000
#endif
#ifndef MEM_RESERVE
#define MEM_RESERVE 0x2000
#endif
#ifndef MEM_RELEASE
#define MEM_RELEASE 0x8000
#endif
#ifndef PAGE_READWRITE
#define PAGE_READWRITE 0x04
#endif
#ifndef PAGE_EXECUTE_READWRITE
#define PAGE_EXECUTE_READWRITE 0x40
#endif

__declspec(dllimport) void    WINAPI GetLocalTime(SYSTEMTIME* lpSystemTime);
__declspec(dllimport) LPVOID  WINAPI VirtualAlloc(LPVOID lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect);
__declspec(dllimport) BOOL    WINAPI VirtualProtect(LPVOID lpAddress, SIZE_T dwSize, DWORD flNewProtect, LPDWORD lpflOldProtect);
__declspec(dllimport) HMODULE WINAPI LoadLibraryA(const char* lpLibFileName);
__declspec(dllimport) LPVOID  WINAPI GetProcAddress(HMODULE hModule, const char* lpProcName);
__declspec(dllimport) DWORD   WINAPI GetCurrentThreadId(void);
__declspec(dllimport) void    WINAPI Sleep(DWORD ms);
__declspec(dllimport) DWORD   WINAPI GetEnvironmentVariableA(const char* name, char* buf, DWORD size);

// 线程/同步/进程/命令行（kernel32 + shell32）
__declspec(dllimport) void* WINAPI CreateThread(void* lpAttr, SIZE_T stackSize, void* lpStart, void* lpParam, DWORD dwFlags, DWORD* lpThreadId);
__declspec(dllimport) void  WINAPI ExitProcess(DWORD uExitCode);
__declspec(dllimport) DWORD  WINAPI WaitForSingleObject(HANDLE h, DWORD ms);
__declspec(dllimport) BOOL   WINAPI CloseHandle(HANDLE hObject);
__declspec(dllimport) DWORD  WINAPI TlsAlloc(void);
__declspec(dllimport) BOOL   WINAPI TlsFree(DWORD dwTlsIndex);
__declspec(dllimport) LPVOID WINAPI TlsGetValue(DWORD dwTlsIndex);
__declspec(dllimport) BOOL   WINAPI TlsSetValue(DWORD dwTlsIndex, LPVOID lpTlsValue);
#define TLS_OUT_OF_INDEXES 0xFFFFFFFFUL
__declspec(dllimport) BOOL   WINAPI ReadFile(HANDLE hFile, void* lpBuffer, DWORD n, DWORD* lpRead, void* lpOverlapped);
__declspec(dllimport) void   WINAPI InitializeCriticalSection(void* lpCS);
__declspec(dllimport) void   WINAPI EnterCriticalSection(void* lpCS);
__declspec(dllimport) BOOL   WINAPI TryEnterCriticalSection(void* lpCS);
__declspec(dllimport) void   WINAPI WakeAllConditionVariable(void* cv);
__declspec(dllimport) void   WINAPI LeaveCriticalSection(void* lpCS);
__declspec(dllimport) void   WINAPI InitializeConditionVariable(void* cv);
__declspec(dllimport) BOOL   WINAPI SleepConditionVariableCS(void* cv, void* cs, DWORD ms);
__declspec(dllimport) void   WINAPI WakeConditionVariable(void* cv);
__declspec(dllimport) void   WINAPI DeleteCriticalSection(void* lpCS);
__declspec(dllimport) void   WINAPI timeBeginPeriod(unsigned int ms);   // winmm.dll: 定时器分辨率 1ms
__declspec(dllimport) void   WINAPI timeEndPeriod(unsigned int ms);     // winmm.dll
// M:N 调度器: 临界区/条件变量类型（仅作大小占位, 不访问字段——x64 CS=40B CV=8B）
typedef struct { void* p[5]; } CRITICAL_SECTION;
typedef struct { void* p[1]; } CONDITION_VARIABLE;
// M:N 调度器: 系统信息/定时器/内存释放
typedef struct {
    unsigned short wProcessorArchitecture, wReserved;
    uint32_t dwPageSize;
    void* lpMinimumApplicationAddress;
    void* lpMaximumApplicationAddress;
    unsigned long long dwActiveProcessorMask;
    uint32_t dwNumberOfProcessors, dwProcessorType, dwAllocationGranularity;
    unsigned short wProcessorLevel, wProcessorRevision;
} SYSTEM_INFO;
__declspec(dllimport) void WINAPI GetSystemInfo(SYSTEM_INFO* lpSI);
__declspec(dllimport) unsigned long long WINAPI GetTickCount64(void);
__declspec(dllimport) BOOL WINAPI VirtualFree(void* lpAddress, SIZE_T dwSize, DWORD dwFreeType);
__declspec(dllimport) LONG   WINAPI InterlockedIncrement(LONG volatile* lpAddend);
__declspec(dllimport) LONG   WINAPI InterlockedDecrement(LONG volatile* lpAddend);
__declspec(dllimport) LONG64 WINAPI InterlockedIncrement64(LONG64 volatile* lpAddend);
__declspec(dllimport) LONG64 WINAPI InterlockedDecrement64(LONG64 volatile* lpAddend);
__declspec(dllimport) BOOL   WINAPI CreatePipe(HANDLE* hRead, HANDLE* hWrite, void* lpSA, DWORD nSize);
__declspec(dllimport) BOOL   WINAPI CreateProcessA(const char* lpAppName, char* lpCmdLine, void* lpPA, void* lpTA, BOOL bInheritHandles, DWORD dwFlags, void* lpEnv, const char* lpCurDir, void* lpSI, void* lpPI);
__declspec(dllimport) BOOL   WINAPI CreateProcessW(const char* lpAppName, unsigned short* lpCmdLine, void* lpPA, void* lpTA, BOOL bInheritHandles, DWORD dwFlags, void* lpEnv, const char* lpCurDir, void* lpSI, void* lpPI);
__declspec(dllimport) DWORD  WINAPI GetLastError(void);
__declspec(dllimport) BOOL   WINAPI SetCurrentDirectoryW(const unsigned short*);
__declspec(dllimport) DWORD  WINAPI GetCurrentDirectoryW(DWORD, unsigned short*);
__declspec(dllimport) BOOL   WINAPI CreateDirectoryW(const unsigned short*, void* lpSecurityAttributes);
__declspec(dllimport) BOOL   WINAPI SetHandleInformation(HANDLE h, DWORD mask, DWORD flags);
#define HANDLE_FLAG_INHERIT 0x1
#define STARTF_USESTDHANDLES 0x100
#define INFINITE 0xFFFFFFFFu

// 目录枚举/删除
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x10
typedef struct {
    DWORD dwFileAttributes;
    DWORD ftCreationTimeLo, ftCreationTimeHi;
    DWORD ftLastAccessTimeLo, ftLastAccessTimeHi;
    DWORD ftLastWriteTimeLo, ftLastWriteTimeHi;
    DWORD nFileSizeHigh, nFileSizeLow;
    DWORD dwReserved0, dwReserved1;
    unsigned short cFileName[260];
    unsigned short cAlternateFileName[14];
} WIN32_FIND_DATAW;
__declspec(dllimport) HANDLE WINAPI FindFirstFileW(const unsigned short* lpFileName, WIN32_FIND_DATAW* lpFindFileData);
__declspec(dllimport) BOOL   WINAPI FindNextFileW(HANDLE hFindFile, WIN32_FIND_DATAW* lpFindFileData);
__declspec(dllimport) BOOL   WINAPI FindClose(HANDLE hFindFile);
__declspec(dllimport) BOOL   WINAPI DeleteFileW(const unsigned short* lpFileName);
__declspec(dllimport) BOOL   WINAPI RemoveDirectoryW(const unsigned short* lpPathName);

// WinINet：HTTP 网络
__declspec(dllimport) void* WINAPI InternetOpenA(const char* lpszAgent, DWORD dwAccessType, const char* lpszProxy, const char* lpszProxyBypass, DWORD dwFlags);
__declspec(dllimport) void* WINAPI InternetOpenUrlA(void* hInternet, const char* lpszUrl, const char* lpszHeaders, DWORD dwHeadersLength, DWORD dwFlags, void* dwContext);
__declspec(dllimport) void* WINAPI InternetConnectA(void* hInternet, const char* lpszServerName, uint16_t nServerPort, const char* lpszUserName, const char* lpszPassword, DWORD dwService, DWORD dwFlags, void* dwContext);
__declspec(dllimport) void* WINAPI HttpOpenRequestA(void* hConnect, const char* lpszVerb, const char* lpszObjectName, const char* lpszVersion, const char* lpszReferer, const char** lplpszAcceptTypes, DWORD dwFlags, void* dwContext);
__declspec(dllimport) BOOL  WINAPI HttpSendRequestA(void* hRequest, const char* lpszHeaders, DWORD dwHeadersLength, void* lpOptional, DWORD dwOptionalLength);
__declspec(dllimport) BOOL  WINAPI InternetReadFile(void* hFile, void* lpBuffer, DWORD dwNumberOfBytesToRead, DWORD* lpdwNumberOfBytesRead);
__declspec(dllimport) BOOL  WINAPI InternetCloseHandle(void* hInternet);
__declspec(dllimport) BOOL  WINAPI InternetCheckConnectionA(const char* lpszUrl, DWORD dwFlags, DWORD dwReserved);
#define INTERNET_SERVICE_HTTP 3
#define INTERNET_OPEN_TYPE_PRECONFIG 0
#define INTERNET_FLAG_RELOAD 0x80000000
#define INTERNET_FLAG_FAST_CHECK 0x40000000
#define INTERNET_DEFAULT_HTTP_PORT 80

// winsock2：DNS/套接字
typedef struct { char* h_name; char** h_aliases; short h_addrtype; short h_length; char** h_addr_list; } HOSTENT;
typedef long long SOCKET;
#define INVALID_SOCKET ((SOCKET)(~0))
typedef struct { unsigned short sa_family; char sa_data[14]; } SOCKADDR;
typedef struct { unsigned short sin_family; unsigned short sin_port; uint32_t sin_addr; char sin_zero[8]; } SOCKADDR_IN;
#define AF_INET 2
#define SOCK_STREAM 1
#define SOCKET_ERROR (-1)
__declspec(dllimport) int   WINAPI WSAStartup(uint16_t wVersionRequested, void* lpWSAData);
__declspec(dllimport) int   WINAPI WSACleanup(void);
__declspec(dllimport) HOSTENT* WINAPI gethostbyname(const char* name);
__declspec(dllimport) SOCKET WINAPI socket(int af, int type, int protocol);
__declspec(dllimport) int   WINAPI connect(SOCKET s, const SOCKADDR* name, int namelen);
__declspec(dllimport) int   WINAPI closesocket(SOCKET s);
__declspec(dllimport) unsigned short WINAPI htons(unsigned short hostshort);
__declspec(dllimport) char* WINAPI inet_ntoa(uint32_t in);
// select 超时用的 fd_set/TIMEVAL（自实现，不依赖 winsock 头）
typedef struct { unsigned int fd_count; SOCKET fd_array[64]; } fd_set;
typedef struct { long tv_sec; long tv_usec; } TIMEVAL;
#define FIONBIO 0x8004667E
#define WSAEWOULDBLOCK 10035
#define WSAEINPROGRESS 10036
#define SOL_SOCKET 0xFFFF
#define SO_ERROR 0x1007
__declspec(dllimport) int WINAPI select(int nfds, fd_set* readfds, fd_set* writefds, fd_set* exceptfds, const TIMEVAL* timeout);
__declspec(dllimport) int WINAPI ioctlsocket(SOCKET s, long cmd, unsigned long* argp);
__declspec(dllimport) int WINAPI getsockopt(SOCKET s, int level, int optname, char* optval, int* optlen);
__declspec(dllimport) int WINAPI WSAGetLastError(void);

// 全局
// 定义移入 atl_data.c(独立编译单元): gcc 对同文件定义的全局变量生成
extern int    g_argc;
extern char** g_argv;
// 非 static: atl_rt.at 的 atl_pool_alloc 裸函数 extern 引用(主线程判断), gcc 链接需要跨模块解析
extern DWORD g_main_tid;

// atl_null 静态单例
static AtlObj s_null_obj = { ATL_NULL, 0, {0} };
AtlObj* atl_null(void) { return &s_null_obj; }

// 空值包括空指针和 ATL_NULL 单例。
int atl_is_null(AtlObj* v) { return !v || v->tag == ATL_NULL; }

// 对象分配（GC 盒竞技场，24B 槽）
// 原帧池只增不回卷；现由 gc_alloc_box 提供 bump 快路径 + GC 慢路径。
extern long long s_stat_pool_overflow;  // 保留导出；GC 后不再产生 overflow

// 分配盒（atl_pool_alloc 供 atl_rt 裸函数构造器与 C 构造器共用）
static AtlObj* pool_alloc(AtlTag tag, long long v) {
    return (AtlObj*)gc_alloc_box((u32)tag, (u64)v);
}

AtlObj* atl_pool_alloc(AtlTag tag, long long v) {
    return pool_alloc(tag, v);
}

// 对象分配统计（调试用，atl_mem_report 输出）
extern long long s_stat_pool_overflow;   // 定义在 atl_data.c
extern long long s_stat_str_count;       // 定义在 atl_lib.c（供 atlc.exe 与生成程序共用）
extern long long s_stat_str_bytes;       // 定义在 atl_data.c
extern long long s_stat_list_count;      // 定义在 atl_data.c
extern long long s_stat_inst_count;      // 定义在 atl_data.c

void atl_mem_report(AtlObj* tag) {
    const GcStats* g = gc_stats();
    atl_fprintf_stderr(
        "[mem:%s] gc=%llu(full=%llu,young=%llu) boxes=%llu big=%llu obj=%llu "
        "live=%lluMB heap=%lluMB mark=%llu reclaim=%llu last_us=%llu total_us=%llu overflow=%llu "
        "str=%lld(%lldB) list=%lld inst=%lld\n",
        tag && tag->tag == ATL_STRING ? tag->as.s : "?",
        (long long)g->gcs, (long long)g->full_gcs, (long long)g->young_gcs,
        (long long)g->boxes_alloc, (long long)g->big_alloc, (long long)g->obj_alloc,
        (long long)(g->live_bytes >> 20), (long long)(g->heap_bytes >> 20),
        (long long)g->mark_boxes, (long long)g->reclaimed_boxes,
        (long long)g->last_gc_us, (long long)g->total_gc_us, (long long)g->overflow_rescans,
        __atomic_load_n(&s_stat_str_count, __ATOMIC_RELAXED),
        __atomic_load_n(&s_stat_str_bytes, __ATOMIC_RELAXED),
        __atomic_load_n(&s_stat_list_count, __ATOMIC_RELAXED),
        __atomic_load_n(&s_stat_inst_count, __ATOMIC_RELAXED));
}

// 构造器（盒走 GC 盒竞技场；负载走 GC 大对象区）
// bool 单例（静态，不在 GC 堆内，永不回收）
static AtlObj s_bool_true  = { ATL_BOOL, 0, { .i = 1 } };
static AtlObj s_bool_false = { ATL_BOOL, 0, { .i = 0 } };
AtlObj* atl_bool(int b) {
    return b ? &s_bool_true : &s_bool_false;
}
AtlObj* atl_int(long long v) {
    return (AtlObj*)gc_alloc_box(ATL_INT, (u64)v);
}
AtlObj* atl_float(double v) {
    AtlObj* o = (AtlObj*)gc_alloc_box(ATL_FLOAT, 0);
    if (o) o->as.f = v;
    return o;
}
AtlObj* atl_str(const char* s) {
    __atomic_add_fetch(&s_stat_str_count, 1, __ATOMIC_RELAXED);
    const char* src = s ? s : "";
    size_t len = atl_strlen(src);
    __atomic_add_fetch(&s_stat_str_bytes, (long long)len + 1, __ATOMIC_RELAXED);
    AtlObj* o = (AtlObj*)gc_alloc_box(ATL_STRING, 0);
    if (!o) return atl_null();
    char* buf = (char*)gc_alloc_big(len + 1);
    if (!buf) { o->as.s = (char*)""; o->str_writable = 0; return o; }
    atl_memcpy(buf, src, len);
    buf[len] = 0;
    o->as.s = buf;
    o->str_writable = (int32_t)(len + 1);
    return o;
}
AtlObj* atl_str_take(char* s) {
    __atomic_add_fetch(&s_stat_str_count, 1, __ATOMIC_RELAXED);
    const char* src = s ? s : "";
    size_t len = atl_strlen(src);
    __atomic_add_fetch(&s_stat_str_bytes, (long long)len + 1, __ATOMIC_RELAXED);
    AtlObj* o = (AtlObj*)gc_alloc_box(ATL_STRING, 0);
    if (!o) { if (s) atl_free(s); return atl_null(); }
    char* buf = (char*)gc_alloc_big(len + 1);
    if (!buf) { if (s) atl_free(s); o->as.s = (char*)""; o->str_writable = 0; return o; }
    atl_memcpy(buf, src, len);
    buf[len] = 0;
    if (s) atl_free(s);   // 转移所有权：原 HeapAlloc 缓冲由 GC 大对象替代
    o->as.s = buf;
    o->str_writable = (int32_t)(len + 1);
    return o;
}
AtlObj* atl_list_new(void) {
    __atomic_add_fetch(&s_stat_list_count, 1, __ATOMIC_RELAXED);
    AtlObj* o = (AtlObj*)gc_alloc_box(ATL_LIST, 0);
    if (!o) return atl_null();
    AtlListData* L = (AtlListData*)gc_alloc_big(sizeof(AtlListData));
    if (!L) return o;   // 盒已分配但负载失败：下次 GC 回收盒
    L->items = (AtlObj**)gc_alloc_big(sizeof(AtlObj*) * 8);
    if (!L->items) return o;
    L->cap = 8;
    L->len = 0;
    L->dict_idx = NULL;
    o->as.list = L;
    return o;
}
AtlObj* atl_instance_new(const char* cls_name, size_t nfields) {
    long long count = __atomic_add_fetch(&s_stat_inst_count, 1, __ATOMIC_RELAXED);
    // 调试采样：超 1000 万实例后记录类名样本，定位实例风暴来源
    if (count > 10000000) atl_mem_probe_add(cls_name ? cls_name : "?", cls_name ? atl_strlen(cls_name) : 1);
    AtlObj* o = (AtlObj*)gc_alloc_box(ATL_INSTANCE, 0);
    if (!o) return atl_null();
    AtlInstanceData* inst = (AtlInstanceData*)gc_alloc_big(sizeof(AtlInstanceData));
    if (!inst) return o;
    inst->nfields = nfields;
    inst->cls_name = (char*)cls_name;   // 类名来自字符串字面量/静态表，不复制
    inst->field_names = NULL;
    inst->field_vals = (AtlObj**)gc_alloc_big(sizeof(AtlObj*) * (nfields ? nfields : 1));
    if (!inst->field_vals) return o;
    for (size_t i = 0; i < nfields; i++) inst->field_vals[i] = atl_null();
    o->as.inst = inst;
    return o;
}
AtlObj* atl_ref_new(AtlObj** slot) {
    AtlObj* o = (AtlObj*)gc_alloc_box(ATL_REF, 0);
    if (!o) return atl_null();
    AtlRefData* r = (AtlRefData*)gc_alloc_big(sizeof(AtlRefData));
    if (!r) return o;
    r->slot = slot;
    o->as.ref = r;
    return o;
}
AtlObj* atl_raw_new(void* ptr, size_t size) {
    AtlObj* o = (AtlObj*)gc_alloc_box(ATL_RAW, 0);
    if (!o) return atl_null();
    AtlRawData* r = (AtlRawData*)gc_alloc_big(sizeof(AtlRawData));
    if (!r) return o;
    r->ptr = ptr;
    r->size = size;
    o->as.raw = r;
    return o;
}
// 从值中提取裸指针（ATL_RAW 或 ATL_INT 表示的地址）
static void* raw_ptr(AtlObj* v) {
    if (!v) return NULL;
    if (v->tag == ATL_RAW) return v->as.raw ? v->as.raw->ptr : NULL;
    return (void*)(intptr_t)to_int(v);
}
AtlObj* atl_func_wrap(void* fn_addr, const char* name) {
    AtlObj* o = (AtlObj*)gc_alloc_box(ATL_FUNC, (u64)(uintptr_t)fn_addr);
    if (!o) return atl_null();
    o->as.func.name = name;
    return o;
}

// 真值判定
int atl_truthy(AtlObj* v) {
    if (!v) return 0;
    switch (v->tag) {
        case ATL_NULL: return 0;
        case ATL_BOOL: return v->as.i != 0;
        case ATL_INT:  return v->as.i != 0;
        case ATL_FLOAT: return v->as.f != 0.0;
        case ATL_STRING: return v->as.s && v->as.s[0] != 0;
        case ATL_LIST: return v->as.list && v->as.list->len > 0;
        default: return 1;
    }
}

// to_double / to_int 内部辅助
static double to_double(AtlObj* v) {
    if (!v) return 0;
    switch (v->tag) {
        case ATL_INT: case ATL_BOOL: return (double)v->as.i;
        case ATL_FLOAT: return v->as.f;
        case ATL_STRING: return v->as.s ? atl_atof(v->as.s) : 0;
        default: return 0;
    }
}
static long long to_int(AtlObj* v) {
    if (!v) return 0;
    switch (v->tag) {
        case ATL_INT: case ATL_BOOL: return v->as.i;
        case ATL_FLOAT: return (long long)v->as.f;
        case ATL_STRING: return v->as.s ? atl_atoll(v->as.s) : 0;
        case ATL_RAW: return v->as.raw ? (long long)(intptr_t)v->as.raw->ptr : 0;
        default: return 0;
    }
}

// 前 424 字节与 atl_ctx.asm 的 WorkerSlot 兼容。独立线程复用 TLS，card 始终为空。
typedef struct {
    u8 ctx[416];
    long long* card;
    ExcFrame* exc_top;
    AtlObj* exc_value;
    GcFrames frames;
    char text[4096];
} RtThread;
_Static_assert(offsetof(RtThread, card) == 416, "WorkerSlot ABI");
static RtThread* rt_thread(void);

// 值转字符串
static char main_text[4096];
const char* atl_to_cstr(AtlObj* v) {
    if (!v) return "空";
    if (v->tag == ATL_STRING) return v->as.s ? v->as.s : "";
    RtThread* thread = rt_thread();
    char* buf = thread ? thread->text : main_text;
    switch (v->tag) {
        case ATL_NULL:   return "空";
        case ATL_BOOL:   return v->as.i ? "true" : "false";
        case ATL_INT:    atl_snprintf(buf, sizeof main_text, "%lld", v->as.i); return buf;
        case ATL_FLOAT:  atl_snprintf(buf, sizeof main_text, "%g", v->as.f); return buf;
        case ATL_ERROR: {
            // 异常对象显示为抛出的内容
            AtlObj* m = v->as.err.msg;
            if (m && m->tag == ATL_STRING) return m->as.s ? m->as.s : "";
            if (m) return atl_to_cstr(m);
            return "";
        }
        case ATL_FUNC:   atl_snprintf(buf, sizeof main_text, "<函数:%s>", v->as.func.name ? v->as.func.name : "?"); return buf;
        case ATL_REF:    return "<引用>";
        case ATL_RAW: {
            AtlRawData* r = v->as.raw;
            atl_snprintf(buf, sizeof main_text, "<内存:%lld>",
                         r ? (long long)(intptr_t)r->ptr : 0);
            return buf;
        }
        case ATL_LIST: {
            SBuf sb; sbuf_init(&sb);
            sbuf_putc(&sb, '[');
            AtlListData* L = v->as.list;
            for (size_t i = 0; i < L->len; i++) {
                if (i) sbuf_puts(&sb, ", ");
                const char* s = atl_to_cstr(L->items[i]);
                sbuf_puts(&sb, s);
            }
            sbuf_putc(&sb, ']');
            atl_strncpy(buf, sb.data ? sb.data : "[]", sizeof main_text - 1);
            buf[sizeof main_text - 1] = 0;
            sbuf_free(&sb);
            return buf;
        }
        case ATL_INSTANCE: {
            AtlInstanceData* inst = v->as.inst;
            atl_snprintf(buf, sizeof main_text, "<实例:%s>", inst->cls_name ? inst->cls_name : "?");
            return buf;
        }
        case ATL_RESULT: {
            // 结果对象: [8]=is_success [16]=value [24]=error (无专用结构, 按偏移读)
            long long* r = (long long*)(void*)v;
            AtlObj* inner = (AtlObj*)(r[1] ? r[2] : r[3]);
            const char* s = inner ? atl_to_cstr(inner) : "空";
            char tmp[2048];
            atl_strncpy(tmp, s, sizeof tmp - 1);
            tmp[sizeof tmp - 1] = 0;
            atl_snprintf(buf, sizeof main_text, "%s(%s)", r[1] ? "成功" : "失败", tmp);
            return buf;
        }
        case ATL_TASK: return "<任务>";
        case ATL_CHAN: return "<通道>";
        default: break;
    }
    atl_fprintf_stderr("[dbg-tag] tag=%d addr=%p\n", v->tag, (void*)v);
    return "?";
}
AtlObj* atl_to_str(AtlObj* v) {
    return atl_str(atl_to_cstr(v));
}

// 算术 helper
AtlObj* atl_add(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null();
    if (!b) b = atl_null();
    // 整数快路径(最前): 免魔术方法查询与类型链
    if ((a->tag == ATL_INT || a->tag == ATL_BOOL) &&
        (b->tag == ATL_INT || b->tag == ATL_BOOL)) {
        return atl_int(to_int(a) + to_int(b));
    }
    // 运算符重载: 左操作数为类实例且类定义 _加_ 魔术方法 → 分派
    if (a->tag == ATL_INSTANCE) {
        void* fn = atl_find_method(a->as.inst->cls_name, "_加_");
        if (fn) return ((AtlObj* (*)(AtlObj*, AtlObj*))fn)(a, b);
    }
    // 字符串拼接: 双指针直拼一次性缓冲(与 AT 侧 atl_rt.at 形态一致, 去 to_cstr+SBuf 中间转换)
    if (a->tag == ATL_STRING || b->tag == ATL_STRING) {
        const char* sa = atl_to_cstr(a);
        const char* sb = atl_to_cstr(b);
        size_t la = atl_strlen(sa), lb = atl_strlen(sb);
        // 长度上限/分配失败 → 回退浮点路径(与 AT 侧 .add_len_bad/.add_malloc_fail 语义一致)
        if (la >= 0x10000000 || lb >= 0x10000000) return atl_float(to_double(a) + to_double(b));
        char* buf = (char*)atl_malloc(la + lb + 1);
        if (!buf) return atl_float(to_double(a) + to_double(b));
        atl_memcpy(buf, sa, la);
        atl_memcpy(buf + la, sb, lb);
        buf[la + lb] = 0;
        return atl_str_take(buf);
    }
    // 浮点提升
    return atl_float(to_double(a) + to_double(b));
}
// 字符串累加器原地追加——仅 codegen 逃逸分析保证 s 独占(不被共享)时调用。
// s 是堆可写字符串(str_writable=1) → realloc 原地追加破 O(n²);
// 静态单例/非独占 → 回退 atl_add(复制语义)。
AtlObj* atl_str_append_self(AtlObj* s, AtlObj* suffix) {
    if (!s || s->tag != ATL_STRING || !s->str_writable) {
        return atl_add(s ? s : atl_null(), suffix ? suffix : atl_null());
    }
    const char* sb = atl_to_cstr(suffix);
    size_t la = (size_t)(s->str_writable - 1);  // 缓存长度(创建时 strlen+1)
    size_t lb = atl_strlen(sb);
    if (la >= 0x10000000 || lb >= 0x10000000) return atl_add(s, suffix);
    char* nb = (char*)gc_realloc_big(s->as.s, la + lb + 1);
    if (!nb) return atl_add(s, suffix);
    atl_memcpy(nb + la, sb, lb);
    nb[la + lb] = 0;
    s->as.s = nb;
    gc_payload_barrier(s);
    s->str_writable = (int32_t)(la + lb + 1);  // 更新缓存长度
    return s;
}
AtlObj* atl_sub(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null();
    if (!b) b = atl_null();
    // 整数快路径(最前)
    if ((a->tag == ATL_INT || a->tag == ATL_BOOL) &&
        (b->tag == ATL_INT || b->tag == ATL_BOOL)) {
        return atl_int(to_int(a) - to_int(b));
    }
    // 运算符重载: 左操作数为类实例且类定义 _减_ 魔术方法 → 分派
    if (a->tag == ATL_INSTANCE) {
        void* fn = atl_find_method(a->as.inst->cls_name, "_减_");
        if (fn) return ((AtlObj* (*)(AtlObj*, AtlObj*))fn)(a, b);
    }
    return atl_float(to_double(a) - to_double(b));
}
AtlObj* atl_mul(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null();
    if (!b) b = atl_null();
    // 整数快路径(最前)
    if ((a->tag == ATL_INT || a->tag == ATL_BOOL) &&
        (b->tag == ATL_INT || b->tag == ATL_BOOL)) {
        return atl_int(to_int(a) * to_int(b));
    }
    // 运算符重载: 左操作数为类实例且类定义 _乘_ 魔术方法 → 分派
    if (a->tag == ATL_INSTANCE) {
        void* fn = atl_find_method(a->as.inst->cls_name, "_乘_");
        if (fn) return ((AtlObj* (*)(AtlObj*, AtlObj*))fn)(a, b);
    }
    return atl_float(to_double(a) * to_double(b));
}
AtlObj* atl_div(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null();
    if (!b) b = atl_null();
    // 整数快路径(最前)
    if ((a->tag == ATL_INT || a->tag == ATL_BOOL) &&
        (b->tag == ATL_INT || b->tag == ATL_BOOL)) {
        long long bv = to_int(b);
        if (bv == 0) return atl_int(0);
        return atl_int(to_int(a) / bv);
    }
    // 运算符重载: 左操作数为类实例且类定义 _除_ 魔术方法 → 分派
    if (a->tag == ATL_INSTANCE) {
        void* fn = atl_find_method(a->as.inst->cls_name, "_除_");
        if (fn) return ((AtlObj* (*)(AtlObj*, AtlObj*))fn)(a, b);
    }
    double bv = to_double(b);
    if (bv == 0.0) return atl_float(0);
    return atl_float(to_double(a) / bv);
}
AtlObj* atl_mod(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null();
    if (!b) b = atl_null();
    // 整数快路径(最前)
    if ((a->tag == ATL_INT || a->tag == ATL_BOOL) &&
        (b->tag == ATL_INT || b->tag == ATL_BOOL)) {
        long long bv = to_int(b);
        if (bv == 0) return atl_int(0);
        return atl_int(to_int(a) % bv);
    }
    // 运算符重载: 左操作数为类实例且类定义 _模_ 魔术方法 → 分派
    if (a->tag == ATL_INSTANCE) {
        void* fn = atl_find_method(a->as.inst->cls_name, "_模_");
        if (fn) return ((AtlObj* (*)(AtlObj*, AtlObj*))fn)(a, b);
    }
    long long bv = to_int(b);
    if (bv == 0) return atl_int(0);
    return atl_int(to_int(a) % bv);
}
AtlObj* atl_neg(AtlObj* a) {
    if (!a) a = atl_null();
    // 整数快路径(最前)
    if (a->tag == ATL_INT || a->tag == ATL_BOOL) return atl_int(-to_int(a));
    if (a->tag == ATL_FLOAT) {
        // 浮点位翻转(与 AT 侧一致): xor 符号位, 免 -x 路径
        union { double f; unsigned long long u; } u;
        u.f = a->as.f;
        u.u ^= 0x8000000000000000ULL;
        return atl_float(u.f);
    }
    return atl_int(-to_int(a));
}
AtlObj* atl_not(AtlObj* a) {
    return atl_bool(!atl_truthy(a));
}

// 位运算
AtlObj* atl_band(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null(); if (!b) b = atl_null();
    return atl_int(to_int(a) & to_int(b));
}
AtlObj* atl_bor(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null(); if (!b) b = atl_null();
    return atl_int(to_int(a) | to_int(b));
}
AtlObj* atl_bxor(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null(); if (!b) b = atl_null();
    return atl_int(to_int(a) ^ to_int(b));
}
AtlObj* atl_bnot(AtlObj* a) {
    if (!a) a = atl_null();
    return atl_int(~to_int(a));
}
AtlObj* atl_shl(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null(); if (!b) b = atl_null();
    return atl_int(to_int(a) << to_int(b));
}
AtlObj* atl_shr(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null(); if (!b) b = atl_null();
    return atl_int((long long)((unsigned long long)to_int(a) >> to_int(b)));
}

// 比较 helper
AtlObj* atl_eq(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null();
    if (!b) b = atl_null();
    if (a->tag == ATL_NULL && b->tag == ATL_NULL) return atl_bool(1);
    // 整数快路径(最前): 免魔术方法查询
    if ((a->tag == ATL_INT || a->tag == ATL_BOOL) &&
        (b->tag == ATL_INT || b->tag == ATL_BOOL)) {
        return atl_bool(to_int(a) == to_int(b));
    }
    // 运算符重载: 左操作数为类实例且类定义 _等_ 魔术方法 → 分派
    if (a->tag == ATL_INSTANCE) {
        void* fn = atl_find_method(a->as.inst->cls_name, "_等_");
        if (fn) return ((AtlObj* (*)(AtlObj*, AtlObj*))fn)(a, b);
    }
    if (a->tag == ATL_STRING && b->tag == ATL_STRING) {
        return atl_bool(atl_strcmp(a->as.s ? a->as.s : "", b->as.s ? b->as.s : "") == 0);
    }
    if (a->tag == ATL_FLOAT || b->tag == ATL_FLOAT) {
        return atl_bool(to_double(a) == to_double(b));
    }
    return atl_bool(a == b);
}
AtlObj* atl_ne(AtlObj* a, AtlObj* b) { return atl_bool(!atl_truthy(atl_eq(a, b))); }
AtlObj* atl_lt(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null();
    if (!b) b = atl_null();
    // 整数快路径(最前)
    if ((a->tag == ATL_INT || a->tag == ATL_BOOL) &&
        (b->tag == ATL_INT || b->tag == ATL_BOOL)) {
        return atl_bool(to_int(a) < to_int(b));
    }
    if (a->tag == ATL_STRING && b->tag == ATL_STRING) {
        return atl_bool(atl_strcmp(a->as.s, b->as.s) < 0);
    }
    if (a->tag == ATL_FLOAT || b->tag == ATL_FLOAT) {
        return atl_bool(to_double(a) < to_double(b));
    }
    return atl_bool(to_int(a) < to_int(b));
}
AtlObj* atl_gt(AtlObj* a, AtlObj* b) { return atl_bool(atl_truthy(atl_lt(b, a))); }
AtlObj* atl_le(AtlObj* a, AtlObj* b) { return atl_bool(!atl_truthy(atl_lt(b, a))); }
AtlObj* atl_ge(AtlObj* a, AtlObj* b) { return atl_bool(!atl_truthy(atl_lt(a, b))); }

// 引用
AtlObj* atl_deref(AtlObj* ref) {
    if (!ref || ref->tag != ATL_REF) return atl_null();
    return *(ref->as.ref->slot);
}
AtlObj* atl_deref_set(AtlObj* ref, AtlObj* val) {
    if (!ref || ref->tag != ATL_REF) return atl_null();
    *(ref->as.ref->slot) = val;
    return val;
}

// 列表操作
// 字典哈希索引（定义见"字典哈希索引"节）：列表热路径仅用作废/查询，普通列表零开销
static void     dict_idx_invalidate(AtlListData* L);
static DictIdx* dict_idx_ensure(AtlObj* list);
static AtlObj*  dict_idx_find(AtlListData* L, const char* k);
static void     dict_append_pair(AtlObj* list, AtlObj* pair);
AtlObj* atl_list_get(AtlObj* list, AtlObj* idx) {
    if (!list) return atl_null();
    // 裸内存缓冲区：code[i] 按字节读取
    if (list->tag == ATL_RAW) {
        long long i = idx ? to_int(idx) : 0;
        AtlRawData* r = list->as.raw;
        if (!r || !r->ptr || i < 0 || (size_t)i >= r->size) return atl_null();
        return atl_int((long long)((unsigned char*)r->ptr)[i]);
    }
    if (list->tag != ATL_LIST) return atl_null();
    AtlListData* L = list->as.list;
    if (idx->tag == ATL_STRING) {
        const char* key = idx->as.s;
        dict_idx_ensure(list);
        AtlObj* pair = dict_idx_find(L, key);
        return pair ? pair->as.list->items[1] : atl_null();
    }
    long long i = to_int(idx);
    if (i < 0 || (size_t)i >= L->len) return atl_null();
    return L->items[i];
}
AtlObj* atl_list_set(AtlObj* list, AtlObj* idx, AtlObj* val) {
    if (!list) return atl_null();
    // 裸内存缓冲区：code[i]=值 按字节写入
    if (list->tag == ATL_RAW) {
        long long i = idx ? to_int(idx) : 0;
        AtlRawData* r = list->as.raw;
        if (!r || !r->ptr || i < 0 || (size_t)i >= r->size) return atl_null();
        ((unsigned char*)r->ptr)[i] = (unsigned char)(val ? to_int(val) : 0);
        return val;
    }
    if (list->tag != ATL_LIST) return atl_null();
    AtlListData* L = list->as.list;
    if (idx->tag == ATL_STRING) {
        const char* key = idx->as.s;
        dict_idx_ensure(list);
        AtlObj* pair = dict_idx_find(L, key);
        if (pair) {
            gc_write_barrier(pair, val);
            pair->as.list->items[1] = val;
            return val;
        }
        AtlObj* np = atl_list_new();
        atl_list_add(np, atl_str(key));
        atl_list_add(np, val);
        dict_append_pair(list, np);
        return val;
    }
    long long i = to_int(idx);
    dict_idx_invalidate(L);   // 整数下标写会改变 items 结构（含覆盖 pair），索引作废重建
    if (i < 0) return atl_null();
    if ((size_t)i >= L->cap) {
        while ((size_t)i >= L->cap) L->cap *= 2;
        L->items = (AtlObj**)gc_realloc_big(L->items, sizeof(AtlObj*) * L->cap);
        gc_payload_barrier(list);
        while (L->len <= (size_t)i) L->items[L->len++] = atl_null();
    }
    if ((size_t)i >= L->len) {
        while (L->len <= (size_t)i) L->items[L->len++] = atl_null();
    }
    gc_write_barrier(list, val);
    L->items[i] = val;
    return val;
}
AtlObj* atl_list_add(AtlObj* list, AtlObj* elem) {
    if (!list || list->tag != ATL_LIST) return list;
    AtlListData* L = list->as.list;
    dict_idx_invalidate(L);   // 通用追加会改变 items 结构，字典索引作废（下次字典操作重建）
    if (L->len >= L->cap) {
        L->cap *= 2;
        L->items = (AtlObj**)gc_realloc_big(L->items, sizeof(AtlObj*) * L->cap);
        gc_payload_barrier(list);
    }
    if (elem) {
        // 合法 tag 0-13: NULL..ERROR/Result(11)/Task(12)/Chan(13)
        if (elem->tag < 0 || elem->tag > 13) {
            atl_fprintf_stderr("[dbg-add] BAD elem tag=%d addr=%p\n", elem->tag, (void*)elem);
        }
    }
    gc_write_barrier(list, elem);
    L->items[L->len++] = elem;
    return list;
}

// 将列表扩展到指定长度（不足用空值填充；"列表 f[10]" 固定大小语义）
AtlObj* atl_list_resize(AtlObj* list, AtlObj* n) {
    if (!list || list->tag != ATL_LIST) return list;
    long long size = to_int(n);
    if (size < 0) return list;
    AtlListData* L = list->as.list;
    while (L->len < (size_t)size) atl_list_add(list, atl_null());
    return list;
}
AtlObj* atl_list_len(AtlObj* list) {
    if (!list || list->tag != ATL_LIST) return atl_int(0);
    return atl_int((long long)list->as.list->len);
}

// 字典哈希索引
// 字典没有独立 tag —— 本质是 [键,值] pair 列表 (tag=ATL_LIST)。
typedef struct {
    uint64_t hash;  // FNV-1a 键哈希
    AtlObj*  pair;  // [键,值] pair 列表 (NULL=空槽)
} DictEnt;
struct DictIdx {
    size_t   cap;
    size_t   count;
    DictEnt* ents;
};

// FNV-1a 64 位 (与 atl_strcmp 的字节比较语义一致, 大小写敏感)
static uint64_t dict_hash(const char* s) {
    uint64_t h = 14695981039346656037ULL;
    if (s) { for (; *s; s++) { h ^= (unsigned char)*s; h *= 1099511628211ULL; } }
    return h;
}

// 扩容重哈希 (新容量必须为 2 的幂)
static void dict_idx_grow(DictIdx* ix, size_t newcap) {
    DictEnt* ne = (DictEnt*)gc_alloc_big(sizeof(DictEnt) * newcap);
    if (!ne) return;
    for (size_t i = 0; i < newcap; i++) ne[i].pair = NULL;
    for (size_t i = 0; i < ix->cap; i++) {
        DictEnt* e = &ix->ents[i];
        if (!e->pair) continue;
        size_t j = e->hash & (newcap - 1);
        while (ne[j].pair) j = (j + 1) & (newcap - 1);
        ne[j] = *e;
    }
    gc_free_big(ix->ents);
    ix->ents = ne;
    ix->cap = newcap;
}

// 放置条目 (必要时先扩容)
static void dict_idx_place(DictIdx* ix, uint64_t h, AtlObj* pair) {
    if (ix->count * 10 >= ix->cap * 7) dict_idx_grow(ix, ix->cap * 2);
    size_t j = h & (ix->cap - 1);
    while (ix->ents[j].pair) j = (j + 1) & (ix->cap - 1);
    ix->ents[j].hash = h;
    ix->ents[j].pair = pair;
    ix->count++;
}

// 确保索引存在; 缺失时从 items 全量重建 (O(n), 仅首次字典操作/作废后发生)
static DictIdx* dict_idx_ensure(AtlObj* list) {
    AtlListData* L = list->as.list;
    DictIdx* ix = L->dict_idx;
    if (ix) return ix;
    ix = (DictIdx*)gc_alloc_big(sizeof(DictIdx));
    if (!ix) return NULL;
    ix->cap = 16; ix->count = 0;
    ix->ents = (DictEnt*)gc_alloc_big(sizeof(DictEnt) * 16);
    if (!ix->ents) return NULL;
    for (size_t i = 0; i < 16; i++) ix->ents[i].pair = NULL;
    L->dict_idx = ix;
    gc_payload_barrier(list);
    for (size_t i = 0; i < L->len; i++) {
        AtlObj* pair = L->items[i];
        if (pair && pair->tag == ATL_LIST && pair->as.list->len == 2) {
            AtlObj* kk = pair->as.list->items[0];
            if (kk && kk->tag == ATL_STRING)
                dict_idx_place(ix, dict_hash(kk->as.s), pair);
        }
    }
    return ix;
}

// 作废索引 (释放并置 NULL; 之后由 dict_idx_ensure 重建)
static void dict_idx_invalidate(AtlListData* L) {
    DictIdx* ix = L->dict_idx;
    if (ix) {
        gc_free_big(ix->ents);
        gc_free_big(ix);
        L->dict_idx = NULL;
    }
}

// 查找键 → 返回 items 序首个匹配 pair (未命中 NULL; 与线性扫描"首个匹配"一致)
static AtlObj* dict_idx_find(AtlListData* L, const char* k) {
    DictIdx* ix = L->dict_idx;
    if (!ix) return NULL;
    uint64_t h = dict_hash(k);
    size_t mask = ix->cap - 1;
    size_t i = h & mask;
    for (size_t n = 0; n < ix->cap; n++, i = (i + 1) & mask) {
        DictEnt* e = &ix->ents[i];
        if (!e->pair) return NULL;
        if (e->hash != h) continue;
        AtlObj* kk = e->pair->as.list->items[0];
        if (kk->tag == ATL_STRING && atl_strcmp(kk->as.s, k) == 0) return e->pair;
    }
    return NULL;
}

// 从索引移除指定 pair (按身份, 供 .删除键 使用; backward-shift 保持探测链)
static void dict_idx_remove_pair(AtlListData* L, AtlObj* pair) {
    DictIdx* ix = L->dict_idx;
    if (!ix) return;
    size_t mask = ix->cap - 1;
    for (size_t i = 0; i < ix->cap; i++) {
        if (ix->ents[i].pair != pair) continue;
        for (;;) {
            size_t j = (i + 1) & mask;
            DictEnt* ne = &ix->ents[j];
            if (!ne->pair) break;
            // 前移会破坏探测链判据: 被移元素理想槽 orig 落在 [orig..i) 的探测路径外
            size_t orig = ne->hash & mask;
            if (((j - orig) & mask) < ((i - orig) & mask)) break;
            ix->ents[i] = *ne;
            i = j;
        }
        ix->ents[i].pair = NULL;
        ix->count--;
        return;
    }
}

// 追加 pair 到列表尾部并同步索引 (扩容逻辑与 atl_list_add 一致, 但不作废索引)
static void dict_append_pair(AtlObj* list, AtlObj* pair) {
    AtlListData* L = list->as.list;
    // 新 pair、items 和索引桶都可能是年轻对象；整个更新期间不停车。
    gc_payload_barrier(list);
    if (L->len >= L->cap) {
        L->cap *= 2;
        L->items = (AtlObj**)gc_realloc_big(L->items, sizeof(AtlObj*) * L->cap);
    }
    L->items[L->len++] = pair;
    AtlObj* kk = pair->as.list->items[0];
    if (kk && kk->tag == ATL_STRING) dict_idx_place(L->dict_idx, dict_hash(kk->as.s), pair);
}

// 实例操作
AtlObj* atl_instance_get(AtlObj* inst, size_t field_idx) {
    if (!inst || inst->tag != ATL_INSTANCE) return atl_null();
    AtlInstanceData* I = inst->as.inst;
    if (field_idx >= I->nfields) return atl_null();
    return I->field_vals[field_idx];
}
AtlObj* atl_instance_set(AtlObj* inst, size_t field_idx, AtlObj* val) {
    if (!inst || inst->tag != ATL_INSTANCE) return atl_null();
    AtlInstanceData* I = inst->as.inst;
    if (field_idx >= I->nfields) return atl_null();
    gc_write_barrier(inst, val);
    I->field_vals[field_idx] = val;
    return val;
}

// 格式化打印（核心：把 fmt + args 格式化到 SBuf）
static void format_to_sb(SBuf* sb, const char* fmt, AtlObj** args, size_t nargs, size_t start) {
    size_t ai = start;
    for (const char* p = fmt; *p; p++) {
        if (*p != '%') { sbuf_putc(sb, *p); continue; }
        if (!p[1]) break;
        char c2 = p[1];
        // %% 转义
        if (c2 == '%') { sbuf_putc(sb, '%'); p++; continue; }
        // 判断是否是带 flag/width/precision 的完整 specifier
        AtlObj* a = (ai < nargs) ? args[ai++] : atl_null();
        char tmp_a[4096];
        atl_strncpy(tmp_a, atl_to_cstr(a), sizeof tmp_a - 1);
        tmp_a[sizeof tmp_a - 1] = 0;

        if (c2 == '-' || c2 == '0' || c2 == '+' || c2 == ' ' || c2 == '#' ||
            (c2 >= '1' && c2 <= '9') || c2 == '.') {
            // 完整 specifier：从 % 读到转换字符
            char fbuf[32]; size_t fi = 0;
            fbuf[fi++] = '%';
            p++;
            while (*p && fi < sizeof fbuf - 4) {
                fbuf[fi++] = *p;
                if (*p == 'd' || *p == 'i' || *p == 'f' || *p == 'g' ||
                    *p == 'e' || *p == 's' || *p == 'x' || *p == 'c' ||
                    *p == 'X' || *p == 'F' || *p == 'G' || *p == 'E') { break; }
                p++;
            }
            char conv = fbuf[fi - 1];
            // 整数格式加 ll
            if (conv == 'd' || conv == 'i' || conv == 'x' || conv == 'X') {
                fbuf[fi - 1] = 'l'; fbuf[fi++] = 'l'; fbuf[fi++] = conv;
            }
            fbuf[fi] = 0;
            char nbuf[256];
            if (conv == 's') atl_snprintf(nbuf, sizeof nbuf, fbuf, tmp_a);
            else if (conv == 'f' || conv == 'g' || conv == 'e' ||
                     conv == 'F' || conv == 'G' || conv == 'E')
                atl_snprintf(nbuf, sizeof nbuf, fbuf, to_double(a));
            else if (conv == 'c') atl_snprintf(nbuf, sizeof nbuf, fbuf, (int)to_int(a));
            else atl_snprintf(nbuf, sizeof nbuf, fbuf, (long long)to_int(a));
            sbuf_puts(sb, nbuf);
        } else {
            // 简单 specifier：%d %s %f %x %c
            char nbuf[256];
            switch (c2) {
                case 'd': case 'i':
                    atl_snprintf(nbuf, sizeof nbuf, "%lld", to_int(a));
                    sbuf_puts(sb, nbuf);
                    break;
                case 'f':
                    atl_snprintf(nbuf, sizeof nbuf, "%f", to_double(a));
                    sbuf_puts(sb, nbuf);
                    break;
                case 'g': case 'e':
                    atl_snprintf(nbuf, sizeof nbuf, "%g", to_double(a));
                    sbuf_puts(sb, nbuf);
                    break;
                case 's':
                    sbuf_puts(sb, tmp_a);
                    break;
                case 'x':
                    atl_snprintf(nbuf, sizeof nbuf, "%llx", (unsigned long long)to_int(a));
                    sbuf_puts(sb, nbuf);
                    break;
                case 'c':
                    sbuf_putc(sb, (char)to_int(a));
                    break;
                default:
                    sbuf_putc(sb, '%');
                    sbuf_putc(sb, c2);
                    break;
            }
            p++;
        }
    }
}

// 内置函数：打印
AtlObj* atl_print(AtlObj* args_list) {
    if (!args_list || args_list->tag != ATL_LIST) {
        atl_sys_write_stdout("\n", 1);
        return atl_null();
    }
    AtlListData* L = args_list->as.list;
    AtlObj** items = L->items;
    size_t n = L->len;
    SBuf sb; sbuf_init(&sb);
    if (n >= 2 && items[0]->tag == ATL_STRING && atl_strchr(items[0]->as.s, '%')) {
        format_to_sb(&sb, items[0]->as.s, items, n, 1);
    } else {
        for (size_t i = 0; i < n; i++) sbuf_puts(&sb, atl_to_cstr(items[i]));
    }
    sbuf_putc(&sb, '\n');
    atl_sys_write_stdout(sb.data ? sb.data : "", sb.len);
    sbuf_free(&sb);
    return atl_null();
}
AtlObj* atl_errprint(AtlObj* args_list) {
    if (!args_list || args_list->tag != ATL_LIST) {
        atl_sys_write_stderr("\n", 1);
        return atl_null();
    }
    AtlListData* L = args_list->as.list;
    AtlObj** items = L->items;
    size_t n = L->len;
    SBuf sb; sbuf_init(&sb);
    if (n >= 2 && items[0]->tag == ATL_STRING && atl_strchr(items[0]->as.s, '%')) {
        format_to_sb(&sb, items[0]->as.s, items, n, 1);
    } else {
        for (size_t i = 0; i < n; i++) sbuf_puts(&sb, atl_to_cstr(items[i]));
    }
    sbuf_putc(&sb, '\n');
    atl_sys_write_stderr(sb.data ? sb.data : "", sb.len);
    sbuf_free(&sb);
    return atl_null();
}

AtlObj* atl_input_ref(AtlObj* prompt, AtlObj** slot) {
    AtlObj* r = atl_input(prompt);
    if (slot) *slot = r;
    return r;
}

AtlObj* atl_input(AtlObj* prompt) {
    if (prompt) {
        const char* s = atl_to_cstr(prompt);
        atl_sys_write_stdout(s, atl_strlen(s));
    }
    char buf[4096];
    size_t r = atl_sys_read_stdin(buf, sizeof buf - 1);
    buf[r] = 0;
    // 去掉尾部换行
    size_t len = atl_strlen(buf);
    while (len > 0 && (buf[len-1] == '\n' || buf[len-1] == '\r')) buf[--len] = 0;
    return atl_str(buf);
}
AtlObj* atl_num(AtlObj* s) {
    if (!s) return atl_int(0);
    const char* str = atl_to_cstr(s);
    char* end = NULL;
    long long iv = atl_strtoll(str, &end, 0);
    if (end && *end == 0) return atl_int(iv);
    if (end && *end == '.') {
        double dv = atl_strtod(str, NULL);
        return atl_float(dv);
    }
    return atl_int(0);
}
AtlObj* atl_chr(AtlObj* n) {
    long long code = to_int(n);
    char buf[8];
    if (code < 0x80) { buf[0] = (char)code; buf[1] = 0; }
    else if (code < 0x800) {
        buf[0] = (char)(0xC0 | (code >> 6));
        buf[1] = (char)(0x80 | (code & 0x3F));
        buf[2] = 0;
    } else {
        buf[0] = (char)(0xE0 | (code >> 12));
        buf[1] = (char)(0x80 | ((code >> 6) & 0x3F));
        buf[2] = (char)(0x80 | (code & 0x3F));
        buf[3] = 0;
    }
    return atl_str(buf);
}

// 码点(s) - 返回字符串首字符的Unicode码点
AtlObj* atl_codepoint(AtlObj* s) {
    if (!s) return atl_int(0);
    const char* str = atl_to_cstr(s);
    if (!str || !str[0]) return atl_int(0);
    // UTF-8 解码首字符
    unsigned char c = (unsigned char)str[0];
    if (c < 0x80) return atl_int(c);
    if ((c & 0xE0) == 0xC0) {
        return atl_int(((c & 0x1F) << 6) | ((unsigned char)str[1] & 0x3F));
    }
    if ((c & 0xF0) == 0xE0) {
        return atl_int(((c & 0x0F) << 12) | (((unsigned char)str[1] & 0x3F) << 6) | ((unsigned char)str[2] & 0x3F));
    }
    if ((c & 0xF8) == 0xF0) {
        return atl_int(((c & 0x07) << 18) | (((unsigned char)str[1] & 0x3F) << 12) | (((unsigned char)str[2] & 0x3F) << 6) | ((unsigned char)str[3] & 0x3F));
    }
    return atl_int(c);
}

// 整数(s) - 强制转整数
AtlObj* atl_toint(AtlObj* s) {
    if (!s) return atl_int(0);
    if (s->tag == ATL_INT || s->tag == ATL_BOOL) return atl_int(s->as.i);
    if (s->tag == ATL_FLOAT) return atl_int((long long)s->as.f);
    if (s->tag == ATL_STRING) return atl_int(s->as.s ? atl_atoll(s->as.s) : 0);
    return atl_int(0);
}
AtlObj* atl_tofloat(AtlObj* s) {
    if (!s) return atl_float(0.0);
    if (s->tag == ATL_INT || s->tag == ATL_BOOL) return atl_float((double)s->as.i);
    if (s->tag == ATL_FLOAT) return atl_float(s->as.f);
    if (s->tag == ATL_STRING) return atl_float(s->as.s ? atl_atof(s->as.s) : 0.0);
    return atl_float(0.0);
}
AtlObj* atl_format(AtlObj* args_list) {
    if (!args_list || args_list->tag != ATL_LIST) return atl_str("");
    AtlListData* L = args_list->as.list;
    if (L->len == 0) return atl_str("");
    SBuf sb; sbuf_init(&sb);
    if (L->items[0]->tag == ATL_STRING && atl_strchr(L->items[0]->as.s, '%')) {
        format_to_sb(&sb, L->items[0]->as.s, L->items, L->len, 1);
    } else {
        for (size_t i = 0; i < L->len; i++) sbuf_puts(&sb, atl_to_cstr(L->items[i]));
    }
    AtlObj* r = atl_str(sb.data ? sb.data : "");
    sbuf_free(&sb);
    return r;
}
AtlObj* atl_millis(void) {
    return atl_int(atl_sys_millis());
}
AtlObj* atl_micros(void) {
    return atl_int(atl_sys_micros());
}
AtlObj* atl_time_str(void) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    char buf[64];
    atl_snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d",
        (int)st.wYear, (int)st.wMonth, (int)st.wDay,
        (int)st.wHour, (int)st.wMinute, (int)st.wSecond);
    return atl_str(buf);
}
AtlObj* atl_show_one(AtlObj* v) {
    const char* s = atl_to_cstr(v);
    atl_sys_write_stdout(s, atl_strlen(s));
    return atl_null();
}
AtlObj* atl_show_end(void) {
    atl_sys_write_stdout("\n", 1);
    return atl_null();
}

// user32 GUI API 声明（用于 显示<<...<<end 输入框）
// 不依赖 windows.h，手动声明所需类型与函数
typedef void*     HWND;
typedef void*     HMENU;
typedef void*     HINSTANCE;
typedef void*     HBRUSH;
typedef uint64_t  WPARAM;
typedef int64_t   LPARAM;
typedef int64_t   LRESULT;
typedef uint32_t  UINT;
typedef LRESULT (WINAPI *WNDPROC)(HWND, UINT, WPARAM, LPARAM);

typedef struct {
    UINT      cbSize;
    UINT      style;
    WNDPROC   lpfnWndProc;
    int32_t   cbClsExtra;
    int32_t   cbWndExtra;
    HINSTANCE hInstance;
    void*     hIcon;
    void*     hCursor;
    HBRUSH    hbrBackground;
    const char* lpszMenuName;
    const char* lpszClassName;
    void*     hIconSm;
} WNDCLASSEXA;

typedef struct {
    HWND    hwnd;
    UINT    message;
    WPARAM  wParam;
    LPARAM  lParam;
    uint32_t time;
    int32_t pt_x;
    int32_t pt_y;
} MSG;

#define ATL_WS_OVERLAPPEDWINDOW 0x00CF0000
#define ATL_WS_VISIBLE          0x10000000
#define ATL_WS_CHILD            0x40000000
#define ATL_WS_EX_CLIENTEDGE    0x00000200
#define ATL_SS_LEFT             0x00000000
#define ATL_ES_AUTOHSCROLL      0x0080
#define ATL_BS_PUSHBUTTON       0x00000001
#define ATL_SW_SHOW             5
#define ATL_COLOR_WINDOW        5
#define ATL_CW_USEDEFAULT       0x80000000
#define ATL_WM_DESTROY          0x0002
#define ATL_WM_COMMAND          0x0111
#define ATL_BN_CLICKED          0
#define ATL_ID_EDIT             1001
#define ATL_ID_BUTTON           1002

#ifndef ATL_LOWORD
#define ATL_LOWORD(l) ((uint16_t)((uint32_t)(l) & 0xFFFF))
#define ATL_HIWORD(l) ((uint16_t)(((uint32_t)(l) >> 16) & 0xFFFF))
#endif

__declspec(dllimport) uint16_t WINAPI RegisterClassExA(const WNDCLASSEXA*);
__declspec(dllimport) HWND     WINAPI CreateWindowExA(uint32_t, const char*, const char*, uint32_t, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
__declspec(dllimport) HWND     WINAPI CreateWindowExW(uint32_t, const unsigned short*, const unsigned short*, uint32_t, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
__declspec(dllimport) LRESULT  WINAPI DefWindowProcA(HWND, UINT, WPARAM, LPARAM);
__declspec(dllimport) int      WINAPI GetMessageA(MSG*, HWND, UINT, UINT);
__declspec(dllimport) int      WINAPI TranslateMessage(const MSG*);
__declspec(dllimport) LRESULT  WINAPI DispatchMessageA(const MSG*);
__declspec(dllimport) LRESULT  WINAPI SendMessageA(HWND, UINT, WPARAM, LPARAM);
__declspec(dllimport) int       WINAPI GetWindowTextA(HWND, char*, int);
__declspec(dllimport) BOOL      WINAPI DestroyWindow(HWND);
__declspec(dllimport) void      WINAPI PostQuitMessage(int);
__declspec(dllimport) BOOL      WINAPI ShowWindow(HWND, int);
__declspec(dllimport) BOOL      WINAPI UpdateWindow(HWND);
__declspec(dllimport) BOOL      WINAPI IsDialogMessageA(HWND, MSG*);

// UTF-8 ↔ UTF-16 转换（避免中文乱码）
#define CP_UTF8 65001
__declspec(dllimport) int WINAPI MultiByteToWideChar(uint32_t, uint32_t, const char*, int, unsigned short*, int);
__declspec(dllimport) int WINAPI WideCharToMultiByte(uint32_t, uint32_t, const unsigned short*, int, char*, int, const char*, int*);

static unsigned short* utf8_to_wstr(const char* s) {
    if (!s) return NULL;
    int slen = 0; while (s[slen]) slen++;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, s, slen, NULL, 0);
    if (wlen <= 0) return NULL;
    unsigned short* wbuf = (unsigned short*)atl_alloc((wlen + 1) * 2);
    if (!wbuf) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, slen, wbuf, wlen);
    wbuf[wlen] = 0;
    return wbuf;
}

static char* wstr_to_utf8(const unsigned short* ws) {
    if (!ws) return NULL;
    int wlen = 0; while (ws[wlen]) wlen++;
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, wlen, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char* buf = (char*)atl_alloc(n + 1);
    if (!buf) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, ws, wlen, buf, n, NULL, NULL);
    buf[n] = 0;
    return buf;
}

// Wide 窗口文本 API
__declspec(dllimport) BOOL      WINAPI SetWindowTextW(HWND, const unsigned short*);
__declspec(dllimport) int       WINAPI GetWindowTextW(HWND, unsigned short*, int);

// GUI 输入框全局状态（单线程阻塞调用，安全）
static char    g_input_buf[4096];
static int     g_input_done;
static HWND    g_input_edit;
static HWND    g_input_dlg;
static int     g_input_class_registered;

static LRESULT WINAPI atl_input_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == ATL_WM_COMMAND) {
        if (ATL_HIWORD(wp) == ATL_BN_CLICKED && ATL_LOWORD(wp) == ATL_ID_BUTTON) {
            unsigned short wbuf[4096];
            GetWindowTextW(g_input_edit, wbuf, 4095);
            char* utf8 = wstr_to_utf8(wbuf);
            if (utf8) {
                int i = 0; while (utf8[i] && i < (int)sizeof(g_input_buf) - 1) { g_input_buf[i] = utf8[i]; i++; }
                g_input_buf[i] = 0;
                atl_free(utf8);
            } else {
                g_input_buf[0] = 0;
            }
            g_input_done = 1;
            DestroyWindow(hwnd);
            return 0;
        }
    }
    if (msg == ATL_WM_DESTROY) {
        // 关闭窗口（点 X 或确定）：退出消息循环
        if (!g_input_done) g_input_buf[0] = 0;
        g_input_done = 1;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

// 显示<<...<<end 的弹窗输入实现
// args_list: AtlObj* 列表，拼接为提示文本
// w, h: 窗口像素尺寸（<=0 时用默认 400×200）
AtlObj* atl_show_input(AtlObj* args_list, long long w, long long h) {
    // 1. 拼接提示字符串
    SBuf sb; sbuf_init(&sb);
    if (args_list && args_list->tag == ATL_LIST) {
        AtlListData* L = args_list->as.list;
        for (size_t i = 0; i < L->len; i++) {
            sbuf_puts(&sb, atl_to_cstr(L->items[i]));
        }
    }
    const char* prompt = sb.data ? sb.data : "";

    // 2. 默认尺寸
    if (w <= 0) w = 400;
    if (h <= 0) h = 200;

    // 3. 注册窗口类（仅一次）
    if (!g_input_class_registered) {
        WNDCLASSEXA wc;
        // memset 替代（atl_lib 风格）
        for (size_t i = 0; i < sizeof(wc); i++) ((char*)&wc)[i] = 0;
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = atl_input_wndproc;
        wc.hbrBackground = (HBRUSH)(ATL_COLOR_WINDOW + 1);
        wc.lpszClassName = "AtlanageInputDlg";
        RegisterClassExA(&wc);
        g_input_class_registered = 1;
    }

    // 4. 重置状态
    g_input_done = 0;
    g_input_buf[0] = 0;
    g_input_edit = NULL;
    g_input_dlg = NULL;

    // 5. 创建主窗口（标题固定 "ATRI"）
    HWND hwnd = CreateWindowExA(0, "AtlanageInputDlg", "ATRI",
        ATL_WS_OVERLAPPEDWINDOW | ATL_WS_VISIBLE,
        (int)ATL_CW_USEDEFAULT, (int)ATL_CW_USEDEFAULT, (int)w, (int)h,
        NULL, NULL, NULL, NULL);
    g_input_dlg = hwnd;

    if (hwnd) {
        static const unsigned short cls_static_w[] = {'S','T','A','T','I','C',0};
        static const unsigned short cls_edit_w[]   = {'E','D','I','T',0};
        static const unsigned short cls_button_w[] = {'B','U','T','T','O','N',0};
        static const unsigned short empty_w[]      = {0};
        HWND hStatic = CreateWindowExW(0, cls_static_w, empty_w,
            ATL_WS_CHILD | ATL_WS_VISIBLE | ATL_SS_LEFT,
            10, 10, (int)w - 40, 30,
            hwnd, NULL, NULL, NULL);
        if (prompt && prompt[0]) {
            unsigned short* wp = utf8_to_wstr(prompt);
            if (wp) { SetWindowTextW(hStatic, wp); atl_free(wp); }
        }

        // 7. Edit 控件（输入框）
        g_input_edit = CreateWindowExW(ATL_WS_EX_CLIENTEDGE, cls_edit_w, empty_w,
            ATL_WS_CHILD | ATL_WS_VISIBLE | ATL_ES_AUTOHSCROLL,
            10, 50, (int)w - 40, 24,
            hwnd, (HMENU)ATL_ID_EDIT, NULL, NULL);

        // 8. "确定"按钮——使用 W 版本设置文本
        HWND hBtn = CreateWindowExW(0, cls_button_w, empty_w,
            ATL_WS_CHILD | ATL_WS_VISIBLE | ATL_BS_PUSHBUTTON,
            (int)(w / 2 - 40), 90, 80, 28,
            hwnd, (HMENU)ATL_ID_BUTTON, NULL, NULL);
        {
            unsigned short btn_wide[] = {0x786E, 0x5B9A, 0};  // 确定
            SetWindowTextW(hBtn, btn_wide);
        }

        ShowWindow(hwnd, ATL_SW_SHOW);
        UpdateWindow(hwnd);

        // 9. 消息循环（阻塞直到用户点确定或关闭窗口）
        //    GetMessageA 返回值：>0 有消息，0 是 WM_QUIT（退出），-1 是错误（退出）
        //    原代码 >0 在 -1 错误时会无限循环，导致内存爆炸
        MSG msg;
        BOOL got;
        while ((got = GetMessageA(&msg, NULL, 0, 0)) != 0 && got != -1) {
            if (msg.message == 0x0012 /* WM_QUIT */) break;
            if (!IsDialogMessageA(hwnd, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
            // 安全阀：g_input_done=1 后立即退出（wndproc 已处理）
            if (g_input_done) break;
        }
    }

    sbuf_free(&sb);
    return atl_str(g_input_buf);
}
// M:N 用户态调度器
#define ATL_CARD_SIZE 640
#define ATL_CARD_CTX 112
#define ATL_STACK_SIZE (256 * 1024)
#define ATL_MAX_WORKERS 64
#define C_GCROOT 104   // 任务卡 GC 根链表指针（C 侧专用；AT 侧 [104]=ref 由同步时适配）
#define C_GCPREV 536   // 活跃任务链前驱，栈回收时 O(1) 摘链
#define C_WAITOBJ 544  // 挂起期间保留等待对象和待发送值
#define C_WAITVAL 552
#define C_STATE 32
#define C_STACK 40
#define C_WNEXT 48
#define C_WKIND 56
#define C_RNEXT 64
#define C_WHD 72
#define C_WTL 80
#define C_TNEXT 88
#define C_WTIME 96
#define C_STACKKIND 528
// 任务级异常隔离（与 AT 侧 atl_rt.at 卡布局严格一致）
#define C_EXCTOP 568          // 本任务异常帧链顶
#define C_EXCVAL 576
#define C_EXCUNCAUGHT 584     // 0=正常完成; 非0=未捕获异常对象（等待者重抛；GC 根）
#define C_RUNNING 592
#define C_WAKE_PENDING 600    // running 期间收到的唤醒；worker 切回后统一入队
#define C_ENV_BYTES 608       // 首次出队之前，Context.rcx 指向待搬入任务栈的捕获数组
#define C_FRAMES 616          // C 前端影子帧栈，随任务迁移，不占用 worker 的线程栈
_Static_assert(C_FRAMES + sizeof(GcFrames) <= ATL_CARD_SIZE, "task frame stack ABI");
#define ST_READY 0
#define ST_RUN 1
#define ST_BLOCK 2
#define ST_DONE 3
#define WK_TASK 1
#define WK_CHANR 2
#define WK_CHANS 3
#define WK_SLEEP 4
#define CHAN_RECV_WHD 240
#define CHAN_RECV_WTL 248
#define CHAN_SEND_WHD 256
#define CHAN_SEND_WTL 264

static CRITICAL_SECTION g_sched_cs;      // 调度锁（就绪队列/任务卡 waiters/timer 链表）
static CONDITION_VARIABLE g_ready_cv;    // 就绪队列非空
static CONDITION_VARIABLE g_main_cv;     // 主线程等待任务完成
static CONDITION_VARIABLE g_timer_cv;    // 定时器链表变更
static long long* g_ready_head;
static long long* g_ready_tail;
static long long* g_timer_head;
static long long* g_task_root_head;
DWORD g_tls_slot;                        // 非 static——atl_ctx.asm 蹦床引用
static int g_tls_ready;                  // TlsAlloc 完成前不得 TlsGetValue(0)
static RtThread g_worker_slots[ATL_MAX_WORKERS];


extern void rt_switch(void* from_ctx, void* to_ctx);
extern void rt_task_done(void);          // 蹦床: 任务函数 ret 的落点

static RtThread* rt_thread(void) {
    return g_tls_ready ? (RtThread*)TlsGetValue(g_tls_slot) : NULL;
}
char* rt_cur_slot(void) {
    RtThread* thread = rt_thread();
    return thread && thread->card ? (char*)thread : NULL;
}
long long* rt_cur_card(void) {
    RtThread* thread = rt_thread();
    return thread ? thread->card : NULL;
}
static GcFrames* rt_frames(void) {
    static GcFrames main_frames;
    RtThread* thread = rt_thread();
    if (!thread) return &main_frames;
    if (thread->card) return (GcFrames*)((u8*)thread->card + C_FRAMES);
    return &thread->frames;
}
// 当前上下文异常帧链顶地址：任务卡 +568 / 主线程全局
ExcFrame** rt_exc_top_ptr(void) {
    RtThread* thread = rt_thread();
    if (thread && thread->card) return (ExcFrame**)((char*)thread->card + C_EXCTOP);
    if (thread) return &thread->exc_top;
    return &atl_exc_top;
}
AtlObj** rt_exc_value_ptr(void) {
    RtThread* thread = rt_thread();
    if (thread && thread->card) return (AtlObj**)((char*)thread->card + C_EXCVAL);
    if (thread) return &thread->exc_value;
    return &atl_exc_value_obj;
}
// 定时器插入（按 wake_time 升序, 调用者持有 g_sched_cs）——定义见文件中部调度器区
static void rt_timer_insert(long long* card);

// GC 停车协议
// g_sched_cs 保护活跃数和停车链。主线程初始活跃，worker 仅在执行任务期间计入。
// 定时器只改调度链。阻塞的 OS 线程提前交出栈，连续收集期间可保持停车。
__declspec(dllimport) void WINAPI GetCurrentThreadStackLimits(ULONG_PTR* lo, ULONG_PTR* hi);
extern void* rt_gc_capture(u64* regs);
typedef struct RtGcPause {
    struct RtGcPause* next;
    void* lo;
    void* hi;
    u64 regs[28];
    AtlObj* owner;
    AtlObj* value;
    AtlObj* error;
    GcFrames* frames;
} RtGcPause;

static RtGcPause* g_paused;
static int g_active = 1;
static LONG g_gc_pending;
static CRITICAL_SECTION g_heap_cs;
static CONDITION_VARIABLE g_gc_stopped, g_gc_resume;

static int rt_gc_requested(void) {
    return __atomic_load_n(&g_gc_pending, __ATOMIC_ACQUIRE);
}

static inline __attribute__((always_inline)) void rt_gc_snapshot(RtGcPause* p) {
    long long* card = rt_cur_card();
    p->error = *rt_exc_value_ptr();
    p->frames = rt_frames();
    if (card) {
        p->hi = (u8*)(uintptr_t)card[C_STACK / 8] + ATL_STACK_SIZE;
    } else {
        ULONG_PTR lo, hi;
        GetCurrentThreadStackLimits(&lo, &hi);
        p->hi = (void*)hi;
    }
    p->lo = rt_gc_capture(p->regs);
}

static void rt_gc_inactive_locked(void) {
    if (--g_active == 1 && rt_gc_requested()) WakeConditionVariable(&g_gc_stopped);
}

static inline __attribute__((always_inline)) void rt_gc_pause_locked(
        RtGcPause* p, AtlObj* owner, AtlObj* value) {
    p->owner = owner;
    p->value = value;
    rt_gc_snapshot(p);
    p->next = g_paused;
    g_paused = p;
    rt_gc_inactive_locked();
}

static void rt_gc_resume_locked(RtGcPause* p) {
    while (rt_gc_requested())
        SleepConditionVariableCS(&g_gc_resume, &g_sched_cs, INFINITE);
    RtGcPause** link = &g_paused;
    while (*link != p) link = &(*link)->next;
    *link = p->next;
    ++g_active;
}

static void rt_gc_poll(void) {
    if (!rt_gc_requested()) return;
    EnterCriticalSection(&g_sched_cs);
    if (rt_gc_requested()) {
        RtGcPause p;
        rt_gc_pause_locked(&p, NULL, NULL);
        rt_gc_resume_locked(&p);
    }
    LeaveCriticalSection(&g_sched_cs);
}

// 收集者仅在等待其他线程交出栈期间释放堆锁。已开始的构造可完成负载分配，
// 所有可能发起收集的入口都在持锁后重查请求，先放锁再停车。
static void rt_heap_enter(int can_park) {
    EnterCriticalSection(&g_heap_cs);
    while (can_park && rt_gc_requested()) {
        LeaveCriticalSection(&g_heap_cs);
        rt_gc_poll();
        EnterCriticalSection(&g_heap_cs);
    }
}
static void rt_heap_leave(void) {
    LeaveCriticalSection(&g_heap_cs);
}

static void rt_gc_stw_start(void) {
    EnterCriticalSection(&g_sched_cs);
    __atomic_store_n(&g_gc_pending, 1, __ATOMIC_RELEASE);
    LeaveCriticalSection(&g_heap_cs);
    while (g_active > 1)
        SleepConditionVariableCS(&g_gc_stopped, &g_sched_cs, INFINITE);
    LeaveCriticalSection(&g_sched_cs);
    EnterCriticalSection(&g_heap_cs);
}
static void rt_gc_stw_end(void) {
    EnterCriticalSection(&g_sched_cs);
    __atomic_store_n(&g_gc_pending, 0, __ATOMIC_RELEASE);
    WakeAllConditionVariable(&g_gc_resume);
    if (g_ready_head) WakeAllConditionVariable(&g_ready_cv);
    LeaveCriticalSection(&g_sched_cs);
}

// 栈溢出守卫（与 atl_rt.at 同步）: codegen 每函数入口调用。
// 任务上下文查 card.stack(256KB 任务栈); 非任务查系统线程栈(GetCurrentThreadStackLimits)。
void atl_stack_guard(void) {
    char* slot = rt_cur_slot();
    long long* cur = slot ? (long long*)*(long long*)(slot + 416) : NULL;
    ULONG_PTR lo = 0, hi = 0;
    long long* base;
    if (cur) {
        base = (long long*)*(long long*)((char*)cur + 40);  // card.stack
        base = (long long*)((char*)base + 256);
    } else {
        GetCurrentThreadStackLimits(&lo, &hi);
        base = (long long*)(lo + 512);
    }
    if ((unsigned long long)&base < (unsigned long long)base) {
        const char* msg = "栈溢出: 递归过深或栈帧过大(任务栈 256KB)\n";
        atl_sys_write_stderr((char*)msg, (int)atl_strlen(msg));
        ExitProcess(1);
    }
    rt_gc_poll();
}

AtlObj* atl_sleep_ms(long long ms) {
    if (ms <= 0) return atl_null();
    // M:N: 任务卡上下文 → 挂卡到定时器链表, 到期由 timer 线程唤醒入队（不睡工人线程）
    char* slot = rt_cur_slot();
    long long* cur = slot ? (long long*)*(long long*)(slot + 416) : NULL;
    if (cur) {
        long long wake = (long long)GetTickCount64() + ms;
        EnterCriticalSection(&g_sched_cs);
        cur[C_STATE / 8] = ST_BLOCK;
        cur[C_WKIND / 8] = WK_SLEEP;
        cur[C_WTIME / 8] = wake;
        rt_timer_insert(cur);
        WakeConditionVariable(&g_timer_cv);
        LeaveCriticalSection(&g_sched_cs);
        rt_switch((char*)cur + ATL_CARD_CTX, slot);
        return atl_null();
    }
    RtGcPause p;
    EnterCriticalSection(&g_sched_cs);
    rt_gc_pause_locked(&p, NULL, NULL);
    LeaveCriticalSection(&g_sched_cs);
    atl_sys_sleep(ms);
    EnterCriticalSection(&g_sched_cs);
    rt_gc_resume_locked(&p);
    LeaveCriticalSection(&g_sched_cs);
    return atl_null();
}

// 字符串方法
static size_t utf8_strlen(const char* s) {
    size_t n = 0;
    while (*s) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x80) s += 1;
        else if ((c & 0xE0) == 0xC0) s += 2;
        else if ((c & 0xF0) == 0xE0) s += 3;
        else s += 4;
        n++;
    }
    return n;
}
static size_t utf8_byte_off(const char* s, size_t n) {
    size_t off = 0;
    size_t i = 0;
    while (s[off] && i < n) {
        unsigned char c = (unsigned char)s[off];
        if (c < 0x80) off += 1;
        else if ((c & 0xE0) == 0xC0) off += 2;
        else if ((c & 0xF0) == 0xE0) off += 3;
        else off += 4;
        i++;
    }
    return off;
}
AtlObj* atl_str_len(AtlObj* s) {
    if (!s) return atl_int(0);
    if (s->tag == ATL_STRING) return atl_int((long long)utf8_strlen(s->as.s));
    if (s->tag == ATL_LIST) return atl_int((long long)s->as.list->len);
    return atl_int(0);
}
AtlObj* atl_str_contains(AtlObj* s, AtlObj* sub) {
    if (!s || s->tag != ATL_STRING) return atl_bool(0);
    const char* a = s->as.s;
    const char* b = sub ? atl_to_cstr(sub) : "";
    return atl_bool(atl_strstr(a, b) != NULL);
}
AtlObj* atl_str_sub(AtlObj* s, AtlObj* a, AtlObj* b) {
    if (!s || s->tag != ATL_STRING) return atl_str("");
    const char* str = s->as.s;
    size_t total = utf8_strlen(str);
    long long start = to_int(a);
    long long end = to_int(b);
    if (start < 0) start = 0;
    if (end < 0 || (size_t)end > total) end = total;
    if (start >= end) return atl_str("");
    size_t bstart = utf8_byte_off(str, (size_t)start);
    size_t bend = utf8_byte_off(str, (size_t)end);
    size_t len = bend - bstart;
    char* buf = (char*)atl_malloc(len + 1);
    atl_memcpy(buf, str + bstart, len);
    buf[len] = 0;
    return atl_str_take(buf);
}
AtlObj* atl_str_starts(AtlObj* s, AtlObj* sub) {
    if (!s || s->tag != ATL_STRING) return atl_bool(0);
    const char* a = s->as.s;
    const char* b = sub ? atl_to_cstr(sub) : "";
    size_t la = atl_strlen(a), lb = atl_strlen(b);
    return atl_bool(la >= lb && atl_strncmp(a, b, lb) == 0);
}
AtlObj* atl_str_ends(AtlObj* s, AtlObj* sub) {
    if (!s || s->tag != ATL_STRING) return atl_bool(0);
    const char* a = s->as.s;
    const char* b = sub ? atl_to_cstr(sub) : "";
    size_t la = atl_strlen(a), lb = atl_strlen(b);
    return atl_bool(la >= lb && atl_strcmp(a + la - lb, b) == 0);
}
AtlObj* atl_str_find_count(AtlObj* s, AtlObj* sub) {
    if (!s || s->tag != ATL_STRING) return atl_int(0);
    const char* a = s->as.s;
    const char* b = sub ? atl_to_cstr(sub) : "";
    size_t lb = atl_strlen(b);
    if (lb == 0) return atl_int(0);
    long long count = 0;
    const char* p = a;
    while ((p = atl_strstr(p, b)) != NULL) { count++; p += lb; }
    return atl_int(count);
}
// s.检索行(h) / s.检索(h)（变量名 h 时）- 返回 h 在 s 中首次出现所在的行号（1 起始；未找到返回 -1）
AtlObj* atl_str_find_line(AtlObj* s, AtlObj* h) {
    if (!s || s->tag != ATL_STRING || !s->as.s) return atl_int(-1);
    const char* a = s->as.s;
    const char* b = h ? atl_to_cstr(h) : "";
    const char* p = atl_strstr(a, b);
    if (!p) return atl_int(-1);
    long long line = 1;
    for (const char* q = a; q < p; q++) {
        if (*q == '\n') line++;
    }
    return atl_int(line);
}
AtlObj* atl_str_find_pos(AtlObj* s, AtlObj* h) {
    if (!s || s->tag != ATL_STRING) return atl_int(-1);
    const char* a = s->as.s;
    const char* b = h ? atl_to_cstr(h) : "";
    const char* p = atl_strstr(a, b);
    if (!p) return atl_int(-1);
    size_t n = 0;
    for (const char* q = a; q < p; ) {
        unsigned char c = (unsigned char)*q;
        if (c < 0x80) q += 1;
        else if ((c & 0xE0) == 0xC0) q += 2;
        else if ((c & 0xF0) == 0xE0) q += 3;
        else q += 4;
        n++;
    }
    return atl_int((long long)n);
}

// 检索从(s, ch, from) - 从第 from 个字符起查找 ch 首次出现的位置（找不到返回 -1）
// C 实现：单次调用，避免 at 层逐字符 子字符串/字节 产生海量中间对象
AtlObj* atl_str_find_from(AtlObj* s, AtlObj* ch, AtlObj* from) {
    if (!s || s->tag != ATL_STRING) return atl_int(-1);
    const char* a = s->as.s;
    const char* b = ch ? atl_to_cstr(ch) : "";
    size_t lb = atl_strlen(b);
    if (lb == 0) return atl_int(-1);
    long long start = from ? to_int(from) : 0;
    if (start < 0) start = 0;
    // 按字符（码点）推进到 start，保证与 at 层字符索引一致
    const char* p = a;
    for (long long i = 0; i < start && *p; i++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x80) p += 1;
        else if ((c & 0xE0) == 0xC0) p += 2;
        else if ((c & 0xF0) == 0xE0) p += 3;
        else p += 4;
    }
    const char* hit = atl_strstr(p, b);
    if (!hit) return atl_int(-1);
    // 统计 hit 前字符数（码点）
    long long n = 0;
    for (const char* q = a; q < hit; ) {
        unsigned char c = (unsigned char)*q;
        if (c < 0x80) q += 1;
        else if ((c & 0xE0) == 0xC0) q += 2;
        else if ((c & 0xF0) == 0xE0) q += 3;
        else q += 4;
        n++;
    }
    return atl_int(n);
}

// s.字节(i) - 返回字符串第i个字节的整数值（0-255）
// src_to_chars 等逐字节遍历会对同一字符串反复调用 atl_str_byte，
// 每次 atl_strlen 全串扫描使整体退化为 O(n²)（349KB 源码 → 420 亿次字节扫描）。
// 用 TLS 缓存"上次访问的字符串指针 + 长度"，顺序遍历场景降为 O(1)/次。
typedef struct { const char* str; size_t len; } AtlByteCache;
static DWORD g_byte_cache_tls = TLS_OUT_OF_INDEXES;

static void atl_byte_cache_ensure(void) {
    if (g_byte_cache_tls == TLS_OUT_OF_INDEXES) {
        DWORD idx = TlsAlloc();
        if (idx != TLS_OUT_OF_INDEXES) {
            DWORD prev = (DWORD)__sync_val_compare_and_swap(
                (volatile LONG*)&g_byte_cache_tls, (LONG)TLS_OUT_OF_INDEXES, (LONG)idx);
            if (prev != TLS_OUT_OF_INDEXES) {
                TlsFree(idx);  // 并发下已有他人创建，释放本次分配的
            }
        }
    }
}

AtlObj* atl_str_byte(AtlObj* s, AtlObj* i) {
    if (!s || s->tag != ATL_STRING || !s->as.s) return atl_int(0);
    if (!i) return atl_int(0);
    long long idx = to_int(i);
    const char* str = s->as.s;
    atl_byte_cache_ensure();
    AtlByteCache* cache = (AtlByteCache*)TlsGetValue(g_byte_cache_tls);
    size_t len;
    if (cache && str == cache->str) {
        len = cache->len;
    } else {
        len = atl_strlen(str);
        if (!cache) {
            cache = (AtlByteCache*)atl_malloc(sizeof(AtlByteCache));
            if (cache) TlsSetValue(g_byte_cache_tls, cache);
        }
        if (cache) { cache->str = str; cache->len = len; }
    }
    if (idx < 0 || (size_t)idx >= len) return atl_int(0);
    return atl_int((unsigned char)str[idx]);
}

// s.字节子串(start, end) - 按字节偏移提取子串（O(1) memcpy，不扫描 UTF-8）
AtlObj* atl_str_byte_sub(AtlObj* s, AtlObj* a, AtlObj* b) {
    if (!s || s->tag != ATL_STRING || !s->as.s) return atl_str("");
    const char* str = s->as.s;
    size_t len = atl_strlen(str);
    long long start = to_int(a);
    long long end = to_int(b);
    if (start < 0) start = 0;
    if (end < 0 || (size_t)end > len) end = (long long)len;
    if (start >= end) return atl_str("");
    size_t slen = (size_t)(end - start);
    char* buf = (char*)atl_malloc(slen + 1);
    atl_memcpy(buf, str + start, slen);
    buf[slen] = 0;
    return atl_str_take(buf);
}

// 分割行(asm_text) - 按换行符分割字符串，返回 ATL_LIST（C 实现，避免 Atlanage 循环开销）
AtlObj* atl_str_split_lines(AtlObj* s) {
    AtlObj* list = atl_list_new();
    if (!s || s->tag != ATL_STRING || !s->as.s) return list;
    const char* str = s->as.s;
    size_t len = atl_strlen(str);
    size_t start = 0;
    for (size_t i = 0; i < len; i++) {
        if (str[i] == '\n') {
            size_t slen = i - start;
            char* buf = (char*)atl_malloc(slen + 1);
            atl_memcpy(buf, str + start, slen);
            buf[slen] = 0;
            atl_list_add(list, atl_str_take(buf));
            start = i + 1;
        }
    }
    // 最后一行（无换行符结尾）
    if (start < len) {
        size_t slen = len - start;
        char* buf = (char*)atl_malloc(slen + 1);
        atl_memcpy(buf, str + start, slen);
        buf[slen] = 0;
        atl_list_add(list, atl_str_take(buf));
    }
    return list;
}

// 从内存地址创建字符串（按字节复制）
AtlObj* atl_str_from_mem(AtlObj* addr, AtlObj* len) {
    long long a = to_int(addr);
    long long n = to_int(len);
    if (n <= 0) return atl_str("");
    char* buf = (char*)atl_malloc((size_t)n + 1);
    if (!buf) return atl_str("");
    atl_memcpy(buf, (void*)(intptr_t)a, (size_t)n);
    buf[n] = 0;
    return atl_str_take(buf);
}

// 字符串构建器
static SBuf g_sb; static int g_sb_init = 0;
AtlObj* atl_sb_clear(void) {
    if (!g_sb_init) { sbuf_init(&g_sb); g_sb_init = 1; }
    if (g_sb.data) g_sb.len = 0;
    return atl_null();
}
AtlObj* atl_sb_append(AtlObj* s) {
    if (!g_sb_init) { sbuf_init(&g_sb); g_sb_init = 1; }
    sbuf_puts(&g_sb, atl_to_cstr(s));
    return atl_null();
}
AtlObj* atl_sb_build(void) {
    if (!g_sb_init || !g_sb.data) return atl_str("");
    return atl_str(g_sb.data);
}

// 文件操作
AtlObj* atl_file_create(AtlObj* path) {
    if (!path) return atl_int(0);
    const char* p = atl_to_cstr(path);
    void* h = atl_sys_file_open(p, 1, 1);  // write + create
    if (!h) return atl_int(0);
    return atl_int((long long)(intptr_t)h);  // 返回可写句柄，不关闭
}
AtlObj* atl_file_open(AtlObj* path) {
    if (!path) return atl_int(0);
    const char* p = atl_to_cstr(path);
    void* h = atl_sys_file_open(p, 0, 0);  // read, open existing
    // 同步: CreateFileW 失败返回 -1(INVALID_HANDLE_VALUE), 需一并判失败
    if (!h || h == (void*)(intptr_t)-1) return atl_int(0);
    return atl_int((long long)(intptr_t)h);
}
AtlObj* atl_file_close(AtlObj* handle) {
    void* h = (void*)(intptr_t)to_int(handle);
    if (h) atl_sys_file_close(h);
    return atl_null();
}
AtlObj* atl_file_write(AtlObj* handle, AtlObj* text) {
    void* h = (void*)(intptr_t)to_int(handle);
    if (!h) return atl_null();
    const char* s = atl_to_cstr(text);
    atl_sys_file_write(h, s, atl_strlen(s));
    return atl_null();
}
AtlObj* atl_file_read(AtlObj* path) {
    if (!path) return atl_str("");
    const char* p = atl_to_cstr(path);
    void* h = atl_sys_file_open(p, 0, 0);  // read, open existing
    if (!h) return atl_str("");
    long long sz = atl_sys_file_size(h);
    if (sz <= 0) { atl_sys_file_close(h); return atl_str(""); }
    char* buf = (char*)atl_malloc((size_t)sz + 1);
    size_t r = atl_sys_file_read(h, buf, (size_t)sz);
    buf[r] = 0;
    atl_sys_file_close(h);
    return atl_str_take(buf);
}
// 读取文件指定行范围 [start, end]（1-indexed，含端点）
// end < 0 表示到文件末尾
AtlObj* atl_file_read_lines(AtlObj* path, AtlObj* start, AtlObj* end) {
    if (!path) return atl_str("");
    const char* p = atl_to_cstr(path);
    void* h = atl_sys_file_open(p, 0, 0);
    if (!h) return atl_str("");
    long long sz = atl_sys_file_size(h);
    if (sz <= 0) { atl_sys_file_close(h); return atl_str(""); }
    char* buf = (char*)atl_malloc((size_t)sz + 1);
    size_t r = atl_sys_file_read(h, buf, (size_t)sz);
    buf[r] = 0;
    atl_sys_file_close(h);
    int s = (int)to_int(start);
    int e = (int)to_int(end);
    if (s < 1) s = 1;
    if (e < 0) e = 0x7FFFFFFF;
    SBuf out; sbuf_init(&out);
    int line = 1;
    size_t i = 0;
    while (i < r && line <= e) {
        size_t ls = i;
        while (i < r && buf[i] != '\n') i++;
        if (i < r) i++;
        if (line >= s) { sbuf_putn(&out, buf + ls, i - ls); }
        line++;
    }
    atl_free(buf);
    return atl_str_take(sbuf_done(&out));
}
AtlObj* atl_bin_write(AtlObj* path, AtlObj* offset, AtlObj* bytes) {
    if (!path) return atl_null();
    const char* p = atl_to_cstr(path);
    // 读写方式打开（不存在则创建），保留原内容
    void* h = atl_sys_file_open(p, 1, 1);
    if (!h) return atl_null();
    long long off = to_int(offset);
    if (off > 0) atl_sys_file_seek(h, off, 0 /* FILE_BEGIN */);
    const char* s = atl_to_cstr(bytes);
    atl_sys_file_write(h, s, atl_strlen(s));
    atl_sys_file_close(h);
    return atl_null();
}
AtlObj* atl_bin_read(AtlObj* path, AtlObj* offset, AtlObj* n) {
    if (!path) return atl_str("");
    const char* p = atl_to_cstr(path);
    void* h = atl_sys_file_open(p, 0, 0);
    if (!h) return atl_str("");
    long long off = to_int(offset);
    if (off > 0) atl_sys_file_seek(h, off, 0 /* FILE_BEGIN */);
    long long cnt = to_int(n);
    if (cnt <= 0) cnt = 256;
    char* buf = (char*)atl_malloc((size_t)cnt + 1);
    size_t r = atl_sys_file_read(h, buf, (size_t)cnt);
    buf[r] = 0;
    atl_sys_file_close(h);
    return atl_str_take(buf);
}

// 二进制原始 I/O（供汇编器/链接器使用，不经过字符串转换）
// 从裸内存地址写入 len 字节到文件句柄
AtlObj* atl_write_bytes(AtlObj* handle, AtlObj* addr, AtlObj* len) {
    void* h = (void*)(intptr_t)to_int(handle);
    if (!h) return atl_int(0);
    char* ptr = (char*)(intptr_t)to_int(addr);
    long long n = to_int(len);
    if (!ptr || n <= 0) return atl_int(0);
    size_t written = atl_sys_file_write(h, ptr, (size_t)n);
    return atl_int((long long)written);
}

// 从文件句柄读取 len 字节到裸内存地址
AtlObj* atl_read_bytes(AtlObj* handle, AtlObj* addr, AtlObj* len) {
    void* h = (void*)(intptr_t)to_int(handle);
    if (!h) return atl_int(0);
    char* ptr = (char*)(intptr_t)to_int(addr);
    long long n = to_int(len);
    if (!ptr || n <= 0) return atl_int(0);
    size_t r = atl_sys_file_read(h, ptr, (size_t)n);
    return atl_int((long long)r);
}

// 获取文件句柄对应的文件大小
AtlObj* atl_file_size(AtlObj* handle) {
    void* h = (void*)(intptr_t)to_int(handle);
    if (!h) return atl_int(0);
    return atl_int(atl_sys_file_size(h));
}

// 内存操作
AtlObj* atl_mem_alloc(AtlObj* n) {
    long long sz = to_int(n);
    if (sz <= 0) sz = 1;
    void* p = atl_malloc((size_t)sz);
    return atl_int((long long)(intptr_t)p);
}
AtlObj* atl_mem_free(AtlObj* p) {
    void* ptr = (void*)(intptr_t)to_int(p);
    if (ptr) atl_free(ptr);
    return atl_null();
}
AtlObj* atl_mem_realloc(AtlObj* p, AtlObj* n) {
    void* ptr = (void*)(intptr_t)to_int(p);
    long long sz = to_int(n);
    if (sz <= 0) sz = 1;
    ptr = atl_realloc(ptr, (size_t)sz);
    return atl_int((long long)(intptr_t)ptr);
}
AtlObj* atl_mem_alloc_exec(AtlObj* n) {
    long long sz = to_int(n);
    if (sz <= 0) sz = 1;
    void* p = VirtualAlloc(NULL, (SIZE_T)sz, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    return atl_raw_new(p, (size_t)sz);
}
AtlObj* atl_mem_set_exec(AtlObj* p, AtlObj* n) {
    void* ptr = raw_ptr(p);
    long long sz = to_int(n);
    if (!ptr || sz <= 0) return p ? p : atl_int(0);
    DWORD old;
    VirtualProtect(ptr, (SIZE_T)sz, PAGE_EXECUTE_READWRITE, &old);
    if (p && p->tag == ATL_RAW && p->as.raw) p->as.raw->size = (size_t)sz;
    return p ? p : atl_int((long long)(intptr_t)ptr);
}

// 内存.读字节(地址, 偏移) - 读取裸内存中指定偏移处的字节
AtlObj* atl_mem_readbyte(AtlObj* p, AtlObj* off) {
    if (!p || !off) return atl_int(0);
    unsigned char* ptr = (unsigned char*)raw_ptr(p);
    long long offset = to_int(off);
    if (!ptr || offset < 0) return atl_int(0);
    return atl_int((int)ptr[offset]);
}

// 内存.写字节(地址, 偏移, 值) - 向裸内存指定偏移处写入字节
AtlObj* atl_mem_writebyte(AtlObj* p, AtlObj* off, AtlObj* v) {
    if (!p || !off || !v) return atl_int(0);
    unsigned char* ptr = (unsigned char*)raw_ptr(p);
    long long offset = to_int(off);
    long long val = to_int(v);
    if (!ptr || offset < 0) return atl_int(0);
    ptr[offset] = (unsigned char)(val & 0xFF);
    return atl_int(val & 0xFF);
}

// 内存.执行(地址) - 调用可执行内存中的函数（无参数，返回整数）
AtlObj* atl_mem_exec(AtlObj* p) {
    if (!p) return atl_int(0);
    void* ptr = raw_ptr(p);
    if (!ptr) return atl_int(0);
    long long (*fn)(void) = (long long (*)(void))ptr;
    long long ret = fn();
    return atl_int(ret);
}

// 网络（WinINet HTTP + winsock2 DNS/延时）
static void ws_init(void) {
    static int ws_inited = 0;
    if (!ws_inited) {
        char data[512];  // WSADATA
        WSAStartup(0x0202, data);
        ws_inited = 1;
    }
}

// 解析 http://host[:port][/path] 形式的 URL
static void net_parse_url(const char* url, char* host, int host_cap, int* port, char* path, int path_cap) {
    const char* p = url;
    if (atl_strncmp(p, "http://", 7) == 0) p += 7;
    else if (atl_strncmp(p, "https://", 8) == 0) p += 8;
    int hp = 0;
    while (*p && *p != ':' && *p != '/' && hp < host_cap - 1) host[hp++] = *p++;
    host[hp] = 0;
    *port = INTERNET_DEFAULT_HTTP_PORT;
    if (*p == ':') {
        p++;
        int pp = 0;
        while (*p >= '0' && *p <= '9') { pp = pp * 10 + (*p - '0'); p++; }
        if (pp > 0) *port = pp;
    }
    int dp = 0;
    if (*p == '/') { path[dp++] = '/'; p++; }
    while (*p && dp < path_cap - 1) path[dp++] = *p++;
    path[dp] = 0;
    if (dp == 0) { path[0] = '/'; path[1] = 0; }
}

AtlObj* atl_net_get(AtlObj* url) {
    const char* u = url ? atl_to_cstr(url) : NULL;
    if (!u) return atl_str("");
    void* hInt = InternetOpenA("Atlanage/1.0", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!hInt) return atl_str("");
    void* hUrl = InternetOpenUrlA(hInt, u, NULL, 0, INTERNET_FLAG_RELOAD, NULL);
    if (!hUrl) { InternetCloseHandle(hInt); return atl_str(""); }
    SBuf out; sbuf_init(&out);
    char buf[8192];
    DWORD rd = 0;
    while (InternetReadFile(hUrl, buf, (DWORD)sizeof(buf), &rd) && rd > 0) {
        sbuf_putn(&out, buf, (size_t)rd);
    }
    InternetCloseHandle(hUrl);
    InternetCloseHandle(hInt);
    return atl_str_take(sbuf_done(&out));
}

AtlObj* atl_net_post(AtlObj* url, AtlObj* data) {
    const char* u = url ? atl_to_cstr(url) : NULL;
    const char* d = data ? atl_to_cstr(data) : NULL;
    if (!u || !d) return atl_str("");
    char host[256]; int port = 80; char path[512];
    net_parse_url(u, host, sizeof(host), &port, path, sizeof(path));
    void* hInt = InternetOpenA("Atlanage/1.0", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!hInt) return atl_str("");
    void* hConn = InternetConnectA(hInt, host, (unsigned short)port, NULL, NULL, INTERNET_SERVICE_HTTP, 0, NULL);
    if (!hConn) { InternetCloseHandle(hInt); return atl_str(""); }
    const char* accept_types[2] = { "*/*", NULL };
    void* hReq = HttpOpenRequestA(hConn, "POST", path, "HTTP/1.1", NULL, accept_types, 0, NULL);
    if (!hReq) { InternetCloseHandle(hConn); InternetCloseHandle(hInt); return atl_str(""); }
    char headers[512];
    atl_snprintf(headers, sizeof(headers),
        "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n", (int)atl_strlen(d));
    if (!HttpSendRequestA(hReq, headers, (DWORD)-1L, (void*)d, (DWORD)atl_strlen(d))) {
        InternetCloseHandle(hReq); InternetCloseHandle(hConn); InternetCloseHandle(hInt);
        return atl_str("");
    }
    SBuf out; sbuf_init(&out);
    char buf[8192];
    DWORD rd = 0;
    while (InternetReadFile(hReq, buf, (DWORD)sizeof(buf), &rd) && rd > 0) {
        sbuf_putn(&out, buf, (size_t)rd);
    }
    InternetCloseHandle(hReq);
    InternetCloseHandle(hConn);
    InternetCloseHandle(hInt);
    return atl_str_take(sbuf_done(&out));
}

AtlObj* atl_net_resolve(AtlObj* host) {
    const char* h = host ? atl_to_cstr(host) : NULL;
    if (!h) return atl_str("");
    ws_init();
    HOSTENT* he = gethostbyname(h);
    if (!he || !he->h_addr_list || !he->h_addr_list[0]) return atl_str("");
    uint32_t addr = 0;
    atl_memcpy(&addr, he->h_addr_list[0], 4);
    char* ip = inet_ntoa(addr);
    return atl_str(ip ? ip : "");
}

AtlObj* atl_net_ping(AtlObj* host) {
    const char* h = host ? atl_to_cstr(host) : NULL;
    if (!h) return atl_int(0);
    ws_init();
    HOSTENT* he = gethostbyname(h);
    if (!he || !he->h_addr_list || !he->h_addr_list[0]) return atl_int(0);
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return atl_int(0);
    SOCKADDR_IN addr;
    atl_memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(INTERNET_DEFAULT_HTTP_PORT);
    atl_memcpy(&addr.sin_addr, he->h_addr_list[0], 4);
    long long t0 = atl_sys_millis();
    int rc = connect(s, (SOCKADDR*)&addr, (int)sizeof(addr));
    long long dt = atl_sys_millis() - t0;
    closesocket(s);
    if (rc == SOCKET_ERROR) return atl_int(0);
    return atl_int(dt);
}

// 非阻塞 TCP 连接探测：连接成功返回 1，超时/拒绝返回 0
static int net_try_connect(const char* h, unsigned short port, int timeout_ms) {
    HOSTENT* he = gethostbyname(h);
    if (!he || !he->h_addr_list || !he->h_addr_list[0]) return 0;
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return 0;
    SOCKADDR_IN addr;
    atl_memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    atl_memcpy(&addr.sin_addr, he->h_addr_list[0], 4);
    unsigned long nonblock = 1;
    ioctlsocket(s, FIONBIO, &nonblock);
    int rc = connect(s, (SOCKADDR*)&addr, (int)sizeof(addr));
    if (rc == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS) {
            // 连接进行中：select 等待可写（=连接完成），超时判失败
            fd_set wfds;
            wfds.fd_count = 1;
            wfds.fd_array[0] = s;
            TIMEVAL tv;
            tv.tv_sec = timeout_ms / 1000;
            tv.tv_usec = (timeout_ms % 1000) * 1000;
            rc = select(0, NULL, &wfds, NULL, &tv);
            if (rc <= 0) { closesocket(s); return 0; }
            int soerr = 0;
            int len = sizeof(soerr);
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soerr, &len);
            if (soerr != 0) { closesocket(s); return 0; }
        } else {
            closesocket(s);
            return 0;
        }
    }
    closesocket(s);
    return 1;
}

// 依次探测 80/443 端口（部分网络只放行 HTTPS），任一连上即在线。
AtlObj* atl_net_alive(AtlObj* host) {
    const char* h = host ? atl_to_cstr(host) : "www.baidu.com";
    if (!h || !*h) return atl_bool(0);
    ws_init();
    int alive = net_try_connect(h, 80, 3000);
    if (!alive) alive = net_try_connect(h, 443, 3000);
    return atl_bool(alive);
}

// 多线程（真实 CreateThread）
// 顶层函数符号表：由 codegen 在 __atl_main 启动时通过 atl_func_register 注册
typedef struct { void* addr; const char* name; } AtlFuncEntry;
#define ATL_FUNCTAB_CAP 256
static AtlFuncEntry s_functab[ATL_FUNCTAB_CAP];
static int s_functab_n = 0;

void atl_func_register(const char* name, void* addr) {
    if (!name || !addr || s_functab_n >= ATL_FUNCTAB_CAP) return;
    s_functab[s_functab_n].addr = addr;
    s_functab[s_functab_n].name = name;  // 指向静态字符串字面量
    s_functab_n++;
}

static void* atl_find_func(const char* name) {
    if (!name) return NULL;
    for (int i = 0; i < s_functab_n; i++) {
        if (s_functab[i].name && atl_strcmp(s_functab[i].name, name) == 0)
            return s_functab[i].addr;
    }
    return NULL;
}

// 运行时方法分派表（动态分派：obj.方法(...) 对象类型未知时）
// 由 codegen 在 __atl_main 启动时注册每个类的父类与方法地址
typedef struct { const char* cls; const char* name; void* fn; } AtlMethodEntry;
#define ATL_METHOD_TAB_CAP 2048
static AtlMethodEntry s_method_tab[ATL_METHOD_TAB_CAP];
static int s_method_tab_n = 0;

typedef struct { const char* cls; const char* parent; } AtlClassEntry;
#define ATL_CLASS_TAB_CAP 256
static AtlClassEntry s_class_tab[ATL_CLASS_TAB_CAP];
static int s_class_tab_n = 0;

void atl_class_register(const char* cls, const char* parent) {
    if (!cls || s_class_tab_n >= ATL_CLASS_TAB_CAP) return;
    s_class_tab[s_class_tab_n].cls = cls;
    s_class_tab[s_class_tab_n].parent = parent;
    s_class_tab_n++;
}

void atl_method_register(const char* cls, const char* name, void* fn) {
    if (!cls || !name || !fn || s_method_tab_n >= ATL_METHOD_TAB_CAP) return;
    s_method_tab[s_method_tab_n].cls = cls;
    s_method_tab[s_method_tab_n].name = name;
    s_method_tab[s_method_tab_n].fn = fn;
    s_method_tab_n++;
}

// 沿父类链查找方法
static void* atl_find_method(const char* cls, const char* name) {
    if (!cls || !name) return NULL;
    const char* cur = cls;
    for (int guard = 0; guard < 64 && cur; guard++) {
        for (int i = s_method_tab_n - 1; i >= 0; i--) {
            if (s_method_tab[i].cls && s_method_tab[i].name &&
                atl_strcmp(s_method_tab[i].cls, cur) == 0 &&
                atl_strcmp(s_method_tab[i].name, name) == 0)
                return s_method_tab[i].fn;
        }
        const char* parent = NULL;
        for (int i = 0; i < s_class_tab_n; i++) {
            if (s_class_tab[i].cls && atl_strcmp(s_class_tab[i].cls, cur) == 0) {
                parent = s_class_tab[i].parent;
                break;
            }
        }
        cur = parent;
    }
    return NULL;
}

// 运行时字段分派表（obj.字段 对象类型未知时）
// 字段名表在启动时注册；索引按"父类字段在前、自身字段在后"的合并布局
typedef struct { const char* cls; const char** names; int nfields; } AtlClassFields;
#define ATL_FIELD_TAB_CAP 256
static AtlClassFields s_field_tab[ATL_FIELD_TAB_CAP];
static int s_field_tab_n = 0;

void atl_class_fields_register(const char* cls, const char** names, int nfields) {
    if (!cls || s_field_tab_n >= ATL_FIELD_TAB_CAP) return;
    s_field_tab[s_field_tab_n].cls = cls;
    s_field_tab[s_field_tab_n].names = names;
    s_field_tab[s_field_tab_n].nfields = nfields;
    s_field_tab_n++;
}

static int atl_find_field_idx(const char* cls, const char* name) {
    if (!cls || !name) return -1;
    const char* cur = cls;
    for (int guard = 0; guard < 64 && cur; guard++) {
        for (int i = 0; i < s_field_tab_n; i++) {
            if (!s_field_tab[i].cls || atl_strcmp(s_field_tab[i].cls, cur) != 0) continue;
            for (int j = 0; j < s_field_tab[i].nfields; j++) {
                if (s_field_tab[i].names && s_field_tab[i].names[j] &&
                    atl_strcmp(s_field_tab[i].names[j], name) == 0)
                    return j;
            }
            break;  // 本类没找到 → 沿父类链
        }
        const char* parent = NULL;
        for (int i = 0; i < s_class_tab_n; i++) {
            if (s_class_tab[i].cls && atl_strcmp(s_class_tab[i].cls, cur) == 0) {
                parent = s_class_tab[i].parent;
                break;
            }
        }
        cur = parent;
    }
    return -1;
}

// 布局: [0]=tag(11) [8]=is_success [16]=value [24]=error (32B)
AtlObj* atl_result_new(long long is_success, AtlObj* value, AtlObj* error) {
    AtlObj* o = (AtlObj*)gc_alloc_obj(ATL_RESULT, 32);
    if (!o) return atl_null();
    long long* r = (long long*)(void*)o;
    r[0] = ATL_RESULT;
    r[1] = is_success;
    r[2] = (long long)(intptr_t)value;
    r[3] = (long long)(intptr_t)error;
    return o;
}
AtlObj* atl_result_ok(AtlObj* value) {
    return atl_result_new(1, value, NULL);
}
AtlObj* atl_result_fail(AtlObj* error) {
    return atl_result_new(0, NULL, error);
}

AtlObj* atl_field_get(AtlObj* obj, const char* name) {
    if (!obj) return atl_null();
    // 异常错误对象：错误.信息 → 抛出的内容，错误.行号 → 抛出行号
    if (obj->tag == ATL_ERROR) {
        if (atl_strcmp(name, "信息") == 0) return obj->as.err.msg;
        if (atl_strcmp(name, "行号") == 0) return atl_int(obj->as.err.line);
        return atl_null();
    }
    // 字符串对象：字符串.信息 → 字符串自身
    if (obj->tag == ATL_STRING && atl_strcmp(name, "信息") == 0) return obj;
    if (obj->tag == ATL_RESULT) {
        long long* r = (long long*)(void*)obj;
        if (atl_strcmp(name, "成功") == 0) return atl_bool(r[1] != 0);
        if (atl_strcmp(name, "值") == 0) return (AtlObj*)(intptr_t)r[2];
        if (atl_strcmp(name, "错误") == 0) return (AtlObj*)(intptr_t)r[3];
        return atl_null();
    }
    if (obj->tag != ATL_INSTANCE) return atl_null();
    AtlInstanceData* inst = obj->as.inst;
    if (!inst || !inst->cls_name) return atl_null();
    int idx = atl_find_field_idx(inst->cls_name, name);
    if (idx < 0) {
        atl_fprintf_stderr("运行时错误~ 类 %s 没有字段 %s,欧尼酱的程序在乱摸字段?\n", inst->cls_name, name ? name : "?");
        return atl_null();
    }
    if (idx >= (int)inst->nfields) return atl_null();
    return inst->field_vals[idx];
}

AtlObj* atl_field_set(AtlObj* obj, const char* name, AtlObj* val) {
    if (!obj || obj->tag != ATL_INSTANCE) return atl_null();
    AtlInstanceData* inst = obj->as.inst;
    if (!inst || !inst->cls_name) return atl_null();
    int idx = atl_find_field_idx(inst->cls_name, name);
    if (idx < 0) {
        atl_fprintf_stderr("运行时错误~ 类 %s 没有字段 %s,欧尼酱的程序在乱摸字段?\n", inst->cls_name, name ? name : "?");
        return atl_null();
    }
    if (idx >= (int)inst->nfields) return atl_null();
    gc_write_barrier(obj, val);
    inst->field_vals[idx] = val;
    return val;
}

// 异常处理（介绍2.md：抛出/尝试/捕获/最终）
extern ExcFrame* atl_exc_top;
extern AtlObj*   atl_exc_value_obj;  // 当前异常对象（ATL_ERROR）

// 构造异常对象（atl_throw_prepare 的底层）
static AtlObj* atl_make_error(AtlObj* msg, long long line) {
    AtlObj* o = (AtlObj*)gc_alloc_box(ATL_ERROR, (u64)(uintptr_t)(msg ? msg : atl_null()));
    if (!o) return atl_null();
    o->as.err.line = line;
    return o;
}

// codegen try 入口调用：frame 的 rsp/rip/rbp 已填，运行时只写 prev 并入当前上下文链
void atl_exc_push(ExcFrame* frame) {
    if (!frame) return;
    ExcFrame** top = rt_exc_top_ptr();
    frame->prev = *top;
    *top = frame;
}

// 由 asm atl_throw 调用：构造错误对象存入当前上下文 +576 / 全局并返回
AtlObj* atl_throw_prepare(AtlObj* val, long long line) {
    AtlObj* err = atl_make_error(val, line);
    *rt_exc_value_ptr() = err;
    ExcFrame* handler = *rt_exc_top_ptr();
    if (handler) gc_unwind_frames((u64)(uintptr_t)handler->rbp);
    return err;
}

// 无捕获：打印错误并退出（不返回）
void atl_uncaught_exit(AtlObj* err) {
    if (!err || err->tag != ATL_ERROR) err = atl_make_error(atl_null(), 0);
    const char* msg = (err->as.err.msg && err->as.err.msg->tag == ATL_STRING)
                      ? err->as.err.msg->as.s : "?";
    atl_fprintf_stderr("未捕获的异常~ %s(行 %lld) —— 欧尼酱,异常没人接,程序没了\n", msg, err->as.err.line);
    ExitProcess(1);
}

AtlObj* atl_args_scratch(void) { return atl_list_new(); }
void atl_panic_overflow(void) {
 const char* msg = "[运行时错误] 整数运算溢出(结果超出64 位有符号整数范围)";
 if (*rt_exc_top_ptr() || rt_cur_card()) atl_throw(atl_str(msg),0);
 atl_fprintf_stderr("%s\n", msg);
 ExitProcess(70);
}

// 正常退出 try：弹出当前上下文的异常帧
void atl_exc_pop(void) {
    ExcFrame** top = rt_exc_top_ptr();
    if (*top) *top = (*top)->prev;
}

// 当前异常对象（任务内 +576 / 主线程全局）
AtlObj* atl_exc_value(void) {
    return *rt_exc_value_ptr();
}

// 重抛当前异常（尝试{...}最终{...} 无捕获时，异常路径执行完 finally 后重抛）
void atl_rethrow(void) {
    AtlObj* e = *rt_exc_value_ptr();
    if (e) {
        AtlObj* v = e->as.err.msg;
        long long l = e->as.err.line;
        atl_throw(v, l);
    }
    atl_throw(atl_null(), 0);
}

#define ATL_THREAD_MAX_ARGS 8
typedef struct {
    void* fn;
    AtlObj* args[ATL_THREAD_MAX_ARGS];
    int nargs;
    RtThread thread;
} ThreadJob;

typedef AtlObj* (*AtlFn8)(AtlObj*, AtlObj*, AtlObj*, AtlObj*, AtlObj*, AtlObj*, AtlObj*, AtlObj*);

static DWORD WINAPI thread_entry(void* param) {
    ThreadJob* j = (ThreadJob*)param;
    if (j && j->fn) {
        if (!TlsSetValue(g_tls_slot, &j->thread)) ExitProcess(1);
        // 线程入口运行前已计入 g_active，复制到栈后才能在任意安全点停车。
        AtlObj* volatile a[ATL_THREAD_MAX_ARGS] = {0};
        for (int i = 0; i < j->nargs && i < ATL_THREAD_MAX_ARGS; i++) a[i] = j->args[i];
        ((AtlFn8)j->fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
        gc_release_frames(&j->thread.frames);
        TlsSetValue(g_tls_slot, NULL);
    }
    if (j) atl_free(j);
    EnterCriticalSection(&g_sched_cs);
    rt_gc_inactive_locked();
    LeaveCriticalSection(&g_sched_cs);
    return 0;
}

AtlObj* atl_proc_create(AtlObj* fn, AtlObj* args_list) {
    const char* name = fn ? atl_to_cstr(fn) : NULL;
    void* fnaddr = atl_find_func(name);
    if (!fnaddr) return atl_int(0);
    ThreadJob* j = (ThreadJob*)atl_malloc(sizeof(ThreadJob));
    if (!j) return atl_int(0);
    atl_memset(j, 0, sizeof(*j));
    j->fn = fnaddr;
    if (args_list && args_list->tag == ATL_LIST) {
        AtlListData* L = args_list->as.list;
        int n = (int)L->len;
        if (n > ATL_THREAD_MAX_ARGS) n = ATL_THREAD_MAX_ARGS;
        j->nargs = n;
        for (int i = 0; i < n; i++) j->args[i] = L->items[i];
    }
    DWORD tid = 0;
    EnterCriticalSection(&g_sched_cs);
    ++g_active;
    LeaveCriticalSection(&g_sched_cs);
    HANDLE h = CreateThread(NULL, 0, thread_entry, j, 0, &tid);
    if (!h) {
        EnterCriticalSection(&g_sched_cs);
        rt_gc_inactive_locked();
        LeaveCriticalSection(&g_sched_cs);
        atl_free(j);
        return atl_int(0);
    }
    return atl_int((long long)(intptr_t)h);
}

AtlObj* atl_proc_wait(AtlObj* t) {
    HANDLE h = (HANDLE)(intptr_t)to_int(t);
    if (!h) return atl_null();
    RtGcPause p;
    EnterCriticalSection(&g_sched_cs);
    rt_gc_pause_locked(&p, t, NULL);
    LeaveCriticalSection(&g_sched_cs);
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
    EnterCriticalSection(&g_sched_cs);
    rt_gc_resume_locked(&p);
    LeaveCriticalSection(&g_sched_cs);
    return atl_null();
}

AtlObj* atl_proc_join(AtlObj* t) {
    return atl_proc_wait(t);
}

// M:N 调度器实现（宏/全局/rt_cur_slot/rt_cur_card 定义在文件前部 atl_sleep_ms 前）
// 入就绪队列（调用者持有 g_sched_cs）
static void rt_push_ready(long long* card) {
    // 用旧 Context 恢复同一任务（park-before-yield race）。
    if (card[C_RUNNING / 8]) {
        card[C_WAKE_PENDING / 8] = 1;
        return;
    }
    card[C_WAKE_PENDING / 8] = 0;
    card[C_RNEXT / 8] = 0;
    card[C_WKIND / 8] = 0;
    card[C_STATE / 8] = ST_READY;
    if (g_ready_tail) *(long long**)(g_ready_tail + C_RNEXT / 8) = card;
    else g_ready_head = card;
    g_ready_tail = card;
    WakeConditionVariable(&g_ready_cv);
}
// 非任务等待者用条件变量，不占用任务卡的单向链指针。
// 唤醒等待链全部并清空。内部统一获取 g_sched_cs：
//   - task_complete 调用时已持有 g_sched_cs（Windows CS 可重入）；
//   - channel send/recv 调用时持有 channel CS，锁序固定 channel CS → g_sched_cs。
static void rt_wake_all(long long** phead, long long** ptail) {
    if (!*phead) return;  // No task waiters: no scheduler needed.
    EnterCriticalSection(&g_sched_cs);
    long long* w = *phead;
    *phead = *ptail = NULL;
    while (w) {
        long long* next = (long long*)w[C_WNEXT / 8];
        w[C_WNEXT / 8] = 0;
        rt_push_ready(w);
        w = next;
    }
    LeaveCriticalSection(&g_sched_cs);
}
// 挂到等待链尾（调用者持有保护锁）
static void rt_waiters_append(long long** phead, long long** ptail, long long* card) {
    card[C_WNEXT / 8] = 0;
    if (*ptail) *(long long**)(*ptail + C_WNEXT / 8) = card;
    else *phead = card;
    *ptail = card;
}
// 定时器插入（按 wake_time 升序, 调用者持有 g_sched_cs）
static void rt_timer_insert(long long* card) {
    long long* p = g_timer_head;
    long long* prev = NULL;
    while (p && p[C_WTIME / 8] <= card[C_WTIME / 8]) { prev = p; p = (long long*)p[C_TNEXT / 8]; }
    card[C_TNEXT / 8] = (long long)(intptr_t)p;
    if (prev) *(long long**)(prev + C_TNEXT / 8) = card;
    else g_timer_head = card;
}

// 工人线程: 取就绪任务 → 切换执行 → 任务让出/完成 → 收尾
static DWORD WINAPI worker_loop(void* param) {
    RtThread* slot = (RtThread*)param;
    slot->card = NULL;
    if (!TlsSetValue(g_tls_slot, slot)) ExitProcess(1);
    for (;;) {
        EnterCriticalSection(&g_sched_cs);
        while (!g_ready_head || rt_gc_requested())
            SleepConditionVariableCS(&g_ready_cv, &g_sched_cs, INFINITE);
        ++g_active;
        long long* card = g_ready_head;
        g_ready_head = (long long*)card[C_RNEXT / 8];
        if (!g_ready_head) g_ready_tail = NULL;
        // 出队即进入 RUNNING
        card[C_RNEXT / 8] = 0;
        card[C_STATE / 8] = ST_RUN;
        card[C_RUNNING / 8] = 1;
        // 入口在第一个安全点前搬完并释放 env。以后 rcx 只是普通寄存器。
        card[C_ENV_BYTES / 8] = 0;
        LeaveCriticalSection(&g_sched_cs);
        slot->card = card;
        rt_switch(slot, (char*)card + ATL_CARD_CTX);
        // 此时 Context 已保存：在 g_sched_cs 内清 running，并补发 running 期间的唤醒。
        EnterCriticalSection(&g_sched_cs);
        card[C_RUNNING / 8] = 0;
        if (card[C_WAKE_PENDING / 8]) {
            card[C_WAKE_PENDING / 8] = 0;
            if (card[C_STATE / 8] == ST_BLOCK) rt_push_ready(card);
        }
        // 切回本 worker 后才可摘链。解锁之后其他线程可能立刻恢复甚至回收这张卡。
        void* stack = NULL;
        int heap_stack = 0;
        if (card[C_STATE / 8] == ST_DONE) {
            long long* prev = (long long*)(intptr_t)card[C_GCPREV / 8];
            long long* next = (long long*)(intptr_t)card[C_GCROOT / 8];
            if (prev) prev[C_GCROOT / 8] = (long long)(intptr_t)next;
            else g_task_root_head = next;
            if (next) next[C_GCPREV / 8] = (long long)(intptr_t)prev;
            card[C_GCPREV / 8] = card[C_GCROOT / 8] = 0;
            stack = (void*)(intptr_t)card[C_STACK / 8];
            heap_stack = card[C_STACKKIND / 8] != 0;
            card[C_STACK / 8] = 0;
        }
        slot->card = NULL;
        rt_gc_inactive_locked();
        LeaveCriticalSection(&g_sched_cs);
        if (stack) {
            if (heap_stack) atl_free(stack);
            else VirtualFree(stack, 0, MEM_RELEASE);
        }
    }
}

static DWORD WINAPI timer_loop(void* param) {
    (void)param;
    for (;;) {
        EnterCriticalSection(&g_sched_cs);
        while (!g_timer_head)
            SleepConditionVariableCS(&g_timer_cv, &g_sched_cs, INFINITE);
        long long now = GetTickCount64();
        long long* head = g_timer_head;
        if (head[C_WTIME / 8] <= now) {
            g_timer_head = (long long*)head[C_TNEXT / 8];
            head[C_TNEXT / 8] = 0;
            rt_push_ready(head);
            LeaveCriticalSection(&g_sched_cs);
        } else {
            long long wait = head[C_WTIME / 8] - now;
            if (wait > 60000) wait = 60000;   // 限幅防 spurious 长睡
            SleepConditionVariableCS(&g_timer_cv, &g_sched_cs, (DWORD)wait);
            LeaveCriticalSection(&g_sched_cs);
        }
    }
}

// 任务完成（蹦床 rt_task_done 调用, 在任务栈上执行）
void rt_task_complete(void* cardv) {
    long long* card = (long long*)cardv;
    gc_release_frames((GcFrames*)((u8*)card + C_FRAMES));
    EnterCriticalSection(&g_sched_cs);
    card[C_STATE / 8] = ST_DONE;
    WakeAllConditionVariable(&g_main_cv);
    rt_wake_all((long long**)&card[C_WHD / 8], (long long**)&card[C_WTL / 8]);
    LeaveCriticalSection(&g_sched_cs);
}

// 调度器初始化（atl_runtime_init 尾部调用）
static void atl_sched_init(void) {
    // timeBeginPeriod(1): 系统定时器分辨率 15.6ms → 1ms（与 atl_rt.at 同步）
    timeBeginPeriod(1);
    InitializeCriticalSection(&g_sched_cs);
    InitializeCriticalSection(&g_heap_cs);
    InitializeConditionVariable(&g_gc_stopped);
    InitializeConditionVariable(&g_gc_resume);
    gc_set_mutator_hooks(rt_heap_enter, rt_heap_leave);
    gc_set_stw_hooks(rt_gc_stw_start, rt_gc_stw_end);
    gc_set_frame_source(rt_frames);
    InitializeConditionVariable(&g_ready_cv);
    InitializeConditionVariable(&g_main_cv);
    InitializeConditionVariable(&g_timer_cv);
    g_ready_head = g_ready_tail = NULL;
    g_timer_head = NULL;
    g_tls_slot = TlsAlloc();
    if (g_tls_slot == TLS_OUT_OF_INDEXES) ExitProcess(1);
    g_tls_ready = 1;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int target = (int)si.dwNumberOfProcessors;
    if (target < 1) target = 1;
    if (target > ATL_MAX_WORKERS) target = ATL_MAX_WORKERS;
    HANDLE th = CreateThread(NULL, 0, timer_loop, NULL, 0, NULL);
    if (!th) ExitProcess(1);
    CloseHandle(th);
    int started = 0;
    for (int i = 0; i < target; i++) {
        HANDLE w = CreateThread(NULL, 0, worker_loop, &g_worker_slots[i], 0, NULL);
        if (w) {
            ++started;
            CloseHandle(w);
        }
    }
    if (!started) ExitProcess(1);
}

// 语言级并发: 任务对象 {tag=ATL_TASK, fn, handle, result}
static AtlObj* rt_task_spawn(void* fn, AtlObj** env, size_t env_bytes) {
    if (!fn) goto fail;
    char* m = (char*)gc_alloc_obj(ATL_TASK, ATL_CARD_SIZE);
    if (!m) goto fail;
    long long* card = (long long*)(void*)m;
    card[0] = ATL_TASK;
    card[1] = (long long)(intptr_t)fn;
    card[2] = 0;
    card[3] = 0;
    card[C_STATE / 8] = ST_READY;
    card[C_STACK / 8] = 0;
    card[C_WNEXT / 8] = 0;
    card[C_WKIND / 8] = 0;
    card[C_RNEXT / 8] = 0;
    card[C_WHD / 8] = 0;
    card[C_WTL / 8] = 0;
    card[C_TNEXT / 8] = 0;
    card[C_WTIME / 8] = 0;
    card[C_STACKKIND / 8] = 0;
    card[C_EXCTOP / 8] = 0;          // 任务级异常帧链顶
    card[C_EXCVAL / 8] = 0;
    card[C_EXCUNCAUGHT / 8] = 0;     // 任务级未捕获异常对象(0=正常)
    card[C_RUNNING / 8] = 0;         // 初次 spawn: 未在 worker 上执行
    card[C_WAKE_PENDING / 8] = 0;
    void* stack = VirtualAlloc(NULL, ATL_STACK_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!stack) {
        // x64 HeapAlloc 保证 16 字节对齐，释放时必须传原始指针。
        stack = atl_malloc(ATL_STACK_SIZE);
        if (!stack) { gc_free_obj(m); goto fail; }
        card[C_STACKKIND / 8] = 1;
    }
    card[C_STACK / 8] = (long long)(intptr_t)stack;
    // 栈顶布局（与 atl_ctx.asm 一致）: [top-8]=rt_task_done（任务函数 ret 的返回地址槽）
    // 卡指针不入栈——蹦床从 工人槽.cur_card 获取（TLS→槽）
    char* top = (char*)stack + ATL_STACK_SIZE;
    *(long long**)(top - 8) = (long long*)(intptr_t)rt_task_done;
    // Context: rsp = top-8（≡8 mod 16, 模拟 call 进入保证任务函数帧对齐）, ret = 任务函数
    char* ctx = m + ATL_CARD_CTX;
    atl_memset(ctx, 0, 416);
    *(AtlObj***)(ctx + 16) = env;  // rt_switch 恢复 rcx，任务入口取出捕获值
    card[C_ENV_BYTES / 8] = (long long)env_bytes;
    *(unsigned*)(ctx + 400) = 0x1F80;   // MXCSR 默认值
    *(void**)(ctx + 120) = top - 8;
    *(void**)(ctx + 128) = fn;
    // 完成栈和寄存器初始化后，根链与就绪队列在同一个临界区内发布。
    EnterCriticalSection(&g_sched_cs);
    card[C_GCROOT / 8] = (long long)(intptr_t)g_task_root_head;
    if (g_task_root_head) g_task_root_head[C_GCPREV / 8] = (long long)(intptr_t)card;
    g_task_root_head = card;
    rt_push_ready(card);
    LeaveCriticalSection(&g_sched_cs);
    return (AtlObj*)card;
fail:
    atl_free(env);
    return atl_null();
}
AtlObj* atl_task_spawn(void* fn) {
    return rt_task_spawn(fn, NULL, 0);
}
AtlObj* atl_task_spawn_env(void* fn, AtlObj** env) {
    // 两参数 ABI 的环境由 atl_malloc(cap * 8) 分配，没有额外的长度头。
    if (!env) return atl_null();
    size_t bytes = atl_heap_size(env);
    if (bytes == (size_t)-1 || bytes % sizeof(*env)) {
        atl_free(env);
        return atl_null();
    }
    return rt_task_spawn(fn, env, bytes);
}
AtlObj* atl_task_wait(AtlObj* task) {
    if (!task) return atl_null();
    long long* card = (long long*)(void*)task;
    if (card[0] != ATL_TASK) {
        atl_fprintf_stderr("[task-wait] 等待 任务(): 参数不是任务对象(tag=%lld)——用 异步{...} 造任务\n", card[0]);
        return atl_null();
    }
    long long* cur = rt_cur_card();
    EnterCriticalSection(&g_sched_cs);
    while (card[C_STATE / 8] != ST_DONE) {
        if (cur) {
            cur[C_STATE / 8] = ST_BLOCK;
            cur[C_WKIND / 8] = WK_TASK;
            cur[C_WAITOBJ / 8] = (long long)(intptr_t)task;
            rt_waiters_append((long long**)&card[C_WHD / 8], (long long**)&card[C_WTL / 8], cur);
            LeaveCriticalSection(&g_sched_cs);
            rt_switch((char*)cur + ATL_CARD_CTX, rt_cur_slot());
            EnterCriticalSection(&g_sched_cs);
            cur[C_WAITOBJ / 8] = 0;
        } else {
            RtGcPause p;
            rt_gc_pause_locked(&p, task, NULL);
            SleepConditionVariableCS(&g_main_cv, &g_sched_cs, INFINITE);
            rt_gc_resume_locked(&p);
        }
    }
    AtlObj* res = (AtlObj*)(intptr_t)card[3];
    AtlObj* uncaught = (AtlObj*)(intptr_t)card[C_EXCUNCAUGHT / 8];
    LeaveCriticalSection(&g_sched_cs);
    if (uncaught) {
        // 未捕获异常: 在等待者上下文重抛; 不清 card+584, 多等待者都可重复看到
        *rt_exc_value_ptr() = uncaught;
        atl_rethrow();
    }
    return res;
}

// 道() 通道: 有界队列(16) + CRITICAL_SECTION + 条件变量（M:N 任务化, 272B）
// 布局与 atl_rt.at 一致: [0]=tag [8..72)=CS [72]=not_empty [80]=not_full
//       [88..216)=buf[16] [216]=head [224]=tail [232]=count
//       [240]=recv_waiters_head [248]=recv_waiters_tail [256]=send_waiters_head [264]=send_waiters_tail
#define ATL_CHAN_CAP 16
#define ATL_CHAN_SIZE 272
AtlObj* atl_chan_new(void) {
    char* m = (char*)gc_alloc_obj(ATL_CHAN, ATL_CHAN_SIZE);
    if (!m) return atl_null();
    long long* t = (long long*)(void*)m;
    t[0] = ATL_CHAN;
    InitializeCriticalSection(m + 8);
    InitializeConditionVariable(m + 72);
    InitializeConditionVariable(m + 80);
    t[27] = 0;  // head
    t[28] = 0;  // tail
    t[29] = 0;  // count
    t[30] = 0;  // recv_waiters_head
    t[31] = 0;  // recv_waiters_tail
    t[32] = 0;  // send_waiters_head
    t[33] = 0;  // send_waiters_tail
    return (AtlObj*)m;
}
// 持有通道锁进入和返回。任务可在不同 worker 恢复，每次让出都重新取 TLS。
// 非任务线程在释放通道锁之前发布栈；被唤醒后先放通道锁再等 GC，最后重查谓词。
static void rt_chan_wait(AtlObj* chan, AtlObj* value, int sending) {
    char* m = (char*)chan;
    void* cs = m + 8;
    long long* cur = rt_cur_card();
    if (cur) {
        int head = sending ? CHAN_SEND_WHD : CHAN_RECV_WHD;
        int tail = sending ? CHAN_SEND_WTL : CHAN_RECV_WTL;
        cur[C_STATE / 8] = ST_BLOCK;
        cur[C_WKIND / 8] = sending ? WK_CHANS : WK_CHANR;
        cur[C_WAITOBJ / 8] = (long long)(intptr_t)chan;
        cur[C_WAITVAL / 8] = (long long)(intptr_t)value;
        rt_waiters_append((long long**)(m + head), (long long**)(m + tail), cur);
        LeaveCriticalSection(cs);
        rt_switch((char*)cur + ATL_CARD_CTX, rt_cur_slot());
        cur[C_WAITOBJ / 8] = cur[C_WAITVAL / 8] = 0;
    } else {
        RtGcPause p;
        EnterCriticalSection(&g_sched_cs);
        rt_gc_pause_locked(&p, chan, value);
        LeaveCriticalSection(&g_sched_cs);
        SleepConditionVariableCS(m + (sending ? 80 : 72), cs, INFINITE);
        LeaveCriticalSection(cs);
        EnterCriticalSection(&g_sched_cs);
        rt_gc_resume_locked(&p);
        LeaveCriticalSection(&g_sched_cs);
    }
    EnterCriticalSection(cs);
}

AtlObj* atl_chan_send(AtlObj* chan, AtlObj* val) {
    if (!chan || chan->tag != ATL_CHAN) return atl_null();
    rt_gc_poll();
    char* m = (char*)chan;
    long long* t = (long long*)(void*)m;
    void* cs = m + 8;
    void* not_empty = m + 72;
    EnterCriticalSection(cs);
    while (t[29] >= ATL_CHAN_CAP) rt_chan_wait(chan, val, 1);
    ((long long*)(m + 88))[t[28]] = (long long)(intptr_t)val;  // buf[tail]=val
    t[28] = (t[28] + 1) & (ATL_CHAN_CAP - 1);
    t[29]++;
    // 唤醒 recv 等待者（任务卡链表 + 主线程 CV 双轨）
    rt_wake_all((long long**)(m + CHAN_RECV_WHD), (long long**)(m + CHAN_RECV_WTL));
    WakeConditionVariable(not_empty);
    LeaveCriticalSection(cs);
    return val;
}
AtlObj* atl_chan_recv(AtlObj* chan) {
    if (!chan || chan->tag != ATL_CHAN) return atl_null();
    rt_gc_poll();
    char* m = (char*)chan;
    long long* t = (long long*)(void*)m;
    void* cs = m + 8;
    void* not_full = m + 80;
    EnterCriticalSection(cs);
    while (t[29] <= 0) rt_chan_wait(chan, NULL, 0);
    AtlObj* v = (AtlObj*)(intptr_t)((long long*)(m + 88))[t[27]];  // v=buf[head]
    t[27] = (t[27] + 1) & (ATL_CHAN_CAP - 1);
    t[29]--;
    // 唤醒 send 等待者（任务卡链表 + 主线程 CV 双轨）
    rt_wake_all((long long**)(m + CHAN_SEND_WHD), (long long**)(m + CHAN_SEND_WTL));
    WakeConditionVariable(not_full);
    LeaveCriticalSection(cs);
    return v;
}

// 同步互斥锁
#define ATL_CS_SIZE 64
AtlObj* atl_sync_lock_create(void) {
    void* cs = atl_malloc(ATL_CS_SIZE);
    if (!cs) return atl_int(0);
    atl_memset(cs, 0, ATL_CS_SIZE);
    InitializeCriticalSection(cs);
    return atl_int((long long)(intptr_t)cs);
}
AtlObj* atl_sync_lock(AtlObj* m) {
    void* cs = (void*)(intptr_t)to_int(m);
    if (cs && !TryEnterCriticalSection(cs)) {
        RtGcPause p;
        EnterCriticalSection(&g_sched_cs);
        rt_gc_pause_locked(&p, m, NULL);
        LeaveCriticalSection(&g_sched_cs);
        EnterCriticalSection(cs);
        EnterCriticalSection(&g_sched_cs);
        rt_gc_resume_locked(&p);
        LeaveCriticalSection(&g_sched_cs);
    }
    return atl_null();
}
AtlObj* atl_sync_unlock(AtlObj* m) {
    void* cs = (void*)(intptr_t)to_int(m);
    if (cs) LeaveCriticalSection(cs);
    return atl_null();
}

// 64 位原子加减（避免依赖 kernel32 的 InterlockedIncrement64 导入符号）
static long long atl_atomic_inc64(long long volatile* p) {
    __asm__ __volatile__("lock incq %0" : "+m"(*p) : : "memory");
    return *p;
}
static long long atl_atomic_dec64(long long volatile* p) {
    __asm__ __volatile__("lock decq %0" : "+m"(*p) : : "memory");
    return *p;
}

// 原子操作（对变量槽做 64 位互锁）
// codegen 传入的是变量槽的地址（装箱为整数）。全局变量槽保存的是装箱的 AtlObj*。
AtlObj* atl_atomic_inc(AtlObj* p) {
    long long addr = to_int(p);
    if (!addr) return atl_null();
    AtlObj** slot = (AtlObj**)(intptr_t)addr;
    if (!slot || !*slot) return atl_null();
    AtlObj* obj = *slot;
    if (obj->tag == ATL_INT || obj->tag == ATL_BOOL) {
        // 0/1 可能是静态单例(__atl_int_0/1)——复制为新盒写回槽, 防污染共享单例
        if (obj->as.i == 0 || obj->as.i == 1) {
            obj = atl_int(obj->as.i);
            *slot = obj;
        }
        atl_atomic_inc64((long long volatile*)&obj->as.i);
        return atl_int(obj->as.i);
    }
    return obj;
}
AtlObj* atl_atomic_dec(AtlObj* p) {
    long long addr = to_int(p);
    if (!addr) return atl_null();
    AtlObj** slot = (AtlObj**)(intptr_t)addr;
    if (!slot || !*slot) return atl_null();
    AtlObj* obj = *slot;
    if (obj->tag == ATL_INT || obj->tag == ATL_BOOL) {
        // 0/1 可能是静态单例——复制为新盒写回槽, 防污染共享单例
        if (obj->as.i == 0 || obj->as.i == 1) {
            obj = atl_int(obj->as.i);
            *slot = obj;
        }
        atl_atomic_dec64((long long volatile*)&obj->as.i);
        return atl_int(obj->as.i);
    }
    return obj;
}
AtlObj* atl_thread_id(void) { return atl_int((long long)GetCurrentThreadId()); }

// 系统
typedef struct {
    DWORD cb;
    char* lpReserved;
    char* lpDesktop;
    char* lpTitle;
    DWORD dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars;
    DWORD dwFillAttribute, dwFlags;
    WORD  wShowWindow, cbReserved2;
    char* lpReserved2;
    HANDLE hStdInput, hStdOutput, hStdError;
} ATL_STARTUPINFOA;
typedef struct { HANDLE hProcess, hThread; DWORD dwProcessId, dwThreadId; } ATL_PROCESS_INFORMATION;

AtlObj* atl_sys_exec(AtlObj* cmd) {
    const char* c = cmd ? atl_to_cstr(cmd) : NULL;
    if (!c) return atl_str("");
    char* cmdline = (char*)atl_malloc(atl_strlen(c) + 16);
    atl_strcpy(cmdline, "cmd /c ");
    atl_strcat(cmdline, c);
    // UTF-8 → UTF-16: AT 字符串为 UTF-8, CreateProcessA 按 ANSI 代码页解释 → 中文命令乱码
    unsigned short* wcmd = utf8_to_wstr(cmdline);
    HANDLE hRead = NULL, hWrite = NULL;
    if (!CreatePipe(&hRead, &hWrite, NULL, 0)) { atl_free(wcmd); atl_free(cmdline); return atl_str(""); }
    SetHandleInformation(hWrite, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    ATL_STARTUPINFOA si;
    ATL_PROCESS_INFORMATION pi;
    atl_memset(&si, 0, sizeof(si));
    atl_memset(&pi, 0, sizeof(pi));
    si.cb = (DWORD)sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.hStdInput = NULL;
    BOOL ok = wcmd ? CreateProcessW(NULL, wcmd, NULL, NULL, 1, 0, NULL, NULL, &si, &pi)
                   : CreateProcessA(NULL, cmdline, NULL, NULL, 1, 0, NULL, NULL, &si, &pi);
    if (!ok) {
        DWORD err = GetLastError();   // 须在 CloseHandle 之前取
        atl_fprintf_stderr("atlanage: 系统.执行失败: 错误码 %d\n", (int)err);
        CloseHandle(hRead); CloseHandle(hWrite);
        atl_free(wcmd); atl_free(cmdline);
        return atl_str("");
    }
    atl_free(wcmd);
    CloseHandle(hWrite);
    CloseHandle(pi.hThread);
    SBuf out; sbuf_init(&out);
    char buf[4096];
    DWORD rd = 0;
    while (ReadFile(hRead, buf, (DWORD)sizeof(buf), &rd, NULL) && rd > 0) {
        sbuf_putn(&out, buf, (size_t)rd);
    }
    WaitForSingleObject(pi.hProcess, 30000);
    CloseHandle(pi.hProcess);
    CloseHandle(hRead);
    atl_free(cmdline);
    return atl_str_take(sbuf_done(&out));
}

// 系统.切换目录 / 系统.获取目录
AtlObj* atl_chdir(AtlObj* path) {
    const char* p = path ? atl_to_cstr(path) : NULL;
    if (!p) return atl_bool(0);
    unsigned short* wp = utf8_to_wstr(p);   // UTF-8 → UTF-16(对齐 CreateFileW 模式)
    if (!wp) return atl_bool(0);
    BOOL ok = SetCurrentDirectoryW(wp);
    atl_free(wp);
    return atl_bool(ok);
}
AtlObj* atl_getcwd(void) {
    DWORD wlen = GetCurrentDirectoryW(0, NULL);
    if (wlen <= 0) return atl_str("");
    unsigned short* wbuf = (unsigned short*)atl_alloc((wlen + 1) * 2);
    if (!wbuf) return atl_str("");
    if (!GetCurrentDirectoryW(wlen, wbuf)) { atl_free(wbuf); return atl_str(""); }
    char* u8 = wstr_to_utf8(wbuf);          // UTF-16 → UTF-8(AT 字符串编码)
    atl_free(wbuf);
    if (!u8) return atl_str("");
    return atl_str_take(u8);
}
AtlObj* atl_mkdir(AtlObj* path) {
    const char* p = path ? atl_to_cstr(path) : NULL;
    if (!p) return atl_bool(0);
    unsigned short* wp = utf8_to_wstr(p);   // UTF-8 → UTF-16(对齐 CreateFileW 模式)
    if (!wp) return atl_bool(0);
    BOOL ok = CreateDirectoryW(wp, NULL);
    atl_free(wp);
    return atl_bool(ok);
}

// 文件.遍历目录 / 文件.删除 / 文件.删除目录（包管理基础设施）

static unsigned short* make_find_pattern(const char* p) {
    size_t plen = atl_strlen(p);
    char* pat = (char*)atl_alloc(plen + 3);
    if (!pat) return NULL;
    atl_memcpy(pat, p, plen);
    pat[plen] = '\\'; pat[plen + 1] = '*'; pat[plen + 2] = 0;
    unsigned short* wp = utf8_to_wstr(pat);
    atl_free(pat);
    return wp;
}

// cFileName 为 "." 或 ".." ?
static int is_dot_entry(const unsigned short* name) {
    if (name[0] != (unsigned short)'.') return 0;
    if (name[1] == 0) return 1;
    return (name[1] == (unsigned short)'.' && name[2] == 0);
}

AtlObj* atl_dir_list(AtlObj* path) {
    const char* p = path ? atl_to_cstr(path) : NULL;
    if (!p) return atl_list_new();
    unsigned short* wp = make_find_pattern(p);
    if (!wp) return atl_list_new();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wp, &fd);
    atl_free(wp);
    AtlObj* list = atl_list_new();
    if (h == INVALID_HANDLE_VALUE) return list;   // 目录不存在/空 → 空表
    do {
        if (is_dot_entry(fd.cFileName)) continue;
        char* u8 = wstr_to_utf8(fd.cFileName);    // UTF-16 条目名 → UTF-8
        if (u8) atl_list_add(list, atl_str_take(u8));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return list;
}

AtlObj* atl_file_delete(AtlObj* path) {
    const char* p = path ? atl_to_cstr(path) : NULL;
    if (!p) return atl_bool(0);
    unsigned short* wp = utf8_to_wstr(p);
    if (!wp) return atl_bool(0);
    BOOL ok = DeleteFileW(wp);
    atl_free(wp);
    return atl_bool(ok);
}

// 递归删除目录: 子目录递归 + 文件 DeleteFileW → RemoveDirectoryW 自身
static BOOL dir_delete_rec(const char* p) {
    unsigned short* wp = make_find_pattern(p);
    if (!wp) return 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wp, &fd);
    atl_free(wp);
    if (h == INVALID_HANDLE_VALUE) return 0;
    size_t plen = atl_strlen(p);
    BOOL ok = 1;
    do {
        if (is_dot_entry(fd.cFileName)) continue;
        char* u8 = wstr_to_utf8(fd.cFileName);
        if (!u8) { ok = 0; continue; }
        size_t nlen = atl_strlen(u8);
        char* child = (char*)atl_alloc(plen + 1 + nlen + 1);
        atl_memcpy(child, p, plen);
        child[plen] = '\\';
        atl_memcpy(child + plen + 1, u8, nlen);
        child[plen + 1 + nlen] = 0;
        atl_free(u8);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!dir_delete_rec(child)) ok = 0;
        } else {
            unsigned short* cw = utf8_to_wstr(child);
            if (!cw || !DeleteFileW(cw)) ok = 0;
            if (cw) atl_free(cw);
        }
        atl_free(child);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    unsigned short* wself = utf8_to_wstr(p);
    if (!wself) return 0;
    if (!RemoveDirectoryW(wself)) ok = 0;
    atl_free(wself);
    return ok;
}
AtlObj* atl_dir_delete(AtlObj* path) {
    const char* p = path ? atl_to_cstr(path) : NULL;
    if (!p) return atl_bool(0);
    return atl_bool(dir_delete_rec(p));
}

// 文件.读入内存 / 文件.写入内存（zip 等二进制——AT 字符串无长度字段, 不经字符串）
AtlObj* atl_file_load_mem(AtlObj* path) {
    const char* p = path ? atl_to_cstr(path) : NULL;
    if (!p) return atl_int(0);
    void* h = atl_sys_file_open(p, 0, 0);
    if (!h || h == (void*)(intptr_t)-1) return atl_int(0);
    long long sz = atl_sys_file_size(h);
    if (sz <= 0) { atl_sys_file_close(h); return atl_int(0); }
    char* buf = (char*)atl_malloc((size_t)sz + 1);
    if (!buf) { atl_sys_file_close(h); return atl_int(0); }
    size_t total = 0;
    while (total < (size_t)sz) {                 // ReadFile 可能短读 → 循环读满
        size_t r = atl_sys_file_read(h, buf + total, (size_t)sz - total);
        if (r == 0) break;
        total += r;
    }
    atl_sys_file_close(h);
    if (total != (size_t)sz) { atl_free(buf); return atl_int(0); }
    buf[sz] = 0;
    return atl_int((long long)(intptr_t)buf);    // 返回裸地址; 长度用 文件大小 取
}
AtlObj* atl_file_save_mem(AtlObj* path, AtlObj* offset, AtlObj* addr, AtlObj* len) {
    const char* p = path ? atl_to_cstr(path) : NULL;
    if (!p) return atl_bool(0);
    void* h = atl_sys_file_open(p, 1, 1);        // 写+创建
    if (!h || h == (void*)(intptr_t)-1) return atl_bool(0);
    long long off = to_int(offset);
    if (off > 0) atl_sys_file_seek(h, off, 0);
    long long n = to_int(len);
    if (n < 0) n = 0;
    const char* a = (const char*)(intptr_t)to_int(addr);
    size_t w = atl_sys_file_write(h, a, (size_t)n);
    atl_sys_file_close(h);
    return atl_bool(w == (size_t)n);
}

// 网络.获取文件（流式下载直接落盘, 不经字符串——zip 含 NUL, 文本路径会截断）
AtlObj* atl_net_get_file(AtlObj* url, AtlObj* path) {
    const char* u = url ? atl_to_cstr(url) : NULL;
    const char* p = path ? atl_to_cstr(path) : NULL;
    if (!u || !p) return atl_bool(0);
    void* hInt = InternetOpenA("Atlanage/1.0", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!hInt) return atl_bool(0);
    void* hUrl = InternetOpenUrlA(hInt, u, NULL, 0, INTERNET_FLAG_RELOAD, NULL);
    if (!hUrl) { InternetCloseHandle(hInt); return atl_bool(0); }
    void* h = atl_sys_file_open(p, 1, 1);
    if (!h || h == (void*)(intptr_t)-1) { InternetCloseHandle(hUrl); InternetCloseHandle(hInt); return atl_bool(0); }
    char buf[8192];
    DWORD rd = 0;
    BOOL ok = 1;
    while (InternetReadFile(hUrl, buf, (DWORD)sizeof(buf), &rd) && rd > 0) {
        if (atl_sys_file_write(h, buf, (size_t)rd) != (size_t)rd) { ok = 0; break; }
    }
    atl_sys_file_close(h);
    InternetCloseHandle(hUrl);
    InternetCloseHandle(hInt);
    return atl_bool(ok);
}

AtlObj* atl_sys_getfn(AtlObj* dll, AtlObj* name) {
    const char* dn = dll ? atl_to_cstr(dll) : NULL;
    const char* fn = name ? atl_to_cstr(name) : NULL;
    if (!dn || !fn) return atl_int(0);
    HMODULE h = LoadLibraryA(dn);
    if (!h) return atl_int(0);
    void* p = GetProcAddress(h, fn);
    return atl_int((long long)(intptr_t)p);
}

// FFI 蹦床：微软 x64 调用约定调用任意函数指针
__attribute__((weak))
long long atl_ffi_call(void* fn, long long a1, long long a2, long long a3,
                       long long a4, long long a5, long long a6) {
    long long ret;
    __asm__ __volatile__(
        "push %%rbx\n"
        "sub $64, %%rsp\n"               // 32 shadow + 16 栈参数 + 16 对齐（入口 rsp%16=8，push 后=0，再 sub 64 保持 0）
        "mov %[a5], 32(%%rsp)\n"
        "mov %[a6], 40(%%rsp)\n"
        "mov %[a4], %%r9\n"
        "mov %[a3], %%r8\n"
        "mov %[a2], %%rdx\n"
        "mov %[a1], %%rcx\n"
        "call *%%rbx\n"
        "add $64, %%rsp\n"
        "pop %%rbx\n"
        : "=a"(ret)
        : [fn]"r"(fn), [a1]"r"(a1), [a2]"r"(a2), [a3]"r"(a3), [a4]"r"(a4), [a5]"r"(a5), [a6]"r"(a6)
        : "rcx", "rdx", "r8", "r9", "r10", "r11", "memory"
    );
    return ret;
}

AtlObj* atl_sys_call(AtlObj* fn, AtlObj* a1, AtlObj* a2, AtlObj* a3,
                     AtlObj* a4, AtlObj* a5, AtlObj* a6) {
    void* f = raw_ptr(fn);
    if (!f) return atl_int(0);
    AtlObj* a[6] = { a1, a2, a3, a4, a5, a6 };
    long long v[6] = {0};
    for (int i = 0; i < 6; i++) {
        if (!a[i]) v[i] = 0;
        else if (a[i]->tag == ATL_STRING) v[i] = (long long)(intptr_t)a[i]->as.s;
        else v[i] = to_int(a[i]);
    }
    long long r = atl_ffi_call(f, v[0], v[1], v[2], v[3], v[4], v[5]);
    return atl_int(r);
}

// JSON 解析/序列化
// 解析器：支持对象/数组/字符串/数字/布尔/空，递归下降
typedef struct { const char* p; const char* end; } JsonCtx;

static void json_skip_ws(JsonCtx* j) {
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r')) j->p++;
}
static AtlObj* json_value(JsonCtx* j);

static AtlObj* json_string(JsonCtx* j) {
    // 已处于 '"'
    j->p++;
    SBuf out; sbuf_init(&out);
    while (j->p < j->end && *j->p != '"') {
        char ch = *j->p;
        if (ch == '\\') {
            j->p++;
            if (j->p >= j->end) break;
            char e = *j->p;
            switch (e) {
                case 'n': sbuf_putc(&out, '\n'); break;
                case 't': sbuf_putc(&out, '\t'); break;
                case 'r': sbuf_putc(&out, '\r'); break;
                case 'b': sbuf_putc(&out, '\b'); break;
                case 'f': sbuf_putc(&out, '\f'); break;
                case '/': sbuf_putc(&out, '/'); break;
                case '"': sbuf_putc(&out, '"'); break;
                case '\\': sbuf_putc(&out, '\\'); break;
                case 'u': {
                    j->p++;
                    // 简化的 unicode 转义：按 UTF-8 输出码点
                    uint32_t cp = 0;
                    for (int i = 0; i < 4 && j->p < j->end; i++) {
                        char h = *j->p;
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= (uint32_t)(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= (uint32_t)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= (uint32_t)(h - 'A' + 10);
                        j->p++;
                    }
                    if (cp < 0x80) sbuf_putc(&out, (char)cp);
                    else if (cp < 0x800) {
                        sbuf_putc(&out, (char)(0xC0 | (cp >> 6)));
                        sbuf_putc(&out, (char)(0x80 | (cp & 0x3F)));
                    } else {
                        sbuf_putc(&out, (char)(0xE0 | (cp >> 12)));
                        sbuf_putc(&out, (char)(0x80 | ((cp >> 6) & 0x3F)));
                        sbuf_putc(&out, (char)(0x80 | (cp & 0x3F)));
                    }
                    continue;
                }
                default: sbuf_putc(&out, e); break;
            }
            j->p++;
        } else {
            sbuf_putc(&out, ch);
            j->p++;
        }
    }
    if (j->p < j->end) j->p++;  // 消费结尾引号
    return atl_str_take(sbuf_done(&out));
}

static AtlObj* json_number(JsonCtx* j) {
    char buf[64];
    int n = 0;
    int is_float = 0;
    while (j->p < j->end && n < 63) {
        char ch = *j->p;
        if ((ch >= '0' && ch <= '9') || ch == '-' || ch == '+' || ch == 'e' || ch == 'E' || ch == '.') {
            if (ch == '.' || ch == 'e' || ch == 'E') is_float = 1;
            buf[n++] = ch;
            j->p++;
        } else break;
    }
    buf[n] = 0;
    if (is_float) return atl_float(atl_atof(buf));
    return atl_int(atl_atoll(buf));
}

static AtlObj* json_object(JsonCtx* j) {
    // 已处于 '{'
    j->p++;
    AtlObj* obj = atl_list_new();
    json_skip_ws(j);
    if (j->p < j->end && *j->p == '}') { j->p++; return obj; }
    while (j->p < j->end) {
        json_skip_ws(j);
        AtlObj* key = json_string(j);
        json_skip_ws(j);
        if (j->p < j->end && *j->p == ':') j->p++;
        json_skip_ws(j);
        AtlObj* val = json_value(j);
        atl_list_set(obj, key, val);
        json_skip_ws(j);
        if (j->p < j->end && *j->p == ',') { j->p++; continue; }
        if (j->p < j->end && *j->p == '}') { j->p++; break; }
        break;
    }
    return obj;
}

static AtlObj* json_array(JsonCtx* j) {
    // 已处于 '['
    j->p++;
    AtlObj* arr = atl_list_new();
    json_skip_ws(j);
    if (j->p < j->end && *j->p == ']') { j->p++; return arr; }
    while (j->p < j->end) {
        json_skip_ws(j);
        AtlObj* val = json_value(j);
        atl_list_add(arr, val);
        json_skip_ws(j);
        if (j->p < j->end && *j->p == ',') { j->p++; continue; }
        if (j->p < j->end && *j->p == ']') { j->p++; break; }
        break;
    }
    return arr;
}

static AtlObj* json_value(JsonCtx* j) {
    json_skip_ws(j);
    if (j->p >= j->end) return atl_null();
    char ch = *j->p;
    if (ch == '{') return json_object(j);
    if (ch == '[') return json_array(j);
    if (ch == '"') return json_string(j);
    if (ch == 't' && j->end - j->p >= 4 && atl_strncmp(j->p, "true", 4) == 0) { j->p += 4; return atl_bool(1); }
    if (ch == 'f' && j->end - j->p >= 5 && atl_strncmp(j->p, "false", 5) == 0) { j->p += 5; return atl_bool(0); }
    if (ch == 'n' && j->end - j->p >= 4 && atl_strncmp(j->p, "null", 4) == 0) { j->p += 4; return atl_null(); }
    return json_number(j);
}

AtlObj* atl_json_parse(AtlObj* s) {
    const char* str = s ? atl_to_cstr(s) : NULL;
    if (!str) return atl_null();
    JsonCtx j;
    j.p = str;
    j.end = str + atl_strlen(str);
    return json_value(&j);
}

static void json_escape_str(SBuf* out, const char* s) {
    sbuf_putc(out, '"');
    for (const char* p = s; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        switch (ch) {
            case '"': sbuf_puts(out, "\\\""); break;
            case '\\': sbuf_puts(out, "\\\\"); break;
            case '\n': sbuf_puts(out, "\\n"); break;
            case '\t': sbuf_puts(out, "\\t"); break;
            case '\r': sbuf_puts(out, "\\r"); break;
            default:
                if (ch < 0x20) sbuf_printf(out, "\\u%04x", ch);
                else sbuf_putc(out, (char)ch);
                break;
        }
    }
    sbuf_putc(out, '"');
}

static void json_serialize_value(SBuf* out, AtlObj* v) {
    if (!v) { sbuf_puts(out, "null"); return; }
    switch (v->tag) {
        case ATL_NULL: sbuf_puts(out, "null"); break;
        case ATL_BOOL: sbuf_puts(out, v->as.i ? "true" : "false"); break;
        case ATL_INT:  sbuf_printf(out, "%lld", v->as.i); break;
        case ATL_FLOAT: sbuf_printf(out, "%g", v->as.f); break;
        case ATL_STRING: json_escape_str(out, v->as.s ? v->as.s : ""); break;
        case ATL_LIST: {
            AtlListData* L = v->as.list;
            // 判断是对象（含字符串键）还是数组
            int is_obj = 0;
            for (size_t i = 0; i < L->len; i++) {
                AtlObj* it = L->items[i];
                if (it && it->tag == ATL_LIST && it->as.list->len == 2 &&
                    it->as.list->items[0] && it->as.list->items[0]->tag == ATL_STRING) {
                    is_obj = 1; break;
                }
            }
            if (is_obj) {
                sbuf_putc(out, '{');
                int first = 1;
                for (size_t i = 0; i < L->len; i++) {
                    AtlObj* it = L->items[i];
                    if (!it || it->tag != ATL_LIST || it->as.list->len != 2) continue;
                    AtlObj* k = it->as.list->items[0];
                    if (!k || k->tag != ATL_STRING) continue;
                    if (!first) sbuf_putc(out, ',');
                    first = 0;
                    json_escape_str(out, k->as.s);
                    sbuf_putc(out, ':');
                    json_serialize_value(out, it->as.list->items[1]);
                }
                sbuf_putc(out, '}');
            } else {
                sbuf_putc(out, '[');
                for (size_t i = 0; i < L->len; i++) {
                    if (i) sbuf_putc(out, ',');
                    json_serialize_value(out, L->items[i]);
                }
                sbuf_putc(out, ']');
            }
            break;
        }
        default:
            sbuf_puts(out, "null");
            break;
    }
}

AtlObj* atl_json_serialize(AtlObj* v) {
    SBuf out; sbuf_init(&out);
    json_serialize_value(&out, v);
    return atl_str_take(sbuf_done(&out));
}

// 正则.匹配（子集：字面量/./*/+/?/[]/^/$/\d\w\s/()/|）
// 递归回溯匹配：regex_try 返回匹配结束的字符串位置（NULL=失败）
static const char* regex_try(const char* p, const char* pend, const char* s);

// 解析字符类 [..]（r.p 起始于 '['，结束时指向 ']' 之后）
static void regex_parse_class(const char* p, const char* pend, char* set, int* negated, const char** nextp) {
    const char* q = p + 1;
    *negated = 0;
    if (q < pend && *q == '^') { *negated = 1; q++; }
    int n = 0;
    while (q < pend && *q != ']' && n < 255) {
        char a = *q;
        if (q + 2 < pend && q[1] == '-' && q[2] != ']') {
            char b = q[2];
            for (char ch = a; ch <= b && n < 255; ch++) set[n++] = ch;
            q += 3;
        } else {
            set[n++] = a;
            q++;
        }
    }
    if (q < pend) q++;  // 消费 ']'
    set[n] = 0;
    *nextp = q;
}

// 匹配单个原子（无量词），成功返回 1 并设置 *nextp（模式下一位置）
// 所有原子都恰好消耗 1 个字符
static int regex_atom(const char* p, const char* pend, const char* s, const char** nextp) {
    if (p >= pend) return 0;
    char c = *p;
    if (c == '.') {
        if (!*s) return 0;
        *nextp = p + 1;
        return 1;
    }
    if (c == '\\') {
        if (p + 1 >= pend) return 0;
        char e = p[1];
        int ok = 0;
        if (e == 'd') ok = (*s >= '0' && *s <= '9');
        else if (e == 'w') ok = ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '_');
        else if (e == 's') ok = (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r');
        else ok = (*s == e);
        if (!ok) return 0;
        *nextp = p + 2;
        return 1;
    }
    if (c == '[') {
        char set[256];
        int negated;
        const char* np;
        regex_parse_class(p, pend, set, &negated, &np);
        if (!*s) return 0;
        int found = atl_strchr(set, (unsigned char)*s) != NULL;
        if (negated) found = !found;
        if (!found) return 0;
        *nextp = np;
        return 1;
    }
    if (*s != c) return 0;
    *nextp = p + 1;
    return 1;
}

static const char* regex_try(const char* p, const char* pend, const char* s) {
    if (p >= pend) return s;
    char c = *p;
    if (c == '$') return (*s == 0) ? s : NULL;
    if (c == ')') return s;   // 组结束，交给上层
    if (c == '|') return s;   // 分支分隔，交给上层

    // 组 (...) 或 分支 a|b
    if (c == '(') {
        // 找匹配的右括号
        const char* close = p + 1;
        int depth = 1;
        const char* alt = NULL;
        while (close < pend && depth > 0) {
            if (*close == '(') depth++;
            else if (*close == ')') depth--;
            else if (*close == '|' && depth == 1) { alt = close; }
            if (depth == 0) break;
            close++;
        }
        if (close >= pend) return NULL;  // 括号不匹配
        const char* group_rest = close + 1;
        // 分支1：p+1 .. alt（或 close）
        const char* b1s = p + 1;
        const char* b1e = alt ? alt : close;
        // 分支2：alt+1 .. close
        const char* b2s = alt ? alt + 1 : NULL;

        // 尝试分支1（含组后继续）
        {
            const char* r = regex_try(b1s, b1e, s);
            if (r) {
                const char* rr = regex_try(group_rest, pend, r);
                if (rr) return rr;
            }
        }
        if (b2s) {
            const char* r = regex_try(b2s, close, s);
            if (r) {
                const char* rr = regex_try(group_rest, pend, r);
                if (rr) return rr;
            }
        }
        return NULL;
    }

    // 普通原子（单字符）匹配
    const char* nextp;
    if (!regex_atom(p, pend, s, &nextp)) return NULL;

    // 量词处理
    char q = (nextp < pend) ? *nextp : 0;
    if (q == '*' || q == '+' || q == '?') {
        const char* rest = nextp + 1;
        if (q == '?') {
            // 0 次
            const char* r0 = regex_try(rest, pend, s);
            if (r0) return r0;
            // 1 次
            return regex_try(rest, pend, s + 1);
        }
        if (q == '*') {
            const char* ss = s;
            for (;;) {
                const char* r = regex_try(rest, pend, ss);
                if (r) return r;
                const char* np2;
                if (!regex_atom(p, pend, ss, &np2)) break;
                if (!*ss) break;
                ss++;
            }
            return NULL;
        }
        if (q == '+') {
            if (!*s) return NULL;
            const char* ss = s + 1;
            for (;;) {
                const char* r = regex_try(rest, pend, ss);
                if (r) return r;
                const char* np2;
                if (!regex_atom(p, pend, ss, &np2)) break;
                if (!*ss) break;
                ss++;
            }
            return NULL;
        }
    }
    // 无量词：原子后继续
    return regex_try(nextp, pend, s + 1);
}

AtlObj* atl_regex_match(AtlObj* s, AtlObj* pat) {
    const char* str = s ? atl_to_cstr(s) : NULL;
    const char* pattern = pat ? atl_to_cstr(pat) : NULL;
    if (!str || !pattern) return atl_bool(0);
    const char* pend = pattern + atl_strlen(pattern);
    // ^ 锚点：只在字符串开头匹配
    if (pend > pattern && *pattern == '^') {
        return atl_bool(regex_try(pattern + 1, pend, str) != NULL);
    }
    // 尝试每个起始位置
    for (const char* sp = str; ; sp++) {
        if (regex_try(pattern, pend, sp)) return atl_bool(1);
        if (!*sp) break;
    }
    return atl_bool(0);
}

// 实例销毁（析构函数支持）
AtlObj* atl_instance_destroy(AtlObj* inst) {
    if (!inst || inst->tag != ATL_INSTANCE) return inst;
    AtlInstanceData* d = inst->as.inst;
    if (d) {
        // GC 大对象负载由 GC 自动回收
        for (size_t i = 0; i < d->nfields; i++) d->field_vals[i] = NULL;
        d->field_vals = NULL;
        d->field_names = NULL;
        d->cls_name = NULL;
        inst->as.inst = NULL;
    }
    inst->tag = ATL_NULL;
    inst->as.i = 0;
    return inst;
}

// 列表键值对添加：.添加(键, 值)
AtlObj* atl_list_add_kv(AtlObj* list, AtlObj* key, AtlObj* val) {
    if (!list || list->tag != ATL_LIST) return list;
    dict_idx_ensure(list);   // 与 atl_dict_set 一致: 先保证索引, 追加 pair 并同步索引
    AtlObj* pair = atl_list_new();
    atl_list_add(pair, key);
    atl_list_add(pair, val);
    dict_append_pair(list, pair);
    return list;
}

// 二进制写入指定位宽（二进制写入[32](path, off, data)）
AtlObj* atl_bin_write_width(AtlObj* path, AtlObj* offset, AtlObj* data, AtlObj* width) {
    if (!path) return atl_null();
    const char* p = atl_to_cstr(path);
    void* h = atl_sys_file_open(p, 1, 1);
    if (!h) return atl_null();
    long long off = to_int(offset);
    if (off > 0) atl_sys_file_seek(h, off, 0);
    long long w = to_int(width);
    char buf[16];
    long long v = to_int(data);
    if (w == 8)       buf[0] = (char)(v & 0xFF);
    else if (w == 16) { buf[0] = (char)(v & 0xFF); buf[1] = (char)((v >> 8) & 0xFF); }
    else if (w == 64) { for (int i = 0; i < 8; i++) buf[i] = (char)((v >> (i * 8)) & 0xFF); }
    else if (w == 128) { for (int i = 0; i < 16; i++) buf[i] = (char)((v >> (i * 8)) & 0xFF); }
    else { /* 默认 32 */ for (int i = 0; i < 4; i++) buf[i] = (char)((v >> (i * 8)) & 0xFF); }
    size_t n = (w == 8) ? 1 : (w == 16) ? 2 : (w == 64) ? 8 : (w == 128) ? 16 : 4;
    atl_sys_file_write(h, buf, n);
    atl_sys_file_close(h);
    return atl_null();
}

// 监听/games 运行时辅助
AtlObj* atl_listen(AtlObj* cond, AtlObj* body) { (void)cond; (void)body; return atl_null(); }
AtlObj* atl_games_run(AtlObj* body) { (void)body; return atl_null(); }

// games 帧循环的一帧：呈现默认窗口、回收帧池、轮询事件、限速 60fps
// AUI 冻结后 atl_gfx_* 由 atl_rt.at 提供空实现(无窗口时 no-op), 详见 AUI_FROZEN.md
extern AtlObj* atl_gfx_present(AtlObj* id);
AtlObj* atl_games_tick(void) {
    AtlObj* zero = atl_int(0);
    atl_gfx_present(zero);
    // 处理窗口消息队列，避免界面卡死
    extern void atl_gfx_pump(void);
    atl_gfx_pump();
    atl_sleep_ms(16);
    return atl_null();
}

// 键盘监听：监听([键名])
// 由 codegen 直接生成对 atl_gfx_pump + 查询键状态的调用
extern int atl_gfx_key_pressed(int vk);
AtlObj* atl_key_pressed(AtlObj* key) {
    if (!key) return atl_bool(0);
    const char* k = atl_to_cstr(key);
    if (!k || !k[0]) return atl_bool(0);
    extern void atl_gfx_pump(void);
    atl_gfx_pump();
    int vk = 0;
    // 单字符：大写 ASCII 码作为虚拟键
    unsigned char c = (unsigned char)k[0];
    if (c >= 'a' && c <= 'z') vk = c - 32;
    else if (c >= 'A' && c <= 'Z') vk = c;
    else if (c >= '0' && c <= '9') vk = c;
    return atl_bool(atl_gfx_key_pressed(vk));
}

// 模块导入
// 编译期已由预处理器把 创建引子 声明注入源码；运行期是 no-op
AtlObj* atl_module_import(AtlObj* path) { (void)path; return atl_null(); }

// 默认处理方法分派
// 对象类型未知时（SN_DISPATCH）：按实例的类名查运行时方法表并调用。
AtlObj* atl_method_call(AtlObj* obj, const char* mname, AtlObj* args_list) {
    if (!obj) {
        void* retaddr = __builtin_return_address(0);
        atl_fprintf_stderr("运行时错误~ 方法调用目标为空 (method=%s, ret=%p) —— 喂,欧尼酱的程序炸了哦\n", mname ? mname : "?", retaddr);
        return atl_null();
    }
    if (obj->tag != ATL_INSTANCE) {
        if (obj->tag == ATL_LIST) {
            const char* nm = mname ? mname : "";
            AtlListData* L = obj->as.list;
            AtlObj* a0 = NULL;
            if (args_list && args_list->tag == ATL_LIST && args_list->as.list->len >= 1)
                a0 = args_list->as.list->items[0];
            if (atl_strcmp(nm, "长度") == 0 || atl_strcmp(nm, "个数") == 0)
                return atl_int(L ? (long long)L->len : 0);
            if (atl_strcmp(nm, "添加") == 0) return atl_list_add(obj, a0);
            if (atl_strcmp(nm, "获取") == 0) return atl_list_get(obj, a0);
            if (atl_strcmp(nm, "删除") == 0) return atl_list_delete(obj, a0);
            if (atl_strcmp(nm, "清空") == 0) {
                if (L) L->len = 0;
                return atl_int(1);
            }
            if (atl_strcmp(nm, "反转") == 0) { /* 简化: 不支持动态反转 */ return atl_null(); }
        }
        // 字符串对象方法分派(同列表默认处理)
        if (obj->tag == ATL_STRING) {
            const char* nm = mname ? mname : "";
            AtlObj* a0 = NULL;
            if (args_list && args_list->tag == ATL_LIST && args_list->as.list->len >= 1)
                a0 = args_list->as.list->items[0];
            if (atl_strcmp(nm, "长度") == 0)
                return atl_int((long long)utf8_strlen(obj->as.s ? obj->as.s : ""));
            if (atl_strcmp(nm, "子字符串") == 0 && a0) {
                AtlObj* a1 = NULL;
                if (args_list->as.list->len >= 2) a1 = args_list->as.list->items[1];
                return atl_str_sub(obj, a0, a1);
            }
            if (atl_strcmp(nm, "包含") == 0) return atl_str_contains(obj, a0);
        }
        atl_fprintf_stderr("运行时错误~ 方法调用目标不是对象实例 (tag=%d) —— 喂,欧尼酱的程序炸了哦\n", (int)obj->tag);
        return atl_null();
    }
    const char* name = mname ? mname : "";
    AtlInstanceData* inst = obj->as.inst;
    if (!inst || !inst->cls_name) return atl_null();
    void* fn = atl_find_method(inst->cls_name, name);
    if (!fn) {
        atl_fprintf_stderr("运行时错误~ 类 %s 没有方法 %s,欧尼酱是不是记错方法名了?\n", inst->cls_name, name);
        return atl_null();
    }
    // 拆包参数列表（最多 7 个参数 + this）
    AtlObj* a[7] = {0};
    int n = 0;
    if (args_list && args_list->tag == ATL_LIST) {
        AtlListData* L = args_list->as.list;
        n = (int)L->len;
        if (n > 7) n = 7;
        for (int i = 0; i < n; i++) a[i] = L->items[i];
    }
    typedef AtlObj* (*AtlFn8)(AtlObj*, AtlObj*, AtlObj*, AtlObj*, AtlObj*, AtlObj*, AtlObj*, AtlObj*);
    return ((AtlFn8)fn)(obj, a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
}

// runtime 初始化（由 atl_entry.asm 调用，参数为命令行字符串）
// Windows 命令行解析：argv[0]=程序名，参数按空白分隔，双引号内保留空格
static void parse_cmdline(const char* cmdline) {
    if (!cmdline) { g_argc = 0; g_argv = NULL; return; }
    char** args = NULL;
    int n = 0, cap = 0;
    const char* p = cmdline;
    while (1) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        SBuf cur; sbuf_init(&cur);
        int in_quote = 0;
        while (*p && (in_quote || (*p != ' ' && *p != '\t'))) {
            if (*p == '"') { in_quote = !in_quote; p++; }
            else { sbuf_putc(&cur, *p); p++; }
        }
        if (n >= cap) {
            cap = cap ? cap * 2 : 8;
            char** na = (char**)atl_malloc(sizeof(char*) * cap);
            for (int i = 0; i < n; i++) na[i] = args[i];
            atl_free(args);
            args = na;
        }
        args[n++] = sbuf_done(&cur);
    }
    g_argc = n;
    g_argv = args;
}

// GC 追踪回调（按 tag 分派；标记负载与子引用）
static void gc_trace_string(void* b) {
    void* s = (void*)GC_BOX_PAYLOAD(b);
    if (s) gc_mark_big(s);
}
static void gc_trace_raw(void* b) {
    AtlRawData* r = (AtlRawData*)GC_BOX_PAYLOAD(b);
    if (r) gc_mark_big(r);
}
static void gc_trace_list(void* b) {
    AtlListData* L = (AtlListData*)GC_BOX_PAYLOAD(b);
    if (!L) return;
    gc_mark_big(L);
    if (L->items) {
        gc_mark_big(L->items);
        for (size_t i = 0; i < L->len; i++) gc_mark_box(L->items[i]);
    }
    if (L->dict_idx) {
        gc_mark_big(L->dict_idx);
        if (L->dict_idx->ents) {
            gc_mark_big(L->dict_idx->ents);
            for (size_t i = 0; i < L->dict_idx->cap; i++) {
                if (L->dict_idx->ents[i].pair) gc_mark_box(L->dict_idx->ents[i].pair);
            }
        }
    }
}
static void gc_trace_instance(void* b) {
    AtlInstanceData* inst = ((AtlObj*)b)->as.inst;
    if (!inst) return;
    gc_mark_big(inst);
    if (inst->field_vals) {
        gc_mark_big(inst->field_vals);
        for (size_t i = 0; i < inst->nfields; i++) gc_mark_box(inst->field_vals[i]);
    }
}
static void gc_trace_ref(void* b) {
    AtlRefData* r = (AtlRefData*)GC_BOX_PAYLOAD(b);
    if (!r) return;
    gc_mark_big(r);
    if (r->slot) gc_mark_box(*r->slot);
}
static void gc_trace_error(void* b) {
    AtlObj* o = (AtlObj*)b;
    gc_mark_box(o->as.err.msg);
}
static void gc_trace_result(void* b) {
    long long* p = (long long*)b;
    gc_mark_box((void*)(intptr_t)p[2]);
    gc_mark_box((void*)(intptr_t)p[3]);
}
static void gc_trace_task(void* b) {
    long long* c = (long long*)b;
    gc_mark_box((void*)(intptr_t)c[3]);
    gc_mark_box((void*)(intptr_t)c[C_EXCVAL / 8]);
    gc_mark_box((void*)(intptr_t)c[C_EXCUNCAUGHT / 8]);
    gc_mark_box((void*)(intptr_t)c[C_WAITOBJ / 8]);
    gc_mark_box((void*)(intptr_t)c[C_WAITVAL / 8]);
}
static void gc_trace_chan(void* b) {
    char* m = (char*)b;
    long long* t = (long long*)(void*)m;
    long long head = t[27], count = t[29];
    if (count < 0) count = 0;
    if (count > ATL_CHAN_CAP) count = ATL_CHAN_CAP;
    for (long long k = 0; k < count; k++) {
        long long v = ((long long*)(m + 88))[(head + k) & (ATL_CHAN_CAP - 1)];
        gc_mark_box((void*)(intptr_t)v);
    }
}

extern void* __atl_gc_roots[];   // codegen 发射的根区间表（base,bytes 成对, 0 结束）

static void gc_scan_running_stack(void) {
    RtGcPause current;
    rt_gc_snapshot(&current);
    gc_mark_box(current.error);
    gc_scan_range(current.lo, current.hi);
}

static void gc_scan_task_roots(void) {
    gc_mark_box(atl_exc_value_obj);
    for (RtGcPause* p = g_paused; p; p = p->next) {
        gc_mark_box(p->owner);
        gc_mark_box(p->value);
        gc_mark_box(p->error);
        gc_mark_frames(p->frames);
        gc_scan_range(p->lo, p->hi);
    }
    for (long long* card = g_task_root_head; card; card = (long long*)(intptr_t)card[C_GCROOT / 8]) {
        gc_mark_box(card);
        if (card[C_RUNNING / 8]) continue;
        gc_mark_frames((const GcFrames*)((u8*)card + C_FRAMES));
        u8* ctx = (u8*)card + ATL_CARD_CTX;
        u8* base = (u8*)(uintptr_t)card[C_STACK / 8];
        u8* sp = *(u8**)(ctx + 120);
        if (card[C_ENV_BYTES / 8]) {
            u8* env = *(u8**)(ctx + 16);
            gc_scan_range(env, env + card[C_ENV_BYTES / 8]);
        }
        gc_scan_range(ctx, ctx + 416);
        if (sp >= base && sp < base + ATL_STACK_SIZE)
            gc_scan_range(sp, base + ATL_STACK_SIZE);
    }
}

void atl_gc_collect(void) {
    gc_collect_full();
}

void atl_runtime_init(const char* cmdline) {
    g_argc = 0;
    g_argv = NULL;
    parse_cmdline(cmdline);
    g_main_tid = GetCurrentThreadId();
    gc_init();
    // 注册 codegen 根区间：全局槽 / 类单例 / 静态字段槽
    for (int i = 0; __atl_gc_roots[i]; i += 2) {
        u64 bytes = (u64)(uintptr_t)__atl_gc_roots[i + 1];
        if (bytes) gc_add_root_range(__atl_gc_roots[i], bytes / sizeof(void*));
    }
    gc_set_trace(ATL_STRING, gc_trace_string);
    gc_set_trace(ATL_RAW, gc_trace_raw);
    gc_set_trace(ATL_LIST, gc_trace_list);
    gc_set_trace(ATL_INSTANCE, gc_trace_instance);
    gc_set_trace(ATL_REF, gc_trace_ref);
    gc_set_trace(ATL_ERROR, gc_trace_error);
    gc_set_trace(ATL_RESULT, gc_trace_result);
    gc_set_trace(ATL_TASK, gc_trace_task);
    gc_set_trace(ATL_CHAN, gc_trace_chan);
    gc_set_stack_scan(gc_scan_running_stack);
    gc_set_extra_roots(gc_scan_task_roots);
    atl_lib_init();
    atl_sys_console_utf8();
    atl_sched_init();   // M:N 调度器: 工人线程 + 定时器线程 + 主卡
}

// 数学模块
AtlObj* atl_math_add(AtlObj* a, AtlObj* b) { return atl_add(a, b); }
AtlObj* atl_math_sub(AtlObj* a, AtlObj* b) { return atl_sub(a, b); }
AtlObj* atl_math_mul(AtlObj* a, AtlObj* b) { return atl_mul(a, b); }
AtlObj* atl_math_div(AtlObj* a, AtlObj* b) { return atl_div(a, b); }
AtlObj* atl_math_abs(AtlObj* a) {
    if (!a) return atl_int(0);
    if (a->tag == ATL_FLOAT) return atl_float(a->as.f < 0 ? -a->as.f : a->as.f);
    long long v = to_int(a);
    return atl_int(v < 0 ? -v : v);
}
AtlObj* atl_math_floor(AtlObj* a) {
    if (!a) return atl_int(0);
    if (a->tag == ATL_FLOAT) return atl_int((long long)a->as.f);
    return a;
}
AtlObj* atl_math_mod(AtlObj* a, AtlObj* b) {
    if (!a) a = atl_null();
    if (!b) b = atl_null();
    if ((a->tag == ATL_INT || a->tag == ATL_BOOL) &&
        (b->tag == ATL_INT || b->tag == ATL_BOOL)) {
        long long bv = to_int(b);
        if (bv == 0) return atl_int(0);
        return atl_int(to_int(a) % bv);
    }
    double bv = to_double(b);
    if (bv == 0.0) return atl_float(0.0);
    double av = to_double(a);
    double result = av - (long long)(av / bv) * bv;
    return atl_float(result);
}
AtlObj* atl_math_avg(AtlObj* args_list) {
    if (!args_list || args_list->tag != ATL_LIST) return atl_float(0.0);
    AtlListData* L = args_list->as.list;
    if (L->len == 0) return atl_float(0.0);
    double sum = 0.0;
    for (size_t i = 0; i < L->len; i++) {
        sum += to_double(L->items[i]);
    }
    return atl_float(sum / (double)L->len);
}
AtlObj* atl_math_max(AtlObj* args_list) {
    if (!args_list || args_list->tag != ATL_LIST) return atl_null();
    AtlListData* L = args_list->as.list;
    if (L->len == 0) return atl_null();
    AtlObj* best = L->items[0];
    double best_v = to_double(best);
    for (size_t i = 1; i < L->len; i++) {
        double v = to_double(L->items[i]);
        if (v > best_v) { best_v = v; best = L->items[i]; }
    }
    return best;
}
AtlObj* atl_math_min(AtlObj* args_list) {
    if (!args_list || args_list->tag != ATL_LIST) return atl_null();
    AtlListData* L = args_list->as.list;
    if (L->len == 0) return atl_null();
    AtlObj* best = L->items[0];
    double best_v = to_double(best);
    for (size_t i = 1; i < L->len; i++) {
        double v = to_double(L->items[i]);
        if (v < best_v) { best_v = v; best = L->items[i]; }
    }
    return best;
}



// 字符串方法扩容（介绍2.md）
AtlObj* atl_str_upper(AtlObj* s) {
    if (!s || s->tag != ATL_STRING) return atl_str("");
    const char* src = s->as.s;
    size_t len = atl_strlen(src);
    char* buf = (char*)atl_malloc(len + 1);
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c >= 'a' && c <= 'z') buf[i] = (char)(c - 32);
        else buf[i] = src[i];
    }
    buf[len] = 0;
    return atl_str_take(buf);
}
AtlObj* atl_str_lower(AtlObj* s) {
    if (!s || s->tag != ATL_STRING) return atl_str("");
    const char* src = s->as.s;
    size_t len = atl_strlen(src);
    char* buf = (char*)atl_malloc(len + 1);
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c >= 'A' && c <= 'Z') buf[i] = (char)(c + 32);
        else buf[i] = src[i];
    }
    buf[len] = 0;
    return atl_str_take(buf);
}
AtlObj* atl_str_replace(AtlObj* s, AtlObj* old_s, AtlObj* new_s) {
    if (!s || s->tag != ATL_STRING) return atl_str("");
    const char* src = s->as.s;
    const char* old = old_s ? atl_to_cstr(old_s) : "";
    const char* nw = new_s ? atl_to_cstr(new_s) : "";
    size_t oldlen = atl_strlen(old);
    if (oldlen == 0) return atl_str(src);
    // 统计出现次数，计算总长度
    size_t count = 0;
    const char* p = src;
    while ((p = atl_strstr(p, old)) != NULL) { count++; p += oldlen; }
    size_t srclen = atl_strlen(src);
    size_t nwlen = atl_strlen(nw);
    size_t total = srclen + count * (nwlen - oldlen) + 1;
    char* buf = (char*)atl_malloc(total);
    size_t pos = 0;
    p = src;
    const char* hit;
    while ((hit = atl_strstr(p, old)) != NULL) {
        size_t pre = (size_t)(hit - p);
        atl_memcpy(buf + pos, p, pre);
        pos += pre;
        atl_memcpy(buf + pos, nw, nwlen);
        pos += nwlen;
        p = hit + oldlen;
    }
    atl_memcpy(buf + pos, p, atl_strlen(p));
    pos += atl_strlen(p);
    buf[pos] = 0;
    return atl_str_take(buf);
}
AtlObj* atl_str_split(AtlObj* s, AtlObj* sep) {
    if (!s || s->tag != ATL_STRING) return atl_list_new();
    const char* src = s->as.s;
    const char* sp = sep ? atl_to_cstr(sep) : ",";
    size_t splen = atl_strlen(sp);
    AtlObj* list = atl_list_new();
    if (splen == 0) {
        // 空分隔符 → 按字符(UTF-8 码点)拆分。
        size_t total = atl_strlen(src);
        size_t off = 0;
        while (off < total) {
            size_t rem = total - off;
            int n = 1;
            unsigned char c = (unsigned char)src[off];
            if (c >= 0xF0) n = 4;
            else if (c >= 0xE0) n = 3;
            else if (c >= 0xC0) n = 2;
            if ((size_t)n > rem) n = (int)rem;   // 截断的多字节序列: 只取剩余字节
            char* buf = (char*)atl_malloc((size_t)n + 1);
            atl_memcpy(buf, src + off, (size_t)n);
            buf[n] = 0;
            atl_list_add(list, atl_str_take(buf));
            off += (size_t)n;
        }
        return list;
    }
    const char* p = src;
    const char* hit;
    while ((hit = atl_strstr(p, sp)) != NULL) {
        size_t part_len = (size_t)(hit - p);
        char* buf = (char*)atl_malloc(part_len + 1);
        atl_memcpy(buf, p, part_len);
        buf[part_len] = 0;
        atl_list_add(list, atl_str_take(buf));
        p = hit + splen;
    }
    atl_list_add(list, atl_str(p));
    return list;
}
AtlObj* atl_str_trim(AtlObj* s) {
    if (!s || s->tag != ATL_STRING) return atl_str("");
    const char* src = s->as.s;
    size_t len = atl_strlen(src);
    size_t start = 0;
    while (start < len) {
        unsigned char c = (unsigned char)src[start];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        start++;
    }
    size_t end = len;
    while (end > start) {
        unsigned char c = (unsigned char)src[end - 1];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        end--;
    }
    size_t out_len = end - start;
    char* buf = (char*)atl_malloc(out_len + 1);
    atl_memcpy(buf, src + start, out_len);
    buf[out_len] = 0;
    return atl_str_take(buf);
}
AtlObj* atl_str_repeat(AtlObj* s, AtlObj* n) {
    if (!s || s->tag != ATL_STRING) return atl_str("");
    long long cnt = n ? to_int(n) : 0;
    if (cnt <= 0) return atl_str("");
    size_t len = atl_strlen(s->as.s);
    size_t total = len * (size_t)cnt + 1;
    char* buf = (char*)atl_malloc(total);
    for (long long i = 0; i < cnt; i++) {
        atl_memcpy(buf + (size_t)i * len, s->as.s, len);
    }
    buf[total - 1] = 0;
    return atl_str_take(buf);
}
AtlObj* atl_str_equals(AtlObj* s, AtlObj* other) {
    if (!s || s->tag != ATL_STRING) return atl_bool(0);
    const char* a = s->as.s;
    const char* b = other ? atl_to_cstr(other) : "";
    return atl_bool(atl_strcmp(a, b) == 0);
}

// 容器方法扩容（介绍2.md）
AtlObj* atl_list_delete(AtlObj* list, AtlObj* idx) {
    if (!list || list->tag != ATL_LIST) return atl_null();
    AtlListData* L = list->as.list;
    dict_idx_invalidate(L);   // 左移改变 items 结构, 索引作废
    long long i = idx ? to_int(idx) : 0;
    if (i < 0 || (size_t)i >= L->len) return atl_null();
    AtlObj* removed = L->items[i];
    for (size_t k = (size_t)i; k + 1 < L->len; k++) L->items[k] = L->items[k + 1];
    L->len--;
    return removed;
}
AtlObj* atl_list_dedup(AtlObj* list) {
    if (!list || list->tag != ATL_LIST) return list;
    AtlListData* L = list->as.list;
    dict_idx_invalidate(L);   // 原地压缩改变 items 结构, 索引作废
    size_t keep = 0;
    for (size_t i = 0; i < L->len; i++) {
        AtlObj* e = L->items[i];
        int dup = 0;
        for (size_t j = 0; j < keep; j++) {
            if (atl_truthy(atl_eq(e, L->items[j]))) { dup = 1; break; }
        }
        if (!dup) L->items[keep++] = e;
    }
    L->len = keep;
    return list;
}
AtlObj* atl_list_clear(AtlObj* list) {
    if (!list || list->tag != ATL_LIST) return list;
    dict_idx_invalidate(list->as.list);
    list->as.list->len = 0;
    return list;
}
AtlObj* atl_list_sort(AtlObj* list) {
    if (!list || list->tag != ATL_LIST) return list;
    AtlListData* L = list->as.list;
    dict_idx_invalidate(L);   // 重排改变 items 结构, 索引作废
    for (size_t i = 0; i + 1 < L->len; i++) {
        size_t min_idx = i;
        for (size_t j = i + 1; j < L->len; j++) {
            double a = to_double(L->items[j]);
            double b = to_double(L->items[min_idx]);
            if (a < b) min_idx = j;
        }
        if (min_idx != i) {
            AtlObj* tmp = L->items[i];
            L->items[i] = L->items[min_idx];
            L->items[min_idx] = tmp;
        }
    }
    return list;
}
AtlObj* atl_list_reverse(AtlObj* list) {
    if (!list || list->tag != ATL_LIST) return list;
    AtlListData* L = list->as.list;
    dict_idx_invalidate(L);   // 反转改变 items 结构, 索引作废
    for (size_t i = 0; i < L->len / 2; i++) {
        AtlObj* tmp = L->items[i];
        L->items[i] = L->items[L->len - 1 - i];
        L->items[L->len - 1 - i] = tmp;
    }
    return list;
}
AtlObj* atl_list_contains(AtlObj* list, AtlObj* elem) {
    if (!list || list->tag != ATL_LIST) return atl_bool(0);
    AtlListData* L = list->as.list;
    for (size_t i = 0; i < L->len; i++) {
        AtlObj* it = L->items[i];
        if (!it || !elem) { if (it == elem) return atl_bool(1); continue; }
        if (it->tag == ATL_STRING && elem->tag == ATL_STRING) {
            if (atl_strcmp(it->as.s, elem->as.s) == 0) return atl_bool(1);
        } else if (it->tag == ATL_INT && elem->tag == ATL_INT) {
            if (it->as.i == elem->as.i) return atl_bool(1);
        } else {
            if (it == elem) return atl_bool(1);
        }
    }
    return atl_bool(0);
}
AtlObj* atl_list_find(AtlObj* list, AtlObj* elem) {
    if (!list || list->tag != ATL_LIST) return atl_int(-1);
    AtlListData* L = list->as.list;
    for (size_t i = 0; i < L->len; i++) {
        AtlObj* it = L->items[i];
        if (!it || !elem) { if (it == elem) return atl_int((long long)i); continue; }
        if (it->tag == ATL_STRING && elem->tag == ATL_STRING) {
            if (atl_strcmp(it->as.s, elem->as.s) == 0) return atl_int((long long)i);
        } else if (it->tag == ATL_INT && elem->tag == ATL_INT) {
            if (it->as.i == elem->as.i) return atl_int((long long)i);
        } else {
            if (it == elem) return atl_int((long long)i);
        }
    }
    return atl_int(-1);
}
AtlObj* atl_list_map(AtlObj* list, AtlObj* fn) {
    if (!list || list->tag != ATL_LIST) return atl_list_new();
    if (!fn || fn->tag != ATL_FUNC) return atl_list_new();
    AtlFn8 f = (AtlFn8)fn->as.func.fn_addr;
    AtlObj* out = atl_list_new();
    AtlListData* L = list->as.list;
    for (size_t i = 0; i < L->len; i++) {
        AtlObj* r = f(L->items[i], NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        atl_list_add(out, r ? r : atl_null());
    }
    return out;
}
AtlObj* atl_list_filter(AtlObj* list, AtlObj* fn) {
    if (!list || list->tag != ATL_LIST) return atl_list_new();
    if (!fn || fn->tag != ATL_FUNC) return atl_list_new();
    AtlFn8 f = (AtlFn8)fn->as.func.fn_addr;
    AtlObj* out = atl_list_new();
    AtlListData* L = list->as.list;
    for (size_t i = 0; i < L->len; i++) {
        AtlObj* r = f(L->items[i], NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        if (r && atl_truthy(r)) atl_list_add(out, L->items[i]);
    }
    return out;
}
AtlObj* atl_list_reduce(AtlObj* list, AtlObj* init, AtlObj* fn) {
    if (!fn || fn->tag != ATL_FUNC) return init ? init : atl_null();
    AtlFn8 f = (AtlFn8)fn->as.func.fn_addr;
    AtlObj* acc = init;
    if (list && list->tag == ATL_LIST) {
        AtlListData* L = list->as.list;
        for (size_t i = 0; i < L->len; i++) {
            acc = f(acc, L->items[i], NULL, NULL, NULL, NULL, NULL, NULL);
            if (!acc) acc = atl_null();
        }
    }
    return acc;
}
AtlObj* atl_dict_has_key(AtlObj* dict, AtlObj* key) {
    if (!dict || dict->tag != ATL_LIST) return atl_bool(0);
    AtlListData* L = dict->as.list;
    const char* k = key ? atl_to_cstr(key) : "";
    dict_idx_ensure(dict);
    return atl_bool(dict_idx_find(L, k) != NULL);
}
AtlObj* atl_dict_delete_key(AtlObj* dict, AtlObj* key) {
    if (!dict || dict->tag != ATL_LIST) return dict;
    AtlListData* L = dict->as.list;
    const char* k = key ? atl_to_cstr(key) : "";
    dict_idx_ensure(dict);
    AtlObj* pair = dict_idx_find(L, k);
    if (pair) {
        dict_idx_remove_pair(L, pair);
        size_t i = 0;
        while (i < L->len && L->items[i] != pair) i++;
        if (i < L->len) {
            for (size_t j = i; j + 1 < L->len; j++) L->items[j] = L->items[j + 1];
            L->len--;
        }
    }
    return dict;
}
AtlObj* atl_dict_keys(AtlObj* dict) {
    AtlObj* out = atl_list_new();
    if (!dict || dict->tag != ATL_LIST) return out;
    AtlListData* L = dict->as.list;
    for (size_t i = 0; i < L->len; i++) {
        AtlObj* pair = L->items[i];
        if (pair && pair->tag == ATL_LIST && pair->as.list->len == 2) {
            atl_list_add(out, pair->as.list->items[0]);
        }
    }
    return out;
}

// 字典获取(dict, key) → 值或空（C 内比较，零中间对象；供链接器符号表热路径）
AtlObj* atl_dict_get(AtlObj* dict, AtlObj* key) {
    if (!dict || dict->tag != ATL_LIST) return atl_null();
    // 前端共用 SM_DICT_GET。列表.获取(整数) 与下标读取等价，字符串键仍查哈希。
    if (key && key->tag == ATL_INT) return atl_list_get(dict, key);
    AtlListData* L = dict->as.list;
    const char* k = key ? atl_to_cstr(key) : "";
    dict_idx_ensure(dict);
    AtlObj* pair = dict_idx_find(L, k);
    return pair ? pair->as.list->items[1] : atl_null();
}
// 字典设置(dict, key, value) → 已存在则更新，否则追加 [key, value] pair
AtlObj* atl_dict_set(AtlObj* dict, AtlObj* key, AtlObj* val) {
    if (!dict || dict->tag != ATL_LIST) return val;
    AtlListData* L = dict->as.list;
    const char* k = key ? atl_to_cstr(key) : "";
    dict_idx_ensure(dict);
    AtlObj* pair = dict_idx_find(L, k);
    if (pair) {
        gc_write_barrier(pair, val);
        pair->as.list->items[1] = val;
        return val;
    }
    AtlObj* np = atl_list_new();
    atl_list_add(np, key ? key : atl_str(""));
    atl_list_add(np, val ? val : atl_null());
    dict_append_pair(dict, np);
    return val;
}
AtlObj* atl_dict_values(AtlObj* dict) {
    AtlObj* out = atl_list_new();
    if (!dict || dict->tag != ATL_LIST) return out;
    AtlListData* L = dict->as.list;
    for (size_t i = 0; i < L->len; i++) {
        AtlObj* pair = L->items[i];
        if (pair && pair->tag == ATL_LIST && pair->as.list->len == 2) {
            atl_list_add(out, pair->as.list->items[1]);
        }
    }
    return out;
}

AtlObj* atl_contains(AtlObj* obj, AtlObj* elem) {
    if (!obj) return atl_bool(0);
    if (obj->tag == ATL_STRING) {
        const char* a = obj->as.s;
        const char* b = elem ? atl_to_cstr(elem) : "";
        return atl_bool(atl_strstr(a, b) != NULL);
    }
    if (obj->tag == ATL_LIST) return atl_list_contains(obj, elem);
    return atl_bool(0);
}

// RAI (OTC) 单节点信念槽
// 调用约定（Windows x64）：rcx=槽指针, rdx=观测 tag, r8=__fast 地址, r9=动态入口地址。
#define OTC_MAX_SLOTS 4096
static long long* g_otc_slots[OTC_MAX_SLOTS];
static int g_otc_nslots = 0;

long long otc_learn(long long* slot, long long observed, long long fast, long long dyn) {
    if (!slot) return dyn;
    if (slot[0] == 0) {                 // 冷：首见
        if (observed == 2) { slot[0] = 2;  slot[1] = fast; }
        else               { slot[0] = -1; slot[1] = dyn;  }
    } else if (slot[0] != observed) {   // 单态热 → 泛化（改指动态，不再回学习）
        slot[0] = -1;
        slot[1] = dyn;
    }
    if (slot[1] == 0) slot[1] = dyn;
    int found = 0;
    for (int i = 0; i < g_otc_nslots; i++) {
        if (g_otc_slots[i] == slot) { found = 1; break; }
    }
    if (!found && g_otc_nslots < OTC_MAX_SLOTS) g_otc_slots[g_otc_nslots++] = slot;
    return slot[1];
}

void otc_dump_if_debug(void) {
    char env[8];
    env[0] = 0;
    DWORD n = GetEnvironmentVariableA("ATL_OTC_DEBUG", env, sizeof env);
    if (n == 0 || env[0] != '1') return;
    char buf[160];
    for (int i = 0; i < g_otc_nslots; i++) {
        long long st = g_otc_slots[i] ? g_otc_slots[i][0] : 0;
        const char* mode = (st == 2) ? "int" : (st == -1 ? "generic" : "cold");
        long long target = g_otc_slots[i] ? g_otc_slots[i][1] : 0;
        int len = atl_snprintf(buf, sizeof buf, "[OTC] slot=%d state=%s target=%lld\n",
                               i, mode, target);
        if (len > 0) atl_sys_write_stderr(buf, (size_t)len);
    }
    int len2 = atl_snprintf(buf, sizeof buf, "[OTC] slots=%d\n", g_otc_nslots);
    if (len2 > 0) atl_sys_write_stderr(buf, (size_t)len2);
}
