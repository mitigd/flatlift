/* kernel32/proc.c: process, module, env, cmdline, DLL loading, TLS, sync. */
#define _GNU_SOURCE
#include "../win32.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static uint32_t g_tls_slots[64];
static uint32_t g_tls_next = 0;

static uint32_t api_GetVersion(Ctx *c) { (void)c; return 0x0a280105u; }
static uint32_t api_GetVersionExA(Ctx *c) {
    uint32_t p = ARG(0);
    if (p >= LOW && p + 148 <= c->memsz) {
        st(c, p + 4, 5, 4); st(c, p + 8, 1, 4); st(c, p + 12, 2600, 4); st(c, p + 16, 2, 4);
        c->mem[p + 20] = 0;
    }
    return 1;
}
static uint32_t api_GetModuleHandleA(Ctx *c) { return ARG(0) ? 0u : g_image_base; }
static uint32_t api_GetModuleFileNameA(Ctx *c) {
    uint32_t dst = ARG(1), cap = ARG(2);
    const char *src = (const char *)(c->mem + g_exepath_va);
    size_t n = strlen(src);
    if (cap == 0 || dst < LOW || dst + cap > c->memsz) return 0;
    if (n >= cap) n = cap - 1;
    memcpy(c->mem + dst, src, n);
    c->mem[dst + n] = 0;
    return (uint32_t)n;
}
static uint32_t api_GetModuleFileNameW(Ctx *c) {
    uint32_t dst = ARG(1), cap = ARG(2);
    const char *src = (const char *)(c->mem + g_exepath_va);
    size_t n = strlen(src);
    if (cap == 0 || dst < LOW || dst + cap * 2 > c->memsz) return 0;
    if (n >= cap) n = cap - 1;
    for (size_t i = 0; i < n; ++i) st(c, dst + (uint32_t)(i * 2), (uint8_t)src[i], 2);
    st(c, dst + (uint32_t)(n * 2), 0u, 2);
    return (uint32_t)n;
}
static uint32_t api_GetCommandLineA(Ctx *c)        { (void)c; return g_cmdline_va; }
static uint32_t api_GetCommandLineW(Ctx *c)        { (void)c; return g_cmdlinew_va; }
static uint32_t api_GetEnvironmentStrings(Ctx *c)  { (void)c; return g_env_va; }
static uint32_t api_GetEnvironmentStringsW(Ctx *c) { (void)c; return g_envw_va; }
static uint32_t api_GetStartupInfoA(Ctx *c) {
    uint32_t p = ARG(0);
    if (p >= LOW && p + 68 <= c->memsz) { memset(c->mem + p, 0, 68); st(c, p, 68, 4); }
    return 0;
}
static uint32_t api_TlsAlloc(Ctx *c)            { (void)c; return g_tls_next < 64 ? g_tls_next++ : 0xffffffffu; }
static uint32_t api_TlsGetValue(Ctx *c)         { uint32_t i = ARG(0); return i < 64 ? g_tls_slots[i] : 0; }
static uint32_t api_TlsSetValue(Ctx *c)         { uint32_t i = ARG(0); if (i < 64) { g_tls_slots[i] = ARG(1); return 1; } return 0; }
static uint32_t api_GetCurrentProcessId(Ctx *c) { (void)c; return (uint32_t)getpid(); }
static uint32_t api_GetCurrentProcess(Ctx *c)   { (void)c; return 0xffffffffu; }
static uint32_t api_GetLastError(Ctx *c)        { (void)c; return g_last_err; }
static uint32_t api_SetLastError(Ctx *c)        { g_last_err = ARG(0); return 0; }
static uint32_t api_ExitProcess(Ctx *c) {
    c->exit_code = (int32_t)ARG(0); c->exited = 1; c->halt = 1; c->why = "ExitProcess";
    return 0;
}
static uint32_t api_LoadLibraryA(Ctx *c) {
    uint32_t p = ARG(0);
    const char *name = (p >= LOW && p < c->memsz) ? (const char *)(c->mem + p) : "?";
    fprintf(stderr, "[win32] LoadLibraryA(\"%s\")\n", name);
    for (uint32_t i = 0; i < rn_image_count; ++i) {
        if (!strcasecmp(rn_images[i].name, name)) return rn_images[i].base;
    }
    return 0x70000000u;
}
static uint32_t api_GetProcAddress(Ctx *c) {
    uint32_t mod = ARG(0), p = ARG(1);
    const char *name = (p >= LOW && p < c->memsz) ? (const char *)(c->mem + p) : "#ord";
    fprintf(stderr, "[win32] GetProcAddress(0x%08x, \"%s\")\n", mod, name);
    return 0;
}
static uint32_t api_GetSystemInfo(Ctx *c) {
    uint32_t p = ARG(0);
    if (p >= LOW && p + 36 <= c->memsz) {
        memset(c->mem + p, 0, 36);
        st(c, p + 4, 4096u, 4); st(c, p + 8, 0x00010000u, 4); st(c, p + 12, 0x7ffeffffu, 4);
        st(c, p + 16, 1u, 4); st(c, p + 20, 1u, 4); st(c, p + 24, 586u, 4); st(c, p + 28, 65536u, 4);
    }
    return 0;
}
static uint32_t api_GetWindowsDirectoryA(Ctx *c) {
    uint32_t dst = ARG(0), cap = ARG(1);
    const char *s = "C:\\WINDOWS";
    size_t n = strlen(s);
    if (cap == 0 || dst < LOW || dst + cap > c->memsz) return (uint32_t)(n + 1);
    if (n >= cap) n = cap - 1;
    memcpy(c->mem + dst, s, n);
    c->mem[dst + n] = 0;
    return (uint32_t)n;
}

