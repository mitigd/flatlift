// Hand-written D3D8/D3D9 thunks whose arguments or results need more than the
// generated pointer/setup translation: present parameters, window handles,
// texture-level locks, shader validation, and the DLL exports.
#include "GuestCom.h"
#include "DxvkExports.h"
#include "DxvkHost.h"
#include "DxvkLocks.h"
#include "PresentTiming.h"
#include "compat.hpp"
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace DxvkBridge {
namespace {

constexpr uint32_t kPrimaryMonitor = 0xCAFE;
constexpr uint32_t kD3DPRESENT_INTERVAL_IMMEDIATE = 0x80000000u;
constexpr uint32_t kD3DSWAPEFFECT_COPY_VSYNC = 4;

void GetEmulatedAdapterIdentifier(uint32_t self, uint32_t adapter, uint32_t flags,
                                  uint32_t guestOut, bool d3d9, uint32_t& outHr) {
    void* d3d = HostOf(self);
    uint8_t* out = G(guestOut);
    if (!d3d || !out) { outHr = kD3DERR_INVALIDCALL; return; }
    const uint32_t hr = HostCall<uint32_t>(d3d, 5, adapter, flags, out);
    outHr = hr;
    if (hr != kS_OK) return;
    std::memset(out, 0, 1024);
    std::strncpy((char*)out, "nv4_disp.dll", 511);
    std::strncpy((char*)out + 512, "NVIDIA GeForce4 Ti 4600", 511);
    const size_t versionOffset = d3d9 ? 1056 : 1024;
    uint64_t version = 0x0006000E00000C18ull;
    std::memcpy(out + versionOffset, &version, sizeof(version));
    uint32_t vendor = 0x10DE, device = 0x0250;
    std::memcpy(out + versionOffset + 8, &vendor, 4);
    std::memcpy(out + versionOffset + 12, &device, 4);
}

struct GuestPresentParams9 {
    uint32_t BackBufferWidth, BackBufferHeight, BackBufferFormat, BackBufferCount;
    uint32_t MultiSampleType, MultiSampleQuality, SwapEffect;
    uint32_t hDeviceWindow;
    uint32_t Windowed, EnableAutoDepthStencil, AutoDepthStencilFormat, Flags;
    uint32_t FullScreen_RefreshRateInHz, PresentationInterval;
};
static_assert(sizeof(GuestPresentParams9) == 56);
struct HostPresentParams9 {
    uint32_t BackBufferWidth, BackBufferHeight, BackBufferFormat, BackBufferCount;
    uint32_t MultiSampleType, MultiSampleQuality, SwapEffect;
    void* hDeviceWindow;
    uint32_t Windowed, EnableAutoDepthStencil, AutoDepthStencilFormat, Flags;
    uint32_t FullScreen_RefreshRateInHz, PresentationInterval;
};
struct GuestPresentParams8 {
    uint32_t BackBufferWidth, BackBufferHeight, BackBufferFormat, BackBufferCount;
    uint32_t MultiSampleType, SwapEffect;
    uint32_t hDeviceWindow;
    uint32_t Windowed, EnableAutoDepthStencil, AutoDepthStencilFormat, Flags;
    uint32_t FullScreen_RefreshRateInHz, FullScreen_PresentationInterval;
};
static_assert(sizeof(GuestPresentParams8) == 52);
struct HostPresentParams8 {
    uint32_t BackBufferWidth, BackBufferHeight, BackBufferFormat, BackBufferCount;
    uint32_t MultiSampleType, SwapEffect;
    void* hDeviceWindow;
    uint32_t Windowed, EnableAutoDepthStencil, AutoDepthStencilFormat, Flags;
    uint32_t FullScreen_RefreshRateInHz, FullScreen_PresentationInterval;
};
struct GuestCreationParams { uint32_t AdapterOrdinal, DeviceType, hFocusWindow, BehaviorFlags; };
struct HostCreationParams { uint32_t AdapterOrdinal, DeviceType; void* hFocusWindow; uint32_t BehaviorFlags; };

struct GuestDeviceInfo {
    uint32_t focusWindow = 0;
    uint32_t deviceWindow = 0;
    uint32_t windowed = 1;
    uint32_t refreshRate = 0;
    uint32_t interval = 0;
    uint32_t swapEffect = 0;
    uint32_t width = 0, height = 0;
    uint32_t format = 0;
    void* hostDevice = nullptr;
};

std::mutex g_devMutex;
std::unordered_map<void*, GuestDeviceInfo> g_devices;
std::unordered_map<void*, GuestDeviceInfo> g_swapchains;
std::atomic<uint64_t> g_presentSeq{0};

GuestDeviceInfo InfoFor(void* hostDevice) {
    std::lock_guard<std::mutex> lock(g_devMutex);
    auto it = g_devices.find(hostDevice);
    return it != g_devices.end() ? it->second : GuestDeviceInfo{};
}
void Remember(void* hostDevice, const GuestDeviceInfo& info) {
    std::lock_guard<std::mutex> lock(g_devMutex);
    g_devices[hostDevice] = info;
}
GuestDeviceInfo InfoFrom(const GuestPresentParams9& g) {
    return { 0, g.hDeviceWindow, g.Windowed, g.FullScreen_RefreshRateInHz, g.PresentationInterval,
             g.SwapEffect, g.BackBufferWidth, g.BackBufferHeight };
}
GuestDeviceInfo InfoFrom(const GuestPresentParams8& g) {
    return { 0, g.hDeviceWindow, g.Windowed, g.FullScreen_RefreshRateInHz, g.FullScreen_PresentationInterval,
             g.SwapEffect, g.BackBufferWidth, g.BackBufferHeight };
}

HostPresentParams9 ToHost(const GuestPresentParams9& g) {
    return { g.BackBufferWidth, g.BackBufferHeight, g.BackBufferFormat, g.BackBufferCount,
             g.MultiSampleType, g.MultiSampleQuality, g.SwapEffect, DxvkHost::HostWindow(),
             1, g.EnableAutoDepthStencil, g.AutoDepthStencilFormat, g.Flags,
             0, g.PresentationInterval };
}
HostPresentParams8 ToHost(const GuestPresentParams8& g) {
    HostPresentParams8 h{ g.BackBufferWidth, g.BackBufferHeight, g.BackBufferFormat, g.BackBufferCount,
                          g.MultiSampleType, g.SwapEffect, DxvkHost::HostWindow(),
                          1, g.EnableAutoDepthStencil, g.AutoDepthStencilFormat, g.Flags, 0, 0 };
    if (!g.Windowed && g.FullScreen_PresentationInterval != kD3DPRESENT_INTERVAL_IMMEDIATE)
        h.SwapEffect = kD3DSWAPEFFECT_COPY_VSYNC;
    return h;
}
void ToGuest(const HostPresentParams9& h, const GuestDeviceInfo& info, GuestPresentParams9& g) {
    g = { h.BackBufferWidth, h.BackBufferHeight, h.BackBufferFormat, h.BackBufferCount,
          h.MultiSampleType, h.MultiSampleQuality, info.swapEffect, info.deviceWindow,
          info.windowed, h.EnableAutoDepthStencil, h.AutoDepthStencilFormat, h.Flags,
          info.refreshRate, info.interval };
}
void ToGuest(const HostPresentParams8& h, const GuestDeviceInfo& info, GuestPresentParams8& g) {
    g = { h.BackBufferWidth, h.BackBufferHeight, h.BackBufferFormat, h.BackBufferCount,
          h.MultiSampleType, info.swapEffect, info.deviceWindow,
          info.windowed, h.EnableAutoDepthStencil, h.AutoDepthStencilFormat, h.Flags,
          info.refreshRate, info.interval };
}
template <typename GuestPP>
bool ReadParams(uint32_t guestAddr, GuestPP& out) {
    uint8_t* p = G(guestAddr);
    if (!p) return false;
    std::memcpy(&out, p, sizeof(out));
    return true;
}
template <typename GuestPP>
void WriteParams(uint32_t guestAddr, const GuestPP& in) {
    if (uint8_t* p = G(guestAddr)) std::memcpy(p, &in, sizeof(in));
}
template <typename GuestPP>
void LogPresentParams(const char* what, const GuestPP& gp) {
    uint32_t interval;
    if constexpr (requires { gp.PresentationInterval; }) interval = gp.PresentationInterval;
    else interval = gp.FullScreen_PresentationInterval;
    LOG_INFO << "[DXVK] " << what << " params: " << gp.BackBufferWidth << "x" << gp.BackBufferHeight
             << " fmt=" << gp.BackBufferFormat << " count=" << gp.BackBufferCount
             << " swap=" << gp.SwapEffect << (gp.Windowed ? " windowed" : " fullscreen")
             << " refresh=" << gp.FullScreen_RefreshRateInHz << " interval=0x" << std::hex << interval
             << " flags=0x" << gp.Flags << std::dec << std::endl;
}

template <typename GuestPP>
uint32_t CreateDevice(uint32_t self, Iface factory, Iface deviceType, uint32_t adapter, uint32_t devType,
                      uint32_t focusWindow, uint32_t behavior, uint32_t guestParams, uint32_t guestOut) {
    void* d3d = HostOf(self);
    GuestPP gp;
    if (!d3d || !guestOut || !ReadParams(guestParams, gp)) return kD3DERR_INVALIDCALL;
    WriteGuest32(guestOut, 0);
    auto hp = ToHost(gp);
    LogPresentParams("CreateDevice", gp);
    GuestDeviceInfo info = InfoFrom(gp);
    info.focusWindow = focusWindow;
    DxvkHost::BeginDevice(gp.BackBufferWidth, gp.BackBufferHeight);
    void* device = nullptr;
    const uint32_t hr = HostCall<uint32_t>(d3d, SlotOf(factory, "CreateDevice"), adapter, devType,
                                           DxvkHost::HostWindow(), behavior, (void*)&hp, &device);
    if (hr != kS_OK || !device) {
        LOG_ERROR << "[DXVK] CreateDevice failed hr=0x" << std::hex << hr << std::dec << std::endl;
        DxvkHost::AbortDevice();
        return hr != kS_OK ? hr : kD3DERR_INVALIDCALL;
    }
    DxvkHost::DeviceCreated(device);
    info.width = hp.BackBufferWidth;
    info.height = hp.BackBufferHeight;
    info.format = hp.BackBufferFormat;
    info.hostDevice = device;
    Remember(device, info);
    ToGuest(hp, info, gp);
    WriteParams(guestParams, gp);
    WriteGuest32(guestOut, Wrap(device, deviceType));
    return kS_OK;
}

template <typename GuestPP>
uint32_t Reset(uint32_t self, Iface deviceType, uint32_t guestParams) {
    void* device = HostOf(self);
    GuestPP gp;
    if (!device || !ReadParams(guestParams, gp)) return kD3DERR_INVALIDCALL;
    auto hp = ToHost(gp);
    LogPresentParams("Reset", gp);
    GuestDeviceInfo info = InfoFrom(gp);
    info.focusWindow = InfoFor(device).focusWindow;
    info.hostDevice = device;
    DxvkHost::OnModeChange(gp.BackBufferWidth, gp.BackBufferHeight);
    const uint32_t hr = HostCall<uint32_t>(device, SlotOf(deviceType, "Reset"), (void*)&hp);
    InvalidateDescCaches();
    if (hr == kS_OK) {
        info.width = hp.BackBufferWidth;
        info.height = hp.BackBufferHeight;
        info.format = hp.BackBufferFormat;
        Remember(device, info);
        ToGuest(hp, info, gp);
        WriteParams(guestParams, gp);
    }
    return hr;
}

template <typename GuestPP>
uint32_t CreateAdditionalSwapChain(uint32_t self, Iface deviceType, Iface swapChainType,
                                   uint32_t guestParams, uint32_t guestOut) {
    void* device = HostOf(self);
    GuestPP gp;
    if (!device || !guestOut || !ReadParams(guestParams, gp)) return kD3DERR_INVALIDCALL;
    WriteGuest32(guestOut, 0);
    auto hp = ToHost(gp);
    void* swapChain = nullptr;
    const uint32_t hr = HostCall<uint32_t>(device, SlotOf(deviceType, "CreateAdditionalSwapChain"),
                                           (void*)&hp, &swapChain);
    if (hr != kS_OK || !swapChain) return hr != kS_OK ? hr : kD3DERR_INVALIDCALL;
    GuestDeviceInfo chainInfo = InfoFrom(gp);
    chainInfo.width = hp.BackBufferWidth;
    chainInfo.height = hp.BackBufferHeight;
    chainInfo.format = hp.BackBufferFormat;
    chainInfo.hostDevice = device;
    {
        std::lock_guard<std::mutex> lock(g_devMutex);
        g_swapchains[swapChain] = chainInfo;
    }
    ToGuest(hp, InfoFrom(gp), gp);
    WriteParams(guestParams, gp);
    WriteGuest32(guestOut, Wrap(swapChain, swapChainType));
    return kS_OK;
}

uint32_t GetCreationParameters(uint32_t self, Iface deviceType, uint32_t guestOut) {
    void* device = HostOf(self);
    if (!device || !guestOut) return kD3DERR_INVALIDCALL;
    HostCreationParams hp{};
    const uint32_t hr = HostCall<uint32_t>(device, SlotOf(deviceType, "GetCreationParameters"), (void*)&hp);
    if (hr != kS_OK) return hr;
    GuestCreationParams gp{ hp.AdapterOrdinal, hp.DeviceType, InfoFor(device).focusWindow, hp.BehaviorFlags };
    if (uint8_t* out = G(guestOut)) std::memcpy(out, &gp, sizeof(gp));
    return kS_OK;
}

uint32_t GetContainer(uint32_t self, uint32_t riid, uint32_t guestOut) {
    void* obj = HostOf(self);
    if (!obj || !riid || !guestOut) return kD3DERR_INVALIDCALL;
    Guid iid{};
    std::memcpy(&iid, G(riid), sizeof(iid));
    void* container = nullptr;
    const uint32_t hr = HostCall<uint32_t>(obj, SlotOf(TypeOf(self), "GetContainer"),
                                           (const void*)&iid, &container);
    if (hr != kS_OK || !container) {
        WriteGuest32(guestOut, 0);
        return hr != kS_OK ? hr : kE_NOINTERFACE;
    }
    const uint32_t guest = WrapForIid(container, iid, TypeOf(self));
    WriteGuest32(guestOut, guest);
    return guest ? kS_OK : kE_NOINTERFACE;
}

template <typename F>
uint32_t WithSubresource(uint32_t self, const char* getter, Iface subType, F&& fn, uint32_t a, uint32_t b = 0,
                         bool twoArgs = false) {
    void* tex = HostOf(self);
    if (!tex) return kD3DERR_INVALIDCALL;
    void* sub = nullptr;
    const uint32_t slot = SlotOf(TypeOf(self), getter);
    const uint32_t hr = twoArgs ? HostCall<uint32_t>(tex, slot, a, b, &sub)
                                : HostCall<uint32_t>(tex, slot, a, &sub);
    if (hr != kS_OK || !sub) return kD3DERR_INVALIDCALL;
    const uint32_t result = fn(subType, sub);
    HostRelease(sub);
    return result;
}

uint32_t ProcessVertices(uint32_t self, Iface deviceType, uint32_t src, uint32_t dst, uint32_t count,
                         uint32_t destBuffer, uint32_t decl, uint32_t flags, bool d3d8) {
    void* device = HostOf(self);
    void* buffer = destBuffer ? HostOf(destBuffer) : nullptr;
    if (!device) return kD3DERR_INVALIDCALL;
    const uint32_t slot = SlotOf(deviceType, "ProcessVertices");
    const uint32_t hr = d3d8
        ? HostCall<uint32_t>(device, slot, src, dst, count, buffer, flags)
        : HostCall<uint32_t>(device, slot, src, dst, count, buffer, decl ? HostOf(decl) : nullptr, flags);
    if (hr == kS_OK && buffer) Locks::MarkBufferDirty(buffer);
    return hr;
}

struct GuestMode { uint32_t width, height, refresh, format; };
std::mutex g_modeMutex;
std::unordered_map<uint64_t, std::vector<GuestMode>> g_guestModes;
std::atomic<uint32_t> g_hostRefresh{0};

std::vector<uint32_t> RatesFor(uint32_t host) {
    std::vector<uint32_t> rates;
    auto add = [&](uint32_t r) {
        if (r && (!host || r <= host) && std::find(rates.begin(), rates.end(), r) == rates.end())
            rates.push_back(r);
    };
    add(host);
    for (uint32_t k = 2; host && host / k >= 24; ++k)
        if (host % k == 0) add(host / k);
    add(30);
    add(60);
    std::sort(rates.begin(), rates.end());
    return rates;
}

const std::vector<GuestMode>& GuestModes(void* d3d, uint32_t adapter, uint32_t format) {
    std::lock_guard<std::mutex> lock(g_modeMutex);
    const uint64_t key = ((uint64_t)adapter << 32) | format;
    auto it = g_guestModes.find(key);
    if (it != g_guestModes.end()) return it->second;
    std::vector<GuestMode> host;
    const uint32_t count = HostCall<uint32_t>(d3d, 6, adapter, format);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t m[4] = {};
        if (HostCall<uint32_t>(d3d, 7, adapter, format, i, (void*)m) != kS_OK) continue;
        auto same = std::find_if(host.begin(), host.end(),
                                 [&](const GuestMode& g) { return g.width == m[0] && g.height == m[1]; });
        if (same == host.end()) host.push_back({ m[0], m[1], m[2], m[3] });
        else same->refresh = std::max(same->refresh, m[2]);
    }
    // Guest fullscreen modes are rendered into a window on the host. Modern
    // panels often expose only their native resolution; offer the standard
    // game sizes too, without requiring a physical monitor mode switch.
    if (adapter == 0 && (format == 22 || format == 23)) {
        for (const auto& size : {std::pair{640u, 480u}, {800u, 600u}, {1024u, 768u},
                                 {1280u, 720u}, {1280u, 960u}, {1280u, 1024u},
                                 {1600u, 900u}, {1920u, 1080u}}) {
            if (std::none_of(host.begin(), host.end(), [&](const GuestMode& m) {
                    return m.width == size.first && m.height == size.second;
                })) host.push_back({size.first, size.second, 60, format});
        }
    }
    std::vector<GuestMode> modes;
    for (const GuestMode& h : host) {
        for (uint32_t rate : RatesFor(h.refresh)) modes.push_back({ h.width, h.height, rate, h.format });
        g_hostRefresh.store(std::max(g_hostRefresh.load(), h.refresh));
    }
    std::sort(modes.begin(), modes.end(), [](const GuestMode& a, const GuestMode& b) {
        return std::tie(a.width, a.height, a.refresh) < std::tie(b.width, b.height, b.refresh);
    });
    LOG_INFO << "[DXVK] D3D9 modes for format " << format << ": " << host.size() << " resolutions, "
             << modes.size() << " modes" << std::endl;
    return g_guestModes[key] = std::move(modes);
}

bool FullscreenDevice(void* hostDevice, GuestDeviceInfo& out) {
    std::lock_guard<std::mutex> lock(g_devMutex);
    for (const auto& [dev, info] : g_devices) {
        if (hostDevice && dev != hostDevice) continue;
        if (info.windowed || !info.width || !info.height) continue;
        out = info;
        return true;
    }
    return false;
}

void PaceFullscreenPresent(void* hostDevice, PresentTimingSample* timing = nullptr) {
    GuestDeviceInfo info;
    if (!FullscreenDevice(hostDevice, info)) return;
    const uint32_t host = g_hostRefresh.load();
    if (!info.refreshRate || !host || info.refreshRate >= host) return;
    if (info.interval == kD3DPRESENT_INTERVAL_IMMEDIATE) return;
    const uint32_t vblanks = info.interval == 2 ? 2 : info.interval == 4 ? 3 : info.interval == 8 ? 4 : 1;
    using Clock = std::chrono::steady_clock;
    const auto period = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(double(vblanks) / info.refreshRate));
    static Clock::time_point next{};
    const auto now = Clock::now();
    if (timing) {
        timing->paced = true;
        timing->period = std::chrono::duration_cast<std::chrono::nanoseconds>(period).count();
        if (next >= now) timing->requestedSleep = std::chrono::duration_cast<std::chrono::nanoseconds>(next - now).count();
    }
    if (next < now - period) next = now;
    else std::this_thread::sleep_until(next);
    if (timing) {
        timing->wakeLate = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - next).count();
    }
    next += period;
}

