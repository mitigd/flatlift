/* kernel32/time.c: clocks, local/system time, timezone, INI profile helpers. */
#define _GNU_SOURCE
#include "../win32.h"
#include <string.h>
#include <time.h>

static uint32_t api_QueryPerformanceFrequency(Ctx *c) {
    uint32_t p = ARG(0);
    if (p >= LOW && p + 8 <= c->memsz) st64(c, p, 1000000ull);
    return 1;
}
static uint32_t api_QueryPerformanceCounter(Ctx *c) {
    uint32_t p = ARG(0);
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (p >= LOW && p + 8 <= c->memsz) st64(c, p, (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000));
    return 1;
}
static uint32_t api_GetLocalTime(Ctx *c) {
    uint32_t p = ARG(0);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (p >= LOW && p + 16 <= c->memsz) {
        st(c, p + 0, (uint32_t)(tm.tm_year + 1900), 2); st(c, p + 2, (uint32_t)(tm.tm_mon + 1), 2);
        st(c, p + 4, (uint32_t)tm.tm_wday, 2);          st(c, p + 6, (uint32_t)tm.tm_mday, 2);
        st(c, p + 8, (uint32_t)tm.tm_hour, 2);          st(c, p + 10, (uint32_t)tm.tm_min, 2);
        st(c, p + 12, (uint32_t)tm.tm_sec, 2);          st(c, p + 14, 0u, 2);
    }
    return 0;
}
static uint32_t api_GetTimeZoneInformation(Ctx *c) {
    uint32_t p = ARG(0);
    if (p >= LOW && p + 172 <= c->memsz) memset(c->mem + p, 0, 172);
    return 0;
}
static uint32_t api_GetPrivateProfileIntA(Ctx *c) { return ARG(2); }
static uint32_t api_GetPrivateProfileStringA(Ctx *c) {
    uint32_t def = ARG(2), dst = ARG(3), cap = ARG(4);
    if (cap == 0 || dst < LOW || dst + cap > c->memsz) return 0;
    const char *s = (def >= LOW && def < c->memsz) ? (const char *)(c->mem + def) : "";
    size_t n = strlen(s);
    if (n >= cap) n = cap - 1;
    memcpy(c->mem + dst, s, n);
    c->mem[dst + n] = 0;
    return (uint32_t)n;
}

const ApiDef k32_time_apis[] = {
    {"kernel32.dll", "GetTickCount", 0, win32_tick_ms},
    {"kernel32.dll", "QueryPerformanceFrequency", 1, api_QueryPerformanceFrequency},
    {"kernel32.dll", "QueryPerformanceCounter", 1, api_QueryPerformanceCounter},
    {"kernel32.dll", "GetLocalTime", 1, api_GetLocalTime},
    {"kernel32.dll", "GetSystemTime", 1, api_GetLocalTime},
    {"kernel32.dll", "GetTimeZoneInformation", 1, api_GetTimeZoneInformation},
    {"kernel32.dll", "GetPrivateProfileIntA", 4, api_GetPrivateProfileIntA},
    {"kernel32.dll", "GetPrivateProfileStringA", 6, api_GetPrivateProfileStringA},
    {"kernel32.dll", "WritePrivateProfileStringA", 4, win32_noop1},
};
const size_t k32_time_api_count = sizeof(k32_time_apis) / sizeof(k32_time_apis[0]);
