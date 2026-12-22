/* kernel32/string.c: codepages, MBCS/UTF-16, GetStringType, LCMapString, lstr*. */
#define _GNU_SOURCE
#include "../win32.h"
#include <ctype.h>
#include <string.h>
#include <strings.h>

static uint32_t api_GetACP(Ctx *c) { (void)c; return 1252; }
static uint32_t api_GetCPInfo(Ctx *c) {
    uint32_t p = ARG(1);
    if (p >= LOW && p + 20 <= c->memsz) { memset(c->mem + p, 0, 20); st(c, p, 1, 4); c->mem[p + 4] = '?'; }
    return 1;
}
static uint32_t api_MultiByteToWideChar(Ctx *c) {
    uint32_t src = ARG(2), srclen = ARG(3), dst = ARG(4), dstlen = ARG(5);
    if (src < LOW || src >= c->memsz) return 0;
    int n = (int32_t)srclen < 0 ? (int)strlen((const char *)(c->mem + src)) + 1 : (int)srclen;
    if (dstlen == 0) return (uint32_t)n;
    int m = n < (int)dstlen ? n : (int)dstlen;
    for (int i = 0; i < m; ++i) st(c, dst + (uint32_t)(i * 2), c->mem[src + i], 2);
    return (uint32_t)m;
}
static uint32_t api_WideCharToMultiByte(Ctx *c) {
    uint32_t src = ARG(2), srclen = ARG(3), dst = ARG(4), dstlen = ARG(5);
    if (src < LOW || src >= c->memsz) return 0;
    int n = 0;
    if ((int32_t)srclen < 0) { while (ld(c, src + (uint32_t)(n * 2), 2)) n++; n++; }
    else n = (int)srclen;
    if (dstlen == 0) return (uint32_t)n;
    int m = n < (int)dstlen ? n : (int)dstlen;
    for (int i = 0; i < m; ++i) c->mem[dst + i] = (uint8_t)ld(c, src + (uint32_t)(i * 2), 2);
    return (uint32_t)m;
}
static uint32_t api_GetStringTypeA(Ctx *c) {
    uint32_t src = ARG(2), srclen = ARG(3), dst = ARG(4);
    if (src < LOW || dst < LOW) return 0;
    int n = (int32_t)srclen < 0 ? (int)strlen((const char *)(c->mem + src)) + 1 : (int)srclen;
    for (int i = 0; i < n; ++i) {
        unsigned char ch = c->mem[src + i];
        uint16_t t = 0;
        if (isupper(ch)) t |= 0x0001; if (islower(ch)) t |= 0x0002; if (isdigit(ch)) t |= 0x0004;
        if (isspace(ch)) t |= 0x0008; if (ispunct(ch)) t |= 0x0010; if (iscntrl(ch)) t |= 0x0020;
        if (ch == ' ')   t |= 0x0040; if (isxdigit(ch)) t |= 0x0080; if (isalpha(ch)) t |= 0x0100;
        st(c, dst + (uint32_t)(i * 2), t, 2);
    }
    return 1;
}
static uint32_t api_GetStringTypeW(Ctx *c) {
    uint32_t src = ARG(1), srclen = ARG(2), dst = ARG(3);
    if (src < LOW || dst < LOW) return 0;
    int n = (int32_t)srclen < 0 ? 1 : (int)srclen;
    for (int i = 0; i < n; ++i) {
        uint16_t ch = (uint16_t)ld(c, src + (uint32_t)(i * 2), 2);
        uint16_t t = 0;
        if (ch < 128) {
            if (isupper(ch)) t |= 0x0001; if (islower(ch)) t |= 0x0002; if (isdigit(ch)) t |= 0x0004;
            if (isspace(ch)) t |= 0x0008; if (ispunct(ch)) t |= 0x0010; if (iscntrl(ch)) t |= 0x0020;
            if (ch == ' ')   t |= 0x0040; if (isxdigit(ch)) t |= 0x0080; if (isalpha(ch)) t |= 0x0100;
        }
        st(c, dst + (uint32_t)(i * 2), t, 2);
    }
    return 1;
}
static uint32_t api_LCMapStringA(Ctx *c) {
    uint32_t flags = ARG(1), src = ARG(2), srclen = ARG(3), dst = ARG(4), dstlen = ARG(5);
    if (src < LOW || src >= c->memsz) return 0;
    int n = (int32_t)srclen < 0 ? (int)strlen((const char *)(c->mem + src)) + 1 : (int)srclen;
    if (dstlen == 0) return (uint32_t)n;
    int m = n < (int)dstlen ? n : (int)dstlen;
    for (int i = 0; i < m; ++i) {
        unsigned char ch = c->mem[src + i];
        if (flags & 0x100u) ch = (unsigned char)tolower(ch);
        if (flags & 0x200u) ch = (unsigned char)toupper(ch);
        c->mem[dst + i] = ch;
    }
    return (uint32_t)m;
}
static uint32_t api_LCMapStringW(Ctx *c) {
    uint32_t flags = ARG(1), src = ARG(2), srclen = ARG(3), dst = ARG(4), dstlen = ARG(5);
    if (src < LOW || src >= c->memsz) return 0;
    int n = (int32_t)srclen < 0 ? 1 : (int)srclen;
    if (dstlen == 0) return (uint32_t)n;
    int m = n < (int)dstlen ? n : (int)dstlen;
    for (int i = 0; i < m; ++i) {
        uint16_t ch = (uint16_t)ld(c, src + (uint32_t)(i * 2), 2);
        if (ch < 128) {
            if (flags & 0x100u) ch = (uint16_t)tolower(ch);
            if (flags & 0x200u) ch = (uint16_t)toupper(ch);
        }
        st(c, dst + (uint32_t)(i * 2), ch, 2);
    }
    return (uint32_t)m;
}
static uint32_t api_lstrcpynA(Ctx *c) {
    uint32_t dst = ARG(0), src = ARG(1), cap = ARG(2);
    if (dst < LOW || src < LOW || cap == 0) return dst;
    size_t n = strnlen((const char *)(c->mem + src), cap - 1);
    memmove(c->mem + dst, c->mem + src, n);
    c->mem[dst + n] = 0;
    return dst;
}
static uint32_t api_lstrcpyA(Ctx *c) {
    uint32_t dst = ARG(0), src = ARG(1);
    if (dst >= LOW && src >= LOW) {
        size_t n = strlen((const char *)(c->mem + src));
        memmove(c->mem + dst, c->mem + src, n + 1);
    }
    return dst;
}
static uint32_t api_lstrcatA(Ctx *c) {
    uint32_t dst = ARG(0), src = ARG(1);
    if (dst >= LOW && src >= LOW) {
        size_t dn = strlen((const char *)(c->mem + dst));
        size_t sn = strlen((const char *)(c->mem + src));
        memmove(c->mem + dst + dn, c->mem + src, sn + 1);
    }
    return dst;
}
static uint32_t api_lstrlenA(Ctx *c) {
    uint32_t s = ARG(0);
    return (s >= LOW && s < c->memsz) ? (uint32_t)strlen((const char *)(c->mem + s)) : 0;
}
static uint32_t api_lstrcmpA(Ctx *c)  { return (uint32_t)strcmp((const char *)(c->mem + ARG(0)), (const char *)(c->mem + ARG(1))); }
static uint32_t api_lstrcmpiA(Ctx *c) { return (uint32_t)strcasecmp((const char *)(c->mem + ARG(0)), (const char *)(c->mem + ARG(1))); }

