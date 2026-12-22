#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "boundary.hpp"
#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "helhal.h"
#include "surface_main.h"
#include "diagnostics/log.h"
#include "EmulatedGpu.h"
#include <string>
#include <vector>
#include <cstring>
#include <cstdint>
#include "ddraw_errors.h"

namespace DDraw {
uint32_t GetReportedVideoMemory() {
    const User32::Host* host = User32::GetInstance();
    const int mb = host ? host->GetGameSettings().videoMemoryMB : 128;
    return EmulatedVideoMemoryBytes(mb);
}

int FillEmulatedDeviceIdentifier(uint32_t guestAddress, bool version7) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!guestAddress || !engine) return DDERR_INVALIDPARAMS;
    uint8_t* out = engine->GetPointer(guestAddress);
    if (!out) return DDERR_INVALIDPARAMS;

    // DDDEVICEIDENTIFIER is 1064 bytes; DDDEVICEIDENTIFIER2 adds dwWHQLLevel.
    // Write the guest's 32-bit layout explicitly, independent of host alignment.
    std::memset(out, 0, version7 ? 1068 : 1064);
    const User32::Host* host = User32::GetInstance();
    const auto& profile = GetEmulatedGpuProfile(host ? host->GetGameSettings().gpuProfile : 0);
    std::strncpy(reinterpret_cast<char*>(out), profile.driver, 511);
    std::strncpy(reinterpret_cast<char*>(out + 512), profile.name, 511);
    std::memcpy(out + 1024, &kEmulatedGpuDriverVersion, sizeof(kEmulatedGpuDriverVersion));
    std::memcpy(out + 1032, &profile.vendorId, sizeof(profile.vendorId));
    std::memcpy(out + 1036, &profile.deviceId, sizeof(profile.deviceId));
    return 0; // DD_OK
}
} // namespace DDraw

// --- DirectDraw Entry Point ---

// Unimplemented DirectDraw method stub
static uint32_t MyDD_Unimpl(void* self) {
    // We want to know WHICH index was called. 
    // This is tricky without unique stubs. 
    // I'll register unique stubs for each index in MyDirectDrawCreate.
    LOG_INFO << "[DDraw] Unimplemented method called" << std::endl;
    return 0;
}

// Special GUID pointer values (ddraw.h). The guest passes these as the
// lpGUID parameter instead of a real device GUID pointer.
constexpr uint32_t kDDCREATE_HARDWAREONLY  = 1;  // DDCREATE_HARDWAREONLY
constexpr uint32_t kDDCREATE_EMULATIONONLY = 2;  // DDCREATE_EMULATIONONLY

// Known device GUIDs (from ddraw.h, reversed for in-memory comparison).
// IID_IDirectDraw:  {6C14DB80-A733-11CE-A521-0020AF0BE560}
// IID_IDirectDraw7: {15e65ec0-3b9c-11d2-b92f-00609797ea5b}
// We accept IID_IDirectDraw (= v1) for Create, IID_IDirectDraw7 for CreateEx.

// Validate lpGUID — returns true if the GUID is accepted (NULL, HARDWAREONLY, EMULATIONONLY),
// returns false for unknown device-specific GUIDs.
static bool ValidateDDCreateGUID(void* lpGUID) {
    if (lpGUID == nullptr) return true; // NULL = primary display
    
    uintptr_t guidVal = (uintptr_t)lpGUID;
    // DDCREATE_HARDWAREONLY and DDCREATE_EMULATIONONLY are defined as (LPGUID)1 and (LPGUID)2
    // in ddraw.h — they are NOT real pointers, just sentinel values cast to pointer.
    if (guidVal == kDDCREATE_HARDWAREONLY) return true;
    if (guidVal == kDDCREATE_EMULATIONONLY) return true;
    
    // Any other non-NULL GUID is a real device GUID from enumeration.
    // Accept it — we treat all displays as the primary display backend.
    LOG_INFO << "[DDraw] DirectDrawCreate: accepting device GUID from enumeration" << std::endl;
    return true;
}

