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

// --- v7 DirectDraw Stubs ---

static int DD7_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DDraw::MyDD_QueryInterface(self, riid, ppvObj);
}

static uint32_t DD7_AddRef(void* self) {
    return DDraw::MyDD_AddRef(self);
}

static uint32_t DD7_Release(void* self) {
    return DDraw::MyDD_Release(self);
}

static int DD7_CreateClipper(void* self, uint32_t dwFlags, void** lplpDDClipper, void* pUnkOuter) {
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

static int DD7_CreatePalette(void* self, uint32_t dwFlags, void* lpColorTable, void** lplpDDPalette, void* pUnkOuter) {
    return DDrawInternal::CreatePaletteFor((uint32_t)(uintptr_t)self, 7, dwFlags, (uint32_t)(uintptr_t)lpColorTable,
                                           (uint32_t)(uintptr_t)lplpDDPalette, (uint32_t)(uintptr_t)pUnkOuter);
}

static int DD7_CreateSurface(void* self, void* lpDDSurfaceDesc2, void** lplpDDSurface, void* pUnkOuter) {
    // NULL unless creation succeeds; tests and games check it after a failure.
    if (lplpDDSurface && DDraw::Host::GetEngine()) DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDSurface, 0);
    if (pUnkOuter) {
        LOG_INFO << "[DD7] CreateSurface: pUnkOuter not NULL" << std::endl;
        return 0x80040110;
    }
    if (!lpDDSurfaceDesc2 || !lplpDDSurface) return DDERR_INVALIDPARAMS;
    InternalSurfaceDesc desc{};
    DDrawSurfaceInternal::ReadSurfaceDescFromGuest((uint32_t)(uintptr_t)lpDDSurfaceDesc2, desc, 7);
    if (desc.dwSize != 124) return DDERR_INVALIDPARAMS;
    if ((desc.ddsCaps & 0x00000004u) && !(desc.ddsCaps & 0x00000008u)) return DDERR_INVALIDCAPS;
    
    uint32_t guestSurfAddr = 0;
    int res = DDrawInternal::CreateSurface(desc, guestSurfAddr, (uint32_t)(uintptr_t)self);
    if (res == 0) DDrawSurfaceInternal::SetCreationVersion(guestSurfAddr, 7);
    if (res == 0) { // a surface made through IDirectDraw4/7 holds a reference on it
        if (InternalSurface* root = DDrawSurfaceInternal::GetSurface(guestSurfAddr)) {
            root->heldDDraw = (uint32_t)(uintptr_t)self;
            DDraw::MyDD_AddRef(self);
        }
    }
    if (res == 0 && lplpDDSurface) {
        uint32_t selfAddr = (uint32_t)(uintptr_t)self;

        // Store parent DD object address on primary surface
        DDraw::DDrawSurfaceInternal::SetParent(guestSurfAddr, selfAddr);  // with mip levels and cube faces

        CreateIDirectDrawSurfaceV7(guestSurfAddr);
        // Every other surface made with it (flip chain, mip levels, cube faces)
        // gets the interface too: EnumSurfaces/EnumAttachedSurfaces hand them out.
        for (uint32_t addr : DDrawSurfaceInternal::CreatedTogether(guestSurfAddr))
            if (addr != guestSurfAddr) CreateIDirectDrawSurfaceV7(addr);
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lplpDDSurface, guestSurfAddr);
    }
    return res;
}

