#pragma once
#include <stdint.h>
#include <stddef.h>

#include <stdarg.h>

void* atl_malloc(size_t n);
void* atl_realloc(void* p, size_t n);
void  atl_free(void* p);
char* atl_strdup(const char* s);
char* atl_strndup(const char* s, size_t n);

void* atl_memcpy(void* dst, const void* src, size_t n);
void* atl_memset(void* dst, int c, size_t n);
int   atl_memcmp(const void* a, const void* b, size_t n);
void* atl_memmove(void* dst, const void* src, size_t n);

size_t atl_strlen(const char* s);
int    atl_strcmp(const char* a, const char* b);
int    atl_strncmp(const char* a, const char* b, size_t n);
char*  atl_strcpy(char* dst, const char* src);
char*  atl_strncpy(char* dst, const char* src, size_t n);
char*  atl_strcat(char* dst, const char* src);
char*  atl_strstr(const char* s, const char* sub);
char*  atl_strchr(const char* s, int c);

long long atl_atoll(const char* s);
double    atl_atof(const char* s);
long long atl_strtoll(const char* s, char** end, int base);
double    atl_strtod(const char* s, char** end);

int atl_itoa(long long v, char* buf, int base);
int atl_ftoa(double v, char* buf, int prec);

int atl_vsnprintf(char* buf, size_t n, const char* fmt, va_list ap);
int atl_snprintf(char* buf, size_t n, const char* fmt, ...);

int atl_isalnum(int c);
int atl_isalpha(int c);
int atl_isdigit(int c);
int atl_isxdigit(int c);
int atl_isspace(int c);
int atl_toupper(int c);
int atl_tolower(int c);

void  atl_sys_exit(int code);
void  atl_sys_sleep(long long ms);
void* atl_sys_heap_alloc(size_t size);
void* atl_sys_heap_realloc(void* p, size_t size);
void  atl_sys_heap_free(void* p);
long long atl_sys_millis(void);
long long atl_sys_micros(void);

void  atl_sys_write_stdout(const char* buf, size_t len);
void  atl_sys_write_stderr(const char* buf, size_t len);
size_t atl_sys_read_stdin(char* buf, size_t len);

void* atl_sys_file_open(const char* path, int write, int create);
void  atl_sys_file_close(void* handle);
size_t atl_sys_file_write(void* handle, const char* buf, size_t len);
size_t atl_sys_file_read(void* handle, char* buf, size_t len);
long long atl_sys_file_size(void* handle);
int   atl_sys_file_seek(void* handle, long long offset, int origin);

void  atl_sys_console_utf8(void);

void atl_lib_init(void);

void atl_fprintf_stderr(const char* fmt, ...);
void atl_vfprintf_stderr(const char* fmt, va_list ap);
