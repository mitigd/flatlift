/* fl_override.h: what port override code (.c files under overrides/<image>/<concern>/) builds on.
 *
 * A guest override `void ovr_<image>_<target>(Ctx *c)` is entered exactly as the
 * lifted function would be: ESP points at the return address, the arguments are
 * above it, registers hold what the caller left. It must leave the Ctx as the
 * function's own `ret` would, so either
 *   - run the original in its place:  orig_<image>_<target>(c);   (it returns for you)
 *   - or return itself:               fl_return(c, eax, stdcall_args);
 * Work before or after orig_ makes a pre/post hook. Callee-saved registers
 * (EBX ESI EDI EBP) must come back unchanged, as for any x86 function.
 *
 * A host override `uint32_t ovr_<dll>_<name>(Ctx *c)` supplies an export of a DLL
 * that is not lifted. It is a runtime API: read arguments with ARG(n), return EAX;
 * the runtime pops the stdcall arguments named in overrides.txt.
 */
#pragma once
#include "rt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Tell the host window loop that a port override owns Vulkan presentation,
 * so the desktop compositor must not overwrite its frames. */
void fl_native_presenter_set_active(int active);

/* Argument n (0-based) of the call being served. */
#define FL_ARG(c, n) ld((c), (c)->r[ESP] + 4u + 4u * (uint32_t)(n), 4)
#ifndef ARG
#define ARG(n) FL_ARG(c, n)
#endif

/* _vsnprintf (wide: _vsnwprintf) on guest memory, as the CRT's: buf, count (in
 * characters), fmt and the va_list are guest addresses. Returns the length when it
 * fits with its terminator, count when it fits exactly, -1 when truncated. */
int fl_guest_vsnprintf(Ctx *c, uint32_t buf, uint32_t count, uint32_t fmt, uint32_t va, int wide);

/* Return from a guest override like `ret 4*stdcall_args` (0 for cdecl). */
static inline void fl_return(Ctx *c, uint32_t eax, unsigned stdcall_args) {
    c->ret = ld(c, c->r[ESP], 4);
    c->r[ESP] += 4u + 4u * stdcall_args;
    c->r[EAX] = eax;
}

/* Call guest code with fresh arguments, pushed right to left; works for cdecl and
 * stdcall (ESP is restored either way). Returns EAX. Check c->halt afterwards when
 * the callee may stop the guest. fl_call takes a lifted function (orig_* or f_*),
 * fl_call_at a guest address (a function pointer read from guest memory). */
static inline void fl_push_frame(Ctx *c, unsigned n, const uint32_t *args) {
    for (unsigned i = n; i-- > 0;) { c->r[ESP] -= 4; st(c, c->r[ESP], args[i], 4); }
    c->r[ESP] -= 4; st(c, c->r[ESP], 0u, 4); /* return address: back to the host */
}
static inline uint32_t fl_call(Ctx *c, void (*fn)(Ctx *), unsigned n, const uint32_t *args) {
    const uint32_t esp = c->r[ESP];
    fl_push_frame(c, n, args);
    fn(c);
    c->r[ESP] = esp;
    return c->r[EAX];
}
static inline uint32_t fl_call_at(Ctx *c, uint32_t target, unsigned n, const uint32_t *args) {
    const uint32_t esp = c->r[ESP];
    fl_push_frame(c, n, args);
    rn_call(c, target);
    c->r[ESP] = esp;
    return c->r[EAX];
}

#ifdef __cplusplus
}
#endif
