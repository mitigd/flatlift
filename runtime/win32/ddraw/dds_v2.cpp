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

// --- v2 Surface Stubs ---

static int DDSV2_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DDraw::MyDDS_QueryInterface(self, riid, ppvObj);
}

static uint32_t DDSV2_AddRef(void* self) {
    return DDraw::MyDD_AddRef(self);
}

static uint32_t DDSV2_Release(void* self) {
    return DDraw::MyDD_Release(self);
}

static int DDSV2_Lock(void* self, void* lpDestRect, void* lpDDSurfaceDesc, uint32_t dwFlags, void* hEvent) {
    return DDrawSurfaceInternal::LockToGuest((uint32_t)(uintptr_t)self, lpDestRect, (uint32_t)(uintptr_t)lpDDSurfaceDesc, dwFlags);
}

static int DDSV2_Unlock(void* self, void* lpRect) {
    return DDrawSurfaceInternal::Unlock((uint32_t)(uintptr_t)self);
}

static int DDSV2_Flip(void* self, void* lpDDSurfaceTargetOverride, uint32_t dwFlags) {
    return DDrawSurfaceInternal::Flip((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSurfaceTargetOverride, dwFlags);
}

static int DDSV2_Blt(void* self, void* lpDestRect, void* lpDDSrcSurface, void* lpSrcRect, uint32_t dwFlags, void* lpDDBltFx) {
    return DDrawSurfaceInternal::Blt((uint32_t)(uintptr_t)self, lpDestRect, (uint32_t)(uintptr_t)lpDDSrcSurface, lpSrcRect, dwFlags, lpDDBltFx);
}

static int DDSV2_BltFast(void* self, uint32_t x, uint32_t y, void* lpDDSrcSurface, void* lpSrcRect, uint32_t dwFlags) {
    return DDrawSurfaceInternal::BltFast((uint32_t)(uintptr_t)self, x, y, (uint32_t)(uintptr_t)lpDDSrcSurface, lpSrcRect, dwFlags);
}

static int DDSV2_GetSurfaceDesc(void* self, void* lpDDSurfaceDesc) {
    return DDrawSurfaceInternal::GetSurfaceDescToGuest((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSurfaceDesc, 2);
}

static int DDSV2_GetPixelFormat(void* self, void* lpDDPixelFormat) {
    InternalSurfaceDesc desc{};
    int res = DDrawSurfaceInternal::GetSurfaceDesc((uint32_t)(uintptr_t)self, desc);
    if (res == 0) {
        DDrawInternal::MapPixelFormatToGuest((uint32_t)(uintptr_t)lpDDPixelFormat, desc.ddpfPixelFormat);
    }
    return res;
}

static int DDSV2_GetCaps(void* self, void* lpDDSCaps) {
    InternalSurfaceDesc desc{};
    int res = DDrawSurfaceInternal::GetSurfaceDesc((uint32_t)(uintptr_t)self, desc);
    if (res == 0 && lpDDSCaps) {
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lpDDSCaps, desc.ddsCaps);
    }
    return res;
}

static int DDSV2_SetPalette(void* self, void* lpDDPalette) {
    return DDrawSurfaceInternal::SetPalette((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDPalette);
}

static int DDSV2_SetColorKey(void* self, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::SetColorKey((uint32_t)(uintptr_t)self, dwFlags, lpDDColorKey);
}

static int DDSV2_SetClipper(void* self, void* lpDDClipper) {
    return DDrawSurfaceInternal::SetClipper((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDClipper);
}

static int DDSV2_GetDC(void* self, void** lphDC) {
    return DDrawSurfaceInternal::GetDC((uint32_t)(uintptr_t)self, lphDC);
}

static int DDSV2_ReleaseDC(void* self, void* hDC) {
    return DDrawSurfaceInternal::ReleaseDC((uint32_t)(uintptr_t)self, hDC);
}

static int DDSV2_IsLost(void* self) {
    return DDrawSurfaceInternal::CheckLost((uint32_t)(uintptr_t)self);
}

static int DDSV2_Restore(void* self) {
    return DDrawSurfaceInternal::RestoreSurface((uint32_t)(uintptr_t)self);
}

static int DDSV2_GetAttachedSurface(void* self, void* lpDDSCaps, void** lplpDDAttachedSurface) {
    uint32_t attachedAddr = 0;
    int result = DDrawSurfaceInternal::GetAttachedSurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSCaps, attachedAddr);
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (result == 0 && attachedAddr != 0) {
        // This interface version of the attached surface, AddRef'd for the caller.
        const uint32_t iface = DDrawSurfaceInternal::InterfaceFor(attachedAddr, 2);
        DDrawSurfaceInternal::SurfaceAddRef(iface);
        if (engine && lplpDDAttachedSurface) engine->Write32((uint32_t)(uintptr_t)lplpDDAttachedSurface, iface);
    } else if (engine && lplpDDAttachedSurface) {
        engine->Write32((uint32_t)(uintptr_t)lplpDDAttachedSurface, 0);
    }
    return result;
}

static int DDSV2_GetBltStatus(void* self, uint32_t dwFlags) {
    return DDrawSurfaceInternal::GetBltStatus((uint32_t)(uintptr_t)self, dwFlags);
}

static int DDSV2_GetFlipStatus(void* self, uint32_t dwFlags) {
    return DDrawSurfaceInternal::GetFlipStatus((uint32_t)(uintptr_t)self, dwFlags);
}

static int DDSV2_PageLock(void* self, uint32_t dwFlags) {
    return 0; // DD_OK
}

static int DDSV2_PageUnlock(void* self, uint32_t dwFlags) {
    return 0; // DD_OK
}

static int DDSV2_AddAttachedSurface(void* self, void* lpDDSAttachedSurface) {
    return DDrawSurfaceInternal::AddAttachedSurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSAttachedSurface, 2);
}

static int DDSV2_DeleteAttachedSurface(void* self, uint32_t dwFlags, void* lpDDSAttachedSurface) {
    uint32_t attachedAddr = (uint32_t)(uintptr_t)lpDDSAttachedSurface;
    return DDrawSurfaceInternal::DeleteAttachedSurface((uint32_t)(uintptr_t)self, attachedAddr);
}

static int DDSV2_EnumAttachedSurfaces(void* self, void* lpContext, void* lpEnumCallback) {
    return DDrawSurfaceInternal::EnumAttachedSurfaces((uint32_t)(uintptr_t)self,
        (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumCallback, 2);
}

static int DDSV2_GetClipper(void* self, void** lplpDDClipper) {
    uint32_t clipperAddr = 0;
    int res = DDrawSurfaceInternal::GetClipper((uint32_t)(uintptr_t)self, clipperAddr);
    if (res == 0 && lplpDDClipper && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDClipper, clipperAddr);
    }
    return res;
}

static int DDSV2_GetPalette(void* self, void** lplpDDPalette) {
    uint32_t palAddr = 0;
    int res = DDrawSurfaceInternal::GetPalette((uint32_t)(uintptr_t)self, palAddr);
    if (lplpDDPalette && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDPalette, res == 0 ? palAddr : 0);
    }
    return res;
}

