/* Win32-on-Linux core: multi-image PE32 loader, TEB/PEB, DllMain runner, host dispatch. */
#define _GNU_SOURCE
#include "win32.h"
#include "../ntdll/ntdll.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#ifdef _WIN32
#include "host/host_platform.h"
#else
#include <sys/mman.h>
#include <signal.h>
#include <ucontext.h>
#endif

extern const ApiDef msvcrt_math_apis[];
extern const size_t msvcrt_math_api_count;
extern const ApiDef ntdll_security_apis[];
extern const size_t ntdll_security_api_count;

/* A virtual 1 GHz TSC. Games calibrate RDTSC against the performance counter;
 * a fixed value reports a zero-speed CPU and can trigger broken retry paths. */
uint64_t rn_rdtsc(Ctx *c) {
    (void)c;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

#ifndef _WIN32
/* FL_SMC_TRACE=1: make executable image sections read-only and log the first guest writes into them. */
static uint8_t *g_smc_mem;
static void smc_handler(int sig, siginfo_t *si, void *uc_) {
    static int n;
    uintptr_t a = (uintptr_t)si->si_addr;
    if (a < (uintptr_t)g_smc_mem || a >= (uintptr_t)g_smc_mem + 0x80000000u) { signal(sig, SIG_DFL); return; }
    if (n++ < 60) {
        char b[160];
        int l = snprintf(b, sizeof b, "[smc] write to guest 0x%08x rip=%p\n", (unsigned)(a - (uintptr_t)g_smc_mem),
                         (void *)((ucontext_t *)uc_)->uc_mcontext.gregs[REG_RIP]);
        write(2, b, (size_t)l);
    }
    mprotect((void *)(a & ~0xfffull), 0x1000, PROT_READ | PROT_WRITE);
}
static struct { uint32_t lo, hi; uint8_t *snap; } g_smc_rg[64];
static int g_smc_nrg;
static void smc_report(int sig) {
    (void)sig;
    for (int r = 0; r < g_smc_nrg; ++r) {
        for (uint32_t a = g_smc_rg[r].lo; a < g_smc_rg[r].hi; ) {
            if (g_smc_mem[a] != g_smc_rg[r].snap[a - g_smc_rg[r].lo]) {
                uint32_t b = a;
                while (b < g_smc_rg[r].hi && g_smc_mem[b] != g_smc_rg[r].snap[b - g_smc_rg[r].lo]) ++b;
                fprintf(stderr, "[smc] changed 0x%08x len %u:", a, b - a);
                for (uint32_t k = a; k < b && k < a + 8; ++k) fprintf(stderr, " %02x>%02x", g_smc_rg[r].snap[k - g_smc_rg[r].lo], g_smc_mem[k]);
                fprintf(stderr, "\n");
                a = b;
            } else ++a;
        }
    }
    fflush(stderr);
    _exit(0);
}
static void smc_install(Ctx *c) {
    if (!getenv("FL_SMC_TRACE")) return;
    g_smc_mem = c->mem;
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = smc_handler; sa.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigaction(SIGSEGV, &sa, NULL);
    signal(SIGTERM, smc_report);
    for (uint32_t i = 0; i < rn_image_count; ++i) {
        const uint8_t *m = c->mem + rn_images[i].base;
        uint32_t pe = *(const uint32_t *)(m + 0x3c);
        uint16_t ns = *(const uint16_t *)(m + pe + 6), os = *(const uint16_t *)(m + pe + 20);
        const uint8_t *sh = m + pe + 24 + os;
        for (uint16_t k = 0; k < ns; ++k, sh += 40) {
            uint32_t va = *(const uint32_t *)(sh + 12), vs = *(const uint32_t *)(sh + 8), ch = *(const uint32_t *)(sh + 36);
            if (!(ch & 0x20000000u)) continue;
            uint32_t lo = (rn_images[i].base + va) & ~0xfffu, hi = (rn_images[i].base + va + vs + 0xfffu) & ~0xfffu;
            fprintf(stderr, "[smc] protect image %u 0x%08x-0x%08x\n", i, lo, hi);
            if (g_smc_nrg < 64) { g_smc_rg[g_smc_nrg].lo = lo; g_smc_rg[g_smc_nrg].hi = hi;
                g_smc_rg[g_smc_nrg].snap = malloc(hi - lo); memcpy(g_smc_rg[g_smc_nrg].snap, c->mem + lo, hi - lo); ++g_smc_nrg; }
            mprotect(c->mem + lo, hi - lo, PROT_READ);
        }
    }
}
#else
/* FL_SMC_TRACE needs a vectored exception handler on Windows; not ported yet. */
static void smc_install(Ctx *c) {
    (void)c;
    if (getenv("FL_SMC_TRACE")) fprintf(stderr, "flatlift: FL_SMC_TRACE is not supported on Windows\n");
}
#endif

typedef struct {
    char dll[48], name[96];
    int nargs;
    HostFn fn;
    HostInvoke invoke;
    void *opaque;
    uint32_t calls;
} HostEntry;

static HostEntry g_hosts[2048];
static int       g_nhosts = 0;
static uint32_t  g_heap_cur = HEAP_LO;
static int       g_trace_api = 0;

uint32_t g_image_base  = 0x00400000u;
uint32_t g_cmdline_va  = 0;
uint32_t g_cmdlinew_va = 0;
uint32_t g_env_va      = 0;
uint32_t g_envw_va     = 0;
uint32_t g_exepath_va  = 0;
uint32_t g_last_err    = 0;
char     g_game_dir[512] = ".";
char     g_current_dir[512] = "C:\\Game";

const char *win32_cd_root(void) {
    const char *env = getenv("FL_CD_ROOT");
    if (env && *env) return env;
    static char fallback[600];
    if (!fallback[0] && g_game_dir[0] && strcmp(g_game_dir, ".") != 0) {
        snprintf(fallback, sizeof fallback, "%s/data", g_game_dir);
        struct stat sb;
        if (stat(fallback, &sb) != 0 || !S_ISDIR(sb.st_mode)) fallback[0] = 0;
    }
    return fallback[0] ? fallback : NULL;
}

uint32_t win32_noop0(Ctx *c) { (void)c; return 0; }
uint32_t win32_noop1(Ctx *c) { (void)c; return 1; }

uint32_t win32_tick_ms(Ctx *c) {
    (void)c;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000ull + ts.tv_nsec / 1000000ull);
}

