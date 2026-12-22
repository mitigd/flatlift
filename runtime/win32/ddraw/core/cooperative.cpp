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
#include <SDL3/SDL.h>
#include "ddraw_errors.h"

namespace DDraw {

// Cooperative level constants matching DDSCL_* from ddraw.h
constexpr uint32_t DDSCL_FULLSCREEN       = 0x00000001;
constexpr uint32_t DDSCL_ALLOWREBOOT      = 0x00000002;
constexpr uint32_t DDSCL_NOWINDOWCHANGES  = 0x00000004;
constexpr uint32_t DDSCL_NORMAL           = 0x00000008;
constexpr uint32_t DDSCL_EXCLUSIVE        = 0x00000010;
constexpr uint32_t DDSCL_ALLOWMODEX       = 0x00000040;
constexpr uint32_t DDSCL_SETFOCUSWINDOW   = 0x00000080;
constexpr uint32_t DDSCL_SETDEVICEWINDOW  = 0x00000100;
constexpr uint32_t DDSCL_CREATEDEVICEWINDOW = 0x00000200;
constexpr uint32_t DDSCL_MULTITHREADED    = 0x00000400;
constexpr uint32_t DDSCL_FPUSETUP         = 0x00000800;
constexpr uint32_t DDSCL_FPUPRESERVE      = 0x00001000;

// All valid DDSCL_* flags combined for validation
constexpr uint32_t DDSCL_VALID_FLAGS = DDSCL_FULLSCREEN | DDSCL_ALLOWREBOOT | DDSCL_NOWINDOWCHANGES |
    DDSCL_NORMAL | DDSCL_EXCLUSIVE | DDSCL_ALLOWMODEX | DDSCL_SETFOCUSWINDOW |
    DDSCL_SETDEVICEWINDOW | DDSCL_CREATEDEVICEWINDOW | DDSCL_MULTITHREADED |
    DDSCL_FPUSETUP | DDSCL_FPUPRESERVE;

namespace {
std::map<uint32_t, uint32_t> s_coopByDDraw;
// The DirectDraw object (root) that holds exclusive mode, or 0.
uint32_t s_exclusiveDDraw = 0;
}

namespace { int t_coopDDVersion = 7; } // the calling interface's IDirectDraw version

int DDrawInternal::SetCooperativeLevelFor(uint32_t ddraw, uint32_t hWnd, uint32_t dwFlags, int ddVersion) {
    // An object already in exclusive mode has its window: setting a focus
    // window then fails (Windows; ddraw refcount.c, test_coop_level_*).
    if ((dwFlags & DDSCL_SETFOCUSWINDOW) && !(dwFlags & DDSCL_CREATEDEVICEWINDOW) &&
        !(dwFlags & ~(DDSCL_SETFOCUSWINDOW | DDSCL_MULTITHREADED | DDSCL_FPUSETUP | DDSCL_FPUPRESERVE | DDSCL_NOWINDOWCHANGES))) {
        const int64_t level = CooperativeLevelOf(ddraw);
        if (level >= 0 && (level & DDSCL_EXCLUSIVE)) return DDERR_HWNDALREADYSET;
    }
    const uint32_t root = ddraw ? DirectDrawRoot(ddraw) : 0;
    // While another object holds exclusive mode, a non-exclusive level on this one
    // leaves the display, focus and the owner's surfaces alone: it is just recorded.
    // (A renderer DLL creating its own object for DDSCL_NORMAL while the game is in
    // exclusive fullscreen otherwise lost every surface of the game's object.)
    if (root && !(dwFlags & DDSCL_EXCLUSIVE)) {
        std::lock_guard<std::recursive_mutex> lock(s_mutex);
        if (s_exclusiveDDraw && s_exclusiveDDraw != root) {
            LOG_INFO << "[DDrawInternal] SetCooperativeLevel object=0x" << std::hex << root
                     << " flags=0x" << dwFlags << ": exclusive mode held by object 0x" << s_exclusiveDDraw
                     << std::dec << "; recorded only" << std::endl;
            s_coopByDDraw[root] = dwFlags;
            return 0;
        }
    }
    t_coopDDVersion = ddVersion;
    const int res = SetCooperativeLevel(hWnd, dwFlags);
    t_coopDDVersion = 7;
    if (res == 0 && root) {
        std::lock_guard<std::recursive_mutex> lock(s_mutex);
        s_coopByDDraw[root] = dwFlags;
        if (dwFlags & DDSCL_EXCLUSIVE) s_exclusiveDDraw = root;
        else if (s_exclusiveDDraw == root) s_exclusiveDDraw = 0;
    }
    return res;
}

void DDrawInternal::ForgetCooperativeLevel(uint32_t ddraw) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    const uint32_t root = DirectDrawRoot(ddraw);
    s_coopByDDraw.erase(root);
    if (s_exclusiveDDraw == root) s_exclusiveDDraw = 0;
}