uint32_t Present(uint32_t self, Iface type, uint32_t src, uint32_t dst, uint32_t dirty, uint32_t flags = 0) {
    const bool timed = PresentTimingEnabled();
    PresentTimingSample timing;
    if (timed) timing.entry = PresentTimingNow();
    void* object = HostOf(self);
    if (!object) return kD3DERR_INVALIDCALL;
    const void* source = (const void*)G(src);
    const void* target = (const void*)G(dst);
    void* dirtyRegion = (void*)G(dirty);
    if (type == Iface::Device9 || type == Iface::SwapChain9 || type == Iface::Device8 || type == Iface::SwapChain8) {
        if (timed) timing.paceBegin = PresentTimingNow();
        if (type == Iface::Device9) PaceFullscreenPresent(object, timed ? &timing : nullptr);
        if (timed) timing.paceEnd = PresentTimingNow();
        const uint32_t slot = SlotOf(type, "Present");
        uint32_t hr;
        if (timed) timing.nativeBegin = PresentTimingNow();
        if (type == Iface::Device9 || type == Iface::SwapChain9)
            hr = HostCall<uint32_t>(object, slot, source, target, (void*)nullptr, dirtyRegion, flags);
        else
            hr = HostCall<uint32_t>(object, slot, source, target, (void*)nullptr, dirtyRegion);
        if (timed) timing.nativeEnd = PresentTimingNow();
        g_presentSeq.fetch_add(1, std::memory_order_release);
        if (timed) {
            GuestDeviceInfo info;
            {
                std::lock_guard<std::mutex> lock(g_devMutex);
                const auto& devices = (type == Iface::SwapChain9 || type == Iface::SwapChain8) ? g_swapchains : g_devices;
                const auto it = devices.find(object);
                if (it != devices.end()) info = it->second;
            }
            timing.object = self; timing.kind = (uint32_t)type;
            timing.width = info.width; timing.height = info.height; timing.windowed = info.windowed;
            timing.guestHz = info.refreshRate; timing.hostHz = g_hostRefresh.load();
            timing.interval = info.interval; timing.result = hr;
            RecordPresentTiming(timing);
        }
        return hr;
    }
    return kD3DERR_INVALIDCALL;
}

