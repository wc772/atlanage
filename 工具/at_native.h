/* Freestanding x86-64 definitions. No OS headers or imported functions. */
#pragma once
typedef signed char i8;
typedef unsigned char u8;
typedef signed short i16;
typedef unsigned short u16;
typedef signed int i32;
typedef unsigned int u32;
typedef signed long long i64;
typedef unsigned long long u64;
typedef __SIZE_TYPE__ usize;
typedef __PTRDIFF_TYPE__ isize;
typedef void *p;
typedef _Bool bool;
typedef float f32;
typedef double f64;
_Static_assert(sizeof(p) == 8 && sizeof(u64) == 8 && sizeof(i32) == 4, "x64 target required");

#define INLINE static __inline__ __attribute__((always_inline))
#define ACCESS(B) \
    INLINE u##B aos_read##B(const void *a) { \
        u##B v; __builtin_memcpy(&v, a, sizeof(v)); return v; \
    } \
    INLINE void aos_write##B(void *a, u##B v) { __builtin_memcpy(a, &v, sizeof(v)); } \
    INLINE u##B aos_vread##B(const volatile void *a) { return *(const volatile u##B *)a; } \
    INLINE void aos_vwrite##B(volatile void *a, u##B v) { *(volatile u##B *)a = v; }
ACCESS(8)
ACCESS(16)
ACCESS(32)
ACCESS(64)

INLINE void *aos_copy(void *d, const void *s, usize n) {
    for (usize i = 0; i < n; ++i) ((u8 *)d)[i] = ((const u8 *)s)[i];
    return d;
}
INLINE void *aos_move(void *d, const void *s, usize n) {
    if ((usize)d < (usize)s) return aos_copy(d, s, n);
    while (n) { --n; ((u8 *)d)[n] = ((const u8 *)s)[n]; }
    return d;
}
INLINE void *aos_fill(void *d, u8 v, usize n) {
    for (usize i = 0; i < n; ++i) ((u8 *)d)[i] = v;
    return d;
}
INLINE void *aos_zero(void *d, usize n) { return aos_fill(d, 0, n); }
INLINE void aos_fence(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
INLINE void aos_compiler_fence(void) { __asm__ volatile("" ::: "memory"); }
#define aos_cas(a,expected,value) __atomic_compare_exchange_n((a),(expected),(value),0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)
#define aos_load(a) __atomic_load_n((a),__ATOMIC_SEQ_CST)
#define aos_store(a,v) __atomic_store_n((a),(v),__ATOMIC_SEQ_CST)
#define aos_add(a,v) __atomic_fetch_add((a),(v),__ATOMIC_SEQ_CST)
#define aos_exchange(a,v) __atomic_exchange_n((a),(v),__ATOMIC_SEQ_CST)

/* Operand order is Intel (-masm=intel). Volatile accesses do not replace fences. */
#define PORT(B, REG) \
    INLINE u##B aos_in##B(u16 port) { \
        u##B v; __asm__ volatile("in " REG ", dx" : "=a"(v) : "d"(port) : "memory"); return v; \
    } \
    INLINE void aos_out##B(u16 port, u##B v) { \
        __asm__ volatile("out dx, " REG :: "a"(v), "d"(port) : "memory"); \
    }
PORT(8, "al")
PORT(16, "ax")
PORT(32, "eax")
#define GET_CR(N) INLINE usize aos_get_cr##N(void) { \
    usize v; __asm__ volatile("mov %0, cr" #N : "=r"(v) :: "memory"); return v; }
#define SET_CR(N) INLINE void aos_set_cr##N(usize v) { \
    __asm__ volatile("mov cr" #N ", %0" :: "r"(v) : "memory"); }
GET_CR(0) SET_CR(0)
GET_CR(2)
GET_CR(3) SET_CR(3)
GET_CR(4) SET_CR(4)
GET_CR(8) SET_CR(8)
INLINE void aos_halt(void) { __asm__ volatile("hlt" ::: "memory"); }
INLINE void aos_pause(void) { __asm__ volatile("pause" ::: "memory"); }
INLINE void aos_cli(void) { __asm__ volatile("cli" ::: "memory"); }
INLINE void aos_sti(void) { __asm__ volatile("sti" ::: "memory"); }
INLINE void aos_break(void) { __asm__ volatile("int3" ::: "memory"); }
INLINE void aos_invlpg(const void *a) { __asm__ volatile("invlpg [%0]" :: "r"(a) : "memory"); }
INLINE void aos_lgdt(const void *a) { __asm__ volatile("lgdt [%0]" :: "r"(a) : "memory"); }
INLINE void aos_lidt(const void *a) { __asm__ volatile("lidt [%0]" :: "r"(a) : "memory"); }
INLINE usize aos_flags(void) {
    usize bits;
    __asm__ volatile("pushfq\npop %0" : "=r"(bits) :: "memory");
    return bits;
}
INLINE void aos_set_flags(usize v) {
    __asm__ volatile("push %0\npopfq" :: "r"(v) : "memory", "cc");
}
INLINE u64 aos_rdtsc(void) {
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}
INLINE u64 aos_rdmsr(u32 ix) {
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(ix) : "memory");
    return ((u64)hi << 32) | lo;
}
INLINE void aos_wrmsr(u32 ix, u64 v) {
    __asm__ volatile("wrmsr" :: "c"(ix), "a"((u32)v), "d"((u32)(v >> 32)) : "memory");
}
INLINE void aos_cpuid(u32 leaf, u32 subleaf, u32 *v) {
    __asm__ volatile("cpuid" : "=a"(v[0]), "=b"(v[1]), "=c"(v[2]), "=d"(v[3])
                     : "a"(leaf), "c"(subleaf) : "memory");
}
#define aos_frame() __builtin_frame_address(0)
INLINE __attribute__((noreturn)) void aos_fault(u64 code) {
    __asm__ volatile("ud2" :: "a"(code) : "memory");
    __builtin_unreachable();
}
