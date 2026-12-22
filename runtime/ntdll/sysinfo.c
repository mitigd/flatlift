/* The basic memory/CPU description of the 32-bit guest machine. */
#define _DEFAULT_SOURCE
#include "ntdll.h"
#ifdef _WIN32
#include "host/host_platform.h"
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

static uint32_t physical_pages(Ctx *c) {
#ifdef _WIN32
    long host_pages = (long)fl_host_phys_pages();
#else
    long host_pages = sysconf(_SC_PHYS_PAGES);
#endif
    uint32_t pages = c->memsz / 4096;
    if (host_pages > 0 && (unsigned long)host_pages < pages) pages = (uint32_t)host_pages;
    return pages;
}

/* The native renderer shares this process, so RSS is a conservative estimate
 * of the guest working set. Bound it by the memory exposed to the guest. */
static uint32_t working_set_pages(Ctx *c) {
    uint32_t pages = physical_pages(c);
#ifdef _WIN32
    uint64_t used = fl_host_peak_rss_pages();
#else
    struct rusage usage;
    if (getrusage(RUSAGE_SELF, &usage) != 0) return 0;
    uint64_t used = ((uint64_t)usage.ru_maxrss + 3) / 4; /* Linux: KiB -> 4 KiB pages */
#endif
    return used < pages ? (uint32_t)used : pages;
}

static uint32_t api_NtQuerySystemInformation(Ctx *c) {
    uint32_t cls = ARG(0), out = ARG(1), size = ARG(2), result = ARG(3);
    uint32_t needed = cls == 0 ? 44 : cls == 1 ? 12 : cls == 2 ? 312 : 0;
    if (!needed) return STATUS_NOT_IMPLEMENTED;
    if (result >= LOW && result <= c->memsz - 4) st(c, result, needed, 4);
    if (size < needed) return 0xc0000004u; /* STATUS_INFO_LENGTH_MISMATCH */
    if (out < LOW || out > c->memsz || needed > c->memsz - out) return STATUS_INVALID_PARAMETER;
    memset(c->mem + out, 0, needed);
    if (cls == 0) {
        uint32_t pages = physical_pages(c);
        st(c, out + 4, 156250, 4); st(c, out + 8, 4096, 4);
        st(c, out + 12, pages, 4); st(c, out + 16, 1, 4); st(c, out + 20, pages - 1, 4);
        st(c, out + 24, 65536, 4); st(c, out + 28, LOW, 4);
        st(c, out + 32, c->memsz - 65537, 4);
        st(c, out + 36, 1, 4); st(c, out + 40, 1, 1); /* one virtual CPU */
    } else if (cls == 1) {
        st(c, out, 0, 2); /* PROCESSOR_ARCHITECTURE_INTEL */
        st(c, out + 2, 6, 2); st(c, out + 4, 0x0801, 2); /* matches rn_cpuid */
        st(c, out + 6, 1, 2);
    } else {
        /* SYSTEM_PERFORMANCE_INFORMATION: memory counts are in pages. */
        uint32_t pages = physical_pages(c), used = working_set_pages(c);
        uint32_t available = pages - used;
#ifdef _WIN32
        long host_available = (long)fl_host_avail_pages();
#else
        long host_available = sysconf(_SC_AVPHYS_PAGES);
#endif
        if (host_available >= 0 && (unsigned long)host_available < available)
            available = (uint32_t)host_available;
        st(c, out + 44, available, 4);
        st(c, out + 48, used, 4);
        st(c, out + 52, pages, 4);
        st(c, out + 56, used, 4);
    }
    return STATUS_SUCCESS;
}

static uint32_t api_NtQueryInformationProcess(Ctx *c) {
    uint32_t process = ARG(0), cls = ARG(1), out = ARG(2), size = ARG(3), result = ARG(4);
    if (cls != 3) return STATUS_NOT_IMPLEMENTED; /* ProcessVmCounters */
    if (process != ~0u) return 0xc0000008u; /* current-process pseudo handle only */
    uint32_t needed = size == 44 ? 44 : 48; /* VM_COUNTERS or VM_COUNTERS_EX, PE32 */
    if (result >= LOW && result <= c->memsz - 4) st(c, result, needed, 4);
    if (size < needed) return 0xc0000004u;
    if (out < LOW || out > c->memsz || needed > c->memsz - out) return STATUS_INVALID_PARAMETER;
    memset(c->mem + out, 0, needed);
    uint32_t used = working_set_pages(c) * 4096;
    st(c, out, c->memsz, 4);     /* PeakVirtualSize */
    st(c, out + 4, c->memsz, 4); /* VirtualSize: the reserved guest mapping */
    st(c, out + 12, used, 4);    /* PeakWorkingSetSize */
    st(c, out + 16, used, 4);    /* WorkingSetSize */
    st(c, out + 36, used, 4);    /* PagefileUsage */
    st(c, out + 40, used, 4);    /* PeakPagefileUsage */
    if (needed == 48) st(c, out + 44, used, 4); /* PrivateUsage */
    return STATUS_SUCCESS;
}
const ApiDef ntdll_sysinfo_apis[] = {
    {"ntdll.dll", "NtQuerySystemInformation", 4, api_NtQuerySystemInformation},
    {"ntdll.dll", "RtlGetNativeSystemInformation", 4, api_NtQuerySystemInformation},
    {"ntdll.dll", "NtQueryInformationProcess", 5, api_NtQueryInformationProcess},
};
const size_t ntdll_sysinfo_api_count = sizeof ntdll_sysinfo_apis / sizeof ntdll_sysinfo_apis[0];
