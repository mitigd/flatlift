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

// --- v4 Surface Stubs ---

static int DDSV4_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DDraw::MyDDS_QueryInterface(self, riid, ppvObj);
}

static uint32_t DDSV4_AddRef(void* self) {
    return DDraw::MyDD_AddRef(self);
}

static uint32_t DDSV4_Release(void* self) {
    return DDraw::MyDD_Release(self);
}

static int DDSV4_Lock(void* self, void* lpDestRect, void* lpDDSurfaceDesc2, uint32_t dwFlags, void* hEvent) {
    return DDrawSurfaceInternal::LockToGuest((uint32_t)(uintptr_t)self, lpDestRect, (uint32_t)(uintptr_t)lpDDSurfaceDesc2, dwFlags);
}

static int DDSV4_Unlock(void* self, void* lpRect) {
    return DDrawSurfaceInternal::Unlock((uint32_t)(uintptr_t)self);
}

static int DDSV4_Flip(void* self, void* lpDDSurfaceTargetOverride, uint32_t dwFlags) {
    return DDrawSurfaceInternal::Flip((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSurfaceTargetOverride, dwFlags);
}

static int DDSV4_Blt(void* self, void* lpDestRect, void* lpDDSrcSurface, void* lpSrcRect, uint32_t dwFlags, void* lpDDBltFx) {
    return DDrawSurfaceInternal::Blt((uint32_t)(uintptr_t)self, lpDestRect, (uint32_t)(uintptr_t)lpDDSrcSurface, lpSrcRect, dwFlags, lpDDBltFx);
}

static int DDSV4_BltFast(void* self, uint32_t x, uint32_t y, void* lpDDSrcSurface, void* lpSrcRect, uint32_t dwFlags) {
    return DDrawSurfaceInternal::BltFast((uint32_t)(uintptr_t)self, x, y, (uint32_t)(uintptr_t)lpDDSrcSurface, lpSrcRect, dwFlags);
}

static int DDSV4_GetSurfaceDesc(void* self, void* lpDDSurfaceDesc2) {
    return DDrawSurfaceInternal::GetSurfaceDescToGuest((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSurfaceDesc2, 4);
}

static int DDSV4_GetPixelFormat(void* self, void* lpDDPixelFormat) {
    InternalSurfaceDesc desc{};
    int res = DDrawSurfaceInternal::GetSurfaceDesc((uint32_t)(uintptr_t)self, desc);
    if (res == 0) {
        DDrawInternal::MapPixelFormatToGuest((uint32_t)(uintptr_t)lpDDPixelFormat, desc.ddpfPixelFormat);
    }
    return res;
}

static int DDSV4_GetCaps(void* self, void* lpDDSCaps) {
    InternalSurfaceDesc desc{};
    int res = DDrawSurfaceInternal::GetSurfaceDesc((uint32_t)(uintptr_t)self, desc);
    if (res == 0 && lpDDSCaps) {
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lpDDSCaps, desc.ddsCaps);
    }
    return res;
}

static int DDSV4_SetPalette(void* self, void* lpDDPalette) {
    return DDrawSurfaceInternal::SetPalette((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDPalette);
}

static int DDSV4_SetColorKey(void* self, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::SetColorKey((uint32_t)(uintptr_t)self, dwFlags, lpDDColorKey);
}

static int DDSV4_SetClipper(void* self, void* lpDDClipper) {
    return DDrawSurfaceInternal::SetClipper((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDClipper);
}

static int DDSV4_GetDC(void* self, void** lphDC) {
    return DDrawSurfaceInternal::GetDC((uint32_t)(uintptr_t)self, lphDC);
}

static int DDSV4_ReleaseDC(void* self, void* hDC) {
    return DDrawSurfaceInternal::ReleaseDC((uint32_t)(uintptr_t)self, hDC);
}

static int DDSV4_IsLost(void* self) {
    return DDrawSurfaceInternal::CheckLost((uint32_t)(uintptr_t)self);
}

static int DDSV4_Restore(void* self) {
    return DDrawSurfaceInternal::RestoreSurface((uint32_t)(uintptr_t)self);
}

static int DDSV4_GetAttachedSurface(void* self, void* lpDDSCaps, void** lplpDDAttachedSurface) {
    uint32_t attachedAddr = 0;
    int result = DDrawSurfaceInternal::GetAttachedSurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSCaps, attachedAddr);
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (result == 0 && attachedAddr != 0) {
        // This interface version of the attached surface, AddRef'd for the caller.
        const uint32_t iface = DDrawSurfaceInternal::InterfaceFor(attachedAddr, 4);
        DDrawSurfaceInternal::SurfaceAddRef(iface);
        if (engine && lplpDDAttachedSurface) engine->Write32((uint32_t)(uintptr_t)lplpDDAttachedSurface, iface);
    } else if (engine && lplpDDAttachedSurface) {
        engine->Write32((uint32_t)(uintptr_t)lplpDDAttachedSurface, 0);
    }
    return result;
}

static int DDSV4_GetBltStatus(void* self, uint32_t dwFlags) {
    return DDrawSurfaceInternal::GetBltStatus((uint32_t)(uintptr_t)self, dwFlags);
}

static int DDSV4_GetFlipStatus(void* self, uint32_t dwFlags) {
    return DDrawSurfaceInternal::GetFlipStatus((uint32_t)(uintptr_t)self, dwFlags);
}

static int DDSV4_PageLock(void* self, uint32_t dwFlags) {
    return 0; // DD_OK
}

static int DDSV4_PageUnlock(void* self, uint32_t dwFlags) {
    return 0; // DD_OK
}

static int DDSV4_AddAttachedSurface(void* self, void* lpDDSAttachedSurface) {
    return DDrawSurfaceInternal::AddAttachedSurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSAttachedSurface, 4);
}

static int DDSV4_DeleteAttachedSurface(void* self, uint32_t dwFlags, void* lpDDSAttachedSurface) {
    uint32_t attachedAddr = (uint32_t)(uintptr_t)lpDDSAttachedSurface;
    return DDrawSurfaceInternal::DeleteAttachedSurface((uint32_t)(uintptr_t)self, attachedAddr);
}

static int DDSV4_EnumAttachedSurfaces(void* self, void* lpContext, void* lpEnumCallback) {
    return DDrawSurfaceInternal::EnumAttachedSurfaces((uint32_t)(uintptr_t)self,
        (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumCallback, 4);
}

static int DDSV4_GetClipper(void* self, void** lplpDDClipper) {
    uint32_t clipperAddr = 0;
    int res = DDrawSurfaceInternal::GetClipper((uint32_t)(uintptr_t)self, clipperAddr);
    if (res == 0 && lplpDDClipper && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDClipper, clipperAddr);
    }
    return res;
}

static int DDSV4_GetPalette(void* self, void** lplpDDPalette) {
    uint32_t palAddr = 0;
    int res = DDrawSurfaceInternal::GetPalette((uint32_t)(uintptr_t)self, palAddr);
    if (lplpDDPalette && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDPalette, res == 0 ? palAddr : 0);
    }
    return res;
}