int64_t DDrawInternal::CooperativeLevelOf(uint32_t ddraw) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    auto it = s_coopByDDraw.find(DirectDrawRoot(ddraw));
    return it == s_coopByDDraw.end() ? -1 : (int64_t)it->second;
}

int DDrawInternal::SetCooperativeLevel(uint32_t hWnd, uint32_t dwFlags) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    LOG_INFO << "[DDrawInternal] SetCooperativeLevel hwnd=0x" << std::hex << hWnd << " flags=0x" << dwFlags << std::dec << std::endl;

    // --- Parameter Validation ---

    // 1. If hwnd is non-zero, it must be a valid window
    if (hWnd != 0 && !User32::IsWindow((void*)(uintptr_t)hWnd)) {
        LOG_INFO << "[DDrawInternal] SetCooperativeLevel FAILED: invalid hwnd" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // 2. Zero or unknown flags are invalid
    if (dwFlags == 0 || (dwFlags & ~DDSCL_VALID_FLAGS)) {
        LOG_INFO << "[DDrawInternal] SetCooperativeLevel FAILED: invalid flags" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // 3. Must specify one of NORMAL, EXCLUSIVE, or SETFOCUSWINDOW
    bool hasNormal = (dwFlags & DDSCL_NORMAL) != 0;
    bool hasExclusive = (dwFlags & DDSCL_EXCLUSIVE) != 0;
    bool hasSetFocusWindow = (dwFlags & DDSCL_SETFOCUSWINDOW) != 0;
    if (!hasNormal && !hasExclusive && !hasSetFocusWindow) {
        LOG_INFO << "[DDrawInternal] SetCooperativeLevel FAILED: must specify NORMAL, EXCLUSIVE, or SETFOCUSWINDOW" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // 4. DDSCL_SETFOCUSWINDOW (without DDSCL_CREATEDEVICEWINDOW) is incompatible with most flags
    if (hasSetFocusWindow && !(dwFlags & DDSCL_CREATEDEVICEWINDOW)) {
        constexpr uint32_t DDSCL_INCOMPATIBLE_WITH_SETFOCUS = DDSCL_MULTITHREADED
            | DDSCL_FPUSETUP | DDSCL_FPUPRESERVE | DDSCL_ALLOWREBOOT
            | DDSCL_ALLOWMODEX | DDSCL_SETDEVICEWINDOW | DDSCL_NORMAL
            | DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN;
        if (dwFlags & DDSCL_INCOMPATIBLE_WITH_SETFOCUS) {
            LOG_INFO << "[DDrawInternal] SetCooperativeLevel FAILED: SETFOCUSWINDOW incompatible flags" << std::endl;
            return DDERR_INVALIDPARAMS;
        }
    }

    // 5. DDSCL_CREATEDEVICEWINDOW requires DDSCL_EXCLUSIVE
    if ((dwFlags & DDSCL_CREATEDEVICEWINDOW) && !hasExclusive) {
        LOG_INFO << "[DDrawInternal] SetCooperativeLevel FAILED: CREATEDEVICEWINDOW requires EXCLUSIVE" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // 6. EXCLUSIVE requires FULLSCREEN
    if (hasExclusive && !(dwFlags & DDSCL_FULLSCREEN)) {
        LOG_INFO << "[DDrawInternal] SetCooperativeLevel FAILED: EXCLUSIVE requires FULLSCREEN" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // 7. ALLOWMODEX requires FULLSCREEN
    if ((dwFlags & DDSCL_ALLOWMODEX) && !(dwFlags & DDSCL_FULLSCREEN)) {
        LOG_INFO << "[DDrawInternal] SetCooperativeLevel FAILED: ALLOWMODEX requires FULLSCREEN" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // 8. NORMAL can coexist with FULLSCREEN (and with FULLSCREEN | EXCLUSIVE),
    // while NORMAL | EXCLUSIVE without FULLSCREEN is rejected by check 6 above.

    // 9. FPUSETUP and FPUPRESERVE are mutually exclusive
    if ((dwFlags & DDSCL_FPUSETUP) && (dwFlags & DDSCL_FPUPRESERVE)) {
        LOG_INFO << "[DDrawInternal] SetCooperativeLevel FAILED: FPUSETUP and FPUPRESERVE are mutually exclusive" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // 10. Exclusive mode requires a valid non-NULL hwnd
    if (hasExclusive && hWnd == 0) {
        LOG_INFO << "[DDrawInternal] SetCooperativeLevel FAILED: EXCLUSIVE mode requires non-NULL hwnd" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // 11. Exclusive mode hwnd must not be a child window
    if (hasExclusive && hWnd != 0) {
        // Check window style for WS_CHILD (0x40000000)
        uint32_t style = (uint32_t)User32::GetWindowLongA((void*)(uintptr_t)hWnd, -16); // GWL_STYLE
        if (style & 0x40000000) {
            LOG_INFO << "[DDrawInternal] SetCooperativeLevel FAILED: EXCLUSIVE mode hwnd cannot be a child window" << std::endl;
            return DDERR_INVALIDPARAMS;
        }
    }

    // --- State Update ---

    g_coopCalled = true;
    
    bool exclusive = hasExclusive;
    bool fullscreen = (dwFlags & DDSCL_FULLSCREEN) != 0 || exclusive;
    
    const uint32_t prevHwnd = s_hwnd;
    const uint32_t prevFlags = g_lastCoopFlags;
    const bool prevFullscreen = g_lastCoopFullscreen;
    s_hwnd = hWnd;
    DDraw::s_ddrawHwnd = hWnd;
    DDraw::RetireFallbackDirectDrawWindow(hWnd);
    const bool coopChanged = (hWnd != prevHwnd) || (dwFlags != prevFlags) || (fullscreen != prevFullscreen);
    const bool needsActivation = exclusive && hWnd != 0 &&
        (coopChanged || User32::GetFocusedWindow() != hWnd);

    if (needsActivation) {
        User32::SetActiveWindow((void*)(uintptr_t)hWnd);
        User32::SetFocus((void*)(uintptr_t)hWnd);
        User32::PushMessage(hWnd, 0x001C, 1, 0);
        LOG_INFO << "[DDrawInternal] Activated hwnd=0x" << std::hex << hWnd
                 << " focus=0x" << User32::GetFocusedWindow()
                 << " capture=0x" << User32::GetCaptureWindow()
                 << std::dec << std::endl;
    } else if (hWnd != 0) {
        LOG_INFO << "[DDrawInternal] Activation unchanged for hwnd=0x" << std::hex << hWnd
                 << " flags=0x" << dwFlags << std::dec << std::endl;
    }
    // The foreground exclusive window becomes topmost unless the caller asked
    // for no window changes (ddraw test_window_style); leaving exclusive mode
    // keeps WS_EX_TOPMOST. A window the game shows afterwards opens beneath it.
    if (exclusive && hWnd != 0 && !(dwFlags & DDSCL_NOWINDOWCHANGES) && User32::s_desktop) {
        if (VirtualWindow* win = User32::s_desktop->GetWindow(hWnd)) {
            if (!(win->extStyle & 0x00000008u /* WS_EX_TOPMOST */))
                User32::s_desktop->SetWindowZOrder(hWnd, 0xFFFFFFFFu /* HWND_TOPMOST */);
        }
    }

    if (fullscreen) {
        if (hWnd != 0) {
            DDraw::SetDesktopFullscreen(hWnd, true);
            
            // Push WM_SIZE to notify the guest window of the fullscreen dimension.
            // Only when something changed, as Windows only sends it on a real
            // resize: King's Quest 8 rebuilds its D3D device on WM_SIZE and
            // calls SetCooperativeLevel again from that rebuild.
            static int s_sizedW = 0, s_sizedH = 0;
            int w = DDraw::s_ddrawWidth > 0 ? (int)DDraw::s_ddrawWidth : DDraw::Host::GetInitialScreenWidth();
            int h = DDraw::s_ddrawHeight > 0 ? (int)DDraw::s_ddrawHeight : DDraw::Host::GetInitialScreenHeight();
            if (w <= 0) w = 640;
            if (h <= 0) h = 480;
            if (coopChanged || w != s_sizedW || h != s_sizedH) {
                User32::PushMessage(hWnd, 0x0005, 0, w | (h << 16)); // WM_SIZE (SIZE_RESTORED = 0)
                s_sizedW = w;
                s_sizedH = h;
            }
        }
        const bool needsCapture = hWnd != 0 &&
            (coopChanged || User32::GetCaptureWindow() != hWnd);
        if (needsCapture) {
            User32::SetCapture((void*)(uintptr_t)hWnd);
            int clipW = DDraw::s_ddrawWidth > 0 ? (int)DDraw::s_ddrawWidth : DDraw::Host::GetInitialScreenWidth();
            int clipH = DDraw::s_ddrawHeight > 0 ? (int)DDraw::s_ddrawHeight : DDraw::Host::GetInitialScreenHeight();
            if (clipW <= 0) clipW = 640;
            if (clipH <= 0) clipH = 480;
            struct Rect32 { int32_t left, top, right, bottom; } clip = { 0, 0, clipW, clipH };
            User32::ClipCursor(&clip);
            LOG_INFO << "[DDrawInternal] Fullscreen capture/clip hwnd=0x" << std::hex << hWnd
                     << " focus=0x" << User32::GetFocusedWindow()
                     << " capture=0x" << User32::GetCaptureWindow()
                     << std::dec << " clip=" << clipW << "x" << clipH << std::endl;
        } else if (hWnd != 0) {
            LOG_INFO << "[DDrawInternal] Fullscreen capture unchanged hwnd=0x" << std::hex << hWnd
                     << " flags=0x" << dwFlags << std::dec << std::endl;
        }
    } else {
        if (prevFullscreen || User32::GetCaptureWindow() != 0) {
            User32::ClipCursor(nullptr);
            User32::ReleaseCapture();
        }
        // Leaving exclusive mode ends the exclusive display mode, as DirectDraw does
        // (3DMark returns to its MFC window without RestoreDisplayMode; the 1024x768
        // test mode stayed and the desktop window's clicks mapped through it).
        // Only when the exclusive window is given up: Doom95 on an 8-bit desktop
        // goes FULLSCREEN then NORMAL on the same hwnd and keeps the host screen.
        if (prevFullscreen && hWnd != prevHwnd) {
            if (prevHwnd != 0) DDraw::SetDesktopFullscreen(prevHwnd, false);
            DDrawInternal::RestoreDisplayMode();
        }
    }
    g_ddrawDetached = (hWnd == 0) && (prevFullscreen || g_ddrawDetached);

    // Entering exclusive mode (not repeating it on the same window) loses every
    // video memory surface (test_lost_device); leaving it doesn't.
    // From IDirectDraw2 on, leaving exclusive mode for plain DDSCL_NORMAL loses
    // them too; NORMAL|FULLSCREEN keeps them, and IDirectDraw never loses them here.
    const bool wasExclusiveHere = g_exclusiveOwner == hWnd && hWnd != 0 && (prevFlags & DDSCL_EXCLUSIVE);
    const bool wasExclusive = g_exclusiveOwner != 0 && (prevFlags & DDSCL_EXCLUSIVE);
    if ((hasExclusive && !wasExclusiveHere) ||
        (!hasExclusive && wasExclusive && !(dwFlags & DDSCL_FULLSCREEN) && t_coopDDVersion >= 2))
        DDrawSurfaceInternal::MarkAllVideoSurfacesLost();

    // --- Exclusive mode ownership ---
    // Only one hwnd can own exclusive mode at a time. Release previous.
    if (hasExclusive && g_exclusiveOwner != 0 && g_exclusiveOwner != hWnd) {
        LOG_INFO << "[DDrawInternal] SetCooperativeLevel: releasing exclusive from hwnd=0x"
                  << std::hex << g_exclusiveOwner << " for hwnd=0x" << hWnd << std::dec << std::endl;
    }
    if (hasExclusive) {
        g_exclusiveOwner = hWnd;
    } else if (g_exclusiveOwner == hWnd || prevFullscreen) {
        g_exclusiveOwner = 0;
    }
    g_exclusiveAppInactive = false; // the window was just activated, or there is none

    g_lastCoopHwnd = hWnd;
    g_lastCoopFlags = dwFlags;
    g_lastCoopFullscreen = fullscreen;
    
    return 0; // DD_OK
}

} // namespace DDraw
