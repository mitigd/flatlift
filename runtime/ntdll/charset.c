/* Single-byte ANSI conversion at the ntdll boundary (Windows-1252). */
#include "ntdll.h"

static int range(Ctx *c, uint32_t p, uint32_t n) {
    return p >= LOW && p <= c->memsz && n <= c->memsz - p;
}
static const uint16_t cp1252[32] = {
    0x20ac,0x0081,0x201a,0x0192,0x201e,0x2026,0x2020,0x2021,
    0x02c6,0x2030,0x0160,0x2039,0x0152,0x008d,0x017d,0x008f,
    0x0090,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,
    0x02dc,0x2122,0x0161,0x203a,0x0153,0x009d,0x017e,0x0178,
};
static uint32_t api_RtlMultiByteToUnicodeN(Ctx *c) {
    uint32_t dst = ARG(0), cap = ARG(1), result = ARG(2), src = ARG(3), n = ARG(4);
    if (n > cap / 2) n = cap / 2;
    if (!range(c, src, n) || !range(c, dst, n * 2)) return STATUS_INVALID_PARAMETER;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t ch = c->mem[src + i];
        st(c, dst + i * 2, ch >= 0x80 && ch < 0xa0 ? cp1252[ch - 0x80] : ch, 2);
    }
    if (range(c, result, 4)) st(c, result, n * 2, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_RtlMultiByteToUnicodeSize(Ctx *c) {
    if (!range(c, ARG(0), 4) || ARG(2) > 0x7fffffffu) return STATUS_INVALID_PARAMETER;
    st(c, ARG(0), ARG(2) * 2, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_RtlUnicodeToMultiByteSize(Ctx *c) {
    if (!range(c, ARG(0), 4)) return STATUS_INVALID_PARAMETER;
    st(c, ARG(0), ARG(2) / 2, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_RtlUnicodeStringToAnsiSize(Ctx *c) {
    return range(c, ARG(0), 8) ? ld(c, ARG(0), 2) / 2 + 1 : 0;
}
static uint32_t api_RtlIsTextUnicode(Ctx *c) {
    uint32_t src = ARG(0), n = ARG(1), flags = ARG(2), found = 0;
    if (!range(c, src, n)) return 0;
    uint32_t mask = range(c, flags, 4) ? ld(c, flags, 4) : 0xffffffffu;
    if (n < 2) { if (range(c, flags, 4)) st(c, flags, 0, 4); return 0; }
    if (n & 1) found |= 0x200;
    uint32_t first = ld(c, src, 2);
    if (first == 0xfeff) found |= 0x8;
    if (first == 0xfffe) found |= 0x80;
    /* Wine/Windows limit the heuristic scan to the first 256 UTF-16 units. */
    uint32_t count = (n - (c->mem[src + n - 1] == 0)) / 2;
    if (count > 256) count = 256;
    unsigned ascii = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t ch = ld(c, src + i * 2, 2);
        if (ch <= 255) ++ascii;
        if (!(ch & 255) || !(ch >> 8)) found |= 0x1000;
        if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ' || ch == 0x3000) found |= 0x4;
        if (ch == 0x0d00 || ch == 0x0a00 || ch == 0x0900 || ch == 0x2000) found |= 0x40;
    }
    if (ascii > count / 2) found |= 0x2;
    found &= mask;
    if (range(c, flags, 4)) st(c, flags, found, 4);
    return !(found & 0x0ff0u) && (found & 0xf00fu) != 0;
}
const ApiDef ntdll_charset_apis[] = {
    {"ntdll.dll", "RtlMultiByteToUnicodeN", 5, api_RtlMultiByteToUnicodeN},
    {"ntdll.dll", "RtlMultiByteToUnicodeSize", 3, api_RtlMultiByteToUnicodeSize},
    {"ntdll.dll", "RtlUnicodeToMultiByteSize", 3, api_RtlUnicodeToMultiByteSize},
    {"ntdll.dll", "RtlUnicodeStringToAnsiSize", 1, api_RtlUnicodeStringToAnsiSize},
    {"ntdll.dll", "RtlIsTextUnicode", 3, api_RtlIsTextUnicode},
};
const size_t ntdll_charset_api_count = sizeof ntdll_charset_apis / sizeof ntdll_charset_apis[0];
