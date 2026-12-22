#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "boundary.hpp"
#include "diagnostics/log.h"
#include <cstring>
#include <iostream>
#include <vector>

namespace DDraw {

// --- v1 Surface Stubs ---

static int DDSV1_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DDraw::MyDDS_QueryInterface(self, riid, ppvObj);
}

static uint32_t DDSV1_AddRef(void* self) {
    return DDraw::MyDD_AddRef(self);
}

static uint32_t DDSV1_Release(void* self) {
    return DDraw::MyDD_Release(self);
}

static int DDSV1_Lock(void* self, void* lpDestRect, void* lpDDSurfaceDesc, uint32_t dwFlags, void* hEvent) {
    return DDrawSurfaceInternal::LockToGuest((uint32_t)(uintptr_t)self, lpDestRect, (uint32_t)(uintptr_t)lpDDSurfaceDesc, dwFlags);
}

static int DDSV1_Unlock(void* self, void* lpRect) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    uint32_t vtable = (engine && selfAddr) ? engine->Read32(selfAddr) : 0;
    uint32_t unlockStub = (engine && vtable) ? engine->Read32(vtable + (32 * 4)) : 0;
#if LOGGING_ENABLED
    LOG_INFO << "[DDSV1] Unlock self=0x" << std::hex << selfAddr
             << " lpRect=0x" << (uint32_t)(uintptr_t)lpRect
             << " vtbl=0x" << vtable
             << " unlock=0x" << unlockStub << std::dec << std::endl;
#endif
    return DDrawSurfaceInternal::Unlock((uint32_t)(uintptr_t)self);
}

