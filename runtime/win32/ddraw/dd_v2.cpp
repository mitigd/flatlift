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

// --- v2 Stubs ---

static int DDV2_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DDraw::MyDD_QueryInterface(self, riid, ppvObj);
}

static uint32_t DDV2_AddRef(void* self) {
    return DDraw::MyDD_AddRef(self);
}

static uint32_t DDV2_Release(void* self) {
    return DDraw::MyDD_Release(self);
}

static int DDV2_CreateClipper(void* self, uint32_t dwFlags, void** lplpDDClipper, void* pUnkOuter) {
    uint32_t guestAddr = 0;
    int res = DDrawInternal::CreateClipper(dwFlags, guestAddr);
    if (res == 0 && lplpDDClipper) {
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lplpDDClipper, guestAddr);
    }
    return res;
}

static int DDV2_CreatePalette(void* self, uint32_t dwFlags, void* lpColorTable, void** lplpDDPalette, void* pUnkOuter) {
    return DDrawInternal::CreatePaletteFor((uint32_t)(uintptr_t)self, 2, dwFlags, (uint32_t)(uintptr_t)lpColorTable,
                                           (uint32_t)(uintptr_t)lplpDDPalette, (uint32_t)(uintptr_t)pUnkOuter);
}

static int DDV2_CreateSurface(void* self, void* lpDDSurfaceDesc, void** lplpDDSurface, void* pUnkOuter) {
    // NULL unless creation succeeds; tests and games check it after a failure.
    if (lplpDDSurface && DDraw::Host::GetEngine()) DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDSurface, 0);
    if (pUnkOuter) {
        LOG_INFO << "[DDV2] CreateSurface: pUnkOuter not NULL" << std::endl;
        return 0x80040110;
    }
    if (!lpDDSurfaceDesc || !lplpDDSurface) return DDERR_INVALIDPARAMS;
    InternalSurfaceDesc desc{};
    DDrawSurfaceInternal::ReadSurfaceDescFromGuest((uint32_t)(uintptr_t)lpDDSurfaceDesc, desc, 1);
    if (desc.dwSize != 108) return DDERR_INVALIDPARAMS;
    if ((desc.ddsCaps & 0x00000004u) && !(desc.ddsCaps & 0x00000008u)) return DDERR_INVALIDCAPS;
    // Client memory is IDirectDraw4+: IDirectDraw/2 refuse DDSD_LPSURFACE, with
    // DDERR_INVALIDCAPS for video memory (test_create_surface_pitch,
    // test_set_surface_desc). Lock no longer reports the flag (batch 22).
    if (desc.dwFlags & 0x00000800u) {
        if (DDraw::Host::GetEngine()) DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDSurface, 0);
        return (desc.ddsCaps & 0x00004000u /*VIDEOMEMORY*/) ? DDERR_INVALIDCAPS : DDERR_INVALIDPARAMS;
    }
    LOG_INFO << "[DDV2] CreateSurface guestRead: flags=0x" << std::hex << desc.dwFlags
             << " w=" << std::dec << desc.dwWidth << " h=" << desc.dwHeight
             << " bpp=" << desc.ddpfPixelFormat.dwRGBBitCount
             << " caps=0x" << std::hex << desc.ddsCaps
             << " backBufCount=" << std::dec << desc.dwBackBufferCount << std::endl;
    
    uint32_t guestSurfAddr = 0;
    int res = DDrawInternal::CreateSurface(desc, guestSurfAddr, (uint32_t)(uintptr_t)self);
    if (res == 0) DDrawSurfaceInternal::SetCreationVersion(guestSurfAddr, 2);
    if (res == 0 && lplpDDSurface) {
        DDraw::DDrawSurfaceInternal::SetParent(guestSurfAddr, (uint32_t)(uintptr_t)self);
        CreateIDirectDrawSurfaceV2(guestSurfAddr);
        // Set up vtable for back buffer(s) in the flip chain
        uint32_t bbAddr = guestSurfAddr;
        while (true) {
            DDraw::InternalSurface* s = DDraw::DDrawSurfaceInternal::GetSurface(bbAddr);
            if (!s || s->backBufferAddr == 0) break;
            bbAddr = s->backBufferAddr;
            CreateIDirectDrawSurfaceV2(bbAddr);
        }
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lplpDDSurface, guestSurfAddr);
    }
    // CRITICAL: Write back surface info (lpSurface, pitch, size) to the guest's DDSURFACEDESC.
    // Allegro reads lpSurface, lPitch, width, height, and pixel format from the desc
    // returned by CreateSurface to set up its screen bitmap.
    if (res == 0 && lpDDSurfaceDesc) {
        DDraw::InternalSurface* surface = DDraw::DDrawSurfaceInternal::GetSurface(guestSurfAddr);
        if (surface) {
            // Only the values Allegro reads; the caller's flags, caps and
            // back buffer count stay, so the desc can be passed again (Windows;
            // ddraw tests create a second primary from the same desc).
            InternalSurfaceDesc outDesc = desc;
            outDesc.dwHeight = surface->height;
            outDesc.dwWidth = surface->width;
            outDesc.lPitch = surface->pitch;
            outDesc.lpSurface = surface->guestBufferAddr;
            outDesc.ddpfPixelFormat.dwSize = sizeof(InternalPixelFormat);
            outDesc.ddpfPixelFormat.dwFlags = (surface->bpp == 8) ? (0x0020 | 0x0040) : 0x40;
            outDesc.ddpfPixelFormat.dwRGBBitCount = surface->bpp;
            if (surface->bpp == 16) {
                outDesc.ddpfPixelFormat.dwRBitMask = 0xF800;
                outDesc.ddpfPixelFormat.dwGBitMask = 0x07E0;
                outDesc.ddpfPixelFormat.dwBBitMask = 0x001F;
            } else if (surface->bpp == 32) {
                outDesc.ddpfPixelFormat.dwRBitMask = 0x00FF0000;
                outDesc.ddpfPixelFormat.dwGBitMask = 0x0000FF00;
                outDesc.ddpfPixelFormat.dwBBitMask = 0x000000FF;
            }
            DDrawSurfaceInternal::WriteSurfaceDescToGuest((uint32_t)(uintptr_t)lpDDSurfaceDesc, outDesc, 1);
        }
    }
    return res;
}

