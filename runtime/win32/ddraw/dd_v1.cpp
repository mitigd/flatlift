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
#include <unordered_set>
#include "ddraw_errors.h"

namespace DDraw {

// Objects from CoCreateInstance(CLSID_DirectDraw) start uninitialized; the app
// calls Initialize(lpGUID) next (TechnoMage). DirectDrawCreate* objects are
// already initialized and answer DDERR_ALREADYINITIALIZED, as on Windows.
static std::unordered_set<uint32_t> s_comCreatedDirectDraw;

void MarkDirectDrawComCreated(uint32_t obj) {
    s_comCreatedDirectDraw.insert(obj);
}

int DD_Initialize(void* self, void* lpGUID) {
    const uint32_t obj = (uint32_t)(uintptr_t)self;
    auto it = s_comCreatedDirectDraw.find(obj);
    if (it == s_comCreatedDirectDraw.end()) {
        LOG_INFO << "[DDraw] Initialize on created object -> DDERR_ALREADYINITIALIZED" << std::endl;
        return DDERR_ALREADYINITIALIZED;
    }
    s_comCreatedDirectDraw.erase(it);
    LOG_INFO << "[DDraw] Initialize(" << (lpGUID ? "GUID" : "NULL") << ") on COM-created object -> DD_OK" << std::endl;
    return 0; // DD_OK
}

// --- v1 Stubs ---

static int DDV1_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DDraw::MyDD_QueryInterface(self, riid, ppvObj);
}

static uint32_t DDV1_AddRef(void* self) {
    return DDraw::MyDD_AddRef(self);
}

static uint32_t DDV1_Release(void* self) {
    return DDraw::MyDD_Release(self);
}

static int DDV1_CreateClipper(void* self, uint32_t dwFlags, void** lplpDDClipper, void* pUnkOuter) {
    uint32_t guestAddr = 0;
    int res = DDrawInternal::CreateClipper(dwFlags, guestAddr);
    if (res == 0 && lplpDDClipper) {
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lplpDDClipper, guestAddr);
    }
    return res;
}

static int DDV1_CreatePalette(void* self, uint32_t dwFlags, void* lpColorTable, void** lplpDDPalette, void* pUnkOuter) {
    return DDrawInternal::CreatePaletteFor((uint32_t)(uintptr_t)self, 1, dwFlags, (uint32_t)(uintptr_t)lpColorTable,
                                           (uint32_t)(uintptr_t)lplpDDPalette, (uint32_t)(uintptr_t)pUnkOuter);
}

