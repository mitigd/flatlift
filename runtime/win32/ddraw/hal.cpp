#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "helhal.h"
#include "diagnostics/log.h"

namespace DDraw {

// --- HAL Stubs ---
// All return DDHAL_DRIVER_NOTHANDLED, forcing dispatch to HEL.
// Future GPU-accelerated paths replace individual stubs.


// DD callbacks
static int HalCreateSurface(const InternalSurfaceDesc&, uint32_t&) { return DDHAL_DRIVER_NOTHANDLED; }
static int HalCreatePalette(uint32_t, uint32_t, uint32_t&) { return DDHAL_DRIVER_NOTHANDLED; }
static int HalSetDisplayMode(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return DDHAL_DRIVER_NOTHANDLED; }
static int HalSetCooperativeLevel(uint32_t, uint32_t) { return DDHAL_DRIVER_NOTHANDLED; }
static int HalWaitForVerticalBlank(uint32_t, uint32_t) { return DDHAL_DRIVER_NOTHANDLED; }

// Surface callbacks
static int HalSurfBlt(uint32_t, void*, uint32_t, void*, uint32_t, void*) { return DDHAL_DRIVER_NOTHANDLED; }
static int HalSurfBltFast(uint32_t, uint32_t, uint32_t, uint32_t, void*, uint32_t) { return DDHAL_DRIVER_NOTHANDLED; }
static int HalSurfFlip(uint32_t, uint32_t, uint32_t) { return DDHAL_DRIVER_NOTHANDLED; }
static int HalSurfLock(uint32_t, InternalSurfaceDesc&, uint32_t) { return DDHAL_DRIVER_NOTHANDLED; }
static int HalSurfUnlock(uint32_t) { return DDHAL_DRIVER_NOTHANDLED; }
static int HalSurfSetColorKey(uint32_t, uint32_t, void*) { return DDHAL_DRIVER_NOTHANDLED; }
static int HalSurfSetPalette(uint32_t, uint32_t) { return DDHAL_DRIVER_NOTHANDLED; }

void InitHAL() {
    // DD callbacks
    g_dispatch.hal.CreateSurface = HalCreateSurface;
    g_dispatch.hal.CreatePalette = HalCreatePalette;
    g_dispatch.hal.SetDisplayMode = HalSetDisplayMode;
    g_dispatch.hal.SetCooperativeLevel = HalSetCooperativeLevel;
    g_dispatch.hal.WaitForVerticalBlank = HalWaitForVerticalBlank;

    // Surface callbacks
    g_dispatch.surfHal.Blt = HalSurfBlt;
    g_dispatch.surfHal.BltFast = HalSurfBltFast;
    g_dispatch.surfHal.Flip = HalSurfFlip;
    g_dispatch.surfHal.Lock = HalSurfLock;
    g_dispatch.surfHal.Unlock = HalSurfUnlock;
    g_dispatch.surfHal.SetColorKey = HalSurfSetColorKey;
    g_dispatch.surfHal.SetPalette = HalSurfSetPalette;

    LOG_INFO << "[DDrawHAL] Initialized HAL stubs (all pass-through to HEL)" << std::endl;
}

} // namespace DDraw
