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

namespace DDraw {

// --- v3 Surface Stubs ---

static int DDSV3_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DDraw::MyDDS_QueryInterface(self, riid, ppvObj);
}

static uint32_t DDSV3_AddRef(void* self) {
    return DDraw::MyDD_AddRef(self);
}

static uint32_t DDSV3_Release(void* self) {
    return DDraw::MyDD_Release(self);
}

static int DDSV3_Lock(void* self, void* lpDestRect, void* lpDDSurfaceDesc, uint32_t dwFlags, void* hEvent) {
    return DDrawSurfaceInternal::LockToGuest((uint32_t)(uintptr_t)self, lpDestRect, (uint32_t)(uintptr_t)lpDDSurfaceDesc, dwFlags);
}

static int DDSV3_Unlock(void* self, void* lpRect) {
    return DDrawSurfaceInternal::Unlock((uint32_t)(uintptr_t)self);
}

static int DDSV3_Flip(void* self, void* lpDDSurfaceTargetOverride, uint32_t dwFlags) {
    return DDrawSurfaceInternal::Flip((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSurfaceTargetOverride, dwFlags);
}

static int DDSV3_Blt(void* self, void* lpDestRect, void* lpDDSrcSurface, void* lpSrcRect, uint32_t dwFlags, void* lpDDBltFx) {
    return DDrawSurfaceInternal::Blt((uint32_t)(uintptr_t)self, lpDestRect, (uint32_t)(uintptr_t)lpDDSrcSurface, lpSrcRect, dwFlags, lpDDBltFx);
}

static int DDSV3_BltFast(void* self, uint32_t x, uint32_t y, void* lpDDSrcSurface, void* lpSrcRect, uint32_t dwFlags) {
    return DDrawSurfaceInternal::BltFast((uint32_t)(uintptr_t)self, x, y, (uint32_t)(uintptr_t)lpDDSrcSurface, lpSrcRect, dwFlags);
}

static int DDSV3_GetSurfaceDesc(void* self, void* lpDDSurfaceDesc) {
    return DDrawSurfaceInternal::GetSurfaceDescToGuest((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSurfaceDesc, 3);
}

static int DDSV3_GetPixelFormat(void* self, void* lpDDPixelFormat) {
    InternalSurfaceDesc desc{};
    int res = DDrawSurfaceInternal::GetSurfaceDesc((uint32_t)(uintptr_t)self, desc);
    if (res == 0) {
        DDrawInternal::MapPixelFormatToGuest((uint32_t)(uintptr_t)lpDDPixelFormat, desc.ddpfPixelFormat);
    }
    return res;
}

static int DDSV3_GetCaps(void* self, void* lpDDSCaps) {
    InternalSurfaceDesc desc{};
    int res = DDrawSurfaceInternal::GetSurfaceDesc((uint32_t)(uintptr_t)self, desc);
    if (res == 0 && lpDDSCaps) {
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lpDDSCaps, desc.ddsCaps);
    }
    return res;
}

static int DDSV3_SetPalette(void* self, void* lpDDPalette) {
    return DDrawSurfaceInternal::SetPalette((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDPalette);
}

static int DDSV3_SetColorKey(void* self, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::SetColorKey((uint32_t)(uintptr_t)self, dwFlags, lpDDColorKey);
}

static int DDSV3_SetClipper(void* self, void* lpDDClipper) {
    return DDrawSurfaceInternal::SetClipper((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDClipper);
}

static int DDSV3_GetDC(void* self, void** lphDC) {
    return DDrawSurfaceInternal::GetDC((uint32_t)(uintptr_t)self, lphDC);
}

static int DDSV3_ReleaseDC(void* self, void* hDC) {
    return DDrawSurfaceInternal::ReleaseDC((uint32_t)(uintptr_t)self, hDC);
}

static int DDSV3_IsLost(void* self) {
    return DDrawSurfaceInternal::CheckLost((uint32_t)(uintptr_t)self);
}

static int DDSV3_Restore(void* self) {
    return DDrawSurfaceInternal::RestoreSurface((uint32_t)(uintptr_t)self);
}

static int DDSV3_GetAttachedSurface(void* self, void* lpDDSCaps, void** lplpDDAttachedSurface) {
    uint32_t attachedAddr = 0;
    int result = DDrawSurfaceInternal::GetAttachedSurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSCaps, attachedAddr);
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (result == 0 && attachedAddr != 0) {
        // This interface version of the attached surface, AddRef'd for the caller.
        const uint32_t iface = DDrawSurfaceInternal::InterfaceFor(attachedAddr, 3);
        DDrawSurfaceInternal::SurfaceAddRef(iface);
        if (engine && lplpDDAttachedSurface) engine->Write32((uint32_t)(uintptr_t)lplpDDAttachedSurface, iface);
    } else if (engine && lplpDDAttachedSurface) {
        engine->Write32((uint32_t)(uintptr_t)lplpDDAttachedSurface, 0);
    }
    return result;
}

static int DDSV3_GetBltStatus(void* self, uint32_t dwFlags) {
    return DDrawSurfaceInternal::GetBltStatus((uint32_t)(uintptr_t)self, dwFlags);
}

static int DDSV3_GetFlipStatus(void* self, uint32_t dwFlags) {
    return DDrawSurfaceInternal::GetFlipStatus((uint32_t)(uintptr_t)self, dwFlags);
}

static int DDSV3_PageLock(void* self, uint32_t dwFlags) {
    return 0; // DD_OK
}

static int DDSV3_PageUnlock(void* self, uint32_t dwFlags) {
    return 0; // DD_OK
}

static int DDSV3_AddAttachedSurface(void* self, void* lpDDSAttachedSurface) {
    return DDrawSurfaceInternal::AddAttachedSurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSAttachedSurface, 3);
}

static int DDSV3_DeleteAttachedSurface(void* self, uint32_t dwFlags, void* lpDDSAttachedSurface) {
    uint32_t attachedAddr = (uint32_t)(uintptr_t)lpDDSAttachedSurface;
    return DDrawSurfaceInternal::DeleteAttachedSurface((uint32_t)(uintptr_t)self, attachedAddr);
}

static int DDSV3_EnumAttachedSurfaces(void* self, void* lpContext, void* lpEnumCallback) {
    return DDrawSurfaceInternal::EnumAttachedSurfaces((uint32_t)(uintptr_t)self,
        (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumCallback, 3);
}

static int DDSV3_GetClipper(void* self, void** lplpDDClipper) {
    uint32_t clipperAddr = 0;
    int res = DDrawSurfaceInternal::GetClipper((uint32_t)(uintptr_t)self, clipperAddr);
    if (res == 0 && lplpDDClipper && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDClipper, clipperAddr);
    }
    return res;
}

static int DDSV3_GetPalette(void* self, void** lplpDDPalette) {
    uint32_t palAddr = 0;
    int res = DDrawSurfaceInternal::GetPalette((uint32_t)(uintptr_t)self, palAddr);
    if (lplpDDPalette && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDPalette, res == 0 ? palAddr : 0);
    }
    return res;
}