uint32_t GetSwapChain(uint32_t self, Iface deviceType, Iface chainType, uint32_t index, uint32_t guestOut) {
    void* device = HostOf(self);
    if (!device || !guestOut) return kD3DERR_INVALIDCALL;
    void* chain = nullptr;
    const uint32_t hr = HostCall<uint32_t>(device, SlotOf(deviceType, "GetSwapChain"), index, &chain);
    if (hr != kS_OK || !chain) {
        WriteGuest32(guestOut, 0);
        return hr;
    }
    {
        std::lock_guard<std::mutex> lock(g_devMutex);
        auto it = g_devices.find(device);
        if (it != g_devices.end()) g_swapchains[chain] = it->second;
    }
    WriteGuest32(guestOut, Wrap(chain, chainType));
    return kS_OK;
}

} // namespace

DXVK_HAND(IDirect3D9, CreateDevice) {
    return CreateDevice<GuestPresentParams9>(self, Iface::D3D9, Iface::Device9, a1, a2, a3, a4, a5, a6);
}
DXVK_HAND(IDirect3D8, CreateDevice) {
    return CreateDevice<GuestPresentParams8>(self, Iface::D3D8, Iface::Device8, a1, a2, a3, a4, a5, a6);
}
DXVK_HAND(IDirect3D8, GetAdapterCount) { return HostOf(self) ? 1 : 0; }
DXVK_HAND(IDirect3D9, GetAdapterCount) { return HostOf(self) ? 1 : 0; }
DXVK_HAND(IDirect3D8, GetAdapterIdentifier) {
    uint32_t hr = kD3DERR_INVALIDCALL;
    GetEmulatedAdapterIdentifier(self, a1, a2, a3, false, hr);
    return hr;
}
DXVK_HAND(IDirect3D9, GetAdapterIdentifier) {
    uint32_t hr = kD3DERR_INVALIDCALL;
    GetEmulatedAdapterIdentifier(self, a1, a2, a3, true, hr);
    return hr;
}

