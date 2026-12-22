/* ntdll/rtl.c: Rtl Unicode/Ansi string conversions, DOS path helpers, last error. */
#include "ntdll.h"
#include "nls_data.h"
#include <stdio.h>
#include <string.h>

static uint32_t api_RtlGetLastWin32Error(Ctx *c) { (void)c; return g_last_err; }
static uint32_t api_RtlSetLastWin32Error(Ctx *c) { g_last_err = ARG(0); return 0; }

static uint32_t api_RtlGetCurrentDirectory_U(Ctx *c) {
    uint32_t size = ARG(0), dst = ARG(1);
    const char *path = g_current_dir;
    uint32_t bytes = (uint32_t)strlen(path) * 2;
    if (size < bytes + 2) return bytes + 2;
    if (dst < LOW || dst > c->memsz || bytes + 2 > c->memsz - dst) return 0;
    for (uint32_t i = 0; i <= bytes / 2; ++i) st(c, dst + i * 2, (uint8_t)path[i], 2);
    return bytes;
}
static uint32_t api_RtlSetCurrentDirectory_U(Ctx *c) {
    uint32_t us = ARG(0);
    if (us < LOW || us > c->memsz - 8) return STATUS_INVALID_PARAMETER;
    uint32_t size = ld(c, us, 2), p = ld(c, us + 4, 4);
    if (p < LOW || p > c->memsz || size > c->memsz - p || size / 2 >= 512) return STATUS_INVALID_PARAMETER;
    char path[512];
    for (unsigned i = 0; i < size / 2; ++i) {
        uint32_t ch = ld(c, p + i * 2, 2);
        if (ch > 127) return STATUS_NOT_IMPLEMENTED;
        path[i] = (char)ch;
    }
    path[size / 2] = 0;
    return win32_set_current_directory(c, path) ? STATUS_SUCCESS : 0xc000003au;
}

static uint32_t api_RtlInitUnicodeString(Ctx *c) {
    uint32_t dst = ARG(0), src = ARG(1);
    if (dst < LOW || dst + 8 > c->memsz) return 0;
    uint16_t len = 0;
    if (src >= LOW && src < c->memsz) {
        while (src + (uint32_t)(len * 2 + 2) <= c->memsz && ld(c, src + (uint32_t)(len * 2), 2)) len++;
    }
    st(c, dst + 0, (uint32_t)(len * 2), 2);
    st(c, dst + 2, src ? (uint32_t)((len + 1) * 2) : 0u, 2);
    st(c, dst + 4, src, 4);
    return 0;
}

static uint32_t api_RtlInitAnsiString(Ctx *c) {
    uint32_t dst = ARG(0), src = ARG(1);
    if (dst < LOW || dst + 8 > c->memsz) return 0;
    uint16_t len = 0;
    if (src >= LOW && src < c->memsz) len = (uint16_t)strlen((const char *)(c->mem + src));
    st(c, dst + 0, len, 2);
    st(c, dst + 2, src ? (uint32_t)(len + 1) : 0u, 2);
    st(c, dst + 4, src, 4);
    return 0;
}

static uint32_t api_RtlCreateUnicodeStringFromAsciiz(Ctx *c) {
    uint32_t dst = ARG(0), src = ARG(1);
    if (dst < LOW || dst + 8 > c->memsz || src < LOW || src >= c->memsz) return 0;
    size_t n = strlen((const char *)(c->mem + src));
    uint32_t buf = win32_guest_alloc(c, (uint32_t)((n + 1) * 2));
    if (!buf) return 0;
    for (size_t i = 0; i <= n; ++i) st(c, buf + (uint32_t)(i * 2), c->mem[src + i], 2);
    st(c, dst + 0, (uint32_t)(n * 2), 2);
    st(c, dst + 2, (uint32_t)((n + 1) * 2), 2);
    st(c, dst + 4, buf, 4);
    return 1;
}

