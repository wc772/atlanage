// 编译器和运行时共用的 C 基础函数。
#include "atl_lib.h"

// Windows kernel32 API 声明（不包含 windows.h）
// x64 上 __stdcall 被忽略，统一为 Windows x64 ABI
#define WINAPI __stdcall
typedef void* HANDLE;
typedef void* HMODULE;
typedef uint32_t DWORD;
typedef int32_t BOOL;
typedef int32_t LONG;
typedef void* LPVOID;
typedef const char* LPCSTR;
typedef char* LPSTR;
typedef const wchar_t* LPCWSTR;
typedef wchar_t* LPWSTR;
typedef size_t SIZE_T;
#define CP_UTF8 65001
typedef uint32_t* LPDWORD;
typedef LONG* PLONG;
typedef union { struct { uint32_t LowPart; int32_t HighPart; } u; int64_t QuadPart; } LARGE_INTEGER;

// Heap
__declspec(dllimport) HANDLE WINAPI GetProcessHeap(void);
__declspec(dllimport) LPVOID WINAPI HeapAlloc(HANDLE hHeap, DWORD dwFlags, SIZE_T dwBytes);
__declspec(dllimport) SIZE_T WINAPI HeapSize(HANDLE hHeap, DWORD dwFlags, const void* lpMem);
__declspec(dllimport) LPVOID WINAPI HeapReAlloc(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem, SIZE_T dwBytes);
__declspec(dllimport) BOOL  WINAPI HeapFree(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem);

// Process
__declspec(dllimport) void  WINAPI ExitProcess(DWORD uExitCode);
__declspec(dllimport) void  WINAPI Sleep(DWORD dwMilliseconds);
__declspec(dllimport) DWORD WINAPI GetCurrentThreadId(void);

// Time
__declspec(dllimport) uint64_t WINAPI GetTickCount64(void);
__declspec(dllimport) BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER*);
__declspec(dllimport) BOOL WINAPI QueryPerformanceFrequency(LARGE_INTEGER*);

// Console
__declspec(dllimport) BOOL WINAPI SetConsoleOutputCP(DWORD wCodePageID);
__declspec(dllimport) BOOL WINAPI SetConsoleCP(DWORD wCodePageID);
__declspec(dllimport) HANDLE WINAPI GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL WINAPI WriteFile(HANDLE hFile, LPCSTR lpBuffer, DWORD nNumberOfBytesToWrite, LPDWORD lpNumberOfBytesWritten, LPVOID lpOverlapped);
__declspec(dllimport) BOOL WINAPI ReadFile(HANDLE hFile, LPSTR lpBuffer, DWORD nNumberOfBytesToRead, LPDWORD lpNumberOfBytesRead, LPVOID lpOverlapped);

