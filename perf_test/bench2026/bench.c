// C 基准（gcc -O2）— 与 AT/Go/Python/R 同算法同 N
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static long long now_us(void){
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (long long)(c.QuadPart * 1000000 / f.QuadPart);
}
static long long fib(int n){ return n < 2 ? n : fib(n-1) + fib(n-2); }

int main(int argc, char** argv){
    // N 从命令行取(默认 2000 万), 防止 -O2 把循环常量折叠掉导致计时失真
    long long N1 = (argc > 1) ? atoll(argv[1]) : 20000000LL;
    long long N2 = N1, N3 = 100000LL, N4 = N1 / 10;
    long long t0, t1;

    t0 = now_us();
    long long s1 = 0;
    for (long long i = 0; i < N1; i++) s1 += i;
    t1 = now_us();
    printf("int_loop|%lld|%lld\n", t1 - t0, s1);

    t0 = now_us();
    double f = 1.5;
    for (long long j = 0; j < N2; j++) f += 0.25;
    t1 = now_us();
    printf("float_loop|%lld|%.1f\n", t1 - t0, f);

    t0 = now_us();
    long long fb = fib(28);
    t1 = now_us();
    printf("fib28|%lld|%lld\n", t1 - t0, fb);

    // 字符串拼接：每次产生新串（与 AT 的 str = str + "x" 同语义）
    t0 = now_us();
    char* s = (char*)malloc(1);
    s[0] = '\0';
    for (long long k = 0; k < N3; k++){
        s = (char*)realloc(s, (size_t)k + 2);
        strcat(s, "x");
    }
    size_t slen = strlen(s);
    t1 = now_us();
    printf("string_concat|%lld|%zu\n", t1 - t0, slen);
    free(s);

    t0 = now_us();
    long long* arr = (long long*)malloc((size_t)N4 * sizeof(long long));
    for (long long m = 0; m < N4; m++) arr[m] = m;
    long long s5 = 0;
    for (long long p = 0; p < N4; p++) s5 += arr[p];
    t1 = now_us();
    printf("list_ops|%lld|%lld\n", t1 - t0, s5);
    free(arr);

    printf("DONE\n");
    return 0;
}