static uint32_t api_RtlAnsiStringToUnicodeString(Ctx *c) {
    uint32_t dst = ARG(0), src = ARG(1), alloc = ARG(2);
    if (dst < LOW || src < LOW) return STATUS_INVALID_PARAMETER;
    uint16_t slen = (uint16_t)ld(c, src + 0, 2);
    uint32_t sbuf = ld(c, src + 4, 4);
    uint32_t dbuf = 0;
    uint16_t dmax = 0;
    if (alloc) {
        dmax = (uint16_t)((slen + 1) * 2);
        dbuf = win32_guest_alloc(c, dmax);
        if (!dbuf) return STATUS_NO_MEMORY;
        st(c, dst + 2, dmax, 2);
        st(c, dst + 4, dbuf, 4);
    } else {
        dmax = (uint16_t)ld(c, dst + 2, 2);
        dbuf = ld(c, dst + 4, 4);
        if (dbuf < LOW || (uint32_t)(slen + 1) * 2 > dmax) return 0x80000005u; /* STATUS_BUFFER_OVERFLOW */
    }
    for (uint16_t i = 0; i < slen; ++i) st(c, dbuf + (uint32_t)(i * 2), (sbuf >= LOW) ? c->mem[sbuf + i] : 0u, 2);
    st(c, dbuf + (uint32_t)(slen * 2), 0u, 2);
    st(c, dst + 0, (uint32_t)(slen * 2), 2);
    return STATUS_SUCCESS;
}

static uint32_t api_RtlUnicodeStringToAnsiString(Ctx *c) {
    uint32_t dst = ARG(0), src = ARG(1), alloc = ARG(2);
    if (dst < LOW || src < LOW) return STATUS_INVALID_PARAMETER;
    uint16_t slen = (uint16_t)(ld(c, src + 0, 2) / 2);
    uint32_t sbuf = ld(c, src + 4, 4);
    uint32_t dbuf = 0;
    uint16_t dmax = 0;
    if (alloc) {
        dmax = (uint16_t)(slen + 1);
        dbuf = win32_guest_alloc(c, dmax);
        if (!dbuf) return STATUS_NO_MEMORY;
        st(c, dst + 2, dmax, 2);
        st(c, dst + 4, dbuf, 4);
    } else {
        dmax = (uint16_t)ld(c, dst + 2, 2);
        dbuf = ld(c, dst + 4, 4);
        if (dbuf < LOW || (uint32_t)(slen + 1) > dmax) return 0x80000005u;
    }
    for (uint16_t i = 0; i < slen; ++i) c->mem[dbuf + i] = (sbuf >= LOW) ? (uint8_t)ld(c, sbuf + (uint32_t)(i * 2), 2) : 0u;
    c->mem[dbuf + slen] = 0;
    st(c, dst + 0, slen, 2);
    return STATUS_SUCCESS;
}

static uint32_t api_RtlFreeString(Ctx *c) {
    uint32_t s = ARG(0);
    if (s >= LOW && s + 8 <= c->memsz) { st(c, s, 0, 4); st(c, s + 4, 0, 4); }
    return 0;
}

static uint32_t api_RtlDetermineDosPathNameType_U(Ctx *c) {
    uint32_t p = ARG(0);
    if (p < LOW || p + 6 > c->memsz) return 5;
    uint16_t c0 = (uint16_t)ld(c, p, 2), c1 = (uint16_t)ld(c, p + 2, 2), c2 = (uint16_t)ld(c, p + 4, 2);
    if (c0 && c1 == ':' && (c2 == '\\' || c2 == '/')) return 2; /* RtlPathTypeDriveAbsolute */
    if (c0 == '\\' || c0 == '/') return 4;                      /* RtlPathTypeRooted */
    return 5;                                                   /* RtlPathTypeRelative */
}

