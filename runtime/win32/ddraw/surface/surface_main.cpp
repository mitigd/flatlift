#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "diagnostics/PerfCounters.h"
#include <chrono>
#include <cstring>
#include "../user32/wm/Common/IpcPerf.h"
#include "surface_main.h"
#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "d3d_internal.h"
#include "presentation_viewport.h"
#include "boundary.hpp"
#include "diagnostics/log.h"
#include <cstdlib>
#include <iostream>
#include <cstring>
#include <cstdint>
#include <stdint.h>
#include <thread>
#include <mutex>
#include "ddraw_errors.h"

namespace DDraw {

static int s_nextSurfaceHostId = 1;

DDraw::Guest* DDrawSurfaceInternal::s_engine = nullptr;
std::map<uint32_t, InternalSurface> DDrawSurfaceInternal::s_surfaces;
std::map<uint32_t, uint32_t> DDrawSurfaceInternal::s_surfaceWrappers;
uint32_t DDrawSurfaceInternal::s_primarySurface = 0;
uint32_t DDrawSurfaceInternal::s_lastTouchedSurface = 0;
uint64_t DDrawSurfaceInternal::s_lastPrimaryFlipTicks = 0;

void DDrawSurfaceInternal::Initialize(DDraw::Guest* engine) {
    s_engine = engine;
}
void DDrawSurfaceInternal::RegisterSurface(uint32_t guestAddr, const InternalSurface& surface) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    // Assign a stable host-side ID and detect duplicate guest addresses
    auto it = s_surfaces.find(guestAddr);
    if (it != s_surfaces.end()) {
        LOG_INFO << "[DDrawDiag] RegisterSurface COLLISION: guestAddr 0x" << std::hex << guestAddr
                  << " already registered as hostId=" << std::dec << it->second.hostId
                  << " (old caps=0x" << std::hex << it->second.ddsCaps << " new caps=0x" << surface.ddsCaps << ")" << std::dec << std::endl;
    }
    // One copy (the surface's pixel shadow is the whole buffer, 256 KB for a texture).
    InternalSurface& s = s_surfaces[guestAddr] = surface;
    s.hostId = s_nextSurfaceHostId++;
    if (surface.isPrimary) {
        LOG_INFO << "[DDrawSurfaceInternal] Registered PRIMARY surface at 0x" << std::hex << guestAddr << std::dec << std::endl;
        // A primary sharing the live one's screen buffer leaves the presented
        // primary as it is; it is the same screen.
        const InternalSurface* current = (s_primarySurface && s_primarySurface != guestAddr) ? GetSurface(s_primarySurface) : nullptr;
        if (!current || current->released || !current->isPrimary || current->guestBufferAddr != s.guestBufferAddr)
            s_primarySurface = guestAddr;
    } else {
        LOG_INFO << "[DDrawSurfaceInternal] Registered surface at 0x" << std::hex << guestAddr << std::dec
                  << " (" << surface.width << "x" << surface.height << "@" << surface.bpp << ")" << std::endl;
    }
    LOG_INFO << "[DDrawDiag] RegisterSurface guest=0x" << std::hex << guestAddr
             << " hostId=" << std::dec << s.hostId
             << " " << (s.isPrimary ? "PRIMARY" : (s.isBackBuffer ? "BACKBUF" : "OFFSCRN"))
             << " " << s.width << "x" << s.height << "@" << s.bpp
             << " caps=0x" << std::hex << s.ddsCaps
             << " backBuf=0x" << s.backBufferAddr << std::dec << std::endl;
}
void DDrawSurfaceInternal::SetBackBuffer(uint32_t surfaceAddr, uint32_t backBufferAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(surfaceAddr);
    if (surface) {
        surface->backBufferAddr = backBufferAddr;
    }
}
// Resolve a potentially-wrapped surface addr to the underlying real addr.
// Wrappers (created by QueryInterface) live in s_surfaceWrappers, not s_surfaces.
static uint32_t ResolveSurfaceAddr(uint32_t addr) {
    auto& wrappers = DDrawSurfaceInternal::GetSurfaceWrappers();
    auto wit = wrappers.find(addr);
    if (wit != wrappers.end()) {
        LOG_INFO << "[DDrawSurfaceInternal] Resolved wrapper 0x" << std::hex << addr
                 << " -> 0x" << wit->second << std::dec << std::endl;
        return wit->second;
    }
    return addr;
}

uint32_t DDrawSurfaceInternal::GetPrimarySurface() {
    // Resolve wrapper: s_primarySurface may point to a QueryInterface wrapper
    // addr that is not in s_surfaces (only in s_surfaceWrappers).
    uint32_t resolved = (s_primarySurface != 0) ? ResolveSurfaceAddr(s_primarySurface) : s_primarySurface;
    if (resolved != 0) {
        auto it = s_surfaces.find(resolved);
        if (it != s_surfaces.end() && it->second.isPrimary && !it->second.released) {
            // Keep s_primarySurface pointing to the REAL address from now on
            if (s_primarySurface != resolved) {
                s_primarySurface = resolved;
            }
            return resolved;
        }
    }

    for (const auto& pair : s_surfaces) {
        if (pair.second.isPrimary && !pair.second.released) {
            s_primarySurface = pair.first;
            LOG_INFO << "[DDrawSurfaceInternal] Recovered PRIMARY surface at 0x"
                     << std::hex << s_primarySurface << std::dec << std::endl;
            return s_primarySurface;
        }
    }

    s_primarySurface = 0;
    return 0;
}

uint32_t DDrawSurfaceInternal::LivePrimaryBufferFor(uint32_t width, uint32_t height, uint32_t bpp, uint32_t pitch) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    for (const auto& [addr, s] : s_surfaces) {
        if (s.isPrimary && !s.released && !s.userMemory && s.guestBufferAddr && s.width == width &&
            s.height == height && s.bpp == bpp && s.pitch == pitch)
            return s.guestBufferAddr;
    }
    return 0;
}

bool DDrawSurfaceInternal::ClaimPrimaryDirty(uint32_t primaryAddr) {
    InternalSurface* primary = GetSurface(primaryAddr);
    if (!primary) return false;
    bool dirty = primary->isDirty.exchange(false, std::memory_order_relaxed);
    // Drawing through another primary on the same screen buffer is drawing to
    // this screen too.
    for (auto& [addr, s] : s_surfaces) {
        if (addr == primaryAddr || !s.isPrimary || s.released || s.guestBufferAddr != primary->guestBufferAddr) continue;
        if (s.isDirty.exchange(false, std::memory_order_relaxed)) dirty = true;
    }
    return dirty;
}

uint64_t DDrawSurfaceInternal::GetVideoMemoryUsage(uint32_t requestedCaps) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());

    uint64_t usage = 0;
    for (const auto& entry : s_surfaces) {
        const InternalSurface& surface = entry.second;
        // Released surfaces stay in the table; they no longer hold video memory.
        if (surface.released) continue;
        // GetAvailableVidMem's DDSCAPS argument is a filter.  A surface must
        // contain every requested capability to be part of the returned heap.
        if (requestedCaps != 0 &&
            (surface.ddsCaps & requestedCaps) != requestedCaps) {
            continue;
        }

        // The guest pixel buffer is the allocation this implementation makes
        // for each DirectDraw surface.  Use pitch rather than width so padded
        // scanlines are represented accurately.
        usage += static_cast<uint64_t>(surface.pitch) * surface.height;
    }
    return usage;
}

// Every surface one CreateSurface made: the chain off backBufferAddr (flip
// chain or mip levels) and, for a cube map, each face with its own chain.
std::vector<uint32_t> DDrawSurfaceInternal::CreatedTogether(uint32_t root) {
    // Once SetCreationVersion has run, members name their root (complexRoot):
    // only those count, not surfaces linked later by AddAttachedSurface (which
    // shares backBufferAddr and can even form a cycle).
    InternalSurface* r = GetSurface(root);
    const bool recorded = r && r->refsInitialized;
    std::vector<uint32_t> out;
    auto chain = [&](uint32_t top) {
        for (uint32_t addr = top; addr;) {
            if (std::find(out.begin(), out.end(), addr) != out.end()) break; // cycle
            InternalSurface* s = GetSurface(addr);
            if (!s) break;
            if (addr != root && recorded && s->complexRoot != root) break;
            out.push_back(addr);
            addr = s->backBufferAddr;
        }
    };
    chain(root);
    if (r)
        for (uint32_t face : r->cubeFaces)
            if (face) chain(face);
    return out;
}

void DDrawSurfaceInternal::SetParent(uint32_t surface, uint32_t ddraw) {
    for (uint32_t addr : CreatedTogether(surface))
        if (InternalSurface* s = GetSurface(addr)) s->parentDDAddr = ddraw;
}