// Initialize DDraw state on first creation — sets up display mode info from
// current desktop/settings, analogous to ReactOS StartDirectDraw().
static void InitDDrawDisplayState() {
    // Ensure HEL/HAL dispatch is initialized
    static bool dispatchInit = false;
    if (!dispatchInit) {
        DDraw::InitDispatch();
        dispatchInit = true;
    }
    
    // Seed display dimensions from User32::Host stored values or defaults.
    // This is the emulator equivalent of ReactOS's CreateDCA("DISPLAY",...)
    // followed by DdQueryDirectDrawObject to get current mode info.
    if (DDraw::s_ddrawWidth == 0) {
        // Use initial screen size if available
        int w = DDraw::Host::GetInitialScreenWidth();
        int h = DDraw::Host::GetInitialScreenHeight();
        if (w <= 0) w = 640;
        if (h <= 0) h = 480;
        DDraw::s_ddrawWidth = (uint32_t)w;
        DDraw::s_ddrawHeight = (uint32_t)h;
        LOG_INFO << "[DDraw] InitDDrawDisplayState: seeded " << w << "x" << h << std::endl;
    }
}

int DDraw::MyDirectDrawCreate(void* lpGUID, void** lplpDD, void* pUnkOuter) {
    LOG_INFO << "[DDraw] DirectDrawCreate called" << std::endl;

    if (pUnkOuter) {
        LOG_INFO << "[DDraw] DirectDrawCreate: pUnkOuter not NULL" << std::endl;
        return 0x80040110; // CLASS_E_NOAGGREGATION
    }
    
    if (!lplpDD || !DDraw::Host::GetEngine()) return DDERR_INVALIDPARAMS;
    
    // GUID validation — reject unsupported device GUIDs
    if (!ValidateDDCreateGUID(lpGUID)) {
        LOG_INFO << "[DDraw] DirectDrawCreate FAILED: unsupported device GUID" << std::endl;
        return DDERR_INVALIDDIRECTDRAWGUID;
    }
    
    // Initialize display state on first DirectDraw create
    InitDDrawDisplayState();
    
    LOG_INFO << "DirectDraw: Initialized" << std::endl;
    
    // Allocate IDirectDraw object
    uint32_t ddObj = ::guest::alloc(4);
    
    // Create the v1 interface by default
    DDraw::CreateIDirectDrawV1(ddObj);
    DDraw::RegisterDirectDraw(ddObj, 1, false);
    
    // Return object address to guest
    DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDD, ddObj);
    
    LOG_INFO << "[DDraw] DirectDrawCreate OK: GUID=" << (lpGUID ? "non-NULL" : "NULL")
              << " ddObj=0x" << std::hex << ddObj << std::dec << std::endl;
    
    return 0; // DD_OK
}

int DDraw::MyDirectDrawCreateClipper(uint32_t dwFlags, void** lplpDDClipper, void* pUnkOuter) {
    if (pUnkOuter) {
        LOG_INFO << "[DDraw] DirectDrawCreateClipper: pUnkOuter not NULL" << std::endl;
        return 0x80040110; // CLASS_E_NOAGGREGATION
    }
    if (!lplpDDClipper) return DDERR_INVALIDPARAMS;
    uint32_t clipperAddr = 0;
    int res = MyDD_CreateClipper(nullptr, dwFlags, (void**)&clipperAddr, pUnkOuter);
    if (res == 0 && lplpDDClipper && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDDClipper, clipperAddr);
    }
    return res;
}

// Shared helper: allocate a fake GUID in guest memory for secondary display
static uint32_t AllocateFakeGUID() {
    uint32_t guidAddr = ::guest::alloc(16);
    uint8_t* ptr = DDraw::Host::GetEngine() ? DDraw::Host::GetEngine()->GetPointer(guidAddr) : nullptr;
    if (ptr) {
        // Arbitrary but stable GUID for secondary display:
        // {A1234567-B89C-DEF0-1234-567890ABCDEF}
        const uint8_t guid[16] = {0x67,0x45,0x23,0xA1, 0x9C,0xB8, 0xF0,0xDE, 0x12,0x34,0x56,0x78,0x90,0xAB,0xCD,0xEF};
        memcpy(ptr, guid, 16);
    }
    return guidAddr;
}

