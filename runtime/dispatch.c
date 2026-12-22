/* Address -> lifted function dispatch (direct-mapped 16K cache + binary search). */
#include "rt.h"
#include <stdio.h>

extern const uint32_t rn_fn_count;
extern const uint32_t rn_fn_addr[];
extern void (*const rn_fn_ptr[])(Ctx *);

#ifdef RN_REF_MAP
unsigned char rn_ref_unmapped[1u << 20];
#endif

/* Nonzero while some thread may need its checkpoint to act: a stop request,
 * a suspended thread or a pending disc swap. Lets dispatch skip the call.
 * Weak, so every library that touches it can define it. */
__attribute__((weak)) unsigned rn_checkpoint_work;

static void call_impl(Ctx *c, uint32_t target) {
    if (__atomic_load_n(&rn_checkpoint_work, __ATOMIC_ACQUIRE)) rn_thread_checkpoint(c);
    if (target >= HOST_BASE) {
        rn_host_call(c, target);
        return;
    }
    static struct { uint32_t addr; void (*fn)(Ctx *); } cache[1 << 14];
    uint32_t slot = (target ^ (target >> 14)) & ((1u << 14) - 1u);
    if (cache[slot].addr == target && cache[slot].fn) {
        cache[slot].fn(c);
        return;
    }

    uint32_t lo = 0, hi = rn_fn_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (rn_fn_addr[mid] < target) lo = mid + 1u;
        else hi = mid;
    }
    if (lo < rn_fn_count && rn_fn_addr[lo] == target) {
        cache[slot].addr = target;
        cache[slot].fn = rn_fn_ptr[lo];
        rn_fn_ptr[lo](c);
        return;
    }

    c->halt = 1;
    c->halt_at = target;
    c->why = "no lifted function";
}

void rn_call(Ctx *c, uint32_t target) {
    static _Thread_local unsigned depth;
    ++depth;
    call_impl(c, target);
    --depth;
    if (!depth && c->jump_target && !c->halt) {
        c->halt = 1;
        c->halt_at = c->jump_target;
        c->why = "no active longjmp continuation";
    }
}

int rn_is_lifted_entry(uint32_t target) {
    uint32_t lo = 0, hi = rn_fn_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (rn_fn_addr[mid] < target) lo = mid + 1u;
        else hi = mid;
    }
    return lo < rn_fn_count && rn_fn_addr[lo] == target;
}

__attribute__((weak)) uint64_t rn_rdtsc(Ctx *c) {
    (void)c;
    return 0x123456789abcdef0ull;
}

void rn_cpuid(Ctx *c, uint32_t *a, uint32_t *b, uint32_t *cc, uint32_t *d) {
    (void)c;
    if (*a == 0) {
        *a = 1;
        *b = 0x756e6547u; /* Genu */
        *d = 0x49656e69u; /* ineI */
        *cc = 0x6c65746eu; /* ntel */
    } else {
        *a = 0x00000681u;
        *b = 0;
        *cc = 0;
        /* No XMM state or SSE lifter yet. Advertising SSE/FXSR makes games
         * select instructions that the recompiler cannot execute. */
        *d = 0x0083f9ffu; /* FPU, TSC, CMOV, MMX */
    }
}

/* Weak fallbacks so difftest.so stops cleanly on host/syscalls without an OS host. */
__attribute__((weak)) void rn_thread_checkpoint(Ctx *c) { (void)c; }
__attribute__((weak)) void rn_host_call(Ctx *c, uint32_t target) {
    c->halt = 1;
    c->halt_at = target;
    c->why = "host_call";
}

__attribute__((weak)) void rn_syscall(Ctx *c) {
    c->halt = 1;
    c->why = "syscall";
}