// Also starts the COM identity: the creator holds one reference on the root's
// base interface; the rest of the set lives as long as the root.
void DDrawSurfaceInternal::SetCreationVersion(uint32_t surface, int version) {
    for (uint32_t addr : CreatedTogether(surface)) {
        InternalSurface* s = GetSurface(addr);
        if (!s) continue;
        s->ddVersion = version;
        s->complexRoot = addr == surface ? 0 : surface;
        s->released = false;
    }
    if (InternalSurface* root = GetSurface(surface)) {
        root->refs[BaseVersion(*root)] = 1;
        root->refsInitialized = true;
    }
}

int DDrawSurfaceInternal::BaseVersion(const InternalSurface& s) {
    return s.ddVersion == 4 ? 4 : s.ddVersion == 7 ? 7 : 1;
}

static uint32_t* WrapperSlot(InternalSurface& s, int version) {
    switch (version) {
    case 1: return &s.wrapperV1;
    case 2: return &s.wrapperV2;
    case 3: return &s.wrapperV3;
    case 4: return &s.wrapperV4;
    case 7: return &s.wrapperV7;
    default: return nullptr;
    }
}

uint32_t DDrawSurfaceInternal::InterfaceFor(uint32_t surfAddr, int version) {
    auto wit = s_surfaceWrappers.find(surfAddr);
    if (wit != s_surfaceWrappers.end()) surfAddr = wit->second;
    InternalSurface* s = GetSurface(surfAddr);
    if (!s) return 0;
    if (version == BaseVersion(*s)) return surfAddr;
    uint32_t* slot = WrapperSlot(*s, version);
    if (!slot) return 0;
    if (!*slot) {
        const uint32_t wrapper = ::guest::alloc(8);
        switch (version) {
        case 1: CreateIDirectDrawSurfaceV1(wrapper); break;
        case 2: CreateIDirectDrawSurfaceV2(wrapper); break;
        case 3: CreateIDirectDrawSurfaceV3(wrapper); break;
        case 4: CreateIDirectDrawSurfaceV4(wrapper); break;
        default: CreateIDirectDrawSurfaceV7(wrapper); break;
        }
        s_engine->Write32(wrapper + 4, surfAddr);
        s_surfaceWrappers[wrapper] = surfAddr;
        s = GetSurface(surfAddr); // registering may not move it, but stay safe
        *WrapperSlot(*s, version) = wrapper;
    }
    return *WrapperSlot(*s, version);
}

// The surface and version an interface pointer stands for.
static InternalSurface* ResolveIface(uint32_t iface, uint32_t& base, int& version) {
    auto& wrappers = DDrawSurfaceInternal::GetSurfaceWrappers();
    auto wit = wrappers.find(iface);
    base = wit != wrappers.end() ? wit->second : iface;
    InternalSurface* s = DDrawSurfaceInternal::GetSurface(base);
    if (!s) return nullptr;
    version = DDrawSurfaceInternal::BaseVersion(*s);
    if (iface != base) {
        const int versions[5] = {1, 2, 3, 4, 7};
        for (int v : versions)
            if (*WrapperSlot(*s, v) == iface) version = v;
    }
    return s;
}

static bool AllCountsZero(const InternalSurface& s) {
    for (uint32_t r : s.refs) if (r) return false;
    return s.gammaRefs == 0;
}

// Released surfaces' guest buffers, reused only after kSurfaceBufferQuarantine:
// a game that touches a surface just after its last Release (one Release too
// many, a stale pointer for a frame) still sees its own pixels, while a game
// streaming textures no longer grows the guest heap by every texture it loads.
namespace {
struct FreeSurfaceBuffer {
    uint32_t addr = 0, bytes = 0;
    uint32_t owner = 0;  // the released surface whose buffer this was
    std::chrono::steady_clock::time_point releasedAt;
};
std::vector<FreeSurfaceBuffer> s_freeSurfaceBuffers;
constexpr auto kSurfaceBufferQuarantine = std::chrono::seconds(3);
}  // namespace

uint32_t DDrawSurfaceInternal::AllocSurfaceBuffer(uint32_t bytes) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    const auto now = std::chrono::steady_clock::now();
    size_t best = SIZE_MAX;
    for (size_t i = 0; i < s_freeSurfaceBuffers.size(); i++) {
        const FreeSurfaceBuffer& f = s_freeSurfaceBuffers[i];
        // Same size, or up to a quarter larger, and out of quarantine.
        if (f.bytes < bytes || f.bytes > bytes + bytes / 4 || now - f.releasedAt < kSurfaceBufferQuarantine) continue;
        if (best == SIZE_MAX || f.bytes < s_freeSurfaceBuffers[best].bytes) best = i;
        if (f.bytes == bytes) break;
    }
    while (best != SIZE_MAX) {
        const FreeSurfaceBuffer f = s_freeSurfaceBuffers[best];
        s_freeSurfaceBuffers[best] = s_freeSurfaceBuffers.back();
        s_freeSurfaceBuffers.pop_back();
        // The owner came back to life (AddRef after release, SetCreationVersion):
        // its buffer is in use again.
        const InternalSurface* owner = GetSurface(f.owner);
        if (owner && (!owner->released || owner->guestBufferAddr != f.addr)) break;
        uint8_t* p = s_engine ? s_engine->GetPointer(f.addr) : nullptr;
        if (!p) break;
        std::memset(p, 0, f.bytes);
        if (InternalSurface* o = GetSurface(f.owner)) o->guestBufferBytes = 0;  // no longer its own
        return f.addr;
    }
    return ::guest::alloc(bytes);
}

// The root's last reference went: everything created with it goes. Host
// records stay (a game releasing once too often keeps working); the surfaces
// are hidden and detached, their host pixel copies dropped, and their guest
// buffers queued for reuse after a quarantine.
static void RecycleSurfaceMemory(InternalSurface& s, uint32_t addr) {
    std::vector<uint8_t>().swap(s.pixels);
    std::vector<uint8_t>().swap(s.rgbaCachedPixels);
    if (s.userMemory || !s.guestBufferAddr || !s.guestBufferBytes) return;
    // A primary's screen buffer that another live primary shares passes to it.
    if (s.isPrimary) {
        for (auto& [otherAddr, other] : DDrawSurfaceInternal::GetSurfaces()) {
            if (otherAddr == addr || other.released || !other.isPrimary || other.guestBufferAddr != s.guestBufferAddr) continue;
            other.guestBufferBytes = s.guestBufferBytes;
            s.guestBufferBytes = 0;
            return;
        }
    }
    s_freeSurfaceBuffers.push_back({s.guestBufferAddr, s.guestBufferBytes, addr, std::chrono::steady_clock::now()});
}

static void ReleaseSurfaceSet(uint32_t root) {
    const std::vector<uint32_t> set = DDrawSurfaceInternal::CreatedTogether(root);
    LOG_INFO << "[DDrawSurfaceInternal] Released surface 0x" << std::hex << root << std::dec
             << " (" << set.size() << " with its chain/faces)" << std::endl;
    std::vector<uint32_t> attachedToRelease;
    for (uint32_t addr : set) {
        InternalSurface* s = DDrawSurfaceInternal::GetSurface(addr);
        if (!s || s->released) continue;
        s->released = true;
        if (s->clipperAddr) DDrawSurfaceInternal::SetClipper(addr, 0);
        if (s->paletteAddr) DDrawSurfaceInternal::SetPalette(addr, 0);
        if (s->zBufferIface) {
            attachedToRelease.push_back(s->zBufferIface);
            s->zBufferIface = 0;
            s->zBufferAddr = 0;
        }
        if (s->backBufferAddr) {
            InternalSurface* child = DDrawSurfaceInternal::GetSurface(s->backBufferAddr);
            if (child && child->complexRoot == 0 && child->attachedBackBufferIface) {
                attachedToRelease.push_back(child->attachedBackBufferIface);
                s->backBufferAddr = child->backBufferAddr;
                child->backBufferAddr = 0;
                child->attachedBackBufferIface = 0;
                child->isBackBuffer = false;
            }
        }
    }
    // A DX3 device is part of its surface: going with it, it releases the
    // viewports added to it (ddraw1 test_viewport_object).
    std::vector<uint32_t> devicesGone;
    for (uint32_t addr : set) {
        InternalSurface* s = DDrawSurfaceInternal::GetSurface(addr);
        if (s && s->device1Iface) devicesGone.push_back(DDraw::Host::GetEngine()->Read32(s->device1Iface + 4));
    }
    for (uint32_t dev : devicesGone) if (dev) DeviceReleaseViewports(dev, 1);
    // Stored IUnknowns are released through guest code, which may re-enter.
    for (uint32_t addr : set) DDrawSurfaceInternal::ReleasePrivateData(addr);
    for (uint32_t iface : attachedToRelease) DDrawSurfaceInternal::SurfaceRelease(iface);
    // The creating IDirectDraw4/7 interface's reference (dsurface GetDDInterface_4/7).
    InternalSurface* r = DDrawSurfaceInternal::GetSurface(root);
    if (r && r->heldDDraw) {
        const uint32_t dd = r->heldDDraw;
        r->heldDDraw = 0;
        DDraw::MyDD_Release((void*)(uintptr_t)dd);
    }
    for (uint32_t addr : set) {
        InternalSurface* s = DDrawSurfaceInternal::GetSurface(addr);
        if (s && s->released) RecycleSurfaceMemory(*s, addr);
    }
}