uint32_t Report60Hz(uint32_t hr, uint32_t guestMode) {
    uint8_t* mode = G(guestMode);
    if (hr == kS_OK && mode) *(uint32_t*)(mode + 8) = 60;
    return hr;
}

uint32_t GuestAdapterModeCount9(uint32_t self, uint32_t adapter, uint32_t format) {
    void* d3d = HostOf(self);
    return d3d ? (uint32_t)GuestModes(d3d, adapter, format).size() : 0;
}
uint32_t GuestEnumAdapterModes9(uint32_t self, uint32_t adapter, uint32_t format, uint32_t index, uint32_t out) {
    void* d3d = HostOf(self);
    uint8_t* mode = GuestPtr(out, sizeof(GuestMode));
    if (!d3d || !mode) return kD3DERR_INVALIDCALL;
    const auto& modes = GuestModes(d3d, adapter, format);
    if (index >= modes.size()) return kD3DERR_INVALIDCALL;
    std::memcpy(mode, &modes[index], sizeof(GuestMode));
    return kS_OK;
}
uint32_t ReportGuestMode9(uint32_t hr, uint32_t guestMode, void* fullscreenDevice, bool anyDevice) {
    uint8_t* mode = G(guestMode);
    if (hr != kS_OK || !mode) return hr;
    auto* m = (uint32_t*)mode;
    if (!m[2]) m[2] = 60;
    g_hostRefresh.store(std::max(g_hostRefresh.load(), m[2]));
    GuestDeviceInfo info;
    if ((fullscreenDevice || anyDevice) && FullscreenDevice(fullscreenDevice, info)) {
        m[0] = info.width;
        m[1] = info.height;
        if (info.refreshRate) m[2] = info.refreshRate;
        if (info.format) m[3] = info.format;
    }
    return hr;
}