static int DDV2_EnumDisplayModes(void* self, uint32_t dwFlags, void* lpDDSurfaceDesc, void* lpContext, void* lpEnumModesCallback) {
    return DDrawInternal::EnumDisplayModes(dwFlags, (uint32_t)(uintptr_t)lpDDSurfaceDesc, (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumModesCallback, 2);
}

static int DDV2_GetCaps(void* self, void* lpDDDriverCaps, void* lpDDHELCaps) {
    if (lpDDDriverCaps) DDrawInternal::FillCaps((uint32_t)(uintptr_t)lpDDDriverCaps, 172); 
    if (lpDDHELCaps) DDrawInternal::FillCaps((uint32_t)(uintptr_t)lpDDHELCaps, 172);
    return 0; // DD_OK
}

static int DDV2_GetDisplayMode(void* self, void* lpDDSurfaceDesc) {
    return DDrawSurfaceInternal::GetDisplayModeToGuest((uint32_t)(uintptr_t)lpDDSurfaceDesc, 2);
}

static int DDV2_SetCooperativeLevel(void* self, uint32_t hWnd, uint32_t dwFlags) {
    return DDrawInternal::SetCooperativeLevelFor((uint32_t)(uintptr_t)self, hWnd, dwFlags, 2);
}

static int DDV2_SetDisplayMode(void* self, uint32_t w, uint32_t h, uint32_t bpp, uint32_t refreshRate, uint32_t flags) {
    return DDrawInternal::SetDisplayMode(w, h, bpp, refreshRate, flags);
}

static int DDV2_RestoreDisplayMode(void* self) {
    return DDrawInternal::RestoreDisplayMode();
}

static int DDV2_WaitForVerticalBlank(void* self, uint32_t dwFlags, void* hEvent) {
    return DDrawInternal::WaitForVerticalBlank(dwFlags, (uint32_t)(uintptr_t)hEvent);
}

static int DDV2_GetVerticalBlankStatus(void* self, int* lpbIsInVB) {
    return DDrawInternal::GetVerticalBlankStatus((uint32_t)(uintptr_t)lpbIsInVB);
}

static int DDV2_GetAvailableVidMem(void* self, void* lpCaps, uint32_t* lpdwTotal, uint32_t* lpdwFree) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (engine) {
        const uint32_t kTotalVideoMemory = GetReportedVideoMemory();
        const uint32_t caps = lpCaps ? engine->Read32((uint32_t)(uintptr_t)lpCaps) : 0;
        const uint64_t used = DDrawSurfaceInternal::GetVideoMemoryUsage(caps);
        const uint32_t available = used >= kTotalVideoMemory ? 0 :
            kTotalVideoMemory - static_cast<uint32_t>(used);
        if (lpdwTotal) engine->Write32((uint32_t)(uintptr_t)lpdwTotal, kTotalVideoMemory);
        if (lpdwFree) engine->Write32((uint32_t)(uintptr_t)lpdwFree, available);
    }
    return 0; // DD_OK
}