uint32_t DDrawSurfaceInternal::SurfaceAddRef(uint32_t iface) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    uint32_t base = 0;
    int version = 1;
    InternalSurface* s = ResolveIface(iface, base, version);
    if (!s) return 0;
    if (s->released) LOG_INFO << "[DDrawSurfaceInternal] AddRef on released surface 0x" << std::hex << base << std::dec << std::endl;
    return ++s->refs[version];
}

uint32_t DDrawSurfaceInternal::SurfaceRelease(uint32_t iface) {
    uint32_t base = 0, root = 0, ref = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
        int version = 1;
        InternalSurface* s = ResolveIface(iface, base, version);
        if (!s) return 0;
        if (s->refs[version] == 0) {
            LOG_INFO << "[DDrawSurfaceInternal] Release of surface 0x" << std::hex << base << std::dec
                     << " v" << version << " with no references" << std::endl;
            return 0;
        }
        ref = --s->refs[version];
        if (ref == 0 && !s->complexRoot && !s->released && AllCountsZero(*s)) root = base;
    }
    if (root) ReleaseSurfaceSet(root);
    return ref;
}

uint32_t DDrawSurfaceInternal::GammaAddRef(uint32_t surfAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* s = GetSurface(surfAddr);
    return s ? ++s->gammaRefs : 0;
}

uint32_t DDrawSurfaceInternal::GammaRelease(uint32_t surfAddr) {
    uint32_t root = 0, ref = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
        InternalSurface* s = GetSurface(surfAddr);
        if (!s || s->gammaRefs == 0) return 0;
        ref = --s->gammaRefs;
        if (ref == 0 && !s->complexRoot && !s->released && AllCountsZero(*s))
            root = s_surfaceWrappers.count(surfAddr) ? s_surfaceWrappers[surfAddr] : surfAddr;
    }
    if (root) ReleaseSurfaceSet(root);
    return ref;
}

bool DDrawSurfaceInternal::IsReleased(uint32_t surfAddr) {
    InternalSurface* s = GetSurface(surfAddr);
    return s && s->released;
}

int DDrawSurfaceInternal::GetGDISurface(uint32_t ddraw, uint32_t outAddr) {
    if (!outAddr || !s_engine) return DDERR_INVALIDPARAMS;
    uint32_t primary = 0;
    for (const auto& kv : s_surfaces) {
        if (!kv.second.isPrimary || kv.second.released) continue;
        if (DirectDrawRoot(kv.second.parentDDAddr) == DirectDrawRoot(ddraw)) { primary = kv.first; break; }
        if (!primary) primary = kv.first;
    }
    s_engine->Write32(outAddr, primary);
    if (!primary) return DDERR_NOTFOUND;
    DDraw::MyDD_AddRef((void*)(uintptr_t)primary);
    return DD_OK;
}

InternalSurface* DDrawSurfaceInternal::GetSurface(uint32_t guestAddr) {
    auto wit = s_surfaceWrappers.find(guestAddr);
    if (wit != s_surfaceWrappers.end()) {
        guestAddr = wit->second;
    }
    auto it = s_surfaces.find(guestAddr);
    if (it != s_surfaces.end()) {
        return &it->second;
    }
    return nullptr;
}

// Read a RECT (4 × int32) from guest memory; returns false if unavailable
static bool ReadGuestRect(DDraw::Guest* engine, void* lpRect, int32_t& x, int32_t& y, int32_t& w, int32_t& h) {
    if (!engine || !lpRect) return false;
    uint8_t* ptr = engine->GetPointer((uint32_t)(uintptr_t)lpRect);
    if (!ptr) return false;
    int32_t left = *(int32_t*)(ptr + 0);
    int32_t top = *(int32_t*)(ptr + 4);
    int32_t right = *(int32_t*)(ptr + 8);
    int32_t bottom = *(int32_t*)(ptr + 12);
    x = left;
    y = top;
    w = (right > left) ? (right - left) : 1;
    h = (bottom > top) ? (bottom - top) : 1;
    return true;
}

