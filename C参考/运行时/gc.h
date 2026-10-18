#ifndef ATL_GC_H
#define ATL_GC_H

#include <stdint.h>
#include <stddef.h>
#include "runtime.h"

typedef uint64_t u64;
typedef uint32_t u32;
typedef uint8_t  u8;

#define ATL_TAG_MAX 14

#define GC_BOX_TAG(b)       (*(u32*)(b))
#define GC_BOX_FLAGS(b)     (*(u32*)((u8*)(b) + 4))
#define GC_BOX_PAYLOAD(b)   (*(u64*)((u8*)(b) + 8))

typedef void (*GcTraceFn)(void* box);
typedef void (*GcFinalizeFn)(void* box);
typedef void (*GcHookFn)(void);
typedef void (*GcScanHookFn)(void);

void   gc_init(void);
void   gc_set_trace(int tag, GcTraceFn fn);
void   gc_set_finalize(int tag, GcFinalizeFn fn);

void*  gc_alloc_box(u32 tag, u64 payload);
void*  gc_alloc_box_slow(u32 tag, u64 payload);

extern u8* atl_gc_bump;
extern u8* atl_gc_bump_end;
extern u8* atl_gc_next;
extern u64* atl_gc_cur_alloc;
extern u64* atl_gc_cur_mark;
extern u32  atl_gc_cur_slot;
extern u64  atl_gc_boxes_alloc;
extern u64  atl_gc_alloc_since_full;
extern u64  atl_gc_live_est;

void*  gc_alloc_obj(u32 tag, u64 payload_size);

void*  gc_alloc_big(u64 size);
void*  gc_realloc_big(void* p, u64 n);
void   gc_free_big(void* p);
void   gc_free_obj(void* p);

void   gc_add_root(void** slot);
void   gc_remove_root(void** slot);
void   gc_add_root_range(void** base, u64 count);
void   gc_push_frame(u64 rbp, const u64* mask);
void   gc_pop_frame(void);
void   gc_scan_range(const void* lo, const void* hi);
void   gc_scan_value(u64 v);
void   gc_set_stack_scan(GcScanHookFn fn);
void   gc_set_extra_roots(GcScanHookFn fn);
void   gc_set_stw_hooks(GcHookFn start, GcHookFn end);

void   gc_collect_full(void);
void   gc_collect_young(void);
void   gc_collect(int full);
void   gc_sweep_all(void);
void   gc_set_min_budget(u64 bytes);
void   gc_set_old_age(u32 gc_count);

void   gc_write_barrier(void* container_box, void* value_box);

int    gc_is_box(const void* p);
int    gc_is_young(const void* p);
int    gc_owns_big(const void* p);

int    gc_mark_box(void* p);
void   gc_mark_big(void* p);
int    gc_help_mark(void);

typedef struct GcStats {
    u64 boxes_alloc;
    u64 obj_alloc;
    u64 big_alloc;
    u64 gcs;
    u64 full_gcs;
    u64 young_gcs;
    u64 mark_boxes;
    u64 live_boxes;
    u64 reclaimed_boxes;
    u64 live_bytes;
    u64 heap_bytes;
    u64 last_gc_us;
    u64 last_full_us;
    u64 total_gc_us;
    u64 overflow_rescans;
    u64 conservative_bytes;
    u64 card_blocks_scanned;
    u64 obj_reclaimed;
    u64 big_reclaimed;
} GcStats;
const GcStats* gc_stats(void);

void gc_set_debug_sink(void (*fn)(const char*));

#endif
