// C 对照版: 与 bench_precise_at.at 同形的 13 个 workload
// 编译: gcc -O2 -o bench_precise_c.exe bench_precise_c.c
// 计时: QueryPerformanceCounter -> 微秒, 与 AT 的 微秒时间() 同一把尺子。
// 关于 volatile: 诊断组 (loop_empty / loop_sum_global / loop_sum_local) 的循环
//   折叠成闭式公式或干脆删除, 就测不到"循环机制开销"本身。真实组保持朴素写法,
//   让 gcc 自由优化 (这正是 C 的真实能力)。

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static long long now_us(void) {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (long long)((c.QuadPart * 1000000LL) / f.QuadPart);
}

static long long fib_fn(long long n) {
    if (n <= 1) return n;
    return fib_fn(n - 1) + fib_fn(n - 2);
}

static long long empty_fn(void) { return 0; }

/* 局部变量版累加; volatile 阻止闭式优化 */
static long long sum_local(long long n) {
    volatile long long s = 0;
    for (volatile long long i = 0; i < n; i = i + 1) {
        s = s + i;
    }
    return s;
}

/* 简易开放寻址哈希表, 键为 "键%d" 的字节串 */
#define DICT_CAP 262144
static char  *g_keys[DICT_CAP];
static long long g_vals[DICT_CAP];

static unsigned hash_str(const char *s) {
    unsigned h = 2166136261u;
    while (*s) { h ^= (unsigned char)*s++; h *= 16777619u; }
    return h;
}

static void dict_put(const char *k, long long v) {
    unsigned h = hash_str(k) & (DICT_CAP - 1);
    while (g_keys[h]) {
        if (strcmp(g_keys[h], k) == 0) { g_vals[h] = v; return; }
        h = (h + 1) & (DICT_CAP - 1);
    }
    g_keys[h] = _strdup(k);
    g_vals[h] = v;
}

static int dict_has(const char *k) {
    unsigned h = hash_str(k) & (DICT_CAP - 1);
    while (g_keys[h]) {
        if (strcmp(g_keys[h], k) == 0) return 1;
        h = (h + 1) & (DICT_CAP - 1);
    }
    return 0;
}