int DDrawSurfaceInternal::Lock(uint32_t guestSurfAddr, InternalSurfaceDesc& desc, uint32_t dwFlags, void* lpDestRect) {
    DDrawInternal::ServiceHostEvents();
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    D3DInternal::OnRenderTargetAccess(guestSurfAddr);
    if (!surface) {
        LOG_INFO << "[DDrawSurfaceInternal] Lock FAILED: surface 0x" << std::hex << guestSurfAddr << " not found" << std::dec << std::endl;
        return 0x80004005;
    }
    // Lost surface check
    if (surface->isLost) {
        LOG_INFO << "[DDrawSurfaceInternal] Lock FAILED: surface is lost" << std::endl;
        return DDERR_SURFACELOST;
    }
    // Surface already locked or has an active DC? Return BUSY
    if (surface->locked || surface->activeDC != 0) {
        LOG_INFO << "[DDrawSurfaceInternal] Lock FAILED: surface busy" << std::endl;
        return DDERR_SURFACEBUSY;
    }
    constexpr uint32_t kDDSCAPS_TEXTURE = 0x00001000;
    constexpr uint32_t kDDSCAPS_VIDEOMEMORY = 0x00004000;
    constexpr uint32_t kDDSCAPS2_MANAGED = 0x00000010 | 0x00020000;
    const bool ignoreRect = surface->ddVersion == 7 && (surface->ddsCaps & kDDSCAPS_TEXTURE) &&
                            (!(surface->ddsCaps & kDDSCAPS_VIDEOMEMORY) || (surface->ddsCaps2 & kDDSCAPS2_MANAGED));
    if (lpDestRect && s_engine && !ignoreRect) {
        const uint8_t* rptr = s_engine->GetPointer((uint32_t)(uintptr_t)lpDestRect);
        if (!rptr) return DDERR_INVALIDPARAMS;
        const int32_t left = *(const int32_t*)(rptr + 0);
        const int32_t top = *(const int32_t*)(rptr + 4);
        const int32_t right = *(const int32_t*)(rptr + 8);
        const int32_t bottom = *(const int32_t*)(rptr + 12);
        if (left < 0 || top < 0 || right > (int32_t)surface->width || bottom > (int32_t)surface->height ||
            left > right || top > bottom) {
            return DDERR_INVALIDPARAMS;
        }
    }
    s_lastTouchedSurface = guestSurfAddr;
    LOG_INFO << "[DDrawSurfaceInternal] Lock ENTER surf=0x" << std::hex << guestSurfAddr
             << " isPrimary=" << surface->isPrimary << " isBackBuf=" << surface->isBackBuffer
             << " guestBuf=0x" << surface->guestBufferAddr << std::dec
             << " size=" << surface->width << "x" << surface->height
             << " bpp=" << surface->bpp << " pitch=" << surface->pitch
             << " dwFlags=0x" << std::hex << dwFlags << std::dec << std::endl;

    desc.dwSize = sizeof(desc);
    // Windows Lock does not set DDSD_LPSURFACE (0x800) in dwFlags even though
    // lpSurface is populated (ddraw4/7 test_yuv_blit, SetSurfaceDesc/Lock tests).
    desc.dwFlags = 0x0000100F; // PIXELFORMAT | CAPS | PITCH | HEIGHT | WIDTH
    desc.dwWidth = surface->width;
    desc.dwHeight = surface->height;
    desc.lPitch = surface->pitch;
    desc.lpSurface = surface->guestBufferAddr;
    desc.ddsCaps = surface->ddsCaps;
    desc.ddsCaps2 = surface->ddsCaps2;

    // Populate pixel format based on surface BPP so the game sees correct bit depth
    desc.ddpfPixelFormat.dwSize = 32;
    if (surface->ddsCaps & 0x00020000) { // DDSCAPS_ZBUFFER
        desc.ddpfPixelFormat.dwFlags = 0x00000400; // DDPF_ZBUFFER
        desc.ddpfPixelFormat.dwRGBBitCount = surface->bpp;
        desc.ddpfPixelFormat.dwRBitMask = surface->rBitMask;
        desc.ddpfPixelFormat.dwGBitMask = surface->gBitMask ? surface->gBitMask
            : (surface->bpp == 16 ? 0x0000ffffu : (surface->bpp == 24 ? 0x00ffffffu : 0xffffffffu));
        desc.ddpfPixelFormat.dwBBitMask = surface->bBitMask;
    } else if (surface->bpp == 8) {
        desc.ddpfPixelFormat.dwFlags = 0x0020 | 0x0040; // DDPF_PALETTEINDEXED8 | DDPF_RGB
        desc.ddpfPixelFormat.dwRGBBitCount = 8;
    } else if (surface->bpp == 16) {
        desc.ddpfPixelFormat.dwFlags = 0x0040; // DDPF_RGB
        desc.ddpfPixelFormat.dwRGBBitCount = 16;
        desc.ddpfPixelFormat.dwRBitMask = surface->rBitMask ? surface->rBitMask : 0xF800;
        desc.ddpfPixelFormat.dwGBitMask = surface->gBitMask ? surface->gBitMask : 0x07E0;
        desc.ddpfPixelFormat.dwBBitMask = surface->bBitMask ? surface->bBitMask : 0x001F;
    } else if (surface->bpp == 24 || surface->bpp == 32) {
        desc.ddpfPixelFormat.dwFlags = 0x0040; // DDPF_RGB
        desc.ddpfPixelFormat.dwRGBBitCount = surface->bpp;
        desc.ddpfPixelFormat.dwRBitMask = surface->rBitMask ? surface->rBitMask : 0x00FF0000;
        desc.ddpfPixelFormat.dwGBitMask = surface->gBitMask ? surface->gBitMask : 0x0000FF00;
        desc.ddpfPixelFormat.dwBBitMask = surface->bBitMask ? surface->bBitMask : 0x000000FF;
    }
    if (!(surface->ddsCaps & 0x00020000) && surface->aBitMask && (surface->bpp == 16 || surface->bpp == 32)) {
        desc.ddpfPixelFormat.dwFlags |= 0x00000001; // DDPF_ALPHAPIXELS
        desc.ddpfPixelFormat.dwRGBAlphaBitMask = surface->aBitMask;
    }
    if (surface->bumpFormat) { // du/dv/luminance masks share the RGB mask fields
        desc.ddpfPixelFormat.dwFlags = surface->bumpFormat;
        desc.ddpfPixelFormat.dwRBitMask = surface->rBitMask;
        desc.ddpfPixelFormat.dwGBitMask = surface->gBitMask;
        desc.ddpfPixelFormat.dwBBitMask = surface->bBitMask;
        desc.ddpfPixelFormat.dwRGBAlphaBitMask = 0;
    }
    if (surface->yuvFourCC) {
        desc.ddpfPixelFormat = {};
        desc.ddpfPixelFormat.dwSize = 32;
        desc.ddpfPixelFormat.dwFlags = 0x00000004; // DDPF_FOURCC
        desc.ddpfPixelFormat.dwFourCC = surface->yuvFourCC;
    }
    if (surface->fourCC) {
        // Compressed: lPitch carries dwLinearSize (DDSD_LINEARSIZE replaces DDSD_PITCH);
        // loaders copy that many bytes of blocks.
        desc.dwFlags = (desc.dwFlags & ~0x00000008u) | 0x00080000u;
        desc.lPitch = (int32_t)DxtLinearSize(surface->fourCC, surface->width, surface->height);
        desc.ddpfPixelFormat = {};
        desc.ddpfPixelFormat.dwSize = 32;
        desc.ddpfPixelFormat.dwFlags = 0x00000004; // DDPF_FOURCC
        desc.ddpfPixelFormat.dwFourCC = surface->fourCC;
    }
    // Mipmaps report their level count as GetSurfaceDesc does (dwMipMapCount
    // shares the dwRefreshRate slot; test_mipmap locks each level).
    if (surface->ddsCaps & 0x00400000) { // DDSCAPS_MIPMAP
        desc.dwRefreshRate = surface->mipMapCount ? surface->mipMapCount : 1;
        desc.dwFlags |= 0x00020000; // DDSD_MIPMAPCOUNT
    }
    // Lock returns the surface's full description, so keys that are set show up
    // as in GetSurfaceDesc. Zoo Tycoon caches the Lock result as its surface desc
    // and blits with DDBLT_KEYSRC only when it carries DDSD_CKSRCBLT.
    if (surface->hasCKSrcBlt) {
        desc.dwCKSrcBltLow = surface->ckSrcBltLow;
        desc.dwCKSrcBltHigh = surface->ckSrcBltHigh;
        desc.dwFlags |= 0x00010000; // DDSD_CKSRCBLT
    }
    if (surface->hasCKDestBlt) {
        desc.dwCKDestBltLow = surface->ckDestBltLow;
        desc.dwCKDestBltHigh = surface->ckDestBltHigh;
        desc.dwFlags |= 0x00004000; // DDSD_CKDESTBLT
    }

    // Rect-based locks offset lpSurface but retain the full surface dimensions.
    // Callers use those dimensions and the pitch to reconstruct screen bounds.
    int32_t rectX = 0, rectY = 0, rectW = (int32_t)surface->width, rectH = (int32_t)surface->height;
    uint32_t bpp = BytesPerPixelForBpp(surface->bpp);
    uint32_t rectAdjustBytes = 0;

    if (lpDestRect && ReadGuestRect(s_engine, lpDestRect, rectX, rectY, rectW, rectH)) {
        // Clamp rect to surface bounds
        if (rectX < 0) { rectW += rectX; rectX = 0; }
        if (rectY < 0) { rectH += rectY; rectY = 0; }
        if (rectX + rectW > (int32_t)surface->width) rectW = (int32_t)surface->width - rectX;
        if (rectY + rectH > (int32_t)surface->height) rectH = (int32_t)surface->height - rectY;
        if (rectW < 1) rectW = 1;
        if (rectH < 1) rectH = 1;

        rectAdjustBytes = (uint32_t)(rectY * (int32_t)surface->pitch + rectX * (int32_t)bpp);

        LOG_INFO << "[DDrawSurfaceInternal] Lock rect-based: (" << rectX << "," << rectY
                  << " " << rectW << "x" << rectH << ") adj=" << rectAdjustBytes << std::endl;

        desc.lpSurface = surface->guestBufferAddr + rectAdjustBytes;
    }

    LOG_INFO << "[DDrawSurfaceInternal] Lock surf=0x" << std::hex << guestSurfAddr
              << " isPrimary=" << surface->isPrimary
              << " lpSurface=0x" << desc.lpSurface
              << " registry=" << (const void*)&s_surfaces
              << " primary=0x" << s_primarySurface
              << " count=" << std::dec << s_surfaces.size() << std::endl;

    if (surface->isPrimary) {
        // Resolve wrappers: guestSurfAddr may be a QueryInterface wrapper
        // that is NOT in s_surfaces, only in s_surfaceWrappers.
        uint32_t resolvedAddr = ResolveSurfaceAddr(guestSurfAddr);
        if (s_primarySurface != resolvedAddr) {
            s_primarySurface = resolvedAddr;
            LOG_INFO << "[DDrawSurfaceInternal] Rebound PRIMARY surface during Lock to 0x"
                     << std::hex << s_primarySurface << std::dec << std::endl;
        }
    }

    surface->lockReadOnly = (dwFlags & 0x10u) != 0; // DDLOCK_READONLY
    surface->lockX = rectX;
    surface->lockY = rectY;
    surface->lockW = rectW;
    surface->lockH = rectH;
    surface->locked = true;
    surface->wasLocked = true;
    return 0; // DD_OK
}
int DDrawSurfaceInternal::Unlock(uint32_t guestSurfAddr) {
    DDrawInternal::ServiceHostEvents();
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) return 0x80004005;
    if (!surface->locked) {
        LOG_INFO << "[DDrawSurfaceInternal] Unlock: surface 0x" << std::hex << guestSurfAddr
                 << " not locked, returning DDERR_NOTLOCKED" << std::dec << std::endl;
        return DDERR_NOTLOCKED;
    }
    s_lastTouchedSurface = guestSurfAddr;

    // Zero-copy: We no longer sync to surface->pixels here.
    // RenderDirectDrawFrame will read directly from guest memory.

    surface->locked = false;
    surface->uniquenessValue++;

    // DirectDraw and GDI write to the same screen on Windows. Discard older
    // retained GDI under this write now, so GDI drawn after Unlock stays above it.
    if (surface->isPrimary && !surface->lockReadOnly && User32::s_desktop) {
        uint32_t hwnd = DDraw::PrimaryClipperHwnd();
        if (!hwnd) hwnd = User32::ResolveTopLevelWindow(true);
        Desktop* desktop = User32::s_desktop;
        if (VirtualWindow* win = desktop->GetWindow(hwnd)) {
            if (!win->fullscreen && !win->hostFullscreenOverride) {
                const auto nc = desktop->NonClientLayout(*win);
                desktop->OverwriteGdiRegion(hwnd,
                    surface->lockX - win->rect.x - nc.client.left,
                    surface->lockY - win->rect.y - nc.client.top,
                    surface->lockW, surface->lockH);
            }
        }
    }

    // Diagnostic: sample the unlocked surface (all bpp, not just 8)
    if (s_engine && surface->guestBufferAddr != 0 && surface->width > 0 && surface->height > 0) {
        const uint8_t* ptr = s_engine->GetPointer(surface->guestBufferAddr);
        if (ptr) {
            int nonZero = 0;
            size_t totalBytes = (size_t)surface->pitch * surface->height;
            size_t sampleOff = totalBytes > 64 ? totalBytes / 2 : 0;
            size_t sampleSize = std::min<size_t>(1024, totalBytes - sampleOff);
            for (size_t i = 0; i < sampleSize; ++i) {
                if (ptr[sampleOff + i] != 0) ++nonZero;
            }
            char headBuf[64];
            char* hp = headBuf;
            for (int i = 0; i < std::min<int>(16, (int)totalBytes); ++i)
                hp += sprintf(hp, "%02X ", ptr[i]);
            LOG_INFO << "[DDrawDiag] Unlock hostId=" << surface->hostId
                      << " guest=0x" << std::hex << guestSurfAddr << std::dec
                      << " " << surface->width << "x" << surface->height << "@" << surface->bpp
                      << " nonZero=" << nonZero << "/" << sampleSize
                      << " head=" << headBuf << std::endl;
        }
    }

    if (surface->bpp == 8 && s_engine && surface->guestBufferAddr != 0) {
        static int unlock8DiagCount = 0;
        if (unlock8DiagCount < 40) {
            const uint8_t* src = s_engine->GetPointer(surface->guestBufferAddr);
            if (src) {
                auto sampleAt = [&](int x, int y) -> int {
                    x = std::max(0, std::min(x, (int)surface->width - 1));
                    y = std::max(0, std::min(y, (int)surface->height - 1));
                    return (int)src[y * surface->pitch + x];
                };

                int hist0_15[16] = {};
                const int rowY = std::min<int>((int)surface->height - 1, std::max<int>(0, (int)surface->height / 2));
                for (int x = 0; x < (int)surface->width; ++x) {
                    uint8_t v = src[rowY * surface->pitch + x];
                    if (v < 16) hist0_15[v]++;
                }

                LOG_INFO << "[DDraw8UnlockDiag] surf=0x" << std::hex << guestSurfAddr
                         << " buf=0x" << surface->guestBufferAddr << std::dec
                         << " size=" << surface->width << "x" << surface->height
                         << " pitch=" << surface->pitch
                         << " samples tl=" << sampleAt(0, 0)
                         << " tc=" << sampleAt((int)surface->width / 2, 0)
                         << " tr=" << sampleAt((int)surface->width - 1, 0)
                         << " ml=" << sampleAt(0, (int)surface->height / 2)
                         << " mc=" << sampleAt((int)surface->width / 2, (int)surface->height / 2)
                         << " mr=" << sampleAt((int)surface->width - 1, (int)surface->height / 2)
                         << " bl=" << sampleAt(0, (int)surface->height - 1)
                         << " bc=" << sampleAt((int)surface->width / 2, (int)surface->height - 1)
                         << " br=" << sampleAt((int)surface->width - 1, (int)surface->height - 1)
                         << " row" << rowY << " hist<16="
                         << " 0:" << hist0_15[0]
                         << " 1:" << hist0_15[1]
                         << " 2:" << hist0_15[2]
                         << " 3:" << hist0_15[3]
                         << " 4:" << hist0_15[4]
                         << " 5:" << hist0_15[5]
                         << " 6:" << hist0_15[6]
                         << " 7:" << hist0_15[7]
                         << " 8:" << hist0_15[8]
                         << " 9:" << hist0_15[9]
                         << " 10:" << hist0_15[10]
                         << " 11:" << hist0_15[11]
                         << " 12:" << hist0_15[12]
                         << " 13:" << hist0_15[13]
                         << " 14:" << hist0_15[14]
                         << " 15:" << hist0_15[15]
                         << std::endl;
                unlock8DiagCount++;
            }
        }
    }

    bool presentAttempted = false;
    bool presentPointerOk = false;
    uint32_t presentHwnd = 0;

    if (surface->isPrimary) {
        // Resolve wrappers: guestSurfAddr may be a QueryInterface wrapper.
        uint32_t resolvedAddr = ResolveSurfaceAddr(guestSurfAddr);
        if (s_primarySurface != resolvedAddr) {
            s_primarySurface = resolvedAddr;
            LOG_INFO << "[DDrawSurfaceInternal] Rebound PRIMARY surface during Unlock to 0x"
                     << std::hex << s_primarySurface << std::dec << std::endl;
        }
        surface->isComplete = true;
        surface->MarkDirty();

        // Present directly from the surface being unlocked. Some titles drive
        // rendering from tight lock/unlock loops on worker-style guest threads;
        // relying on the later periodic presenter to rediscover the primary
        // surface can miss the valid surface state.
        if (s_engine && surface->guestBufferAddr != 0) {
            if (DDraw::ShouldPresentDirectDrawNow(false)) {
                const uint8_t* src = s_engine->GetPointer(surface->guestBufferAddr);
                if (src) {
                    presentAttempted = true;
                    presentPointerOk = true;
                    presentHwnd = DDraw::s_ddrawHwnd;
                    SurfaceSnapshot snapshot;
                    snapshot.width = surface->width;
                    snapshot.height = surface->height;
                    snapshot.presentationViewportWidth = surface->presentationViewportWidth;
                    snapshot.presentationViewportHeight = surface->presentationViewportHeight;
                    snapshot.bpp = surface->bpp;
                    snapshot.pitch = surface->pitch;
                    snapshot.paletteAddr = surface->paletteAddr;
                    snapshot.rBitMask = surface->rBitMask;
                    snapshot.gBitMask = surface->gBitMask;
                    snapshot.bBitMask = surface->bBitMask;
                    snapshot.pixels.assign(src, src + (size_t)surface->pitch * surface->height);
                    DDrawInternal::PresentSnapshot(snapshot);
                } else {
                    LOG_INFO << "[DDrawSurfaceInternal] Unlock present skipped: GetPointer failed for guestBuf=0x"
                             << std::hex << surface->guestBufferAddr << std::dec << std::endl;
                }
            } else {
                // When deferred present is active, we skip the synchronous snapshot to avoid thread contention.
                // The frame is already marked dirty and will be flushed by the deferred presenter.
            }
        } else {
            LOG_INFO << "[DDrawSurfaceInternal] Unlock present skipped: engine="
                     << s_engine << " guestBuf=0x" << std::hex << surface->guestBufferAddr
                     << std::dec << std::endl;
        }
    } else if (s_primarySurface == 0 && !surface->isBackBuffer) {
        // No primary surface was registered (game didn't set kDDSCAPS_PRIMARYSURFACE),
        // but this is a non-backbuffer surface being actively rendered into - treat it as primary.
        LOG_INFO << "[DDrawSurfaceInternal] No primary registered; promoting 0x" << std::hex << guestSurfAddr
                  << " to primary for rendering." << std::dec << std::endl;
        surface->isPrimary = true;
        s_primarySurface = guestSurfAddr;
        surface->isComplete = true;
        surface->MarkDirty();
        if (s_engine && surface->guestBufferAddr != 0) {
            if (DDraw::ShouldPresentDirectDrawNow(false)) {
                const uint8_t* src = s_engine->GetPointer(surface->guestBufferAddr);
                if (src) {
                    presentAttempted = true;
                    presentPointerOk = true;
                    presentHwnd = DDraw::s_ddrawHwnd;
                    SurfaceSnapshot snapshot;
                    snapshot.width = surface->width;
                    snapshot.height = surface->height;
                    snapshot.presentationViewportWidth = surface->presentationViewportWidth;
                    snapshot.presentationViewportHeight = surface->presentationViewportHeight;
                    snapshot.bpp = surface->bpp;
                    snapshot.pitch = surface->pitch;
                    snapshot.paletteAddr = surface->paletteAddr;
                    snapshot.rBitMask = surface->rBitMask;
                    snapshot.gBitMask = surface->gBitMask;
                    snapshot.bBitMask = surface->bBitMask;
                    snapshot.pixels.assign(src, src + (size_t)surface->pitch * surface->height);
                    DDrawInternal::PresentSnapshot(snapshot);
                } else {
                    LOG_INFO << "[DDrawSurfaceInternal] Promoted present skipped: GetPointer failed for guestBuf=0x"
                             << std::hex << surface->guestBufferAddr << std::dec << std::endl;
                }
            } else {
                // When deferred present is active, we skip the synchronous snapshot to avoid thread contention.
                // The frame is already marked dirty and will be flushed by the deferred presenter.
            }
        } else {
            LOG_INFO << "[DDrawSurfaceInternal] Promoted present skipped: engine="
                     << s_engine << " guestBuf=0x" << std::hex << surface->guestBufferAddr
                     << std::dec << std::endl;
        }
    }

    static int unlockSummaryCount = 0;
    if (unlockSummaryCount < 80 || (unlockSummaryCount % 120) == 0) {
        LOG_INFO << "[DDrawSurfaceInternal] Unlock self=0x" << std::hex << guestSurfAddr
                  << " isPrimary=" << surface->isPrimary
                  << " registry=" << (const void*)&s_surfaces
                  << " primary=0x" << s_primarySurface
                  << " guestBuf=0x" << surface->guestBufferAddr
                  << " hwnd=0x" << presentHwnd
                  << std::dec
                  << " count=" << s_surfaces.size()
                  << " presentAttempted=" << presentAttempted
                  << " ptrOk=" << presentPointerOk
                  << " size=" << surface->width << "x" << surface->height
                  << " bpp=" << surface->bpp
                  << " pitch=" << surface->pitch
                  << std::endl;
    }
    ++unlockSummaryCount;

    return 0; // DD_OK
}
// perf=1 per-flip timing. Each [FLIPTRACE] line splits the interval since the
// previous Flip returned into game work (until this Flip entered), the vblank
// wait, the render-target resolve/readback, the present (snapshot + IPC send in
// a child), and the rest of the Flip body.
namespace {
struct FlipTrace {
    static inline uint64_t lastExitNs = 0;
    static inline uint64_t waitNs = 0, rtNs = 0, presentNs = 0;
    static inline const char* path = "cpu";
    uint64_t entryNs;
    FlipTrace() : entryNs(::PerfReportEnabled() ? ::PerfNowNs() : 0) {
        waitNs = rtNs = presentNs = 0;
        path = "cpu";
    }
    ~FlipTrace() {
        if (!entryNs) return;
        const uint64_t exitNs = ::PerfNowNs();
        const bool late = lastExitNs && exitNs - lastExitNs >= 20000000ULL;
        const std::string attr = PR::IpcPerf::g_frameSummary ? PR::IpcPerf::g_frameSummary(late) : std::string();
        if (lastExitNs) {
            const uint64_t body = exitNs - entryNs;
            const uint64_t rest = body > waitNs + rtNs + presentNs ? body - waitNs - rtNs - presentNs : 0;
            std::fprintf(stderr,
                "[FLIPTRACE] flip=%llu path=%s interval_ms=%.2f game_ms=%.2f wait_ms=%.2f rt_ms=%.2f present_ms=%.2f rest_ms=%.2f%s\n",
                (unsigned long long)PR::IpcPerf::g_flipSeq.load(std::memory_order_relaxed), path,
                (exitNs - lastExitNs) / 1e6, (entryNs - lastExitNs) / 1e6, waitNs / 1e6,
                rtNs / 1e6, presentNs / 1e6, rest / 1e6, attr.c_str());
        }
        lastExitNs = exitNs;
    }
};
}