static int DD7_EnumDisplayModes(void* self, uint32_t dwFlags, void* lpDDSurfaceDesc2, void* lpContext, void* lpEnumModesCallback) {
    return DDrawInternal::EnumDisplayModes(dwFlags, (uint32_t)(uintptr_t)lpDDSurfaceDesc2, (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumModesCallback, 7);
}

static int DD7_GetCaps(void* self, void* lpDDDriverCaps, void* lpDDHELCaps) {
    if (lpDDDriverCaps) DDrawInternal::FillCaps((uint32_t)(uintptr_t)lpDDDriverCaps, 380); // IDirectDraw7 DDCAPS is 380 bytes
    if (lpDDHELCaps) DDrawInternal::FillCaps((uint32_t)(uintptr_t)lpDDHELCaps, 380);
    return 0; // DD_OK
}

static int DD7_GetDisplayMode(void* self, void* lpDDSurfaceDesc2) {
    return DDrawSurfaceInternal::GetDisplayModeToGuest((uint32_t)(uintptr_t)lpDDSurfaceDesc2, 7);
}

static int DD7_SetCooperativeLevel(void* self, uint32_t hWnd, uint32_t dwFlags) {
    return DDrawInternal::SetCooperativeLevelFor((uint32_t)(uintptr_t)self, hWnd, dwFlags, 7);
}

static int DD7_SetDisplayMode(void* self, uint32_t dwWidth, uint32_t dwHeight, uint32_t dwBPP, uint32_t dwRefreshRate, uint32_t dwFlags) {
    return DDrawInternal::SetDisplayMode(dwWidth, dwHeight, dwBPP, dwRefreshRate, dwFlags);
}

static int DD7_GetAvailableVidMem(void* self, void* lpCaps, uint32_t* total, uint32_t* free) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (engine) {
        const uint32_t kTotalVideoMemory = GetReportedVideoMemory();
        const uint32_t caps = lpCaps ? engine->Read32((uint32_t)(uintptr_t)lpCaps) : 0;
        const uint64_t used = DDrawSurfaceInternal::GetVideoMemoryUsage(caps);
        const uint32_t available = used >= kTotalVideoMemory ? 0 :
            kTotalVideoMemory - static_cast<uint32_t>(used);
        if (total) engine->Write32((uint32_t)(uintptr_t)total, kTotalVideoMemory);
        if (free) engine->Write32((uint32_t)(uintptr_t)free, available);
    }
    return 0; // DD_OK
}

static int DD7_RestoreDisplayMode(void* self) {
    return DDrawInternal::RestoreDisplayMode();
}

static int DD7_WaitForVerticalBlank(void* self, uint32_t dwFlags, void* hEvent) {
    return DDrawInternal::WaitForVerticalBlank(dwFlags, (uint32_t)(uintptr_t)hEvent);
}

static int DD7_GetVerticalBlankStatus(void* self, int* lpbIsInVB) {
    return DDrawInternal::GetVerticalBlankStatus((uint32_t)(uintptr_t)lpbIsInVB);
}

static int DD7_FlipToGDISurface(void* self) {
    LOG_INFO << "[DD7] FlipToGDISurface called - Stub returning DD_OK" << std::endl;
    return 0; // DD_OK
}

static int DD7_TestCooperativeLevel(void* self) {
    if (DDraw::g_coopCalled) {
        LOG_INFO << "[DD7] TestCooperativeLevel -> DD_OK" << std::endl;
        return 0; // DD_OK
    }
    LOG_INFO << "[DD7] TestCooperativeLevel -> DDERR_NOCOOPERATIVELEVELSET" << std::endl;
    return DDERR_NOCOOPERATIVELEVELSET;
}

static int DD7_GetMonitorFrequency(void* self, uint32_t* lpFreq) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (engine && lpFreq) {
        engine->Write32((uint32_t)(uintptr_t)lpFreq, 60);
    }
    LOG_INFO << "[DD7] GetMonitorFrequency -> 60Hz" << std::endl;
    return 0; // DD_OK
}

static int DD7_GetScanLine(void* self, uint32_t* lpScanLine) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (engine && lpScanLine) {
        engine->Write32((uint32_t)(uintptr_t)lpScanLine, 0);
    }
    LOG_INFO << "[DD7] GetScanLine -> 0" << std::endl;
    return 0; // DD_OK
}

static int DD7_GetDeviceIdentifier(void* self, void* lpDDDeviceIdentifier, uint32_t dwFlags) {
    LOG_INFO << "[DD7] GetDeviceIdentifier flags=0x" << std::hex << dwFlags << std::dec << std::endl;
    return FillEmulatedDeviceIdentifier((uint32_t)(uintptr_t)lpDDDeviceIdentifier, true);
}

static int DD7_EnumSurfaces(void* self, uint32_t dwFlags, void* lpDDSurfaceDesc, void* lpContext, void* lpEnumCallback) {
    return DDrawSurfaceInternal::EnumSurfaces((uint32_t)(uintptr_t)self, dwFlags, (uint32_t)(uintptr_t)lpDDSurfaceDesc,
        (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumCallback, 7);
}

static int DD7_GetFourCCCodes(void* self, uint32_t* lpNumCodes, uint32_t* lpCodes) {
    return DDrawInternal::GetFourCCCodes((uint32_t)(uintptr_t)lpNumCodes, (uint32_t)(uintptr_t)lpCodes);
}

static int DD7_GetGDISurface(void* self, void** lplpDDAttachedSurface) {
    return DDraw::DDrawSurfaceInternal::GetGDISurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lplpDDAttachedSurface);
}