static uint32_t api_RtlIsDosDeviceName_U(Ctx *c) {
    uint32_t s = ARG(0);
    if (s < LOW || s >= c->memsz) return 0;
    /* Extract the basename (up to '.'/':'), ignoring trailing spaces, and
     * recognize the standard DOS device names.  Ordinary file paths return 0. */
    uint32_t start = s;
    for (uint32_t p = s; p + 1 < c->memsz; p += 2) {
        uint16_t ch = (uint16_t)ld(c, p, 2);
        if (!ch) break;
        if (ch == '\\' || ch == '/') start = p + 2;
    }
    uint32_t end = start;
    while (end + 1 < c->memsz) {
        uint16_t ch = (uint16_t)ld(c, end, 2);
        if (!ch || ch == '.' || ch == ':') break;
        end += 2;
    }
    while (end > start && ld(c, end - 2, 2) == ' ') end -= 2;
    uint32_t n = (end - start) / 2;
    char name[16];
    if (n == 0 || n >= sizeof name) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint16_t ch = (uint16_t)ld(c, start + i * 2, 2);
        name[i] = (char)(ch >= 'a' && ch <= 'z' ? ch - 32 : ch);
    }
    name[n] = 0;
    int dev = 0;
    if (!strcmp(name, "AUX") || !strcmp(name, "CON") || !strcmp(name, "NUL") ||
        !strcmp(name, "PRN") || !strcmp(name, "CONIN$") || !strcmp(name, "CONOUT$"))
        dev = (int)n * 2;
    else if (n == 4 && (!strncmp(name, "COM", 3) || !strncmp(name, "LPT", 3)) &&
             name[3] >= '0' && name[3] <= '9')
        dev = 8;
    return dev ? ((uint32_t)dev | ((start - s) << 16)) : 0;
}

static uint32_t api_RtlGetFullPathName_U(Ctx *c) {
    uint32_t src = ARG(0), size_bytes = ARG(1), dst = ARG(2), fpart = ARG(3);
    if (src < LOW || src >= c->memsz) return 0;
    char tmp[512];
    size_t i = 0;
    while (i + 1 < sizeof tmp) {
        uint16_t ch = (uint16_t)ld(c, src + (uint32_t)(i * 2), 2);
        if (!ch) break;
        tmp[i++] = (char)(ch < 128 ? ch : '?');
    }
    tmp[i] = 0;
    char full[512];
    if (!win32_full_path(tmp, full, sizeof full)) return 0;
    size_t n = strlen(full);
    if (size_bytes < (n + 1) * 2 || dst < LOW || dst + size_bytes > c->memsz) return (uint32_t)((n + 1) * 2);
    for (size_t k = 0; k <= n; ++k) st(c, dst + (uint32_t)(k * 2), (uint8_t)full[k], 2);
    if (fpart >= LOW && fpart + 4 <= c->memsz) {
        const char *sl = strrchr(full, '\\');
        st(c, fpart, sl ? (dst + (uint32_t)((sl - full + 1) * 2)) : dst, 4);
    }
    return (uint32_t)(n * 2);
}

static uint32_t api_RtlDosPathNameToNtPathName_U(Ctx *c) {
    uint32_t src = ARG(0), nt_out = ARG(1), fpart = ARG(2);
    if (src < LOW || nt_out < LOW || nt_out + 8 > c->memsz) return 0;
    char tmp[500];
    size_t i = 0;
    while (i + 1 < sizeof tmp) {
        uint16_t ch = (uint16_t)ld(c, src + (uint32_t)(i * 2), 2);
        if (!ch) break;
        tmp[i++] = (char)(ch < 128 ? ch : '?');
    }
    tmp[i] = 0;
    char absolute[512], full[520];
    if (!win32_full_path(tmp, absolute, sizeof absolute)) return 0;
    snprintf(full, sizeof full, "\\??\\%s", absolute);
    size_t n = strlen(full);
    uint32_t buf = win32_guest_alloc(c, (uint32_t)((n + 1) * 2));
    if (!buf) return 0;
    for (size_t k = 0; k <= n; ++k) st(c, buf + (uint32_t)(k * 2), (uint8_t)full[k], 2);
    st(c, nt_out + 0, (uint32_t)(n * 2), 2);
    st(c, nt_out + 2, (uint32_t)((n + 1) * 2), 2);
    st(c, nt_out + 4, buf, 4);
    if (fpart >= LOW && fpart + 4 <= c->memsz) {
        const char *sl = strrchr(full, '\\');
        st(c, fpart, sl ? (buf + (uint32_t)((sl - full + 1) * 2)) : buf, 4);
    }
    return 1;
}

