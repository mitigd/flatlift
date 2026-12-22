/* C++ view of the calling guest for host DLLs written in C++ (user32, gdi32).
 * The API thunk in api.hpp selects the calling Ctx for the duration of a call;
 * nested guest callbacks keep the selection consistent. */
#pragma once
extern "C" {
#include "win32.h"
}
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include <stdexcept>

namespace guest {

Ctx *ctx();
bool on_other_thread();

class Scope {
public:
    explicit Scope(Ctx *c);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
private:
    Ctx *previous_;
};

inline bool valid(uint32_t a, size_t n = 1) {
    Ctx *c = ctx();
    return a >= LOW && a <= c->memsz && n <= c->memsz - a;
}
/* Host pointer to guest bytes, or nullptr when [a, a+n) is not mapped. */
inline uint8_t *ptr(uint32_t a, size_t n = 1) { return valid(a, n) ? ctx()->mem + a : nullptr; }
inline uint8_t *ptr(const void *a, size_t n = 1) { return ptr((uint32_t)(uintptr_t)a, n); }

inline uint32_t rd32(uint32_t a) { return valid(a, 4) ? ld(ctx(), a, 4) : 0; }
inline uint16_t rd16(uint32_t a) { return valid(a, 2) ? (uint16_t)ld(ctx(), a, 2) : 0; }
inline uint8_t  rd8(uint32_t a)  { return valid(a, 1) ? (uint8_t)ld(ctx(), a, 1) : 0; }
inline void wr32(uint32_t a, uint32_t v) { if (valid(a, 4)) st(ctx(), a, v, 4); }
inline void wr16(uint32_t a, uint16_t v) { if (valid(a, 2)) st(ctx(), a, v, 2); }
inline void wr8(uint32_t a, uint8_t v)   { if (valid(a, 1)) st(ctx(), a, v, 1); }
inline bool write(uint32_t a, const void *src, size_t n) {
    if (!valid(a, n)) return false;
    memcpy(ctx()->mem + a, src, n);
    return true;
}
inline bool read(uint32_t a, void *dst, size_t n) {
    if (!valid(a, n)) return false;
    memcpy(dst, ctx()->mem + a, n);
    return true;
}
inline uint32_t memsize() { return ctx()->memsz; }

/* Zeroed guest heap block; 0 when the heap is exhausted. */
inline uint32_t alloc(uint32_t size) { return win32_guest_alloc(ctx(), size); }

/* stdcall/cdecl guest callback (window procedures, enumerators, hooks). */
inline uint32_t call(uint32_t target, std::initializer_list<uint32_t> args) {
    if (on_other_thread()) throw std::logic_error("guest callback attempted on the host presentation thread");
    return win32_invoke_guest(ctx(), target, args.begin(), args.size());
}
inline uint32_t call(uint32_t target, const std::vector<uint32_t>& args) {
    if (on_other_thread()) throw std::logic_error("guest callback attempted on the host presentation thread");
    return win32_invoke_guest(ctx(), target, args.data(), args.size());
}

/* Calls an export of a lifted guest DLL (e.g. kernel32.dll!GlobalLock).
 * Halts the guest, after reporting it, when the required export is not loaded. */
uint32_t call_export(const char *dll, const char *name, std::initializer_list<uint32_t> args);

/* Guest strings. A pointer below 0x10000 is an atom or ordinal and reads as
 * "atom:N" (class names, resource names). Reading stops at NUL or unmapped
 * memory; the counted forms copy exactly len units. */
std::string read_string(const void *p);
std::string read_string(const void *p, uint32_t len);
std::wstring read_wstring(const void *p);
std::wstring read_wstring(const void *p, uint32_t len);
/* Writes at most capacity - 1 UTF-16 units plus NUL; returns the units written. */
uint32_t write_wstring(void *p, const std::wstring& value, uint32_t capacity);
/* Windows-1252 bytes to UTF-16 code units. */
std::wstring widen_ansi(const std::string& ansi);

/* Host path of a guest (DOS) path, as the file layer resolves it; empty if unresolvable. */
std::string host_path(const std::string& guestPath);

/* Thread last-error value (TEB.LastErrorValue), shared with lifted kernel32. */
void set_last_error(uint32_t error);
uint32_t last_error();

/* The calling guest thread, as the execution engine exposed it to
 * USER32. Each guest thread runs on its own
 * host thread; a host DLL call runs on the calling guest's thread. */

/* At an API call the thunk has not popped the frame: ESP points at the return
 * address, followed by the arguments. */
inline uint32_t stack_pointer() { return ctx()->r[ESP]; }
inline uint32_t return_address() { return rd32(ctx()->r[ESP]); }
/* Makes the current API call run again, with the same stack arguments, instead
 * of returning (the thunk re-executed the trapped call). Used by blocking calls
 * that poll, such as GetMessage. */
void defer_return();
/* Test-and-clear of defer_return, for host loops that call such an API. */
bool consume_deferred_return();
/* Waits up to ms milliseconds, or until wake_thread wakes this thread. */
void block_current_thread(uint32_t ms);
void yield_thread();
void wake_thread(uint32_t threadHandle);
void set_thread_suspended(uint32_t threadHandle, bool suspended);
void thread_checkpoint(Ctx *c);
void request_stop();
/* True on a host thread that is not running a guest (the presentation loop). */
bool on_other_thread();
uint32_t current_thread_handle();
bool thread_active(uint32_t threadId);
bool thread_status(uint32_t threadId, bool& exited, uint32_t& exitCode);
/* The engine could run other guest threads inline; flatlift's guest
 * threads run by themselves, so there is never anything to service. */
inline bool service_other_threads() { return false; }
/* The engine ran every guest thread on one vCPU, so resting a
 * spinning thread also stalled the others. Each flatlift guest thread is its
 * own host thread: resting one never holds another back. */
inline bool has_other_runnable_thread() { return false; }
/* Exported function of a loaded guest image (GetProcAddress semantics). */
uint32_t proc_address(uint32_t imageBase, const char *name);
/* Loaded-image metadata from flatlift's image table (no launcher module list). */
inline uint32_t image_base(uint32_t address) {
    const int i = win32_image_at(address);
    return i < 0 ? 0 : rn_images[i].base;
}
inline std::string image_path(const void *imageBase) {
    const uint32_t base = (uint32_t)(uintptr_t)imageBase;
    int i = win32_image_at(base);
    // GetModulePath falls back to the executable for NULL and for
    // an unknown module handle; only an exact module base counts as a handle.
    if (i < 0 || rn_images[i].base != base) i = win32_image_at(g_image_base);
    return i < 0 ? std::string() : std::string(rn_images[i].path);
}

/* Engine capabilities. A static recompile cannot run x86 generated at run
 * time, and an API returns to its caller only by returning, so trap-return
 * redirection and inline stubs are unavailable; USER32 has a path
 * for engines without them. */
inline bool supports_trap_return_redirect() { return false; }
inline bool supports_deferred_trap_return() { return true; }
inline uint32_t register_inline_stub(const char *, const char *, const std::vector<uint8_t>&, uint32_t) { return 0; }
inline bool redirect_current_trap_return(uint32_t) { return false; }
/* A guest-callable address for a host function taking nargs 32-bit arguments
 * (stdcall unless cdecl). */
uint32_t register_stub(const char *dll, const char *name, void *fn, unsigned nargs, bool cdecl = false);

} // namespace guest
