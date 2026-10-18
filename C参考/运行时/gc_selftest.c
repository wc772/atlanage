#include "gc.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define WINAPI __stdcall
typedef void* HANDLE;
typedef void* LPVOID;
typedef uintptr_t SIZE_T;
typedef uint32_t DWORD;
typedef union { struct { DWORD LowPart; long HighPart; } u; long long QuadPart; } LARGE_INTEGER;
__declspec(dllimport) HANDLE WINAPI GetProcessHeap(void);
__declspec(dllimport) LPVOID WINAPI HeapAlloc(HANDLE, DWORD, SIZE_T);
__declspec(dllimport) int    WINAPI HeapFree(HANDLE, DWORD, LPVOID);
__declspec(dllimport) int    WINAPI QueryPerformanceCounter(LARGE_INTEGER*);
__declspec(dllimport) int    WINAPI QueryPerformanceFrequency(LARGE_INTEGER*);
static double g_freq;
static double now_s(void) { LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart / g_freq; }

static int fail_count;
static u64 g_dead_addr;
static void* g_probe_root_slot;
static void scan_nothing(void) {}
static void check(int ok, const char* what) {
    if (!ok) { fail_count++; printf("  X FAIL: %s\n", what); }
}

static void* make_str(const char* s) {
    size_t n = strlen(s);
    u64* buf = (u64*)gc_alloc_big(16 + n);
    if (!buf) return NULL;
    buf[0] = n;
    u64 h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) { h ^= (u8)s[i]; h *= 1099511628211ull; }
    buf[1] = h;
    memcpy(buf + 2, s, n);
    return gc_alloc_box(ATL_STRING, (u64)(uintptr_t)buf);
}
static void trace_string(void* b) { gc_mark_big((void*)GC_BOX_PAYLOAD(b)); }

static void* make_list(u64 cap) {
    u64* items = (u64*)gc_alloc_big(8 + cap * 8);
    if (!items) return NULL;
    items[0] = 0;
    void* l = gc_alloc_box(ATL_LIST, (u64)(uintptr_t)items);
    if (!l) return NULL;
    GC_BOX_FLAGS(l) = (u32)cap;
    return l;
}
static void list_add(void* l, void* e) {
    u64* items = (u64*)GC_BOX_PAYLOAD(l);
    u64 n = items[0];
    u64 cap = GC_BOX_FLAGS(l);
    if (n + 1 > cap) {
        u64 ncap = cap * 2 + 8;
        u64* ni = (u64*)gc_realloc_big(items, 8 + ncap * 8);
        if (!ni) return;
        ni[0] = n;
        items = ni;
        GC_BOX_PAYLOAD(l) = (u64)(uintptr_t)ni;
        GC_BOX_FLAGS(l) = (u32)ncap;
    }
    gc_write_barrier(l, e);
    items[n + 1] = (u64)(uintptr_t)e;
    items[0] = n + 1;
}
static void trace_list(void* b) {
    u64* items = (u64*)GC_BOX_PAYLOAD(b);
    if (!items) return;
    gc_mark_big(items);
    for (u64 i = 0; i < items[0] && i < (1u << 24); i++) gc_mark_box((void*)(uintptr_t)items[i + 1]);
}

static void* make_result(void* value) {
    void* r = gc_alloc_obj(ATL_RESULT, 32);
    if (!r) return NULL;
    long long* p = (long long*)r;
    p[0] = ATL_RESULT; p[1] = 1; p[2] = (long long)(intptr_t)value; p[3] = 0;
    return r;
}
static void trace_result(void* b) {
    long long* p = (long long*)b;
    gc_mark_box((void*)(intptr_t)p[2]);
    gc_mark_box((void*)(intptr_t)p[3]);
}