static int DDSV1_Flip(void* self, void* lpDDSurfaceTargetOverride, uint32_t dwFlags) {
    return DDrawSurfaceInternal::Flip((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSurfaceTargetOverride, dwFlags);
}

static int DDSV1_Blt(void* self, void* lpDestRect, void* lpDDSrcSurface, void* lpSrcRect, uint32_t dwFlags, void* lpDDBltFx) {
    return DDrawSurfaceInternal::Blt((uint32_t)(uintptr_t)self, lpDestRect, (uint32_t)(uintptr_t)lpDDSrcSurface, lpSrcRect, dwFlags, lpDDBltFx);
}

static int DDSV1_BltFast(void* self, uint32_t x, uint32_t y, void* lpDDSrcSurface, void* lpSrcRect, uint32_t dwFlags) {
    return DDrawSurfaceInternal::BltFast((uint32_t)(uintptr_t)self, x, y, (uint32_t)(uintptr_t)lpDDSrcSurface, lpSrcRect, dwFlags);
}

static int DDSV1_GetSurfaceDesc(void* self, void* lpDDSurfaceDesc) {
    return DDrawSurfaceInternal::GetSurfaceDescToGuest((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSurfaceDesc, 1);
}

static int DDSV1_GetPixelFormat(void* self, void* lpDDPixelFormat) {
    InternalSurfaceDesc desc{};
    int res = DDrawSurfaceInternal::GetSurfaceDesc((uint32_t)(uintptr_t)self, desc);
    if (res == 0) {
        DDrawInternal::MapPixelFormatToGuest((uint32_t)(uintptr_t)lpDDPixelFormat, desc.ddpfPixelFormat);
    }
    return res;
}

static int DDSV1_GetCaps(void* self, void* lpDDSCaps) {
    InternalSurfaceDesc desc{};
    int res = DDrawSurfaceInternal::GetSurfaceDesc((uint32_t)(uintptr_t)self, desc);
    if (res == 0 && lpDDSCaps) {
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lpDDSCaps, desc.ddsCaps);
    }
    return res;
}

static int DDSV1_SetPalette(void* self, void* lpDDPalette) {
    return DDrawSurfaceInternal::SetPalette((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDPalette);
}

static int DDSV1_SetColorKey(void* self, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::SetColorKey((uint32_t)(uintptr_t)self, dwFlags, lpDDColorKey);
}

static int DDSV1_SetClipper(void* self, void* lpDDClipper) {
    return DDrawSurfaceInternal::SetClipper((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDClipper);
}

static int DDSV1_GetDC(void* self, void** lphDC) {
    return DDrawSurfaceInternal::GetDC((uint32_t)(uintptr_t)self, lphDC);
}

static int DDSV1_ReleaseDC(void* self, void* hDC) {
    return DDrawSurfaceInternal::ReleaseDC((uint32_t)(uintptr_t)self, hDC);
}

static int DDSV1_IsLost(void* self) {
    return DDrawSurfaceInternal::CheckLost((uint32_t)(uintptr_t)self);
}

static int DDSV1_Restore(void* self) {
    return DDrawSurfaceInternal::RestoreSurface((uint32_t)(uintptr_t)self);
}

static int DDSV1_GetAttachedSurface(void* self, void* lpDDSCaps, void** lplpDDAttachedSurface) {
    uint32_t attachedAddr = 0;
    int result = DDrawSurfaceInternal::GetAttachedSurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSCaps, attachedAddr);
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (result == 0 && attachedAddr != 0) {
        // This interface version of the attached surface, AddRef'd for the caller.
        const uint32_t iface = DDrawSurfaceInternal::InterfaceFor(attachedAddr, 1);
        DDrawSurfaceInternal::SurfaceAddRef(iface);
        if (engine && lplpDDAttachedSurface) engine->Write32((uint32_t)(uintptr_t)lplpDDAttachedSurface, iface);
    } else if (engine && lplpDDAttachedSurface) {
        engine->Write32((uint32_t)(uintptr_t)lplpDDAttachedSurface, 0);
    }
    return result;
}

static int DDSV1_GetBltStatus(void* self, uint32_t dwFlags) {
    return DDrawSurfaceInternal::GetBltStatus((uint32_t)(uintptr_t)self, dwFlags);
}

static int DDSV1_GetFlipStatus(void* self, uint32_t dwFlags) {
    return DDrawSurfaceInternal::GetFlipStatus((uint32_t)(uintptr_t)self, dwFlags);
}

static int DDSV1_AddAttachedSurface(void* self, void* lpDDSAttachedSurface) {
    return DDrawSurfaceInternal::AddAttachedSurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lpDDSAttachedSurface, 1);
}

static int DDSV1_DeleteAttachedSurface(void* self, uint32_t dwFlags, void* lpDDSAttachedSurface) {
    LOG_INFO << "[DDSV1] DeleteAttachedSurface self=0x" << std::hex << (uint32_t)(uintptr_t)self
             << " flags=0x" << dwFlags
             << " surf=0x" << (uint32_t)(uintptr_t)lpDDSAttachedSurface << std::dec << std::endl;
    uint32_t attachedAddr = (uint32_t)(uintptr_t)lpDDSAttachedSurface;
    return DDrawSurfaceInternal::DeleteAttachedSurface((uint32_t)(uintptr_t)self, attachedAddr);
}

static int DDSV1_EnumAttachedSurfaces(void* self, void* lpContext, void* lpEnumCallback) {
    LOG_INFO << "[DDSV1] EnumAttachedSurfaces self=0x" << std::hex << (uint32_t)(uintptr_t)self
             << " ctx=0x" << (uint32_t)(uintptr_t)lpContext
             << " cb=0x" << (uint32_t)(uintptr_t)lpEnumCallback << std::dec << std::endl;
    return DDrawSurfaceInternal::EnumAttachedSurfaces((uint32_t)(uintptr_t)self,
        (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumCallback, 1);
}

static int DDSV1_GetClipper(void* self, void** lplpDDClipper) {
    uint32_t clipperAddr = 0;
    int res = DDrawSurfaceInternal::GetClipper((uint32_t)(uintptr_t)self, clipperAddr);
    if (res == 0 && lplpDDClipper && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDClipper, clipperAddr);
    }
    return res;
}

static int DDSV1_GetPalette(void* self, void** lplpDDPalette) {
    uint32_t palAddr = 0;
    int res = DDrawSurfaceInternal::GetPalette((uint32_t)(uintptr_t)self, palAddr);
    if (lplpDDPalette && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDPalette, res == 0 ? palAddr : 0);
    }
    return res;
}