int DDV1_CreateSurface(void* self, void* lpDDSurfaceDesc, void** lplpDDSurface, void* pUnkOuter) {
    // NULL unless creation succeeds; tests and games check it after a failure.
    if (lplpDDSurface && DDraw::Host::GetEngine()) DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDSurface, 0);
    if (pUnkOuter) {
        LOG_INFO << "[DDV1] CreateSurface: pUnkOuter not NULL" << std::endl;
        return 0x80040110;
    }
    if (!lpDDSurfaceDesc || !lplpDDSurface) return DDERR_INVALIDPARAMS;
    InternalSurfaceDesc desc{};
    DDrawSurfaceInternal::ReadSurfaceDescFromGuest((uint32_t)(uintptr_t)lpDDSurfaceDesc, desc, 1);
    if (desc.dwSize != 108) return DDERR_INVALIDPARAMS;
    // Client memory is IDirectDraw4+: IDirectDraw/2 refuse DDSD_LPSURFACE, with
    // DDERR_INVALIDCAPS for video memory (test_create_surface_pitch,
    // test_set_surface_desc). Lock no longer reports the flag (batch 22).
    if (desc.dwFlags & 0x00000800u) {
        if (DDraw::Host::GetEngine()) DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDSurface, 0);
        return (desc.ddsCaps & 0x00004000u /*VIDEOMEMORY*/) ? DDERR_INVALIDCAPS : DDERR_INVALIDPARAMS;
    }
    LOG_INFO << "[DDV1] CreateSurface guestRead: flags=0x" << std::hex << desc.dwFlags
             << " w=" << std::dec << desc.dwWidth << " h=" << desc.dwHeight
             << " bpp=" << desc.ddpfPixelFormat.dwRGBBitCount
             << " caps=0x" << std::hex << desc.ddsCaps
             << " backBufCount=" << std::dec << desc.dwBackBufferCount << std::endl;
    
    uint32_t guestSurfAddr = 0;
    int res = DDrawInternal::CreateSurface(desc, guestSurfAddr, (uint32_t)(uintptr_t)self);
    if (res == 0) DDrawSurfaceInternal::SetCreationVersion(guestSurfAddr, 1);
    if (res == 0 && lplpDDSurface) {
        uint32_t selfAddr = (uint32_t)(uintptr_t)self;
        LOG_INFO << "[DDrawDiag] CreateSurface primary guest=0x" << std::hex << guestSurfAddr << std::dec << std::endl;

        // Store parent DD object address on primary surface
        DDraw::InternalSurface* primarySurf = DDraw::DDrawSurfaceInternal::GetSurface(guestSurfAddr);
        if (primarySurf) primarySurf->parentDDAddr = selfAddr;

        CreateIDirectDrawSurfaceV1(guestSurfAddr);
        // Set up vtable for back buffer(s) in the flip chain
        uint32_t bbAddr = guestSurfAddr;
        int bbIdx = 0;
        while (true) {
            DDraw::InternalSurface* s = DDraw::DDrawSurfaceInternal::GetSurface(bbAddr);
            if (!s || s->backBufferAddr == 0) break;
            bbAddr = s->backBufferAddr;
            ++bbIdx;
            {
                DDraw::InternalSurface* bs = DDraw::DDrawSurfaceInternal::GetSurface(bbAddr);
                if (bs) bs->parentDDAddr = selfAddr;
            }
            {
                DDraw::InternalSurface* bs = DDraw::DDrawSurfaceInternal::GetSurface(bbAddr);
                LOG_INFO << "[DDrawDiag] CreateSurface backbuf#" << bbIdx
                          << " guest=0x" << std::hex << bbAddr
                          << " hostId=" << std::dec << (bs ? bs->hostId : -1) << std::endl;
            }
            // Check for duplicate address against already-registered surfaces
            DDraw::InternalSurface* existing = DDraw::DDrawSurfaceInternal::GetSurface(bbAddr);
            if (existing && existing->guestObjAddr == bbAddr) {
                LOG_INFO << "[DDrawDiag] CreateSurface ADDRESS COLLISION: backbuf#" << bbIdx
                          << " guest=0x" << std::hex << bbAddr
                          << " already registered as hostId=" << std::dec << existing->hostId << std::endl;
            }
            CreateIDirectDrawSurfaceV1(bbAddr);
        }
        DDraw::Guest* engine = DDraw::Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lplpDDSurface, guestSurfAddr);
    }
    // CRITICAL: Write back surface info (lpSurface, pitch, size) to the guest's DDSURFACEDESC.
    // Allegro reads lpSurface, lPitch, width, height, and pixel format from the desc
    // returned by CreateSurface to set up its screen bitmap.
    LOG_INFO << "[DDV1] CreateSurface writeback: lpDDSurfaceDesc=0x" << std::hex << (uint32_t)(uintptr_t)lpDDSurfaceDesc << std::dec << std::endl;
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
            LOG_INFO << "[DDV1] CreateSurface writeback: w=" << outDesc.dwWidth << " h=" << outDesc.dwHeight
                     << " pitch=" << outDesc.lPitch << " bpp=" << outDesc.ddpfPixelFormat.dwRGBBitCount
                     << " lpSurface=0x" << std::hex << outDesc.lpSurface << std::dec << std::endl;
            DDrawSurfaceInternal::WriteSurfaceDescToGuest((uint32_t)(uintptr_t)lpDDSurfaceDesc, outDesc, 1);
        }
    }
    return res;
}

static int DDV1_EnumDisplayModes(void* self, uint32_t dwFlags, void* lpDDSurfaceDesc, void* lpContext, void* lpEnumModesCallback) {
    return DDrawInternal::EnumDisplayModes(dwFlags, (uint32_t)(uintptr_t)lpDDSurfaceDesc, (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumModesCallback, 1);
}

static int DDV1_GetCaps(void* self, void* lpDDDriverCaps, void* lpDDHELCaps) {
    if (lpDDDriverCaps) DDrawInternal::FillCaps((uint32_t)(uintptr_t)lpDDDriverCaps, 172); // V1/V2 caps is 172 bytes
    if (lpDDHELCaps) DDrawInternal::FillCaps((uint32_t)(uintptr_t)lpDDHELCaps, 172);
    return 0; // DD_OK
}

static int DDV1_GetDisplayMode(void* self, void* lpDDSurfaceDesc) {
    return DDrawSurfaceInternal::GetDisplayModeToGuest((uint32_t)(uintptr_t)lpDDSurfaceDesc, 1);
}

static int DDV1_SetCooperativeLevel(void* self, uint32_t hWnd, uint32_t dwFlags) {
    return DDrawInternal::SetCooperativeLevelFor((uint32_t)(uintptr_t)self, hWnd, dwFlags, 1);
}

static int DDV1_SetDisplayMode(void* self, uint32_t w, uint32_t h, uint32_t bpp) {
    return DDrawInternal::SetDisplayMode(w, h, bpp, 0, 0);
}

static int DDV1_RestoreDisplayMode(void* self) {
    return DDrawInternal::RestoreDisplayMode();
}

static int DDV1_WaitForVerticalBlank(void* self, uint32_t dwFlags, void* hEvent) {
    return DDrawInternal::WaitForVerticalBlank(dwFlags, (uint32_t)(uintptr_t)hEvent);
}

static int DDV1_GetVerticalBlankStatus(void* self, int* lpbIsInVB) {
    return DDrawInternal::GetVerticalBlankStatus((uint32_t)(uintptr_t)lpbIsInVB);
}

static int DDV1_FlipToGDISurface(void* self) {
    LOG_INFO << "[DDV1] FlipToGDISurface called - Stub returning DD_OK" << std::endl;
    return 0; // DD_OK
}

static int DDV1_GetMonitorFrequency(void* self, uint32_t* lpdwFreq) {
    return DDrawInternal::GetMonitorFrequency((uint32_t)(uintptr_t)lpdwFreq);
}

static int DDV1_GetScanLine(void* self, uint32_t* lpScanLine) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (engine && lpScanLine) engine->Write32((uint32_t)(uintptr_t)lpScanLine, 0);
    return 0;
}