DXVK_HAND(IDirect3D8, EnumAdapterModes) {
    void* d3d = HostOf(self);
    if (!d3d) return kD3DERR_INVALIDCALL;
    return Report60Hz(HostCall<uint32_t>(d3d, 7, a1, a2, G(a3)), a3);
}
DXVK_HAND(IDirect3D8, GetAdapterDisplayMode) {
    void* d3d = HostOf(self);
    if (!d3d) return kD3DERR_INVALIDCALL;
    return Report60Hz(HostCall<uint32_t>(d3d, 8, a1, G(a2)), a2);
}
DXVK_HAND(IDirect3DDevice8, GetAvailableTextureMem) { return 128u << 20; }
DXVK_HAND(IDirect3DDevice9, GetAvailableTextureMem) { return 128u << 20; }
DXVK_HAND(IDirect3D9, GetAdapterMonitor) { return kPrimaryMonitor; }
DXVK_HAND(IDirect3D8, GetAdapterMonitor) { return kPrimaryMonitor; }
DXVK_HAND(IDirect3D9, RegisterSoftwareDevice) { return kD3DERR_NOTAVAILABLE; }
DXVK_HAND(IDirect3D8, RegisterSoftwareDevice) { return kD3DERR_NOTAVAILABLE; }

DXVK_HAND(IDirect3DDevice9, Reset) { return Reset<GuestPresentParams9>(self, Iface::Device9, a1); }
DXVK_HAND(IDirect3DDevice8, Reset) { return Reset<GuestPresentParams8>(self, Iface::Device8, a1); }
DXVK_HAND(IDirect3DDevice9, Present) { return Present(self, Iface::Device9, a1, a2, a4); }
DXVK_HAND(IDirect3DDevice8, Present) { return Present(self, Iface::Device8, a1, a2, a4); }
DXVK_HAND(IDirect3DSwapChain9, Present) { return Present(self, Iface::SwapChain9, a1, a2, a4, a5); }
DXVK_HAND(IDirect3DSwapChain8, Present) { return Present(self, Iface::SwapChain8, a1, a2, a4); }
DXVK_HAND(IDirect3DDevice9, GetSwapChain) {
    return GetSwapChain(self, Iface::Device9, Iface::SwapChain9, a1, a2);
}
DXVK_HAND(IDirect3DDevice9, CreateAdditionalSwapChain) {
    return CreateAdditionalSwapChain<GuestPresentParams9>(self, Iface::Device9, Iface::SwapChain9, a1, a2);
}
DXVK_HAND(IDirect3DDevice8, CreateAdditionalSwapChain) {
    return CreateAdditionalSwapChain<GuestPresentParams8>(self, Iface::Device8, Iface::SwapChain8, a1, a2);
}
DXVK_HAND(IDirect3DDevice9, GetCreationParameters) { return GetCreationParameters(self, Iface::Device9, a1); }
DXVK_HAND(IDirect3DDevice8, GetCreationParameters) { return GetCreationParameters(self, Iface::Device8, a1); }
DXVK_HAND(IDirect3DDevice9, ProcessVertices) {
    return ProcessVertices(self, Iface::Device9, a1, a2, a3, a4, a5, a6, false);
}
DXVK_HAND(IDirect3DDevice8, ProcessVertices) {
    return ProcessVertices(self, Iface::Device8, a1, a2, a3, a4, 0, a5, true);
}
DXVK_HAND(IDirect3DDevice9, GetNPatchMode) { return 0; }