int main(void) {
    long long t;

    /* ---------- [0] 计时器自身开销 ---------- */
    t = now_us();
    {
        volatile long long sink = 0;
        for (int i = 0; i < 1000; i++) sink = now_us();
    }
    printf("PERF timer_overhead_1k=%lld\n", now_us() - t);

    /* ---------- [1] 空循环 1e7 ---------- */
    t = now_us();
    {
        volatile long long i = 0;
        for (; i < 10000000; i = i + 1) { }
    }
    printf("PERF loop_empty_1e7=%lld\n", now_us() - t);

    /* ---------- [2] 累加 1e7 (全局 volatile) ---------- */
    t = now_us();
    {
        volatile long long s = 0, i = 0;
        for (; i < 10000000; i = i + 1) { s = s + i; }
    }
    printf("PERF loop_sum_global_1e7=%lld\n", now_us() - t);

    /* ---------- [3] 累加 1e7 (局部 volatile) ---------- */
    t = now_us();
    {
        long long r = sum_local(10000000);
        if (r < 0) printf("dummy");
    }
    printf("PERF loop_sum_local_1e7=%lld\n", now_us() - t);

    /* ---------- [4] fib(32) ---------- */
    t = now_us();
    {
        long long f = fib_fn(32);
        if (f < 0) printf("dummy");
    }
    printf("PERF fib32=%lld\n", now_us() - t);

    /* ---------- [5] 乘模 1e6 ---------- */
    t = now_us();
    {
        long long r = 0;
        for (long long i = 0; i < 1000000; i = i + 1) {
            r = (r * 7 + 13) % 1000003;
        }
        if (r < 0) printf("dummy");
    }
    printf("PERF mulmod_1e6=%lld\n", now_us() - t);

    /* ---------- [6] 浮点累加 1e6 ---------- */
    t = now_us();
    {
        double f = 0.0;
        for (long long i = 0; i < 1000000; i = i + 1) { f = f + 1.5; }
        if (f < 0.0) printf("dummy");
    }
    printf("PERF dbladd_1e6=%lld\n", now_us() - t);

    /* ---------- [7] 分支 1e7 ---------- */
    t = now_us();
    {
        long long a = 0, b = 0;
        for (long long i = 0; i < 10000000; i = i + 1) {
            if (i % 2 == 0) a = a + i; else b = b + i;
        }
        if (a + b < 0) printf("dummy");
    }
    printf("PERF branch_1e7=%lld\n", now_us() - t);

    /* ---------- [8] 空函数调用 1e6 ---------- */
    t = now_us();
    {
        long long acc = 0;
        for (long long i = 0; i < 1000000; i = i + 1) { acc += empty_fn(); }
        if (acc < 0) printf("dummy");
    }
    printf("PERF call_1e6=%lld\n", now_us() - t);

    /* ---------- [9] 字符串拼接 3e4 (朴素 O(n^2), 与 AT 同形) ---------- */
    t = now_us();
    {
        size_t cap = 2;
        char *s = (char *)malloc(cap);
        s[0] = '\0';
        for (int i = 0; i < 30000; i++) {
            size_t len = strlen(s);
            char *ns = (char *)malloc(len + 2);
            memcpy(ns, s, len);
            ns[len] = 'a';
            ns[len + 1] = '\0';
            free(s);
            s = ns;
        }
        if (strlen(s) != 30000) printf("dummy");
        free(s);
        (void)cap;
    }
    printf("PERF concat_3e4=%lld\n", now_us() - t);

    /* ---------- [10] 列表 添加+遍历 5e5 ---------- */
    t = now_us();
    {
        size_t cap = 1024, len = 0;
        long long *v = (long long *)malloc(cap * sizeof(long long));
        for (long long i = 0; i < 500000; i++) {
            if (len == cap) { cap *= 2; v = (long long *)realloc(v, cap * sizeof(long long)); }
            v[len++] = i;
        }
        long long sum = 0;
        for (size_t j = 0; j < len; j++) { sum += v[j]; }
        if (sum < 0) printf("dummy");
        free(v);
    }
    printf("PERF list_5e5=%lld\n", now_us() - t);

    /* ---------- [11] 字典 插入+查找 1e5 ---------- */
    t = now_us();
    {
        char buf[32];
        for (long long i = 0; i < 100000; i++) {
            snprintf(buf, sizeof(buf), "\xe9\x94\xae%lld", i);   /* "键" + i */
            dict_put(buf, i);
        }
        long long hit = 0;
        for (long long k = 0; k < 100000; k++) {
            snprintf(buf, sizeof(buf), "\xe9\x94\xae%lld", k);
            if (dict_has(buf)) hit++;
        }
        if (hit != 100000) printf("dummy");
    }
    printf("PERF dict_1e5=%lld\n", now_us() - t);

    /* ---------- [12] 嵌套循环 5000x5000 = 25M ---------- */
    t = now_us();
    {
        long long n = 0;
        for (long long i = 0; i < 5000; i++) {
            for (long long j = 0; j < 5000; j++) {
                n = n + i * j;
            }
        }
        if (n < 0) printf("dummy");
    }
    printf("PERF nest_25M=%lld\n", now_us() - t);

    /* ---------- [13] 插入排序 1024 ---------- */
    t = now_us();
    {
        long long arr[1024];
        long long seed = 12345;
        for (int i = 0; i < 1024; i++) {
            seed = (seed * 1103515245LL + 12345) % 2147483647LL;
            arr[i] = seed % 1000;
        }
        for (int k = 1; k < 1024; k++) {
            long long key = arr[k];
            int j = k - 1;
            int pos = k;
            while (j >= 0) {
                if (arr[j] > key) { arr[j + 1] = arr[j]; pos = j; j--; }
                else { j = -1; }
            }
            arr[pos] = key;
        }
        printf("PERF sort_1k=%lld\n", now_us() - t);
        printf("校验: sort0=%lld\n", arr[0]);
    }

    printf("DONE\n");
    return 0;
}