static int DDSV4_GetColorKey(void* self, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::GetColorKey((uint32_t)(uintptr_t)self, dwFlags, lpDDColorKey);
}

// Private data: the IDirectDrawSurface7 implementation (dds_v7.cpp).
static int DDSV4_SetPrivateData(void* self, void* guidTag, void* lpData, uint32_t cbSize, uint32_t dwFlags) {
    return DDrawSurfaceInternal::SetPrivateData((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)guidTag,
                                                (uint32_t)(uintptr_t)lpData, cbSize, dwFlags);
}

static int DDSV4_GetPrivateData(void* self, void* guidTag, void* lpBuffer, uint32_t* lpcbBufferSize) {
    return DDrawSurfaceInternal::GetPrivateData((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)guidTag,
                                                (uint32_t)(uintptr_t)lpBuffer, (uint32_t)(uintptr_t)lpcbBufferSize);
}

static int DDSV4_FreePrivateData(void* self, void* guidTag) {
    return DDrawSurfaceInternal::FreePrivateData((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)guidTag);
}

static int DDSV4_GetUniquenessValue(void* self, uint32_t* lpValue) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(addr);
    uint32_t val = surface ? surface->uniquenessValue : 0;
    if (lpValue && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lpValue, val);
    }
    return 0;
}

static int DDSV4_ChangeUniquenessValue(void* self) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(addr);
    if (surface) surface->uniquenessValue++;
    return 0;
}

static int DDSV4_SetSurfaceDesc(void* self, void* lpDDSurfaceDesc, uint32_t dwFlags) {
    return DDrawSurfaceInternal::SetSurfaceDesc((uint32_t)(uintptr_t)self,
        (uint32_t)(uintptr_t)lpDDSurfaceDesc, 4, dwFlags);
}