static int DDSV2_GetColorKey(void* self, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::GetColorKey((uint32_t)(uintptr_t)self, dwFlags, lpDDColorKey);
}

static int DDSV2_GetDDInterface(void* self, void** lplpDD) {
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

static int DDSV2_Fallback(void* self) {
    LOG_INFO << "[DDSV2] Unimplemented method called!" << std::endl;
    return 0x80004001; // E_NOTIMPL
}

// Factory
void CreateIDirectDrawSurfaceV2(uint32_t objAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    static uint32_t s_sharedVTable = 0;
    if (!s_sharedVTable) {
        s_sharedVTable = ::guest::alloc(39 * 4);
        auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
            uint32_t guestAddr = engine->RegisterStub("dds_v2", name, hostStub, args);
            engine->Write32(s_sharedVTable + (idx * 4), guestAddr);
        };
        reg(0, "QueryInterface", DDSV2_QueryInterface, 3);
        reg(1, "AddRef", DDSV2_AddRef, 1);
        reg(2, "Release", DDSV2_Release, 1);
        reg(3, "AddAttachedSurface", DDSV2_AddAttachedSurface, 2);
        reg(4, "AddOverlayDirtyRect", DDSV2_Fallback, 2);
        reg(5, "Blt", DDSV2_Blt, 6);
        reg(6, "BltBatch", DDSV2_Fallback, 4);
        reg(7, "BltFast", DDSV2_BltFast, 6);
        reg(8, "DeleteAttachedSurface", DDSV2_DeleteAttachedSurface, 3);
        reg(9, "EnumAttachedSurfaces", DDSV2_EnumAttachedSurfaces, 3);
        reg(10, "EnumOverlayZOrders", DDSV2_Fallback, 4);
        reg(11, "Flip", DDSV2_Flip, 3);
        reg(12, "GetAttachedSurface", DDSV2_GetAttachedSurface, 3);
        reg(13, "GetBltStatus", DDSV2_GetBltStatus, 2);
        reg(14, "GetCaps", DDSV2_GetCaps, 2);
        reg(15, "GetClipper", DDSV2_GetClipper, 2);
        reg(16, "GetColorKey", DDSV2_GetColorKey, 3);
        reg(17, "GetDC", DDSV2_GetDC, 2);
        reg(18, "GetFlipStatus", DDSV2_GetFlipStatus, 2);
        reg(19, "GetOverlayPosition", DDSV2_Fallback, 3);
        reg(20, "GetPalette", DDSV2_GetPalette, 2);
        reg(21, "GetPixelFormat", DDSV2_GetPixelFormat, 2);
        reg(22, "GetSurfaceDesc", DDSV2_GetSurfaceDesc, 2);
        reg(23, "Initialize", DDSV2_Fallback, 3);
        reg(24, "IsLost", DDSV2_IsLost, 1);
        reg(25, "Lock", DDSV2_Lock, 5);
        reg(26, "ReleaseDC", DDSV2_ReleaseDC, 2);
        reg(27, "Restore", DDSV2_Restore, 1);
        reg(28, "SetClipper", DDSV2_SetClipper, 2);
        reg(29, "SetColorKey", DDSV2_SetColorKey, 3);
        reg(30, "SetOverlayPosition", DDSV2_Fallback, 3);
        reg(31, "SetPalette", DDSV2_SetPalette, 2);
        reg(32, "Unlock", DDSV2_Unlock, 2);
        reg(33, "UpdateOverlay", DDSV2_Fallback, 6);
        reg(34, "UpdateOverlayDisplay", DDSV2_Fallback, 2);
        reg(35, "UpdateOverlayZOrder", DDSV2_Fallback, 3);
        reg(36, "GetDDInterface", DDSV2_GetDDInterface, 2);
        reg(37, "PageLock", DDSV2_PageLock, 2);
        reg(38, "PageUnlock", DDSV2_PageUnlock, 2);
    }
    engine->Write32(objAddr, s_sharedVTable);
}

} // namespace DDraw
