#define _GNU_SOURCE
#include "ntdll/ntdll.h"
#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* Windows filesystems ignore case, so the resolver keeps the guest's spelling. */
#ifdef _WIN32
#define PATH_CMP strcasecmp
#else
#define PATH_CMP strcmp
#endif
char g_game_dir[512] = ".";
char g_current_dir[512] = "C:\\Game";
uint32_t g_last_err;
extern const ApiDef ntdll_security_apis[];
extern const size_t ntdll_security_api_count;
const uint32_t rn_image_count = 0;
const RnImage rn_images[1] = {{0}};
const char *win32_cd_root(void) { return getenv("FL_CD_ROOT"); }
uint32_t win32_noop0(Ctx *c) { (void)c; return 0; }
uint32_t win32_noop1(Ctx *c) { (void)c; return 1; }
static unsigned once_calls;
static unsigned io_calls;
static uint32_t io_contexts[8], io_statuses[8], io_bytes[8];
uint32_t win32_invoke_guest(Ctx *c, uint32_t target, const uint32_t *args, size_t count) {
    if (target == 0x440100) {
        assert(count == 3 && args[2] == 0 && io_calls < 8);
        io_contexts[io_calls] = args[0];
        io_statuses[io_calls] = ld(c, args[1], 4);
        io_bytes[io_calls++] = ld(c, args[1] + 4, 4);
        return 0;
    }
    assert(target == 0x440000 && count == 3 && args[1] == 42);
    ++once_calls;
    st(c, args[2], 0x480000, 4);
    return 1;
}