static int DD7_DuplicateSurface(void* self, void* lpDDSurface, void** lplpDupSurface) {
    uint32_t newSurfAddr = 0;
    int res = DDrawSurfaceInternal::DuplicateSurface((uint32_t)(uintptr_t)lpDDSurface, newSurfAddr);
    if (res == 0) DDrawSurfaceInternal::SetCreationVersion(newSurfAddr, 7);
    if (res == 0 && newSurfAddr != 0) {
        CreateIDirectDrawSurfaceV7(newSurfAddr);
        if (lplpDupSurface && DDraw::Host::GetEngine()) {
            DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDupSurface, newSurfAddr);
        }
    }
    return res;
}

static int DD7_Compact(void* self) {
    return 0;
}

static int DD7_RestoreAllSurfaces(void* self) {
    DDraw::DDrawSurfaceInternal::MarkAllSurfacesRestored();
    return 0;
}

static int DD7_GetSurfaceFromDC(void* self, void* hDC, void** lplpDDSurface) {
    return DirectDrawGetSurfaceFromDC((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)hDC,
                                      (uint32_t)(uintptr_t)lplpDDSurface, 7);
}

static int DD7_StartModeTest(void* self, void* lpModes, uint32_t dwNumModes, uint32_t dwFlags) {
    LOG_INFO << "[DD7] StartModeTest: stub returning DD_OK" << std::endl;
    return 0;
}

static int DD7_EvaluateMode(void* self, uint32_t dwFlags, uint32_t* pSecondsUntilTimeout) {
    LOG_INFO << "[DD7] EvaluateMode: stub returning DD_OK" << std::endl;
    if (pSecondsUntilTimeout && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)pSecondsUntilTimeout, 0);
    }
    return 0;
}

static int DD7_Fallback(void* self) {
    LOG_INFO << "[DD7] Unimplemented method called!" << std::endl;
    return 0x80004001; // E_NOTIMPL
}

// Factory
void CreateIDirectDrawV7(uint32_t objAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    uint32_t vtable = ::guest::alloc(30 * 4); 
    
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("ddraw_v7", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0, "QueryInterface", DD7_QueryInterface, 3);
    reg(1, "AddRef", DD7_AddRef, 1);
    reg(2, "Release", DD7_Release, 1);
    reg(3, "Compact", DD7_Compact, 1);
    reg(4, "CreateClipper", DD7_CreateClipper, 4);
    reg(5, "CreatePalette", DD7_CreatePalette, 5);
    reg(6, "CreateSurface", DD7_CreateSurface, 4);
    reg(7, "DuplicateSurface", DD7_DuplicateSurface, 3);
    reg(8, "EnumDisplayModes", DD7_EnumDisplayModes, 5);
    reg(9, "EnumSurfaces", DD7_EnumSurfaces, 4);
    reg(10, "FlipToGDISurface", DD7_FlipToGDISurface, 1);
    reg(11, "GetCaps", DD7_GetCaps, 3);
    reg(12, "GetDisplayMode", DD7_GetDisplayMode, 2);
    reg(13, "GetFourCCCodes", DD7_GetFourCCCodes, 3);
    reg(14, "GetGDISurface", DD7_GetGDISurface, 2);
    reg(15, "GetMonitorFrequency", DD7_GetMonitorFrequency, 2);
    reg(16, "GetScanLine", DD7_GetScanLine, 2);
    reg(17, "GetVerticalBlankStatus", DD7_GetVerticalBlankStatus, 2);
    reg(18, "Initialize", DD_Initialize, 2);
    reg(19, "RestoreDisplayMode", DD7_RestoreDisplayMode, 1);
    reg(20, "SetCooperativeLevel", DD7_SetCooperativeLevel, 3);
    reg(21, "SetDisplayMode", DD7_SetDisplayMode, 6);
    reg(22, "WaitForVerticalBlank", DD7_WaitForVerticalBlank, 3);
    reg(23, "GetAvailableVidMem", DD7_GetAvailableVidMem, 4);
    reg(24, "GetSurfaceFromDC", DD7_GetSurfaceFromDC, 2);
    reg(25, "RestoreAllSurfaces", DD7_RestoreAllSurfaces, 1);
    reg(26, "TestCooperativeLevel", DD7_TestCooperativeLevel, 1);
    reg(27, "GetDeviceIdentifier", DD7_GetDeviceIdentifier, 3);
    reg(28, "StartModeTest", DD7_StartModeTest, 4);
    reg(29, "EvaluateMode", DD7_EvaluateMode, 3);

    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
