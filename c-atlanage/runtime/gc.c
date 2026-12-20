// 运行时对象分配、存活标记和回收。
#include "gc.h"
#include <stddef.h>

// kernel32 直调
#define WINAPI __stdcall
typedef void* LPVOID;
typedef uintptr_t SIZE_T;
typedef uint32_t DWORD;
typedef int32_t LONG;
typedef union { struct { DWORD LowPart; LONG HighPart; } u; int64_t QuadPart; } LARGE_INTEGER;
__declspec(dllimport) LPVOID WINAPI VirtualAlloc(LPVOID, SIZE_T, DWORD, DWORD);
__declspec(dllimport) int    WINAPI VirtualFree(LPVOID, SIZE_T, DWORD);
__declspec(dllimport) int    WINAPI QueryPerformanceCounter(LARGE_INTEGER*);
__declspec(dllimport) int    WINAPI QueryPerformanceFrequency(LARGE_INTEGER*);
__declspec(dllimport) void   WINAPI GetCurrentThreadStackLimits(uintptr_t* lo, uintptr_t* hi);
#define MEM_COMMIT   0x1000
#define MEM_RESERVE  0x2000
#define MEM_RELEASE  0x8000
#define PAGE_READWRITE 0x04

// 常量
#define GC_ARENA_RESERVE  (1ull << 32)          // 4GB 保留区（按块提交）
#define GC_BLOCK_BYTES    (1u << 20)            // 1MB/块
#define GC_SLOT_BYTES     24                    // 真实 AtlObj 大小（runtime.h / atl_rt.at）
#define GC_SLOTS_PER_BLOCK (GC_BLOCK_BYTES / GC_SLOT_BYTES)   // 43690，余 16B 尾
#define GC_BITMAP_WORDS   ((GC_SLOTS_PER_BLOCK + 63) / 64)
#define GC_MAX_BLOCKS     ((u32)(GC_ARENA_RESERVE / GC_BLOCK_BYTES))
#define GC_POISON_TAG     0xDDDDDDDDu
#define GC_POISON_Q       0xDDDDDDDDDDDDDDDDull
#define GC_NO_SLOT        0xFFFFFFFFu

// size=负载字节数（16B 对齐），flags 见下。
#define GC_CHUNK_HDR 32
#define GC_CH_MARK   1u
#define GC_CH_OLD    2u
#define GC_CH_CARD   4u
#define GC_CH_ALLOC  8u
#define GC_CH_MAGIC  0xC0A7C0A7u
#define GC_BIG_LARGE_THRESH 4096
#define GC_BIN_SMALL  16
#define GC_BIN_MED    60
#define GC_BIN_LARGE  76
#define GC_NBINS      77

#define GC_BX_OLD     1u
#define GC_BX_CARD    2u
#define GC_BX_NEED_SWEEP 4u

#define GC_WS_SIZE    (1u << 20)               // 工作栈 1M 槽（8MB）
#define GC_DEFAULT_OLD_AGE 3
#define GC_K_Q16_MIN 20                          // 1.25
#define GC_K_Q16_INIT 32                         // 2.0

typedef struct GcBoxBlock {
    u8*  mem;
    u64  alloc_bits[GC_BITMAP_WORDS];   // 槽已分配位图
    u64  mark_bits[GC_BITMAP_WORDS];
    u32  age;                           // 经历 GC 次数
    u32  flags;                         // GC_BX_OLD / GC_BX_CARD
    u32  free_head;                     // 空闲链（next 存槽 +8）
    u32  pad;
} GcBoxBlock;

typedef struct GcChunk {
    u32  magic;          // GC_CH_MAGIC
    u32  size;           // 负载字节数（16B 对齐）
    u32  flags;          // MARK/OLD/CARD/ALLOC
    u32  age;
    u64  next_alloc;     // 全局分配链（清扫遍历）
    u64  next_free;      // 同大小类空闲链（空闲时有效）
} GcChunk;

typedef struct GcChunkBlock {
    u8*  mem;
    u64  bump;           // 已用偏移
    struct GcChunkBlock* next;
} GcChunkBlock;

typedef struct GcChunkHeap {
    GcChunkBlock* blocks;              // 1MB 提交块链（当前块为表头）
    u64  bins[GC_NBINS];               // 大小类空闲链（值=GcChunk*）
    u64  alloc_head;                   // 分配链（值=GcChunk*）
    u64  bytes;                        // 当前存活负载字节
    u64  committed;                    // 已提交字节（含头）
} GcChunkHeap;

// 全局状态
static u8*  s_arena;                       // 盒竞技场保留区
static GcBoxBlock* s_box_tab[GC_MAX_BLOCKS];
static u32  s_nbox_blocks;
static GcBoxBlock* s_cur_block;
static u32  s_cur_block_idx;
u8*  atl_gc_bump;
u8*  atl_gc_bump_end;
u8*  atl_gc_next;         // 绝对水位（不越块尾）
u64* atl_gc_cur_alloc;   // 当前 bump 块 alloc_bits
u64* atl_gc_cur_mark;    // 当前 bump 块 mark_bits
u32  atl_gc_cur_slot;    // 当前 bump 块下一个槽序号
u64  atl_gc_boxes_alloc; // 累计盒分配（内联路径也递增）
u64  atl_gc_alloc_since_full;
u64  atl_gc_live_est;

void* __atl_gc_roots[1] __attribute__((weak)) = {0};

// C 侧与内联快路径共享同一份 bump 状态
#define s_bump      atl_gc_bump
#define s_bump_end  atl_gc_bump_end
#define s_next_gc_at atl_gc_next
#define s_alloc_since_full atl_gc_alloc_since_full
#define s_live_bytes_est   atl_gc_live_est
static u8*  s_bump_at_gc;                  // 预算核算基准
static u64  s_budget_remaining;
static u64  s_min_budget = 16ull << 20;
static u32  s_alloc_cursor;
static int  s_lazy_pending;     // 惰性清扫：有待清扫块
static u32  s_lazy_cursor;      // 惰性清扫游标

static u8*  s_obj_arena;                   // 变长对象保留区
static GcChunkBlock* s_obj_tab[GC_MAX_BLOCKS];
static u32  s_nobj_blocks;

static GcChunkHeap s_big;                  // 大对象负载
static GcChunkHeap s_obj;                  // 变长对象（RESULT/TASK/CHAN）

// 根集
static void** s_roots;
static u64    s_nroots, s_cap_roots;
typedef struct { void** base; u64 count; } GcRootRange;
static GcRootRange* s_ranges;
static u64    s_nranges, s_cap_ranges;
typedef struct GcShadowFrame { u64 rbp; const u64* mask; } ShadowFrame;
static GcFrames s_default_frames;
static GcFrameSource s_frame_source;

// 标记
static u64*  s_ws;
static u64   s_ws_top;
static int   s_ws_overflow;
static GcTraceFn     s_trace[ATL_TAG_MAX];
static GcFinalizeFn  s_finalize[ATL_TAG_MAX];
static u64   s_mark_boxes;
static int   s_full_mode;
// 仅在 STW 期间扫描老块时设置。即使子对象已从别处标记，老到新的边仍须保留。
static int   s_card_has_young;
static volatile int s_mark_phase_open;      // 并行标记窗口
static volatile LONG s_mark_helpers_active; // 正在帮忙的工人数