uint32_t win32_guest_alloc(Ctx *c, uint32_t sz) {
    uint32_t req = sz;
    sz = (sz + 15u) & ~15u;
    if (sz == 0) sz = 16;
    uint32_t limit = c->memsz < 0x70000000u ? c->memsz : 0x70000000u;
    if (g_heap_cur + 16u + sz + 16u > limit) return 0;
    uint32_t hdr = g_heap_cur;
    uint32_t p = hdr + 16u;
    g_heap_cur = p + sz;
    memset(c->mem + hdr, 0, 16u + sz);
    st(c, hdr, req, 4);
    return p;
}

uint32_t win32_guest_alloc_size(Ctx *c, uint32_t p) {
    if (p >= HEAP_LO + 16u && p < g_heap_cur) return ld(c, p - 16u, 4);
    return 0xffffffffu;
}

/* True when [lo, hi) intersects the bump heap already handed out. */
int win32_guest_alloc_overlaps(uint32_t lo, uint32_t hi) {
    return hi > HEAP_LO && lo < g_heap_cur;
}

/* Exports the port supplies for DLLs it does not lift (overrides/<dll>/, emitted
 * into the generated table.c); they win over the runtime's own. */
typedef struct { const char *dll; const char *name; int nargs; HostFn fn; } FlPortApi;
extern const FlPortApi fl_port_apis[] __attribute__((weak));
extern const size_t fl_port_api_count __attribute__((weak));
static const ApiDef *find_port_api(const char *dll, const char *name) {
    static ApiDef found[256];
    if (!fl_port_apis || !&fl_port_api_count) return NULL;
    for (size_t i = 0; i < fl_port_api_count && i < 256; ++i) {
        const FlPortApi *p = &fl_port_apis[i];
        if ((!dll || !strcasecmp(p->dll, dll)) && (!name || !strcmp(p->name, name))) {
            found[i] = (ApiDef){p->dll, p->name, p->nargs, p->fn};
            return &found[i];
        }
    }
    return NULL;
}

