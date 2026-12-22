#include "GuestCom.h"
#include "DxvkHost.h"
#include "DxvkLocks.h"
#include <array>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace DxvkBridge {
namespace {

thread_local Ctx* tls_ctx;

std::mutex g_pool_mutex;
std::array<std::vector<uint32_t>, 32> g_free_blocks;
std::unordered_map<uint32_t, uint8_t> g_block_class;

std::mutex g_obj_mutex;
std::unordered_map<void*, uint32_t> g_host_to_guest;
std::array<uint32_t, (size_t)Iface::Count> g_vtables{};

uint32_t SizeClass(uint32_t size) {
    uint32_t cls = 4;
    while (cls < 31 && (1u << cls) < size) ++cls;
    return cls;
}

struct StubBinding {
    void* fn;
    uint32_t nargs;
};

std::mutex g_stub_mutex;
std::vector<std::unique_ptr<StubBinding>> g_stub_bindings;

uint32_t invoke_method_stub(Ctx* c, void* opaque) {
    const StubBinding* b = static_cast<const StubBinding*>(opaque);
    Ctx* previous = tls_ctx;
    tls_ctx = c;
    uint32_t a[12] = {};
    const uint32_t sp = c->r[ESP];
    for (uint32_t i = 0; i < b->nargs && i < 12; ++i)
        a[i] = ld(c, sp + 4u + 4u * i, 4);
    using Fn = uint32_t (__stdcall*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                    uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    const uint32_t result = reinterpret_cast<Fn>(b->fn)(
        a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]);
    tls_ctx = previous;
    return result;
}

uint32_t register_method_stub(const std::string& name, void* fn, uint32_t nargs) {
    StubBinding* binding;
    {
        std::lock_guard<std::mutex> lock(g_stub_mutex);
        g_stub_bindings.push_back(std::make_unique<StubBinding>(StubBinding{fn, nargs}));
        binding = g_stub_bindings.back().get();
    }
    return win32_bind_host("d3d9.dll", name.c_str(), (int)nargs, &invoke_method_stub, binding);
}

constexpr uint32_t kIID_IUnknown_d1 = 0x00000000;
const Guid kIID_IUnknown = { kIID_IUnknown_d1, 0x0000, 0x0000, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };

DXVK_HAND(IDirect3D9, GetAdapterModeCount) {
    return GuestAdapterModeCount9(self, a1, a2);
}
DXVK_HAND(IDirect3D9, EnumAdapterModes) {
    return GuestEnumAdapterModes9(self, a1, a2, a3, a4);
}
DXVK_HAND(IDirect3D9, GetAdapterDisplayMode) {
    void* obj = HostOf(self);
    if (!obj || !GuestPtr(a2, 16)) return kD3DERR_INVALIDCALL;
    return ReportGuestMode9(HostCall<uint32_t>(obj, 8, a1, G(a2)), a2, nullptr, true);
}

uint32_t VtableFor(Iface type) {
    uint32_t& vt = g_vtables[(size_t)type];
    if (vt) return vt;
    const IfaceDesc& d = kIfaceDescs[(size_t)type];
    vt = PoolAlloc(d.methodCount * 4u, true);
    if (!vt) return 0;
    for (uint32_t i = 0; i < d.methodCount; ++i) {
        const MethodEntry& m = d.methods[i];
        const std::string name = std::string(d.name) + "::" + m.name;
        void* fn = m.fn;
        // Keep the generated ABI table intact; mode enumeration needs the
        // guest display list because presentation uses a host window.
        if (type == Iface::D3D9) {
            if (i == 6) fn = (void*)&Hand_IDirect3D9_GetAdapterModeCount;
            if (i == 7) fn = (void*)&Hand_IDirect3D9_EnumAdapterModes;
            if (i == 8) fn = (void*)&Hand_IDirect3D9_GetAdapterDisplayMode;
        }
        const uint32_t stub = register_method_stub(name, fn, m.argCount);
        WriteGuest32(vt + i * 4u, stub);
    }
    LOG_INFO << "[DXVK] Built guest vtable for " << d.name << " (" << d.methodCount << " methods)" << std::endl;
    return vt;
}

bool DerivesFrom(Iface type, Iface base) {
    for (Iface t = type; t != Iface::Count; t = kIfaceDescs[(size_t)t].base)
        if (t == base) return true;
    return false;
}

Iface ResolveConcrete(void* host, Iface base, Iface family) {
    const bool d3d8 = IsD3D8(family);
    for (size_t i = 0; i < (size_t)Iface::Count; ++i) {
        const Iface t = (Iface)i;
        const IfaceDesc& d = kIfaceDescs[i];
        if (d.abstract || IsD3D8(t) != d3d8) continue;
        if (base != Iface::Count && !DerivesFrom(t, base)) continue;
        void* probe = nullptr;
        if (HostCall<uint32_t>(host, 0, (const void*)&d.iid, &probe) == kS_OK && probe) {
            HostRelease(probe);
            return t;
        }
    }
    return Iface::Count;
}

} // namespace