// 触发/分代/统计
static u64   s_budget_q16 = GC_K_Q16_INIT;
static u64   s_full_threshold;
static u64   s_live_before_gc;
static u64   s_reclaimed_bytes;
static u32   s_old_age = GC_DEFAULT_OLD_AGE;
static int    s_in_gc;
static GcStats s_st;
static void (*s_sink)(const char*);
static double s_freq;
static GcHookFn     s_stw_start_hook;
static GcHookFn     s_stw_end_hook;
// Bump 游标、位图、空闲链与统计属于同一片共享堆。多线程运行时在
// 公共分配/写屏障入口串行化元数据更新；内部慢路径不重入锁。
static GcHeapEnterFn s_mutator_enter;
static GcHookFn s_mutator_leave;
void gc_set_mutator_hooks(GcHeapEnterFn enter, GcHookFn leave) {
    s_mutator_enter = enter;
    s_mutator_leave = leave;
}
static inline void heap_enter(int can_park) { if (s_mutator_enter) s_mutator_enter(can_park); }
static inline void heap_leave(void) { if (s_mutator_leave) s_mutator_leave(); }
static void collect_locked(int full);
static GcScanHookFn s_stack_scan_hook;
static GcScanHookFn s_extra_roots_hook;

static void debug(const char* m) { if (s_sink) s_sink(m); }
static int s_full_due(void);
static int gc_lazy_sweep_one(void);

// 软件 popcount/ctz：-ffreestanding 下不链接 libgcc 的 __popcountdi2/__ctzdi2
static inline u64 gc_popcount64(u64 x) {
    x = x - ((x >> 1) & 0x5555555555555555ull);
    x = (x & 0x3333333333333333ull) + ((x >> 2) & 0x3333333333333333ull);
    x = (x + (x >> 4)) & 0x0F0F0F0F0F0F0F0Full;
    return (x * 0x0101010101010101ull) >> 56;
}
static inline u32 gc_ctz64(u64 x) {
    u32 n = 0;
    if (!x) return 64;
    while (!(x & 1)) { x >>= 1; n++; }
    return n;
}

static u64 now_us(void) {
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (u64)((double)c.QuadPart / s_freq * 1000000.0);
}

static void gc_mem_zero(void* dst, u64 n) {
    u8* d = (u8*)dst;
    while (n >= 8) { *(u64*)d = 0; d += 8; n -= 8; }
    while (n) { *d++ = 0; n--; }
}
static void gc_mem_copy(void* dst, const void* src, u64 n) {
    u8* d = (u8*)dst; const u8* s = (const u8*)src;
    while (n >= 8) { *(u64*)d = *(const u64*)s; d += 8; s += 8; n -= 8; }
    while (n) { *d++ = *s++; n--; }
}

static void publish_bump(void) {
    atl_gc_bump = s_bump;
    atl_gc_bump_end = s_bump_end;
    atl_gc_next = s_next_gc_at;
}

static void recompute_watermark(void) {
    if (!s_bump || !s_bump_end) { s_next_gc_at = s_bump; publish_bump(); return; }
    u64 room = (u64)(s_bump_end - s_bump);
    s_next_gc_at = s_budget_remaining >= room ? s_bump_end : s_bump + s_budget_remaining;
    publish_bump();
}

// 快路径只移动 bump（包括旧生成代码）。改变水位前先结清自上次记账以来的盒。
static void charge_budget(u64 bytes) {
    if (s_bump_at_gc) bytes += (u64)(s_bump - s_bump_at_gc);
    s_budget_remaining = s_budget_remaining > bytes ? s_budget_remaining - bytes : 0;
    s_bump_at_gc = s_bump;
    recompute_watermark();
}

static void gc_update_heap_bytes(void) {
    s_st.heap_bytes = (u64)s_nbox_blocks * GC_BLOCK_BYTES +
                      s_obj.committed + s_big.committed;
}

// 盒竞技场
static GcBoxBlock* commit_box_block(void) {
    if (!s_arena || s_nbox_blocks >= GC_MAX_BLOCKS) return NULL;
    u8* mem = (u8*)VirtualAlloc(s_arena + (SIZE_T)s_nbox_blocks * GC_BLOCK_BYTES,
                                GC_BLOCK_BYTES, MEM_COMMIT, PAGE_READWRITE);
    if (!mem) return NULL;
    GcBoxBlock* b = (GcBoxBlock*)VirtualAlloc(NULL, sizeof(GcBoxBlock), MEM_COMMIT, PAGE_READWRITE);
    if (!b) { VirtualFree(mem, 0, MEM_RELEASE); return NULL; }
    gc_mem_zero(b, sizeof(GcBoxBlock));
    b->mem = mem;
    b->free_head = GC_NO_SLOT;
    s_box_tab[s_nbox_blocks] = b;
    s_nbox_blocks++;
    gc_update_heap_bytes();
    return b;
}

static int box_locate(const void* p, u32* bi_out, u32* slot_out) {
    u8* x = (u8*)p;
    if (!s_arena || x < s_arena) return 0;
    u64 off = (u64)(x - s_arena);
    if (off >= (u64)GC_BLOCK_BYTES * s_nbox_blocks) return 0;
    u64 boff = off & (GC_BLOCK_BYTES - 1);       // 块内偏移（1MB 不是 24 的整数倍）
    if (boff % GC_SLOT_BYTES) return 0;
    u32 bi = (u32)(off >> 20);
    if (bi >= s_nbox_blocks || !s_box_tab[bi]) return 0;
    u32 slot = (u32)(boff / GC_SLOT_BYTES);
    if (slot >= GC_SLOTS_PER_BLOCK) return 0;   // 1MB 块尾 16B 不属于任何槽
    if (bi_out) *bi_out = bi;
    if (slot_out) *slot_out = slot;
    return 1;
}

static inline int box_slot_alloc(GcBoxBlock* b, u32 slot) {
    return (b->alloc_bits[slot >> 6] >> (slot & 63)) & 1;
}
static inline void box_slot_set_alloc(GcBoxBlock* b, u32 slot, int v) {
    u64 bit = 1ull << (slot & 63);
    if (v) {
        b->alloc_bits[slot >> 6] |= bit;
        b->mark_bits[slot >> 6] |= bit;   // 惰性清扫周期内，新分配视为已存活
    } else {
        b->alloc_bits[slot >> 6] &= ~bit;
    }
}

// 从空闲链取槽（游标轮转）；返回 (块<<32 | 槽)，失败 ~0
static u64 take_free_slot(void) {
    for (u32 n = 0; n < s_nbox_blocks; n++) {
        u32 i = s_alloc_cursor + n;
        if (i >= s_nbox_blocks) i -= s_nbox_blocks;
        GcBoxBlock* b = s_box_tab[i];
        if (b->free_head != GC_NO_SLOT) {
            u32 s = b->free_head;
            u8* slot = b->mem + (SIZE_T)s * GC_SLOT_BYTES;
            b->free_head = (u32)(*(u64*)(slot + 8));
            s_alloc_cursor = i;
            return ((u64)i << 32) | s;
        }
    }
    return ~0ull;
}

static inline void fill_box(u8* p, u32 tag, u64 payload) {
    *(u32*)p = tag;
    *(u32*)(p + 4) = 0;
    *(u64*)(p + 8) = payload;
    *(u64*)(p + 16) = 0;   // 24B 槽：union 高 8 字节（func.name / err.line）清零
}