// File
__declspec(dllimport) HANDLE WINAPI CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPVOID lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
__declspec(dllimport) HANDLE WINAPI CreateFileW(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPVOID lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
__declspec(dllimport) int   WINAPI MultiByteToWideChar(DWORD CodePage, DWORD dwFlags, LPCSTR lpMultiByteStr, int cbMultiByte, LPWSTR lpWideCharStr, int cchWideChar);
__declspec(dllimport) BOOL WINAPI CloseHandle(HANDLE hObject);
__declspec(dllimport) BOOL WINAPI GetFileSizeEx(HANDLE hFile, LARGE_INTEGER* lpFileSize);
__declspec(dllimport) DWORD WINAPI SetFilePointer(HANDLE hFile, LONG lDistanceToMove, PLONG lpDistanceToMoveHigh, DWORD dwMoveMethod);
__declspec(dllimport) BOOL WINAPI FlushFileBuffers(HANDLE hFile);

// 内存页操作
__declspec(dllimport) LPVOID WINAPI VirtualAlloc(LPVOID lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect);
__declspec(dllimport) BOOL WINAPI VirtualProtect(LPVOID lpAddress, SIZE_T dwSize, DWORD flNewProtect, LPDWORD lpflOldProtect);
__declspec(dllimport) LPVOID WINAPI VirtualAllocExNuma(HANDLE hProcess, LPVOID lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect, DWORD nndPreferred);

// 常量
#define STD_INPUT_HANDLE  ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define STD_ERROR_HANDLE  ((DWORD)-12)
#define GENERIC_READ    0x80000000
#define GENERIC_WRITE   0x40000000
#define GENERIC_EXECUTE 0x20000000
#define CREATE_NEW      1
#define CREATE_ALWAYS   2
#define OPEN_EXISTING   3
#define OPEN_ALWAYS     4
#define TRUNCATE_EXISTING 5
#define FILE_SHARE_READ 1
#define FILE_ATTRIBUTE_NORMAL 0x80
#define FILE_BEGIN 0
#define FILE_CURRENT 1
#define FILE_END 2
#define HEAP_ZERO_MEMORY 0x08
#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define MEM_RELEASE 0x8000
#define PAGE_READWRITE 0x04
#define PAGE_EXECUTE_READWRITE 0x40

// 全局堆句柄
static HANDLE g_heap = NULL;

// 运行时初始化
void atl_lib_init(void) {
    if (!g_heap) g_heap = GetProcessHeap();
}

// ___chkstk_ms stub
// gcc 在函数栈分配 >4KB 时自动插入此调用（栈探测）
// Windows 内核通过 guard page 自动处理栈增长，此处 no-op 即可
// 提供此符号避免链接 libgcc
void ___chkstk_ms(void) {}

// 内存管理
void* atl_malloc(size_t n) {
    if (!g_heap) g_heap = GetProcessHeap();
    return HeapAlloc(g_heap, 0, n ? n : 1);
}
size_t atl_heap_size(const void* p) {
    return HeapSize(g_heap, 0, p);
}
void* atl_realloc(void* p, size_t n) {
    if (!g_heap) g_heap = GetProcessHeap();
    if (!p) return HeapAlloc(g_heap, 0, n ? n : 1);
    return HeapReAlloc(g_heap, 0, p, n ? n : 1);
}
void atl_free(void* p) {
    if (!g_heap) g_heap = GetProcessHeap();
    if (p) HeapFree(g_heap, 0, p);
}

// 计数变量定义在此（runtime.c 声明 extern），保证 atlc.exe（不含 runtime.c）与生成程序都能链接
long long s_stat_str_count = 0;
static char s_probe_buf[64][24];
static long long s_probe_len[64];
static int s_probe_n = 0;
void atl_mem_probe_add(const char* s, size_t n) {
    if (__atomic_load_n(&s_probe_n, __ATOMIC_RELAXED) >= 64) return;
    int slot = __atomic_fetch_add(&s_probe_n, 1, __ATOMIC_RELAXED);
    if (slot >= 64) return;
    size_t m = n < 23 ? n : 23;
    for (size_t i = 0; i < m; i++) s_probe_buf[slot][i] = s[i];
    s_probe_buf[slot][m] = 0;
    s_probe_len[slot] = (long long)n;
}

char* atl_strdup(const char* s) {
    if (!s) return NULL;
    size_t n = atl_strlen(s);
    if (__atomic_load_n(&s_stat_str_count, __ATOMIC_RELAXED) > 1000000) atl_mem_probe_add(s, n);
    char* r = (char*)atl_malloc(n + 1);
    atl_memcpy(r, s, n + 1);
    return r;
}
char* atl_strndup(const char* s, size_t n) {
    char* r = (char*)atl_malloc(n + 1);
    atl_memcpy(r, s, n);
    r[n] = 0;
    return r;
}

// 内存块操作
void* atl_memcpy(void* dst, const void* src, size_t n) {
    char* d = (char*)dst;
    const char* s = (const char*)src;
    while (n--) *d++ = *s++;
    return dst;
}
void* atl_memset(void* dst, int c, size_t n) {
    char* d = (char*)dst;
    while (n--) *d++ = (char)c;
    return dst;
}
int atl_memcmp(const void* a, const void* b, size_t n) {
    const char* p = (const char*)a;
    const char* q = (const char*)b;
    while (n--) {
        if (*p != *q) return (int)(unsigned char)*p - (int)(unsigned char)*q;
        p++; q++;
    }
    return 0;
}
void* atl_memmove(void* dst, const void* src, size_t n) {
    char* d = (char*)dst;
    const char* s = (const char*)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else {
        d += n; s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

// 字符串操作
size_t atl_strlen(const char* s) {
    size_t n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}
int atl_strcmp(const char* a, const char* b) {
    if (!a) a = "";
    if (!b) b = "";
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
int atl_strncmp(const char* a, const char* b, size_t n) {
    if (!a || !b) return 0;
    while (n && *a && *a == *b) { a++; b++; n--; }
    if (!n) return 0;
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
char* atl_strcpy(char* dst, const char* src) {
    char* r = dst;
    if (!dst || !src) return dst;
    while ((*dst++ = *src++));
    return r;
}
char* atl_strncpy(char* dst, const char* src, size_t n) {
    size_t i = 0;
    if (!dst || !src) return dst;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = 0;
    return dst;
}
char* atl_strcat(char* dst, const char* src) {
    char* r = dst;
    while (*dst) dst++;
    while ((*dst++ = *src++));
    return r;
}
char* atl_strstr(const char* s, const char* sub) {
    if (!s || !sub) return NULL;
    if (!*sub) return (char*)s;
    const char* p = s;
    while (*p) {
        const char* a = p;
        const char* b = sub;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return (char*)p;
        p++;
    }
    return NULL;
}
char* atl_strchr(const char* s, int c) {
    if (!s) return NULL;
    while (*s) {
        if (*s == (char)c) return (char*)s;
        s++;
    }
    return c == 0 ? (char*)s : NULL;
}

// 字符分类
int atl_isdigit(int c) { return c >= '0' && c <= '9'; }
int atl_isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int atl_isalnum(int c) { return atl_isalpha(c) || atl_isdigit(c); }
int atl_isxdigit(int c) { return atl_isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int atl_isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }
int atl_toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
int atl_tolower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

// 数字解析
long long atl_strtoll(const char* s, char** end, int base) {
    const char* p = s;
    long long val = 0;
    int neg = 0;
    if (!s) { if (end) *end = (char*)s; return 0; }
    while (atl_isspace(*p)) p++;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    if (base == 0) {
        if (*p == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
        else if (*p == '0') { base = 8; p++; }
        else base = 10;
    } else if (base == 16 && *p == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
    }
    while (*p) {
        int d;
        if (atl_isdigit(*p)) d = *p - '0';
        else if (*p >= 'a' && *p <= 'z') d = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'Z') d = *p - 'A' + 10;
        else break;
        if (d >= base) break;
        val = val * base + d;
        p++;
    }
    if (end) *end = (char*)p;
    return neg ? -val : val;
}

long long atl_atoll(const char* s) {
    // 支持 "0x"/"0X" 前缀的十六进制（lexer 的整数() 调用），其余按十进制
    if (s && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        return atl_strtoll(s, NULL, 16);
    }
    return atl_strtoll(s, NULL, 10);
}

double atl_strtod(const char* s, char** end) {
    const char* p = s;
    double val = 0.0;
    double frac = 0.1;
    int neg = 0, has_frac = 0, has_exp = 0;
    long long exp = 0;
    int exp_neg = 0;
    if (!s) { if (end) *end = (char*)s; return 0.0; }
    while (atl_isspace(*p)) p++;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    while (atl_isdigit(*p)) { val = val * 10.0 + (*p - '0'); p++; }
    if (*p == '.') {
        p++; has_frac = 1;
        while (atl_isdigit(*p)) { val += (*p - '0') * frac; frac *= 0.1; p++; }
    }
    if (*p == 'e' || *p == 'E') {
        p++; has_exp = 1;
        if (*p == '-') { exp_neg = 1; p++; }
        else if (*p == '+') p++;
        while (atl_isdigit(*p)) { exp = exp * 10 + (*p - '0'); p++; }
        if (exp_neg) exp = -exp;
    }
    if (has_exp && exp != 0) {
        double factor = 1.0;
        long long e = exp < 0 ? -exp : exp;
        while (e--) factor *= 10.0;
        if (exp < 0) val /= factor;
        else val *= factor;
    }
    if (end) *end = (char*)p;
    return neg ? -val : val;
}

double atl_atof(const char* s) {
    return atl_strtod(s, NULL);
}

// 数字转字符串
int atl_itoa(long long v, char* buf, int base) {
    char tmp[64];
    int i = 0, n = 0;
    int neg = 0;
    uint64_t uv;
    if (base < 2 || base > 36) base = 10;
    if (v < 0 && base == 10) { neg = 1; uv = (uint64_t)(-v); }
    else uv = (uint64_t)v;
    if (uv == 0) tmp[i++] = '0';
    while (uv > 0) {
        int d = (int)(uv % (uint64_t)base);
        tmp[i++] = d < 10 ? '0' + d : 'a' + d - 10;
        uv /= (uint64_t)base;
    }
    if (neg) buf[n++] = '-';
    while (i > 0) buf[n++] = tmp[--i];
    buf[n] = 0;
    return n;
}

int atl_ftoa(double v, char* buf, int prec) {
    int n = 0;
    if (prec < 0) prec = 6;
    // 精度上限：double 有效位数约 17 位，30 位小数已远超精度，
    // 且调用方缓冲区（tmp[80]）装不下更大的精度（%.500000f 这类输入可栈溢出）
    if (prec > 30) prec = 30;
    // 特殊值处理
    if (v != v) { atl_strcpy(buf, "nan"); return 3; }
    if (v == v && (v - v) != 0.0) {
        atl_strcpy(buf, v < 0 ? "-inf" : "inf");
        return v < 0 ? 4 : 3;
    }
    // 负数
    if (v < 0) { buf[n++] = '-'; v = -v; }
    // 整数部分
    if (v < 1e18) {
        uint64_t ipart = (uint64_t)v;
        char ibuf[24];
        int ilen = 0;
        if (ipart == 0) ibuf[ilen++] = '0';
        while (ipart > 0) { ibuf[ilen++] = '0' + (int)(ipart % 10); ipart /= 10; }
        while (ilen > 0) buf[n++] = ibuf[--ilen];
        // 小数部分
        if (prec > 0) {
            buf[n++] = '.';
            double frac = v - (double)(uint64_t)v;
            for (int i = 0; i < prec; i++) {
                if (n >= 78) break;  // 防御：留出 NUL 和进位空间
                frac *= 10.0;
                int d = (int)frac;
                buf[n++] = '0' + d;
                frac -= d;
            }
            // 四舍五入
            if (frac + 1e-9 >= 0.5) {
                int pos = n - 1;
                while (pos >= 0) {
                    if (buf[pos] == '.' || buf[pos] == '-') { pos--; continue; }
                    if (buf[pos] < '9') { buf[pos]++; break; }
                    buf[pos] = '0'; pos--;
                }
                if (pos < 0) {
                    // 全部进位（如 9.99 → 10.00）：在开头（负号之后）插入 '1'
                    int shift = (buf[0] == '-') ? 1 : 0;
                    for (int k = n; k > shift; k--) buf[k] = buf[k - 1];
                    buf[shift] = '1';
                    n++;
                }
            }
        }
    } else {
        // 大数 (≥1e18): 科学计数法 d.dddddd e±xx(不再占位 "inf")
        double t = v;
        int e10 = 0;
        while (t >= 10.0) { t *= 0.1; e10++; }
        // t ∈ [1,10), 输出整数位(1 位)
        uint64_t ip = (uint64_t)t;
        buf[n++] = '0' + (int)ip;
        double frac = t - (double)ip;
        if (prec > 0) {
            buf[n++] = '.';
            for (int i = 0; i < prec; i++) {
                if (n >= 78) break;  // 防御：留出 NUL 和进位空间
                frac *= 10.0;
                int d = (int)frac;
                buf[n++] = '0' + d;
                frac -= d;
            }
            // 四舍五入（小数位进位; 全进位时 9.999…→1.000… 且 e10+1）
            if (frac + 1e-9 >= 0.5) {
                int pos = n - 1;
                while (pos >= 0) {
                    if (buf[pos] == '.' || buf[pos] == '-') { pos--; continue; }
                    if (buf[pos] < '9') { buf[pos]++; break; }
                    buf[pos] = '0'; pos--;
                }
                if (pos < 0) {
                    int shift = (buf[0] == '-') ? 1 : 0;
                    for (int k = n; k > shift; k--) buf[k] = buf[k - 1];
                    buf[shift] = '1';
                    n++;
                    e10++;
                }
            }
        }
        buf[n++] = 'e';
        if (e10 >= 0) buf[n++] = '+'; else { buf[n++] = '-'; e10 = -e10; }
        char ebuf[12]; int ei = 0;
        if (e10 == 0) ebuf[ei++] = '0';
        while (e10 > 0) { ebuf[ei++] = '0' + (e10 % 10); e10 /= 10; }
        while (ei > 0) buf[n++] = ebuf[--ei];
    }
    buf[n] = 0;
    return n;
}

// 格式化（简化版 vsnprintf）
// 支持：%d %i %u %lld %llu %s %c %x %X %f %g %p %% %.Ns %.Nf %0Nd %-Ns
int atl_vsnprintf(char* buf, size_t n, const char* fmt, va_list ap) {
    size_t pos = 0;
    if (!buf || n == 0) return 0;
    n--; // 保留结尾 \0
    while (*fmt && pos < n) {
        if (*fmt != '%') { buf[pos++] = *fmt++; continue; }
        fmt++; // skip %
        // flags
        int flag_zero = 0, flag_left = 0, flag_plus = 0, flag_space = 0, flag_hash = 0;
        for (;;) {
            if (*fmt == '-') { flag_left = 1; fmt++; }
            else if (*fmt == '0') { flag_zero = 1; fmt++; }
            else if (*fmt == '+') { flag_plus = 1; fmt++; }
            else if (*fmt == ' ') { flag_space = 1; fmt++; }
            else if (*fmt == '#') { flag_hash = 1; fmt++; }
            else break;
        }
        // width
        int width = 0;
        if (*fmt == '*') { width = va_arg(ap, int); fmt++; }
        else while (atl_isdigit(*fmt)) { width = width * 10 + (*fmt - '0'); fmt++; }
        // precision
        int prec = -1;
        if (*fmt == '.') {
            fmt++; prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (atl_isdigit(*fmt)) { prec = prec * 10 + (*fmt - '0'); fmt++; }
        }
        // length
        int is_long = 0, is_longlong = 0, is_size_t = 0;
        if (*fmt == 'l') { fmt++; if (*fmt == 'l') { is_longlong = 1; fmt++; } else is_long = 1; }
        else if (*fmt == 'h') { fmt++; if (*fmt == 'h') fmt++; }
        else if (*fmt == 'I') {
            fmt++;
            if (*fmt == '6' && fmt[1] == '4') { is_longlong = 1; fmt += 2; }
            else if (*fmt == '3' && fmt[1] == '2') { fmt += 2; }
            else is_size_t = 1;
        }
        else if (*fmt == 'z') { is_size_t = 1; fmt++; }

        // specifier
        char spec = *fmt;
        if (spec == 0) break;
        fmt++;

        char tmp[80];
        int tlen = 0;
        const char* sval = NULL;

        switch (spec) {
            case '%': { buf[pos++] = '%'; continue; }
            case 'c': {
                int c = va_arg(ap, int);
                tmp[0] = (char)c; tmp[1] = 0; tlen = 1;
                sval = tmp;
                break;
            }
            case 's': {
                sval = va_arg(ap, const char*);
                if (!sval) sval = "(null)";
                size_t slen = atl_strlen(sval);
                if (prec >= 0 && (size_t)prec < slen) slen = (size_t)prec;
                // 直接写入（考虑 width）
                if (!flag_left && (int)slen < width) {
                    while ((int)slen < width && pos < n) { buf[pos++] = ' '; width--; }
                }
                for (size_t i = 0; i < slen && pos < n; i++) buf[pos++] = sval[i];
                if (flag_left && (int)slen < width) {
                    while ((int)slen < width && pos < n) { buf[pos++] = ' '; width--; }
                }
                continue;
            }
            case 'd': case 'i': {
                long long v;
                if (is_longlong || is_size_t) v = va_arg(ap, long long);
                else if (is_long) v = (long long)va_arg(ap, long);
                else v = (long long)va_arg(ap, int);
                tlen = atl_itoa(v, tmp, 10);
                sval = tmp;
                // sign
                if (v >= 0) {
                    if (flag_plus) { tmp[tlen+1] = 0; atl_memmove(tmp+1, tmp, tlen+1); tmp[0] = '+'; tlen++; }
                    else if (flag_space) { tmp[tlen+1] = 0; atl_memmove(tmp+1, tmp, tlen+1); tmp[0] = ' '; tlen++; }
                }
                break;
            }
            case 'u': {
                uint64_t v;
                if (is_longlong || is_size_t) v = (uint64_t)va_arg(ap, unsigned long long);
                else if (is_long) v = (uint64_t)va_arg(ap, unsigned long);
                else v = (uint64_t)va_arg(ap, unsigned int);
                // 用 atl_itoa 处理正数
                tlen = atl_itoa((long long)v, tmp, 10);
                sval = tmp;
                break;
            }
            case 'x': case 'X': {
                uint64_t v;
                if (is_longlong || is_size_t) v = (uint64_t)va_arg(ap, unsigned long long);
                else if (is_long) v = (uint64_t)va_arg(ap, unsigned long);
                else v = (uint64_t)va_arg(ap, unsigned int);
                tlen = atl_itoa((long long)v, tmp, 16);
                if (spec == 'X') for (int i = 0; i < tlen; i++) tmp[i] = atl_toupper(tmp[i]);
                if (flag_hash && v != 0) {
                    tmp[tlen+2] = 0; atl_memmove(tmp+2, tmp, tlen+1);
                    tmp[0] = '0'; tmp[1] = spec; tlen += 2;
                }
                sval = tmp;
                break;
            }
            case 'p': {
                void* p = va_arg(ap, void*);
                uint64_t v = (uint64_t)(uintptr_t)p;
                tmp[0] = '0'; tmp[1] = 'x';
                tlen = atl_itoa((long long)v, tmp + 2, 16) + 2;
                sval = tmp;
                break;
            }
            case 'f': case 'F': {
                double v = va_arg(ap, double);
                tlen = atl_ftoa(v, tmp, prec < 0 ? 6 : prec);
                sval = tmp;
                if (v >= 0) {
                    if (flag_plus) { tmp[tlen+1] = 0; atl_memmove(tmp+1, tmp, tlen+1); tmp[0] = '+'; tlen++; }
                    else if (flag_space) { tmp[tlen+1] = 0; atl_memmove(tmp+1, tmp, tlen+1); tmp[0] = ' '; tlen++; }
                }
                break;
            }
            case 'g': case 'G': {
                double v = va_arg(ap, double);
                // 简化 %g：用 %f 表示，去掉尾随零
                tlen = atl_ftoa(v, tmp, prec < 0 ? 6 : prec);
                // 去掉尾随零
                int dot = -1;
                for (int i = 0; i < tlen; i++) if (tmp[i] == '.') dot = i;
                if (dot >= 0) {
                    int last = tlen - 1;
                    while (last > dot && tmp[last] == '0') tmp[last--] = 0;
                    if (tmp[last] == '.') tmp[last] = 0;
                    tlen = atl_strlen(tmp);
                }
                sval = tmp;
                if (v >= 0) {
                    if (flag_plus) { tmp[tlen+1] = 0; atl_memmove(tmp+1, tmp, tlen+1); tmp[0] = '+'; tlen++; }
                    else if (flag_space) { tmp[tlen+1] = 0; atl_memmove(tmp+1, tmp, tlen+1); tmp[0] = ' '; tlen++; }
                }
                break;
            }
            default:
                // 未知格式，原样输出
                buf[pos++] = '%'; buf[pos++] = spec;
                continue;
        }

        // 处理 width 和 padding（对于 d/i/u/x/X/p/f/g）
        if (sval) {
            int slen = tlen;
            if (flag_zero && !flag_left && prec < 0) {
                // 零填充（在符号后）
                int sign_len = 0;
                if (sval[0] == '-' || sval[0] == '+' || sval[0] == ' ') sign_len = 1;
                int pad = width - slen;
                if (pad > 0) {
                    // 先输出符号
                    for (int i = 0; i < sign_len && pos < n; i++) buf[pos++] = sval[i];
                    while (pad > 0 && pos < n) { buf[pos++] = '0'; pad--; }
                    for (int i = sign_len; i < slen && pos < n; i++) buf[pos++] = sval[i];
                    continue;
                }
            }
            if (!flag_left && slen < width) {
                while (slen < width && pos < n) { buf[pos++] = ' '; width--; }
            }
            for (int i = 0; i < slen && pos < n; i++) buf[pos++] = sval[i];
            if (flag_left && slen < width) {
                while (slen < width && pos < n) { buf[pos++] = ' '; width--; }
            }
        }
    }
    buf[pos] = 0;
    return (int)pos;
}

int atl_snprintf(char* buf, size_t n, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = atl_vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}

// 系统调用封装
void atl_sys_exit(int code) {
    ExitProcess((DWORD)code);
}
void atl_sys_sleep(long long ms) {
    Sleep((DWORD)ms);
}
void* atl_sys_heap_alloc(size_t size) {
    if (!g_heap) g_heap = GetProcessHeap();
    return HeapAlloc(g_heap, 0, size ? size : 1);
}
void* atl_sys_heap_realloc(void* p, size_t size) {
    if (!g_heap) g_heap = GetProcessHeap();
    if (!p) return HeapAlloc(g_heap, 0, size ? size : 1);
    return HeapReAlloc(g_heap, 0, p, size ? size : 1);
}
void atl_sys_heap_free(void* p) {
    if (g_heap && p) HeapFree(g_heap, 0, p);
}
long long atl_sys_millis(void) {
    return (long long)GetTickCount64();
}
long long atl_sys_micros(void) {
    static LARGE_INTEGER freq;
    static int freq_init = 0;
    LARGE_INTEGER c;
    if (!freq_init) {
        if (!QueryPerformanceFrequency(&freq)) freq.QuadPart = 0;
        freq_init = 1;
    }
    if (!QueryPerformanceCounter(&c) || freq.QuadPart <= 0) {
        return atl_sys_millis() * 1000;
    }
    return (long long)(c.QuadPart * 1000000LL / freq.QuadPart);
}

// I/O
static HANDLE g_stdout = NULL;
static HANDLE g_stderr = NULL;
static HANDLE g_stdin = NULL;

static void init_stdio(void) {
    if (!g_stdout) g_stdout = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!g_stderr) g_stderr = GetStdHandle(STD_ERROR_HANDLE);
    if (!g_stdin) g_stdin = GetStdHandle(STD_INPUT_HANDLE);
}

void atl_sys_write_stdout(const char* buf, size_t len) {
    if (!g_stdout) init_stdio();
    DWORD written = 0;
    WriteFile(g_stdout, buf, (DWORD)len, &written, NULL);
}
void atl_sys_write_stderr(const char* buf, size_t len) {
    if (!g_stderr) init_stdio();
    DWORD written = 0;
    WriteFile(g_stderr, buf, (DWORD)len, &written, NULL);
}
size_t atl_sys_read_stdin(char* buf, size_t len) {
    if (!g_stdin) init_stdio();
    DWORD read = 0;
    if (ReadFile(g_stdin, buf, (DWORD)len, &read, NULL)) return (size_t)read;
    return 0;
}

// 文件
void* atl_sys_file_open(const char* path, int write, int create) {
    DWORD access = write ? GENERIC_WRITE : GENERIC_READ;
    DWORD disp = OPEN_EXISTING;
    if (create) {
        if (write) disp = CREATE_ALWAYS;
        else disp = OPEN_ALWAYS;
    }
    // UTF-8 → UTF-16 后 CreateFileW:CreateFileA 按 ANSI 代码页解释路径。
    int wlen = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    if (wlen <= 0) return NULL;
    wchar_t wpath[1024];
    if ((size_t)wlen > 1024) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, wlen);
    return CreateFileW(wpath, access, FILE_SHARE_READ | 2, NULL, disp, FILE_ATTRIBUTE_NORMAL, NULL);
}
void atl_sys_file_close(void* handle) {
    if (handle) CloseHandle(handle);
}
size_t atl_sys_file_write(void* handle, const char* buf, size_t len) {
    DWORD written = 0;
    if (!WriteFile(handle, buf, (DWORD)len, &written, NULL)) return 0;
    return (size_t)written;
}
size_t atl_sys_file_read(void* handle, char* buf, size_t len) {
    DWORD read = 0;
    if (!ReadFile(handle, buf, (DWORD)len, &read, NULL)) return 0;
    return (size_t)read;
}
long long atl_sys_file_size(void* handle) {
    LARGE_INTEGER sz;
    sz.QuadPart = 0;
    if (GetFileSizeEx(handle, &sz)) return (long long)sz.QuadPart;
    return 0;
}
int atl_sys_file_seek(void* handle, long long offset, int origin) {
    LARGE_INTEGER li;
    li.QuadPart = (int64_t)offset;
    DWORD high = li.u.HighPart;
    DWORD low = SetFilePointer(handle, (LONG)li.u.LowPart, (PLONG)&high, (DWORD)origin);
    return (low == 0xFFFFFFFF && high == 0xFFFFFFFF) ? -1 : 0;
}

// 控制台
void atl_sys_console_utf8(void) {
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);
}

// 兼容性：提供 libc 函数名别名（通过宏在 common.c/runtime.c 中替换）

// 错误输出辅助
void atl_fprintf_stderr(const char* fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = atl_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) atl_sys_write_stderr(buf, (size_t)n);
}
void atl_vfprintf_stderr(const char* fmt, va_list ap) {
    char buf[2048];
    int n = atl_vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n > 0) atl_sys_write_stderr(buf, (size_t)n);
}
