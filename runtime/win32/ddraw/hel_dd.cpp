#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "helhal.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "diagnostics/log.h"

namespace DDraw {

// --- HEL DirectDraw Callbacks ---
// These wrap our existing DDrawInternal functions.

static int HelCreateSurface(const InternalSurfaceDesc& desc, uint32_t& guestObjAddr) {
    return DDrawInternal::DoCreateSurface(desc, guestObjAddr);
}

static int HelCreatePalette(uint32_t dwFlags, uint32_t colorArrayAddr, uint32_t& guestObjAddr) {
    return DDrawInternal::DoCreatePalette(dwFlags, colorArrayAddr, guestObjAddr);
}

static int HelSetDisplayMode(uint32_t width, uint32_t height, uint32_t bpp, uint32_t refreshRate, uint32_t flags) {
    return DDrawInternal::DoSetDisplayMode(width, height, bpp, refreshRate, flags);
}

static int HelSetCooperativeLevel(uint32_t hWnd, uint32_t dwFlags) {
    return DDrawInternal::SetCooperativeLevel(hWnd, dwFlags);
}

static int HelWaitForVerticalBlank(uint32_t dwFlags, uint32_t hEvent) {
    return DDrawInternal::DoWaitForVerticalBlank(dwFlags, hEvent);
}

void InitHEL() {
    g_dispatch.hel.CreateSurface = HelCreateSurface;
    g_dispatch.hel.CreatePalette = HelCreatePalette;
    g_dispatch.hel.SetDisplayMode = HelSetDisplayMode;
    g_dispatch.hel.SetCooperativeLevel = HelSetCooperativeLevel;
    g_dispatch.hel.WaitForVerticalBlank = HelWaitForVerticalBlank;

    LOG_INFO << "[DDrawHEL] Initialized DirectDraw HEL callbacks" << std::endl;
}

} // namespace DDraw