// 块分配器（大对象 / 变长对象共用）
static u32 chunk_bin(u64 size) {
    if (size <= 256)  return (u32)((size + 15) / 16) - 1;
    if (size <= GC_BIG_LARGE_THRESH) return GC_BIN_SMALL + (u32)((size - 256 + 63) / 64) - 1;
    return GC_BIN_LARGE;
}

static GcChunkBlock* commit_chunk_block_at(GcChunkHeap* hp, u8* base, u32 idx) {
    GcChunkBlock* bb = (GcChunkBlock*)VirtualAlloc(NULL, sizeof(GcChunkBlock), MEM_COMMIT, PAGE_READWRITE);
    if (!bb) return NULL;
    u8* mem;
    if (base) {
        if (idx >= GC_MAX_BLOCKS) { VirtualFree(bb, 0, MEM_RELEASE); return NULL; }
        mem = (u8*)VirtualAlloc(base + (SIZE_T)idx * GC_BLOCK_BYTES,
                                GC_BLOCK_BYTES, MEM_COMMIT, PAGE_READWRITE);
    } else {
        mem = (u8*)VirtualAlloc(NULL, GC_BLOCK_BYTES, MEM_COMMIT, PAGE_READWRITE);
    }
    if (!mem) { VirtualFree(bb, 0, MEM_RELEASE); return NULL; }
    bb->mem = mem;
    bb->bump = 0;
    bb->next = hp->blocks;
    hp->blocks = bb;
    hp->committed += GC_BLOCK_BYTES;
    gc_update_heap_bytes();
    return bb;
}

// 分配负载；不触发 GC，只扣预算。成功返回负载指针（16B 对齐）。
static int chunk_in_bounds(GcChunkHeap* hp, GcChunk* c) {
    for (GcChunkBlock* bb = hp->blocks; bb; bb = bb->next) {
        u8* base = bb->mem;
        u8* end = base + bb->bump;
        if ((u8*)c >= base && (u8*)c + GC_CHUNK_HDR <= end) return 1;
    }
    return 0;
}

static void* heap_alloc(GcChunkHeap* hp, u64 need) {
    need = (need + 15) & ~15ull;
    if (need == 0) need = 16;
    GcChunk* c = NULL;
    u32 bin = chunk_bin(need);

    if (bin < GC_BIN_LARGE && hp->bins[bin]) {
        // 空闲链是“大小类”而非精确大小，同一个 bin 可能混有不同 size 的 chunk。
        GcChunk* prev = NULL;
        GcChunk* cur = (GcChunk*)hp->bins[bin];
        while (cur) {
            if (!chunk_in_bounds(hp, cur)) {
                // 空闲链已坏：丢弃该链，避免解引用非法指针。
                hp->bins[bin] = 0;
                break;
            }
            if (cur->size >= need) {
                c = cur;
                // 防御：若空闲链的 next_free 已被越界写坏，截断而不是把坏指针写回 bins。
                if (c->next_free != 0) {
                    GcChunk* nf = (GcChunk*)(uintptr_t)c->next_free;
                    if (nf->magic != GC_CH_MAGIC) c->next_free = 0;
                }
                if (prev) prev->next_free = c->next_free;
                else hp->bins[bin] = c->next_free;
                c->flags = GC_CH_ALLOC;
                c->next_free = 0;
                c->age = 0;
                c->next_alloc = hp->alloc_head;
                hp->alloc_head = (u64)(uintptr_t)c;
                hp->bytes += c->size;
                break;
            }
            prev = cur;
            cur = (GcChunk*)(uintptr_t)cur->next_free;
        }
    }
    if (!c && bin == GC_BIN_LARGE) {
        u64 total = GC_CHUNK_HDR + need;
        c = (GcChunk*)VirtualAlloc(NULL, (SIZE_T)total, MEM_COMMIT, PAGE_READWRITE);
        if (!c) return NULL;
        c->magic = GC_CH_MAGIC; c->size = (u32)need;
        c->flags = GC_CH_ALLOC; c->age = 0;
        c->next_alloc = hp->alloc_head; c->next_free = 0;
        hp->alloc_head = (u64)(uintptr_t)c;
        hp->bytes += need;
        hp->committed += total;
        gc_update_heap_bytes();
    } else if (!c) {
        if (!hp->blocks || hp->blocks->bump + GC_CHUNK_HDR + need > GC_BLOCK_BYTES) {
            if (hp == &s_obj) {
                if (s_nobj_blocks >= GC_MAX_BLOCKS) return NULL;
                u32 idx = s_nobj_blocks;
                if (!commit_chunk_block_at(hp, s_obj_arena, idx)) return NULL;
                s_obj_tab[idx] = hp->blocks;
                s_nobj_blocks++;
            } else {
                if (!commit_chunk_block_at(hp, NULL, 0)) return NULL;
            }
        }
        GcChunkBlock* bb = hp->blocks;
        c = (GcChunk*)(bb->mem + bb->bump);
        bb->bump += GC_CHUNK_HDR + need;
        c->magic = GC_CH_MAGIC; c->size = (u32)need;
        c->flags = GC_CH_ALLOC; c->age = 0;
        c->next_alloc = hp->alloc_head; c->next_free = 0;
        hp->alloc_head = (u64)(uintptr_t)c;
        hp->bytes += need;
    }

    u8* payload = (u8*)c + GC_CHUNK_HDR;
    gc_mem_zero(payload, need);

    // 预算记账（不触发 GC；下一次盒分配慢路径会看到水位）
    charge_budget(c->size);
    s_alloc_since_full += c->size;
    s_live_bytes_est += c->size;
    return payload;
}

static void chunk_free_to_bin(GcChunkHeap* hp, GcChunk* c) {
    u64 sz = c->size;
    u8* payload = (u8*)c + GC_CHUNK_HDR;
    u64 lim = sz < (1ull << 22) ? sz : (1ull << 22);   // 毒药上限 4MB
    for (u64 i = 0; i < lim; i++) payload[i] = (u8)GC_POISON_TAG;
    hp->bytes -= sz;
    s_live_bytes_est -= sz;
    u32 bin = chunk_bin(sz);
    if (bin == GC_BIN_LARGE) {
        VirtualFree(c, 0, MEM_RELEASE);
        hp->committed -= (sz + GC_CHUNK_HDR);
        gc_update_heap_bytes();
    } else {
        c->flags = 0;
        c->age = 0;
        c->next_free = hp->bins[bin];
        hp->bins[bin] = (u64)(uintptr_t)c;
    }
}

// 从分配链摘除并归还（显式释放路径）
static void heap_free(GcChunkHeap* hp, void* p) {
    if (!p) return;
    GcChunk* c = (GcChunk*)((u8*)p - GC_CHUNK_HDR);
    if (c->magic != GC_CH_MAGIC || !(c->flags & GC_CH_ALLOC)) return;
    u64 prev = 0, cur = hp->alloc_head;
    while (cur && cur != (u64)(uintptr_t)c) {
        prev = cur;
        cur = ((GcChunk*)cur)->next_alloc;
    }
    if (!cur) return;
    if (prev) ((GcChunk*)prev)->next_alloc = c->next_alloc;
    else hp->alloc_head = c->next_alloc;
    c->next_alloc = 0;
    c->flags &= ~GC_CH_ALLOC;
    chunk_free_to_bin(hp, c);
}

