/* kernel32/mem.c: Heap*, Virtual*, Global*, memory validation. */
#include "../win32.h"
#include <string.h>

static uint32_t api_HeapCreate(Ctx *c) { (void)c; return 0x00aa0001u; }
static uint32_t api_HeapAlloc(Ctx *c)  { return win32_guest_alloc(c, ARG(2)); }
static uint32_t api_HeapSize(Ctx *c)   { return win32_guest_alloc_size(c, ARG(2)); }
static uint32_t api_HeapReAlloc(Ctx *c) {
    uint32_t oldp = ARG(2), sz = ARG(3);
    uint32_t np = win32_guest_alloc(c, sz);
    uint32_t oldsz = win32_guest_alloc_size(c, oldp);
    if (np && oldsz != 0xffffffffu) memcpy(c->mem + np, c->mem + oldp, sz < oldsz ? sz : oldsz);
    return np;
}
static uint32_t api_VirtualAlloc(Ctx *c) {
    uint32_t addr = ARG(0), sz = ARG(1);
    if (addr >= HEAP_LO && addr < c->memsz) {
        return addr & ~0xfffu; /* MEM_COMMIT inside an already-reserved region */
    }
    /* Reserve 64 KB aligned region (Windows allocation granularity) */
    uint32_t p = win32_guest_alloc(c, sz + 0x10000u);
    if (!p) return 0;
    return (p + 0xffffu) & ~0xffffu;
}
static uint32_t api_VirtualQuery(Ctx *c) {
    uint32_t addr = ARG(0), buf = ARG(1), len = ARG(2);
    if (buf < LOW || buf + 28 > c->memsz || len < 28) return 0;
    st(c, buf + 0,  addr & ~0xfffu, 4);
    st(c, buf + 4,  addr & ~0xfffu, 4);
    st(c, buf + 8,  0x40u, 4);
    st(c, buf + 12, 0x00100000u, 4);
    st(c, buf + 16, 0x1000u, 4);
    st(c, buf + 20, 0x40u, 4);
    st(c, buf + 24, 0x01000000u, 4);
    return 28;
}
static uint32_t api_VirtualProtect(Ctx *c) {
    uint32_t oldp = ARG(3);
    if (oldp >= LOW && oldp + 4 <= c->memsz) st(c, oldp, 0x40u, 4);
    return 1;
}
static uint32_t api_GlobalAlloc(Ctx *c) { return win32_guest_alloc(c, ARG(1)); }
static uint32_t api_GlobalLock(Ctx *c)  { return ARG(0); }
static uint32_t api_GlobalMemoryStatus(Ctx *c) {
    uint32_t p = ARG(0);
    if (p >= LOW && p + 32 <= c->memsz) {
        st(c, p + 0, 32u, 4); st(c, p + 4, 25u, 4);
        st(c, p + 8, 256u << 20, 4); st(c, p + 12, 192u << 20, 4);
        st(c, p + 16, 256u << 20, 4); st(c, p + 20, 192u << 20, 4);
        st(c, p + 24, 256u << 20, 4); st(c, p + 28, 192u << 20, 4);
    }
    return 0;
}

const ApiDef k32_mem_apis[] = {
    {"kernel32.dll", "HeapCreate", 3, api_HeapCreate},
    {"kernel32.dll", "HeapDestroy", 1, win32_noop1},
    {"kernel32.dll", "GetProcessHeap", 0, api_HeapCreate},
    {"kernel32.dll", "HeapAlloc", 3, api_HeapAlloc},
    {"kernel32.dll", "HeapReAlloc", 4, api_HeapReAlloc},
    {"kernel32.dll", "HeapFree", 3, win32_noop1},
    {"kernel32.dll", "HeapSize", 3, api_HeapSize},
    {"kernel32.dll", "VirtualAlloc", 4, api_VirtualAlloc},
    {"kernel32.dll", "VirtualFree", 3, win32_noop1},
    {"kernel32.dll", "VirtualQuery", 3, api_VirtualQuery},
    {"kernel32.dll", "VirtualProtect", 4, api_VirtualProtect},
    {"kernel32.dll", "GlobalAlloc", 2, api_GlobalAlloc},
    {"kernel32.dll", "GlobalLock", 1, api_GlobalLock},
    {"kernel32.dll", "GlobalUnlock", 1, win32_noop1},
    {"kernel32.dll", "GlobalFree", 1, win32_noop0},
    {"kernel32.dll", "GlobalMemoryStatus", 1, api_GlobalMemoryStatus},
    {"kernel32.dll", "IsBadReadPtr", 2, win32_noop0},
    {"kernel32.dll", "IsBadWritePtr", 2, win32_noop0},
    {"kernel32.dll", "IsBadCodePtr", 1, win32_noop0},
};
const size_t k32_mem_api_count = sizeof(k32_mem_apis) / sizeof(k32_mem_apis[0]);
