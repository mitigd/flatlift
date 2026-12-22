#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "boundary.hpp"
#include "diagnostics/log.h"
#include <cstring>
#include <vector>
#include "ddraw_errors.h"

namespace DDraw {

// --- v7 Surface Stubs ---

static int DDSV7_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DDraw::MyDDS_QueryInterface(self, riid, ppvObj);
}

static uint32_t DDSV7_AddRef(void* self) {
    return DDraw::MyDD_AddRef(self);
}

static uint32_t DDSV7_Release(void* self) {
    return DDraw::MyDD_Release(self);
}

static int DDSV7_Lock(void* self, void* lpDestRect, void* lpDDSurfaceDesc2, uint32_t dwFlags, void* hEvent) {
    return DDrawSurfaceInternal::LockToGuest((uint32_t)(uintptr_t)self, lpDestRect, (uint32_t)(uintptr_t)lpDDSurfaceDesc2, dwFlags);
}

static int DDSV7_Unlock(void* self, void* lpRect) {
    return DDrawSurfaceInternal::Unlock((uint32_t)(uintptr_t)self);
}

static int DDSV7_Flip(void* self, void* lpDDSurfaceTargetOverride, uint32_t dwFlags) {
    return DDrawSurfaceInternal::Flip((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSurfaceTargetOverride, dwFlags);
}

static int DDSV7_Blt(void* self, void* lpDestRect, void* lpDDSrcSurface, void* lpSrcRect, uint32_t dwFlags, void* lpDDBltFx) {
    return DDrawSurfaceInternal::Blt((uint32_t)(uintptr_t)self, lpDestRect, (uint32_t)(uintptr_t)lpDDSrcSurface, lpSrcRect, dwFlags, lpDDBltFx);
}

static int DDSV7_BltFast(void* self, uint32_t x, uint32_t y, void* lpDDSrcSurface, void* lpSrcRect, uint32_t dwFlags) {
    return DDrawSurfaceInternal::BltFast((uint32_t)(uintptr_t)self, x, y, (uint32_t)(uintptr_t)lpDDSrcSurface, lpSrcRect, dwFlags);
}

static int DDSV7_GetSurfaceDesc(void* self, void* lpDDSurfaceDesc2) {
    return DDrawSurfaceInternal::GetSurfaceDescToGuest((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSurfaceDesc2, 7);
}

static int DDSV7_GetPixelFormat(void* self, void* lpDDPixelFormat) {
    InternalSurfaceDesc desc{};
    int res = DDrawSurfaceInternal::GetSurfaceDesc((uint32_t)(uintptr_t)self, desc);
    if (res == 0) {
        DDrawInternal::MapPixelFormatToGuest((uint32_t)(uintptr_t)lpDDPixelFormat, desc.ddpfPixelFormat);
    }
    return res;
}

static int DDSV7_GetCaps(void* self, void* lpDDSCaps) {
    InternalSurfaceDesc desc{};
    int res = DDrawSurfaceInternal::GetSurfaceDesc((uint32_t)(uintptr_t)self, desc);
    if (res == 0 && lpDDSCaps) {
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lpDDSCaps, desc.ddsCaps);
    }
    return res;
}

static int DDSV7_SetPalette(void* self, void* lpDDPalette) {
    return DDrawSurfaceInternal::SetPalette((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDPalette);
}

static int DDSV7_SetColorKey(void* self, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::SetColorKey((uint32_t)(uintptr_t)self, dwFlags, lpDDColorKey);
}

static int DDSV7_SetClipper(void* self, void* lpDDClipper) {
    return DDrawSurfaceInternal::SetClipper((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDClipper);
}

static int DDSV7_GetDC(void* self, void** lphDC) {
    return DDrawSurfaceInternal::GetDC((uint32_t)(uintptr_t)self, lphDC);
}

static int DDSV7_ReleaseDC(void* self, void* hDC) {
    return DDrawSurfaceInternal::ReleaseDC((uint32_t)(uintptr_t)self, hDC);
}

static int DDSV7_IsLost(void* self) {
    return DDrawSurfaceInternal::CheckLost((uint32_t)(uintptr_t)self);
}

static int DDSV7_Restore(void* self) {
    return DDrawSurfaceInternal::RestoreSurface((uint32_t)(uintptr_t)self);
}

static int DDSV7_GetAttachedSurface(void* self, void* lpDDSCaps, void** lplpDDAttachedSurface) {
    uint32_t attachedAddr = 0;
    int result = DDrawSurfaceInternal::GetAttachedSurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSCaps, attachedAddr);
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (result == 0 && attachedAddr != 0) {
        // This interface version of the attached surface, AddRef'd for the caller.
        const uint32_t iface = DDrawSurfaceInternal::InterfaceFor(attachedAddr, 7);
        DDrawSurfaceInternal::SurfaceAddRef(iface);
        if (engine && lplpDDAttachedSurface) engine->Write32((uint32_t)(uintptr_t)lplpDDAttachedSurface, iface);
    } else if (engine && lplpDDAttachedSurface) {
        engine->Write32((uint32_t)(uintptr_t)lplpDDAttachedSurface, 0);
    }
    return result;
}

static int DDSV7_GetBltStatus(void* self, uint32_t dwFlags) {
    return DDrawSurfaceInternal::GetBltStatus((uint32_t)(uintptr_t)self, dwFlags);
}

static int DDSV7_GetFlipStatus(void* self, uint32_t dwFlags) {
    return DDrawSurfaceInternal::GetFlipStatus((uint32_t)(uintptr_t)self, dwFlags);
}

static int DDSV7_PageLock(void* self, uint32_t dwFlags) {
    return 0; // DD_OK
}

static int DDSV7_PageUnlock(void* self, uint32_t dwFlags) {
    return 0; // DD_OK
}

// ---- Private data (shared with IDirectDrawSurface4, dds_v4.cpp) ----
// After Wine's ddraw surface7_*PrivateData and wined3d_private_store.

namespace {
constexpr uint32_t kDDSPD_IUNKNOWNPOINTER = 0x00000001;

bool ReadGuidKey(uint32_t guid, std::string& key) {
    DDraw::Guest* eng = DDraw::Host::GetEngine();
    uint8_t* g = (eng && guid) ? eng->GetPointer(guid) : nullptr;
    if (!g) return false;
    key.assign((const char*)g, 16);
    return true;
}

// AddRef (slot 1) or Release (slot 2) on a guest COM object, as guest code.
void CallIUnknown(uint32_t object, int slot) {
    DDraw::Guest* eng = DDraw::Host::GetEngine();
    if (!eng || !object) return;
    const uint32_t vtbl = eng->Read32(object);
    if (vtbl) eng->InvokeGuest(eng->Read32(vtbl + slot * 4), {object});
}

uint32_t StoredObject(const InternalSurface::PrivateDataEntry& e) {
    uint32_t obj = 0;
    if (e.iunknown && e.data.size() == 4) std::memcpy(&obj, e.data.data(), 4);
    return obj;
}
}  // namespace

int DDrawSurfaceInternal::SetPrivateData(uint32_t self, uint32_t guid, uint32_t data, uint32_t size, uint32_t flags) {
    InternalSurface* surface = GetSurface(self);
    if (!surface) return DDERR_INVALIDOBJECT;
    std::string key;
    if (!data || !ReadGuidKey(guid, key)) return DDERR_INVALIDPARAMS;
    DDraw::Guest* eng = DDraw::Host::GetEngine();
    InternalSurface::PrivateDataEntry entry;
    entry.iunknown = (flags & kDDSPD_IUNKNOWNPOINTER) != 0;
    if (entry.iunknown) {
        if (size != 4) return DDERR_INVALIDPARAMS;
        entry.data.resize(4);
        std::memcpy(entry.data.data(), &data, 4);  // data is the interface pointer itself
    } else {
        uint8_t* src = eng->GetPointer(data);
        if (!src && size) return DDERR_INVALIDPARAMS;
        entry.data.assign(src, src + size);
    }
    // Reference the new object before releasing the one it replaces (they may be the same).
    if (entry.iunknown) CallIUnknown(data, 1);
    uint32_t old = 0;
    auto it = surface->privateData.find(key);
    if (it != surface->privateData.end()) old = StoredObject(it->second);
    GetSurface(self)->privateData[key] = std::move(entry);
    if (old) CallIUnknown(old, 2);
    return DD_OK;
}

int DDrawSurfaceInternal::GetPrivateData(uint32_t self, uint32_t guid, uint32_t data, uint32_t sizePtr) {
    InternalSurface* surface = GetSurface(self);
    if (!surface) return DDERR_INVALIDOBJECT;
    std::string key;
    if (!ReadGuidKey(guid, key)) return DDERR_INVALIDPARAMS;
    auto it = surface->privateData.find(key);
    if (it == surface->privateData.end()) return DDERR_NOTFOUND;
    if (!sizePtr) return DDERR_INVALIDPARAMS;
    DDraw::Guest* eng = DDraw::Host::GetEngine();
    const uint32_t stored = (uint32_t)it->second.data.size();
    if (eng->Read32(sizePtr) < stored) {
        eng->Write32(sizePtr, stored);
        return DDERR_MOREDATA;
    }
    if (!data) return DDERR_INVALIDPARAMS;
    eng->Write32(sizePtr, stored);
    if (uint8_t* dst = eng->GetPointer(data)) std::memcpy(dst, it->second.data.data(), stored);
    return DD_OK;
}

int DDrawSurfaceInternal::FreePrivateData(uint32_t self, uint32_t guid) {
    InternalSurface* surface = GetSurface(self);
    if (!surface) return DDERR_INVALIDOBJECT;
    std::string key;
    if (!ReadGuidKey(guid, key)) return DDERR_INVALIDPARAMS;
    auto it = surface->privateData.find(key);
    if (it == surface->privateData.end()) return DDERR_NOTFOUND;
    const uint32_t obj = StoredObject(it->second);
    surface->privateData.erase(it);
    if (obj) CallIUnknown(obj, 2);
    return DD_OK;
}

void DDrawSurfaceInternal::ReleasePrivateData(uint32_t self) {
    InternalSurface* surface = GetSurface(self);
    if (!surface) return;
    std::vector<uint32_t> objects;
    for (const auto& kv : surface->privateData)
        if (uint32_t obj = StoredObject(kv.second)) objects.push_back(obj);
    surface->privateData.clear();
    for (uint32_t obj : objects) CallIUnknown(obj, 2);
}

static int DDSV7_SetPrivateData(void* self, void* guidTag, void* lpData, uint32_t cbSize, uint32_t dwFlags) {
    return DDrawSurfaceInternal::SetPrivateData((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)guidTag,
                                                (uint32_t)(uintptr_t)lpData, cbSize, dwFlags);
}

static int DDSV7_GetPrivateData(void* self, void* guidTag, void* lpBuffer, uint32_t* lpcbBufferSize) {
    return DDrawSurfaceInternal::GetPrivateData((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)guidTag,
                                                (uint32_t)(uintptr_t)lpBuffer, (uint32_t)(uintptr_t)lpcbBufferSize);
}

static int DDSV7_FreePrivateData(void* self, void* guidTag) {
    return DDrawSurfaceInternal::FreePrivateData((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)guidTag);
}

static int DDSV7_GetUniquenessValue(void* self, uint32_t* lpValue) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(addr);
    uint32_t val = surface ? surface->uniquenessValue : 0;
    if (lpValue && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lpValue, val);
    }
    return 0;
}