DXVK_HAND(IDirect3DSwapChain9, GetPresentParameters) {
    void* swapChain = HostOf(self);
    if (!swapChain || !a1) return kD3DERR_INVALIDCALL;
    HostPresentParams9 hp{};
    const uint32_t hr = HostCall<uint32_t>(swapChain, SlotOf(Iface::SwapChain9, "GetPresentParameters"),
                                           (void*)&hp);
    if (hr != kS_OK) return hr;
    void* device = nullptr;
    HostCall<uint32_t>(swapChain, SlotOf(Iface::SwapChain9, "GetDevice"), &device);
    GuestDeviceInfo info = device ? InfoFor(device) : GuestDeviceInfo{};
    if (device) HostRelease(device);
    GuestPresentParams9 gp;
    ToGuest(hp, info, gp);
    WriteParams(a1, gp);
    return kS_OK;
}

DXVK_HAND(IDirect3DSurface9, GetContainer) { return GetContainer(self, a1, a2); }
DXVK_HAND(IDirect3DSurface8, GetContainer) { return GetContainer(self, a1, a2); }
DXVK_HAND(IDirect3DVolume9, GetContainer) { return GetContainer(self, a1, a2); }
DXVK_HAND(IDirect3DVolume8, GetContainer) { return GetContainer(self, a1, a2); }
DXVK_HAND(IDirect3DSurface9, GetDC) { return kD3DERR_INVALIDCALL; }
DXVK_HAND(IDirect3DSurface9, ReleaseDC) { return kD3DERR_INVALIDCALL; }