static uint32_t next = 0x20000;
int win32_guest_alloc_overlaps(uint32_t lo, uint32_t hi) {
    return hi > 0x20000 && lo < next;
}
uint32_t win32_guest_alloc(Ctx *c, uint32_t size) {
    uint32_t p = next;
    next += (size + 15) & ~15u;
    assert(next < c->memsz);
    return p;
}
uint32_t win32_guest_alloc_size(Ctx *c, uint32_t p) { (void)c; (void)p; return 0xffffffffu; }
static uint32_t call(Ctx *c, const char *name, unsigned n, ...) {
    const ApiTable tables[] = {
        {ntdll_critical_apis, ntdll_critical_api_count},
        {ntdll_object_apis, ntdll_object_api_count},
        {ntdll_file_apis, ntdll_file_api_count},
        {ntdll_sysinfo_apis, ntdll_sysinfo_api_count},
        {ntdll_image_apis, ntdll_image_api_count},
        {ntdll_directory_apis, ntdll_directory_api_count},
        {ntdll_sync_apis, ntdll_sync_api_count},
        {ntdll_mem_apis, ntdll_mem_api_count},
        {ntdll_security_apis, ntdll_security_api_count},
    };
    va_list args;
    va_start(args, n);
    for (unsigned i = 0; i < n; ++i) st(c, c->r[ESP] + 4 + i * 4, va_arg(args, unsigned), 4);
    va_end(args);
    for (unsigned t = 0; t < sizeof tables / sizeof tables[0]; ++t)
        for (size_t i = 0; i < tables[t].count; ++i)
            if (!strcmp(name, tables[t].apis[i].name)) return tables[t].apis[i].fn(c);
    assert(!"missing API"); return 0;
}
static void *increment(void *arg) {
    Ctx *c = arg;
    for (unsigned i = 0; i < 1000; ++i) {
        assert(call(c, "RtlEnterCriticalSection", 1, 0x11000u) == 0);
        st(c, 0x13000, ld(c, 0x13000, 4) + 1, 4);
        assert(call(c, "RtlLeaveCriticalSection", 1, 0x11000u) == 0);
    }
    return NULL;
}
int main(void) {
    Ctx c = {0}; c.memsz = 1 << 20; c.mem = calloc(1, c.memsz); c.r[ESP] = LOW;
    assert(c.mem);
    /* Ordinary-user tokens: no thread impersonation, and no admin membership.
     * AccessCheck succeeds as an API even when the DACL denies the request. */
    {
        const uint32_t out = 0x16020, sd = 0x16100, acl = 0x16200, mapping = 0x16300;
        const uint32_t priv = 0x16400, length = 0x16500, granted = 0x16504, status = 0x16508;
        assert(call(&c, "NtOpenThreadToken", 4, ~1u, 0xau, 1u, out) == 0xc000007cu);
        assert(call(&c, "NtOpenThreadToken", 4, 0u, 0xau, 1u, out) == 0xc0000008u);
        assert(call(&c, "NtOpenProcessToken", 3, ~0u, 0x20u, out) == 0xc0000022u);
        assert(call(&c, "NtOpenProcessToken", 3, ~0u, 0xau, out) == 0);
        uint32_t primary = ld(&c, out, 4);
        assert(call(&c, "NtDuplicateToken", 6, primary, 0xcu, 0u, 0u, 2u, out) == 0);
        uint32_t token = ld(&c, out, 4);
        /* Anonymous impersonation cannot be used for access checks. */
        st(&c, 0x16600, 24, 4); st(&c, 0x16614, 0x16620, 4);
        st(&c, 0x16620, 12, 4); st(&c, 0x16624, 0, 4);
        assert(call(&c, "NtDuplicateToken", 6, primary, 0xcu, 0x16600u, 0u, 2u, out) == 0);
        uint32_t anonymous = ld(&c, out, 4);
        assert(call(&c, "NtAccessCheck", 8, sd, anonymous, 1u, mapping, priv, length, granted, status) == 0xc00000a5u);
        assert(call(&c, "NtClose", 1, anonymous) == 0);
        st(&c, 0x16624, 4, 4);
        assert(call(&c, "NtDuplicateToken", 6, primary, 0xcu, 0x16600u, 0u, 2u, out) == STATUS_INVALID_PARAMETER);
        st(&c, 0x16000 + 5, 5, 1); /* SECURITY_NT_AUTHORITY */
        assert(call(&c, "RtlAllocateAndInitializeSid", 11, 0x16000u, 2u, 32u, 544u,
                    0u, 0u, 0u, 0u, 0u, 0u, out) == 0);
        uint32_t admin = ld(&c, out, 4);
        assert(call(&c, "RtlLengthSid", 1, admin) == 16);
        assert(call(&c, "RtlCreateSecurityDescriptor", 2, sd, 1u) == 0);
        assert(call(&c, "RtlSetOwnerSecurityDescriptor", 3, sd, admin, 0u) == 0);
        assert(call(&c, "RtlSetGroupSecurityDescriptor", 3, sd, admin, 0u) == 0);
        assert(call(&c, "RtlCreateAcl", 3, acl, 64u, 2u) == 0);
        assert(call(&c, "RtlAddAccessAllowedAce", 4, acl, 2u, 3u, admin) == 0);
        assert(call(&c, "RtlSetDaclSecurityDescriptor", 4, sd, 1u, acl, 0u) == 0);
        assert(call(&c, "RtlValidSecurityDescriptor", 1, sd) == 1);
        st(&c, mapping, 1, 4); st(&c, mapping + 4, 2, 4);
        st(&c, mapping + 8, 1, 4); st(&c, mapping + 12, 3, 4);
        st(&c, length, 20, 4);
        assert(call(&c, "NtAccessCheck", 8, sd, token, 3u, mapping, priv, length, granted, status) == 0);
        assert(ld(&c, granted, 4) == 0 && ld(&c, status, 4) == 0xc0000022u);
        /* Change the ACE SID from Administrators to Users. */
        st(&c, acl + 8 + 8 + 12, 545, 4);
        assert(call(&c, "NtAccessCheck", 8, sd, token, 0x80000000u, mapping, priv, length, granted, status) == 0);
        assert(ld(&c, granted, 4) == 1 && ld(&c, status, 4) == 0);
        st(&c, acl + 8, 1, 1); /* ACCESS_DENIED_ACE_TYPE */
        assert(call(&c, "NtAccessCheck", 8, sd, token, 1u, mapping, priv, length, granted, status) == 0);
        assert(ld(&c, granted, 4) == 0 && ld(&c, status, 4) == 0xc0000022u);
        st(&c, length, 4, 4);
        assert(call(&c, "NtAccessCheck", 8, sd, token, 1u, mapping, priv, length, granted, status) == 0xc0000023u);
        assert(ld(&c, length, 4) == 8);
        assert(call(&c, "RtlCreateAcl", 3, acl, 8u, 2u) == 0);
        assert(call(&c, "RtlAddAccessAllowedAce", 4, acl, 2u, 3u, admin) == 0xc0000099u);
        assert(ld(&c, acl + 4, 2) == 0);
        assert(call(&c, "RtlLengthSid", 1, c.memsz - 4) == 0);
        assert(call(&c, "RtlValidSecurityDescriptor", 1, c.memsz - 19) == 0);
        assert(call(&c, "NtClose", 1, primary) == 0);
        assert(call(&c, "NtClose", 1, token) == 0);
        assert(call(&c, "NtDuplicateToken", 6, primary, 0xcu, 0u, 0u, 2u, out) == 0xc0000008u);
        assert(call(&c, "RtlFreeSid", 1, admin) == 0);
    }
    /* Virtual memory: reserve, commit zeroed pages, decommit (contents gone), query,
     * protect, release. Pointers to base and size live at 0x18000/0x18004. */
    {
        const uint32_t B = 0x18000u, S = 0x18004u, Q = 0x18100u, O = 0x18010u;
        st(&c, B, 0, 4); st(&c, S, 0x40000u, 4);
        assert(call(&c, "NtAllocateVirtualMemory", 6, ~0u, B, 0u, S, 0x2000u, 4u) == 0); /* reserve */
        uint32_t base = ld(&c, B, 4);
        assert(base && !(base & 0xffffu) && ld(&c, S, 4) == 0x40000u);
        assert(call(&c, "NtQueryVirtualMemory", 6, ~0u, base + 0x5000u, 0u, Q, 28u, 0u) == 0);
        assert(ld(&c, Q + 4, 4) == base && ld(&c, Q + 16, 4) == 0x2000u && ld(&c, Q + 12, 4) == 0x3b000u);
        st(&c, B, base + 0x3123u, 4); st(&c, S, 0x2000u, 4);                                /* commit 2 pages */
        assert(call(&c, "NtAllocateVirtualMemory", 6, ~0u, B, 0u, S, 0x1000u, 4u) == 0);
        assert(ld(&c, B, 4) == base + 0x3000u && ld(&c, S, 4) == 0x3000u);
        assert(call(&c, "NtQueryVirtualMemory", 6, ~0u, base + 0x4000u, 0u, Q, 28u, 0u) == 0);
        assert(ld(&c, Q, 4) == base + 0x4000u && ld(&c, Q + 16, 4) == 0x1000u && ld(&c, Q + 12, 4) == 0x2000u);
        st(&c, base + 0x3500u, 0xdeadbeefu, 4);
        st(&c, B, base + 0x3000u, 4); st(&c, S, 0x1000u, 4);                                /* recommit keeps data */
        assert(call(&c, "NtAllocateVirtualMemory", 6, ~0u, B, 0u, S, 0x1000u, 4u) == 0);
        assert(ld(&c, base + 0x3500u, 4) == 0xdeadbeefu);
        st(&c, B, base + 0x3000u, 4); st(&c, S, 0x1000u, 4);                                /* protect */
        assert(call(&c, "NtProtectVirtualMemory", 5, ~0u, B, S, 2u, O) == 0 && ld(&c, O, 4) == 4u);
        st(&c, B, base + 0x8000u, 4); st(&c, S, 0x1000u, 4);
        assert(call(&c, "NtProtectVirtualMemory", 5, ~0u, B, S, 2u, O) == 0xC000002Du);     /* not committed */
        st(&c, B, base + 0x3000u, 4); st(&c, S, 0x1000u, 4);                                /* decommit, recommit */
        assert(call(&c, "NtFreeVirtualMemory", 4, ~0u, B, S, 0x4000u) == 0);
        assert(call(&c, "NtQueryVirtualMemory", 6, ~0u, base + 0x3000u, 0u, Q, 28u, 0u) == 0 && ld(&c, Q + 16, 4) == 0x2000u);
        st(&c, B, base + 0x3000u, 4); st(&c, S, 0x1000u, 4);
        assert(call(&c, "NtAllocateVirtualMemory", 6, ~0u, B, 0u, S, 0x1000u, 4u) == 0);
        assert(ld(&c, base + 0x3500u, 4) == 0);
        st(&c, B, base + 0x40000u + 0x10000u, 4); st(&c, S, 0x1000u, 4);                   /* outside: refused */
        assert(call(&c, "NtAllocateVirtualMemory", 6, ~0u, B, 0u, S, 0x1000u, 4u) == 0xC0000018u);
        st(&c, B, base + 0x1000u, 4); st(&c, S, 0u, 4);
        assert(call(&c, "NtFreeVirtualMemory", 4, ~0u, B, S, 0x8000u) == 0xC000009Fu);     /* not at base */
        st(&c, B, base, 4); st(&c, S, 0u, 4);
        assert(call(&c, "NtFreeVirtualMemory", 4, ~0u, B, S, 0x8000u) == 0 && ld(&c, S, 4) == 0x40000u);
        st(&c, B, base, 4); st(&c, S, 0u, 4);
        assert(call(&c, "NtFreeVirtualMemory", 4, ~0u, B, S, 0x8000u) == 0xC00000A0u);     /* already released */
        st(&c, B, 0, 4); st(&c, S, 0x1800u, 4);                                             /* commit with no address */
        assert(call(&c, "NtAllocateVirtualMemory", 6, ~0u, B, 0u, S, 0x1000u, 4u) == 0 && ld(&c, S, 4) == 0x2000u);
        assert(call(&c, "NtQueryVirtualMemory", 6, ~0u, ld(&c, B, 4), 0u, Q, 28u, 0u) == 0 && ld(&c, Q + 16, 4) == 0x1000u);
    }
    /* Auto-reset events consume one signal; manual-reset events retain it. */
    assert(call(&c, "NtCreateEvent", 5, 0x19000u, 0u, 0u, 1u, 0u) == 0);
    uint32_t event = ld(&c, 0x19000, 4);
    st(&c, 0x19100, 0, 4); st(&c, 0x19104, 0, 4); // zero NT timeout
    assert(call(&c, "NtWaitForSingleObject", 3, event, 0u, 0x19100u) == 0x102);
    assert(call(&c, "NtSetEvent", 2, event, 0x19004u) == 0);
    assert(ld(&c, 0x19004, 4) == 0 && nt_object_signaled(event, 1));
    assert(call(&c, "NtWaitForSingleObject", 3, event, 0u, 0x19100u) == 0);
    assert(!nt_object_signaled(event, 1));
    assert(call(&c, "NtCreateEvent", 5, 0x19008u, 0u, 0u, 0u, 1u) == 0);
    uint32_t manual = ld(&c, 0x19008, 4);
    assert(call(&c, "NtWaitForSingleObject", 3, manual, 0u, 0x19100u) == 0);
    assert(call(&c, "NtWaitForSingleObject", 3, manual, 0u, 0x19100u) == 0);
    assert(call(&c, "NtResetEvent", 2, manual, 0x19004u) == 0 && ld(&c, 0x19004, 4) == 1);
    assert(call(&c, "NtWaitForSingleObject", 3, 0xdeadu, 0u, 0x19100u) == 0xc0000008u);
    assert(call(&c, "NtCreateMutant", 4, 0x19010u, 0u, 0u, 1u) == 0);
    uint32_t mutex = ld(&c, 0x19010, 4);
    assert(call(&c, "NtWaitForSingleObject", 3, mutex, 0u, 0x19100u) == 0);
    assert(!nt_object_signaled(mutex, 2));
    assert(call(&c, "NtReleaseMutant", 2, mutex, 0u) == 0);
    assert(!nt_object_signaled(mutex, 2));
    assert(call(&c, "NtReleaseMutant", 2, mutex, 0u) == 0);
    assert(nt_object_signaled(mutex, 2));
    assert(call(&c, "NtCreateSemaphore", 5, 0x19014u, 0u, 0u, 1u, 2u) == 0);
    uint32_t semaphore = ld(&c, 0x19014, 4);
    st(&c, 0x19110, semaphore, 4); st(&c, 0x19114, event, 4);
    assert(call(&c, "NtWaitForMultipleObjects", 5, 2u, 0x19110u, 0u, 0u, 0x19100u) == 0x102);
    assert(nt_object_signaled(semaphore, 1)); // failed wait-all consumes nothing
    assert(nt_object_signal(event));
    assert(call(&c, "NtWaitForMultipleObjects", 5, 2u, 0x19110u, 0u, 0u, 0x19100u) == 0);
    assert(!nt_object_signaled(semaphore, 1) && !nt_object_signaled(event, 1));
    assert(call(&c, "NtReleaseSemaphore", 3, semaphore, 3u, 0u) == 0xc0000047u);
    assert(call(&c, "NtReleaseSemaphore", 3, semaphore, 2u, 0x19004u) == 0 && ld(&c, 0x19004, 4) == 0);
    assert(call(&c, "NtWaitForMultipleObjects", 5, 2u, 0x19110u, 1u, 0u, 0x19100u) == 0);
    assert(call(&c, "NtWaitForMultipleObjects", 5, 2u, 0x19110u, 1u, 0u, 0x19100u) == 0);
    assert(!nt_object_signaled(semaphore, 1));
    assert(call(&c, "RtlRunOnceExecuteOnce", 4, 0x19200u, 0x440000u, 42u, 0x19204u) == 0);
    assert(call(&c, "RtlRunOnceExecuteOnce", 4, 0x19200u, 0x440000u, 42u, 0x19204u) == 0);
    assert(once_calls == 1 && ld(&c, 0x19204, 4) == 0x480000);
    assert(call(&c, "NtClose", 1, event) == 0 && !nt_object_kind(event));
    assert(call(&c, "NtQuerySystemInformation", 4, 0u, 0x14000u, 4u, 0x14100u) == 0xc0000004u);
    assert(ld(&c, 0x14100, 4) == 44);
    assert(call(&c, "NtQuerySystemInformation", 4, 0u, 0x14000u, 44u, 0u) == 0);
    assert(ld(&c, 0x14008, 4) == 4096 && ld(&c, 0x14018, 4) == 65536);
    /* Wine GlobalMemoryStatusEx requires all three queries to succeed. Use a
     * realistic guest address-space limit; only the low output buffers are touched. */
    {
        const uint32_t basic = 0x14000u, perf = 0x14200u, vm = 0x14400u, len = 0x14100u;
        const uint32_t saved_size = c.memsz;
        c.memsz = 0x40000000u;
        assert(call(&c, "NtQuerySystemInformation", 4, 0u, basic, 44u, 0u) == 0);
        uint32_t pages = ld(&c, basic + 12, 4), page_size = ld(&c, basic + 8, 4);
        st(&c, perf, 0xdeadbeefu, 4);
        assert(call(&c, "NtQuerySystemInformation", 4, 2u, perf, 311u, len) == 0xc0000004u);
        assert(ld(&c, len, 4) == 312 && ld(&c, perf, 4) == 0xdeadbeefu);
        st(&c, perf + 312, 0xdeadbeefu, 4);
        assert(call(&c, "NtQuerySystemInformation", 4, 2u, perf, 312u, len) == 0);
        assert(ld(&c, len, 4) == 312 && ld(&c, perf + 312, 4) == 0xdeadbeefu);
        assert(ld(&c, perf + 44, 4) <= pages);
        assert(ld(&c, perf + 48, 4) <= ld(&c, perf + 52, 4));
        assert(ld(&c, perf + 52, 4) == pages);
        assert(call(&c, "NtQuerySystemInformation", 4, 2u, c.memsz - 311, 312u, 0u) == STATUS_INVALID_PARAMETER);

        st(&c, vm, 0xdeadbeefu, 4);
        assert(call(&c, "NtQueryInformationProcess", 5, ~0u, 3u, vm, 43u, len) == 0xc0000004u);
        assert(ld(&c, len, 4) == 48 && ld(&c, vm, 4) == 0xdeadbeefu);
        st(&c, vm + 44, 0xdeadbeefu, 4);
        assert(call(&c, "NtQueryInformationProcess", 5, ~0u, 3u, vm, 44u, len) == 0);
        assert(ld(&c, len, 4) == 44 && ld(&c, vm + 44, 4) == 0xdeadbeefu);
        st(&c, vm + 48, 0xdeadbeefu, 4);
        assert(call(&c, "NtQueryInformationProcess", 5, ~0u, 3u, vm, 48u, len) == 0);
        assert(ld(&c, len, 4) == 48 && ld(&c, vm + 48, 4) == 0xdeadbeefu);
        assert(ld(&c, vm + 16, 4) <= (uint64_t)pages * page_size);
        assert(ld(&c, vm + 36, 4) == ld(&c, vm + 44, 4));
        uint32_t virtual_size = ld(&c, basic + 32, 4) - ld(&c, basic + 28, 4) + 1;
        assert(ld(&c, vm + 16, 4) < virtual_size);
        assert(call(&c, "NtQueryInformationProcess", 5, ~0u, 3u, c.memsz - 47, 48u, 0u) == STATUS_INVALID_PARAMETER);
        assert(call(&c, "NtQueryInformationProcess", 5, 0u, 3u, vm, 48u, 0u) == 0xc0000008u);
        assert(call(&c, "NtQueryInformationProcess", 5, ~0u, 99u, vm, 48u, 0u) == STATUS_NOT_IMPLEMENTED);
        c.memsz = saved_size;
    }
    st(&c, 0x18000, 0x5a4d, 2); st(&c, 0x1803c, 0x80, 4); st(&c, 0x18080, 0x4550, 4);
    st(&c, 0x18094, 224, 2);
    assert(call(&c, "RtlImageNtHeader", 1, 0x18000u) == 0x18080);
    st(&c, 0x1803c, 0xffffffffu, 4);
    assert(call(&c, "RtlImageNtHeader", 1, 0x18000u) == 0);
    assert(call(&c, "RtlInitializeCriticalSectionEx", 3, 0x11000u, 7u, 0x10000000u) == 0);
    uint32_t debug = ld(&c, 0x11000, 4);
    assert(debug >= LOW && ld(&c, debug + 4, 4) == 0x11000);
    st(&c, debug + 24, 0x12345678, 4); /* Wine writes its debug name here */
    assert(ld(&c, 0x11004, 4) == 0xffffffffu && ld(&c, 0x11014, 4) == 7);
    assert(call(&c, "RtlEnterCriticalSection", 1, 0x11000u) == 0);
    assert(call(&c, "RtlTryEnterCriticalSection", 1, 0x11000u) == 1);
    assert(ld(&c, 0x11008, 4) == 2);
    assert(call(&c, "RtlLeaveCriticalSection", 1, 0x11000u) == 0);
    assert(call(&c, "RtlLeaveCriticalSection", 1, 0x11000u) == 0);
    Ctx second = c; second.r[ESP] += 0x100;
    pthread_t a, b;
    assert(!pthread_create(&a, NULL, increment, &c));
    assert(!pthread_create(&b, NULL, increment, &second));
    assert(!pthread_join(a, NULL) && !pthread_join(b, NULL));
    assert(ld(&c, 0x13000, 4) == 2000);
    assert(call(&c, "RtlDeleteCriticalSection", 1, 0x11000u) == 0);

    unsetenv("FL_CD_ROOT");
    const char *name = "\\DosDevices";
    st(&c, 0x15100, 24, 4); st(&c, 0x15108, 0x15200, 4);
    st(&c, 0x15200, (uint32_t)strlen(name) * 2, 2); st(&c, 0x15204, 0x15300, 4);
    for (size_t i = 0; i < strlen(name); ++i) st(&c, 0x15300 + (uint32_t)i * 2, name[i], 2);
    assert(call(&c, "NtOpenDirectoryObject", 3, 0x15000u, 1u, 0x15100u) == 0);
    uint32_t directory = ld(&c, 0x15000, 4);
    assert(call(&c, "NtQueryDirectoryObject", 7, directory, 0x16000u, 2u, 1u, 0u, 0x17000u, 0x17004u) == 0xc0000023u);
    assert(!ld(&c, 0x17000, 4));
    assert(call(&c, "NtQueryDirectoryObject", 7, directory, 0x16000u, 128u, 1u, 0u, 0x17000u, 0x17004u) == 0);
    uint32_t text = ld(&c, 0x16004, 4);
    assert(ld(&c, text, 2) == 'C' && ld(&c, text + 2, 2) == ':');
    assert(call(&c, "NtQueryDirectoryObject", 7, directory, 0x16000u, 128u, 1u, 0u, 0x17000u, 0x17004u) == 0x8000001au);
    char root[] = "/tmp/flatlift-cd-XXXXXX";
    assert(mkdtemp(root)); assert(!setenv("FL_CD_ROOT", root, 1));
    assert(call(&c, "NtQueryDirectoryObject", 7, directory, 0x16000u, 128u, 1u, 0u, 0x17000u, 0x17004u) == 0);
    assert(ld(&c, ld(&c, 0x16004, 4), 2) == 'D');
    snprintf(g_game_dir, sizeof g_game_dir, "%s", root);
    char host_path[1024], actual_path[1024];
    snprintf(actual_path, sizeof actual_path, "%s/Mask.Inf", root);
    FILE *file = fopen(actual_path, "wb"); assert(file);
    assert(fwrite("abcdef", 1, 6, file) == 6); assert(!fclose(file));
    assert(win32_resolve_path("C:\\Game/mASK.iNF", host_path, sizeof host_path));
    assert(!PATH_CMP(host_path, actual_path));
    assert(win32_resolve_path("D:\\mASK.iNF", host_path, sizeof host_path));
    assert(!PATH_CMP(host_path, actual_path));
    assert(!win32_resolve_path("Z:\\Mask.Inf", host_path, sizeof host_path));
    /* ReadFileEx completion is deferred to an alertable wait on the issuing
     * thread, with the original context and IO_STATUS_BLOCK. */
    {
        const char *path = "C:\\Game\\Mask.Inf";
        st(&c, 0x15200, (uint32_t)strlen(path) * 2, 2);
        for (size_t i = 0; i < strlen(path); ++i) st(&c, 0x15300 + (uint32_t)i * 2, path[i], 2);
        /* GetFileAttributesEx uses the network-open layout, not FILE_BASIC_INFORMATION. */
        memset(c.mem + 0x16000, 0xcc, 64);
        assert(call(&c, "NtQueryFullAttributesFile", 2, 0x15100u, 0x16000u) == 0);
        assert(ld64(&c, 0x16028) == 6 && ld(&c, 0x16030, 4) == 0x80);
        assert(ld64(&c, 0x16000) && ld64(&c, 0x16010));
        assert(ld(&c, 0x16038, 4) == 0xcccccccc); /* no overwrite past the structure */
        assert(call(&c, "NtQueryFullAttributesFile", 2, 0x15100u, c.memsz - 24u) == 0xc000000du);
        assert(call(&c, "NtOpenFile", 6, 0x15000u, 0x80000000u, 0x15100u, 0x15010u, 1u, 0u) == 0);
        uint32_t handle = ld(&c, 0x15000, 4);
        assert(call(&c, "NtCreateEvent", 5, 0x15004u, 0u, 0u, 0u, 0u) == 0);
        uint32_t event = ld(&c, 0x15004, 4);
        st64(&c, 0x15020, 0); st64(&c, 0x15028, 0);
        assert(call(&c, "NtReadFile", 9, handle, event, 0x440100u, 42u, 0x15010u, 0x17000u, 2u, 0x15020u, 0u) == 0x103u);
        assert(!memcmp(c.mem + 0x17000, "ab", 2) && !io_calls && nt_object_signaled(event, 1));
        assert(call(&c, "NtWaitForSingleObject", 3, 0u, 1u, 0x15028u) == 0xc0000008u && !io_calls);
        assert(call(&c, "NtDelayExecution", 2, 0u, 0x15028u) == 0 && !io_calls);
        Ctx other = c;
        other.r[ESP] = 0x18000;
        assert(call(&other, "NtDelayExecution", 2, 1u, 0x15028u) == 0 && !io_calls);
        assert(call(&c, "NtDelayExecution", 2, 1u, 0x15028u) == 0xc0u);
        assert(io_calls == 1 && io_contexts[0] == 42 && io_statuses[0] == 0 && io_bytes[0] == 2);
        assert(call(&c, "NtDelayExecution", 2, 1u, 0x15028u) == 0 && io_calls == 1);
        st64(&c, 0x15020, 2);
        assert(call(&c, "NtReadFile", 9, handle, 0u, 0x440100u, 43u, 0x15030u, 0x17002u, 2u, 0x15020u, 0u) == 0x103u);
        st64(&c, 0x15020, 4);
        assert(call(&c, "NtReadFile", 9, handle, 0u, 0x440100u, 44u, 0x15038u, 0x17004u, 2u, 0x15020u, 0u) == 0x103u);
        assert(call(&c, "NtWaitForSingleObject", 3, event, 0u, 0x15028u) == 0 && io_calls == 1);
        assert(call(&c, "NtWaitForSingleObject", 3, event, 1u, 0x15028u) == 0xc0u);
        assert(io_calls == 3 && io_contexts[1] == 43 && io_contexts[2] == 44);
        assert(io_bytes[1] == 2 && io_bytes[2] == 2 && !memcmp(c.mem + 0x17000, "abcdef", 6));
        st64(&c, 0x15020, 6);
        assert(call(&c, "NtReadFile", 9, handle, 0u, 0x440100u, 45u, 0x15040u, 0x17000u, 1u, 0x15020u, 0u) == 0x103u);
        st(&c, 0x15048, event, 4);
        assert(call(&c, "NtWaitForMultipleObjects", 5, 1u, 0x15048u, 1u, 1u, 0x15028u) == 0xc0u);
        assert(io_calls == 4 && io_statuses[3] == 0xc0000011u && io_bytes[3] == 0);
        assert(call(&c, "NtClose", 1, handle) == 0);
        assert(call(&c, "NtClose", 1, event) == 0);
    }
    for (unsigned drive = 0; drive < 2; ++drive) {
        const char *path = drive ? "D:\\" : "C:\\Game\\";
        st(&c, 0x15200, (uint32_t)strlen(path) * 2, 2);
        for (size_t i = 0; i < strlen(path); ++i) st(&c, 0x15300 + (uint32_t)i * 2, path[i], 2);
        assert(call(&c, "NtOpenFile", 6, 0x15000u, 0x80000000u, 0x15100u, 0x15010u, 1u, 0u) == 0);
        uint32_t handle = ld(&c, 0x15000, 4);
        assert(call(&c, "NtQueryVolumeInformationFile", 5, handle, 0x15010u, 0x16000u, 8u, 4u) == 0);
        assert(ld(&c, 0x16000, 4) == (drive ? 3u : 8u));
        assert(call(&c, "NtQueryVolumeInformationFile", 5, handle, 0x15010u, 0x16000u, 24u, 3u) == 0);
        assert(ld64(&c, 0x16000) > 0 && ld(&c, 0x16014, 4) == 512);
        const char *mask = "mASK.iNF";
        st(&c, 0x15400, (uint32_t)strlen(mask) * 2, 2); st(&c, 0x15404, 0x15500, 4);
        for (size_t i = 0; i < strlen(mask); ++i) st(&c, 0x15500 + (uint32_t)i * 2, mask[i], 2);
        assert(call(&c, "NtQueryDirectoryFile", 11, handle, 0u, 0u, 0u, 0x15010u, 0x16000u, 1024u, 3u, 0u, 0x15400u, 1u) == 0);
        assert(ld(&c, 0x1603c, 4) == 16 && ld(&c, 0x1605e, 2) == 'M');
        assert(call(&c, "NtQueryDirectoryFile", 11, handle, 0u, 0u, 0u, 0x15010u, 0x16000u, 1024u, 3u, 0u, 0u, 0u) == 0x80000006u);
        assert(call(&c, "NtClose", 1, handle) == 0);
        if (drive) assert(call(&c, "NtOpenFile", 6, 0x15000u, 0x40000000u, 0x15100u, 0x15010u, 1u, 0u) == 0xc0000022u);
    }
    assert(win32_set_current_directory(&c, "D:\\"));
    assert(!strcmp(g_current_dir, "D:\\"));
    assert(win32_resolve_path("mASK.iNF", host_path, sizeof host_path));
    assert(!PATH_CMP(host_path, actual_path));
    assert(!unlink(actual_path));
    assert(!rmdir(root));
    free(c.mem);
    puts("NT: critical sections, drive enumeration, path mapping, and read-only media passed");
}