static int DDSV7_ChangeUniquenessValue(void* self) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(addr);
    if (surface) surface->uniquenessValue++;
    return 0;
}

static int DDSV7_SetPriority(void* self, uint32_t dwPriority) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(addr);
    if (!surface) return 0x80004005;
    surface->priority = dwPriority;
    return 0;
}

static int DDSV7_GetPriority(void* self, uint32_t* lpPriority) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(addr);
    uint32_t val = surface ? surface->priority : 0;
    if (lpPriority && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lpPriority, val);
    }
    return 0;
}

static int DDSV7_SetLOD(void* self, uint32_t dwLOD) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(addr);
    if (!surface) return 0x80004005;
    surface->LOD = dwLOD;
    return 0;
}

static int DDSV7_GetLOD(void* self, uint32_t* lpLOD) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(addr);
    uint32_t val = surface ? surface->LOD : 0;
    if (lpLOD && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lpLOD, val);
    }
    return 0;
}

static int DDSV7_SetSurfaceDesc(void* self, void* lpDDSurfaceDesc, uint32_t dwFlags) {
    return DDrawSurfaceInternal::SetSurfaceDesc((uint32_t)(uintptr_t)self,
        (uint32_t)(uintptr_t)lpDDSurfaceDesc, 7, dwFlags);
}