static const ApiDef *find_api(const char *dll, const char *name) {
    const ApiDef *port = find_port_api(dll, name);
    if (port) return port;
    const ApiTable tables[] = {
        {ntdll_mem_apis,   ntdll_mem_api_count},
        {ntdll_file_apis,  ntdll_file_api_count},
        {ntdll_proc_apis,  ntdll_proc_api_count},
        {ntdll_sync_apis,  ntdll_sync_api_count},
        {ntdll_time_apis,  ntdll_time_api_count},
        {ntdll_thread_apis, ntdll_thread_api_count},
        {ntdll_reg_apis,   ntdll_reg_api_count},
        {ntdll_rtl_apis,   ntdll_rtl_api_count},
        {ntdll_charset_apis, ntdll_charset_api_count},
        {ntdll_object_apis, ntdll_object_api_count},
        {ntdll_critical_apis, ntdll_critical_api_count},
        {ntdll_sysinfo_apis, ntdll_sysinfo_api_count},
        {ntdll_image_apis, ntdll_image_api_count},
        {ntdll_resource_apis, ntdll_resource_api_count},
        {ntdll_directory_apis, ntdll_directory_api_count},
        {ntdll_version_apis, ntdll_version_api_count},
        {ntdll_stub_apis,  ntdll_stub_api_count},
        {ntdll_bitmap_apis, ntdll_bitmap_api_count},
        {ntdll_wine_debug_apis, ntdll_wine_debug_api_count},
        {ntdll_slist_apis, ntdll_slist_api_count},
        {ntdll_except_apis, ntdll_except_api_count},
        {ntdll_printf_apis, ntdll_printf_api_count},
        {ntdll_security_apis, ntdll_security_api_count},
        {k32_mem_apis,     k32_mem_api_count},
        {k32_file_apis,    k32_file_api_count},
        {k32_proc_apis,    k32_proc_api_count},
        {k32_str_apis,     k32_str_api_count},
        {k32_time_apis,    k32_time_api_count},
        {user32_apis,      user32_api_count},
        {user32_dpi_apis,  user32_dpi_api_count},
        {gdi32_apis,       gdi32_api_count},
        {ddraw_apis,       ddraw_api_count},
        {d3d9_apis,        d3d9_api_count},
        {ole32_com_apis,   ole32_com_api_count},
        {advapi32_reg_apis, advapi32_reg_api_count},
        {advapi32_user_apis, advapi32_user_api_count},
        {advapi32_crypt_apis, advapi32_crypt_api_count},
        {msvcrt_math_apis, msvcrt_math_api_count},
        {winmm_timer_apis, winmm_timer_api_count},
        {fl_audio_apis,    fl_audio_api_count},
        {fl_mmdev_apis,    fl_mmdev_api_count},
    };
    for (size_t t = 0; t < sizeof(tables) / sizeof(tables[0]); ++t) {
        for (size_t i = 0; i < tables[t].count; ++i) {
            if (!strcasecmp(tables[t].apis[i].dll, dll) && !strcmp(tables[t].apis[i].name, name)) {
                return &tables[t].apis[i];
            }
        }
    }
    return NULL;
}

int win32_has_host_api_name(const char *dll, const char *name) {
    return find_api(dll, name) != NULL;
}

int win32_has_host_api(const char *dll) {
    if (find_port_api(dll, NULL)) return 1;
    const ApiTable tables[] = {
        {ntdll_mem_apis, ntdll_mem_api_count}, {ntdll_file_apis, ntdll_file_api_count},
        {ntdll_proc_apis, ntdll_proc_api_count}, {ntdll_sync_apis, ntdll_sync_api_count},
        {ntdll_time_apis, ntdll_time_api_count}, {ntdll_thread_apis, ntdll_thread_api_count}, {ntdll_reg_apis, ntdll_reg_api_count},
        {ntdll_rtl_apis, ntdll_rtl_api_count}, {ntdll_charset_apis, ntdll_charset_api_count},
        {ntdll_object_apis, ntdll_object_api_count}, {ntdll_critical_apis, ntdll_critical_api_count},
        {ntdll_sysinfo_apis, ntdll_sysinfo_api_count}, {ntdll_image_apis, ntdll_image_api_count},
        {ntdll_resource_apis, ntdll_resource_api_count},
        {ntdll_directory_apis, ntdll_directory_api_count}, {ntdll_version_apis, ntdll_version_api_count},
        {ntdll_stub_apis, ntdll_stub_api_count},
        {ntdll_bitmap_apis, ntdll_bitmap_api_count}, {ntdll_slist_apis, ntdll_slist_api_count},
        {ntdll_wine_debug_apis, ntdll_wine_debug_api_count},
        {ntdll_except_apis, ntdll_except_api_count}, {ntdll_printf_apis, ntdll_printf_api_count},
        {ntdll_security_apis, ntdll_security_api_count},
        {k32_mem_apis, k32_mem_api_count}, {k32_file_apis, k32_file_api_count},
        {k32_proc_apis, k32_proc_api_count}, {k32_str_apis, k32_str_api_count},
        {k32_time_apis, k32_time_api_count}, {user32_apis, user32_api_count},
        {user32_dpi_apis, user32_dpi_api_count},
        {gdi32_apis, gdi32_api_count}, {ddraw_apis, ddraw_api_count},
        {d3d9_apis, d3d9_api_count},
        {ole32_com_apis, ole32_com_api_count}, {advapi32_reg_apis, advapi32_reg_api_count},
        {advapi32_user_apis, advapi32_user_api_count}, {winmm_timer_apis, winmm_timer_api_count},
        {advapi32_crypt_apis, advapi32_crypt_api_count},
        {msvcrt_math_apis, msvcrt_math_api_count},
        {fl_audio_apis,    fl_audio_api_count},
        {fl_mmdev_apis,    fl_mmdev_api_count},
    };
    for (size_t t = 0; t < sizeof(tables) / sizeof(tables[0]); ++t) {
        if (tables[t].count && !strcasecmp(tables[t].apis[0].dll, dll)) return 1;
    }
    return 0;
}

uint32_t win32_host_addr_of(const char *dll, const char *name) {
    for (int k = 0; k < g_nhosts; ++k) {
        if (!strcasecmp(g_hosts[k].dll, dll) && !strcmp(g_hosts[k].name, name)) {
            return HOST_BASE + 16u * (uint32_t)k;
        }
    }
    if (g_nhosts >= 2048) { fprintf(stderr, "flatlift: host table full\n"); exit(1); }
    HostEntry *h = &g_hosts[g_nhosts];
    snprintf(h->dll, sizeof h->dll, "%s", dll);
    snprintf(h->name, sizeof h->name, "%s", name);
    const ApiDef *a = find_api(dll, name);
    if (a) { h->fn = a->fn; h->nargs = a->nargs; }
    return HOST_BASE + 16u * (uint32_t)(g_nhosts++);
}

