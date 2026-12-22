#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "helhal.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "diagnostics/log.h"

namespace DDraw {

// --- HEL Surface Callbacks ---
// These wrap our existing DDrawSurfaceInternal functions.

static int HelSurfBlt(uint32_t guestDestSurfAddr, void* lpDestRect, uint32_t guestSrcSurfAddr,
                      void* lpSrcRect, uint32_t dwFlags, void* lpDDBltFx) {
    return DDrawSurfaceInternal::Blt(guestDestSurfAddr, lpDestRect, guestSrcSurfAddr,
                                     lpSrcRect, dwFlags, lpDDBltFx);
}

static int HelSurfBltFast(uint32_t guestDestSurfAddr, uint32_t x, uint32_t y, uint32_t guestSrcSurfAddr,
                          void* lpSrcRect, uint32_t dwFlags) {
    return DDrawSurfaceInternal::BltFast(guestDestSurfAddr, x, y, guestSrcSurfAddr,
                                         lpSrcRect, dwFlags);
}

static int HelSurfFlip(uint32_t guestSurfAddr, uint32_t overrideAddr, uint32_t dwFlags) {
    return DDrawSurfaceInternal::Flip(guestSurfAddr, overrideAddr, dwFlags);
}

static int HelSurfLock(uint32_t guestSurfAddr, InternalSurfaceDesc& desc, uint32_t dwFlags) {
    return DDrawSurfaceInternal::Lock(guestSurfAddr, desc, dwFlags);
}

static int HelSurfUnlock(uint32_t guestSurfAddr) {
    return DDrawSurfaceInternal::Unlock(guestSurfAddr);
}

static int HelSurfSetColorKey(uint32_t guestSurfAddr, uint32_t dwFlags, void* lpDDColorKey) {
    return DDrawSurfaceInternal::SetColorKey(guestSurfAddr, dwFlags, lpDDColorKey);
}

static int HelSurfSetPalette(uint32_t guestSurfAddr, uint32_t guestPalAddr) {
    return DDrawSurfaceInternal::SetPalette(guestSurfAddr, guestPalAddr);
}

void InitHELSurf() {
    g_dispatch.surfHel.Blt = HelSurfBlt;
    g_dispatch.surfHel.BltFast = HelSurfBltFast;
    g_dispatch.surfHel.Flip = HelSurfFlip;
    g_dispatch.surfHel.Lock = HelSurfLock;
    g_dispatch.surfHel.Unlock = HelSurfUnlock;
    g_dispatch.surfHel.SetColorKey = HelSurfSetColorKey;
    g_dispatch.surfHel.SetPalette = HelSurfSetPalette;

    LOG_INFO << "[DDrawHEL] Initialized Surface HEL callbacks" << std::endl;
}

} // namespace DDraw
