/* ole32/com.c: minimal COM init/alloc stubs for Wine multimedia DLLs. */
#include "../win32.h"
#include <stdio.h>
#include <string.h>

static uint32_t api_CoCreateInstance(Ctx *c) { (void)c; return 0x80040154u; /* REGDB_E_CLASSNOTREG */ }
/* HRESULT CLSIDFromString(LPCOLESTR, CLSID *): "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}",
 * a wide (UTF-16) string. */
static uint32_t api_CLSIDFromString(Ctx *c) {
    uint32_t str = ARG(0), out = ARG(1);
    if (out < LOW || out + 16 > c->memsz || str < LOW || str > c->memsz - 2 * 38)
        return 0x800401f3u; /* CO_E_CLASSSTRING */
    char s[39];
    for (int i = 0; i < 38; ++i) {
        uint16_t ch = (uint16_t)ld(c, str + 2u * (uint32_t)i, 2);
        if (ch > 0x7f) return 0x800401f3u;
        s[i] = (char)ch;
    }
    s[38] = 0;
    if (s[0] != '{' || s[37] != '}' || s[9] != '-' || s[14] != '-' || s[19] != '-' || s[24] != '-')
        return 0x800401f3u;
    unsigned char b[16];
    const char *p = s + 1;
    for (int i = 0; i < 16; ++i) {
        if (*p == '-') ++p;
        int v[2];
        for (int k = 0; k < 2; ++k) {
            char ch = *p++;
            v[k] = (ch >= '0' && ch <= '9') ? ch - '0'
                 : (ch >= 'a' && ch <= 'f') ? ch - 'a' + 10
                 : (ch >= 'A' && ch <= 'F') ? ch - 'A' + 10 : -1;
        }
        if (v[0] < 0 || v[1] < 0) return 0x800401f3u;
        b[i] = (unsigned char)((v[0] << 4) | v[1]);
    }
    /* GUID layout is little-endian for the first three fields. */
    c->mem[out + 0] = b[3]; c->mem[out + 1] = b[2]; c->mem[out + 2] = b[1]; c->mem[out + 3] = b[0];
    c->mem[out + 4] = b[5]; c->mem[out + 5] = b[4];
    c->mem[out + 6] = b[7]; c->mem[out + 7] = b[6];
    memcpy(c->mem + out + 8, b + 8, 8);
    return 0;
}
static uint32_t api_CoIncrementMTAUsage(Ctx *c) {
    uint32_t out = ARG(0);
    if (out >= LOW && out + 4 <= c->memsz) st(c, out, 1u, 4);
    return 0;
}
static uint32_t api_CoDecrementMTAUsage(Ctx *c) { (void)c; return 0; }
static uint32_t api_CoCreateGuid(Ctx *c) {
    uint32_t p = ARG(0);
    if (p >= LOW && p + 16 <= c->memsz) { st(c, p, 0x12345678u, 4); st(c, p + 4, 0, 4); st(c, p + 8, 0, 4); st(c, p + 12, 0, 4); }
    return 0;
}

/* HRESULT StringFromCLSID(REFCLSID, LPOLESTR *): "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}" in task memory. */
static uint32_t api_StringFromCLSID(Ctx *c) {
    uint32_t id = ARG(0), out = ARG(1);
    if (out < LOW || out + 4 > c->memsz) return 0x80070057u; /* E_INVALIDARG */
    st(c, out, 0, 4);
    if (id < LOW || id + 16 > c->memsz) return 0x80070057u;
    const uint8_t *g = c->mem + id;
    char s[39];
    snprintf(s, sizeof s, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
             (unsigned)ld(c, id, 4), (unsigned)ld(c, id + 4, 2), (unsigned)ld(c, id + 6, 2),
             g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    uint32_t buf = win32_guest_alloc(c, 39u * 2u);
    if (!buf) return 0x8007000eu; /* E_OUTOFMEMORY */
    for (int i = 0; i < 39; ++i) st(c, buf + 2u * (uint32_t)i, (uint8_t)s[i], 2);
    st(c, out, buf, 4);
    return 0;
}

/* INT StringFromGUID2(REFGUID, LPOLESTR, INT cchMax): characters written including the NUL, or 0. */
static uint32_t api_StringFromGUID2(Ctx *c) {
    uint32_t id = ARG(0), buf = ARG(1), max = ARG(2);
    if (max < 39 || id < LOW || id + 16 > c->memsz || buf < LOW || buf + 78 > c->memsz) return 0;
    const uint8_t *g = c->mem + id;
    char s[39];
    snprintf(s, sizeof s, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
             (unsigned)ld(c, id, 4), (unsigned)ld(c, id + 4, 2), (unsigned)ld(c, id + 6, 2),
             g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    for (int i = 0; i < 39; ++i) st(c, buf + 2u * (uint32_t)i, (uint8_t)s[i], 2);
    return 39;
}

/* LPVOID CoTaskMemAlloc(SIZE_T): guest heap memory (CoTaskMemFree is a no-op, as RtlFreeHeap). */
static uint32_t api_CoTaskMemAlloc(Ctx *c) { return win32_guest_alloc(c, ARG(0)); }

const ApiDef ole32_com_apis[] = {
    {"ole32.dll", "StringFromCLSID", 2, api_StringFromCLSID},
    {"ole32.dll", "StringFromGUID2", 3, api_StringFromGUID2},
    {"ole32.dll", "CoTaskMemAlloc", 1, api_CoTaskMemAlloc},
    {"ole32.dll", "CoInitialize", 1, win32_noop0},
    {"ole32.dll", "CoInitializeEx", 2, win32_noop0},
    {"ole32.dll", "CoUninitialize", 0, win32_noop0},
    {"ole32.dll", "CoCreateInstance", 5, api_CoCreateInstance},
    {"ole32.dll", "CLSIDFromString", 2, api_CLSIDFromString},
    {"ole32.dll", "CoIncrementMTAUsage", 1, api_CoIncrementMTAUsage},
    {"ole32.dll", "CoDecrementMTAUsage", 1, api_CoDecrementMTAUsage},
    {"ole32.dll", "CoCreateGuid", 1, api_CoCreateGuid},
    {"ole32.dll", "CoTaskMemFree", 1, win32_noop0},
    {"ole32.dll", "PropVariantClear", 1, win32_noop0},
};
const size_t ole32_com_api_count = sizeof(ole32_com_apis) / sizeof(ole32_com_apis[0]);
