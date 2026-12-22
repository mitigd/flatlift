/* Native flatlift boundary for the ported DirectDraw interfaces. */
#pragma once
#include "../guest.hpp"
extern "C" {
#include "../win32.h"
}
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace DDraw {

template<typename R, typename... Args>
uint32_t bind(const char *dll, const char *name, R (*fn)(Args...), unsigned nargs = sizeof...(Args));

struct GuestFault {};
class Guest {
public:
    explicit Guest(Ctx *ctx) : ctx_(ctx) {}
    bool valid(uint32_t address, size_t size) const {
        return address >= LOW && address <= ctx_->memsz && size <= ctx_->memsz - address;
    }
    uint8_t *pointer(uint32_t address, size_t size) const {
        if (!valid(address, size)) throw GuestFault{};
        return ctx_->mem + address;
    }
    uint32_t read32(uint32_t address) const {
        uint32_t v; memcpy(&v, pointer(address, 4), 4); return v;
    }
    void write32(uint32_t address, uint32_t value) const {
        memcpy(pointer(address, 4), &value, 4);
    }
    void write(uint32_t address, const void *data, size_t size) const {
        memcpy(pointer(address, size), data, size);
    }
    uint32_t allocate(uint32_t size) const {
        uint32_t p = win32_guest_alloc(ctx_, size);
        if (!p) throw std::bad_alloc{};
        return p;
    }
    uint32_t invoke(uint32_t callback, const std::vector<uint32_t>& args) const {
        return ::guest::call(callback, args);
    }
    Ctx *context() const { return ctx_; }
    /* Retain the source modules' memory operations during the boundary port. */
    uint32_t Read32(uint32_t address) const { return read32(address); }
    bool IsValidRead(uint32_t address) const { return valid(address, 4); }
    bool IsValidCode(uint32_t address) const { return win32_is_code(address); }
    uint32_t GetCurrentReturnAddress() const { return ::guest::return_address(); }
    uint32_t GetMemorySize() const { return ctx_->memsz; }
    void Write32(uint32_t address, uint32_t value) const { write32(address, value); }
    uint8_t *GetPointer(uint32_t address) const { return pointer(address, 1); }
    void WriteBlock(uint32_t address, const void *data, size_t size) const { write(address, data, size); }
    uint32_t InvokeGuest(uint32_t callback, const std::vector<uint32_t>& args) const { return invoke(callback, args); }
    bool SupportsDeferredTrapReturn() const { return true; }
    bool InGuestCallback() const { return win32_in_guest_callback(); }
    void ThreadSleep(uint32_t ms) const { ::guest::block_current_thread(ms); }
    void DeferCurrentTrapReturn() const { ::guest::defer_return(); }
    template<typename R, typename... Args>
    uint32_t RegisterStub(const char *dll, const char *name, R (*fn)(Args...), unsigned) {
        /* The typed signature is authoritative for the guest stack cleanup. */
        return bind(dll, name, fn, (unsigned)sizeof...(Args));
    }
private:
    Ctx *ctx_;
};

/* The selected guest is scoped to a call so nested guest callbacks work. */
Guest& guest();
class GuestScope {
public:
    explicit GuestScope(Guest& next);
    ~GuestScope();
private:
    Guest *previous_;
};

uint32_t bind_method(const char *dll, const char *name, unsigned nargs,
                     HostInvoke invoke, std::shared_ptr<void> implementation);

template<typename T> T guest_argument(Ctx *c, size_t i) {
    uint32_t v = ld(c, c->r[ESP] + 4 + (uint32_t)i * 4, 4);
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>((uintptr_t)v);
    else if constexpr (std::is_same_v<T, float>) { float f; memcpy(&f, &v, 4); return f; }
    else { static_assert(sizeof(T) <= 4); return static_cast<T>(v); }
}

/* Runs one guest-called host function: selects both guest scopes, reissues
 * deferred returns, and turns guest memory faults into a guest halt. */
template<typename Call>
uint32_t run_guarded(Ctx *c, size_t nargs, Call&& call) {
    ::guest::Scope context(c);
    Guest memory(c);
    GuestScope scope(memory);
    try {
        if (!memory.valid(c->r[ESP], (nargs + 1) * 4)) throw GuestFault{};
        for (;;) {
            rn_thread_checkpoint(c);
            const uint32_t result = call();
            if (c->halt || !::guest::consume_deferred_return()) return result;
        }
    } catch (const GuestFault&) {
        c->halt = 1;
        c->halt_at = memory.valid(c->r[ESP], 4) ? ld(c, c->r[ESP], 4) : c->r[ESP];
        c->why = "DirectDraw guest memory fault";
    } catch (const std::bad_alloc&) {
        return 0x8007000eu; /* E_OUTOFMEMORY */
    }
    return 0;
}

template<typename R, typename... Args> struct Method {
    R (*fn)(Args...);
    template<size_t... I> uint32_t call(Ctx *c, std::index_sequence<I...>) {
        if constexpr (std::is_void_v<R>) { fn(guest_argument<Args>(c, I)...); return 0; }
        else return (uint32_t)fn(guest_argument<Args>(c, I)...);
    }
    static uint32_t invoke(Ctx *c, void *opaque) {
        return run_guarded(c, sizeof...(Args), [&] {
            return static_cast<Method *>(opaque)->call(c, std::index_sequence_for<Args...>{});
        });
    }
};

/* ApiDef entry point for a DLL export. */
template<auto F> struct Export;
template<typename R, typename... Args, R (*F)(Args...)>
struct Export<F> {
    static constexpr int nargs = (int)sizeof...(Args);
    static uint32_t invoke(Ctx *c) {
        Method<R, Args...> method{F};
        return run_guarded(c, sizeof...(Args), [&] {
            return method.call(c, std::index_sequence_for<Args...>{});
        });
    }
};

template<typename R, typename... Args>
uint32_t bind(const char *dll, const char *name, R (*fn)(Args...), unsigned nargs) {
    using Binding = Method<R, Args...>;
    return bind_method(dll, name, nargs, Binding::invoke,
                       std::make_shared<Binding>(Binding{fn}));
}

} // namespace DDraw