static int DDSV3_GetColorKey(void* self, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::GetColorKey((uint32_t)(uintptr_t)self, dwFlags, lpDDColorKey);
}

static int DDSV3_SetSurfaceDesc(void* self, void* lpDDSurfaceDesc, uint32_t dwFlags) {
    return DDrawSurfaceInternal::SetSurfaceDesc((uint32_t)(uintptr_t)self,
        (uint32_t)(uintptr_t)lpDDSurfaceDesc, 3, dwFlags);
}

static int DDSV3_GetDDInterface(void* self, void** lplpDD) {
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

static int DDSV3_Fallback(void* self) {
    LOG_INFO << "[DDSV3] Unimplemented method called!" << std::endl;
    return 0x80004001; // E_NOTIMPL
}

// Factory
void CreateIDirectDrawSurfaceV3(uint32_t objAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    static uint32_t s_sharedVTable = 0;
    if (!s_sharedVTable) {
        s_sharedVTable = ::guest::alloc(40 * 4);
        auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
            uint32_t guestAddr = engine->RegisterStub("dds_v3", name, hostStub, args);
            engine->Write32(s_sharedVTable + (idx * 4), guestAddr);
        };
        reg(0, "QueryInterface", DDSV3_QueryInterface, 3);
        reg(1, "AddRef", DDSV3_AddRef, 1);
        reg(2, "Release", DDSV3_Release, 1);
        reg(3, "AddAttachedSurface", DDSV3_AddAttachedSurface, 2);
        reg(4, "AddOverlayDirtyRect", DDSV3_Fallback, 2);
        reg(5, "Blt", DDSV3_Blt, 6);
        reg(6, "BltBatch", DDSV3_Fallback, 4);
        reg(7, "BltFast", DDSV3_BltFast, 6);
        reg(8, "DeleteAttachedSurface", DDSV3_DeleteAttachedSurface, 3);
        reg(9, "EnumAttachedSurfaces", DDSV3_EnumAttachedSurfaces, 3);
        reg(10, "EnumOverlayZOrders", DDSV3_Fallback, 4);
        reg(11, "Flip", DDSV3_Flip, 3);
        reg(12, "GetAttachedSurface", DDSV3_GetAttachedSurface, 3);
        reg(13, "GetBltStatus", DDSV3_GetBltStatus, 2);
        reg(14, "GetCaps", DDSV3_GetCaps, 2);
        reg(15, "GetClipper", DDSV3_GetClipper, 2);
        reg(16, "GetColorKey", DDSV3_GetColorKey, 3);
        reg(17, "GetDC", DDSV3_GetDC, 2);
        reg(18, "GetFlipStatus", DDSV3_GetFlipStatus, 2);
        reg(19, "GetOverlayPosition", DDSV3_Fallback, 3);
        reg(20, "GetPalette", DDSV3_GetPalette, 2);
        reg(21, "GetPixelFormat", DDSV3_GetPixelFormat, 2);
        reg(22, "GetSurfaceDesc", DDSV3_GetSurfaceDesc, 2);
        reg(23, "Initialize", DDSV3_Fallback, 3);
        reg(24, "IsLost", DDSV3_IsLost, 1);
        reg(25, "Lock", DDSV3_Lock, 5);
        reg(26, "ReleaseDC", DDSV3_ReleaseDC, 2);
        reg(27, "Restore", DDSV3_Restore, 1);
        reg(28, "SetClipper", DDSV3_SetClipper, 2);
        reg(29, "SetColorKey", DDSV3_SetColorKey, 3);
        reg(30, "SetOverlayPosition", DDSV3_Fallback, 3);
        reg(31, "SetPalette", DDSV3_SetPalette, 2);
        reg(32, "Unlock", DDSV3_Unlock, 2);
        reg(33, "UpdateOverlay", DDSV3_Fallback, 6);
        reg(34, "UpdateOverlayDisplay", DDSV3_Fallback, 2);
        reg(35, "UpdateOverlayZOrder", DDSV3_Fallback, 3);
        reg(36, "GetDDInterface", DDSV3_GetDDInterface, 2);
        reg(37, "PageLock", DDSV3_PageLock, 2);
        reg(38, "PageUnlock", DDSV3_PageUnlock, 2);
        reg(39, "SetSurfaceDesc", DDSV3_SetSurfaceDesc, 3);

    }
    engine->Write32(objAddr, s_sharedVTable);
}

} // namespace DDraw