// 大对象 API
static void* alloc_big_locked(u64 size) {
    void* p = heap_alloc(&s_big, size);
    if (p) s_st.big_alloc++;
    return p;
}

void* gc_alloc_big(u64 size) {
    heap_enter(0);
    void* p = alloc_big_locked(size);
    heap_leave();
    return p;
}

static void* realloc_big_locked(void* p, u64 n) {
    if (!p) return alloc_big_locked(n);
    GcChunk* c = (GcChunk*)((u8*)p - GC_CHUNK_HDR);
    if (c->magic != GC_CH_MAGIC || !(c->flags & GC_CH_ALLOC)) return NULL;
    if (c->size >= n) return p;
    void* np = alloc_big_locked(n);
    if (!np) return NULL;
    gc_mem_copy(np, p, c->size);   // 复制旧大小（新负载已清零）
    heap_free(&s_big, p);
    return np;
}

void* gc_realloc_big(void* p, u64 n) {
    heap_enter(0);
    void* np = realloc_big_locked(p, n);
    heap_leave();
    return np;
}

void gc_free_big(void* p) {
    heap_enter(0);
    heap_free(&s_big, p);
    heap_leave();
}

int gc_owns_big(const void* p) {
    if (!p) return 0;
    u64 cur = s_big.alloc_head;
    while (cur) {
        GcChunk* c = (GcChunk*)cur;
        if ((u8*)c + GC_CHUNK_HDR == (u8*)p && (c->flags & GC_CH_ALLOC)) return 1;
        cur = c->next_alloc;
    }
    return 0;
}

void gc_mark_big(void* p) {
    if (!p) return;
    GcChunk* c = (GcChunk*)((u8*)p - GC_CHUNK_HDR);
    if (c->magic == GC_CH_MAGIC && (c->flags & GC_CH_ALLOC)) {
        if (!(c->flags & GC_CH_OLD)) s_card_has_young = 1;
        __atomic_fetch_or(&c->flags, GC_CH_MARK, __ATOMIC_SEQ_CST);
    }
}

// 变长对象 API
static int obj_locate_exact(const void* p, GcChunk** out) {
    u8* x = (u8*)p;
    if (!s_obj_arena || x < s_obj_arena) return 0;
    u64 off = (u64)(x - s_obj_arena);
    if (off >= (u64)GC_BLOCK_BYTES * s_nobj_blocks) return 0;
    if (off & 15) return 0;
    u32 bi = (u32)(off >> 20);
    if (bi >= s_nobj_blocks || !s_obj_tab[bi]) return 0;
    // 初步校验 + 分配链精确匹配（避免负载内部随机字节被误判为对象头）
    GcChunk* c = (GcChunk*)(x - GC_CHUNK_HDR);
    if ((u8*)c < s_obj_tab[bi]->mem) return 0;
    if (c->magic != GC_CH_MAGIC || !(c->flags & GC_CH_ALLOC)) return 0;
    if (c->size < 16 || c->size > GC_BLOCK_BYTES - GC_CHUNK_HDR) return 0;
    if ((c->size & 15) != 0) return 0;
    u64 cur = s_obj.alloc_head;
    while (cur) {
        if (cur == (u64)(uintptr_t)c) { if (out) *out = c; return 1; }
        cur = ((GcChunk*)cur)->next_alloc;
    }
    return 0;
}

static void* alloc_obj_locked(u32 tag, u64 payload_size) {
    void* p = heap_alloc(&s_obj, payload_size);
    if (!p) return NULL;
    *(u32*)p = tag;             // 负载首 4 字节即 AtlObj.tag
    s_st.obj_alloc++;
    return p;
}

void* gc_alloc_obj(u32 tag, u64 payload_size) {
    heap_enter(1);
    void* p = alloc_obj_locked(tag, payload_size);
    heap_leave();
    return p;
}

void gc_free_obj(void* p) {
    heap_enter(0);
    heap_free(&s_obj, p);
    heap_leave();
}

// 地址校验
int gc_is_box(const void* p) {
    if (!p) return 0;
    u32 bi, slot;
    if (box_locate(p, &bi, &slot)) {
        GcBoxBlock* b = s_box_tab[bi];
        if (!box_slot_alloc(b, slot)) return 0;
        if (*(u32*)p == GC_POISON_TAG) return 0;
        return 1;
    }
    GcChunk* c = NULL;
    if (obj_locate_exact(p, &c)) {
        if (*(u32*)p == GC_POISON_TAG) return 0;
        return 1;
    }
    return 0;
}

int gc_is_young(const void* p) {
    u32 bi, slot;
    if (box_locate(p, &bi, &slot)) {
        GcBoxBlock* b = s_box_tab[bi];
        return box_slot_alloc(b, slot) && !(b->flags & GC_BX_OLD);
    }
    GcChunk* c = NULL;
    if (obj_locate_exact(p, &c)) return !(c->flags & GC_CH_OLD);
    return 0;
}

// 分配
static void* alloc_box_slow_locked(u32 tag, u64 payload) {
    if (!s_bump) return NULL;
    charge_budget(0);
    if (s_budget_remaining < GC_SLOT_BYTES) collect_locked(s_full_due());

    if (s_bump_end - s_bump < GC_SLOT_BYTES) {
        if (s_lazy_pending) gc_lazy_sweep_one();
        u64 fs = take_free_slot();
        if (fs != ~0ull) {
            u32 bi = (u32)(fs >> 32), si = (u32)fs;
            GcBoxBlock* b = s_box_tab[bi];
            u8* slot = b->mem + (SIZE_T)si * GC_SLOT_BYTES;
            box_slot_set_alloc(b, si, 1);
            if ((b->flags & GC_BX_OLD) && tag < ATL_TAG_MAX && s_trace[tag])
                b->flags |= GC_BX_CARD;
            fill_box(slot, tag, payload);
            atl_gc_boxes_alloc++;
            s_alloc_since_full += GC_SLOT_BYTES;
            s_live_bytes_est += GC_SLOT_BYTES;
            charge_budget(GC_SLOT_BYTES);
            return slot;
        }
        GcBoxBlock* nb = commit_box_block();
        if (!nb) return NULL;
        if (s_cur_block->age >= s_old_age)
            s_cur_block->flags |= GC_BX_OLD | GC_BX_CARD;
        s_cur_block = nb;
        s_cur_block_idx = s_nbox_blocks - 1;
        s_bump = nb->mem;
        s_bump_end = nb->mem + GC_BLOCK_BYTES;
        s_bump_at_gc = s_bump;
        atl_gc_cur_alloc = nb->alloc_bits;
        atl_gc_cur_mark = nb->mark_bits;
        atl_gc_cur_slot = 0;
        recompute_watermark();
    }
    u8* p = s_bump;
    u32 slot = (u32)((p - s_cur_block->mem) / GC_SLOT_BYTES);
    box_slot_set_alloc(s_cur_block, slot, 1);
    s_bump += GC_SLOT_BYTES;
    atl_gc_cur_slot = slot + 1;
    publish_bump();
    fill_box(p, tag, payload);
    atl_gc_boxes_alloc++;
    s_alloc_since_full += GC_SLOT_BYTES;
    s_live_bytes_est += GC_SLOT_BYTES;
    return p;
}

