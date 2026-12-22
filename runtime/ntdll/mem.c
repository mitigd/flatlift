/* ntdll/mem.c: Nt*VirtualMemory and Rtl*Heap primitives. */
#define _DEFAULT_SOURCE
#include "ntdll.h"
#include <stdio.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include "host/host_platform.h"
#else
#include <sys/mman.h>
#endif

/* Virtual memory regions with NT semantics: a region is reserved as a whole, its
 * pages are committed and decommitted individually, committed pages start zeroed
 * (a decommitted page reads as zero when committed again), and release frees the
 * whole reservation. Guest memory is one private anonymous mapping, so zeroing a
 * span with MADV_DONTNEED also hands its RAM back. Space comes from the guest
 * allocator and is not reused after release. */
#define MEM_COMMIT      0x00001000u
#define MEM_RESERVE     0x00002000u
#define MEM_DECOMMIT    0x00004000u
#define MEM_RELEASE     0x00008000u
#define MEM_FREE        0x00010000u
#define MEM_PRIVATE     0x00020000u
#define MEM_RESET       0x00080000u
#define MEM_TOP_DOWN    0x00100000u
#define STATUS_CONFLICTING_ADDRESSES 0xC0000018u
#define STATUS_NOT_COMMITTED         0xC000002Du
#define STATUS_FREE_VM_NOT_AT_BASE   0xC000009Fu
#define STATUS_MEMORY_NOT_ALLOCATED  0xC00000A0u
#define PAGE 0x1000u

typedef struct {
    uint32_t base, size, alloc_protect;
    uint8_t *committed; /* per page */
    uint32_t *protect;  /* per page, while committed */
} VmRegion;
static VmRegion *g_vm;
static size_t g_vm_count, g_vm_cap;
static pthread_mutex_t g_vm_lock = PTHREAD_MUTEX_INITIALIZER;

static VmRegion *vm_find(uint32_t a) {
    for (size_t i = 0; i < g_vm_count; ++i)
        if (a >= g_vm[i].base && a - g_vm[i].base < g_vm[i].size) return &g_vm[i];
    return NULL;
}
static void vm_zero(Ctx *c, uint32_t a, uint32_t n) {
#ifdef _WIN32
    if (n >= 0x10000u && fl_host_zero_pages(c->mem + a, n)) return;
#else
    if (n >= 0x10000u && madvise(c->mem + a, n, MADV_DONTNEED) == 0) return;
#endif
    memset(c->mem + a, 0, n);
}
static VmRegion *vm_add(uint32_t base, uint32_t size, uint32_t protect) {
    if (g_vm_count == g_vm_cap) {
        size_t cap = g_vm_cap ? g_vm_cap * 2 : 64;
        VmRegion *n = realloc(g_vm, cap * sizeof *n);
        if (!n) return NULL;
        g_vm = n; g_vm_cap = cap;
    }
    VmRegion *r = &g_vm[g_vm_count];
    r->committed = calloc(size / PAGE, 1);
    r->protect = calloc(size / PAGE, sizeof *r->protect);
    if (!r->committed || !r->protect) { free(r->committed); free(r->protect); return NULL; }
    r->base = base; r->size = size; r->alloc_protect = protect;
    ++g_vm_count;
    return r;
}
static void vm_remove(VmRegion *r) {
    free(r->committed); free(r->protect);
    *r = g_vm[--g_vm_count];
}
static uint32_t vm_reserve(Ctx *c, uint32_t size) {
    uint32_t p = win32_guest_alloc(c, size + 0x10000u);
    return p ? (p + 0xffffu) & ~0xffffu : 0;
}
static void vm_commit(Ctx *c, VmRegion *r, uint32_t lo, uint32_t hi, uint32_t protect) {
    for (uint32_t a = lo; a < hi; a += PAGE) {
        uint32_t k = (a - r->base) / PAGE;
        if (!r->committed[k]) { vm_zero(c, a, PAGE); r->committed[k] = 1; }
        r->protect[k] = protect;
    }
}

