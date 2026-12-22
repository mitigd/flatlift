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

// --- v4 Stubs ---

static int DDV4_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DDraw::MyDD_QueryInterface(self, riid, ppvObj);
}

static uint32_t DDV4_AddRef(void* self) {
    return DDraw::MyDD_AddRef(self);
}

static uint32_t DDV4_Release(void* self) {
    return DDraw::MyDD_Release(self);
}

static int DDV4_CreateClipper(void* self, uint32_t dwFlags, void** lplpDDClipper, void* pUnkOuter) {
    uint32_t guestAddr = 0;
    int res = DDrawInternal::CreateClipper(dwFlags, guestAddr);
    if (res == 0 && lplpDDClipper) {
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) {
            engine->Write32((uint32_t)(uintptr_t)lplpDDClipper, guestAddr);
        }
    }
    return res;
}

static int DDV4_CreatePalette(void* self, uint32_t dwFlags, void* lpColorTable, void** lplpDDPalette, void* pUnkOuter) {
    return DDrawInternal::CreatePaletteFor((uint32_t)(uintptr_t)self, 4, dwFlags, (uint32_t)(uintptr_t)lpColorTable,
                                           (uint32_t)(uintptr_t)lplpDDPalette, (uint32_t)(uintptr_t)pUnkOuter);
}

static int DDV4_CreateSurface(void* self, void* lpDDSurfaceDesc2, void** lplpDDSurface, void* pUnkOuter) {
    // NULL unless creation succeeds; tests and games check it after a failure.
    if (lplpDDSurface && DDraw::Host::GetEngine()) DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDSurface, 0);
    if (pUnkOuter) {
        LOG_INFO << "[DDV4] CreateSurface: pUnkOuter not NULL" << std::endl;
        return 0x80040110;
    }
    if (!lpDDSurfaceDesc2 || !lplpDDSurface) return DDERR_INVALIDPARAMS;
    InternalSurfaceDesc desc{};
    DDrawSurfaceInternal::ReadSurfaceDescFromGuest((uint32_t)(uintptr_t)lpDDSurfaceDesc2, desc, 4);
    if (desc.dwSize != 124) return DDERR_INVALIDPARAMS;
    if ((desc.ddsCaps & 0x00000004u) && !(desc.ddsCaps & 0x00000008u)) return DDERR_INVALIDCAPS;
    
    uint32_t guestSurfAddr = 0;
    int res = DDrawInternal::CreateSurface(desc, guestSurfAddr, (uint32_t)(uintptr_t)self);
    if (res == 0) DDrawSurfaceInternal::SetCreationVersion(guestSurfAddr, 4);
    if (res == 0) { // a surface made through IDirectDraw4/7 holds a reference on it
        if (InternalSurface* root = DDrawSurfaceInternal::GetSurface(guestSurfAddr)) {
            root->heldDDraw = (uint32_t)(uintptr_t)self;
            DDraw::MyDD_AddRef(self);
        }
    }
    if (res == 0 && lplpDDSurface) {
        DDraw::DDrawSurfaceInternal::SetParent(guestSurfAddr, (uint32_t)(uintptr_t)self);
        CreateIDirectDrawSurfaceV4(guestSurfAddr);
        // Every other surface made with it (flip chain, mip levels, cube faces)
        // gets the interface too: EnumSurfaces/EnumAttachedSurfaces hand them out.
        for (uint32_t addr : DDrawSurfaceInternal::CreatedTogether(guestSurfAddr))
            if (addr != guestSurfAddr) CreateIDirectDrawSurfaceV4(addr);
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lplpDDSurface, guestSurfAddr);
    }
    return res;
}

