/* Minimal guest thread creation and lifetime (NtCreateThreadEx et al). */
#define _GNU_SOURCE
#include "ntdll.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern uint32_t win32_spawn_guest_thread(Ctx *parent, uint32_t start, uint32_t param,
        uint32_t teb, uint32_t stack_top, uint32_t stack_limit, uint32_t thread_id);

static uint32_t g_next_thread_id = 2;

static int range(Ctx *c, uint32_t p, uint32_t n) {
    return p >= LOW && p <= c->memsz && n <= c->memsz - p;
}

static uint32_t api_NtCreateThreadEx(Ctx *c) {
    uint32_t h_out = ARG(0), start = ARG(4), param = ARG(5), attr_list = ARG(10);
    if (!range(c, h_out, 4) || !start) return STATUS_INVALID_PARAMETER;
    uint32_t tid = __sync_fetch_and_add(&g_next_thread_id, 1);
    uint32_t teb = win32_guest_alloc(c, 0x1000);
    if (!teb) return STATUS_NO_MEMORY;
    if (range(c, c->fs, 0x1000)) memcpy(c->mem + teb, c->mem + c->fs, 0x1000);
    else memset(c->mem + teb, 0, 0x1000);
    uint32_t stack_size = ARG(9) ? ARG(9) : (ARG(8) ? ARG(8) : 0x40000u);
    if (stack_size < 0x4000u) stack_size = 0x4000u;
    if (stack_size > 0x400000u) stack_size = 0x400000u;
    uint32_t stack = win32_guest_alloc(c, stack_size + 0x1000u);
    if (!stack) return STATUS_NO_MEMORY;
    uint32_t stack_limit = (stack + 0xfffu) & ~0xfffu;
    uint32_t stack_top = (stack + stack_size) & ~0xfffu;
    uint32_t pid = range(c, c->fs, 0x1000) ? ld(c, c->fs + 0x20, 4) : 0;
    if (!pid) pid = (uint32_t)getpid();
    st(c, teb + 0x04, stack_top, 4);
    st(c, teb + 0x08, stack_limit, 4);
    st(c, teb + 0x18, teb, 4);
    st(c, teb + 0x20, pid, 4);
    st(c, teb + 0x24, tid, 4);
    st(c, teb + 0x30, PEB_ADDR, 4);
    if (attr_list && range(c, attr_list, 4)) {
        uint32_t total = ld(c, attr_list, 4);
        if (total > 0x1000) total = 0x1000;
        for (uint32_t off = 4; off + 16 <= total; off += 16) {
            uint32_t attr = ld(c, attr_list + off, 4);
            uint32_t value = ld(c, attr_list + off + 8, 4);
            if (!attr) break;
            if (attr == 0x10003u && range(c, value, 8)) {
                st(c, value, pid, 4);
                st(c, value + 4, tid, 4);
            } else if (attr == 0x10004u && range(c, value, 4)) {
                st(c, value, teb, 4);
            }
        }
    }
    uint32_t handle = win32_spawn_guest_thread(c, start, param, teb, stack_top, stack_limit, tid);
    if (!handle) return STATUS_NO_MEMORY;
    st(c, h_out, handle, 4);
    return STATUS_SUCCESS;
}

static uint32_t api_NtResumeThread(Ctx *c) {
    uint32_t out = ARG(1);
    if (out && range(c, out, 4)) st(c, out, 0u, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_NtSuspendThread(Ctx *c) {
    uint32_t out = ARG(1);
    if (out && range(c, out, 4)) st(c, out, 0u, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_NtTerminateThread(Ctx *c) { (void)c; return STATUS_SUCCESS; }
static uint32_t api_NtSetInformationThread(Ctx *c) { (void)c; return STATUS_SUCCESS; }
static uint32_t api_RtlExitUserThread(Ctx *c) {
    c->exit_code = (int32_t)ARG(0);
    c->exited = 1;
    c->halt = 1;
    c->why = "RtlExitUserThread";
    return STATUS_SUCCESS;
}

/* Fiber-local storage. Each flatlift guest thread runs on its own host thread,
 * so the host thread's TLS holds the per-thread FLS slot values. */
#define FLS_MAX_SLOTS 128
static uint32_t g_fls_callback[FLS_MAX_SLOTS];
static uint8_t  g_fls_used[FLS_MAX_SLOTS];
static _Thread_local uint32_t g_fls_values[FLS_MAX_SLOTS];

static uint32_t api_RtlFlsAlloc(Ctx *c) {
    uint32_t out = ARG(1);
    if (!range(c, out, 4)) return STATUS_INVALID_PARAMETER;
    for (uint32_t i = 0; i < FLS_MAX_SLOTS; ++i) {
        if (!g_fls_used[i]) {
            g_fls_used[i] = 1;
            g_fls_callback[i] = ARG(0);
            g_fls_values[i] = 0;
            st(c, out, i, 4);
            return STATUS_SUCCESS;
        }
    }
    return STATUS_NO_MEMORY;
}
static uint32_t api_RtlFlsFree(Ctx *c) {
    uint32_t index = ARG(0);
    if (index >= FLS_MAX_SLOTS || !g_fls_used[index]) return STATUS_INVALID_PARAMETER;
    g_fls_used[index] = 0;
    g_fls_callback[index] = 0;
    g_fls_values[index] = 0;
    return STATUS_SUCCESS;
}
static uint32_t api_RtlFlsGetValue(Ctx *c) {
    uint32_t index = ARG(0), out = ARG(1);
    if (index >= FLS_MAX_SLOTS || !range(c, out, 4)) return STATUS_INVALID_PARAMETER;
    st(c, out, g_fls_values[index], 4);
    return STATUS_SUCCESS;
}
static uint32_t api_RtlFlsSetValue(Ctx *c) {
    uint32_t index = ARG(0);
    if (index >= FLS_MAX_SLOTS) return STATUS_INVALID_PARAMETER;
    g_fls_values[index] = ARG(1);
    return STATUS_SUCCESS;
}

const ApiDef ntdll_thread_apis[] = {
    {"ntdll.dll", "RtlFlsAlloc", 2, api_RtlFlsAlloc},
    {"ntdll.dll", "RtlFlsFree", 1, api_RtlFlsFree},
    {"ntdll.dll", "RtlFlsGetValue", 2, api_RtlFlsGetValue},
    {"ntdll.dll", "RtlFlsSetValue", 2, api_RtlFlsSetValue},
    {"ntdll.dll", "NtCreateThreadEx", 11, api_NtCreateThreadEx},
    {"ntdll.dll", "NtResumeThread", 2, api_NtResumeThread},
    {"ntdll.dll", "NtSuspendThread", 2, api_NtSuspendThread},
    {"ntdll.dll", "NtTerminateThread", 2, api_NtTerminateThread},
    {"ntdll.dll", "NtSetInformationThread", 4, api_NtSetInformationThread},
    {"ntdll.dll", "RtlExitUserThread", 1, api_RtlExitUserThread},
};
const size_t ntdll_thread_api_count = sizeof(ntdll_thread_apis) / sizeof(ntdll_thread_apis[0]);
