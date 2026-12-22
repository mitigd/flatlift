/* ntdll/proc.c: process, loader (Ldr*), version, status-to-DOS error. */
#include "ntdll.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

static uint32_t api_RtlExitUserProcess(Ctx *c) {
    c->exit_code = (int32_t)ARG(0);
    c->exited = 1;
    c->halt = 1;
    c->why = "RtlExitUserProcess";
    return STATUS_SUCCESS;
}
static uint32_t api_NtTerminateProcess(Ctx *c) {
    c->exit_code = (int32_t)ARG(1);
    c->exited = 1;
    c->halt = 1;
    c->why = "NtTerminateProcess";
    return STATUS_SUCCESS;
}
static uint32_t api_RtlNtStatusToDosError(Ctx *c) {
    uint32_t stv = ARG(0);
    switch (stv) {
    case STATUS_SUCCESS: return 0;
    case 0x00000102u: return 1460; /* STATUS_TIMEOUT -> ERROR_TIMEOUT */
    case STATUS_OBJECT_NAME_NOT_FOUND: return 2;
    case STATUS_NO_MEMORY: return 8;
    case 0xC0000011u: return 38; /* STATUS_END_OF_FILE -> ERROR_HANDLE_EOF */
    case 0xC0000002u: return 120; /* STATUS_NOT_IMPLEMENTED */
    case 0xC000000Du: return 87;  /* STATUS_INVALID_PARAMETER */
    case 0xC0000022u: return 5;   /* STATUS_ACCESS_DENIED */
    case 0xC0000008u: return 6;   /* STATUS_INVALID_HANDLE */
    case 0xC000007Cu: return 1008; /* STATUS_NO_TOKEN */
    case 0xC0000023u: return 122;  /* STATUS_BUFFER_TOO_SMALL */
    case 0xC0000058u: return 1305; /* STATUS_UNKNOWN_REVISION */
    case 0xC0000077u: return 1336; /* STATUS_INVALID_ACL */
    case 0xC0000078u: return 1337; /* STATUS_INVALID_SID */
    case 0xC0000079u: return 1338; /* STATUS_INVALID_SECURITY_DESCR */
    case 0xC000005Cu: return 1309; /* STATUS_NO_IMPERSONATION_TOKEN */
    case 0xC0000099u: return 1344; /* STATUS_ALLOTTED_SPACE_EXCEEDED */
    case 0xC00000A5u: return 1346; /* STATUS_BAD_IMPERSONATION_LEVEL */
    case 0xC000003Au: return 3;   /* STATUS_OBJECT_PATH_NOT_FOUND */
    case 0xC000000Fu: return 2;   /* STATUS_NO_SUCH_FILE */
    case 0x80000005u: return 234; /* STATUS_BUFFER_OVERFLOW */
    case 0x80000006u: return 18;  /* STATUS_NO_MORE_FILES -> ERROR_NO_MORE_FILES */
    case 0x8000001Au: return 259; /* STATUS_NO_MORE_ENTRIES -> ERROR_NO_MORE_ITEMS */
    case 0xC0000035u: return 183; /* STATUS_OBJECT_NAME_COLLISION -> ERROR_ALREADY_EXISTS */
    case 0xC000017Cu: return 1018; /* STATUS_KEY_DELETED -> ERROR_KEY_DELETED */
    case 0xC0000004u: return 24;  /* STATUS_INFO_LENGTH_MISMATCH */
    default: return 87;           /* ERROR_INVALID_PARAMETER */
    }
}
static void us_to_ascii(Ctx *c, uint32_t us, char *out, size_t cap) {
    out[0] = 0;
    if (us < LOW || us + 8 > c->memsz) return;
    uint16_t len = (uint16_t)(ld(c, us + 0, 2) / 2);
    uint32_t buf = ld(c, us + 4, 4);
    if (buf < LOW || buf + (uint32_t)len * 2 > c->memsz) return;
    size_t n = len < cap - 1 ? len : cap - 1;
    for (size_t i = 0; i < n; ++i) out[i] = (char)(ld(c, buf + (uint32_t)(i * 2), 2) & 0x7fu);
    out[n] = 0;
}
static char g_synth_dlls[32][64];
static uint32_t g_nsynth = 0;