int win32_is_code(uint32_t address) {
    if (address >= HOST_BASE) {
        uint32_t k = (address - HOST_BASE) / 16u;
        return !(address & 15u) && k < (uint32_t)g_nhosts && (g_hosts[k].fn || g_hosts[k].invoke);
    }
    return rn_is_lifted_entry(address);
}

/* KSYSTEM_TIME readers loop until High1Time == High2Time; write High2, Low,
 * High1 in that order, as the Windows clock interrupt does. */
static void kuser_time(uint8_t *mem, uint32_t at, uint64_t v) {
    __atomic_store_n((uint32_t *)(mem + at + 8), (uint32_t)(v >> 32), __ATOMIC_RELEASE);
    __atomic_store_n((uint32_t *)(mem + at), (uint32_t)v, __ATOMIC_RELEASE);
    __atomic_store_n((uint32_t *)(mem + at + 4), (uint32_t)(v >> 32), __ATOMIC_RELEASE);
}

static void update_kuser_shared_data(Ctx *c) {
    if (c->memsz < 0x7fff0000u) return;
    struct timespec mono, real;
    clock_gettime(CLOCK_MONOTONIC, &mono);
    clock_gettime(CLOCK_REALTIME, &real);
    uint64_t ms   = (uint64_t)mono.tv_sec * 1000ull + (uint64_t)mono.tv_nsec / 1000000ull;
    uint64_t it   = (uint64_t)mono.tv_sec * 10000000ull + (uint64_t)mono.tv_nsec / 100ull;
    uint64_t ft   = ((uint64_t)real.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)real.tv_nsec / 100ull;
    uint8_t *ku   = c->mem + 0x7ffe0000u;
    __atomic_store_n((uint32_t *)(ku + 0x000), (uint32_t)ms, __ATOMIC_RELEASE); /* TickCountLowDeprecated */
    __atomic_store_n((uint32_t *)(ku + 0x004), 0x01000000u, __ATOMIC_RELEASE);  /* TickCountMultiplier */
    kuser_time(ku, 0x008, it);                                                  /* InterruptTime */
    kuser_time(ku, 0x014, ft);                                                  /* SystemTime */
    kuser_time(ku, 0x320, ms);                                                  /* TickCount */
}

/* Windows refreshes KUSER_SHARED_DATA from its clock interrupt, not on API
 * calls. A 1 ms host thread does the same, so guest code polling the tick
 * count sees it advance even without making host calls. */
static void *kuser_clock_thread(void *arg) {
    Ctx *c = (Ctx *)arg;
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (;;) {
        next.tv_nsec += 1000000L;
        if (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; next.tv_sec++; }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        update_kuser_shared_data(c);
    }
    return NULL;
}

uint32_t win32_bind_host(const char *dll, const char *name, int nargs, HostInvoke invoke, void *opaque) {
    uint32_t address = win32_host_addr_of(dll, name);
    HostEntry *h = &g_hosts[(address - HOST_BASE) / 16u];
    h->nargs = nargs; h->invoke = invoke; h->opaque = opaque;
    return address;
}

static uint32_t resolve_export(Ctx *c, const char *dll, const char *name, unsigned depth);

/* Named/ordinal export of a loaded PE. Wine forwards many kernel32 exports to
 * kernelbase, so the returned address must be the target, not the forwarder
 * string. The depth limit also rejects cycles between export directories. */