static int DDV4_EnumDisplayModes(void* self, uint32_t dwFlags, void* lpDDSurfaceDesc2, void* lpContext, void* lpEnumModesCallback) {
    return DDrawInternal::EnumDisplayModes(dwFlags, (uint32_t)(uintptr_t)lpDDSurfaceDesc2, (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumModesCallback, 4);
}

static int DDV4_GetCaps(void* self, void* lpDDDriverCaps, void* lpDDHELCaps) {
    if (lpDDDriverCaps) DDrawInternal::FillCaps((uint32_t)(uintptr_t)lpDDDriverCaps, 380); 
    if (lpDDHELCaps) DDrawInternal::FillCaps((uint32_t)(uintptr_t)lpDDHELCaps, 380);
    return 0; // DD_OK
}

static int DDV4_GetDisplayMode(void* self, void* lpDDSurfaceDesc2) {
    return DDrawSurfaceInternal::GetDisplayModeToGuest((uint32_t)(uintptr_t)lpDDSurfaceDesc2, 4);
}

static int DDV4_SetCooperativeLevel(void* self, uint32_t hWnd, uint32_t dwFlags) {
    return DDrawInternal::SetCooperativeLevelFor((uint32_t)(uintptr_t)self, hWnd, dwFlags, 4);
}

static int DDV4_SetDisplayMode(void* self, uint32_t w, uint32_t h, uint32_t bpp, uint32_t ref, uint32_t flags) {
    return DDrawInternal::SetDisplayMode(w, h, bpp, ref, flags);
}

static int DDV4_GetAvailableVidMem(void* self, void* lpCaps, uint32_t* total, uint32_t* free) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (engine) {
        const uint32_t kTotalVideoMemory = GetReportedVideoMemory();
        const uint32_t caps = lpCaps ? engine->Read32((uint32_t)(uintptr_t)lpCaps) : 0;
        const uint64_t used = DDrawSurfaceInternal::GetVideoMemoryUsage(caps);
        const uint32_t available = used >= kTotalVideoMemory ? 0 :
            kTotalVideoMemory - static_cast<uint32_t>(used);
        if (total) engine->Write32((uint32_t)(uintptr_t)total, kTotalVideoMemory);
        if (free) engine->Write32((uint32_t)(uintptr_t)free, available);
        LOG_INFO << "[DDV4] GetAvailableVidMem caps=0x" << std::hex << caps
                 << " total=" << std::dec << kTotalVideoMemory
                 << " used=" << used << " free=" << available << std::endl;
    }
    return 0; // DD_OK
}

static int DDV4_RestoreDisplayMode(void* self) {
    return DDrawInternal::RestoreDisplayMode();
}

static int DDV4_WaitForVerticalBlank(void* self, uint32_t dwFlags, void* hEvent) {
    return DDrawInternal::WaitForVerticalBlank(dwFlags, (uint32_t)(uintptr_t)hEvent);
}

static int DDV4_GetDeviceIdentifier(void* self, void* lpDDDeviceIdentifier, uint32_t dwFlags) {
    return FillEmulatedDeviceIdentifier((uint32_t)(uintptr_t)lpDDDeviceIdentifier, false);
}

static int DDV4_GetVerticalBlankStatus(void* self, int* lpbIsInVB) {
    return DDrawInternal::GetVerticalBlankStatus((uint32_t)(uintptr_t)lpbIsInVB);
}

static int DDV4_FlipToGDISurface(void* self) {
    LOG_INFO << "[DDV4] FlipToGDISurface called - Stub returning DD_OK" << std::endl;
    return 0; // DD_OK
}

static int DDV4_TestCooperativeLevel(void* self) {
    if (DDraw::g_coopCalled) {
        LOG_INFO << "[DDV4] TestCooperativeLevel -> DD_OK" << std::endl;
        return 0;
    }
    LOG_INFO << "[DDV4] TestCooperativeLevel -> DDERR_NOCOOPERATIVELEVELSET" << std::endl;
    return DDERR_NODIRECTDRAWSUPPORT;
}

static int DDV4_GetMonitorFrequency(void* self, uint32_t* lpFreq) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (engine && lpFreq) engine->Write32((uint32_t)(uintptr_t)lpFreq, 60);
    return 0;
}

static int DDV4_GetScanLine(void* self, uint32_t* lpScanLine) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (engine && lpScanLine) engine->Write32((uint32_t)(uintptr_t)lpScanLine, 0);
    return 0;
}

static int DDV4_EnumSurfaces(void* self, uint32_t dwFlags, void* lpDDSurfaceDesc, void* lpContext, void* lpEnumCallback) {
    return DDrawSurfaceInternal::EnumSurfaces((uint32_t)(uintptr_t)self, dwFlags, (uint32_t)(uintptr_t)lpDDSurfaceDesc,
        (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumCallback, 4);
}

static int DDV4_GetFourCCCodes(void* self, uint32_t* lpNumCodes, uint32_t* lpCodes) {
    return DDrawInternal::GetFourCCCodes((uint32_t)(uintptr_t)lpNumCodes, (uint32_t)(uintptr_t)lpCodes);
}

static int DDV4_GetGDISurface(void* self, void** lplpDDAttachedSurface) {
    return DDraw::DDrawSurfaceInternal::GetGDISurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lplpDDAttachedSurface);
}

