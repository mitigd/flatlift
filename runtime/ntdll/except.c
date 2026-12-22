/* ntdll/except.c: RtlUnwind. flatlift dispatches no exceptions, so this is the
 * unwinding half alone, as msvcrt's longjmp and frame handlers use it: call each
 * handler on the TEB's SEH chain (fs:[0]) with EH_UNWINDING until the target frame,
 * then make that frame the head of the chain. On return EAX holds the value given,
 * as on Windows. */
#include "ntdll.h"
#include <string.h>

#define STATUS_UNWIND 0xc0000027u
#define EH_UNWINDING 0x2u
#define EH_EXIT_UNWIND 0x4u
#define CHAIN_END 0xffffffffu
#define CONTEXT_SIZE 0x2ccu

static int valid(Ctx *c, uint32_t p, uint32_t n) { return p >= LOW && p <= c->memsz && n <= c->memsz - p; }

/* VOID RtlUnwind(PVOID frame, PVOID target_ip, PEXCEPTION_RECORD, PVOID return_value) */
static uint32_t api_RtlUnwind(Ctx *c) {
    uint32_t frame = ARG(0), record = ARG(2), value = ARG(3);
    if (!valid(c, c->fs, 4)) return value;
    if (!valid(c, record, 0x50)) {
        record = win32_guest_alloc(c, 0x50);
        if (!record) return value;
        memset(c->mem + record, 0, 0x50);
        st(c, record, STATUS_UNWIND, 4);
    }
    st(c, record + 4, ld(c, record + 4, 4) | EH_UNWINDING | (frame ? 0 : EH_EXIT_UNWIND), 4);
    uint32_t context = win32_guest_alloc(c, CONTEXT_SIZE);
    uint32_t dispatcher = win32_guest_alloc(c, 4);
    if (context) memset(c->mem + context, 0, CONTEXT_SIZE);

    uint32_t cur = ld(c, c->fs, 4);
    while (cur != CHAIN_END && cur != frame && valid(c, cur, 8)) {
        uint32_t next = ld(c, cur, 4), handler = ld(c, cur + 4, 4);
        if (handler) {
            uint32_t args[] = {record, cur, context, dispatcher};
            win32_invoke_guest(c, handler, args, 4);
            if (c->halt || c->exited) return value;
        }
        st(c, c->fs, next, 4); /* this frame is unwound */
        cur = next;
    }
    return value;
}

const ApiDef ntdll_except_apis[] = {
    {"ntdll.dll", "RtlUnwind", 4, api_RtlUnwind},
};
const size_t ntdll_except_api_count = sizeof(ntdll_except_apis) / sizeof(ntdll_except_apis[0]);