// Allocate a zero-initialized GUID (standard for "primary display / no GUID")
// Provides a non-NULL pointer so callbacks that dereference the GUID don't crash.
static uint32_t AllocatePrimaryGUID() {
    uint32_t guidAddr = ::guest::alloc(16);
    uint8_t* ptr = DDraw::Host::GetEngine() ? DDraw::Host::GetEngine()->GetPointer(guidAddr) : nullptr;
    if (ptr) {
        memset(ptr, 0, 16);
    }
    return guidAddr;
}

// Forward declaration — defined later in this file

// Shared helper: invoke A callback for one display
static bool CallEnumACallback(void* lpCallback, uint32_t guidAddr, const char* desc, const char* name, void* lpContext) {
    std::vector<uint32_t> args = {
        guidAddr,
        User32::AllocateGuestString(desc),
        User32::AllocateGuestString(name),
        (uint32_t)(uintptr_t)lpContext
    };
    return DDraw::Host::GetEngine()->InvokeGuest((uint32_t)(uintptr_t)lpCallback, args) != 0;
}

// Shared helper: invoke ExA callback for one display.
// DirectDrawEnumerateExA callback takes 5 stdcall args, unlike EnumerateA's 4.
static bool CallEnumExACallback(void* lpCallback, uint32_t guidAddr, const char* desc, const char* name, void* lpContext, uint32_t hMonitor) {
    std::vector<uint32_t> args = {
        guidAddr,
        User32::AllocateGuestString(desc),
        User32::AllocateGuestString(name),
        (uint32_t)(uintptr_t)lpContext,
        hMonitor
    };
    return DDraw::Host::GetEngine()->InvokeGuest((uint32_t)(uintptr_t)lpCallback, args) != 0;
}

// Shared helper: invoke W callback for one display
int DDraw::MyDirectDrawEnumerateA(void* lpCallback, void* lpContext) {
    LOG_INFO << "[DDraw] DirectDrawEnumerateA" << std::endl;
    
    if (!lpCallback || !DDraw::Host::GetEngine()) return DDERR_INVALIDPARAMS;

    // Primary display
    if (!CallEnumACallback(lpCallback, 0, "Primary Display Driver", "display", lpContext))
        return 0;
    // Secondary/emulation device — some games (GTA2, TR2) expect >= 2 devices
    CallEnumACallback(lpCallback, AllocateFakeGUID(), "Secondary Display Driver", "display2", lpContext);
    
    return 0; // DD_OK
}