Ctx* CurrentCtx() { return tls_ctx; }
void SetCurrentCtx(Ctx* c) { tls_ctx = c; }

std::string GuestExePath() {
    Ctx* c = tls_ctx;
    if (!c || !g_exepath_va || g_exepath_va >= c->memsz) return {};
    const char* s = reinterpret_cast<const char*>(c->mem + g_exepath_va);
    size_t n = strnlen(s, 255);
    return std::string(s, n);
}

uint8_t* GuestPtr(uint32_t guestAddr, size_t size) {
    Ctx* c = tls_ctx;
    if (!c || !guestAddr || guestAddr < LOW || guestAddr > c->memsz ||
        size > c->memsz - guestAddr) return nullptr;
    return c->mem + guestAddr;
}

uint8_t* G(uint32_t guestAddr) {
    return guestAddr ? GuestPtr(guestAddr, 1) : nullptr;
}

uint32_t ReadGuest32(uint32_t guestAddr) {
    uint32_t v = 0;
    if (uint8_t* p = GuestPtr(guestAddr, 4)) std::memcpy(&v, p, 4);
    return v;
}

void WriteGuest32(uint32_t guestAddr, uint32_t value) {
    if (uint8_t* p = GuestPtr(guestAddr, 4)) std::memcpy(p, &value, 4);
}

uint32_t PoolAlloc(uint32_t size, bool zero) {
    if (size == 0) size = 1;
    const uint32_t cls = SizeClass(size);
    uint32_t addr = 0;
    {
        std::lock_guard<std::mutex> lock(g_pool_mutex);
        auto& list = g_free_blocks[cls];
        if (!list.empty()) { addr = list.back(); list.pop_back(); }
    }
    if (!addr) {
        Ctx* c = tls_ctx;
        if (!c) return 0;
        addr = win32_guest_alloc(c, 1u << cls);
        if (!addr) return 0;
        std::lock_guard<std::mutex> lock(g_pool_mutex);
        g_block_class[addr] = (uint8_t)cls;
    }
    if (zero) std::memset(G(addr), 0, size);
    return addr;
}

void PoolFree(uint32_t guestAddr) {
    if (!guestAddr) return;
    std::lock_guard<std::mutex> lock(g_pool_mutex);
    auto it = g_block_class.find(guestAddr);
    if (it == g_block_class.end()) return;
    g_free_blocks[it->second].push_back(guestAddr);
}

void* HostOf(uint32_t guestObj) {
    uint8_t* p = GuestPtr(guestObj, 16);
    if (!p) return nullptr;
    uint32_t tag = 0;
    std::memcpy(&tag, p + kWrapperTagOffset, 4);
    if ((tag & 0xFFFFFF00u) != kWrapperTag) return nullptr;
    void* host = nullptr;
    std::memcpy(&host, p + 8, sizeof(host));
    return host;
}

Iface TypeOf(uint32_t guestObj) {
    uint8_t* p = GuestPtr(guestObj, 8);
    if (!p) return Iface::Count;
    uint32_t tag = 0;
    std::memcpy(&tag, p + kWrapperTagOffset, 4);
    return (tag & 0xFFFFFF00u) == kWrapperTag ? (Iface)(tag & 0xFF) : Iface::Count;
}

