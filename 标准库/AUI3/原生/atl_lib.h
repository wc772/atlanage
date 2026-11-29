// atl_lib.h - 自实现 libc 替代函数（不依赖任何 C 运行时）
// 阶段二：脱离 libc，直接调用 kernel32 API
#pragma once
#include <stdint.h>
#include <stddef.h>

// ===== va_list（用编译器内置，不依赖 libc）=====
#include <stdarg.h>

// ===== 内存（基于 kernel32 HeapAlloc）=====
void* atl_malloc(size_t n);
void* atl_realloc(void* p, size_t n);
void  atl_free(void* p);
char* atl_strdup(const char* s);
char* atl_strndup(const char* s, size_t n);

// ===== 内存块操作 =====
void* atl_memcpy(void* dst, const void* src, size_t n);
void* atl_memset(void* dst, int c, size_t n);
int   atl_memcmp(const void* a, const void* b, size_t n);
void* atl_memmove(void* dst, const void* src, size_t n);

// ===== 字符串操作 =====
size_t atl_strlen(const char* s);
int    atl_strcmp(const char* a, const char* b);
int    atl_strncmp(const char* a, const char* b, size_t n);
char*  atl_strcpy(char* dst, const char* src);
char*  atl_strncpy(char* dst, const char* src, size_t n);
char*  atl_strcat(char* dst, const char* src);
char*  atl_strstr(const char* s, const char* sub);
char*  atl_strchr(const char* s, int c);

// ===== 数字解析 =====
long long atl_atoll(const char* s);
double    atl_atof(const char* s);
long long atl_strtoll(const char* s, char** end, int base);
double    atl_strtod(const char* s, char** end);

// ===== 数字转字符串 =====
int atl_itoa(long long v, char* buf, int base);
int atl_ftoa(double v, char* buf, int prec);

// ===== 格式化 =====
int atl_vsnprintf(char* buf, size_t n, const char* fmt, va_list ap);
int atl_snprintf(char* buf, size_t n, const char* fmt, ...);

// ===== 字符分类 =====
int atl_isalnum(int c);
int atl_isalpha(int c);
int atl_isdigit(int c);
int atl_isxdigit(int c);
int atl_isspace(int c);
int atl_toupper(int c);
int atl_tolower(int c);

// ===== 系统调用封装（kernel32 API）=====
void  atl_sys_exit(int code);
void  atl_sys_sleep(long long ms);
void* atl_sys_heap_alloc(size_t size);
void* atl_sys_heap_realloc(void* p, size_t size);
void  atl_sys_heap_free(void* p);
long long atl_sys_millis(void);
long long atl_sys_micros(void);

// I/O
void  atl_sys_write_stdout(const char* buf, size_t len);
void  atl_sys_write_stderr(const char* buf, size_t len);
size_t atl_sys_read_stdin(char* buf, size_t len);

// 文件
void* atl_sys_file_open(const char* path, int write, int create);
void  atl_sys_file_close(void* handle);
size_t atl_sys_file_write(void* handle, const char* buf, size_t len);
size_t atl_sys_file_read(void* handle, char* buf, size_t len);
long long atl_sys_file_size(void* handle);
int   atl_sys_file_seek(void* handle, long long offset, int origin);

// 控制台
void  atl_sys_console_utf8(void);

// 运行时初始化
void atl_lib_init(void);

// ===== 错误输出辅助 =====
void atl_fprintf_stderr(const char* fmt, ...);
void atl_vfprintf_stderr(const char* fmt, va_list ap);