static uint32_t api_RtlUnicodeToMultiByteN(Ctx *c) {
    uint32_t dst = ARG(0), dst_len = ARG(1), res_len = ARG(2), src = ARG(3), src_bytes = ARG(4);
    if (dst < LOW || src < LOW) return STATUS_INVALID_PARAMETER;
    uint32_t n = src_bytes / 2u;
    if (n > dst_len) n = dst_len;
    if (dst + n > c->memsz || src + n * 2u > c->memsz) return STATUS_INVALID_PARAMETER;
    for (uint32_t i = 0; i < n; ++i) c->mem[dst + i] = (uint8_t)ld(c, src + i * 2u, 2);
    if (res_len >= LOW && res_len + 4 <= c->memsz) st(c, res_len, n, 4);
    return STATUS_SUCCESS;
}

static uint32_t api_RtlFindClearBitsAndSet(Ctx *c) {
    uint32_t bm = ARG(0), count = ARG(1), hint = ARG(2);
    if (bm < LOW || bm + 8 > c->memsz || count == 0) return 0xffffffffu;
    uint32_t nbits = ld(c, bm + 0, 4);
    uint32_t buf   = ld(c, bm + 4, 4);
    if (buf < LOW || nbits == 0) return 0xffffffffu;
    for (uint32_t i = hint; i + count <= nbits; ++i) {
        int ok = 1;
        for (uint32_t k = 0; k < count; ++k) {
            uint32_t w = ld(c, buf + ((i + k) >> 5) * 4u, 4);
            if (w & (1u << ((i + k) & 31u))) { ok = 0; break; }
        }
        if (ok) {
            for (uint32_t k = 0; k < count; ++k) {
                uint32_t a = buf + ((i + k) >> 5) * 4u;
                st(c, a, ld(c, a, 4) | (1u << ((i + k) & 31u)), 4);
            }
            return i;
        }
    }
    return 0xffffffffu;
}

static uint32_t api_RtlClearBits(Ctx *c) {
    uint32_t bm = ARG(0), idx = ARG(1), count = ARG(2);
    if (bm < LOW || bm + 8 > c->memsz) return 0;
    uint32_t nbits = ld(c, bm + 0, 4), buf = ld(c, bm + 4, 4);
    if (buf < LOW) return 0;
    for (uint32_t k = 0; k < count && idx + k < nbits; ++k) {
        uint32_t a = buf + ((idx + k) >> 5) * 4u;
        st(c, a, ld(c, a, 4) & ~(1u << ((idx + k) & 31u)), 4);
    }
    return 0;
}

static uint32_t api_RtlInitCodePageTable(Ctx *c) {
    uint32_t tbl = ARG(0), info = ARG(1);
    if (info < LOW || info + 44 > c->memsz) return 0;
    uint32_t mb_va = win32_guest_alloc(c, 512);
    uint32_t wc_va = win32_guest_alloc(c, 65536);
    if (!mb_va || !wc_va) return 0;
    for (uint32_t i = 0; i < 256; ++i) st(c, mb_va + i * 2u, i, 2);
    for (uint32_t i = 0; i < 65536; ++i) c->mem[wc_va + i] = (i < 256) ? (uint8_t)i : (uint8_t)'?';
    uint16_t cp = (tbl >= LOW && tbl + 4 <= c->memsz) ? (uint16_t)ld(c, tbl + 2, 2) : 1252u;
    if (!cp) cp = 1252u;
    memset(c->mem + info, 0, 44);
    st(c, info + 0,  cp, 2);    /* CodePage */
    st(c, info + 2,  1u, 2);    /* MaximumCharacterSize */
    st(c, info + 4,  '?', 2);   /* DefaultChar */
    st(c, info + 6,  '?', 2);   /* UniDefaultChar */
    st(c, info + 8,  '?', 2);   /* TransDefaultChar */
    st(c, info + 10, '?', 2);   /* TransUniDefaultChar */
    st(c, info + 28, mb_va, 4); /* MultiByteTable */
    st(c, info + 32, wc_va, 4); /* WideCharTable */
    return 0;
}

