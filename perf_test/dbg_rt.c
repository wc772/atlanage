// 隔离调试: 直接驱动 atl_rt.obj 的字典哈希 helpers (仅链 atl_rt.obj)
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

typedef unsigned long long u64;
typedef struct { void* items; u64 len, cap; void* dict_idx; } L;
typedef struct { long long tag; void* as; } Obj;   // 简化: as 按需解释

extern u64  rt_dict_hash(const char* k);
extern void* rt_dict_ensure(void* L);
extern void* rt_dict_find(void* L, const char* k);
extern void  rt_dict_append_pair(void* L, void* pair);
extern void  rt_dict_invalidate(void* L);
// 全路径: 经真实 API (与冒烟测试相同调用链)
extern void* atl_list_set(void* list, void* idx, void* val);
extern void* atl_dict_has_key(void* dict, void* key);
extern void* atl_list_new(void);

// atl_rt.obj 自带 mainCRTStartup 引用 __atl_main(用户入口)
void __atl_main(void) { }
// -nostartfiles 下 libmingw32 的 gccmain 需要 atexit, 给个桩
int atexit(void (*fn)(void)) { (void)fn; return 0; }
// 运行时初始化(与冒烟相同的环境)
extern void atl_sched_init(void);

// 造一个 pair: [键obj, 值obj]
static Obj* mk_str(const char* s) {
    Obj* o = malloc(sizeof(Obj));
    o->tag = 4;
    o->as = (void*)strdup(s);
    return o;
}
static void* mk_pair(Obj* k, Obj* v) {
    L* pl = malloc(sizeof(L));
    pl->cap = 2; pl->len = 2; pl->dict_idx = NULL;
    Obj** items = malloc(2 * sizeof(void*));
    items[0] = (Obj*)k; items[1] = (Obj*)v;
    pl->items = items;
    Obj* po = malloc(sizeof(Obj));
    po->tag = 5; po->as = pl;
    return po;
}
static Obj* mk_int(long long v) {
    Obj* o = calloc(1, sizeof(Obj));
    o->tag = 2;
    o->as = (void*)v;   // as.i 在偏移 8
    return o;
}

int main(void) {
    {
        u64 h = 14695981039346656037ULL;
        const char* s = "键0";
        for (; *s; s++) { h ^= (unsigned char)*s; h *= 1099511628211ULL; }
        fprintf(stderr, "hash ref=%016llx asm=%016llx %s\n", h, rt_dict_hash("键0"), h == rt_dict_hash("键0") ? "OK" : "MISMATCH");
    }
    // 2) ensure + append_pair + find
    {
        L* dict = malloc(sizeof(L));
        dict->cap = 8; dict->len = 0; dict->dict_idx = NULL;
        dict->items = malloc(8 * sizeof(void*));
        Obj* ko = mk_str("键0"); Obj* vo = mk_str("v0");
        void* p0 = mk_pair(ko, vo);
        void* ix = rt_dict_ensure(dict);
        fprintf(stderr, "ensure ix=%p dict_idx=%p\n", ix, dict->dict_idx);
        rt_dict_append_pair(dict, p0);
        fprintf(stderr, "append: len=%llu\n", dict->len);
        void* r = rt_dict_find(dict, "键0");
        fprintf(stderr, "find 键0 -> %p (expect %p) %s\n", r, p0, r == p0 ? "OK" : "MISMATCH");
        void* r2 = rt_dict_find(dict, "不存在");
        fprintf(stderr, "find 不存在 -> %p (expect NULL) %s\n", r2, r2 == NULL ? "OK" : "MISMATCH");
        for (int i = 1; i <= 50; i++) {
            char k[16], v[16];
            sprintf(k, "键%d", i); sprintf(v, "v%d", i);
            rt_dict_append_pair(dict, mk_pair(mk_str(k), mk_str(v)));
        }
        int ok = 1;
        for (int i = 0; i <= 50; i++) {
            char k[16];
            sprintf(k, "键%d", i);
            if (rt_dict_find(dict, k) == NULL) { fprintf(stderr, "MISS: %s\n", k); ok = 0; }
        }
        if (rt_dict_find(dict, "键999") != NULL) { fprintf(stderr, "FALSE HIT: 键999\n"); ok = 0; }
        fprintf(stderr, "50+1 keys: %s\n", ok ? "OK" : "FAIL");
    }
    {
        L* dict = malloc(sizeof(L));
        dict->cap = 8; dict->len = 0; dict->dict_idx = NULL;
        dict->items = malloc(8 * sizeof(void*));
        rt_dict_ensure(dict);
        for (int i = 0; i < 5000; i++) {
            char k[16], v[16];
            sprintf(k, "键%d", i); sprintf(v, "v%d", i);
            rt_dict_append_pair(dict, mk_pair(mk_str(k), mk_str(v)));
        }
        int miss = 0;
        for (int i = 0; i < 5000; i++) {
            char k[16];
            sprintf(k, "键%d", i);
            if (rt_dict_find(dict, k) == NULL) {
                if (miss < 8) fprintf(stderr, "MISS: %s\n", k);
                miss++;
            }
        }
        fprintf(stderr, "5000 keys: miss=%d %s\n", miss, miss == 0 ? "OK" : "FAIL");
    }
    {
        void* dict = atl_list_new();
        for (int i = 0; i < 5000; i++) {
            char k[16];
            sprintf(k, "键%d", i);
            void* ko = mk_str(k);
            void* vo = mk_int(i);
            atl_list_set(dict, ko, vo);
        }
        L* ld = ((Obj*)dict)->as;
        fprintf(stderr, "全路径: len=%llu\n", ld->len);
        int miss = 0;
        for (int i = 0; i < 5000; i++) {
            char k[16];
            sprintf(k, "键%d", i);
            Obj* r = atl_dict_has_key(dict, mk_str(k));
            if (!r || r->as != (void*)1) {
                if (miss < 10) fprintf(stderr, "MISS: %s\n", k);
                miss++;
            }
        }
        fprintf(stderr, "全路径 5000: miss=%d %s\n", miss, miss == 0 ? "OK" : "FAIL");
    }
    return 0;
}