/* Host-side allocations (DIB section bits): a committed read-write region. */
uint32_t nt_allocate_virtual(Ctx *c, uint32_t size) {
    size = (size + PAGE - 1) & ~(PAGE - 1);
    pthread_mutex_lock(&g_vm_lock);
    uint32_t base = vm_reserve(c, size);
    VmRegion *r = base ? vm_add(base, size, 0x04u) : NULL;
    if (r) vm_commit(c, r, base, base + size, 0x04u);
    pthread_mutex_unlock(&g_vm_lock);
    return r ? base : 0;
}
void nt_free_virtual(Ctx *c, uint32_t base) {
    pthread_mutex_lock(&g_vm_lock);
    VmRegion *r = vm_find(base);
    if (r && r->base == base) { vm_zero(c, r->base, r->size); vm_remove(r); }
    pthread_mutex_unlock(&g_vm_lock);
}

/* NtAllocateVirtualMemory(process, *base, zero_bits, *size, type, protect) */
static uint32_t api_NtAllocateVirtualMemory(Ctx *c) {
    uint32_t base_ptr = ARG(1), size_ptr = ARG(3), type = ARG(4), protect = ARG(5);
    if (base_ptr < LOW || base_ptr + 4 > c->memsz || size_ptr < LOW || size_ptr + 4 > c->memsz)
        return STATUS_INVALID_PARAMETER;
    uint32_t addr = ld(c, base_ptr, 4), size = ld(c, size_ptr, 4);
    if (getenv("FL_VM_TRACE"))
        fprintf(stderr, "[vm] Alloc base=0x%08x size=0x%x type=0x%x prot=0x%x\n", addr, size, type, protect);
    if (!size || !(type & (MEM_COMMIT | MEM_RESERVE | MEM_RESET))) return STATUS_INVALID_PARAMETER;
    if (type & ~(MEM_COMMIT | MEM_RESERVE | MEM_RESET | MEM_TOP_DOWN)) return STATUS_INVALID_PARAMETER;
    uint32_t status = STATUS_SUCCESS, lo, hi;
    pthread_mutex_lock(&g_vm_lock);
    if (!addr) {
        /* A new reservation; MEM_COMMIT alone with no address reserves too. */
        if (type & MEM_RESET) { status = STATUS_INVALID_PARAMETER; goto out; }
        hi = (size + PAGE - 1) & ~(PAGE - 1);
        lo = vm_reserve(c, hi);
        VmRegion *r = lo ? vm_add(lo, hi, protect) : NULL;
        if (!r) { status = STATUS_NO_MEMORY; goto out; }
        if (type & MEM_COMMIT) vm_commit(c, r, lo, lo + hi, protect);
        st(c, base_ptr, lo, 4); st(c, size_ptr, hi, 4);
        goto out;
    }
    lo = addr & ~(PAGE - 1);
    hi = (uint32_t)(((uint64_t)addr + size + PAGE - 1) & ~(uint64_t)(PAGE - 1));
    VmRegion *r = vm_find(lo);
    if (!r) {
        /* Reserve at the requested address when the range is free, as Windows
         * does for VirtualAlloc(lpAddress, ..., MEM_RESERVE). */
        int conflict = lo < HEAP_LO || win32_guest_alloc_overlaps(lo, hi);
        for (uint32_t i = 0; !conflict && i < rn_image_count; ++i) {
            uint32_t ib = rn_images[i].base, ie = ib + rn_images[i].size;
            if (lo < ie && hi > ib) conflict = 1;
        }
        for (size_t i = 0; !conflict && i < g_vm_count; ++i) {
            uint32_t vb = g_vm[i].base, ve = vb + g_vm[i].size;
            if (lo < ve && hi > vb) conflict = 1;
        }
        if (conflict) { status = STATUS_CONFLICTING_ADDRESSES; goto out; }
        r = vm_add(lo, hi - lo, protect);
        if (!r) { status = STATUS_NO_MEMORY; goto out; }
        if (type & MEM_COMMIT) vm_commit(c, r, lo, hi, protect);
        st(c, base_ptr, lo, 4); st(c, size_ptr, hi - lo, 4);
        goto out;
    }
    if ((type & MEM_RESERVE) || hi - r->base > r->size) {
        status = STATUS_CONFLICTING_ADDRESSES;
        goto out;
    }
    if (type & MEM_COMMIT) vm_commit(c, r, lo, hi, protect);
    /* MEM_RESET only says the contents no longer matter; they may stay. */
    st(c, base_ptr, lo, 4); st(c, size_ptr, hi - lo, 4);
out:
    pthread_mutex_unlock(&g_vm_lock);
    return status;
}