int DDraw::MyDirectDrawEnumerateExA(void* lpCallback, void* lpContext, uint32_t dwFlags) {
    LOG_INFO << "[DDraw] DirectDrawEnumerateExA flags=0x" << std::hex << dwFlags << std::dec << std::endl;
    
    if (!lpCallback || !DDraw::Host::GetEngine()) return DDERR_INVALIDPARAMS;

    // Validate dwFlags: only DDENUM_NONDISPLAYDEVICES(0x1),
    // DDENUM_DETACHEDSECONDARYDEVICES(0x2),
    // DDENUM_ATTACHEDSECONDARYDEVICES(0x4) are valid
    if (dwFlags & ~0x7) {
        LOG_INFO << "[DDraw] DirectDrawEnumerateExA: invalid flags" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // Always enumerate primary display. HMONITOR is Win2k+; NULL is acceptable here.
    if (!CallEnumExACallback(lpCallback, 0, "Primary Display Driver", "display", lpContext, 0)) {
        return 0; // DD_OK
    }

    // Enumerate secondary display if flags include ATTACHED or DETACHED
    if (dwFlags & (0x4 | 0x2)) {
        LOG_INFO << "[DDraw] DirectDrawEnumerateExA: enumerating secondary display" << std::endl;
        CallEnumExACallback(lpCallback, AllocateFakeGUID(), "Secondary Display Driver", "display2", lpContext, 0);
    }
    
    return 0; // DD_OK
}

int DDraw::MyDirectDrawCreateEx(void* lpGUID, void** lplpDD, const void* iid, void* pUnkOuter) {
    LOG_INFO << "[DDraw] DirectDrawCreateEx called" << std::endl;

    if (pUnkOuter) {
        LOG_INFO << "[DDraw] DirectDrawCreateEx: pUnkOuter not NULL" << std::endl;
        return 0x80040110; // CLASS_E_NOAGGREGATION
    }
    
    if (!lplpDD || !DDraw::Host::GetEngine()) return DDERR_INVALIDPARAMS;
    
    // GUID validation — reject unsupported device GUIDs
    if (!ValidateDDCreateGUID(lpGUID)) {
        LOG_INFO << "[DDraw] DirectDrawCreateEx FAILED: unsupported device GUID" << std::endl;
        return DDERR_INVALIDDIRECTDRAWGUID;
    }
    
    // Accept IID_IDirectDraw, IID_IDirectDraw2, IID_IDirectDraw4, IID_IDirectDraw7
    // NULL iid defaults to IID_IDirectDraw7 (per MSDN)
    int ddVersion = 7; // default
    if (iid) {
        uint8_t* guidPtr = DDraw::Host::GetEngine()->GetPointer((uint64_t)(uintptr_t)iid);
        if (!guidPtr) return DDERR_INVALIDPARAMS;
        
        // IID_IDirectDraw  {6C14DB80-A733-11CE-A521-0020AF0BE560}
        const uint8_t iidDD1[16] = {0x80,0xdb,0x14,0x6c, 0x33,0xa7, 0xce,0x11, 0xa5,0x21,0x00,0x20,0xaf,0x0b,0xe5,0x60};
        // IID_IDirectDraw2 {B3A6F3E0-2B43-11CF-A2DE-00AA00B93356}
        const uint8_t iidDD2[16] = {0xe0,0xf3,0xa6,0xb3, 0x43,0x2b, 0xcf,0x11, 0xa2,0xde,0x00,0xaa,0x00,0xb9,0x33,0x56};
        // IID_IDirectDraw4 {9C59509A-39BD-11D1-8C4A-00C04FD930C5}
        const uint8_t iidDD4[16] = {0x9a,0x50,0x59,0x9c, 0xbd,0x39, 0xd1,0x11, 0x8c,0x4a,0x00,0xc0,0x4f,0xd9,0x30,0xc5};
        // IID_IDirectDraw7 {15E65EC0-3B9C-11D2-B92F-00609797EA5B}
        const uint8_t iidDD7[16] = {0xc0,0x5e,0xe6,0x15, 0x9c,0x3b, 0xd2,0x11, 0xb9,0x2f,0x00,0x60,0x97,0x97,0xea,0x5b};
        // IID_IUnknown {00000000-0000-0000-C000-000000000046}
        const uint8_t iidUnknown[16] = {0x00,0x00,0x00,0x00, 0x00,0x00, 0x00,0x00, 0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};
        
        if (memcmp(guidPtr, iidDD1, 16) == 0) {
            ddVersion = 1;
        } else if (memcmp(guidPtr, iidDD2, 16) == 0) {
            ddVersion = 2;
        } else if (memcmp(guidPtr, iidDD4, 16) == 0) {
            ddVersion = 4;
        } else if (memcmp(guidPtr, iidDD7, 16) == 0 || memcmp(guidPtr, iidUnknown, 16) == 0) {
            ddVersion = 7;
        } else {
            LOG_INFO << "[DDraw] DirectDrawCreateEx: unknown IID (rejecting)" << std::endl;
            return DDERR_INVALIDPARAMS;
        }
    }
    
    // Initialize display state on first DirectDraw create
    InitDDrawDisplayState();
    
    uint32_t ddObj = ::guest::alloc(4);
    switch (ddVersion) {
        case 1: DDraw::CreateIDirectDrawV1(ddObj); break;
        case 2: DDraw::CreateIDirectDrawV2(ddObj); break;
        case 4: DDraw::CreateIDirectDrawV4(ddObj); break;
        default: DDraw::CreateIDirectDrawV7(ddObj); break;
    }
    DDraw::RegisterDirectDraw(ddObj, ddVersion, ddVersion == 7);
    DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDD, ddObj);
    
    LOG_INFO << "[DDraw] DirectDrawCreateEx OK: GUID=" << (lpGUID ? "non-NULL" : "NULL")
              << " version=v" << ddVersion
              << " ddObj=0x" << std::hex << ddObj << std::dec << std::endl;
    
    return 0;
}