static uint32_t api_LdrLoadDll(Ctx *c) {
    uint32_t us = ARG(2), out = ARG(3);
    char name[256];
    us_to_ascii(c, us, name, sizeof name);
    fprintf(stderr, "[ntdll] LdrLoadDll(\"%s\")\n", name);
    uint32_t h = 0;
    for (uint32_t i = 0; i < rn_image_count; ++i) {
        if (!strcasecmp(rn_images[i].name, name)) { h = rn_images[i].base; break; }
    }
    if (!h && win32_has_host_api(name)) {
        for (uint32_t i = 0; i < g_nsynth; ++i) {
            if (!strcasecmp(g_synth_dlls[i], name)) { h = 0x70000000u + i; break; }
        }
        if (!h && g_nsynth < 32) {
            snprintf(g_synth_dlls[g_nsynth], sizeof g_synth_dlls[0], "%s", name);
            h = 0x70000000u + (g_nsynth++);
        }
    }
    if (!h) {
        if (out >= LOW && out + 4 <= c->memsz) st(c, out, 0u, 4);
        return 0xc0000135u; /* STATUS_DLL_NOT_FOUND */
    }
    if (out >= LOW && out + 4 <= c->memsz) st(c, out, h, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_LdrGetDllHandle(Ctx *c) {
    uint32_t us = ARG(2), out = ARG(3);
    char name[256];
    us_to_ascii(c, us, name, sizeof name);
    uint32_t h = g_image_base;
    if (name[0]) {
        h = 0;
        for (uint32_t i = 0; i < rn_image_count; ++i) {
            if (!strcasecmp(rn_images[i].name, name)) { h = rn_images[i].base; break; }
        }
        if (!h) {
            for (uint32_t i = 0; i < g_nsynth; ++i) {
                if (!strcasecmp(g_synth_dlls[i], name)) { h = 0x70000000u + i; break; }
            }
        }
    }
    if (!h) return STATUS_OBJECT_NAME_NOT_FOUND;
    if (out >= LOW && out + 4 <= c->memsz) st(c, out, h, 4);
    return STATUS_SUCCESS;
}
/* NTSTATUS LdrGetDllHandleEx(ULONG flags, PCWSTR path, void *reserved,
 *                            const UNICODE_STRING *name, HMODULE *out) */
static uint32_t api_LdrGetDllHandleEx(Ctx *c) {
    uint32_t us = ARG(3), out = ARG(4);
    char name[256];
    us_to_ascii(c, us, name, sizeof name);
    fprintf(stderr, "[ntdll] LdrGetDllHandleEx(\"%s\")\n", name);
    uint32_t h = 0;
    if (!name[0]) h = g_image_base;
    else {
        for (uint32_t i = 0; i < rn_image_count; ++i) {
            if (!strcasecmp(rn_images[i].name, name)) { h = rn_images[i].base; break; }
        }
        if (!h) {
            for (uint32_t i = 0; i < g_nsynth; ++i) {
                if (!strcasecmp(g_synth_dlls[i], name)) { h = 0x70000000u + i; break; }
            }
        }
        if (!h && win32_has_host_api(name)) {
            if (g_nsynth < 32) {
                snprintf(g_synth_dlls[g_nsynth], sizeof g_synth_dlls[0], "%s", name);
                h = 0x70000000u + (g_nsynth++);
            }
        }
    }
    if (!h) return 0xc0000135u; /* STATUS_DLL_NOT_FOUND */
    if (out >= LOW && out + 4 <= c->memsz) st(c, out, h, 4);
    return STATUS_SUCCESS;
}

static uint32_t api_LdrGetProcedureAddress(Ctx *c) {
    uint32_t mod = ARG(0), as = ARG(1), ordinal = ARG(2), out = ARG(3);
    char name[128];
    if (as) {
        if (as < LOW || as + 8 > c->memsz) return STATUS_INVALID_PARAMETER;
        uint16_t len = (uint16_t)ld(c, as, 2);
        uint32_t buf = ld(c, as + 4, 4);
        if (buf < LOW || buf + len > c->memsz) return STATUS_INVALID_PARAMETER;
        size_t n = len < sizeof(name) - 1 ? len : sizeof(name) - 1;
        memcpy(name, c->mem + buf, n);
        name[n] = 0;
    } else {
        snprintf(name, sizeof name, "#%u", ordinal); /* lookup by ordinal */
    }
    if (out >= LOW && out + 4 <= c->memsz) st(c, out, 0u, 4);
    uint32_t addr = 0;
    if (mod >= 0x70000000u && mod < 0x70000000u + g_nsynth) {
        const char *dll = g_synth_dlls[mod - 0x70000000u];
        if (!win32_has_host_api_name(dll, name))
            return as ? 0xc000007au /* STATUS_PROCEDURE_NOT_FOUND */ : 0xc0000138u /* STATUS_ORDINAL_NOT_FOUND */;
        addr = win32_host_addr_of(dll, name);
    } else {
        int is_image = 0;
        addr = win32_image_export_at(c, mod ? mod : g_image_base, name, &is_image);
        if (!is_image) return 0xc0000135u; /* STATUS_DLL_NOT_FOUND: no module there */
    }
    fprintf(stderr, "[ntdll] LdrGetProcedureAddress(0x%08x, \"%s\") -> 0x%08x\n", mod, name, addr);
    if (!addr) return as ? 0xc000007au /* STATUS_PROCEDURE_NOT_FOUND */ : 0xc0000138u /* STATUS_ORDINAL_NOT_FOUND */;
    if (out >= LOW && out + 4 <= c->memsz) st(c, out, addr, 4);
    return STATUS_SUCCESS;
}

static uint32_t api_LdrGetDllFullName(Ctx *c) {
    uint32_t mod = ARG(0), out = ARG(1);
    if (out < LOW || out + 8 > c->memsz) return STATUS_INVALID_PARAMETER;
    const char *name = (const char *)(c->mem + g_exepath_va);
    char buf[260];
    if (mod && mod != g_image_base) {
        for (uint32_t i = 0; i < rn_image_count; ++i) {
            if (rn_images[i].base == mod) {
                snprintf(buf, sizeof buf, "C:\\Game\\%s", rn_images[i].name);
                name = buf;
                break;
            }
        }
    }
    uint16_t maxb = (uint16_t)ld(c, out + 2, 2);
    uint32_t dbuf = ld(c, out + 4, 4);
    size_t n = strlen(name);
    if (dbuf < LOW || (n + 1) * 2 > maxb) return 0x80000005u;
    for (size_t i = 0; i <= n; ++i) st(c, dbuf + (uint32_t)(i * 2), (uint8_t)name[i], 2);
    st(c, out + 0, (uint32_t)(n * 2), 2);
    return STATUS_SUCCESS;
}

static uint32_t api_RtlGetCurrentPeb(Ctx *c) { (void)c; return PEB_ADDR; }

const ApiDef ntdll_proc_apis[] = {
    {"ntdll.dll", "NtTerminateProcess", 2, api_NtTerminateProcess},
    {"ntdll.dll", "RtlExitUserProcess", 1, api_RtlExitUserProcess},
    {"ntdll.dll", "RtlNtStatusToDosError", 1, api_RtlNtStatusToDosError},
    {"ntdll.dll", "LdrLoadDll", 4, api_LdrLoadDll},
    {"ntdll.dll", "LdrGetDllHandle", 4, api_LdrGetDllHandle},
    {"ntdll.dll", "LdrGetDllHandleEx", 5, api_LdrGetDllHandleEx},
    {"ntdll.dll", "LdrGetProcedureAddress", 4, api_LdrGetProcedureAddress},
    {"ntdll.dll", "LdrGetDllFullName", 2, api_LdrGetDllFullName},
    {"ntdll.dll", "RtlGetCurrentPeb", 0, api_RtlGetCurrentPeb},
};
const size_t ntdll_proc_api_count = sizeof(ntdll_proc_apis) / sizeof(ntdll_proc_apis[0]);