static int DDSV4_GetDDInterface(void* self, void** lplpDD) {
    if (!lplpDD) return DDERR_INVALIDPARAMS;
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(addr);
    uint32_t ddAddr = surface ? surface->parentDDAddr : 0;
    if (lplpDD && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDD, ddAddr);
    }
    if (ddAddr) DDraw::MyDD_AddRef((void*)(uintptr_t)ddAddr); // COM: the caller releases it
    return ddAddr ? 0 : 0x80004005;
}

static int DDSV4_Fallback(void* self) {
    LOG_INFO << "[DDSV4] Unimplemented method called!" << std::endl;
    return 0x80004001; // E_NOTIMPL
}


// Factory
void CreateIDirectDrawSurfaceV4(uint32_t objAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    static uint32_t s_sharedVTable = 0;
    if (!s_sharedVTable) {
        s_sharedVTable = ::guest::alloc(45 * 4);
        auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
            uint32_t guestAddr = engine->RegisterStub("dds_v4", name, hostStub, args);
            engine->Write32(s_sharedVTable + (idx * 4), guestAddr);
        };
        reg(0, "QueryInterface", DDSV4_QueryInterface, 3);
        reg(1, "AddRef", DDSV4_AddRef, 1);
        reg(2, "Release", DDSV4_Release, 1);
        reg(3, "AddAttachedSurface", DDSV4_AddAttachedSurface, 2);
        reg(4, "AddOverlayDirtyRect", DDSV4_Fallback, 2);
        reg(5, "Blt", DDSV4_Blt, 6);
        reg(6, "BltBatch", DDSV4_Fallback, 4);
        reg(7, "BltFast", DDSV4_BltFast, 6);
        reg(8, "DeleteAttachedSurface", DDSV4_DeleteAttachedSurface, 3);
        reg(9, "EnumAttachedSurfaces", DDSV4_EnumAttachedSurfaces, 3);
        reg(10, "EnumOverlayZOrders", DDSV4_Fallback, 4);
        reg(11, "Flip", DDSV4_Flip, 3);
        reg(12, "GetAttachedSurface", DDSV4_GetAttachedSurface, 3);
        reg(13, "GetBltStatus", DDSV4_GetBltStatus, 2);
        reg(14, "GetCaps", DDSV4_GetCaps, 2);
        reg(15, "GetClipper", DDSV4_GetClipper, 2);
        reg(16, "GetColorKey", DDSV4_GetColorKey, 3);
        reg(17, "GetDC", DDSV4_GetDC, 2);
        reg(18, "GetFlipStatus", DDSV4_GetFlipStatus, 2);
        reg(19, "GetOverlayPosition", DDSV4_Fallback, 3);
        reg(20, "GetPalette", DDSV4_GetPalette, 2);
        reg(21, "GetPixelFormat", DDSV4_GetPixelFormat, 2);
        reg(22, "GetSurfaceDesc", DDSV4_GetSurfaceDesc, 2);
        reg(23, "Initialize", DDSV4_Fallback, 3);
        reg(24, "IsLost", DDSV4_IsLost, 1);
        reg(25, "Lock", DDSV4_Lock, 5);
        reg(26, "ReleaseDC", DDSV4_ReleaseDC, 2);
        reg(27, "Restore", DDSV4_Restore, 1);
        reg(28, "SetClipper", DDSV4_SetClipper, 2);
        reg(29, "SetColorKey", DDSV4_SetColorKey, 3);
        reg(30, "SetOverlayPosition", DDSV4_Fallback, 3);
        reg(31, "SetPalette", DDSV4_SetPalette, 2);
        reg(32, "Unlock", DDSV4_Unlock, 2);
        reg(33, "UpdateOverlay", DDSV4_Fallback, 6);
        reg(34, "UpdateOverlayDisplay", DDSV4_Fallback, 2);
        reg(35, "UpdateOverlayZOrder", DDSV4_Fallback, 3);
        reg(36, "GetDDInterface", DDSV4_GetDDInterface, 2);
        reg(37, "PageLock", DDSV4_PageLock, 2);
        reg(38, "PageUnlock", DDSV4_PageUnlock, 2);
        reg(39, "SetSurfaceDesc", DDSV4_SetSurfaceDesc, 3);
        reg(40, "SetPrivateData", DDSV4_SetPrivateData, 5);
        reg(41, "GetPrivateData", DDSV4_GetPrivateData, 4);
        reg(42, "FreePrivateData", DDSV4_FreePrivateData, 2);
        reg(43, "GetUniquenessValue", DDSV4_GetUniquenessValue, 1);
        reg(44, "ChangeUniquenessValue", DDSV4_ChangeUniquenessValue, 1);
    }
    engine->Write32(objAddr, s_sharedVTable);
}

} // namespace DDraw