uint32_t ntdll_load_nls_file(Ctx *c, const char *filename, uint32_t *out_size) {
    static struct { char name[48]; uint32_t va, sz; } cache[16];
    static int ncache = 0;
    for (int i = 0; i < ncache; ++i) {
        if (!strcmp(cache[i].name, filename)) {
            if (out_size) *out_size = cache[i].sz;
            return cache[i].va;
        }
    }
    uint32_t va = 0;
    long fsz = 0;
    /* The tables Wine's kernelbase needs at start-up are compiled in. */
    for (unsigned i = 0; i < fl_nls_count; ++i) {
        if (strcmp(fl_nls_files[i].name, filename)) continue;
        fsz = (long)fl_nls_files[i].size;
        va = win32_guest_alloc(c, (uint32_t)fsz);
        if (!va) return 0;
        memcpy(c->mem + va, fl_nls_files[i].data, (size_t)fsz);
        break;
    }
    if (!va) {
        /* Other code pages: a Wine install's copy, where there is one (Linux). */
        char path[256];
        snprintf(path, sizeof path, "/usr/share/wine/nls/%s", filename);
        FILE *f = fopen(path, "rb");
        if (!f) return 0;
        fseek(f, 0, SEEK_END);
        fsz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (fsz <= 0) { fclose(f); return 0; }
        va = win32_guest_alloc(c, (uint32_t)fsz);
        if (!va) { fclose(f); return 0; }
        size_t nr = fread(c->mem + va, 1, (size_t)fsz, f);
        fclose(f);
        if (nr != (size_t)fsz) return 0;
    }
    if (ncache < 16) {
        snprintf(cache[ncache].name, sizeof cache[ncache].name, "%s", filename);
        cache[ncache].va = va;
        cache[ncache].sz = (uint32_t)fsz;
        ncache++;
    }
    if (out_size) *out_size = (uint32_t)fsz;
    return va;
}

static uint32_t api_RtlGetLocaleFileMappingAddress(Ctx *c) {
    uint32_t pptr = ARG(0), plcid = ARG(1), psize = ARG(2);
    uint32_t sz = 0;
    uint32_t va = ntdll_load_nls_file(c, "locale.nls", &sz);
    if (!va) return STATUS_OBJECT_NAME_NOT_FOUND;
    if (pptr >= LOW && pptr + 4 <= c->memsz) st(c, pptr, va, 4);
    if (plcid >= LOW && plcid + 4 <= c->memsz) st(c, plcid, 0x0409u, 4);
    if (psize >= LOW && psize + 8 <= c->memsz) { st(c, psize, sz, 4); st(c, psize + 4, 0u, 4); }
    return STATUS_SUCCESS;
}

static uint32_t api_NtGetNlsSectionPtr(Ctx *c) {
    uint32_t type = ARG(0), id = ARG(1), pptr = ARG(3), psize = ARG(4);
    char fname[48];
    if (type == 9) snprintf(fname, sizeof fname, "sortdefault.nls");
    else if (type == 10) snprintf(fname, sizeof fname, "l_intl.nls");
    else if (type == 11) snprintf(fname, sizeof fname, "c_%u.nls", id ? id : 1252u);
    else if (type == 12) {
        const char *nf = (id == 1) ? "normnfc.nls" : (id == 2) ? "normnfd.nls"
                       : (id == 5) ? "normnfkc.nls" : (id == 6) ? "normnfkd.nls" : "normidna.nls";
        snprintf(fname, sizeof fname, "%s", nf);
    } else return STATUS_OBJECT_NAME_NOT_FOUND;
    uint32_t sz = 0;
    uint32_t va = ntdll_load_nls_file(c, fname, &sz);
    if (!va) return STATUS_OBJECT_NAME_NOT_FOUND;
    if (pptr >= LOW && pptr + 4 <= c->memsz) st(c, pptr, va, 4);
    if (psize >= LOW && psize + 4 <= c->memsz) st(c, psize, sz, 4);
    return STATUS_SUCCESS;
}

static uint32_t api_RtlLcidToLocaleName(Ctx *c) {
    uint32_t lcid = ARG(0), name = ARG(1), flags = ARG(2), alloc = ARG(3);
    (void)lcid; (void)flags;
    if (name < LOW || name + 8 > c->memsz) return STATUS_INVALID_PARAMETER;
    const char *loc = "en-US";
    uint16_t len = 5;
    uint32_t buf = 0;
    if (alloc) {
        buf = win32_guest_alloc(c, (uint32_t)((len + 1) * 2));
        if (!buf) return STATUS_NO_MEMORY;
        st(c, name + 2, (uint32_t)((len + 1) * 2), 2);
        st(c, name + 4, buf, 4);
    } else {
        uint16_t maxl = (uint16_t)ld(c, name + 2, 2);
        buf = ld(c, name + 4, 4);
        if (buf < LOW || maxl < (uint16_t)((len + 1) * 2)) return 0x80000005u;
    }
    for (uint16_t i = 0; i <= len; ++i) st(c, buf + (uint32_t)(i * 2), (uint8_t)loc[i], 2);
    st(c, name + 0, (uint32_t)(len * 2), 2);
    return STATUS_SUCCESS;
}

