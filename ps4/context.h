#ifndef ATLANTIS_PS4_CONTEXT_H
#define ATLANTIS_PS4_CONTEXT_H
#include <stdint.h>
typedef struct {
    void *stack;
    unsigned mxcsr;
    unsigned short x87;
} Ps4Context;
void ps4_swap_context(Ps4Context *old, const Ps4Context *next);
static inline void ps4_make_context(Ps4Context *ctx, void *memory, size_t size, void (*entry)(void)) {
    uintptr_t *sp = (uintptr_t *)(((uintptr_t)memory + size) & ~(uintptr_t)15);
    *--sp = 0;
    *--sp = (uintptr_t)entry;
    for (unsigned i = 0; i < 6; ++i) *--sp = 0;
    ctx->stack = sp;
    __asm__ volatile ("stmxcsr %0" : "=m"(ctx->mxcsr));
    __asm__ volatile ("fnstcw %0" : "=m"(ctx->x87));
}
#endif