#define DXVK_SURFACE_LOCKS(IFACE)                                                             \
    DXVK_HAND(IFACE, LockRect) {                                                              \
        void* surf = HostOf(self);                                                            \
        return surf ? Locks::LockSurface(TypeOf(self), surf, a1, a2, a3) : kD3DERR_INVALIDCALL; \
    }                                                                                         \
    DXVK_HAND(IFACE, UnlockRect) {                                                            \
        void* surf = HostOf(self);                                                            \
        return surf ? Locks::UnlockSurface(TypeOf(self), surf) : kD3DERR_INVALIDCALL;         \
    }
DXVK_SURFACE_LOCKS(IDirect3DSurface9)
DXVK_SURFACE_LOCKS(IDirect3DSurface8)

#define DXVK_VOLUME_LOCKS(IFACE)                                                              \
    DXVK_HAND(IFACE, LockBox) {                                                               \
        void* vol = HostOf(self);                                                             \
        return vol ? Locks::LockVolume(TypeOf(self), vol, a1, a2, a3) : kD3DERR_INVALIDCALL;  \
    }                                                                                         \
    DXVK_HAND(IFACE, UnlockBox) {                                                             \
        void* vol = HostOf(self);                                                             \
        return vol ? Locks::UnlockVolume(TypeOf(self), vol) : kD3DERR_INVALIDCALL;            \
    }
DXVK_VOLUME_LOCKS(IDirect3DVolume9)
DXVK_VOLUME_LOCKS(IDirect3DVolume8)

#define DXVK_TEXTURE_LOCKS(IFACE, SURFACE)                                                    \
    DXVK_HAND(IFACE, LockRect) {                                                              \
        return WithSubresource(self, "GetSurfaceLevel", Iface::SURFACE,                       \
            [&](Iface t, void* s) { return Locks::LockSurface(t, s, a2, a3, a4); }, a1);      \
    }                                                                                         \
    DXVK_HAND(IFACE, UnlockRect) {                                                            \
        return WithSubresource(self, "GetSurfaceLevel", Iface::SURFACE,                       \
            [&](Iface t, void* s) { return Locks::UnlockSurface(t, s); }, a1);                \
    }
DXVK_TEXTURE_LOCKS(IDirect3DTexture9, Surface9)
DXVK_TEXTURE_LOCKS(IDirect3DTexture8, Surface8)

#define DXVK_CUBE_LOCKS(IFACE, SURFACE)                                                       \
    DXVK_HAND(IFACE, LockRect) {                                                              \
        return WithSubresource(self, "GetCubeMapSurface", Iface::SURFACE,                     \
            [&](Iface t, void* s) { return Locks::LockSurface(t, s, a3, a4, a5); }, a1, a2, true); \
    }                                                                                         \
    DXVK_HAND(IFACE, UnlockRect) {                                                            \
        return WithSubresource(self, "GetCubeMapSurface", Iface::SURFACE,                     \
            [&](Iface t, void* s) { return Locks::UnlockSurface(t, s); }, a1, a2, true);      \
    }
DXVK_CUBE_LOCKS(IDirect3DCubeTexture9, Surface9)
DXVK_CUBE_LOCKS(IDirect3DCubeTexture8, Surface8)

#define DXVK_VOLUME_TEXTURE_LOCKS(IFACE, VOLUME)                                              \
    DXVK_HAND(IFACE, LockBox) {                                                               \
        return WithSubresource(self, "GetVolumeLevel", Iface::VOLUME,                         \
            [&](Iface t, void* v) { return Locks::LockVolume(t, v, a2, a3, a4); }, a1);       \
    }                                                                                         \
    DXVK_HAND(IFACE, UnlockBox) {                                                             \
        return WithSubresource(self, "GetVolumeLevel", Iface::VOLUME,                         \
            [&](Iface t, void* v) { return Locks::UnlockVolume(t, v); }, a1);                 \
    }
DXVK_VOLUME_TEXTURE_LOCKS(IDirect3DVolumeTexture9, Volume9)
DXVK_VOLUME_TEXTURE_LOCKS(IDirect3DVolumeTexture8, Volume8)