static int DDV4_DuplicateSurface(void* self, void* lpDDSurface, void** lplpDupSurface) {
    uint32_t newSurfAddr = 0;
    int res = DDrawSurfaceInternal::DuplicateSurface((uint32_t)(uintptr_t)lpDDSurface, newSurfAddr);
    if (res == 0) DDrawSurfaceInternal::SetCreationVersion(newSurfAddr, 4);
    if (res == 0 && newSurfAddr != 0) {
        CreateIDirectDrawSurfaceV4(newSurfAddr);
        if (lplpDupSurface && DDraw::Host::GetEngine()) {
            DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDupSurface, newSurfAddr);
        }
    }
    return res;
}

static int DDV4_Compact(void* self) {
    return 0;
}

static int DDV4_RestoreAllSurfaces(void* self) {
    DDraw::DDrawSurfaceInternal::MarkAllSurfacesRestored();
    return 0;
}

static int DDV4_GetSurfaceFromDC(void* self, void* hDC, void** lplpDDSurface) {
    return DirectDrawGetSurfaceFromDC((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)hDC,
                                      (uint32_t)(uintptr_t)lplpDDSurface, 4);
}

static int DDV4_Fallback(void* self) {
    LOG_INFO << "[DDV4] Unimplemented method called!" << std::endl;
    return 0x80004001; // E_NOTIMPL
}

// Factory
void CreateIDirectDrawV4(uint32_t objAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    uint32_t vtable = ::guest::alloc(28 * 4); 
    
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("ddraw_v4", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0, "QueryInterface", DDV4_QueryInterface, 3);
    reg(1, "AddRef", DDV4_AddRef, 1);
    reg(2, "Release", DDV4_Release, 1);
    reg(3, "Compact", DDV4_Compact, 1);
    reg(4, "CreateClipper", DDV4_CreateClipper, 4);
    reg(5, "CreatePalette", DDV4_CreatePalette, 5);
    reg(6, "CreateSurface", DDV4_CreateSurface, 4);
    reg(7, "DuplicateSurface", DDV4_DuplicateSurface, 3);
    reg(8, "EnumDisplayModes", DDV4_EnumDisplayModes, 5);
    reg(9, "EnumSurfaces", DDV4_EnumSurfaces, 4);
    reg(10, "FlipToGDISurface", DDV4_FlipToGDISurface, 1);
    reg(11, "GetCaps", DDV4_GetCaps, 3);
    reg(12, "GetDisplayMode", DDV4_GetDisplayMode, 2);
    reg(13, "GetFourCCCodes", DDV4_GetFourCCCodes, 3);
    reg(14, "GetGDISurface", DDV4_GetGDISurface, 2);
    reg(15, "GetMonitorFrequency", DDV4_GetMonitorFrequency, 2);
    reg(16, "GetScanLine", DDV4_GetScanLine, 2);
    reg(17, "GetVerticalBlankStatus", DDV4_GetVerticalBlankStatus, 2);
    reg(18, "Initialize", DD_Initialize, 2);
    reg(19, "RestoreDisplayMode", DDV4_RestoreDisplayMode, 1);
    reg(20, "SetCooperativeLevel", DDV4_SetCooperativeLevel, 3);
    reg(21, "SetDisplayMode", DDV4_SetDisplayMode, 6);
    reg(22, "WaitForVerticalBlank", DDV4_WaitForVerticalBlank, 3);
    reg(23, "GetAvailableVidMem", DDV4_GetAvailableVidMem, 4);
    reg(24, "GetSurfaceFromDC", DDV4_GetSurfaceFromDC, 2);
    reg(25, "RestoreAllSurfaces", DDV4_RestoreAllSurfaces, 1);
    reg(26, "TestCooperativeLevel", DDV4_TestCooperativeLevel, 1);
    reg(27, "GetDeviceIdentifier", DDV4_GetDeviceIdentifier, 3);

    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
