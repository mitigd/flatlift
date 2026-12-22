#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include <iostream>
#include <cstring>
#include <mutex>
#include <map>
#include <cstdint>
#include <algorithm>

#include "ddraw_internal.h"
#include "diagnostics/log.h"
#include "surface_main.h"
#include "boundary.hpp"
#include "helhal.h"
#include <SDL3/SDL.h>
#include "ddraw_errors.h"

namespace DDraw {


// Accept any reasonable resolution for our virtual/scaled display (games like
// C&C Gold 1.06c request custom .ini resolutions such as 1024x640@8 without
// enumerating modes first).
static bool IsModeValid(uint32_t w, uint32_t h, uint32_t bpp) {
    if (w == 0 || h == 0 || w > 16384 || h > 16384) return false;
    return bpp == 8 || bpp == 15 || bpp == 16 || bpp == 24 || bpp == 32;
}

int DDrawInternal::SetDisplayMode(uint32_t width, uint32_t height, uint32_t bpp, uint32_t refreshRate, uint32_t flags) {
    if (g_dispatch.hal.SetDisplayMode) {
        int res = g_dispatch.hal.SetDisplayMode(width, height, bpp, refreshRate, flags);
        if (res != DDHAL_DRIVER_NOTHANDLED) return res;
    }
    if (g_dispatch.hel.SetDisplayMode) {
        return g_dispatch.hel.SetDisplayMode(width, height, bpp, refreshRate, flags);
    }
    return DoSetDisplayMode(width, height, bpp, refreshRate, flags);
}

int DDrawInternal::DoSetDisplayMode(uint32_t width, uint32_t height, uint32_t bpp, uint32_t refreshRate, uint32_t flags) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);

    // Reentrancy guard: if SetDisplayMode is called while processing messages
    // that WE posted, skip the message posting to prevent infinite loops.
    static thread_local bool s_inSetDisplayMode = false;
    if (s_inSetDisplayMode) {
        LOG_INFO << "[DDrawInternal] SetDisplayMode: reentrant call, skipping message posting" << std::endl;
        return 0; // DD_OK — mode already set
    }

    // If mode hasn't actually changed, skip message posting to prevent reentrant loops.
    // The game's WndProc handles WM_ACTIVATEAPP/WM_SIZE by calling DDraw init again,
    // which posts more of the same messages — infinite loop without this guard.
    bool modeChanged = (width != DDraw::s_ddrawWidth || height != DDraw::s_ddrawHeight ||
                        bpp != s_bpp || s_bpp == 0);
    if (!modeChanged) {
        LOG_INFO << "[DDrawInternal] SetDisplayMode: mode unchanged (" << width << "x" << height
                 << "@" << bpp << "), skipping reinit" << std::endl;
        return 0;
    }

    LOG_INFO << "[DDrawInternal] SetDisplayMode " << width << "x" << height << "@" << bpp
             << " refresh=" << refreshRate << " flags=0x" << std::hex << flags << std::dec << std::endl;

    // Must have called SetCooperativeLevel with DDSCL_EXCLUSIVE first
    if (!g_coopCalled || !g_lastCoopFullscreen) {
        LOG_INFO << "[DDrawInternal] SetDisplayMode FAILED: not in exclusive cooperative mode" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // w/h=0 is accepted by real DDraw (NFS Porsche Unleashed quirk) → DD_OK.
    // Some games pass all-zero params when registry resolution keys are missing.
    if (width == 0 || height == 0) {
        LOG_INFO << "[DDrawInternal] SetDisplayMode: zero dimension (w=" << width
                  << " h=" << height << "), returning DD_OK per Windows quirk" << std::endl;
        return 0; // DD_OK
    }

    // Validate bpp: 8, 15, 16, 24, 32 are valid (15 maps to RGB555, stored as 16-bit)
    if (bpp != 8 && bpp != 15 && bpp != 16 && bpp != 24 && bpp != 32) {
        LOG_INFO << "[DDrawInternal] SetDisplayMode FAILED: invalid bpp=" << bpp << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // Validate mode against enumerated mode list (matching real DDraw behavior)
    if (!IsModeValid(width, height, bpp)) {
        LOG_INFO << "[DDrawInternal] SetDisplayMode FAILED: mode " << width << "x" << height << "@" << bpp
                  << " not in enumerated mode list" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    if (bpp == 24 && User32::GetInstance() &&
        User32::GetInstance()->GetGameSettings().reject24BitModes) {
        LOG_INFO << "[DDrawInternal] SetDisplayMode FAILED: 24 bpp rejected for this title" << std::endl;
        return DDERR_INVALIDMODE; // DDERR_INVALIDPARAMS (DDERR_INVALIDMODE on real DDraw)
    }

    // Validate flags: must be 0
    if (flags != 0) {
        LOG_INFO << "[DDrawInternal] SetDisplayMode FAILED: flags must be 0" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    const uint32_t defW = DDraw::Host::GetInitialScreenWidth() > 0 ? (uint32_t)DDraw::Host::GetInitialScreenWidth() : 640;
    const uint32_t defH = DDraw::Host::GetInitialScreenHeight() > 0 ? (uint32_t)DDraw::Host::GetInitialScreenHeight() : 480;
    s_prevModeWidth = DDraw::s_ddrawWidth ? DDraw::s_ddrawWidth : defW;
    s_prevModeHeight = DDraw::s_ddrawHeight ? DDraw::s_ddrawHeight : defH;
    s_prevModeBpp = s_bpp ? s_bpp : 32;
    s_hasSavedMode = true;
    LOG_INFO << "[DDrawInternal] SetDisplayMode saved previous mode: "
              << s_prevModeWidth << "x" << s_prevModeHeight << "@" << s_prevModeBpp << std::endl;

    // Enforce game settings overrides for bit depth.
    // force256Color overrides any guest-requested mode bpp to 8.
    if (User32::GetInstance() && User32::GetInstance()->GetGameSettings().force256Color) {
        bpp = 8;
        LOG_INFO << "[DDrawInternal] SetDisplayMode: force256Color active, overriding bpp to 8" << std::endl;
    } else if (User32::GetInstance() && User32::GetInstance()->GetGameSettings().force16BitColor) {
        bpp = 16;
        LOG_INFO << "[DDrawInternal] SetDisplayMode: force16BitColor active, overriding bpp to 16" << std::endl;
    }

    // Store the guest-visible bit depth globally. 15-bit modes are RGB555, but
    // the backing storage is still 16 bits per pixel.
    s_bpp = bpp;
    
    // Mark all existing video memory surfaces as lost — real DirectDraw
    // invalidates all video surfaces when the display mode changes.
    DDrawSurfaceInternal::MarkAllVideoSurfacesLost();

    // Call the original render initialization
    DDraw::InitializeDirectDrawRendering(width, height, (int)StorageBppForMode(bpp));

    if (s_hwnd != 0) {
        s_inSetDisplayMode = true;
        // Some titles drop input after mode switches unless activation is reaffirmed.
        User32::SetActiveWindow((void*)(uintptr_t)s_hwnd);
        User32::SetFocus((void*)(uintptr_t)s_hwnd);
        User32::PushMessage(s_hwnd, 0x001C, 1, 0); // WM_ACTIVATEAPP TRUE

        // Re-clip to the new mode size. SetCooperativeLevel may have clipped using
        // the previous resolution (e.g. 800x600 before switching to 640x480), and
        // capture may have been released before switching back.
        if (User32::GetCaptureWindow() != 0 || User32::HasCursorClip()) {
            struct Rect32 { int32_t left, top, right, bottom; } clip = {
                0, 0, (int32_t)width, (int32_t)height
            };
            User32::ClipCursor(&clip);
            LOG_INFO << "[DDrawInternal] Re-applied ClipCursor to " << width << "x" << height << std::endl;
        }

        // Drop any stale queued WM_DISPLAYCHANGE / WM_SIZE (e.g. posted by
        // SetCooperativeLevel before SetDisplayMode) so it isn't delivered after
        // the authoritative mode-change size below.
        User32::PurgeQueuedMessages(s_hwnd, 0x007E);
        User32::PurgeQueuedMessages(s_hwnd, 0x0005);

        // Send WM_DISPLAYCHANGE and WM_SIZE synchronously so the guest window
        // processes the mode change before SetDisplayMode returns (matching Windows).
        User32::SendMessageA((void*)(uintptr_t)s_hwnd, 0x007E, bpp, (int32_t)(width | (height << 16))); // WM_DISPLAYCHANGE
        User32::SendMessageA((void*)(uintptr_t)s_hwnd, 0x0005, 0, (int32_t)(width | (height << 16)));   // WM_SIZE (SIZE_RESTORED = 0)
        s_inSetDisplayMode = false;

        LOG_INFO << "[DDrawInternal] Re-activated hwnd=0x" << std::hex << s_hwnd << std::dec
                 << " after SetDisplayMode" << std::endl;
    }
    
    return 0; // DD_OK
}
int DDrawInternal::RestoreDisplayMode() {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);

    // The mode in effect now, to tell whether restoring changes it.
    const uint32_t curW = DDraw::s_ddrawWidth ? DDraw::s_ddrawWidth : (uint32_t)DDraw::Host::GetInitialScreenWidth();
    const uint32_t curH = DDraw::s_ddrawHeight ? DDraw::s_ddrawHeight : (uint32_t)DDraw::Host::GetInitialScreenHeight();
    const uint32_t curBpp = CurrentDisplayBpp();

    uint32_t w, h, restoreBpp;
    if (s_hasSavedMode) {
        w = s_prevModeWidth;
        h = s_prevModeHeight;
        restoreBpp = s_prevModeBpp;
        s_hasSavedMode = false;
        LOG_INFO << "[DDrawInternal] RestoreDisplayMode -> saved mode: "
                  << w << "x" << h << "@" << restoreBpp << std::endl;
    } else {
        LOG_INFO << "[DDrawInternal] RestoreDisplayMode -> initial resolution" << std::endl;
        if (User32::GetInstance()) {
            const auto& settings = User32::GetInstance()->GetGameSettings();
            if (settings.force256Color) restoreBpp = 8;
            else if (settings.force16BitColor) restoreBpp = 16;
            else restoreBpp = 32;
        } else {
            restoreBpp = 32;
        }
        w = DDraw::Host::GetInitialScreenWidth();
        h = DDraw::Host::GetInitialScreenHeight();
        if (w == 0 || h == 0) { w = 640; h = 480; }
    }

    // Video memory surfaces are lost only when the mode really changes: leaving
    // exclusive mode without a mode change keeps them (ddraw1 test_lost_device).
    const bool modeChanged = (w != curW || h != curH || restoreBpp != curBpp);
    if (modeChanged) DDrawSurfaceInternal::MarkAllVideoSurfacesLost();

    s_bpp = restoreBpp;
    DDraw::InitializeDirectDrawRendering(w, h, (int)StorageBppForMode(restoreBpp));
    User32::ClipCursor(nullptr);
    User32::ReleaseCapture();

    if (s_hwnd != 0 && modeChanged) {
        User32::PurgeQueuedMessages(s_hwnd, 0x007E);
        User32::PurgeQueuedMessages(s_hwnd, 0x0005);
        User32::SendMessageA((void*)(uintptr_t)s_hwnd, 0x007E, restoreBpp, (int32_t)(w | (h << 16))); // WM_DISPLAYCHANGE
        User32::SendMessageA((void*)(uintptr_t)s_hwnd, 0x0005, 0, (int32_t)(w | (h << 16)));   // WM_SIZE (SIZE_RESTORED = 0)
    }

    return 0; // DD_OK
}
uint32_t DDrawInternal::CurrentDisplayBpp() {
    uint32_t bpp = s_bpp ? s_bpp : 32;
    // Before DirectDraw has a mode, report the same configured desktop depth
    // as GDI. LR2 caches this value to choose its software drawing format.
    // Initialize seeds s_bpp before per-game overrides are applied. It is
    // therefore nonzero even when the guest has never set a display mode.
    // s_hasSavedMode becomes true on the first explicit SetDisplayMode.
    if (!s_hasSavedMode && User32::GetInstance()) {
        const auto& settings = User32::GetInstance()->GetGameSettings();
        if (settings.force256Color) bpp = 8;
        else if (settings.force16BitColor) bpp = 16;
    }
    return bpp;
}

int DDrawInternal::GetDisplayMode(InternalSurfaceDesc& desc) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    LOG_INFO << "[DDrawInternal] GetDisplayMode" << std::endl;
    
    std::memset(&desc, 0, sizeof(desc));
    desc.dwSize = sizeof(desc);
    // DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_PITCH
    desc.dwFlags = 0x0000100F;
    desc.dwHeight = DDraw::s_ddrawHeight ? DDraw::s_ddrawHeight : DDraw::Host::GetInitialScreenHeight();
    desc.dwWidth = DDraw::s_ddrawWidth ? DDraw::s_ddrawWidth : DDraw::Host::GetInitialScreenWidth();
    uint32_t currentBpp = CurrentDisplayBpp();
    if (!s_hasSavedMode && User32::GetInstance()) {
        desc.dwWidth = DDraw::Host::GetInitialScreenWidth();
        desc.dwHeight = DDraw::Host::GetInitialScreenHeight();
    }
    desc.lPitch = desc.dwWidth * BytesPerPixelForBpp(currentBpp);
    
    LOG_INFO << "[DDrawInternal] GetDisplayMode returning: " << desc.dwWidth << "x" << desc.dwHeight 
             << "@" << currentBpp << "bpp, pitch=" << desc.lPitch << " flags=0x" << std::hex << desc.dwFlags << std::dec << std::endl;
    
    desc.ddpfPixelFormat.dwSize = sizeof(InternalPixelFormat);
    if (currentBpp == 8) {
        desc.ddpfPixelFormat.dwFlags = 0x0020 | 0x0040; // DDPF_PALETTEINDEXED8 | DDPF_RGB
        desc.ddpfPixelFormat.dwRGBBitCount = 8;
        LOG_INFO << "[DDrawInternal] GetDisplayMode: 8-bit palette indexed mode" << std::endl;
    } else if (currentBpp == 15 || currentBpp == 16) {
        desc.ddpfPixelFormat.dwFlags = 0x40; // DDPF_RGB
        desc.ddpfPixelFormat.dwRGBBitCount = currentBpp;
        bool use555 = User32::GetInstance() && User32::GetInstance()->GetGameSettings().forceRGB555;
        desc.ddpfPixelFormat.dwRBitMask = use555 ? 0x7C00 : 0xF800;
        desc.ddpfPixelFormat.dwGBitMask = use555 ? 0x03E0 : 0x07E0;
        desc.ddpfPixelFormat.dwBBitMask = 0x001F;
        LOG_INFO << "[DDrawInternal] GetDisplayMode: " << currentBpp << "-bit " << (use555 ? "RGB555" : "RGB565") << " mode, masks=0x" << std::hex << desc.ddpfPixelFormat.dwRBitMask << ",0x" << desc.ddpfPixelFormat.dwGBitMask << ",0x" << desc.ddpfPixelFormat.dwBBitMask << std::dec << std::endl;
    } else if (currentBpp == 32) {
        desc.ddpfPixelFormat.dwFlags = 0x40; // DDPF_RGB
        desc.ddpfPixelFormat.dwRGBBitCount = 32;
        desc.ddpfPixelFormat.dwRBitMask = 0x00FF0000;
        desc.ddpfPixelFormat.dwGBitMask = 0x0000FF00;
        desc.ddpfPixelFormat.dwBBitMask = 0x000000FF;
        LOG_INFO << "[DDrawInternal] GetDisplayMode: 32-bit RGB mode" << std::endl;
    }
    
    return 0; // DD_OK
}
int DDrawInternal::GetMonitorFrequency(uint32_t lpdwFreq) {
    ServiceHostEvents();
    if (s_engine && lpdwFreq) {
        s_engine->Write32(lpdwFreq, 60);
    }
    LOG_INFO << "[DDrawInternal] GetMonitorFrequency -> 60Hz" << std::endl;
    return 0; // DD_OK
}
int DDrawInternal::GetVerticalBlankStatus(uint32_t lpbIsInVB) {
    ServiceHostEvents();
    if (s_engine && lpbIsInVB) {
        // Emulate a 60Hz scanout with a short vblank window.
        constexpr uint64_t kFrameUs = 16667;
        constexpr uint64_t kVBlankUs = 1500;
        uint64_t nowUs = (uint64_t)SDL_GetTicks() * 1000ULL;
        bool inVBlank = (nowUs % kFrameUs) >= (kFrameUs - kVBlankUs);
        s_engine->Write32(lpbIsInVB, inVBlank ? 1u : 0u);
    }
    return 0; // DD_OK
}
int DDrawInternal::WaitForVerticalBlank(uint32_t dwFlags, uint32_t hEvent) {
    if (g_dispatch.hal.WaitForVerticalBlank) {
        int res = g_dispatch.hal.WaitForVerticalBlank(dwFlags, hEvent);
        if (res != DDHAL_DRIVER_NOTHANDLED) return res;
    }
    if (g_dispatch.hel.WaitForVerticalBlank) {
        return g_dispatch.hel.WaitForVerticalBlank(dwFlags, hEvent);
    }
    return DoWaitForVerticalBlank(dwFlags, hEvent);
}

int DDrawInternal::DoWaitForVerticalBlank(uint32_t dwFlags, uint32_t hEvent) {
    (void)hEvent; // Event signaling is not implemented yet.

    constexpr uint64_t kFrameUs = 16667;
    constexpr uint64_t kVBlankUs = 1500;
    auto isInVBlank = [&]() -> bool {
        uint64_t nowUs = (uint64_t)SDL_GetTicks() * 1000ULL;
        return (nowUs % kFrameUs) >= (kFrameUs - kVBlankUs);
    };

    // DDWAITVB_BLOCKBEGIN=0x1, DDWAITVB_BLOCKEND=0x4
    bool waitBegin = (dwFlags & 0x1) != 0;
    bool waitEnd = (dwFlags & 0x4) != 0;

    auto spinUntil = [&](bool targetState) {
        uint64_t start = SDL_GetTicks();
        while (isInVBlank() != targetState) {
            ServiceHostEvents();
            SDL_Delay(1);
            if ((SDL_GetTicks() - start) > 40) break; // avoid pathological stalls
        }
    };

    if (waitBegin) {
        spinUntil(false);
        spinUntil(true);
    } else if (waitEnd) {
        spinUntil(true);
        spinUntil(false);
    } else {
        ServiceHostEvents();
    }

    return 0; // DD_OK
}
int DDrawInternal::EnumDisplayModes(uint32_t dwFlags, uint32_t guestDescAddr, uint32_t lpContext, uint32_t lpCallback, int version) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    LOG_INFO << "[DDrawInternal] EnumDisplayModes version=" << version << " flags=0x" << std::hex << dwFlags << std::dec << std::endl;

    if (!s_engine || !lpCallback) return 0;

    // DDEDM_REFRESHRATES = 0x1 — enumerate with refresh rate info
    bool withRefreshRates = (dwFlags & 0x1) != 0;

    // Read optional mode filter from guest
    struct ModeFilter { uint32_t w, h, bpp, refreshRate; bool hasW, hasH, hasBpp, hasRefreshRate; };
    ModeFilter filter = {0, 0, 0, 0, false, false, false, false};
    if (guestDescAddr != 0) {
        uint8_t* ptr = s_engine->GetPointer(guestDescAddr);
        if (ptr) {
            uint32_t f = *(uint32_t*)(ptr + 4);
            if (f & 0x00000002) { filter.h = *(uint32_t*)(ptr + 8); filter.hasH = true; }
            if (f & 0x00000004) { filter.w = *(uint32_t*)(ptr + 12); filter.hasW = true; }
            if (f & 0x00040000) { filter.refreshRate = *(uint32_t*)(ptr + 24); filter.hasRefreshRate = true; }
            if (f & 0x00001000) {
                uint32_t bpp = *(uint32_t*)(ptr + 84); // DDPIXELFORMAT.dwRGBBitCount at pf+12, pf at 72
                filter.bpp = bpp;
                filter.hasBpp = true;
            }
            LOG_INFO << "[DDrawInternal] EnumDisplayModes filter: "
                      << (filter.hasW ? std::to_string(filter.w) : "*") << "x"
                      << (filter.hasH ? std::to_string(filter.h) : "*") << "@"
                      << (filter.hasBpp ? std::to_string(filter.bpp) : "*") << std::endl;
        }
    }

    struct Mode { uint32_t w, h, bpp; };
    std::vector<Mode> modes = {
        {320, 200, 8}, {320, 200, 15}, {320, 200, 16}, {320, 200, 24}, {320, 200, 32},
        {320, 240, 8}, {320, 240, 15}, {320, 240, 16}, {320, 240, 24}, {320, 240, 32},
        {400, 300, 8}, {400, 300, 15}, {400, 300, 16}, {400, 300, 24}, {400, 300, 32},
        {512, 384, 8}, {512, 384, 15}, {512, 384, 16}, {512, 384, 24}, {512, 384, 32},
        {640, 400, 8}, {640, 400, 15}, {640, 400, 16}, {640, 400, 24}, {640, 400, 32},
        {640, 480, 8}, {640, 480, 15}, {640, 480, 16}, {640, 480, 24}, {640, 480, 32},
        {800, 600, 8}, {800, 600, 15}, {800, 600, 16}, {800, 600, 24}, {800, 600, 32},
        {1024, 600, 8}, {1024, 600, 15}, {1024, 600, 16}, {1024, 600, 24}, {1024, 600, 32},
        {1024, 768, 8}, {1024, 768, 15}, {1024, 768, 16}, {1024, 768, 24}, {1024, 768, 32},
        {1152, 864, 8}, {1152, 864, 15}, {1152, 864, 16}, {1152, 864, 24}, {1152, 864, 32},
        {1280, 720, 8}, {1280, 720, 15}, {1280, 720, 16}, {1280, 720, 24}, {1280, 720, 32},
        {1280, 768, 8}, {1280, 768, 15}, {1280, 768, 16}, {1280, 768, 24}, {1280, 768, 32},
        {1280, 800, 8}, {1280, 800, 15}, {1280, 800, 16}, {1280, 800, 24}, {1280, 800, 32},
        {1280, 960, 8}, {1280, 960, 15}, {1280, 960, 16}, {1280, 960, 24}, {1280, 960, 32},
        {1280, 1024, 8}, {1280, 1024, 15}, {1280, 1024, 16}, {1280, 1024, 24}, {1280, 1024, 32},
        {1360, 768, 8}, {1360, 768, 15}, {1360, 768, 16}, {1360, 768, 24}, {1360, 768, 32},
        {1366, 768, 8}, {1366, 768, 15}, {1366, 768, 16}, {1366, 768, 24}, {1366, 768, 32},
        {1440, 900, 8}, {1440, 900, 15}, {1440, 900, 16}, {1440, 900, 24}, {1440, 900, 32},
        {1600, 900, 8}, {1600, 900, 15}, {1600, 900, 16}, {1600, 900, 24}, {1600, 900, 32},
        {1600, 1200, 8}, {1600, 1200, 15}, {1600, 1200, 16}, {1600, 1200, 24}, {1600, 1200, 32},
        {1680, 1050, 8}, {1680, 1050, 15}, {1680, 1050, 16}, {1680, 1050, 24}, {1680, 1050, 32},
        {1920, 1080, 8}, {1920, 1080, 15}, {1920, 1080, 16}, {1920, 1080, 24}, {1920, 1080, 32},
        {1920, 1200, 8}, {1920, 1200, 15}, {1920, 1200, 16}, {1920, 1200, 24}, {1920, 1200, 32}
    };

    if (User32::GetInstance()) {
        const auto& settings = User32::GetInstance()->GetGameSettings();
        if (settings.limitDisplayModes) {
            modes = {
                {320, 240, 8}, {320, 240, 16},
                {640, 480, 8}, {640, 480, 16},
                {1280, 960, 8}, {1280, 960, 16},
                {800, 600, 8}, {800, 600, 16}
            };
            LOG_INFO << "[DDrawInternal] EnumDisplayModes: limitDisplayModes is active. Overriding modes list to 4 standard game-supported modes." << std::endl;
        }
    }

    if (User32::GetInstance() && User32::GetInstance()->GetGameSettings().reject24BitModes) {
        modes.erase(std::remove_if(modes.begin(), modes.end(),
                                   [](const Mode& m) { return m.bpp == 24; }),
                    modes.end());
    }

    // Real Windows always enumerates the current display mode. Games such as
    // 3D Tetri Madness look up the GetDisplayMode result in the enumerated
    // list and refuse to start when it is missing.
    {
        InternalSurfaceDesc cur{};
        GetDisplayMode(cur);
        const Mode curMode = { cur.dwWidth, cur.dwHeight, cur.ddpfPixelFormat.dwRGBBitCount };
        const bool listed = std::any_of(modes.begin(), modes.end(), [&](const Mode& m) {
            return m.w == curMode.w && m.h == curMode.h && m.bpp == curMode.bpp;
        });
        if (!listed && curMode.w && curMode.h && curMode.bpp) {
            modes.push_back(curMode);
            LOG_INFO << "[DDrawInternal] EnumDisplayModes: appended current mode "
                     << curMode.w << "x" << curMode.h << "@" << curMode.bpp << "bpp" << std::endl;
        }
    }

    // Common refresh rates: CRT-standard
    static const uint32_t s_refreshRates[] = { 56, 60, 70, 72, 75, 85, 100, 120 };
    static const int s_refreshRateCount = 8;
    uint32_t defaultRefresh = 60;

    // Allocate guest memory for the description passed to the callback
    uint32_t descSize = (version >= 4) ? 124 : 108;
    uint32_t tmpGuestDesc = ::guest::alloc(descSize);

    for (const auto& m : modes) {
        // Apply filter: skip modes that don't match
        if (filter.hasW && m.w != filter.w) continue;
        if (filter.hasH && m.h != filter.h) continue;
        if (filter.hasBpp && m.bpp != filter.bpp) continue;

        // 15-bit and 16-bit share the same storage; when filtering by bpp 15,
        // also include 16 (common game behavior), and vice-versa
        if (filter.hasBpp && (filter.bpp == 15 || filter.bpp == 16)) {
            if (m.bpp != 15 && m.bpp != 16) continue;
        }

        // Determine which refresh rates to enumerate for this mode
        if (!withRefreshRates && filter.hasRefreshRate) {
            bool supportedRate = false;
            for (int ri = 0; ri < s_refreshRateCount; ++ri) {
                if (s_refreshRates[ri] == filter.refreshRate) { supportedRate = true; break; }
            }
            if (!supportedRate) continue;
        }
        uint32_t numRates = withRefreshRates ? s_refreshRateCount : 1;

        for (uint32_t ri = 0; ri < numRates; ri++) {
            uint32_t refRate = withRefreshRates ? s_refreshRates[ri] : 0;
            if (withRefreshRates && filter.hasRefreshRate && refRate != filter.refreshRate) continue;

            InternalSurfaceDesc desc{};
            std::memset(&desc, 0, sizeof(desc));
            desc.dwSize = descSize;
            // Legacy apps expect mode-enum descriptors without DDSD_CAPS set.
            desc.dwFlags = 0x0004100E; // HEIGHT | WIDTH | PITCH | PIXELFORMAT | REFRESHRATE
            desc.dwWidth = m.w;
            desc.dwHeight = m.h;
            // DWORD-align pitch like Wine/MSDN spec
            int32_t rawPitch = (int32_t)(m.w * BytesPerPixelForBpp(m.bpp));
            desc.lPitch = (rawPitch + 3) & ~3;
            desc.dwRefreshRate = refRate;
            desc.ddsCaps = 0x00000200 | 0x00004000; // DDSCAPS_PRIMARYSURFACE | DDSCAPS_VIDEOMEMORY

            desc.ddpfPixelFormat.dwSize = 32;
            if (m.bpp == 8) {
                desc.ddpfPixelFormat.dwFlags = 0x20 | 0x40; // DDPF_PALETTEINDEXED8 | DDPF_RGB
            } else {
                desc.ddpfPixelFormat.dwFlags = 0x40; // DDPF_RGB
            }
            desc.ddpfPixelFormat.dwRGBBitCount = m.bpp;
            if (m.bpp == 15) {
                desc.ddpfPixelFormat.dwRBitMask = 0x7C00;
                desc.ddpfPixelFormat.dwGBitMask = 0x03E0;
                desc.ddpfPixelFormat.dwBBitMask = 0x001F;
            } else if (m.bpp == 16) {
                desc.ddpfPixelFormat.dwRBitMask = 0xF800;
                desc.ddpfPixelFormat.dwGBitMask = 0x07E0;
                desc.ddpfPixelFormat.dwBBitMask = 0x001F;
            } else if (m.bpp == 24) {
                desc.ddpfPixelFormat.dwRBitMask = 0xFF0000;
                desc.ddpfPixelFormat.dwGBitMask = 0x00FF00;
                desc.ddpfPixelFormat.dwBBitMask = 0x0000FF;
            } else if (m.bpp == 32) {
                desc.ddpfPixelFormat.dwRBitMask = 0x00FF0000;
                desc.ddpfPixelFormat.dwGBitMask = 0x0000FF00;
                desc.ddpfPixelFormat.dwBBitMask = 0x000000FF;
            }

            DDrawSurfaceInternal::WriteSurfaceDescToGuest(tmpGuestDesc, desc, version);

            LOG_INFO << "[DDrawInternal] EnumDisplayModes calling callback: "
                      << m.w << "x" << m.h << "@" << m.bpp << "bpp, pitch=" << desc.lPitch
                      << ", refresh=" << desc.dwRefreshRate << ", callback=0x" << std::hex << lpCallback << std::dec << std::endl;

            std::vector<uint32_t> args = { tmpGuestDesc, lpContext };
            uint32_t ret = s_engine->InvokeGuest(lpCallback, args);

            LOG_INFO << "[DDrawInternal] EnumDisplayModes callback returned: " << ret << std::endl;

            if (ret == 0) { // DDENUMRET_CANCEL
                LOG_INFO << "[DDrawInternal] EnumDisplayModes cancelled by callback" << std::endl;
                return 0;
            }
        }
    }

    LOG_INFO << "[DDrawInternal] EnumDisplayModes complete" << std::endl;
    return 0; // DD_OK
}

} // namespace DDraw
