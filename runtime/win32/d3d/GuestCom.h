// Guest-facing COM layer for the host DXVK bridge.
// Guest wrappers live in guest memory; vtable slots point at flatlift host
// stubs that translate the 32-bit guest stack to the 64-bit host ABI.
#pragma once
#include "compat.hpp"
#include "generated/DxvkIfaces.h"
#include <tuple>
#include <type_traits>
#include <utility>

namespace DxvkBridge {

struct Guid {
    uint32_t d1;
    uint16_t d2, d3;
    uint8_t d4[8];
    bool operator==(const Guid& o) const { return std::memcmp(this, &o, sizeof(Guid)) == 0; }
};

struct MethodEntry {
    const char* name;
    void* fn;
    uint32_t argCount;  // including `this`
};

struct IfaceDesc {
    const char* name;
    Guid iid;
    Iface base;
    const MethodEntry* methods;
    uint32_t methodCount;
    bool abstract;
};
extern const IfaceDesc kIfaceDescs[(size_t)Iface::Count];

constexpr uint32_t kS_OK = 0;
constexpr uint32_t kE_NOTIMPL = 0x80004001u;
constexpr uint32_t kE_NOINTERFACE = 0x80004002u;
constexpr uint32_t kE_POINTER = 0x80004003u;
constexpr uint32_t kD3DERR_NOTAVAILABLE = 0x8876086Au;
constexpr uint32_t kD3DERR_INVALIDCALL = 0x8876086Cu;
constexpr uint32_t kE_OUTOFMEMORY = 0x8007000Eu;

Ctx* CurrentCtx();
void SetCurrentCtx(Ctx* c);
std::string GuestExePath();
uint8_t* GuestPtr(uint32_t guestAddr, size_t size = 1);

uint8_t* G(uint32_t guestAddr);
uint32_t ReadGuest32(uint32_t guestAddr);
void WriteGuest32(uint32_t guestAddr, uint32_t value);

uint32_t PoolAlloc(uint32_t size, bool zero);
void PoolFree(uint32_t guestAddr);

constexpr uint32_t kWrapperSize = 64;
constexpr uint32_t kWrapperTagOffset = 4;
constexpr uint32_t kWrapperTag = 0x44585600u;
constexpr uint32_t kWrapperShadow = 32;
constexpr uint32_t kWrapperShadowSize = 36;
constexpr uint32_t kWrapperLockOpen = 40;
constexpr uint32_t kWrapperLockOffset = 44;
constexpr uint32_t kWrapperLockLength = 48;
constexpr uint32_t kWrapperLockFlags = 52;

void* HostOf(uint32_t guestObj);
Iface TypeOf(uint32_t guestObj);
void InvalidateDescCaches();

uint32_t ReportGuestMode9(uint32_t hr, uint32_t guestMode, void* fullscreenDevice, bool anyDevice);
uint32_t GuestAdapterModeCount9(uint32_t self, uint32_t adapter, uint32_t format);
uint32_t GuestEnumAdapterModes9(uint32_t self, uint32_t adapter, uint32_t format, uint32_t index, uint32_t out);

uint32_t Wrap(void* host, Iface type);
uint32_t WrapForIid(void* host, const Guid& iid, Iface selfType);

inline bool IsD3D8(Iface t) {
    const char* n = kIfaceDescs[(size_t)t].name;
    return n[std::strlen(n) - 1] == '8';
}

void PrepareVtables(bool d3d8);
uint32_t SlotOf(Iface type, const char* method);

template <typename R, typename... A>
inline R HostCall(void* obj, uint32_t slot, A... args) {
    using Fn = R (*)(void*, A...);
    return ((Fn)(*(void***)obj)[slot])(obj, args...);
}
inline uint32_t HostRelease(void* obj) { return HostCall<uint32_t>(obj, 2); }

struct U32 {
    using H = uint32_t;
    H in(uint32_t g) { return g; }
    void post() {}
};
struct F32 {
    using H = float;
    H in(uint32_t g) { float f; std::memcpy(&f, &g, 4); return f; }
    void post() {}
};
struct Ptr {
    using H = void*;
    H in(uint32_t g) { return G(g); }
    void post() {}
};
struct IfIn {
    using H = void*;
    H in(uint32_t g) { return g ? HostOf(g) : nullptr; }
    void post() {}
};
/* The guest's HWND is not a host SDL_Window*: Present/CreateDevice pass the
 * bridge's single host window explicitly, so the override is dropped here. */
struct Hwnd {
    using H = void*;
    H in(uint32_t) { return nullptr; }
    void post() {}
};
struct NullOut {
    using H = void*;
    H in(uint32_t) { return nullptr; }
    void post() {}
};
template <Iface T>
struct IfOut {
    using H = void**;
    uint32_t g = 0;
    void* slot = nullptr;
    H in(uint32_t guestOut) { g = guestOut; return guestOut ? &slot : nullptr; }
    void post() { if (g) WriteGuest32(g, slot ? Wrap(slot, T) : 0); }
};

template <uint32_t Slot, typename R, typename... K>
struct Thunk {
    template <size_t... I>
    static uint32_t Invoke(uint32_t self, const uint32_t* a, std::index_sequence<I...>) {
        void* obj = HostOf(self);
        if (!obj) return kD3DERR_INVALIDCALL;
        std::tuple<K...> k;
        using Fn = R (*)(void*, typename K::H...);
        Fn fn = (Fn)(*(void***)obj)[Slot];
        if constexpr (std::is_void_v<R>) {
            fn(obj, std::get<I>(k).in(a[I])...);
            (std::get<I>(k).post(), ...);
            return 0;
        } else {
            uint32_t r = (uint32_t)fn(obj, std::get<I>(k).in(a[I])...);
            (std::get<I>(k).post(), ...);
            return r;
        }
    }

    static uint32_t __stdcall Call(uint32_t self, uint32_t a1, uint32_t a2, uint32_t a3,
                                   uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7,
                                   uint32_t a8, uint32_t a9, uint32_t a10, uint32_t a11) {
        const uint32_t a[11] = { a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11 };
        return Invoke(self, a, std::index_sequence_for<K...>{});
    }
};

uint32_t __stdcall ComQueryInterface(uint32_t self, uint32_t riid, uint32_t ppv, uint32_t,
                                     uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                     uint32_t, uint32_t, uint32_t);
uint32_t __stdcall ComRelease(uint32_t self, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                              uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);

} // namespace DxvkBridge

#define DXVK_HAND(IFACE, METHOD)                                                         \
    uint32_t __stdcall Hand_##IFACE##_##METHOD(                                          \
        [[maybe_unused]] uint32_t self, [[maybe_unused]] uint32_t a1, [[maybe_unused]] uint32_t a2, \
        [[maybe_unused]] uint32_t a3, [[maybe_unused]] uint32_t a4,                      \
        [[maybe_unused]] uint32_t a5, [[maybe_unused]] uint32_t a6,                      \
        [[maybe_unused]] uint32_t a7, [[maybe_unused]] uint32_t a8,                      \
        [[maybe_unused]] uint32_t a9, [[maybe_unused]] uint32_t a10,                     \
        [[maybe_unused]] uint32_t a11)