static int DDV1_EnumSurfaces(void* self, uint32_t dwFlags, void* lpDDSurfaceDesc, void* lpContext, void* lpEnumCallback) {
    return DDrawSurfaceInternal::EnumSurfaces((uint32_t)(uintptr_t)self, dwFlags, (uint32_t)(uintptr_t)lpDDSurfaceDesc,
        (uint32_t)(uintptr_t)lpContext, (uint32_t)(uintptr_t)lpEnumCallback, 1);
}

static int DDV1_GetFourCCCodes(void* self, uint32_t* lpNumCodes, uint32_t* lpCodes) {
    return DDrawInternal::GetFourCCCodes((uint32_t)(uintptr_t)lpNumCodes, (uint32_t)(uintptr_t)lpCodes);
}

static int DDV1_GetGDISurface(void* self, void** lplpDDAttachedSurface) {
    return DDraw::DDrawSurfaceInternal::GetGDISurface((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)lplpDDAttachedSurface);
}

static int DDV1_DuplicateSurface(void* self, void* lpDDSurface, void** lplpDupSurface) {
    uint32_t newSurfAddr = 0;
    int res = DDrawSurfaceInternal::DuplicateSurface((uint32_t)(uintptr_t)lpDDSurface, newSurfAddr);
    if (res == 0) DDrawSurfaceInternal::SetCreationVersion(newSurfAddr, 1);
    if (res == 0 && newSurfAddr != 0) {
        CreateIDirectDrawSurfaceV1(newSurfAddr);
        if (lplpDupSurface && DDraw::Host::GetEngine()) {
            DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDupSurface, newSurfAddr);
        }
    }
    return res;
}

static int DDV1_Compact(void* self) {
    return 0; // DD_OK — software renderer, nothing to compact
}

static int DDV1_Fallback(void* self) {
    LOG_INFO << "[DDV1] Unimplemented method called!" << std::endl;
    return 0x80004001; // E_NOTIMPL
}

// Factory
void CreateIDirectDrawV1(uint32_t objAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    uint32_t vtable = ::guest::alloc(23 * 4); 
    
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("ddraw_v1", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0, "QueryInterface", DDV1_QueryInterface, 3);
    reg(1, "AddRef", DDV1_AddRef, 1);
    reg(2, "Release", DDV1_Release, 1);
    reg(3, "Compact", DDV1_Compact, 1);
    reg(4, "CreateClipper", DDV1_CreateClipper, 4);
    reg(5, "CreatePalette", DDV1_CreatePalette, 5);
    reg(6, "CreateSurface", DDV1_CreateSurface, 4);
    reg(7, "DuplicateSurface", DDV1_DuplicateSurface, 3);
    reg(8, "EnumDisplayModes", DDV1_EnumDisplayModes, 5);
    reg(9, "EnumSurfaces", DDV1_EnumSurfaces, 4);
    reg(10, "FlipToGDISurface", DDV1_FlipToGDISurface, 1);
    reg(11, "GetCaps", DDV1_GetCaps, 3);
    reg(12, "GetDisplayMode", DDV1_GetDisplayMode, 2);
    reg(13, "GetFourCCCodes", DDV1_GetFourCCCodes, 3);
    reg(14, "GetGDISurface", DDV1_GetGDISurface, 2);
    reg(15, "GetMonitorFrequency", DDV1_GetMonitorFrequency, 2);
    reg(16, "GetScanLine", DDV1_GetScanLine, 2);
    reg(17, "GetVerticalBlankStatus", DDV1_GetVerticalBlankStatus, 2);
    reg(18, "Initialize", DD_Initialize, 2);

    reg(19, "RestoreDisplayMode", DDV1_RestoreDisplayMode, 1);
    reg(20, "SetCooperativeLevel", DDV1_SetCooperativeLevel, 3);
    reg(21, "SetDisplayMode", DDV1_SetDisplayMode, 4);
    reg(22, "WaitForVerticalBlank", DDV1_WaitForVerticalBlank, 3);

    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