static int DDV2_GetMonitorFrequency(void* self, uint32_t* lpdwFrequency) {
    return DDrawInternal::GetMonitorFrequency((uint32_t)(uintptr_t)lpdwFrequency);
}

static int DDV2_FlipToGDISurface(void* self) {
    LOG_INFO << "[DDV2] FlipToGDISurface called - Stub returning DD_OK" << std::endl;
    return 0; // DD_OK
}

static int DDV2_GetScanLine(void* self, uint32_t* lpScanLine) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (engine && lpScanLine) engine->Write32((uint32_t)(uintptr_t)lpScanLine, 0);
    return 0;
}

static int DDV2_EnumSurfaces(void* self, uint32_t dwFlags, void* lpDDSurfaceDesc, void* lpContext, void* lpEnumCallback) {
    return DDrawSurfaceInternal::EnumSurfaces((uint32_t)(uintptr_t)self, dwFlags, (uint32_t)(uintptr_t)lpDDSurfaceDesc,
        (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumCallback, 2);
}

static int DDV2_GetFourCCCodes(void* self, uint32_t* lpNumCodes, uint32_t* lpCodes) {
    return DDrawInternal::GetFourCCCodes((uint32_t)(uintptr_t)lpNumCodes, (uint32_t)(uintptr_t)lpCodes);
}

static int DDV2_GetGDISurface(void* self, void** lplpDDAttachedSurface) {
    return DDraw::DDrawSurfaceInternal::GetGDISurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lplpDDAttachedSurface);
}

static int DDV2_DuplicateSurface(void* self, void* lpDDSurface, void** lplpDupSurface) {
    uint32_t newSurfAddr = 0;
    int res = DDrawSurfaceInternal::DuplicateSurface((uint32_t)(uintptr_t)lpDDSurface, newSurfAddr);
    if (res == 0) DDrawSurfaceInternal::SetCreationVersion(newSurfAddr, 2);
    if (res == 0 && newSurfAddr != 0) {
        CreateIDirectDrawSurfaceV2(newSurfAddr);
        if (lplpDupSurface && DDraw::Host::GetEngine()) {
            DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDupSurface, newSurfAddr);
        }
    }
    return res;
}

static int DDV2_Compact(void* self) {
    return 0;
}

static int DDV2_Fallback(void* self) {
    LOG_INFO << "[DDV2] Unimplemented method called!" << std::endl;
    return 0x80004001; // E_NOTIMPL
}

// Factory
void CreateIDirectDrawV2(uint32_t objAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    uint32_t vtable = ::guest::alloc(24 * 4); 
    
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("ddraw_v2", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0, "QueryInterface", DDV2_QueryInterface, 3);
    reg(1, "AddRef", DDV2_AddRef, 1);
    reg(2, "Release", DDV2_Release, 1);
    reg(3, "Compact", DDV2_Compact, 1);
    reg(4, "CreateClipper", DDV2_CreateClipper, 4);
    reg(5, "CreatePalette", DDV2_CreatePalette, 5);
    reg(6, "CreateSurface", DDV2_CreateSurface, 4);
    reg(7, "DuplicateSurface", DDV2_DuplicateSurface, 3);
    reg(8, "EnumDisplayModes", DDV2_EnumDisplayModes, 5);
    reg(9, "EnumSurfaces", DDV2_EnumSurfaces, 4);
    reg(10, "FlipToGDISurface", DDV2_FlipToGDISurface, 1);
    reg(11, "GetCaps", DDV2_GetCaps, 3);
    reg(12, "GetDisplayMode", DDV2_GetDisplayMode, 2);
    reg(13, "GetFourCCCodes", DDV2_GetFourCCCodes, 3);
    reg(14, "GetGDISurface", DDV2_GetGDISurface, 2);
    reg(15, "GetMonitorFrequency", DDV2_GetMonitorFrequency, 2);
    reg(16, "GetScanLine", DDV2_GetScanLine, 2);
    reg(17, "GetVerticalBlankStatus", DDV2_GetVerticalBlankStatus, 2);
    reg(18, "Initialize", DD_Initialize, 2);
    reg(19, "RestoreDisplayMode", DDV2_RestoreDisplayMode, 1);
    reg(20, "SetCooperativeLevel", DDV2_SetCooperativeLevel, 3);
    reg(21, "SetDisplayMode", DDV2_SetDisplayMode, 6);
    reg(22, "WaitForVerticalBlank", DDV2_WaitForVerticalBlank, 3);
    reg(23, "GetAvailableVidMem", DDV2_GetAvailableVidMem, 4);

    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