/* NtFreeVirtualMemory(process, *base, *size, type): MEM_DECOMMIT or MEM_RELEASE. */
static uint32_t api_NtFreeVirtualMemory(Ctx *c) {
    uint32_t base_ptr = ARG(1), size_ptr = ARG(2), type = ARG(3);
    if (base_ptr < LOW || base_ptr + 4 > c->memsz || size_ptr < LOW || size_ptr + 4 > c->memsz)
        return STATUS_INVALID_PARAMETER;
    if (type != MEM_DECOMMIT && type != MEM_RELEASE) return STATUS_INVALID_PARAMETER;
    uint32_t addr = ld(c, base_ptr, 4), size = ld(c, size_ptr, 4), status = STATUS_SUCCESS;
    pthread_mutex_lock(&g_vm_lock);
    VmRegion *r = vm_find(addr);
    if (!r) { status = STATUS_MEMORY_NOT_ALLOCATED; goto out; }
    if (type == MEM_RELEASE) {
        if (addr != r->base) { status = STATUS_FREE_VM_NOT_AT_BASE; goto out; }
        if (size) { status = STATUS_INVALID_PARAMETER; goto out; }
        st(c, base_ptr, r->base, 4); st(c, size_ptr, r->size, 4);
        vm_zero(c, r->base, r->size);
        vm_remove(r);
        goto out;
    }
    uint32_t lo = addr & ~(PAGE - 1);
    uint32_t hi = size ? (uint32_t)(((uint64_t)addr + size + PAGE - 1) & ~(uint64_t)(PAGE - 1)) : r->base + r->size;
    if (hi - r->base > r->size) { status = STATUS_INVALID_PARAMETER; goto out; }
    for (uint32_t a = lo; a < hi; a += PAGE) {
        uint32_t k = (a - r->base) / PAGE;
        r->committed[k] = 0; r->protect[k] = 0;
    }
    vm_zero(c, lo, hi - lo); /* committed again later, these pages read as zero */
    st(c, base_ptr, lo, 4); st(c, size_ptr, hi - lo, 4);
out:
    pthread_mutex_unlock(&g_vm_lock);
    return status;
}

/* NtProtectVirtualMemory(process, *base, *size, new, *old) */
static uint32_t api_NtProtectVirtualMemory(Ctx *c) {
    uint32_t base_ptr = ARG(1), size_ptr = ARG(2), prot = ARG(3), oldp = ARG(4);
    if (base_ptr < LOW || base_ptr + 4 > c->memsz || size_ptr < LOW || size_ptr + 4 > c->memsz)
        return STATUS_INVALID_PARAMETER;
    uint32_t addr = ld(c, base_ptr, 4), size = ld(c, size_ptr, 4), status = STATUS_SUCCESS;
    uint32_t lo = addr & ~(PAGE - 1);
    uint32_t hi = (uint32_t)(((uint64_t)addr + (size ? size : 1) + PAGE - 1) & ~(uint64_t)(PAGE - 1));
    uint32_t old = 0x40u; /* image and heap memory: PAGE_EXECUTE_READWRITE, not tracked */
    pthread_mutex_lock(&g_vm_lock);
    VmRegion *r = vm_find(lo);
    if (r) {
        if (hi - r->base > r->size) { status = STATUS_CONFLICTING_ADDRESSES; goto out; }
        for (uint32_t a = lo; a < hi; a += PAGE)
            if (!r->committed[(a - r->base) / PAGE]) { status = STATUS_NOT_COMMITTED; goto out; }
        old = r->protect[(lo - r->base) / PAGE];
        for (uint32_t a = lo; a < hi; a += PAGE) r->protect[(a - r->base) / PAGE] = prot;
    }
    st(c, base_ptr, lo, 4); st(c, size_ptr, hi - lo, 4);
    if (oldp >= LOW && oldp + 4 <= c->memsz) st(c, oldp, old, 4);
out:
    pthread_mutex_unlock(&g_vm_lock);
    return status;
}