static u64 g_verify_cnt;
static void verify_str(void* s) {
    check(gc_is_box(s), "string box not in heap");
    if (!gc_is_box(s)) return;
    check(GC_BOX_TAG(s) == ATL_STRING, "string tag wrong");
    u64* buf = (u64*)GC_BOX_PAYLOAD(s);
    if ((g_verify_cnt++ & 63) == 0)
        check(gc_owns_big(buf), "string payload not owned by GC");
    u64 h = 1469598103934665603ull;
    u8* ch = (u8*)(buf + 2);
    for (u64 i = 0; i < buf[0] && i < (1u << 30); i++) { h ^= ch[i]; h *= 1099511628211ull; }
    check(h == buf[1] && buf[0] < (1ull << 30), "string content corrupted");
}
static void verify_list(void* l, int depth) {
    check(gc_is_box(l), "list box not in heap");
    if (!gc_is_box(l)) return;
    check(GC_BOX_TAG(l) == ATL_LIST, "list tag wrong");
    u64* items = (u64*)GC_BOX_PAYLOAD(l);
    if ((g_verify_cnt++ & 63) == 0)
        check(gc_owns_big(items), "list items not owned by GC");
    check(items[0] < (1ull << 24), "list len corrupt");
    for (u64 i = 0; i < items[0] && depth < 8; i++) {
        void* e = (void*)(uintptr_t)items[i + 1];
        check(gc_is_box(e), "list elem dangling (use-after-free!)");
        if (gc_is_box(e)) {
            if (GC_BOX_TAG(e) == ATL_STRING) verify_str(e);
            else if (GC_BOX_TAG(e) == ATL_LIST) verify_list(e, depth + 1);
        }
    }
}

#define NROOTS 64
#define NWAVES 160
#define STR_PER_LIST 100
static void* roots[NROOTS];

static void wave(int wi, u64* slots) {
    u64 fake_rbp = (u64)(uintptr_t)(slots + 1);
    static const u64 wave_mask[2] = { 1, 0xF };
    gc_push_frame(fake_rbp, wave_mask);
    for (int k = 0; k < 4; k++) slots[k] = 0;
    slots[0] = (u64)(uintptr_t)make_list(STR_PER_LIST);
    slots[1] = (u64)(uintptr_t)make_list(STR_PER_LIST);
    slots[2] = (u64)(uintptr_t)make_list(STR_PER_LIST);
    char tmp[32];
    for (int k = 0; k < 3; k++) {
        void* l = (void*)slots[k];
        for (int i = 0; i < STR_PER_LIST; i++) {
            snprintf(tmp, sizeof tmp, "s%d_%d_%d", wi, k, i);
            void* s = make_str(tmp);
            if (s) list_add(l, s);
        }
    }
    if (wi % 5 == 0) roots[(wi / 5) % NROOTS] = (void*)slots[wi % 3];
    slots[3] = (u64)(uintptr_t)make_str("dead-probe");
    gc_pop_frame();
}