int DDrawSurfaceInternal::Flip(uint32_t guestSurfAddr, uint32_t overrideAddr, uint32_t dwFlags) {
    if (DDraw::WaitForFlipSlot()) return 0; // parked for the frame limit; re-issued later
    ::g_flipPace.Mark(); // FL_PERF
    PR::IpcPerf::g_flipSeq.fetch_add(1, std::memory_order_relaxed); // FL_PERF
    FlipTrace flipTrace; // FL_PERF
    DDrawInternal::ServiceHostEvents();
    // unique_lock, not lock_guard: the vertical-blank wait below must not hold
    // the DDraw mutex, or it stalls the deferred-present thread for a frame.
    std::unique_lock<std::recursive_mutex> lock(DDrawInternal::GetMutex());

    LOG_INFO << "[DDrawSurfaceInternal] Flip self=0x" << std::hex << guestSurfAddr
              << " override=0x" << overrideAddr
              << " flags=0x" << dwFlags << std::dec << std::endl;

    // Windows' order (test_flip, test_lost_device): a surface that isn't the
    // front of a flip chain is DDERR_NOTFLIPPABLE, then loss, then a primary
    // without exclusive mode DDERR_NOEXCLUSIVEMODE.
    if (InternalSurface* s = GetSurface(guestSurfAddr)) {
        if (!(s->ddsCaps & 0x00000010u /*FLIP*/) || (s->ddsCaps & 0x00000004u /*BACKBUFFER*/))
            return DDERR_NOTFLIPPABLE;
        if (int lostRes = CheckLost(guestSurfAddr)) return lostRes;
        if (s->isPrimary) {
            const int64_t level = s->parentDDAddr ? DDrawInternal::CooperativeLevelOf(s->parentDDAddr) : -1;
            const bool exclusive = level >= 0 ? (level & 0x10) != 0 /* DDSCL_EXCLUSIVE */ : g_exclusiveOwner != 0;
            if (!exclusive) return DDERR_NOEXCLUSIVEMODE;
        }
    }

    InternalSurface* surf = GetSurface(guestSurfAddr);
    if (!surf) {
        LOG_INFO << "[DDrawSurfaceInternal] Flip FAILED: surface not found" << std::endl;
        return 0x80004005;
    }
    if (surf->isPrimary) {
        uint32_t resolvedAddr = ResolveSurfaceAddr(guestSurfAddr);
        if (s_primarySurface != resolvedAddr) {
            s_primarySurface = resolvedAddr;
            LOG_INFO << "[DDrawSurfaceInternal] Rebound PRIMARY surface during Flip to 0x"
                     << std::hex << s_primarySurface << std::dec << std::endl;
        }
    }
    // A Clear outside a scene is deferred to the next BeginScene; a clear-only frame
    // must still reach the surfaces being flipped.
    D3DInternal::FlushPendingClears(overrideAddr ? overrideAddr : surf->backBufferAddr);
    D3DInternal::FlushPendingClears(guestSurfAddr);

    // DDFLIP_DONOTWAIT (0x20): return WASSTILLDRAWING if surface is busy (locked)
    constexpr uint32_t DDFLIP_DONOTWAIT = 0x00000020;
    if (dwFlags & DDFLIP_DONOTWAIT) {
        InternalSurface* src = GetSurface(overrideAddr ? overrideAddr : (surf->backBufferAddr ? surf->backBufferAddr : guestSurfAddr));
        if (surf->locked || (src && src->locked)) {
            LOG_INFO << "[DDrawSurfaceInternal] Flip DONOTWAIT: surface busy" << std::endl;
            return DDERR_WASSTILLDRAWING;
        }
    }

    // DDFLIP_NOVSYNC: skip vsync wait
    constexpr uint32_t DDFLIP_NOVSYNC = 0x00000008;
    constexpr uint32_t DDFLIP_INTERVAL2 = 0x02000000;
    constexpr uint32_t DDFLIP_INTERVAL3 = 0x03000000;
    constexpr uint32_t DDFLIP_INTERVAL4 = 0x04000000;
    bool noVsync = (dwFlags & DDFLIP_NOVSYNC) != 0;

    // Simulate vsync interval: DDFLIP_INTERVAL2/3/4 add delay.
    // Check in descending order because INTERVAL3 (0x03000000) includes INTERVAL2's bit (0x02000000).
    uint32_t intervalMult = 1;
    if (!noVsync) {
        if ((dwFlags & DDFLIP_INTERVAL4) == DDFLIP_INTERVAL4) intervalMult = 4;
        else if ((dwFlags & DDFLIP_INTERVAL3) == DDFLIP_INTERVAL3) intervalMult = 3;
        else if ((dwFlags & DDFLIP_INTERVAL2) == DDFLIP_INTERVAL2) intervalMult = 2;
    }

    InternalSurface* dstSurf = surf;

    // Vertical-blank wait. A flip on a real exclusive-mode flip chain does not
    // return until the retrace, so a guest whose render loop is paced only by
    // Flip runs at the refresh rate. Returning immediately lets such a loop
    // free-run as fast as the host can copy — Mega Man X4 drives its PSX
    // render/logic thread this way and ran many times too fast.
    // Only real flip chains are paced; DDFLIP_NOVSYNC and flipvsync=0 opt out.
    {
        auto nowUs = []() -> uint64_t {
            return (SDL_GetPerformanceCounter() * 1000000ULL) / SDL_GetPerformanceFrequency();
        };
        const GameSettings* gs = User32::GetInstance()
                                     ? &User32::GetInstance()->GetGameSettings()
                                     : nullptr;
        const bool pace = !noVsync && (gs ? gs->flipVsync : true) &&
                          (surf->isPrimary && surf->backBufferAddr != 0);
        int hz = gs && gs->flipVsyncHz > 0 ? gs->flipVsyncHz : 60;
        if (pace || (intervalMult > 1 && !noVsync)) {
            // Pace against the previous flip rather than sleeping a fixed
            // amount, so a guest that already spent the frame rendering is not
            // delayed by a further whole frame.
            static uint64_t s_lastFlipUs = 0;
            static uint64_t s_parkedSinceUs = 0; // first park of this flip's wait
            const uint64_t frameUs = 1000000ULL / (uint64_t)hz;
            const uint64_t targetUs = frameUs * (uint64_t)intervalMult;

            // Most of the wait is parked like Sleep: the Flip trap is re-issued when
            // the thread wakes, and the other guest threads (audio feeders) run
            // meanwhile. Sleeping on the vCPU thread froze them for most of every
            // frame (audio stutter). The last ~1.5 ms is still slept/spun inline so
            // a late wake cannot cost a frame.
            // On by default (GameSettings::flipPark, profile flip_park); one game
            // showed a record-slowing desync with it, cause not found yet.
            // FL_FLIP_PARK=0/1 overrides the setting.
            static const int parkEnv = [] {
                const char* e = std::getenv("FL_FLIP_PARK");
                return (e && (e[0] == '0' || e[0] == '1')) ? e[0] - '0' : -1;
            }();
            const bool parkEnabled = parkEnv >= 0 ? parkEnv == 1 : (gs ? gs->flipPark : true);
            if (parkEnabled && s_engine && s_lastFlipUs != 0) {
                const uint64_t now = nowUs();
                if (now > s_lastFlipUs && now - s_lastFlipUs < targetUs) {
                    const uint64_t remainingUs = targetUs - (now - s_lastFlipUs);
                    if (remainingUs > 1500) {
                        if (!s_parkedSinceUs) s_parkedSinceUs = now;
                        lock.unlock();
                        s_engine->ThreadSleep((uint32_t)((remainingUs - 500) / 1000));
                        s_engine->DeferCurrentTrapReturn();
                        return 0;
                    }
                }
            }

            lock.unlock();
            const uint64_t perfWaitStart = ::PerfNowNs(); // FL_PERF
            const uint64_t waitStart = nowUs();
            const uint64_t delayStart = s_parkedSinceUs ? s_parkedSinceUs : waitStart;
            s_parkedSinceUs = 0;
            if (s_lastFlipUs != 0 && waitStart > s_lastFlipUs) {
                uint64_t elapsed = waitStart - s_lastFlipUs;
                if (elapsed < targetUs) {
                    uint64_t remainingUs = targetUs - elapsed;
                    // Sleep the bulk, spin the tail: SDL_Delay overshoots and a
                    // whole-frame overshoot is visible as a halved frame rate.
                    if (remainingUs > 1500) SDL_Delay((uint32_t)((remainingUs - 1000) / 1000));
                    while (nowUs() - s_lastFlipUs < targetUs) {
                        std::this_thread::yield();
                    }
                }
            }
            const uint64_t waitEnd = nowUs();
            ::g_enginePerf.flipWaitNs.fetch_add(::PerfNowNs() - perfWaitStart); // FL_PERF
            if (flipTrace.entryNs) FlipTrace::waitNs = ::PerfNowNs() - perfWaitStart; // FL_PERF
            s_lastFlipUs = waitEnd;
            // Keep decoupled guest time from counting the wait as guest runtime.

            lock.lock();

            // The surface table can change while the mutex is released.
            surf = GetSurface(guestSurfAddr);
            if (!surf) {
                LOG_INFO << "[DDrawSurfaceInternal] Flip: surface went away during vblank wait" << std::endl;
                return 0x80004005;
            }
            dstSurf = surf;
        }
    }

    // A back buffer that only exists on the GPU is presented from there: no readback, no
    // guest-memory copies. The primary's guest memory goes stale (D3DInternal keeps a GPU
    // copy that the main-thread present uses, and fills it in when the game touches the primary).
    {
        User32::Host* host = User32::GetInstance();
        if (overrideAddr == 0 && surf->isPrimary && surf->backBufferAddr != 0 && !surf->wasLocked && host &&
            !host->GetGameSettings().flipSwapsBuffers &&
            !host->GetGameSettings().forceFullscreenCursorVisible &&
            !HasPresentationViewport(surf->width, surf->height, surf->presentationViewportWidth,
                                     surf->presentationViewportHeight) &&
            D3DInternal::TryDirectFlip(surf->backBufferAddr, guestSurfAddr)) {
            s_lastPrimaryFlipTicks = SDL_GetTicks();
            surf->isComplete = true;
            FlipTrace::path = "gpu_direct"; // FL_PERF
            return 0; // DD_OK
        }
    }
    D3DInternal::InvalidateFront(guestSurfAddr); // the CPU path below rewrites the primary

    // Flip consumes the source pixels through CPU memory. Resolve pending D3D
    // rendering only after the nonblocking check and any vblank wait.
    const uint64_t rtStart = flipTrace.entryNs ? ::PerfNowNs() : 0; // FL_PERF
    D3DInternal::OnRenderTargetAccess(overrideAddr ? overrideAddr :
                                      (surf->backBufferAddr ? surf->backBufferAddr : guestSurfAddr));
    if (User32::GetInstance() && User32::GetInstance()->GetGameSettings().flipSwapsBuffers)
        D3DInternal::OnRenderTargetAccess(guestSurfAddr);
    if (rtStart) FlipTrace::rtNs = ::PerfNowNs() - rtStart; // FL_PERF
    surf = GetSurface(guestSurfAddr); // the access may have run a scene
    if (!surf) return 0x80004005;
    dstSurf = surf;

    // Determine source and destination
    InternalSurface* srcSurf = nullptr;
    uint64_t perfT = ::PerfNowNs(); // FL_PERF

    auto transferFlipBuffer = [&](InternalSurface* from, InternalSurface* to) {
        if (!s_engine || !from || !to || from == to || !from->guestBufferAddr || !to->guestBufferAddr) return;
        uint8_t* srcPtr = s_engine->GetPointer(from->guestBufferAddr);
        uint8_t* dstPtr = s_engine->GetPointer(to->guestBufferAddr);
        if (!srcPtr || !dstPtr) return;
        const size_t srcSize = (size_t)from->pitch * from->height;
        const size_t dstSize = (size_t)to->pitch * to->height;
        User32::Host* host = User32::GetInstance();
        const bool swap = host && host->GetGameSettings().flipSwapsBuffers && srcSize == dstSize;
        if (swap) {
            static thread_local std::vector<uint8_t> tmp;
            tmp.assign(dstPtr, dstPtr + dstSize);
            std::memcpy(dstPtr, srcPtr, dstSize);
            std::memcpy(srcPtr, tmp.data(), dstSize);
            from->MarkDirty();
        } else {
            std::memcpy(dstPtr, srcPtr, std::min(srcSize, dstSize));
        }
    };

    if (overrideAddr != 0) {
        // Override target: flip the override surface's content to primary
        srcSurf = GetSurface(overrideAddr);
        if (!srcSurf) {
            LOG_INFO << "[DDrawSurfaceInternal] Flip FAILED: override surface 0x" << std::hex << overrideAddr << " not found" << std::dec << std::endl;
            return 0x80004005;
        }
        LOG_INFO << "[DDrawSurfaceInternal] Flip using override surface 0x" << std::hex << overrideAddr << std::dec << std::endl;
        if (surf->isPrimary) s_lastPrimaryFlipTicks = SDL_GetTicks();

        transferFlipBuffer(srcSurf, dstSurf);
    } else if (surf->isPrimary && surf->backBufferAddr != 0) {
        s_lastPrimaryFlipTicks = SDL_GetTicks();
        // Standard flip chain: copy back buffer content to primary.
        // Always copy to avoid invalidating cached Lock pointers that the guest
        // may still hold after a previous Lock+Unlock cycle.
        // flipSwapsBuffers exchanges the contents instead (addresses stay put, so
        // cached Lock pointers remain valid) for games that expect the back buffer
        // to hold the previous front frame after Flip.
        InternalSurface* backBuffer = GetSurface(surf->backBufferAddr);
        if (backBuffer) {
            srcSurf = backBuffer;
            User32::Host* host = User32::GetInstance();
            bool swap = host && host->GetGameSettings().flipSwapsBuffers;
            LOG_INFO << "[DDrawSurfaceInternal] Flip: " << (swap ? "swapping" : "copying") << " 0x" << std::hex
                      << backBuffer->guestBufferAddr << " -> 0x" << surf->guestBufferAddr << std::dec << std::endl;
            transferFlipBuffer(backBuffer, surf);
        }
    } else {
        // No back buffer, no override — just present current surface
        srcSurf = surf;
        LOG_INFO << "[DDrawSurfaceInternal] Flip: no flip chain, presenting current surface" << std::endl;
    }

    ::g_enginePerf.flipCopyNs.fetch_add(::PerfNowNs() - perfT); perfT = ::PerfNowNs(); // FL_PERF
    struct PerfPresent { uint64_t& t; ~PerfPresent() { ::g_enginePerf.flipPresentNs.fetch_add(::PerfNowNs() - t); } } perfPresent{perfT}; // FL_PERF
    // Present the flipped result
    bool skipFlipPresent = surf->wasLocked;
    surf->wasLocked = false;

    if (skipFlipPresent) {
        surf->isComplete = false;
        LOG_INFO << "[DDrawSurfaceInternal] Flip presentation deferred (wasLocked)" << std::endl;
    } else {
        surf->isComplete = true;
        surf->MarkDirty();
        if (DDraw::ShouldPresentDirectDrawNow(true)) {
            bool presentedViaSnapshot = false;
            InternalSurface* presentSurf = dstSurf ? dstSurf : surf;
            if (presentSurf && s_engine && presentSurf->guestBufferAddr != 0) {
                const uint8_t* src = s_engine->GetPointer(presentSurf->guestBufferAddr);
                if (src) {
                    SurfaceSnapshot snapshot;
                    snapshot.width = presentSurf->width;
                    snapshot.height = presentSurf->height;
                    snapshot.presentationViewportWidth = presentSurf->presentationViewportWidth;
                    snapshot.presentationViewportHeight = presentSurf->presentationViewportHeight;
                    snapshot.bpp = presentSurf->bpp;
                    snapshot.pitch = presentSurf->pitch;
                    snapshot.paletteAddr = presentSurf->paletteAddr;
                    snapshot.rBitMask = presentSurf->rBitMask;
                    snapshot.gBitMask = presentSurf->gBitMask;
                    snapshot.bBitMask = presentSurf->bBitMask;
                    snapshot.external = src; // presented synchronously below
                    LOG_INFO << "[DDrawSurfaceInternal] Flip presenting via snapshot surf=0x"
                             << std::hex << presentSurf->guestObjAddr
                             << " guestBuf=0x" << presentSurf->guestBufferAddr
                             << std::dec << " size=" << presentSurf->width << "x" << presentSurf->height
                             << " bpp=" << presentSurf->bpp << std::endl;
                    const uint64_t presentStart = flipTrace.entryNs ? ::PerfNowNs() : 0; // FL_PERF
                    DDrawInternal::PresentSnapshot(snapshot);
                    if (presentStart) FlipTrace::presentNs = ::PerfNowNs() - presentStart; // FL_PERF
                    presentedViaSnapshot = true;
                    // This frame is now presented. Leaving the primary dirty made the
                    // deferred PrimaryFlush thread snapshot and present it again ~1 ms
                    // later; in an IPC child that was a second 1.9 MB SetFramebuffer
                    // per Flip, copied under the DDraw mutex.
                    presentSurf->isDirty.store(false, std::memory_order_relaxed);
                    surf->isDirty.store(false, std::memory_order_relaxed);
                } else {
                    LOG_INFO << "[DDrawSurfaceInternal] Flip snapshot skipped: GetPointer failed for guestBuf=0x"
                             << std::hex << presentSurf->guestBufferAddr << std::dec << std::endl;
                }
            }

            if (!presentedViaSnapshot) {
                LOG_INFO << "[DDrawSurfaceInternal] Flip falling back to RenderDirectDrawFrame" << std::endl;
                DDraw::RenderDirectDrawFrame();
            }
        }
    }

    return 0; // DD_OK
}
void DDrawSurfaceInternal::Synchronize(uint32_t guestSurfAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) return;

    if (s_engine && !surface->pixels.empty()) {
        uint8_t* guestPtr = s_engine->GetPointer(surface->guestBufferAddr);
        if (guestPtr) {
            std::memcpy(surface->pixels.data(), guestPtr, surface->pixels.size());
        }
    }
}