static int DDSV7_GetDDInterface(void* self, void** lplpDD) {
    if (!lplpDD) return DDERR_INVALIDPARAMS;
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(addr);
    uint32_t ddAddr = surface ? surface->parentDDAddr : 0;
    LOG_INFO << "[DDSV7] GetDDInterface surf=0x" << std::hex << addr
             << " -> dd=0x" << ddAddr << std::dec << std::endl;
    if (lplpDD && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDD, ddAddr);
    }
    if (ddAddr) DDraw::MyDD_AddRef((void*)(uintptr_t)ddAddr); // COM: the caller releases it
    return ddAddr ? 0 : 0x80004005;
}

static int DDSV7_AddAttachedSurface(void* self, void* lpDDSAttachedSurface) {
    return DDrawSurfaceInternal::AddAttachedSurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSAttachedSurface, 7);
}

static int DDSV7_DeleteAttachedSurface(void* self, uint32_t dwFlags, void* lpDDSAttachedSurface) {
    uint32_t attachedAddr = (uint32_t)(uintptr_t)lpDDSAttachedSurface;
    return DDrawSurfaceInternal::DeleteAttachedSurface((uint32_t)(uintptr_t)self, attachedAddr);
}

static int DDSV7_EnumAttachedSurfaces(void* self, void* lpContext, void* lpEnumCallback) {
    return DDrawSurfaceInternal::EnumAttachedSurfaces((uint32_t)(uintptr_t)self,
        (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumCallback, 7);
}

static int DDSV7_GetClipper(void* self, void** lplpDDClipper) {
    uint32_t clipperAddr = 0;
    int res = DDrawSurfaceInternal::GetClipper((uint32_t)(uintptr_t)self, clipperAddr);
    if (res == 0 && lplpDDClipper && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDClipper, clipperAddr);
    }
    return res;
}