static uint32_t image_export(Ctx *c, uint32_t i, const char *name, unsigned depth) {
    if (depth >= 32) return 0;
    {
        const uint32_t base = rn_images[i].base, size = rn_images[i].size;
        if (base > c->memsz || size > c->memsz - base || size < 0x80) return 0;
        const uint32_t pe_rva = ld(c, base + 0x3c, 4);
        if (pe_rva > size - 0x80) return 0;
        const uint32_t pe = base + pe_rva;
        const uint32_t dir = ld(c, pe + 0x78, 4), dir_size = ld(c, pe + 0x7c, 4);
        if (!dir || dir > size - 40 || dir_size > size - dir) return 0;
        const uint32_t e = base + dir;
        const uint32_t nfuncs = ld(c, e + 20, 4);
        const uint32_t nnames = ld(c, e + 24, 4);
        const uint32_t funcs = ld(c, e + 28, 4);
        const uint32_t names = ld(c, e + 32, 4), ords = ld(c, e + 36, 4);
        if (funcs > size || nfuncs > (size - funcs) / 4 ||
            names > size || nnames > (size - names) / 4 ||
            ords > size || nnames > (size - ords) / 2) return 0;
        uint32_t index = nfuncs;
        if (name[0] == '#') {
            char *end;
            const unsigned long ordinal = strtoul(name + 1, &end, 10);
            const uint32_t first = ld(c, e + 16, 4);
            if (!name[1] || *end || ordinal < first || ordinal - first >= nfuncs) return 0;
            index = (uint32_t)(ordinal - first);
        } else for (uint32_t k = 0; k < nnames; ++k) {
            const uint32_t s = ld(c, base + names + 4 * k, 4);
            if (s >= size || !memchr(c->mem + base + s, 0, size - s) ||
                strcmp((const char *)(c->mem + base + s), name)) continue;
            index = ld(c, base + ords + 2 * k, 2);
            break;
        }
        if (index >= nfuncs) return 0;
        const uint32_t rva = ld(c, base + funcs + 4 * index, 4);
        if (!rva || rva >= size) return 0;
        if (rva >= dir && rva - dir < dir_size) {
            const char *forward = (const char *)(c->mem + base + rva);
            if (!memchr(forward, 0, dir_size - (rva - dir))) return 0;
            const char *dot = strrchr(forward, '.');
            char dll[128];
            if (!dot || dot == forward || !dot[1] || (size_t)(dot - forward) >= sizeof dll - 4) return 0;
            memcpy(dll, forward, dot - forward);
            dll[dot - forward] = 0;
            if (!strchr(dll, '.')) strcat(dll, ".dll");
            return resolve_export(c, dll, dot + 1, depth + 1);
        }
        return base + rva;
    }
}

static uint32_t resolve_export(Ctx *c, const char *dll, const char *name, unsigned depth) {
    if (depth >= 32) return 0;
    for (uint32_t i = 0; i < rn_image_count; ++i)
        if (!strcasecmp(rn_images[i].name, dll)) return image_export(c, i, name, depth);
    /* Wine's forwards to ntdll cross the NT boundary; OS DLLs above it must
     * resolve to lifted images, even if a bootstrap host API has that name. */
    if (depth && !strcasecmp(dll, "ntdll.dll") && find_api(dll, name))
        return win32_host_addr_of(dll, name);
    return 0;
}

uint32_t win32_guest_export(Ctx *c, const char *dll, const char *name) {
    return resolve_export(c, dll, name, 0);
}

/* Export of the lifted image loaded at `base` (name, or "#<ordinal>"); 0 when the
 * module is not a lifted image or has no such export. *is_image tells which. */
uint32_t win32_image_export_at(Ctx *c, uint32_t base, const char *name, int *is_image) {
    for (uint32_t i = 0; i < rn_image_count; ++i) {
        if (rn_images[i].base != base) continue;
        if (is_image) *is_image = 1;
        return image_export(c, i, name, 0);
    }
    if (is_image) *is_image = 0;
    return 0;
}

int win32_image_at(uint32_t address) {
    for (uint32_t i = 0; i < rn_image_count; ++i)
        if (address >= rn_images[i].base && address - rn_images[i].base < rn_images[i].size) return (int)i;
    return -1;
}

uint32_t win32_image_export(Ctx *c, uint32_t base, const char *name) {
    const int i = win32_image_at(base);
    return i >= 0 && rn_images[i].base == base ? image_export(c, (uint32_t)i, name, 0) : 0;
}

static _Thread_local unsigned callback_depth;
int win32_in_guest_callback(void) { return callback_depth != 0; }
uint32_t win32_invoke_guest(Ctx *c, uint32_t target, const uint32_t *args, size_t count) {
    Ctx saved = *c;
    uint64_t bytes = ((uint64_t)count + 1) * 4;
    if (bytes > c->r[ESP] || c->r[ESP] - bytes < LOW || c->r[ESP] > c->memsz) {
        c->halt = 1; c->halt_at = target; c->why = "callback stack fault";
        return 0;
    }
    for (size_t i = count; i > 0; --i) {
        c->r[ESP] -= 4;
        st(c, c->r[ESP], args[i - 1], 4);
    }
    c->r[ESP] -= 4;
    st(c, c->r[ESP], 0, 4); /* rn_call returns directly to this host frame */
    ++callback_depth;
    rn_call(c, target);
    --callback_depth;
    uint32_t result = c->r[EAX];
    if (c->halt || c->exited || c->jump_target) return result;
    *c = saved;
    return result;
}

/* Reached only from call_impl, which has already run the checkpoint. */
void rn_host_call(Ctx *c, uint32_t target) {
    uint32_t k = (target - HOST_BASE) / 16u;
    if (k >= (uint32_t)g_nhosts || (target & 15u)) {
        c->halt = 1; c->halt_at = target; c->why = "bad host address";
        return;
    }
    HostEntry *h = &g_hosts[k];
    uint32_t ra = ld(c, c->r[ESP], 4);
    h->calls++;
    if (g_trace_api) {
        uint32_t tid = (c->fs >= LOW && c->fs <= c->memsz - 0x28) ? ld(c, c->fs + 0x24, 4) : 0;
        fprintf(stderr, "[api] tid=%u %s!%s (ret 0x%08x)\n", tid, h->dll, h->name, ra);
    }
    if (!h->fn && !h->invoke) {
        static char msg[192];
        snprintf(msg, sizeof msg, "missing API %s!%s", h->dll, h->name);
        c->halt = 1; c->halt_at = ra; c->why = msg;
        return;
    }
    uint32_t v = h->invoke ? h->invoke(c, h->opaque) : h->fn(c);
    if (c->halt || c->jump_target) return;
    c->ret = ra;
    c->r[ESP] += 4u + (h->nargs > 0 ? 4u * (uint32_t)h->nargs : 0u);
    c->r[EAX] = v;
}