int DDrawSurfaceInternal::CheckLost(uint32_t guestSurfAddr) {
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) return 0; // DD_OK
    if (surface->isLost) {
        LOG_INFO << "[DDrawSurfaceInternal] Surface 0x" << std::hex << guestSurfAddr
                 << " is LOST" << std::dec << std::endl;
        return DDERR_SURFACELOST;
    }
    return 0; // DD_OK
}

int DDrawSurfaceInternal::RestoreSurface(uint32_t guestSurfAddr) {
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) return 0x80004005; // E_FAIL
    // An exclusive-mode app can't restore while another window has the
    // foreground (test_lost_device).
    if (surface->isLost && g_exclusiveAppInactive) return DDERR_WRONGMODE;
    surface->isLost = false;
    surface->locked = false;
    // Restoring a complex root restores what was created with it (a flip
    // chain's back buffers); attached surfaces (a z-buffer) stay lost.
    if (surface->complexRoot == 0) {
        for (uint32_t member : CreatedTogether(surface->guestObjAddr)) {
            if (InternalSurface* m = GetSurface(member)) { m->isLost = false; m->locked = false; }
        }
        surface = GetSurface(guestSurfAddr);
        if (!surface) return 0x80004005;
    }

    // If this is the primary surface and the display mode has changed,
    // resize its dimensions to match the current mode (real DirectDraw
    // restores the primary surface to the active display mode).
    if (surface->isPrimary) {
        const uint32_t defW = DDraw::Host::GetInitialScreenWidth() > 0 ? (uint32_t)DDraw::Host::GetInitialScreenWidth() : 640;
        const uint32_t defH = DDraw::Host::GetInitialScreenHeight() > 0 ? (uint32_t)DDraw::Host::GetInitialScreenHeight() : 480;
        uint32_t modeW = DDraw::s_ddrawWidth ? DDraw::s_ddrawWidth : defW;
        uint32_t modeH = DDraw::s_ddrawHeight ? DDraw::s_ddrawHeight : defH;
        int modeBppInt = User32::display_mode().bpp ? User32::display_mode().bpp : 32;
        uint32_t modeBpp = (uint32_t)modeBppInt;
        uint32_t modePitch = modeW * BytesPerPixelForBpp(modeBpp);

        if (surface->width != modeW || surface->height != modeH ||
            surface->bpp != modeBpp || surface->pitch != modePitch) {
            surface->width = modeW;
            surface->height = modeH;
            surface->bpp = modeBpp;
            surface->pitch = modePitch;
            surface->pixels.resize((size_t)modePitch * modeH, 0);
            surface->rgbaCachedPixels.clear();
            LOG_INFO << "[DDrawSurfaceInternal] RestoreSurface resized primary to "
                     << modeW << "x" << modeH << "@" << modeBpp
                     << " pitch=" << modePitch << std::endl;
        }
    }

    LOG_INFO << "[DDrawSurfaceInternal] RestoreSurface 0x" << std::hex << guestSurfAddr << std::dec << std::endl;
    return 0; // DD_OK
}

void DDrawSurfaceInternal::MarkAllVideoSurfacesLost() {
    for (auto& pair : s_surfaces) {
        // Managed textures survive (DirectDraw keeps their system copy).
        if ((pair.second.ddsCaps & kDDSCAPS_VIDEOMEMORY) && !(pair.second.ddsCaps2 & (0x00000010u | 0x00020000u))) {
            pair.second.isLost = true;
        }
    }
    LOG_INFO << "[DDrawSurfaceInternal] Marked " << s_surfaces.size() << " video surfaces as lost" << std::endl;
}

void DDrawSurfaceInternal::MarkAllSurfacesRestored() {
    for (auto& pair : s_surfaces) {
        pair.second.isLost = false;
        pair.second.locked = false;
    }
    LOG_INFO << "[DDrawSurfaceInternal] Restored all surfaces" << std::endl;
}

} // namespace DDraw
