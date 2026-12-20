/* LLVM may lower large aggregate initialization and assignment to these calls.
   Link only for images that actually need them. */
#include "at_native.h"
void *memcpy(void *d, const void *s, usize n) { return aos_copy(d, s, n); }
void *memmove(void *d, const void *s, usize n) { return aos_move(d, s, n); }
void *memset(void *d, int x, usize n) { return aos_fill(d, (u8)x, n); }
int memcmp(const void *a, const void *b, usize n) {
    for (usize i = 0; i < n; ++i) {
        int delta = ((const u8 *)a)[i] - ((const u8 *)b)[i];
        if (delta) return delta;
    }
    return 0;
}