static uint16_t r16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t r32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

static int map_pe32(Ctx *c, const char *path, uint32_t target_base) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 0; }
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *raw = (uint8_t *)malloc((size_t)fsz);
    if (!raw || fread(raw, 1, (size_t)fsz, f) != (size_t)fsz) { fclose(f); free(raw); return 0; }
    fclose(f);

    const uint8_t *nt  = raw + r32(raw + 0x3c);
    const uint8_t *opt = nt + 24;
    uint16_t nsec    = r16(nt + 6);
    uint16_t optsz   = r16(nt + 20);
    uint32_t orig_b  = r32(opt + 28);
    uint32_t base    = target_base ? target_base : orig_b;
    uint32_t delta   = base - orig_b;
    uint32_t align   = r32(opt + 32);
    uint32_t hdrsz   = r32(opt + 60);
    uint32_t num_rva = r32(opt + 92);
    if (!align) align = 0x1000;

    memcpy(c->mem + base, raw, hdrsz);
    const uint8_t *sec = opt + optsz;
    for (uint16_t i = 0; i < nsec; ++i, sec += 40) {
        uint32_t vs = r32(sec + 8), va = r32(sec + 12), rawsz = r32(sec + 16), rawp = r32(sec + 20);
        uint32_t chars = r32(sec + 36);
        uint32_t span = vs ? ((vs + align - 1u) / align * align) : rawsz;
        uint32_t n = rawsz < span ? rawsz : span;
        /* Uninitialized sections (.bss) have no file bytes even when Watcom
         * leaves SizeOfRawData set with PointerToRawData zero. */
        if ((chars & 0x00000080u) || rawp == 0) n = 0;
        if (n && rawp + n <= (uint32_t)fsz && base + va + n <= c->memsz) {
            memcpy(c->mem + base + va, raw + rawp, n);
        }
    }

    if (delta != 0 && num_rva > 5) {
        uint32_t rel_rva = r32(opt + 96 + 5 * 8);
        uint32_t rel_sz  = r32(opt + 96 + 5 * 8 + 4);
        uint32_t cur = base + rel_rva, stop = cur + rel_sz;
        while (cur + 8 <= stop && cur + 8 <= c->memsz) {
            uint32_t page_rva = ld(c, cur, 4);
            uint32_t blk_sz   = ld(c, cur + 4, 4);
            if (blk_sz < 8) break;
            for (uint32_t o = 8; o + 2 <= blk_sz; o += 2) {
                uint16_t e = (uint16_t)ld(c, cur + o, 2);
                if ((e >> 12) == 3) {
                    uint32_t p = base + page_rva + (e & 0x0fffu);
                    if (p + 4 <= c->memsz) st(c, p, ld(c, p, 4) + delta, 4);
                }
            }
            cur += blk_sz;
        }
    }

    free(raw);
    return 1;
}

