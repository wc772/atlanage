/* bench_hires.c - native C baseline for Atlanage hires benchmark (gcc -O2)
 * Same workloads as bench_hires.at, scaled x10~x20 for high-resolution timing.
 * NOTE: fib/empty are noinline + asm barrier so gcc -O2 cannot convert the
 * recursion to an iterative algorithm or inline away the calls.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

__attribute__((noinline)) static long long fib(long long n) {
    asm volatile("" ::: "memory");
    return n <= 1 ? n : fib(n - 1) + fib(n - 2);
}
__attribute__((noinline)) static long long empty(void) { asm volatile("" ::: "memory"); return 0; }

static double now_ms(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static void emit(const char *name, double t1, double t2) {
    printf("PERF %s=%.1f\n", name, t2 - t1);
}

int main(void) {
    double t1, t2;

    /* [1] fib(34) recursion */
    t1 = now_ms();
    long long f = fib(34);
    t2 = now_ms();
    emit("fib34", t1, t2);

    /* [2] int loop 5e7 */
    t1 = now_ms();
    long long sum = 0;
    for (long long i = 0; i < 50000000; i++) { sum += i; asm volatile("" ::: "memory"); }
    t2 = now_ms();
    emit("sum5e7", t1, t2);

    /* [3] mul+mod 5e6 */
    t1 = now_ms();
    long long r3 = 0;
    for (long long i = 0; i < 5000000; i++) r3 = (r3 * 7 + 13) % 1000003;
    t2 = now_ms();
    emit("mulmod5e6", t1, t2);

    /* [4] double add 1e7 */
    t1 = now_ms();
    double f4 = 0.0;
    for (long long i = 0; i < 20000000; i++) f4 += 1.5;
    t2 = now_ms();
    emit("dbladd2e7", t1, t2);

    /* [5] branch 5e7 */
    t1 = now_ms();
    long long a5 = 0, b5 = 0;
    for (long long i = 0; i < 100000000; i++) { if (i % 2 == 0) a5 += i; else b5 += i; }
    t2 = now_ms();
    emit("branch1e8", t1, t2);

    /* [6] empty call 1e7 */
    t1 = now_ms();
    long long x6 = 0;
    for (long long i = 0; i < 30000000; i++) x6 += empty();
    t2 = now_ms();
    emit("call3e7", t1, t2);

    /* [7] str concat 3e5 - naive malloc+copy each iteration */
    t1 = now_ms();
    size_t len = 0;
    char *s = NULL;
    for (long long i = 0; i < 300000; i++) {
        char *t = malloc(len + 2);
        if (s) { memcpy(t, s, len); free(s); }
        t[len] = 'a';
        t[len + 1] = 0;
        s = t;
        len++;
    }
    free(s);
    t2 = now_ms();
    emit("concat3e5", t1, t2);

    /* [8] list add 5e5 + walk (realloc array) */
    t1 = now_ms();
    size_t cap = 0, n = 0;
    long long *arr = NULL;
    for (long long i = 0; i < 500000; i++) {
        if (n == cap) { cap = cap ? cap * 2 : 64; arr = realloc(arr, cap * sizeof(long long)); }
        arr[n++] = i;
    }
    long long s8 = 0;
    for (size_t j = 0; j < n; j++) s8 += arr[j];
    free(arr);
    t2 = now_ms();
    emit("list5e5", t1, t2);

    /* [9] dict 1e5 - djb2 open-addressing hash map (string keys) */
    t1 = now_ms();
    typedef struct { char* k; long long v; } KV;
    size_t hcap = 1 << 20, hused = 0;
    KV* htab = calloc(hcap, sizeof(KV));
    for (long long i = 0; i < 100000; i++) {
        char kbuf[32];
        sprintf(kbuf, "key%lld", i);
        size_t h = 5381;
        for (char* p = kbuf; *p; p++) h = (h * 33) ^ (unsigned char)*p;
        size_t idx = h & (hcap - 1);
        while (htab[idx].k != NULL && strcmp(htab[idx].k, kbuf) != 0) idx = (idx + 1) & (hcap - 1);
        if (htab[idx].k == NULL) { htab[idx].k = strdup(kbuf); hused++; }
        htab[idx].v = i;
    }
    long long dhits = 0;
    for (long long i = 0; i < 100000; i++) {
        char kbuf[32];
        sprintf(kbuf, "key%lld", i);
        size_t h = 5381;
        for (char* p = kbuf; *p; p++) h = (h * 33) ^ (unsigned char)*p;
        size_t idx = h & (hcap - 1);
        while (htab[idx].k != NULL && strcmp(htab[idx].k, kbuf) != 0) idx = (idx + 1) & (hcap - 1);
        if (htab[idx].k != NULL) dhits++;
    }
    for (size_t i = 0; i < hcap; i++) free(htab[i].k);
    free(htab);
    t2 = now_ms();
    emit("dict1e5", t1, t2);

    /* [10] nested loop 2000x2000 = 4M */
    t1 = now_ms();
    long long s10 = 0;
    for (long long i = 0; i < 5000; i++)
        for (long long j = 0; j < 5000; j++) { s10 += i * j; asm volatile("" ::: "memory"); }
    t2 = now_ms();
    emit("nest25M", t1, t2);

    /* [11] insertion sort 1024 (list/array read-write + loops) */
    t1 = now_ms();
    long long sarr[1024];
    unsigned long long seed = 12345;
    for (long long i = 0; i < 1024; i++) {
        seed = (seed * 1103515245ULL + 12345ULL) % 2147483647ULL;
        sarr[i] = (long long)(seed % 1000);
    }
    for (long long k = 1; k < 1024; k++) {
        long long key = sarr[k];
        long long j = k - 1;
        while (j >= 0 && sarr[j] > key) { sarr[j + 1] = sarr[j]; j--; asm volatile("" ::: "memory"); }
        sarr[j + 1] = key;
    }
    t2 = now_ms();
    emit("sort1k", t1, t2);
    long long sortsum = 0;
    for (long long i = 0; i < 1024; i++) sortsum += sarr[i];

    /* [12] string build 2000x10 chars (same O(n^2) concat semantics) */
    t1 = now_ms();
    char *s12 = (char *)malloc(65536);
    s12[0] = 0;
    for (long long i = 0; i < 2000; i++) strcat(s12, "0123456789");
    t2 = now_ms();
    emit("strbuild20k", t1, t2);
    size_t s12len = strlen(s12);
    free(s12);

    printf("checksum: %lld %lld %lld %lld %lld %lld %lld\n", f, sum, r3, a5 + b5, x6, s8, s10);
    printf("dblcheck: %.1f\n", f4);
    printf("dictcheck: %lld %zu\n", dhits, hused);
    printf("sortcheck: %lld lencheck: %zu\n", sortsum, s12len);
    return 0;
}
