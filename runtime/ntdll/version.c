/* ntdll/version.c: the Windows version the guest sees (RtlGetVersion, PEB.OS*).
 * Records match Wine's dlls/ntdll/version.c. A game build selects one by
 * defining `const char *const fl_default_winver = "win95";`; FL_WINVER overrides
 * it at run time. Without either the guest sees Windows XP. */
#include "ntdll.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define VER_PLATFORM_WIN32_WINDOWS 1u
#define VER_PLATFORM_WIN32_NT      2u
#define VER_NT_WORKSTATION         1u

typedef struct {
    const char *name;
    uint32_t major, minor, build, platform;
    const char *csd;
    uint16_t sp_major, sp_minor, suite;
    uint8_t product, reserved;
} WinVersion;

static const WinVersion k_versions[] = {
    {"win95", 4,  0, 0x40003B6u, VER_PLATFORM_WIN32_WINDOWS, "",    0, 0, 0, 0, 0},
    {"win98", 4, 10, 0x40A08AEu, VER_PLATFORM_WIN32_WINDOWS, " A ", 0, 0, 0, 0, 0},
    {"winme", 4, 90, 0x45A0BB8u, VER_PLATFORM_WIN32_WINDOWS, " ",   0, 0, 0, 0, 0},
    {"nt40",  4,  0, 1381, VER_PLATFORM_WIN32_NT, "Service Pack 6a", 6, 0, 0, VER_NT_WORKSTATION, 0},
    {"win2k", 5,  0, 2195, VER_PLATFORM_WIN32_NT, "Service Pack 4",  4, 0, 0, VER_NT_WORKSTATION, 30},
    {"winxp", 5,  1, 2600, VER_PLATFORM_WIN32_NT, "Service Pack 3",  3, 0, 0x100, VER_NT_WORKSTATION, 30},
};

/* A game build may define this to pick its Windows version. Only declared here: a
 * weak *definition* of a const object is folded into its readers by the compiler,
 * and the port's value would never be seen. */
extern const char *const fl_default_winver __attribute__((weak));

static const WinVersion *current(void) {
    static const WinVersion *v;
    if (v) return v;
    const char *want = getenv("FL_WINVER");
    if ((!want || !*want) && &fl_default_winver) want = fl_default_winver;
    if (!want || !*want) want = "winxp";
    for (size_t i = 0; i < sizeof k_versions / sizeof k_versions[0]; ++i)
        if (!strcasecmp(k_versions[i].name, want)) return v = &k_versions[i];
    fprintf(stderr, "flatlift: unknown Windows version '%s' (win95, win98, winme, nt40, win2k, winxp)\n", want);
    exit(1);
}

/* NTSTATUS RtlGetVersion(RTL_OSVERSIONINFOEXW *): fills the W or EXW layout by its size field. */
static uint32_t api_RtlGetVersion(Ctx *c) {
    uint32_t p = ARG(0);
    if (p < LOW || p + 276u > c->memsz) return STATUS_INVALID_PARAMETER;
    uint32_t size = ld(c, p, 4);
    const WinVersion *v = current();
    st(c, p + 4, v->major, 4);
    st(c, p + 8, v->minor, 4);
    st(c, p + 12, v->build, 4);
    st(c, p + 16, v->platform, 4);
    size_t n = strlen(v->csd);
    for (size_t i = 0; i < 128; ++i) st(c, p + 20u + 2u * (uint32_t)i, i < n ? (uint8_t)v->csd[i] : 0, 2);
    if (size == 284u && p + 284u <= c->memsz) {
        st(c, p + 276, v->sp_major, 2);
        st(c, p + 278, v->sp_minor, 2);
        st(c, p + 280, v->suite, 2);
        st(c, p + 282, v->product, 1);
        st(c, p + 283, v->reserved, 1);
    }
    return STATUS_SUCCESS;
}

void ntdll_init_peb_version(Ctx *c, uint32_t peb) {
    const WinVersion *v = current();
    st(c, peb + 0xa4, v->major, 4);              /* OSMajorVersion */
    st(c, peb + 0xa8, v->minor, 4);              /* OSMinorVersion */
    st(c, peb + 0xac, v->build & 0xffffu, 2);    /* OSBuildNumber */
    st(c, peb + 0xae, (uint32_t)v->sp_major << 8 | v->sp_minor, 2); /* OSCSDVersion */
    st(c, peb + 0xb0, v->platform, 4);           /* OSPlatformId */
}

const ApiDef ntdll_version_apis[] = {
    {"ntdll.dll", "RtlGetVersion", 1, api_RtlGetVersion},
};
const size_t ntdll_version_api_count = sizeof(ntdll_version_apis) / sizeof(ntdll_version_apis[0]);