/* NtQueryVirtualMemory(process, addr, class, buf, len, *retlen): MemoryBasicInformation. */
static uint32_t api_NtQueryVirtualMemory(Ctx *c) {
    uint32_t addr = ARG(1), info_cls = ARG(2), buf = ARG(3), len = ARG(4), retlen = ARG(5);
    if (info_cls != 0) return STATUS_NOT_IMPLEMENTED;
    if (buf < LOW || len < 28 || buf + 28 > c->memsz) return STATUS_INVALID_PARAMETER;
    uint32_t page = addr & ~(PAGE - 1);
    pthread_mutex_lock(&g_vm_lock);
    VmRegion *r = vm_find(page);
    if (r) {
        /* The run of pages from addr with the same state and protection. */
        uint32_t k = (page - r->base) / PAGE, n = r->size / PAGE, e = k;
        while (e < n && r->committed[e] == r->committed[k] && r->protect[e] == r->protect[k]) ++e;
        st(c, buf + 0, page, 4);
        st(c, buf + 4, r->base, 4);
        st(c, buf + 8, r->alloc_protect, 4);
        st(c, buf + 12, (e - k) * PAGE, 4);
        st(c, buf + 16, r->committed[k] ? MEM_COMMIT : MEM_RESERVE, 4);
        st(c, buf + 20, r->committed[k] ? r->protect[k] : 0u, 4);
        st(c, buf + 24, MEM_PRIVATE, 4);
    } else {
        /* Images, stacks and the heap: committed read-write-execute memory. */
        st(c, buf + 0,  page, 4);
        st(c, buf + 4,  page, 4);
        st(c, buf + 8,  0x40u, 4);
        st(c, buf + 12, PAGE, 4);
        st(c, buf + 16, MEM_COMMIT, 4);
        st(c, buf + 20, 0x40u, 4);
        st(c, buf + 24, 0x01000000u, 4);
    }
    pthread_mutex_unlock(&g_vm_lock);
    if (retlen >= LOW && retlen + 4 <= c->memsz) st(c, retlen, 28u, 4);
    return STATUS_SUCCESS;
}

static uint32_t api_RtlCreateHeap(Ctx *c)  { (void)c; return 0x00aa0001u; }
static uint32_t api_RtlDestroyHeap(Ctx *c) { (void)c; return 0; }
static uint32_t api_RtlAllocateHeap(Ctx *c) { return win32_guest_alloc(c, ARG(2)); }
static uint32_t api_RtlReAllocateHeap(Ctx *c) {
    uint32_t oldp = ARG(2), sz = ARG(3);
    uint32_t np = win32_guest_alloc(c, sz);
    uint32_t oldsz = win32_guest_alloc_size(c, oldp);
    if (np && oldsz != 0xffffffffu) memcpy(c->mem + np, c->mem + oldp, sz < oldsz ? sz : oldsz);
    return np;
}
static uint32_t api_RtlFreeHeap(Ctx *c) { (void)c; return 1; }
static uint32_t api_RtlSizeHeap(Ctx *c) { return win32_guest_alloc_size(c, ARG(2)); }

const ApiDef ntdll_mem_apis[] = {
    {"ntdll.dll", "NtAllocateVirtualMemory", 6, api_NtAllocateVirtualMemory},
    {"ntdll.dll", "NtFreeVirtualMemory", 4, api_NtFreeVirtualMemory},
    {"ntdll.dll", "NtProtectVirtualMemory", 5, api_NtProtectVirtualMemory},
    {"ntdll.dll", "NtQueryVirtualMemory", 6, api_NtQueryVirtualMemory},
    {"ntdll.dll", "RtlCreateHeap", 6, api_RtlCreateHeap},
    {"ntdll.dll", "RtlDestroyHeap", 1, api_RtlDestroyHeap},
    {"ntdll.dll", "RtlAllocateHeap", 3, api_RtlAllocateHeap},
    {"ntdll.dll", "RtlReAllocateHeap", 4, api_RtlReAllocateHeap},
    {"ntdll.dll", "RtlFreeHeap", 3, api_RtlFreeHeap},
    {"ntdll.dll", "RtlSizeHeap", 3, api_RtlSizeHeap},
};
const size_t ntdll_mem_api_count = sizeof(ntdll_mem_apis) / sizeof(ntdll_mem_apis[0]);