const ApiDef k32_proc_apis[] = {
    {"kernel32.dll", "GetVersion", 0, api_GetVersion},
    {"kernel32.dll", "GetVersionExA", 1, api_GetVersionExA},
    {"kernel32.dll", "GetModuleHandleA", 1, api_GetModuleHandleA},
    {"kernel32.dll", "GetModuleFileNameA", 3, api_GetModuleFileNameA},
    {"kernel32.dll", "GetModuleFileNameW", 3, api_GetModuleFileNameW},
    {"kernel32.dll", "GetCommandLineA", 0, api_GetCommandLineA},
    {"kernel32.dll", "GetCommandLineW", 0, api_GetCommandLineW},
    {"kernel32.dll", "GetEnvironmentStrings", 0, api_GetEnvironmentStrings},
    {"kernel32.dll", "GetEnvironmentStringsA", 0, api_GetEnvironmentStrings},
    {"kernel32.dll", "GetEnvironmentStringsW", 0, api_GetEnvironmentStringsW},
    {"kernel32.dll", "FreeEnvironmentStringsA", 1, win32_noop1},
    {"kernel32.dll", "FreeEnvironmentStringsW", 1, win32_noop1},
    {"kernel32.dll", "GetStartupInfoA", 1, api_GetStartupInfoA},
    {"kernel32.dll", "TlsAlloc", 0, api_TlsAlloc},
    {"kernel32.dll", "TlsGetValue", 1, api_TlsGetValue},
    {"kernel32.dll", "TlsSetValue", 2, api_TlsSetValue},
    {"kernel32.dll", "TlsFree", 1, win32_noop1},
    {"kernel32.dll", "InitializeCriticalSection", 1, win32_noop0},
    {"kernel32.dll", "EnterCriticalSection", 1, win32_noop0},
    {"kernel32.dll", "LeaveCriticalSection", 1, win32_noop0},
    {"kernel32.dll", "DeleteCriticalSection", 1, win32_noop0},
    {"kernel32.dll", "SetUnhandledExceptionFilter", 1, win32_noop0},
    {"kernel32.dll", "GetCurrentThreadId", 0, win32_noop1},
    {"kernel32.dll", "GetCurrentThread", 0, win32_noop1},
    {"kernel32.dll", "GetCurrentProcessId", 0, api_GetCurrentProcessId},
    {"kernel32.dll", "GetCurrentProcess", 0, api_GetCurrentProcess},
    {"kernel32.dll", "GetLastError", 0, api_GetLastError},
    {"kernel32.dll", "SetLastError", 1, api_SetLastError},
    {"kernel32.dll", "ExitProcess", 1, api_ExitProcess},
    {"kernel32.dll", "LoadLibraryA", 1, api_LoadLibraryA},
    {"kernel32.dll", "GetProcAddress", 2, api_GetProcAddress},
    {"kernel32.dll", "FreeLibrary", 1, win32_noop1},
    {"kernel32.dll", "GetSystemInfo", 1, api_GetSystemInfo},
    {"kernel32.dll", "GetWindowsDirectoryA", 2, api_GetWindowsDirectoryA},
    {"kernel32.dll", "GetSystemDirectoryA", 2, api_GetWindowsDirectoryA},
    {"kernel32.dll", "DisableThreadLibraryCalls", 1, win32_noop1},
    {"kernel32.dll", "SetEnvironmentVariableA", 2, win32_noop1},
    {"kernel32.dll", "GetEnvironmentVariableA", 3, win32_noop0},
    {"kernel32.dll", "SetErrorMode", 1, win32_noop0},
    {"kernel32.dll", "FlushInstructionCache", 3, win32_noop1},
    {"kernel32.dll", "CreateMutexA", 3, win32_noop1},
    {"kernel32.dll", "CreateEventA", 4, win32_noop1},
    {"kernel32.dll", "OutputDebugStringA", 1, win32_noop0},
    {"kernel32.dll", "GetThreadPriority", 1, win32_noop0},
    {"kernel32.dll", "SetThreadPriority", 2, win32_noop1},
    {"kernel32.dll", "SetConsoleCtrlHandler", 2, win32_noop1},
    {"kernel32.dll", "Sleep", 1, win32_noop0},
    {"kernel32.dll", "InterlockedIncrement", 1, win32_noop1},
    {"kernel32.dll", "InterlockedDecrement", 1, win32_noop0},
};
const size_t k32_proc_api_count = sizeof(k32_proc_apis) / sizeof(k32_proc_apis[0]);