/* int atoi(const char *): ntdll's own CRT export. */
static uint32_t api_atoi(Ctx *c) {
    uint32_t p = ARG(0);
    if (p < LOW || p >= c->memsz) return 0;
    while (p < c->memsz && (c->mem[p] == ' ' || (c->mem[p] >= '\t' && c->mem[p] <= '\r'))) p++;
    int neg = 0;
    if (p < c->memsz && (c->mem[p] == '-' || c->mem[p] == '+')) neg = c->mem[p++] == '-';
    uint32_t v = 0;
    while (p < c->memsz && c->mem[p] >= '0' && c->mem[p] <= '9') v = v * 10u + (uint32_t)(c->mem[p++] - '0');
    return neg ? 0u - v : v;
}

const ApiDef ntdll_rtl_apis[] = {
    {"ntdll.dll", "atoi", -1, api_atoi},
    {"ntdll.dll", "RtlGetCurrentDirectory_U", 2, api_RtlGetCurrentDirectory_U},
    {"ntdll.dll", "RtlSetCurrentDirectory_U", 1, api_RtlSetCurrentDirectory_U},
    {"ntdll.dll", "RtlGetLastWin32Error", 0, api_RtlGetLastWin32Error},
    {"ntdll.dll", "RtlSetLastWin32Error", 1, api_RtlSetLastWin32Error},
    {"ntdll.dll", "RtlInitUnicodeString", 2, api_RtlInitUnicodeString},
    {"ntdll.dll", "RtlInitAnsiString", 2, api_RtlInitAnsiString},
    {"ntdll.dll", "RtlCreateUnicodeStringFromAsciiz", 2, api_RtlCreateUnicodeStringFromAsciiz},
    {"ntdll.dll", "RtlAnsiStringToUnicodeString", 3, api_RtlAnsiStringToUnicodeString},
    {"ntdll.dll", "RtlUnicodeStringToAnsiString", 3, api_RtlUnicodeStringToAnsiString},
    {"ntdll.dll", "RtlFreeUnicodeString", 1, api_RtlFreeString},
    {"ntdll.dll", "RtlFreeAnsiString", 1, api_RtlFreeString},
    {"ntdll.dll", "RtlDetermineDosPathNameType_U", 1, api_RtlDetermineDosPathNameType_U},
    {"ntdll.dll", "RtlIsDosDeviceName_U", 1, api_RtlIsDosDeviceName_U},
    {"ntdll.dll", "RtlGetFullPathName_U", 4, api_RtlGetFullPathName_U},
    {"ntdll.dll", "RtlDosPathNameToNtPathName_U", 4, api_RtlDosPathNameToNtPathName_U},
    {"ntdll.dll", "RtlUnicodeToMultiByteN", 5, api_RtlUnicodeToMultiByteN},
    {"ntdll.dll", "RtlFindClearBitsAndSet", 3, api_RtlFindClearBitsAndSet},
    {"ntdll.dll", "RtlClearBits", 3, api_RtlClearBits},
    {"ntdll.dll", "RtlInitCodePageTable", 2, api_RtlInitCodePageTable},
    {"ntdll.dll", "RtlGetLocaleFileMappingAddress", 3, api_RtlGetLocaleFileMappingAddress},
    {"ntdll.dll", "NtGetNlsSectionPtr", 5, api_NtGetNlsSectionPtr},
    {"ntdll.dll", "RtlLcidToLocaleName", 4, api_RtlLcidToLocaleName},
};
const size_t ntdll_rtl_api_count = sizeof(ntdll_rtl_apis) / sizeof(ntdll_rtl_apis[0]);