// The W enumerators are unimplemented on every Windows version (ddraw tests,
// ddrawmodes.c): they never call the callback. XP rejects a missing or invalid
// callback first; DirectDrawEnumerateExW answers DDERR_UNSUPPORTED to anything.
int DDraw::MyDirectDrawEnumerateW(void* lpCallback, void* lpContext) {
    (void)lpContext;
    if (!lpCallback || !DDraw::Host::GetEngine() || !DDraw::Host::GetEngine()->IsValidCode((uint32_t)(uintptr_t)lpCallback))
        return DDERR_INVALIDPARAMS;
    return DDERR_UNSUPPORTED;
}

int DDraw::MyDirectDrawEnumerateExW(void* lpCallback, void* lpContext, uint32_t dwFlags) {
    (void)lpCallback; (void)lpContext; (void)dwFlags;
    return DDERR_UNSUPPORTED;
}

void DDraw::MyDD_AcquireThreadLock() {
}

void DDraw::MyDD_ReleaseThreadLock() {
}

int DDraw::MyDD_D3DParseUnknownCommand(void* lpCmd, void** lpRetCmd) {
    if (!lpCmd || !lpRetCmd) return 0x80004005;
    *lpRetCmd = lpCmd;
    return D3DERR_COMMAND_UNPARSED;
}

uint32_t DDraw::DirectDrawSurfaceOfDC(uint32_t hdc) {
    auto it = Gdi32::s_deviceContexts.find(hdc);
    // Window DCs bound to the primary also carry ddrawSurfaceAddr; only the
    // surface's own DC (no target window) counts.
    if (!hdc || it == Gdi32::s_deviceContexts.end() || it->second.targetWindow != 0) return 0;
    const uint32_t surf = it->second.ddrawSurfaceAddr;
    return (surf && DDraw::DDrawSurfaceInternal::GetSurface(surf) && !DDraw::DDrawSurfaceInternal::IsReleased(surf)) ? surf : 0;
}

int DDraw::MyDD_GetSurfaceFromDC(void* hdc, void** lplpDDSurface, void* lpDeviceDC) {
    // The surface whose GetDC made this DC, as IDirectDrawSurface (v1),
    // AddRef'd; the device DC is the DC itself.
    if (!DDraw::Host::GetEngine() || !lplpDDSurface) return DDERR_INVALIDPARAMS; // E_INVALIDARG
    const uint32_t surfOut = (uint32_t)(uintptr_t)lplpDDSurface;
    DDraw::Host::GetEngine()->Write32(surfOut, 0);
    if (!lpDeviceDC) return DDERR_INVALIDPARAMS; // E_INVALIDARG
    const uint32_t dcOut = (uint32_t)(uintptr_t)lpDeviceDC;

    const uint32_t surfAddr = DirectDrawSurfaceOfDC((uint32_t)(uintptr_t)hdc);
    if (!surfAddr) {
        DDraw::Host::GetEngine()->Write32(dcOut, 0);
        return DDERR_NOTFOUND;
    }
    const uint32_t iface = DDraw::DDrawSurfaceInternal::InterfaceFor(surfAddr, 1);
    DDraw::DDrawSurfaceInternal::SurfaceAddRef(iface);
    DDraw::Host::GetEngine()->Write32(surfOut, iface);
    DDraw::Host::GetEngine()->Write32(dcOut, (uint32_t)(uintptr_t)hdc);
    return DD_OK;
}

// IDirectDraw4/7::GetSurfaceFromDC: one of this DirectDraw object's surfaces,
// as the interface of that version (4 or 7), AddRef'd.
int DDraw::DirectDrawGetSurfaceFromDC(uint32_t ddraw, uint32_t hdc, uint32_t outAddr, int version) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine || !outAddr) return DDERR_INVALIDPARAMS; // E_INVALIDARG
    engine->Write32(outAddr, 0);
    const uint32_t surfAddr = DDraw::DirectDrawSurfaceOfDC(hdc);
    InternalSurface* surf = surfAddr ? DDrawSurfaceInternal::GetSurface(surfAddr) : nullptr;
    if (!surf || DirectDrawRoot(surf->parentDDAddr) != DirectDrawRoot(ddraw)) return DDERR_NOTFOUND;
    const uint32_t iface = DDrawSurfaceInternal::InterfaceFor(surfAddr, version);
    DDrawSurfaceInternal::SurfaceAddRef(iface);
    engine->Write32(outAddr, iface);
    return DD_OK;
}
