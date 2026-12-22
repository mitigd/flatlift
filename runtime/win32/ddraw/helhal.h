#pragma once
#include <cstdint>

namespace DDraw {

struct InternalSurfaceDesc;
struct InternalSurface;


// --- Dispatch Callback Types ---
// Return DDHAL_DRIVER_NOTHANDLED (0xffffffff) to fall back to HEL.
// Return 0 (DD_OK) or error code on handled.

// DirectDraw Object Callbacks
struct DDHEL_Callbacks {
    // DD object
    int (*CreateSurface)(const InternalSurfaceDesc& desc, uint32_t& guestObjAddr) = nullptr;
    int (*CreatePalette)(uint32_t dwFlags, uint32_t colorArrayAddr, uint32_t& guestObjAddr) = nullptr;
    int (*SetDisplayMode)(uint32_t width, uint32_t height, uint32_t bpp, uint32_t refreshRate, uint32_t flags) = nullptr;
    int (*SetCooperativeLevel)(uint32_t hWnd, uint32_t dwFlags) = nullptr;
    int (*WaitForVerticalBlank)(uint32_t dwFlags, uint32_t hEvent) = nullptr;
};

// Surface Callbacks
struct DDSURF_HelCallbacks {
    int (*Blt)(uint32_t guestDestSurfAddr, void* lpDestRect, uint32_t guestSrcSurfAddr,
               void* lpSrcRect, uint32_t dwFlags, void* lpDDBltFx) = nullptr;
    int (*BltFast)(uint32_t guestDestSurfAddr, uint32_t x, uint32_t y, uint32_t guestSrcSurfAddr,
                   void* lpSrcRect, uint32_t dwFlags) = nullptr;
    int (*Flip)(uint32_t guestSurfAddr, uint32_t overrideAddr, uint32_t dwFlags) = nullptr;
    int (*Lock)(uint32_t guestSurfAddr, InternalSurfaceDesc& desc, uint32_t dwFlags) = nullptr;
    int (*Unlock)(uint32_t guestSurfAddr) = nullptr;
    int (*SetColorKey)(uint32_t guestSurfAddr, uint32_t dwFlags, void* lpDDColorKey) = nullptr;
    int (*SetPalette)(uint32_t guestSurfAddr, uint32_t guestPalAddr) = nullptr;
};

// --- HAL Callback Types (same signatures, or stub returning DDHAL_DRIVER_NOTHANDLED) ---
using HAL_DD_Callbacks = DDHEL_Callbacks;
using HAL_SURF_Callbacks = DDSURF_HelCallbacks;

// --- Global Dispatch Tables ---
struct DDHAL_Dispatch {
    DDHEL_Callbacks hel;
    DDHEL_Callbacks hal;
    DDSURF_HelCallbacks surfHel;
    DDSURF_HelCallbacks surfHal;
};

// Global singleton
extern DDHAL_Dispatch g_dispatch;

// DDHAL_DRIVER_NOTHANDLED — sentinel value meaning "not handled by driver, fall back to HEL"
inline constexpr int DDHAL_DRIVER_NOTHANDLED = 0xffffffff;

// --- Init ---
void InitDispatch();
void InitHEL();
void InitHAL();

// --- Dispatch Helpers ---
// Try HAL first, fall back to HEL if driver not handled
// Returns the result of the first handler that returns something other than DDHAL_DRIVER_NOTHANDLED

// Dispatch for 0-arg (DD object static)
template<typename FHEL, typename FHAL, typename... Args>
int DispatchCall(FHEL helFn, FHAL halFn, Args... args) {
    constexpr int DDHAL_DRIVER_NOTHANDLED = 0xffffffff;
    if (halFn) {
        int res = halFn(args...);
        if (res != DDHAL_DRIVER_NOTHANDLED) return res;
    }
    if (helFn) {
        return helFn(args...);
    }
    return DDHAL_DRIVER_NOTHANDLED;
}

} // namespace DDraw