uint32_t Wrap(void* host, Iface type) {
    if (!host) return 0;
    if (kIfaceDescs[(size_t)type].abstract) {
        const Iface concrete = ResolveConcrete(host, type, type);
        if (concrete == Iface::Count) {
            LOG_ERROR << "[DXVK] No guest interface for a " << kIfaceDescs[(size_t)type].name << std::endl;
            HostRelease(host);
            return 0;
        }
        type = concrete;
    }

    std::lock_guard<std::mutex> lock(g_obj_mutex);
    auto it = g_host_to_guest.find(host);
    if (it != g_host_to_guest.end() && TypeOf(it->second) == type)
        return it->second;

    const uint32_t guest = PoolAlloc(kWrapperSize, false);
    if (!guest) return 0;
    uint8_t* p = G(guest);
    const uint32_t vt = VtableFor(type);
    const uint32_t tag = kWrapperTag | (uint32_t)type;
    std::memcpy(p + 0, &vt, 4);
    std::memcpy(p + 4, &tag, 4);
    std::memcpy(p + 8, &host, sizeof(host));
    std::memset(p + 16, 0, kWrapperSize - 16);
    g_host_to_guest[host] = guest;
    return guest;
}

uint32_t WrapForIid(void* host, const Guid& iid, Iface selfType) {
    Iface type = Iface::Count;
    for (size_t i = 0; i < (size_t)Iface::Count; ++i) {
        if (kIfaceDescs[i].iid == iid) { type = (Iface)i; break; }
    }
    if (type == Iface::Count && !(iid == kIID_IUnknown)) {
        HostRelease(host);
        return 0;
    }
    if (type == Iface::Count || kIfaceDescs[(size_t)type].abstract) {
        const Iface concrete = ResolveConcrete(host, type, selfType);
        if (concrete == Iface::Count) {
            HostRelease(host);
            return 0;
        }
        type = concrete;
    }
    return Wrap(host, type);
}

void InvalidateDescCaches() {}

void PrepareVtables(bool d3d8) {
    std::lock_guard<std::mutex> lock(g_obj_mutex);
    for (size_t i = 0; i < (size_t)Iface::Count; ++i) {
        const Iface t = (Iface)i;
        if (!kIfaceDescs[i].abstract && IsD3D8(t) == d3d8) VtableFor(t);
    }
}

uint32_t SlotOf(Iface type, const char* method) {
    const IfaceDesc& d = kIfaceDescs[(size_t)type];
    for (uint32_t i = 0; i < d.methodCount; ++i)
        if (std::strcmp(d.methods[i].name, method) == 0) return i;
    LOG_ERROR << "[DXVK] " << d.name << " has no method " << method << std::endl;
    return 0;
}

uint32_t __stdcall ComQueryInterface(uint32_t self, uint32_t riid, uint32_t ppv, uint32_t,
                                     uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                     uint32_t, uint32_t, uint32_t) {
    if (!ppv || !riid) return kE_POINTER;
    void* obj = HostOf(self);
    if (!obj) return kD3DERR_INVALIDCALL;
    Guid iid{};
    std::memcpy(&iid, G(riid), sizeof(iid));
    void* out = nullptr;
    const uint32_t hr = HostCall<uint32_t>(obj, 0, (const void*)&iid, &out);
    if (hr != kS_OK || !out) {
        WriteGuest32(ppv, 0);
        return hr != kS_OK ? hr : kE_NOINTERFACE;
    }
    const uint32_t guest = WrapForIid(out, iid, TypeOf(self));
    WriteGuest32(ppv, guest);
    return guest ? kS_OK : kE_NOINTERFACE;
}

uint32_t __stdcall ComRelease(uint32_t self, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                              uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
    void* obj = HostOf(self);
    if (!obj) return 0;
    const Iface type = TypeOf(self);
    const uint32_t refs = HostRelease(obj);
    if (refs != 0) return refs;
    if (type == Iface::Surface8 || type == Iface::Surface9 ||
        type == Iface::Volume8 || type == Iface::Volume9)
        return 0;
    {
        std::lock_guard<std::mutex> lock(g_obj_mutex);
        auto it = g_host_to_guest.find(obj);
        if (it != g_host_to_guest.end() && it->second == self) g_host_to_guest.erase(it);
        const uint32_t dead = 0;
        if (uint8_t* p = GuestPtr(self, 8)) std::memcpy(p + 4, &dead, 4);
    }
    PoolFree(self);
    Locks::OnObjectDestroyed(obj);
    if (type == Iface::Device9 || type == Iface::Device8) DxvkHost::OnDeviceDestroyed(obj);
    return 0;
}

#include "generated/DxvkIfaces.inc"

} // namespace DxvkBridge