static int DDSV7_GetPalette(void* self, void** lplpDDPalette) {
    uint32_t palAddr = 0;
    int res = DDrawSurfaceInternal::GetPalette((uint32_t)(uintptr_t)self, palAddr);
    if (lplpDDPalette && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDPalette, res == 0 ? palAddr : 0);
    }
    return res;
}

static int DDSV7_GetColorKey(void* self, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::GetColorKey((uint32_t)(uintptr_t)self, dwFlags, lpDDColorKey);
}

static int DDSV7_Fallback(void* self) {
    LOG_INFO << "[DDSV7] Unimplemented method called!" << std::endl;
    return 0x80004001; // E_NOTIMPL
}

// Factory
void CreateIDirectDrawSurfaceV7(uint32_t objAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    // Shared vtable: all v7 surfaces share one vtable to avoid
    // O(n) trap entries per surface (was 49 RegisterStub calls each).
    static uint32_t s_sharedVTable = 0;
    if (!s_sharedVTable) {
        s_sharedVTable = ::guest::alloc(49 * 4);
        auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
            uint32_t guestAddr = engine->RegisterStub("dds_v7", name, hostStub, args);
            engine->Write32(s_sharedVTable + (idx * 4), guestAddr);
        };
        reg(0, "QueryInterface", DDSV7_QueryInterface, 3);
        reg(1, "AddRef", DDSV7_AddRef, 1);
        reg(2, "Release", DDSV7_Release, 1);
        reg(3, "AddAttachedSurface", DDSV7_AddAttachedSurface, 2);
        reg(4, "AddOverlayDirtyRect", DDSV7_Fallback, 2);
        reg(5, "Blt", DDSV7_Blt, 6);
        reg(6, "BltBatch", DDSV7_Fallback, 4);
        reg(7, "BltFast", DDSV7_BltFast, 6);
        reg(8, "DeleteAttachedSurface", DDSV7_DeleteAttachedSurface, 3);
        reg(9, "EnumAttachedSurfaces", DDSV7_EnumAttachedSurfaces, 3);
        reg(10, "EnumOverlayZOrders", DDSV7_Fallback, 4);
        reg(11, "Flip", DDSV7_Flip, 3);
        reg(12, "GetAttachedSurface", DDSV7_GetAttachedSurface, 3);
        reg(13, "GetBltStatus", DDSV7_GetBltStatus, 2);
        reg(14, "GetCaps", DDSV7_GetCaps, 2);
        reg(15, "GetClipper", DDSV7_GetClipper, 2);
        reg(16, "GetColorKey", DDSV7_GetColorKey, 3);
        reg(17, "GetDC", DDSV7_GetDC, 2);
        reg(18, "GetFlipStatus", DDSV7_GetFlipStatus, 2);
        reg(19, "GetOverlayPosition", DDSV7_Fallback, 3);
        reg(20, "GetPalette", DDSV7_GetPalette, 2);
        reg(21, "GetPixelFormat", DDSV7_GetPixelFormat, 2);
        reg(22, "GetSurfaceDesc", DDSV7_GetSurfaceDesc, 2);
        reg(23, "Initialize", DDSV7_Fallback, 3);
        reg(24, "IsLost", DDSV7_IsLost, 1);
        reg(25, "Lock", DDSV7_Lock, 5);
        reg(26, "ReleaseDC", DDSV7_ReleaseDC, 2);
        reg(27, "Restore", DDSV7_Restore, 1);
        reg(28, "SetClipper", DDSV7_SetClipper, 2);
        reg(29, "SetColorKey", DDSV7_SetColorKey, 3);
        reg(30, "SetOverlayPosition", DDSV7_Fallback, 3);
        reg(31, "SetPalette", DDSV7_SetPalette, 2);
        reg(32, "Unlock", DDSV7_Unlock, 2);
        reg(33, "UpdateOverlay", DDSV7_Fallback, 6);
        reg(34, "UpdateOverlayDisplay", DDSV7_Fallback, 2);
        reg(35, "UpdateOverlayZOrder", DDSV7_Fallback, 3);
        reg(36, "GetDDInterface", DDSV7_GetDDInterface, 2);
        reg(37, "PageLock", DDSV7_PageLock, 2);
        reg(38, "PageUnlock", DDSV7_PageUnlock, 2);
        reg(39, "SetSurfaceDesc", DDSV7_SetSurfaceDesc, 3);
        reg(40, "SetPrivateData", DDSV7_SetPrivateData, 5);
        reg(41, "GetPrivateData", DDSV7_GetPrivateData, 4);
        reg(42, "FreePrivateData", DDSV7_FreePrivateData, 2);
        reg(43, "GetUniquenessValue", DDSV7_GetUniquenessValue, 1);
        reg(44, "ChangeUniquenessValue", DDSV7_ChangeUniquenessValue, 1);
        reg(45, "SetPriority", DDSV7_SetPriority, 2);
        reg(46, "GetPriority", DDSV7_GetPriority, 2);
        reg(47, "SetLOD", DDSV7_SetLOD, 2);
        reg(48, "GetLOD", DDSV7_GetLOD, 2);
    }

    engine->Write32(objAddr, s_sharedVTable);
}

} // namespace DDraw