static void* alloc_box_locked(u32 tag, u64 payload) {
    u8* p = s_bump;
    if (p && s_next_gc_at - p >= GC_SLOT_BYTES) {
        // 快路径：bump + 水位比较
        u32 slot = (u32)((p - s_cur_block->mem) / GC_SLOT_BYTES);
        box_slot_set_alloc(s_cur_block, slot, 1);
        s_bump += GC_SLOT_BYTES;
        atl_gc_cur_slot = slot + 1;
        publish_bump();
        fill_box(p, tag, payload);
        atl_gc_boxes_alloc++;
        s_alloc_since_full += GC_SLOT_BYTES;
        s_live_bytes_est += GC_SLOT_BYTES;
        return p;
    }
    return alloc_box_slow_locked(tag, payload);
}

void* gc_alloc_box(u32 tag, u64 payload) {
    heap_enter(1);
    void* p = alloc_box_locked(tag, payload);
    heap_leave();
    return p;
}

void* gc_alloc_box_slow(u32 tag, u64 payload) {
    heap_enter(1);
    void* p = alloc_box_slow_locked(tag, payload);
    heap_leave();
    return p;
}

// 根集
static void roots_reserve_more(void) {
    if (s_nroots < s_cap_roots) return;
    u64 nc = s_cap_roots ? s_cap_roots * 2 : 256;
    void** nr = (void**)VirtualAlloc(NULL, (SIZE_T)(nc * sizeof(void*)), MEM_COMMIT, PAGE_READWRITE);
    if (!nr) return;
    if (s_roots) {
        for (u64 i = 0; i < s_nroots; i++) nr[i] = s_roots[i];
        VirtualFree(s_roots, 0, MEM_RELEASE);
    }
    s_roots = nr;
    s_cap_roots = nc;
}
void gc_add_root(void** slot) {
    roots_reserve_more();
    if (s_nroots < s_cap_roots) s_roots[s_nroots++] = slot;
}
void gc_remove_root(void** slot) {
    for (u64 i = 0; i < s_nroots; i++) if (s_roots[i] == slot) {
        s_roots[i] = s_roots[--s_nroots];
        return;
    }
}
void gc_add_root_range(void** base, u64 count) {
    if (!base || !count) return;
    if (s_nranges >= s_cap_ranges) {
        u64 nc = s_cap_ranges ? s_cap_ranges * 2 : 64;
        GcRootRange* nr = (GcRootRange*)VirtualAlloc(NULL, (SIZE_T)(nc * sizeof(GcRootRange)), MEM_COMMIT, PAGE_READWRITE);
        if (!nr) return;
        if (s_ranges) {
            for (u64 i = 0; i < s_nranges; i++) nr[i] = s_ranges[i];
            VirtualFree(s_ranges, 0, MEM_RELEASE);
        }
        s_ranges = nr;
        s_cap_ranges = nc;
    }
    s_ranges[s_nranges].base = base;
    s_ranges[s_nranges].count = count;
    s_nranges++;
}
void gc_set_frame_source(GcFrameSource source) { s_frame_source = source; }

static GcFrames* current_frames(void) {
    return s_frame_source ? s_frame_source() : &s_default_frames;
}

void gc_release_frames(GcFrames* stack) {
    if (stack->frames) VirtualFree(stack->frames, 0, MEM_RELEASE);
    stack->frames = NULL;
    stack->count = stack->capacity = 0;
}

void gc_push_frame(u64 rbp, const u64* mask) {
    GcFrames* stack = current_frames();
    if (stack->count == stack->capacity) {
        u64 nc = stack->capacity ? stack->capacity * 2 : 256;
        ShadowFrame* nf = (ShadowFrame*)VirtualAlloc(NULL, (SIZE_T)(nc * sizeof(ShadowFrame)), MEM_COMMIT, PAGE_READWRITE);
        if (!nf) {
            // 退回保守栈扫描，避免下一次 pop 误弹调用者。
            stack->count = 0;
            return;
        }
        if (stack->frames) {
            gc_mem_copy(nf, stack->frames, stack->count * sizeof(ShadowFrame));
            VirtualFree(stack->frames, 0, MEM_RELEASE);
        }
        stack->frames = nf;
        stack->capacity = nc;
    }
    stack->frames[stack->count++] = (ShadowFrame){rbp, mask};
}

void gc_pop_frame(void) {
    GcFrames* stack = current_frames();
    if (stack->count) stack->count--;
}

void gc_unwind_frames(u64 handler_rbp) {
    GcFrames* stack = current_frames();
    // Win64 栈向下生长。保留捕获者及其调用者，丢弃被非局部跳转跨过的帧。
    while (stack->count && stack->frames[stack->count - 1].rbp < handler_rbp)
        stack->count--;
}

