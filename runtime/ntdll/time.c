/* ntdll/time.c: NtQuerySystemTime, NtQueryPerformanceCounter. */
#define _GNU_SOURCE
#include "ntdll.h"
#include <time.h>

static uint32_t api_NtQuerySystemTime(Ctx *c) {
    uint32_t p = ARG(0);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    /* Windows FILETIME: 100ns ticks since 1601-01-01 */
    uint64_t ft = ((uint64_t)ts.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)(ts.tv_nsec / 100);
    if (p >= LOW && p + 8 <= c->memsz) st64(c, p, ft);
    return STATUS_SUCCESS;
}

/* The performance counter ticks in microseconds (frequency 1 MHz) everywhere. */
static uint64_t perf_counter(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000);
}

/* BOOLEAN RtlQueryPerformanceCounter(LARGE_INTEGER *) / RtlQueryPerformanceFrequency(LARGE_INTEGER *). */
static uint32_t api_RtlQueryPerformanceCounter(Ctx *c) {
    uint32_t p = ARG(0);
    if (p < LOW || p + 8 > c->memsz) return 0;
    st64(c, p, perf_counter());
    return 1;
}
static uint32_t api_RtlQueryPerformanceFrequency(Ctx *c) {
    uint32_t p = ARG(0);
    if (p < LOW || p + 8 > c->memsz) return 0;
    st64(c, p, 1000000ull);
    return 1;
}

static uint32_t api_NtQueryPerformanceCounter(Ctx *c) {
    uint32_t ctr = ARG(0), freq = ARG(1);
    uint64_t us = perf_counter();
    if (ctr  >= LOW && ctr  + 8 <= c->memsz) st64(c, ctr, us);
    if (freq >= LOW && freq + 8 <= c->memsz) st64(c, freq, 1000000ull);
    return STATUS_SUCCESS;
}

static uint32_t api_RtlSystemTimeToLocalTime(Ctx *c) {
    uint32_t src = ARG(0), dst = ARG(1);
    if (src < LOW || dst < LOW || src + 8 > c->memsz || dst + 8 > c->memsz) return STATUS_INVALID_PARAMETER;
    uint64_t ft = ld64(c, src);
    int64_t secs = (int64_t)((ft / 10000000ull) - 11644473600ull);
    time_t t = (time_t)secs;
    struct tm lt;
    localtime_r(&t, &lt);
#ifdef _WIN32
    /* No tm_gmtoff: local minus UTC, both read back as UTC. */
    struct tm ut;
    gmtime_r(&t, &ut);
    ut.tm_isdst = lt.tm_isdst;
    int64_t offset = (int64_t)(t - mktime(&ut));
#else
    int64_t offset = (int64_t)lt.tm_gmtoff;
#endif
    if (offset < -14 * 3600) offset = 0;
    if (offset > 14 * 3600) offset = 0;
    uint64_t out = (uint64_t)((int64_t)ft + offset * 10000000ll);
    st64(c, dst, out);
    return STATUS_SUCCESS;
}

static uint32_t api_RtlTimeToTimeFields(Ctx *c) {
    uint32_t tp = ARG(0), fp = ARG(1);
    if (tp < LOW || fp < LOW || fp + 16 > c->memsz) return 0;
    uint64_t ft = ld64(c, tp);
    time_t sec = (ft > 116444736000000000ull) ? (time_t)((ft - 116444736000000000ull) / 10000000ull) : 0;
    struct tm tm;
    gmtime_r(&sec, &tm);
    st(c, fp + 0,  (uint32_t)(tm.tm_year + 1900), 2);
    st(c, fp + 2,  (uint32_t)(tm.tm_mon + 1), 2);
    st(c, fp + 4,  (uint32_t)tm.tm_mday, 2);
    st(c, fp + 6,  (uint32_t)tm.tm_hour, 2);
    st(c, fp + 8,  (uint32_t)tm.tm_min, 2);
    st(c, fp + 10, (uint32_t)tm.tm_sec, 2);
    st(c, fp + 12, (uint32_t)((ft / 10000ull) % 1000ull), 2);
    st(c, fp + 14, (uint32_t)tm.tm_wday, 2);
    return 0;
}

/* BOOLEAN RtlTimeToSecondsSince1970(const LARGE_INTEGER *, ULONG *): FALSE outside 1970..2106. */
static uint32_t api_RtlTimeToSecondsSince1970(Ctx *c) {
    uint32_t t = ARG(0), out = ARG(1);
    if (t < LOW || t + 8 > c->memsz || out < LOW || out + 4 > c->memsz) return 0;
    uint64_t ft = ld64(c, t), base = 11644473600ull * 10000000ull;
    if (ft < base) return 0;
    uint64_t secs = (ft - base) / 10000000ull;
    if (secs > 0xffffffffull) return 0;
    st(c, out, (uint32_t)secs, 4);
    return 1;
}

const ApiDef ntdll_time_apis[] = {
    {"ntdll.dll", "RtlTimeToSecondsSince1970", 2, api_RtlTimeToSecondsSince1970},
    {"ntdll.dll", "NtQuerySystemTime", 1, api_NtQuerySystemTime},
    {"ntdll.dll", "NtQueryPerformanceCounter", 2, api_NtQueryPerformanceCounter},
    {"ntdll.dll", "RtlQueryPerformanceCounter", 1, api_RtlQueryPerformanceCounter},
    {"ntdll.dll", "RtlQueryPerformanceFrequency", 1, api_RtlQueryPerformanceFrequency},
    {"ntdll.dll", "RtlTimeToTimeFields", 2, api_RtlTimeToTimeFields},
    {"ntdll.dll", "RtlSystemTimeToLocalTime", 2, api_RtlSystemTimeToLocalTime},
};
const size_t ntdll_time_api_count = sizeof(ntdll_time_apis) / sizeof(ntdll_time_apis[0]);