#define DXVK_BUFFER_LOCKS(IFACE)                                                              \
    DXVK_HAND(IFACE, Lock) {                                                                  \
        void* buf = HostOf(self);                                                             \
        return buf ? Locks::LockBuffer(TypeOf(self), self, buf, a1, a2, a3, a4)               \
                   : kD3DERR_INVALIDCALL;                                                     \
    }                                                                                         \
    DXVK_HAND(IFACE, Unlock) {                                                                \
        void* buf = HostOf(self);                                                             \
        return buf ? Locks::UnlockBuffer(TypeOf(self), self, buf)                             \
                   : kD3DERR_INVALIDCALL;                                                     \
    }
DXVK_BUFFER_LOCKS(IDirect3DVertexBuffer9)
DXVK_BUFFER_LOCKS(IDirect3DIndexBuffer9)
DXVK_BUFFER_LOCKS(IDirect3DVertexBuffer8)
DXVK_BUFFER_LOCKS(IDirect3DIndexBuffer8)

uint32_t __stdcall GuestDirect3DCreate9(uint32_t sdkVersion) {
    using Fn = void* (*)(uint32_t);
    auto create = (Fn)DxvkHost::GetProc(DxvkHost::Api::D3D9, "Direct3DCreate9");
    DxvkHost::BeginInstanceCreation();
    void* d3d = create ? create(sdkVersion) : nullptr;
    DxvkHost::EndInstanceCreation();
    if (d3d) PrepareVtables(false);
    LOG_INFO << "[DXVK] Direct3DCreate9(0x" << std::hex << sdkVersion << std::dec << ") -> "
             << (d3d ? "ok" : "NULL") << std::endl;
    return d3d ? Wrap(d3d, Iface::D3D9) : 0;
}
uint32_t __stdcall GuestDirect3DCreate9Ex(uint32_t, uint32_t ppD3D) {
    WriteGuest32(ppD3D, 0);
    return kE_NOTIMPL;
}
uint32_t __stdcall GuestDirect3DCreate8(uint32_t sdkVersion) {
    using Fn = void* (*)(uint32_t);
    auto create = (Fn)DxvkHost::GetProc(DxvkHost::Api::D3D8, "Direct3DCreate8");
    DxvkHost::BeginInstanceCreation();
    void* d3d = create ? create(sdkVersion) : nullptr;
    DxvkHost::EndInstanceCreation();
    if (d3d) PrepareVtables(true);
    LOG_INFO << "[DXVK] Direct3DCreate8(" << sdkVersion << ") -> " << (d3d ? "ok" : "NULL") << std::endl;
    return d3d ? Wrap(d3d, Iface::D3D8) : 0;
}
uint32_t __stdcall GuestD3DPERF_BeginEvent(uint32_t, uint32_t) { return 0; }
uint32_t __stdcall GuestD3DPERF_EndEvent() { return 0; }
uint32_t __stdcall GuestD3DPERF_SetMarker(uint32_t, uint32_t) { return 0; }
uint32_t __stdcall GuestD3DPERF_SetRegion(uint32_t, uint32_t) { return 0; }
uint32_t __stdcall GuestD3DPERF_QueryRepeatFrame() { return 0; }
uint32_t __stdcall GuestD3DPERF_SetOptions(uint32_t) { return 0; }
uint32_t __stdcall GuestD3DPERF_GetStatus() { return 0; }
uint32_t __stdcall GuestDebugSetMute() { return 0; }

static uint32_t ValidateShaderVersion(uint32_t code, uint32_t caps, uint32_t capsVersionOffset,
                                      bool (*supported)(uint32_t), uint32_t returnError, uint32_t errors) {
    const char* message = "";
    uint32_t hr = 0x80004005;
    const uint32_t version = code ? ReadGuest32(code) : 0;
    if (!code) message = "Invalid code pointer.\n";
    else if (!supported(version)) message = "Unsupported shader version.\n";
    else if (caps && version > ReadGuest32(caps + capsVersionOffset))
        message = "Shader version not supported by caps.\n";
    else hr = 0;
    if (!returnError) message = "";
    if (errors) {
        Ctx* c = CurrentCtx();
        const uint32_t size = (uint32_t)strlen(message) + 1;
        const uint32_t buf = c ? win32_guest_alloc(c, size) : 0;
        if (buf) {
            if (uint8_t* p = GuestPtr(buf, size)) std::memcpy(p, message, size);
        }
        WriteGuest32(errors, buf);
    }
    return hr;
}
uint32_t __stdcall GuestValidateVertexShader(uint32_t code, uint32_t, uint32_t caps,
                                             uint32_t returnError, uint32_t errors) {
    return ValidateShaderVersion(code, caps, 49 * 4,
        [](uint32_t v) { return v == 0xFFFE0101u || v == 0xFFFE0100u; }, returnError, errors);
}
uint32_t __stdcall GuestValidatePixelShader(uint32_t code, uint32_t caps, uint32_t returnError,
                                            uint32_t errors) {
    if (!code) return 0x80004005;
    return ValidateShaderVersion(code, caps, 51 * 4,
        [](uint32_t v) { return v >= 0xFFFF0100u && v <= 0xFFFF0104u; }, returnError, errors);
}

} // namespace DxvkBridge
