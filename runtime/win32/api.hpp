/* ApiDef entries for typed C++ host functions.
 *
 *   const ApiDef gdi32_apis[] = { FL_API("gdi32.dll", CreatePalette), ... };
 *
 * The thunk reads stdcall arguments from the guest stack (ARG), selects the
 * calling Ctx for guest:: helpers, and converts the result to EAX. Pointer
 * parameters carry guest addresses; dereference them through guest::ptr. */
#pragma once
#include "guest.hpp"
#include <type_traits>
#include <utility>

namespace api {

template<typename T> T arg(Ctx *c, unsigned slot) {
    uint32_t v = ARG(slot);
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>((uintptr_t)v);
    else if constexpr (std::is_same_v<T, float>) { float f; memcpy(&f, &v, 4); return f; }
    else if constexpr (std::is_enum_v<T>) return static_cast<T>(v);
    else { static_assert(sizeof(T) <= 4, "64-bit guest arguments need two slots"); return static_cast<T>(v); }
}

template<typename R> uint32_t result(R v) {
    if constexpr (std::is_pointer_v<R>) return (uint32_t)(uintptr_t)v;
    else if constexpr (std::is_same_v<R, float>) { uint32_t u; memcpy(&u, &v, 4); return u; }
    else return (uint32_t)v;
}

template<auto F> struct Thunk;
template<typename R, typename... A, R (*F)(A...)>
struct Thunk<F> {
    static constexpr int nargs = (int)sizeof...(A);
    template<size_t... I> static uint32_t call(Ctx *c, std::index_sequence<I...>) {
        if constexpr (std::is_void_v<R>) { F(arg<A>(c, I)...); return 0; }
        else return result<R>(F(arg<A>(c, I)...));
    }
    static uint32_t invoke(Ctx *c) {
        guest::Scope scope(c);
        /* A blocking call that polls defers its return (guest::defer_return):
         * it runs again with the same stack arguments, as the guest re-issuing
         * the call would. */
        for (;;) {
            rn_thread_checkpoint(c);
            const uint32_t v = call(c, std::index_sequence_for<A...>{});
            if (c->halt || !guest::consume_deferred_return()) return v;
        }
    }
};

} // namespace api

#define FL_API(dll, fn)       { dll, #fn, api::Thunk<&fn>::nargs, &api::Thunk<&fn>::invoke }
#define FL_API_AS(dll, name, fn) { dll, name, api::Thunk<&fn>::nargs, &api::Thunk<&fn>::invoke }
#define FL_API_CDECL(dll, fn) { dll, #fn, -1, &api::Thunk<&fn>::invoke }