static int DDSV1_GetColorKey(void* self, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::GetColorKey((uint32_t)(uintptr_t)self, dwFlags, lpDDColorKey);
}

static int DDSV1_Fallback(void* self) {
    LOG_INFO << "[DDSV1] Unimplemented method called!" << std::endl;
    return 0x80004001; // E_NOTIMPL
}

// Factory
void CreateIDirectDrawSurfaceV1(uint32_t objAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    static uint32_t s_sharedVTable = 0;
    static uint32_t s_lockStub = 0;
    static uint32_t s_unlockStub = 0;
    if (!s_sharedVTable) {
        s_sharedVTable = ::guest::alloc(36 * 4);
        auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
            uint32_t guestAddr = engine->RegisterStub("dds_v1", name, hostStub, args);
            engine->Write32(s_sharedVTable + (idx * 4), guestAddr);
            if (idx == 25) s_lockStub = guestAddr;
            if (idx == 32) s_unlockStub = guestAddr;
        };
        reg(0, "QueryInterface", DDSV1_QueryInterface, 3);
        reg(1, "AddRef", DDSV1_AddRef, 1);
        reg(2, "Release", DDSV1_Release, 1);
        reg(3, "AddAttachedSurface", DDSV1_AddAttachedSurface, 2);
        reg(4, "AddOverlayDirtyRect", DDSV1_Fallback, 2);
        reg(5, "Blt", DDSV1_Blt, 6);
        reg(6, "BltBatch", DDSV1_Fallback, 4);
        reg(7, "BltFast", DDSV1_BltFast, 6);
        reg(8, "DeleteAttachedSurface", DDSV1_DeleteAttachedSurface, 3);
        reg(9, "EnumAttachedSurfaces", DDSV1_EnumAttachedSurfaces, 3);
        reg(10, "EnumOverlayZOrders", DDSV1_Fallback, 4);
        reg(11, "Flip", DDSV1_Flip, 3);
        reg(12, "GetAttachedSurface", DDSV1_GetAttachedSurface, 3);
        reg(13, "GetBltStatus", DDSV1_GetBltStatus, 2);
        reg(14, "GetCaps", DDSV1_GetCaps, 2);
        reg(15, "GetClipper", DDSV1_GetClipper, 2);
        reg(16, "GetColorKey", DDSV1_GetColorKey, 3);
        reg(17, "GetDC", DDSV1_GetDC, 2);
        reg(18, "GetFlipStatus", DDSV1_GetFlipStatus, 2);
        reg(19, "GetOverlayPosition", DDSV1_Fallback, 3);
        reg(20, "GetPalette", DDSV1_GetPalette, 2);
        reg(21, "GetPixelFormat", DDSV1_GetPixelFormat, 2);
        reg(22, "GetSurfaceDesc", DDSV1_GetSurfaceDesc, 2);
        reg(23, "Initialize", DDSV1_Fallback, 3);
        reg(24, "IsLost", DDSV1_IsLost, 1);
        reg(25, "Lock", DDSV1_Lock, 5);
        reg(26, "ReleaseDC", DDSV1_ReleaseDC, 2);
        reg(27, "Restore", DDSV1_Restore, 1);
        reg(28, "SetClipper", DDSV1_SetClipper, 2);
        reg(29, "SetColorKey", DDSV1_SetColorKey, 3);
        reg(30, "SetOverlayPosition", DDSV1_Fallback, 3);
        reg(31, "SetPalette", DDSV1_SetPalette, 2);
        reg(32, "Unlock", DDSV1_Unlock, 2);
        reg(33, "UpdateOverlay", DDSV1_Fallback, 6);
        reg(34, "UpdateOverlayDisplay", DDSV1_Fallback, 2);
        reg(35, "UpdateOverlayZOrder", DDSV1_Fallback, 3);
    }
    engine->Write32(objAddr, s_sharedVTable);
    LOG_INFO << "[DDSV1] CreateSurfaceV1 obj=0x" << std::hex << objAddr
              << " vtbl=0x" << s_sharedVTable
              << " lock=0x" << s_lockStub
              << " unlock=0x" << s_unlockStub << std::dec << std::endl;
}

} // namespace DDraw