static void call_dll_main(Ctx *c, const RnImage *im) {
    if (!im->entry) return;
    uint32_t ret_sentinel = win32_host_addr_of("flatlift", "dllmain_returned");
    c->r[ESP] -= 4; st(c, c->r[ESP], 0u, 4);
    c->r[ESP] -= 4; st(c, c->r[ESP], 1u, 4);
    c->r[ESP] -= 4; st(c, c->r[ESP], im->base, 4);
    c->r[ESP] -= 4; st(c, c->r[ESP], ret_sentinel, 4);
    fprintf(stderr, "flatlift: DllMain %s at 0x%08x (base 0x%08x)\n", im->name, im->entry, im->base);
    rn_call(c, im->entry);
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <pe32_exe>\n", argv[0]); return 2; }
    g_trace_api = getenv("FL_API_TRACE") != NULL;
    const char *sl = strrchr(argv[1], '/');
#ifdef _WIN32
    const char *bs = strrchr(argv[1], '\\');
    if (bs && (!sl || bs > sl)) sl = bs;
#endif
    if (sl) {
        size_t n = (size_t)(sl - argv[1]);
        if (n >= sizeof g_game_dir) n = sizeof g_game_dir - 1;
        memcpy(g_game_dir, argv[1], n);
        g_game_dir[n] = 0;
    }

    static Ctx ctx;
    Ctx *c = &ctx;
    c->memsz = 0x80000000u; /* 2 GiB sparse user-mode VA space (includes KUSER_SHARED_DATA @ 0x7ffe0000) */
#ifdef _WIN32
    c->mem = (uint8_t *)fl_host_map_guest(c->memsz);
    if (!c->mem) { fprintf(stderr, "flatlift: VirtualAlloc 2GiB failed\n"); return 2; }
#else
    c->mem = (uint8_t *)mmap(NULL, c->memsz, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (c->mem == MAP_FAILED) { fprintf(stderr, "flatlift: mmap 2GiB failed\n"); return 2; }
#endif
    update_kuser_shared_data(c);
    {
        pthread_t clock_thread;
        if (pthread_create(&clock_thread, NULL, kuser_clock_thread, c) == 0) pthread_detach(clock_thread);
        else fprintf(stderr, "flatlift: KUSER_SHARED_DATA clock thread failed to start\n");
    }

    g_image_base = rn_images[0].base;
    for (uint32_t i = 0; i < rn_image_count; ++i) {
        const char *p = (i == 0) ? argv[1] : rn_images[i].path;
        if (!map_pe32(c, p, rn_images[i].base)) return 2;
    }

    for (uint32_t k = 0; k < rn_import_count; ++k) {
        uint32_t target = rn_imports[k].guest_va
                              ? rn_imports[k].guest_va
                              : win32_host_addr_of(rn_imports[k].dll, rn_imports[k].name);
        st(c, rn_imports[k].slot_va, target, 4);
    }
    smc_install(c);

    c->fs = TEB_ADDR;
    st(c, TEB_ADDR + 0x00, 0xffffffffu, 4);
    st(c, TEB_ADDR + 0x04, STACK_HI, 4);
    st(c, TEB_ADDR + 0x08, STACK_HI - (1u << 20), 4);
    st(c, TEB_ADDR + 0x18, TEB_ADDR, 4);
    st(c, TEB_ADDR + 0x24, 1u, 4);
    st(c, TEB_ADDR + 0x30, PEB_ADDR, 4);
    st(c, TEB_ADDR + 0xbf8, 0u, 2);                /* TEB.StaticUnicodeString.Length */
    st(c, TEB_ADDR + 0xbfa, 522u, 2);              /* TEB.StaticUnicodeString.MaximumLength */
    st(c, TEB_ADDR + 0xbfc, TEB_ADDR + 0xc00u, 4); /* TEB.StaticUnicodeString.Buffer */
    /* Minimal PEB + RTL_USER_PROCESS_PARAMETERS + TlsBitmap + NLS pointers for Wine's kernelbase.dll */
    uint32_t params_va = PEB_ADDR + 0x200u;
    uint32_t tls_bm_va = PEB_ADDR + 0x400u;
    uint32_t ansi_nls  = ntdll_load_nls_file(c, "c_1252.nls", NULL);
    uint32_t oem_nls   = ntdll_load_nls_file(c, "c_437.nls", NULL);
    uint32_t case_nls  = ntdll_load_nls_file(c, "l_intl.nls", NULL);
    st(c, PEB_ADDR + 0x08, g_image_base, 4); /* PEB.ImageBaseAddress */
    ntdll_init_peb_version(c, PEB_ADDR);
    st(c, PEB_ADDR + 0x10, params_va, 4);    /* PEB.ProcessParameters */
    st(c, PEB_ADDR + 0x18, 0x00aa0001u, 4);  /* PEB.ProcessHeap */
    st(c, PEB_ADDR + 0x40, tls_bm_va, 4);    /* PEB.TlsBitmap */
    st(c, PEB_ADDR + 0x58, ansi_nls ? ansi_nls : PEB_ADDR + 0x500u, 4); /* PEB.AnsiCodePageData */
    st(c, PEB_ADDR + 0x5c, oem_nls  ? oem_nls  : PEB_ADDR + 0x500u, 4); /* PEB.OemCodePageData */
    st(c, PEB_ADDR + 0x60, case_nls ? case_nls : PEB_ADDR + 0x500u, 4); /* PEB.UnicodeCaseTableData */
    st(c, tls_bm_va + 0,   64u, 4);          /* RTL_BITMAP.SizeOfBitMap */
    st(c, tls_bm_va + 4,   PEB_ADDR + 0x44, 4); /* RTL_BITMAP.Buffer -> PEB.TlsBitmapBits */
    st(c, params_va + 0x18, 0x10u, 4);       /* StandardInput */
    st(c, params_va + 0x1c, 0x11u, 4);       /* StandardOutput */
    st(c, params_va + 0x20, 0x12u, 4);       /* StandardError */
    st(c, params_va + 0x24, 14, 2); st(c, params_va + 0x26, 1024, 2);
    st(c, params_va + 0x28, STR_ADDR + 0x900, 4);
    for (unsigned i = 0; i <= 7; ++i) st(c, STR_ADDR + 0x900 + i * 2, (uint8_t)g_current_dir[i], 2);

    char exebuf[240];
    snprintf(exebuf, sizeof exebuf, "C:\\Game\\%s", sl ? sl + 1 : argv[1]);
    g_exepath_va = STR_ADDR;
    memcpy(c->mem + g_exepath_va, exebuf, strlen(exebuf) + 1);
    g_cmdline_va = STR_ADDR + 0x200;
    {
        /* argv[2..] are the guest's own arguments (e.g. halo.exe -timedemo).
         * The wide copy at +0x300 has 0x100 bytes, so stop at 127 chars. */
        char *cl = (char *)(c->mem + g_cmdline_va);
        const size_t cap = 128;
        size_t n = (size_t)snprintf(cl, cap, "\"%s\"", exebuf);
        for (int i = 2; i < argc && n < cap - 1; ++i) {
            const char *q = strpbrk(argv[i], " \t") ? "\"" : "";
            int w = snprintf(cl + n, cap - n, " %s%s%s", q, argv[i], q);
            if (w < 0 || (size_t)w >= cap - n) {
                cl[n] = 0;
                fprintf(stderr, "flatlift: command line too long; dropped arguments from '%s'\n", argv[i]);
                break;
            }
            n += (size_t)w;
        }
    }
    g_cmdlinew_va = STR_ADDR + 0x300;
    {
        const char *cs = (const char *)(c->mem + g_cmdline_va);
        for (size_t i = 0; cs[i]; ++i) st(c, g_cmdlinew_va + (uint32_t)(i * 2), (uint8_t)cs[i], 2);
        st(c, g_cmdlinew_va + (uint32_t)(strlen(cs) * 2), 0u, 2);
    }
    g_env_va = STR_ADDR + 0x400;
    memcpy(c->mem + g_env_va, "PATH=C:\\WINDOWS\0\0", 17);
    g_envw_va = STR_ADDR + 0x600;
    {
        const char *es = "PATH=C:\\WINDOWS";
        for (size_t i = 0; es[i]; ++i) st(c, g_envw_va + (uint32_t)(i * 2), (uint8_t)es[i], 2);
        st(c, g_envw_va + (uint32_t)(strlen(es) * 2), 0u, 4);
    }
    /* Populate RTL_USER_PROCESS_PARAMETERS strings for Wine's lifted kernelbase.dll */
    {
        uint16_t cmd_bytes = (uint16_t)(strlen((const char *)(c->mem + g_cmdline_va)) * 2);
        st(c, params_va + 0x40, cmd_bytes, 2);
        st(c, params_va + 0x42, (uint16_t)(cmd_bytes + 2), 2);
        st(c, params_va + 0x44, g_cmdlinew_va, 4); /* CommandLine.Buffer */
        st(c, params_va + 0x48, g_envw_va, 4);     /* Environment */
    }

    finit(c);
    c->fcw = 0x027fu;
    c->r[ESP] = STACK_HI - 16u;

    int host_rc = win32_host_run(c, argv[1]);
    if (c->exited) {
        fprintf(stderr, "flatlift: clean exit(%d)\n", c->exit_code);
        return c->exit_code;
    }
    if (c->halt) {
        fprintf(stderr, "flatlift: HALT at 0x%08x: %s\n", c->halt_at, c->why ? c->why : "unknown");
        fprintf(stderr, "  eax=%08x ecx=%08x edx=%08x ebx=%08x esp=%08x ebp=%08x esi=%08x edi=%08x\n",
                c->r[0], c->r[1], c->r[2], c->r[3], c->r[4], c->r[5], c->r[6], c->r[7]);
        /* Stack words that point into a loaded image: the callers, nearest first. */
        uint32_t sp = c->r[ESP];
        fprintf(stderr, "  stack (image pointers in the top 1 KB):\n");
        for (uint32_t k = 0; k < 256 && sp + 4 * k + 4 <= c->memsz && sp >= LOW; ++k) {
            uint32_t v = ld(c, sp + 4 * k, 4);
            for (uint32_t i = 0; i < rn_image_count; ++i) {
                if (v >= rn_images[i].base && v < rn_images[i].base + rn_images[i].size) {
                    fprintf(stderr, "    [esp+0x%03x] %08x  %s+0x%x\n", 4 * k, v, rn_images[i].name, v - rn_images[i].base);
                    break;
                }
            }
        }
        return 1;
    }
    return host_rc;
}

void win32_boot_guest(Ctx *c) {
    for (uint32_t k = 0; k < rn_init_count; ++k) {
        uint32_t idx = rn_init_order[k];
        if (idx < rn_image_count && rn_images[idx].is_dll) {
            call_dll_main(c, &rn_images[idx]);
            if (c->halt) return;
        }
    }
    if (!c->halt) {
        uint32_t entry_ret = win32_host_addr_of("flatlift", "entry_returned");
        c->r[ESP] -= 4u;
        st(c, c->r[ESP], entry_ret, 4);
        fprintf(stderr, "flatlift(win32->linux): booting %s at 0x%08x (%u images, %u imports)\n",
                c->mem + g_exepath_va, rn_image_entry, rn_image_count, rn_import_count);
        rn_call(c, rn_image_entry);
    }
}
