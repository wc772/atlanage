// 垃圾回收器接口和对象布局。
#ifndef ATL_GC_H
#define ATL_GC_H

#include <stdint.h>
#include <stddef.h>
#include "runtime.h"   // 复用 AtlTag 枚举与 AtlObj 布局（避免 tag 双源漂移）

typedef uint64_t u64;
typedef uint32_t u32;
typedef uint8_t  u8;

#define ATL_TAG_MAX 14

// 盒布局（24B）：[0]=tag u32, [4]=flags u32, [8..24)=payload
#define GC_BOX_TAG(b)       (*(u32*)(b))
#define GC_BOX_FLAGS(b)     (*(u32*)((u8*)(b) + 4))
#define GC_BOX_PAYLOAD(b)   (*(u64*)((u8*)(b) + 8))

typedef void (*GcTraceFn)(void* box);        // 标记时按 tag 追踪子引用
typedef void (*GcFinalizeFn)(void* box);     // 清扫死对象时释放负载/外部资源
typedef void (*GcHookFn)(void);              // STW 开始/结束钩子
typedef void (*GcScanHookFn)(void);          // 额外根扫描钩子（线程/任务卡）

void   gc_init(void);
void   gc_set_trace(int tag, GcTraceFn fn);
void   gc_set_finalize(int tag, GcFinalizeFn fn);

// 普通 24B 盒：唯一会在慢路径触发 GC 的分配函数
void*  gc_alloc_box(u32 tag, u64 payload);
void*  gc_alloc_box_slow(u32 tag, u64 payload);   // 内联快路径的慢路径入口

// 内联快路径读取的 bump 全局（由 gc_alloc_box/recompute 维护）
extern u8* atl_gc_bump;
extern u8* atl_gc_bump_end;
extern u8* atl_gc_next;
extern u64* atl_gc_cur_alloc;
extern u64* atl_gc_cur_mark;
extern u32  atl_gc_cur_slot;
extern u64  atl_gc_boxes_alloc;
extern u64  atl_gc_alloc_since_full;
extern u64  atl_gc_live_est;
// 变长对象（RESULT 32B / TASK 640B / CHAN 272B 等）：GC 内部 32B 头 + 负载，
// 负载首 4 字节写 tag、其余清零；返回的指针即 AtlObj*。
void*  gc_alloc_obj(u32 tag, u64 payload_size);
// 大对象负载（字符串缓冲/items 数组/实例数据/字典哈希）：不触发 GC
void*  gc_alloc_big(u64 size);
void*  gc_realloc_big(void* p, u64 n);
void   gc_free_big(void* p);                  // 显式释放（等价 内存.释放，仅限非追踪负载）
void   gc_free_obj(void* p);                  // 显式释放变长对象（调试/特殊路径）

// 根集
void   gc_add_root(void** slot);              // 注册根槽
void   gc_remove_root(void** slot);
void   gc_add_root_range(void** base, u64 count); // 连续根槽区间
// 影子帧跟随逻辑执行栈，只有所属上下文能压弹。收集器只在 STW 期间扫描其他栈。
typedef struct {
    struct GcShadowFrame* frames;
    u64 count, capacity;
} GcFrames;
typedef GcFrames* (*GcFrameSource)(void);
void   gc_set_frame_source(GcFrameSource source);
void   gc_push_frame(u64 rbp, const u64* mask);   // 影子栈帧：rbp + 静态掩码
void   gc_pop_frame(void);
void   gc_unwind_frames(u64 handler_rbp);
void   gc_release_frames(GcFrames* stack);
void   gc_mark_frames(const GcFrames* stack);
void   gc_scan_range(const void* lo, const void* hi); // 保守扫描 [lo,hi) 8B 对齐槽
void   gc_scan_value(u64 v);                  // 扫描单个可能的指针值
void   gc_set_stack_scan(GcScanHookFn fn);    // 当前线程栈扫描钩子（默认 GetCurrentThreadStackLimits）
void   gc_set_extra_roots(GcScanHookFn fn);   // 其他线程/任务卡/通道等额外根
void   gc_set_stw_hooks(GcHookFn start, GcHookFn end); // 多线程 STW 协议接入点
typedef void (*GcHeapEnterFn)(int can_park);
void   gc_set_mutator_hooks(GcHeapEnterFn enter, GcHookFn leave);

// 收集
void   gc_collect_full(void);                 // 全量标记-清除（显式入口，如 内存.回收()）
void   gc_collect_young(void);                // 年轻代收集
void   gc_collect(int full);                  // full=0 年轻 GC，full=1 全量 GC
void   gc_sweep_all(void);                    // 惰性清扫：强制完成全部待清扫块
void   gc_set_min_budget(u64 bytes);          // 预算下限（生产默认 16MB；测试可调小）
void   gc_set_old_age(u32 gc_count);          // 晋升年龄阈值（默认 3）

// 写屏障
void   gc_write_barrier(void* container_box, void* value_box);
void   gc_payload_barrier(void* container_box); // 盒子更换大对象负载，不引入停车点

// 地址校验
int    gc_is_box(const void* p);              // 盒竞技场或变长对象区中的已分配对象
int    gc_is_young(const void* p);            // 对象是否在年轻代
int    gc_owns_big(const void* p);            // 是否某大对象负载（遍历，仅供断言/测试）

// 供追踪回调调用
int    gc_mark_box(void* p);                  // 标记盒/变长对象并入工作栈；1=新标记
void   gc_mark_big(void* p);                  // 标记大对象负载
int    gc_help_mark(void);                    // 停车工人帮忙消费标记工作栈

// 统计
typedef struct GcStats {
    u64 boxes_alloc;          // 累计盒分配
    u64 obj_alloc;            // 累计变长对象分配
    u64 big_alloc;            // 累计大对象分配
    u64 gcs;                  // GC 总次数（full+young）
    u64 full_gcs;             // 全量 GC 次数
    u64 young_gcs;            // 年轻 GC 次数
    u64 mark_boxes;           // 上次 GC 标记对象数
    u64 live_boxes;           // 上次 GC 存活盒数
    u64 reclaimed_boxes;      // 上次 GC 回收盒数
    u64 live_bytes;           // 上次 GC 后存活字节（盒+变长+负载）
    u64 heap_bytes;           // 当前已提交堆字节
    u64 last_gc_us;           // 上次 GC 耗时(us)
    u64 last_full_us;         // 上次全量 GC 耗时(us)
    u64 total_gc_us;          // 累计 GC 耗时
    u64 overflow_rescans;     // 工作栈溢出重扫次数
    u64 conservative_bytes;   // 上次 GC 保守扫描字节数
    u64 card_blocks_scanned;  // 上次年轻 GC 扫描的老块数
    u64 obj_reclaimed;        // 上次 GC 回收变长对象数
    u64 big_reclaimed;        // 上次 GC 回收大对象数
} GcStats;
const GcStats* gc_stats(void);

void gc_set_debug_sink(void (*fn)(const char*)); // 调试输出钩子（默认无输出）

#endif