const ApiDef k32_str_apis[] = {
    {"kernel32.dll", "GetACP", 0, api_GetACP},
    {"kernel32.dll", "GetOEMCP", 0, api_GetACP},
    {"kernel32.dll", "GetCPInfo", 2, api_GetCPInfo},
    {"kernel32.dll", "IsValidCodePage", 1, win32_noop1},
    {"kernel32.dll", "GetLocaleInfoA", 4, win32_noop0},
    {"kernel32.dll", "GetLocaleInfoW", 4, win32_noop0},
    {"kernel32.dll", "MultiByteToWideChar", 6, api_MultiByteToWideChar},
    {"kernel32.dll", "WideCharToMultiByte", 8, api_WideCharToMultiByte},
    {"kernel32.dll", "GetStringTypeA", 5, api_GetStringTypeA},
    {"kernel32.dll", "GetStringTypeW", 4, api_GetStringTypeW},
    {"kernel32.dll", "LCMapStringA", 6, api_LCMapStringA},
    {"kernel32.dll", "LCMapStringW", 6, api_LCMapStringW},
    {"kernel32.dll", "lstrcpynA", 3, api_lstrcpynA},
    {"kernel32.dll", "lstrcpyA", 2, api_lstrcpyA},
    {"kernel32.dll", "lstrcatA", 2, api_lstrcatA},
    {"kernel32.dll", "lstrlenA", 1, api_lstrlenA},
    {"kernel32.dll", "lstrcmpA", 2, api_lstrcmpA},
    {"kernel32.dll", "lstrcmpiA", 2, api_lstrcmpiA},
};
const size_t k32_str_api_count = sizeof(k32_str_apis) / sizeof(k32_str_apis[0]);