int main(void) {
    gc_init();
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_freq = (double)f.QuadPart;
    gc_set_trace(ATL_STRING, trace_string);
    gc_set_trace(ATL_LIST, trace_list);
    gc_set_trace(ATL_RESULT, trace_result);
    for (int i = 0; i < NROOTS; i++) gc_add_root(&roots[i]);
    for (int i = 0; i < NROOTS; i++) roots[i] = NULL;

    printf("==== Atlanage GC 重做版自测 ====\n");
    double t0 = now_s();

    gc_set_min_budget(1ull << 20);
    printf("[1] 编译器负载: %d 波 x %d 字符串/列表 ...\n", NWAVES, STR_PER_LIST);
    u64 peak_heap = 0;
    u64 slots[4];
    for (int wi = 0; wi < NWAVES; wi++) {
        wave(wi, slots);
        if (wi == NWAVES - 1) slots[3] = 0;
        const GcStats* st = gc_stats();
        if (st->heap_bytes > peak_heap) peak_heap = st->heap_bytes;
    }
    gc_collect(1); gc_collect(1);
    const GcStats* st = gc_stats();
    printf("    总分配盒=%llu 大对象=%llu 变长=%llu GC=%llu(full=%llu,young=%llu) 峰值堆=%lluMB 当前堆=%lluMB\n",
        (unsigned long long)st->boxes_alloc, (unsigned long long)st->big_alloc,
        (unsigned long long)st->obj_alloc, (unsigned long long)st->gcs,
        (unsigned long long)st->full_gcs, (unsigned long long)st->young_gcs,
        (unsigned long long)(peak_heap >> 20), (unsigned long long)(st->heap_bytes >> 20));
    check(peak_heap < (256ull << 20), "heap not bounded (峰值 > 256MB)");
    check(st->boxes_alloc > 0, "boxes_alloc 未统计");
    check(st->big_alloc > 0, "big_alloc 未统计");
    check(st->live_boxes > 500, "live set unexpectedly small");

    check(st->boxes_alloc - st->live_boxes > 20000, "reclamation too small");

    printf("[2] 深度校验长期存活对象 ...\n");
    for (int i = 0; i < NROOTS; i++) if (roots[i]) verify_list(roots[i], 0);

    printf("[3] 死亡对象回收验证 ...\n");
    gc_add_root(&g_probe_root_slot);
    g_probe_root_slot = make_str("dead-probe-rooted");
    g_dead_addr = (u64)(uintptr_t)g_probe_root_slot;
    gc_collect(1);
    check(gc_is_box((void*)(uintptr_t)g_dead_addr), "rooted probe should survive");

    g_probe_root_slot = NULL;
    gc_set_stack_scan(scan_nothing);
    gc_collect(1);
    gc_sweep_all();
    gc_set_stack_scan(NULL);
    {
        void* dead = (void*)(uintptr_t)g_dead_addr;
        int is_box = gc_is_box(dead);
        u32 tag = *(u32*)dead;
        check(!is_box, "dead object still allocated (leak)");
        check(tag == 0xDDDDDDDDu, "dead object not poisoned");
        printf("    probe: is_box=%d tag=0x%08X (0xDDDDDDDD=已回收)\n", is_box, tag);
    }
    gc_remove_root(&g_probe_root_slot);
    g_dead_addr = 0;

    printf("[4] 变长对象测试 ...\n");
    void* result_root = NULL;
    {
        void* inner = make_str("result-inner");
        result_root = make_result(inner);
        gc_add_root(&result_root);
        gc_collect(1);
        check(gc_is_box(result_root) && GC_BOX_TAG(result_root) == ATL_RESULT, "result obj lost");
        if (gc_is_box(result_root)) {
            long long* p = (long long*)result_root;
            check(p[2] == (long long)(intptr_t)inner, "result value lost");
            check(gc_is_box((void*)(intptr_t)p[2]), "result inner string lost");
        }
        gc_remove_root(&result_root);
        result_root = NULL;

        g_dead_addr = (u64)(uintptr_t)make_result(NULL);
        gc_set_stack_scan(scan_nothing);
        gc_collect(1);
        gc_set_stack_scan(NULL);
        check(!gc_is_box((void*)(uintptr_t)g_dead_addr), "dead result obj not reclaimed");
        g_dead_addr = 0;
        printf("    RESULT(32B) 存活/回收 验证完成\n");
    }
    (void)result_root;

    printf("[5] 保守栈扫描测试 ...\n");
    {
        volatile void* stack_local = make_list(8);
        for (int i = 0; i < 10; i++) list_add((void*)stack_local, make_str("stack-local"));
        gc_collect(1);
        check(gc_is_box((void*)stack_local), "stack local not preserved by conservative scan");
        if (gc_is_box((void*)stack_local)) verify_list((void*)stack_local, 0);
        stack_local = NULL;
    }

    printf("[6] 分代/写屏障测试 ...\n");
    {
        gc_set_min_budget(1ull << 30);
        gc_set_old_age(1);

        gc_collect(1);
        void* old_list = make_list(8);
        check(gc_is_box(old_list), "old_list alloc");

        for (int i = 0; i < 70000; i++) {
            void* x = gc_alloc_box(ATL_INT, i);
            (void)x;
        }
        check(!gc_is_young(old_list), "old_list should be promoted to old after block full");

        void* young_str = make_str("young-string");
        check(gc_is_young(young_str), "young_str should be young");
        list_add(old_list, young_str);
        gc_collect(0);
        check(gc_is_box(old_list) && gc_is_box(young_str), "write barrier failed to preserve old->young ref");
        if (gc_is_box(old_list)) {
            u64* items = (u64*)GC_BOX_PAYLOAD(old_list);
            check(items[0] == 1 && (void*)(uintptr_t)items[1] == young_str, "old list content corrupt");
        }
        gc_set_old_age(3);
        gc_set_min_budget(16ull << 20);
        printf("    晋升/卡表/年轻GC 验证完成\n");
    }

    printf("[7] 大对象测试 ...\n");
    {
        u64* b2 = (u64*)gc_alloc_big(100000);
        b2[0] = 999;
        void* bigbox = gc_alloc_box(ATL_STRING, (u64)(uintptr_t)b2);
        gc_add_root(&bigbox);
        gc_collect(1);
        check(gc_is_box(bigbox) && GC_BOX_TAG(bigbox) == ATL_STRING, "big box lost");
        check(gc_owns_big(b2) && ((u64*)GC_BOX_PAYLOAD(bigbox))[0] == 999, "big payload lost/corrupt");
        gc_collect(1);
        check(((u64*)GC_BOX_PAYLOAD(bigbox))[0] == 999, "big payload lost after 2nd GC");
        gc_remove_root(&bigbox);
        bigbox = NULL;
        printf("    100KB 大对象跨 GC 存活 OK\n");
    }

    printf("[8] 吞吐测试 ...\n");
    gc_set_min_budget(64ull << 20);
    {
        const u64 N = 30000000ull;
        double a0 = now_s();
        for (u64 i = 0; i < N; i++) gc_alloc_box(ATL_INT, i);
        double a1 = now_s();
        printf("    gc 盒分配      %d 次: %.1f ns/次 (含 GC 摊还)\n", (int)N, (a1 - a0) / N * 1e9);

        const u64 M = 5000000ull;
        double b0 = now_s();
        for (u64 i = 0; i < M; i++) (void)gc_alloc_big(64);
        double b1 = now_s();
        printf("    gc 大对象(64B) %d 次: %.1f ns/次\n", (int)M, (b1 - b0) / M * 1e9);

        HANDLE hp = GetProcessHeap();
        double c0 = now_s();
        for (u64 i = 0; i < M; i++) { void* p = HeapAlloc(hp, 0, 16); HeapFree(hp, 0, p); }
        double c1 = now_s();
        printf("    HeapAlloc(16) 分配+释放 %d 次: %.1f ns/次 (对照)\n", (int)M, (c1 - c0) / M * 1e9);
    }
    double t3 = now_s();

    st = gc_stats();
    printf("\n==== 结果 ====\n");
    printf("负载+校验耗时 %.2fs | GC %llu 次(full %llu/young %llu) 共 %.0fms | 溢出重扫 %llu\n",
        t3 - t0, (unsigned long long)st->gcs,
        (unsigned long long)st->full_gcs, (unsigned long long)st->young_gcs,
        st->total_gc_us / 1000.0, (unsigned long long)st->overflow_rescans);
    printf("存活盒=%llu 累计回收盒=%llu 存活=%lluMB 当前堆=%lluMB\n",
        (unsigned long long)st->live_boxes, (unsigned long long)st->reclaimed_boxes,
        (unsigned long long)(st->live_bytes >> 20), (unsigned long long)(st->heap_bytes >> 20));
    printf("\n%s\n", fail_count ? "X 存在失败项" : "OK 全部通过");
    return fail_count ? 1 : 0;
}