// 标记
static void ws_push(u64 addr) {
    u64 top = __atomic_load_n(&s_ws_top, __ATOMIC_SEQ_CST);
    for (;;) {
        if (top >= GC_WS_SIZE) {
            __atomic_store_n(&s_ws_overflow, 1, __ATOMIC_SEQ_CST);
            return;
        }
        if (__atomic_compare_exchange_n(&s_ws_top, &top, top + 1,
                                        0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            s_ws[top] = addr;
            return;
        }
    }
}

static int ws_try_pop(u64* out) {
    u64 top = __atomic_load_n(&s_ws_top, __ATOMIC_SEQ_CST);
    while (top > 0) {
        if (__atomic_compare_exchange_n(&s_ws_top, &top, top - 1,
                                        0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            *out = s_ws[top - 1];
            return 1;
        }
    }
    return 0;
}

static int mark_addr(u64 v) {
    void* p = (void*)(uintptr_t)v;
    if (v < 4096) return 0;

    // 24B 盒
    u32 bi, slot;
    if (box_locate(p, &bi, &slot)) {
        GcBoxBlock* b = s_box_tab[bi];
        if (!box_slot_alloc(b, slot)) return 0;
        if (*(u32*)p == GC_POISON_TAG) return 0;
        if (!(b->flags & GC_BX_OLD)) s_card_has_young = 1;
        u64 bit = 1ull << (slot & 63);
        u64* w = &b->mark_bits[slot >> 6];
        u64 old = __atomic_fetch_or(w, bit, __ATOMIC_SEQ_CST);
        if (old & bit) return 0;
        __atomic_add_fetch(&s_mark_boxes, 1, __ATOMIC_SEQ_CST);
        if (s_full_mode || !(b->flags & GC_BX_OLD)) ws_push(v);
        return 1;
    }

    // 变长对象
    GcChunk* c = NULL;
    if (obj_locate_exact(p, &c)) {
        if (*(u32*)p == GC_POISON_TAG) return 0;
        if (!(c->flags & GC_CH_OLD)) s_card_has_young = 1;
        u32 old = __atomic_fetch_or(&c->flags, GC_CH_MARK, __ATOMIC_SEQ_CST);
        if (old & GC_CH_MARK) return 0;
        __atomic_add_fetch(&s_mark_boxes, 1, __ATOMIC_SEQ_CST);
        if (s_full_mode || !(c->flags & GC_CH_OLD)) ws_push(v);
        return 1;
    }
    return 0;
}

int gc_mark_box(void* p) { return mark_addr((u64)(uintptr_t)p); }

void gc_scan_value(u64 v) { (void)mark_addr(v); }

void gc_scan_range(const void* lo, const void* hi) {
    if (!lo || !hi || hi <= lo) return;
    uintptr_t a = (uintptr_t)lo;
    uintptr_t b = (uintptr_t)hi;
    a = (a + 7) & ~(uintptr_t)7;
    s_st.conservative_bytes += (u64)(b - a);
    for (uintptr_t p = a; p + 8 <= b; p += 8) {
        u64 v = *(u64*)p;
        (void)mark_addr(v);
    }
}

static void default_stack_scan(void) {
    uintptr_t lo = 0, hi = 0;
    GetCurrentThreadStackLimits(&lo, &hi);
    u8 marker;
    u8* sp = &marker;
    // A coroutine can execute on a separately allocated task stack below lo.
    // Its runtime hook scans that allocation, never the gap to the OS stack.
    if ((uintptr_t)sp < lo || (uintptr_t)sp >= hi) return;
    gc_scan_range(sp, (u8*)hi);
}

static void trace_one(u64 addr) {
    void* b = (void*)(uintptr_t)addr;
    u32 tag = *(u32*)b;
    if (tag < (u32)ATL_TAG_MAX && s_trace[tag]) s_trace[tag](b);
}

static void drain_worklist(void) {
    u64 addr;
    while (ws_try_pop(&addr)) trace_one(addr);
}

// 返回 1=消费过对象，0=无活可干。
int gc_help_mark(void) {
    if (!__atomic_load_n(&s_mark_phase_open, __ATOMIC_SEQ_CST)) return 0;
    __atomic_add_fetch(&s_mark_helpers_active, 1, __ATOMIC_SEQ_CST);
    int did = 0;
    u64 addr;
    while (ws_try_pop(&addr)) {
        trace_one(addr);
        did = 1;
    }
    __atomic_sub_fetch(&s_mark_helpers_active, 1, __ATOMIC_SEQ_CST);
    return did;
}

static void drain_worklist_parallel(void) {
    __atomic_store_n(&s_mark_phase_open, 1, __ATOMIC_SEQ_CST);
    drain_worklist();                    // 发起线程也参与消费
    __atomic_store_n(&s_mark_phase_open, 0, __ATOMIC_SEQ_CST);
    // 等最后几个工人退出 gc_help_mark
    while (__atomic_load_n(&s_mark_helpers_active, __ATOMIC_SEQ_CST) != 0) {
        __asm__ __volatile__("pause");
    }
}

// 工作栈溢出：反复全量重扫所有已标记对象直到不动点（正确性保证）
static void overflow_rescan(void) {
    if (!s_ws_overflow) return;
    s_st.overflow_rescans++;
    int changed;
    do {
        s_ws_overflow = 0;
        changed = 0;
        u64 before = s_mark_boxes;

        // 重扫盒
        for (u32 bi = 0; bi < s_nbox_blocks; bi++) {
            GcBoxBlock* b = s_box_tab[bi];
            for (u32 wi = 0; wi < GC_BITMAP_WORDS; wi++) {
                u64 w = b->mark_bits[wi];
                while (w) {
                    u32 bit = (u32)gc_ctz64(w);
                    w &= w - 1;
                    u32 slot = wi * 64 + bit;
                    trace_one((u64)(uintptr_t)(b->mem + (SIZE_T)slot * GC_SLOT_BYTES));
                }
            }
        }
        // 重扫变长对象
        u64 cur = s_obj.alloc_head;
        while (cur) {
            GcChunk* c = (GcChunk*)cur;
            if (c->flags & GC_CH_MARK) trace_one((u64)(uintptr_t)((u8*)c + GC_CHUNK_HDR));
            cur = c->next_alloc;
        }
        if (s_mark_boxes != before) changed = 1;
        // 重扫本身也可能填满工作栈
        drain_worklist();
    } while (changed || s_ws_overflow);
}

static void mark_registered_roots(void) {
    for (u64 i = 0; i < s_nroots; i++) {
        void* v = *(void**)s_roots[i];
        if (v) (void)mark_addr((u64)(uintptr_t)v);
    }
    for (u64 i = 0; i < s_nranges; i++) {
        void** p = s_ranges[i].base;
        for (u64 k = 0; k < s_ranges[i].count; k++) {
            void* v = p[k];
            if (v) (void)mark_addr((u64)(uintptr_t)v);
        }
    }
    gc_mark_frames(current_frames());
}

void gc_mark_frames(const GcFrames* stack) {
    for (u64 i = stack->count; i > 0; i--) {
        const ShadowFrame* f = &stack->frames[i - 1];
        if (!f->mask) continue;
        u64 nw = f->mask[0];
        if (nw > 4096) continue;             // 掩码损坏保护
        for (u64 w = 0; w < nw; w++) {
            u64 word = f->mask[1 + w];
            while (word) {
                u32 bit = (u32)gc_ctz64(word);
                word &= word - 1;
                u64 k = w * 64 + bit;
                u64* slot = (u64*)(f->rbp - 8 * (k + 1));
                (void)mark_addr(*slot);
            }
        }
    }
}

static void clear_all_marks(void) {
    for (u32 bi = 0; bi < s_nbox_blocks; bi++) {
        GcBoxBlock* b = s_box_tab[bi];
        gc_mem_zero(b->mark_bits, sizeof(b->mark_bits));
    }
    u64 cur;
    cur = s_big.alloc_head;
    while (cur) { ((GcChunk*)cur)->flags &= ~GC_CH_MARK; cur = ((GcChunk*)cur)->next_alloc; }
    cur = s_obj.alloc_head;
    while (cur) { ((GcChunk*)cur)->flags &= ~GC_CH_MARK; cur = ((GcChunk*)cur)->next_alloc; }
}

// 年轻 GC：重扫卡位老块/老对象，发现 老→新 引用
static void scan_card_table(void) {
    s_st.card_blocks_scanned = 0;
    for (u32 bi = 0; bi < s_nbox_blocks; bi++) {
        GcBoxBlock* b = s_box_tab[bi];
        if ((b->flags & GC_BX_OLD) && (b->flags & GC_BX_CARD)) {
            s_st.card_blocks_scanned++;
            s_card_has_young = 0;
            for (u32 wi = 0; wi < GC_BITMAP_WORDS; wi++) {
                u64 w = b->alloc_bits[wi];
                while (w) {
                    u32 bit = (u32)gc_ctz64(w);
                    w &= w - 1;
                    u32 slot = wi * 64 + bit;
                    u8* p = b->mem + (SIZE_T)slot * GC_SLOT_BYTES;
                    // REF 指向的槽也可被直接赋值，不一定经过引用对象自身。
                    if (GC_BOX_TAG(p) == ATL_REF) s_card_has_young = 1;
                    trace_one((u64)(uintptr_t)p);
                }
            }
            if (!s_card_has_young) b->flags &= ~GC_BX_CARD;
        }
    }
    u64 cur = s_obj.alloc_head;
    while (cur) {
        GcChunk* c = (GcChunk*)cur;
        if ((c->flags & GC_CH_OLD) && (c->flags & GC_CH_CARD)) {
            void* obj = (u8*)c + GC_CHUNK_HDR;
            // 调度器/汇编直接写任务、通道，不在调度锁或通道锁内获取堆锁。
            s_card_has_young = GC_BOX_TAG(obj) == ATL_TASK || GC_BOX_TAG(obj) == ATL_CHAN;
            trace_one((u64)(uintptr_t)obj);
            if (!s_card_has_young) c->flags &= ~GC_CH_CARD;
        }
        cur = c->next_alloc;
    }
}

// 清扫
static u32 box_block_total(u32 bi) {
    if (bi == s_cur_block_idx)
        return (u32)((s_bump - s_box_tab[bi]->mem) / GC_SLOT_BYTES);
    return GC_SLOTS_PER_BLOCK;
}

// 标记阶段后统计并给块打 NEED_SWEEP；死字节立即从存活估计扣除，
// 实际毒药/空闲链由 box_block_sweep 按需完成。
static void gc_pending_boxes(int full) {
    u64 reclaimed = 0, live_total = 0;
    s_lazy_pending = 0;
    for (u32 bi = 0; bi < s_nbox_blocks; bi++) {
        GcBoxBlock* b = s_box_tab[bi];
        if (!full && (b->flags & GC_BX_OLD)) {
            for (u32 wi = 0; wi < GC_BITMAP_WORDS; wi++)
                live_total += gc_popcount64(b->alloc_bits[wi]);
            continue;
        }

        u32 total = box_block_total(bi);
        u64 live = 0, dead = 0;
        for (u32 wi = 0; wi < GC_BITMAP_WORDS; wi++) {
            u64 allocw = b->alloc_bits[wi];
            if (!total) break;
            u32 bits_in_word = total >= 64 ? 64 : total;
            if (total > 64) total -= 64; else total = 0;
            u64 mask = bits_in_word == 64 ? ~0ull : ((1ull << bits_in_word) - 1);
            allocw &= mask;
            u64 markw = b->mark_bits[wi] & allocw;
            live += gc_popcount64(markw);
            dead += gc_popcount64(allocw) - gc_popcount64(markw);
        }
        if (dead) {
            b->flags |= GC_BX_NEED_SWEEP;
            s_lazy_pending = 1;
        }
        reclaimed += dead;
        live_total += live;

        // 年龄/晋升在 GC 时结算（存活 >0 即 ++）
        if (live) {
            b->age++;
            if (bi != s_cur_block_idx && b->age >= s_old_age && !(b->flags & GC_BX_OLD)) {
                b->flags |= (GC_BX_OLD | GC_BX_CARD);   // 晋升即置卡
            }
        }
    }
    s_lazy_cursor = 0;
    s_st.reclaimed_boxes = reclaimed;
    s_st.live_boxes = live_total;
    u64 reclaimed_bytes = reclaimed * GC_SLOT_BYTES;
    s_reclaimed_bytes += reclaimed_bytes;
    s_live_bytes_est -= reclaimed_bytes;
}

// 实际清扫一个待清扫块：毒药死槽、清 alloc 位、构建/合并空闲链。
static void box_block_sweep(u32 bi) {
    GcBoxBlock* b = s_box_tab[bi];
    if (!(b->flags & GC_BX_NEED_SWEEP)) return;
    u32 total = box_block_total(bi);
    u32 new_head = GC_NO_SLOT;
    u32 new_tail = GC_NO_SLOT;
    u32 words = (total + 63) >> 6;
    for (u32 wi = 0; wi < words; wi++) {
        u64 allocw = b->alloc_bits[wi];
        u64 markw = b->mark_bits[wi] & allocw;
        u64 deadw = allocw & ~markw;
        while (deadw) {
            u32 bit = (u32)gc_ctz64(deadw);
            deadw &= deadw - 1;
            u32 slot = wi * 64 + bit;
            u8* p = b->mem + (SIZE_T)slot * GC_SLOT_BYTES;
            u32 tag = *(u32*)p;
            if (tag < (u32)ATL_TAG_MAX && s_finalize[tag]) s_finalize[tag](p);
            *(u64*)p = GC_POISON_Q;
            *(u64*)(p + 8) = new_head;
            *(u64*)(p + 16) = GC_POISON_Q;
            if (new_head == GC_NO_SLOT) new_tail = slot;
            new_head = slot;
        }
        b->alloc_bits[wi] = markw;
        b->mark_bits[wi] = 0;
    }
    // 合并旧空闲链，避免泄漏
    if (new_head != GC_NO_SLOT) {
        u8* tail = b->mem + (SIZE_T)new_tail * GC_SLOT_BYTES;
        *(u64*)(tail + 8) = b->free_head;
        b->free_head = new_head;
    }
    b->flags &= ~GC_BX_NEED_SWEEP;
}

static int gc_lazy_sweep_one(void) {
    if (!s_lazy_pending) return 0;
    for (u32 n = 0; n < s_nbox_blocks; n++) {
        u32 bi = s_lazy_cursor + n;
        if (bi >= s_nbox_blocks) bi -= s_nbox_blocks;
        if (s_box_tab[bi]->flags & GC_BX_NEED_SWEEP) {
            box_block_sweep(bi);
            s_lazy_cursor = bi + 1;
            if (s_lazy_cursor >= s_nbox_blocks) s_lazy_cursor = 0;
            // 检查是否还有待清扫块
            for (u32 m = 0; m < s_nbox_blocks; m++) {
                if (s_box_tab[m]->flags & GC_BX_NEED_SWEEP) return 1;
            }
            s_lazy_pending = 0;
            return 1;
        }
    }
    s_lazy_pending = 0;
    return 0;
}

void gc_sweep_all(void) {
    while (gc_lazy_sweep_one()) {}
}

// 清扫大对象 / 变长对象。young GC 只处理年轻 chunk；老 chunk 存活保留。
static void sweep_heap(GcChunkHeap* hp, int full, int is_obj, u64* out_reclaimed) {
    u64 reclaimed = 0, reclaimed_bytes = 0;
    u64 prev = 0, cur = hp->alloc_head;
    while (cur) {
        GcChunk* c = (GcChunk*)cur;
        u64 next = c->next_alloc;
        int is_old = (c->flags & GC_CH_OLD) != 0;
        if (!full && is_old) {             // 年轻 GC：老对象不动
            c->flags &= ~GC_CH_MARK;
            prev = cur;
            cur = next;
            continue;
        }
        if (c->flags & GC_CH_MARK) {
            c->flags &= ~GC_CH_MARK;
            c->age++;
            if (c->age >= s_old_age && !(c->flags & GC_CH_OLD)) {
                c->flags |= (GC_CH_OLD | GC_CH_CARD);   // 晋升即置卡
            }
            prev = cur;
        } else {
            if (is_obj) {
                u32 tag = *(u32*)((u8*)c + GC_CHUNK_HDR);
                if (tag < (u32)ATL_TAG_MAX && s_finalize[tag]) {
                    s_finalize[tag]((void*)((u8*)c + GC_CHUNK_HDR));
                }
            }
            if (prev) ((GcChunk*)prev)->next_alloc = next;
            else hp->alloc_head = next;
            reclaimed++;
            reclaimed_bytes += c->size;
            c->next_alloc = 0;
            c->flags &= ~GC_CH_ALLOC;
            chunk_free_to_bin(hp, c);
        }
        cur = next;
    }
    if (out_reclaimed) *out_reclaimed = reclaimed;
    s_reclaimed_bytes += reclaimed_bytes;
}

// 触发策略
static int s_full_due(void) {
    // 无老代存活 → 年轻 GC 即可；老代分配量超过阈值 → 全量 GC
    if (s_alloc_since_full >= s_full_threshold) return 1;
    return 0;
}

void gc_collect(int full) {
    heap_enter(1);
    collect_locked(full);
    heap_leave();
}

static void collect_locked(int full) {
    if (s_in_gc) return;
    if (!s_arena) return;
    s_in_gc = 1;
    u64 t0 = now_us();

    if (s_stw_start_hook) s_stw_start_hook();

    s_st.gcs++;
    if (full) s_st.full_gcs++; else s_st.young_gcs++;
    s_full_mode = full;
    s_mark_boxes = 0;
    s_ws_top = 0;
    s_ws_overflow = 0;
    s_reclaimed_bytes = 0;
    s_live_before_gc = s_live_bytes_est;
    s_st.conservative_bytes = 0;
    s_st.card_blocks_scanned = 0;

    if (s_lazy_pending) gc_sweep_all();
    clear_all_marks();

    mark_registered_roots();
    if (s_stack_scan_hook) s_stack_scan_hook();
    else default_stack_scan();
    if (s_extra_roots_hook) s_extra_roots_hook();
    if (!full) scan_card_table();

    drain_worklist();
    if (s_ws_overflow) overflow_rescan();

    gc_pending_boxes(full);
    sweep_heap(&s_obj, full, 1, &s_st.obj_reclaimed);
    sweep_heap(&s_big, full, 0, &s_st.big_reclaimed);

    // 自适应预算：K 按回收率调整
    if (s_live_before_gc > 0) {
        double ratio = (double)s_reclaimed_bytes / (double)s_live_before_gc;
        if (ratio < 0.2) {
            s_budget_q16 = s_budget_q16 * 24 / 16;            // 存活率高 → 拉长间隔
            if (s_budget_q16 > 256) s_budget_q16 = 256;       // 上限 16x
        } else if (ratio > 0.7) {
            s_budget_q16 = s_budget_q16 * 16 / 24;            // 回收率高 → 收紧
            if (s_budget_q16 < GC_K_Q16_MIN) s_budget_q16 = GC_K_Q16_MIN;
        }
    }
    u64 budget = s_live_bytes_est * s_budget_q16 / 16;
    if (budget < s_min_budget) budget = s_min_budget;
    s_budget_remaining = budget;
    s_bump_at_gc = s_bump;
    recompute_watermark();

    if (full) {
        s_alloc_since_full = 0;
        s_full_threshold = s_live_bytes_est * 2;
        if (s_full_threshold < s_min_budget) s_full_threshold = s_min_budget;
    }

    s_st.boxes_alloc = atl_gc_boxes_alloc;
    // live_boxes 已由 gc_pending_boxes 结算，惰性清扫前 alloc_bits 仍含死槽。
    s_st.mark_boxes = s_mark_boxes;
    s_st.live_bytes = s_live_bytes_est;
    s_st.heap_bytes = (u64)s_nbox_blocks * GC_BLOCK_BYTES +
                      s_obj.committed + s_big.committed;
    s_st.last_gc_us = now_us() - t0;
    if (full) s_st.last_full_us = s_st.last_gc_us;
    s_st.total_gc_us += s_st.last_gc_us;

    if (s_stw_end_hook) s_stw_end_hook();
    s_in_gc = 0;
}

void gc_collect_full(void)  { gc_collect(1); }
void gc_collect_young(void) { gc_collect(0); }

// 写屏障
static void write_barrier_locked(void* container_box, void* value_box);
void gc_payload_barrier(void* container_box) {
    heap_enter(0);
    write_barrier_locked(container_box, NULL);
    heap_leave();
}

void gc_write_barrier(void* container_box, void* value_box) {
    heap_enter(1);
    write_barrier_locked(container_box, value_box);
    heap_leave();
}

static void write_barrier_locked(void* container_box, void* value_box) {
    if (!container_box) return;
    // 容器是老对象 && 值是年轻对象 → 置卡
    u32 bi, slot;
    if (box_locate(container_box, &bi, &slot)) {
        GcBoxBlock* b = s_box_tab[bi];
        if ((b->flags & GC_BX_OLD) && box_slot_alloc(b, slot) &&
            (!value_box || gc_is_young(value_box))) {
            b->flags |= GC_BX_CARD;
        }
        return;
    }
    GcChunk* c = NULL;
    if (obj_locate_exact(container_box, &c)) {
        if ((c->flags & GC_CH_OLD) && (!value_box || gc_is_young(value_box))) {
            c->flags |= GC_CH_CARD;
        }
    }
}

// 初始化 / 配置
void gc_init(void) {
    if (s_arena) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    s_freq = (double)f.QuadPart;

    s_arena = (u8*)VirtualAlloc(NULL, GC_ARENA_RESERVE, MEM_RESERVE, PAGE_READWRITE);
    s_obj_arena = (u8*)VirtualAlloc(NULL, GC_ARENA_RESERVE, MEM_RESERVE, PAGE_READWRITE);
    if (!s_arena || !s_obj_arena) return;

    GcBoxBlock* b = commit_box_block();
    if (!b) return;
    s_cur_block = b;
    s_cur_block_idx = 0;
    s_bump = b->mem;
    s_bump_end = b->mem + GC_BLOCK_BYTES;
    s_bump_at_gc = s_bump;
    s_budget_remaining = s_min_budget;
    s_full_threshold = s_min_budget;
    atl_gc_cur_alloc = b->alloc_bits;
    atl_gc_cur_mark = b->mark_bits;
    atl_gc_cur_slot = 0;
    recompute_watermark();

    s_ws = (u64*)VirtualAlloc(NULL, GC_WS_SIZE * 8, MEM_COMMIT, PAGE_READWRITE);
    s_alloc_cursor = 0;
}

void gc_set_trace(int tag, GcTraceFn fn) {
    if (tag >= 0 && tag < ATL_TAG_MAX) s_trace[tag] = fn;
}
void gc_set_finalize(int tag, GcFinalizeFn fn) {
    if (tag >= 0 && tag < ATL_TAG_MAX) s_finalize[tag] = fn;
}
void gc_set_min_budget(u64 bytes) {
    heap_enter(1);
    if (bytes < GC_SLOT_BYTES) bytes = GC_SLOT_BYTES;
    s_min_budget = bytes;
    s_budget_remaining = bytes;
    s_bump_at_gc = s_bump;
    recompute_watermark();
    heap_leave();
}
void gc_set_old_age(u32 gc_count) {
    heap_enter(1);
    s_old_age = gc_count ? gc_count : GC_DEFAULT_OLD_AGE;
    heap_leave();
}
void gc_set_stack_scan(GcScanHookFn fn)  { s_stack_scan_hook = fn; }
void gc_set_extra_roots(GcScanHookFn fn) { s_extra_roots_hook = fn; }
void gc_set_stw_hooks(GcHookFn start, GcHookFn end) {
    s_stw_start_hook = start;
    s_stw_end_hook = end;
}
const GcStats* gc_stats(void) { return &s_st; }
void gc_set_debug_sink(void (*fn)(const char*)) { s_sink = fn; }
