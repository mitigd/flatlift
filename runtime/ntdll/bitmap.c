/* ntdll/bitmap.c: RTL_BITMAP helpers (RtlInitializeBitMap, RtlSetBits, RtlAreBitsClear).
 * RTL_BITMAP is { ULONG SizeOfBitMap; ULONG *Buffer; }; bits are LSB-first within
 * each ULONG, as on Windows. */
#include "ntdll.h"

static int valid(Ctx *c, uint32_t p, uint32_t n) { return p >= LOW && p <= c->memsz && n <= c->memsz - p; }

/* Reads the bitmap's size and buffer; 0 when the header or buffer is unusable. */
static int bitmap(Ctx *c, uint32_t bm, uint32_t *size, uint32_t *buf) {
    if (!valid(c, bm, 8)) return 0;
    *size = ld(c, bm, 4);
    *buf = ld(c, bm + 4, 4);
    return valid(c, *buf, ((*size + 31) / 32) * 4);
}

/* VOID RtlInitializeBitMap(RTL_BITMAP *, ULONG *buffer, ULONG bits) */
static uint32_t api_RtlInitializeBitMap(Ctx *c) {
    uint32_t bm = ARG(0);
    if (!valid(c, bm, 8)) return 0;
    st(c, bm, ARG(2), 4);
    st(c, bm + 4, ARG(1), 4);
    return 0;
}

/* VOID RtlSetBits(RTL_BITMAP *, ULONG start, ULONG count) */
static uint32_t api_RtlSetBits(Ctx *c) {
    uint32_t size, buf, start = ARG(1), count = ARG(2);
    if (!bitmap(c, ARG(0), &size, &buf) || start > size || count > size - start) return 0;
    for (uint32_t i = start; i < start + count; ++i) c->mem[buf + i / 8] |= (uint8_t)(1u << (i % 8));
    return 0;
}

/* BOOLEAN RtlAreBitsClear(RTL_BITMAP *, ULONG start, ULONG count) */
static uint32_t api_RtlAreBitsClear(Ctx *c) {
    uint32_t size, buf, start = ARG(1), count = ARG(2);
    if (!bitmap(c, ARG(0), &size, &buf) || start > size || count > size - start) return 0;
    for (uint32_t i = start; i < start + count; ++i)
        if (c->mem[buf + i / 8] & (1u << (i % 8))) return 0;
    return 1;
}

const ApiDef ntdll_bitmap_apis[] = {
    {"ntdll.dll", "RtlInitializeBitMap", 3, api_RtlInitializeBitMap},
    {"ntdll.dll", "RtlSetBits", 3, api_RtlSetBits},
    {"ntdll.dll", "RtlAreBitsClear", 3, api_RtlAreBitsClear},
};
const size_t ntdll_bitmap_api_count = sizeof(ntdll_bitmap_apis) / sizeof(ntdll_bitmap_apis[0]);
