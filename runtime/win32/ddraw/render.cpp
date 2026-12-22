#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include <iostream>
#include "../user32/wm/Common/IpcPerf.h"
#include <iomanip>
#include <vector>
#include <string>
#include <cstdint>
#include <type_traits>
#include <mutex>
#include <cstring>
#include <chrono>
#include <fstream>
#include <SDL3/SDL.h>

#include "boundary.hpp"
#include "diagnostics/log.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "d3d_internal.h"
#include "../../presentation/VulkanPresenter.h"
#include "vulkan/VulkanBridge.h"
#include "presentation_viewport.h"
#include "cursor_composite.h"

// SDL picks its own driver (opengl/vulkan/opengles2/software on Linux).
static const char* SdlRendererName() {
    Desktop* desktop = User32::GetDesktop();
    SDL_Renderer* renderer = desktop ? desktop->GetRenderer() : nullptr;
    if (const char* name = renderer ? SDL_GetRendererName(renderer) : nullptr) return name;
    return "renderer not created yet";
}

namespace {

constexpr uint32_t kDDPCAPS_8BIT = 0x00000004;
constexpr uint32_t kDDPCAPS_ALLOW256 = 0x00000040;

uint8_t ResolvePaletteIndex(const DDraw::InternalPalette& palette, uint8_t surfaceIndex) {
    if ((palette.dwFlags & kDDPCAPS_8BIT) != 0 && surfaceIndex < 236) {
        bool forceWin9x = (User32::GetInstance() && User32::GetInstance()->GetGameSettings().forceWin9xLogicalPalette);
        if (forceWin9x) {
            return (uint8_t)(surfaceIndex + 10);
        }
    }
    // Per-title pixel index remap: subtract given offset from surface index.
    // Used when a game writes pixel data relative to a DOS palette that
    // doesn't match the Win32 palette entry layout.
    if (User32::GetInstance()) {
        const auto& gs = User32::GetInstance()->GetGameSettings();
        int shift = gs.paletteIndexShift;
        if (gs.paletteIndexShiftNon256Only && (palette.dwFlags & kDDPCAPS_ALLOW256) != 0) shift = 0;
        if (shift != 0) {
            int si = (int)surfaceIndex - shift;
            if (si < 0) si = 0;
            if (si > 255) si = 255;
            return (uint8_t)si;
        }
    }
    return surfaceIndex;
}

bool IsZeroPalette(const DDraw::InternalPalette& palette) {
    for (const auto& e : palette.entries) {
        if (e.peRed != 0 || e.peGreen != 0 || e.peBlue != 0) {
            return false;
        }
    }
    return true;
}

// Precomputed lookup tables for 5-bit and 6-bit channel expansion.
// expand5[i] = (i << 3) | (i >> 2)   — spreads 5 bits to 8 bits
// expand6[i] = (i << 2) | (i >> 4)   — spreads 6 bits to 8 bits
static uint8_t s_expand5[32];
static uint8_t s_expand6[64];
static bool s_expandTablesReady = false;

static void InitExpandTables() {
    if (s_expandTablesReady) return;
    for (int i = 0; i < 32; i++) {
        s_expand5[i] = (uint8_t)((i << 3) | (i >> 2));
    }
    for (int i = 0; i < 64; i++) {
        s_expand6[i] = (uint8_t)((i << 2) | (i >> 4));
    }
    s_expandTablesReady = true;
}

struct ChannelInfo {
    uint32_t mask;
    uint32_t shift;
    uint32_t maxValue;
};

static inline ChannelInfo GetChannelInfo(uint32_t mask) {
    ChannelInfo ci = {mask, 0, 0};
    if (mask == 0) return ci;
    // Count trailing zeros — single instruction on modern CPUs
    ci.shift = (uint32_t)__builtin_ctz(mask);
    ci.maxValue = mask >> ci.shift;
    return ci;
}

static inline uint8_t ExpandMaskedChannelFast(uint16_t pixel, const ChannelInfo& ci) {
    if (!ci.mask || !ci.maxValue) return 0;
    uint32_t value = (pixel & ci.mask) >> ci.shift;
    return (uint8_t)((value * 255u) / ci.maxValue);
}

uint8_t ExpandMaskedChannel(uint16_t pixel, uint32_t mask) {
    if (mask == 0) return 0;
    ChannelInfo ci = GetChannelInfo(mask);
    return ExpandMaskedChannelFast(pixel, ci);
}
}

using User32::s_window;

void DDraw::InitializeDirectDrawRendering(int width, int height, int bpp) {
    LOG_INFO << "[DDraw] Initializing DirectDraw rendering " << width << "x" << height 
              << "@" << bpp << " for HWPX=0x" << std::hex << (uint32_t)s_ddrawHwnd << std::dec << std::endl;
    
    s_ddrawWidth = width;
    s_ddrawHeight = height;
    User32::display_mode().bpp = bpp > 0 ? bpp : User32::display_mode().bpp;
    User32::display_mode().width = width;
    User32::display_mode().height = height;

    // --- DDraw backend selection ---
    // Both SDL and Vulkan paths are GPU-accelerated.
    // SDL  → pixels pushed through Desktop::SetFramebuffer, SDL manages D3D11
    // Vulkan → pixels pushed through VulkanPresenter, our own blit+present
    //
    // Priority:
    //   1. GameDB `forceSDLDdraw=true` → force SDL
    //   2. Windowed DDraw → SDL
    //   3. Otherwise try the Vulkan presenter, fall back to SDL
    // Either way the SDL-drawn desktop is presented through Vulkan
    // (s_vkDesktopPresent), so choosing SDL here only means the game's
    // pixels are composited into the desktop first.

    bool forceSDL = false;

    // Game database override: some titles have issues with Vulkan
    if (!forceSDL) {
        User32::Host* host = GetInstance();
        if (host && host->GetGameSettings().forceSDLDdraw) {
            forceSDL = true;
            LOG_INFO << "[DDraw] Game database forces SDL backend" << std::endl;
        }
    }

    // Windowed DDraw (DDSCL_NORMAL): force SDL backend since Vulkan renders
    // directly to the full swapchain and bypasses the virtual window system
    // (no title bar, borders, taskbar, or window chrome visible).
    if (!forceSDL) {
        if (DDraw::g_coopCalled && !DDraw::g_lastCoopFullscreen) {
            forceSDL = true;
            LOG_INFO << "[DDraw] Windowed DDraw (DDSCL_NORMAL), forcing SDL backend (Vulkan bypasses virtual window chrome)" << std::endl;
        }
    }

    // Left exclusive mode for no window (3DMark going back to its MFC dialog,
    // SetCooperativeLevel(NULL, NORMAL) -> RestoreDisplayMode): nothing is left
    // for Vulkan to present, so the desktop and its GDI windows must be drawn.
    if (!forceSDL && s_ddrawHwnd == 0 && DDraw::g_coopCalled) {
        forceSDL = true;
        LOG_INFO << "[DDraw] No DDraw window, desktop takes over presentation" << std::endl;
    }

    // When user explicitly chose SDL, game DB, or windowed mode forces it
    if (forceSDL) {
        s_ddrawBackend = RenderBackend::SDL_Renderer_2D;
        // The desktop is still presented through Vulkan: keep the presenter.
        if (!s_vkDesktopPresent) g_vulkanPresenter.Shutdown();
        LOG_INFO << "[DDraw] Backend: SDL renderer (" << SdlRendererName() << ")" << std::endl;
        goto done;
    }

    // Try Vulkan presenter
    if (s_window) {
        auto& bridge = VulkanBridge::Get();
        bridge.SetWindow(s_window);
        bool vkOk = bridge.InitVulkan() && g_vulkanPresenter.Initialize(s_window, (uint32_t)width, (uint32_t)height,
            {bridge.GetInstance(), bridge.GetPhysicalDevice(), bridge.GetDevice(),
             bridge.GetGraphicsQueue(), bridge.GetGraphicsQueueFamilyIndex()});
        if (vkOk) {
            s_ddrawBackend = RenderBackend::Native_Vulkan_2D;
            LOG_INFO << "[DDraw] Backend: Native Vulkan" << std::endl;
            goto done;
        }
        LOG_INFO << "[DDraw] Vulkan unavailable, falling back to SDL" << std::endl;
    }

    // Fallback: SDL renderer
    s_ddrawBackend = RenderBackend::SDL_Renderer_2D;
    LOG_INFO << "[DDraw] Backend: SDL renderer (" << SdlRendererName() << ")" << std::endl;

done:

    if (s_desktop) {
        s_desktop->SetResolution(width, height);
        // As ChangeDisplaySettings does: a popup covering the new mode is shown
        // fullscreen. Half-Life plays its intro AVI in a 640x480 popup at (0,0).
        s_desktop->SetGuestDisplayMode(width, height);
        if (s_ddrawHwnd != 0) {
            s_desktop->UpdateFullscreenWindowSize(s_ddrawHwnd, width, height);
        }
    }
    RequestDisplayModeResize(width, height);
    LOG_INFO << "[DDraw] DirectDraw initialized. Applied mode " << width << "x" << height
             << "@" << User32::display_mode().bpp << std::endl;
}

void DDraw::ShutdownDirectDrawRendering() {
    DDraw::DDrawInternal::StopDeferredPresentThread();
    g_vulkanPresenter.Shutdown();
    s_ddrawBackend = RenderBackend::None;
    if (s_desktop) s_desktop->SetGuestDisplayMode(0, 0);
}

void DDraw::ReconfigureDeferredPresent() {
    User32::Host* host = GetInstance();
    if (!host) return;

    const auto& settings = host->GetGameSettings();
    if (settings.deferredPresent && !settings.deferredFlushOnFlipOnly) {
        DDraw::DDrawInternal::StartDeferredPresentThread();

        const uint32_t primaryAddr = DDraw::DDrawSurfaceInternal::GetPrimarySurface();
        if (DDraw::InternalSurface* primary =
                DDraw::DDrawSurfaceInternal::GetSurface(primaryAddr)) {
            primary->MarkDirty();
        }
        LOG_INFO << "[DDraw] Runtime deferred present: ON" << std::endl;
    } else {
        DDraw::DDrawInternal::StopDeferredPresentThread();
        LOG_INFO << "[DDraw] Runtime deferred present: OFF" << std::endl;
    }
}

bool DDraw::ShouldPresentDirectDrawNow(bool isFlipEvent) {
    User32::Host* host = User32::GetInstance();
    if (!host) return true;

    const auto& settings = host->GetGameSettings();
    if (!settings.deferredPresent) return true;

    // Optional mode: allow immediate present only for flip events.
    if (settings.deferredFlushOnFlipOnly && isFlipEvent) return true;

    return false;
}

bool DDraw::PresentDirectDrawPixels(uint32_t targetHwnd, const uint8_t* bgraPixels,
                                        uint32_t width, uint32_t height, uint32_t pitch,
                                        bool isUpdate) {
    if (!bgraPixels || width == 0 || height == 0) {
        static int badArgsLog = 0;
        if (badArgsLog++ < 6) {
            LOG_INFO << "[DDraw] PresentDirectDrawPixels rejected bad args pixels="
                     << (const void*)bgraPixels << " size=" << width << "x" << height
                     << " pitch=" << pitch << std::endl;
        }
        return false;
    }

    if (s_ddrawBackend == RenderBackend::Native_Vulkan_2D) {
        if (s_mainThreadId != 0 && (uint32_t)SDL_GetCurrentThreadID() != s_mainThreadId) {
            return true;
        }
        return g_vulkanPresenter.PresentBGRA(bgraPixels, width, height, pitch, isUpdate);
    }

    if (!s_desktop) {
        static int noDesktopLog = 0;
        if (noDesktopLog++ < 6) {
            LOG_INFO << "[DDraw] PresentDirectDrawPixels rejected: no desktop" << std::endl;
        }
        return false;
    }

    // When running as a remote/child process, SetFramebuffer sends pixel data
    // via IPC to the parent — no local SDL renderer needed.
    if (!s_desktop->IsRemote()) {
        SDL_Renderer* renderer = s_desktop->GetRenderer();
        if (!renderer) {
            static int noRendererLog = 0;
            if (noRendererLog++ < 6) {
                LOG_INFO << "[DDraw] PresentDirectDrawPixels rejected: no renderer hwnd=0x"
                         << std::hex << targetHwnd << std::dec << std::endl;
            }
            return false;
        }
    }

    // A windowed primary is the screen, including for Lock callers that recover
    // its base pointer from the returned rectangle pointer. Present the client's
    // screen rectangle. Host-only fullscreen retains its client-relative layout.
    if (targetHwnd != 0) {
        if (VirtualWindow* win = s_desktop->GetWindow(targetHwnd)) {
            if (win->parentHandle == 0 && (!win->fullscreen || win->hostFullscreenOverride)) {
                int clientW = 0, clientH = 0;
                s_desktop->GetGuestClientSize(*win, clientW, clientH);
                const auto nc = s_desktop->NonClientLayout(*win);
                const int srcX = win->hostFullscreenOverride ? 0 : win->rect.x + nc.client.left;
                const int srcY = win->hostFullscreenOverride ? 0 : win->rect.y + nc.client.top;
                if (clientW > 0 && clientH > 0 &&
                    (uint32_t)clientW <= width && (uint32_t)clientH <= height &&
                    ((uint32_t)clientW < width || (uint32_t)clientH < height || srcX || srcY)) {
                    thread_local std::vector<uint8_t> s_croppedClientPixels;
                    const size_t rowBytes = (size_t)clientW * 4;
                    s_croppedClientPixels.assign(rowBytes * (size_t)clientH, 0);
                    const uint32_t srcStride = pitch ? pitch : width * 4;
                    const int left = std::max(0, srcX);
                    const int right = std::min<int>(width, srcX + clientW);
                    for (int y = 0; y < clientH; ++y) {
                        const int sy = srcY + y;
                        if (sy < 0 || sy >= (int)height || left >= right) continue;
                        std::memcpy(s_croppedClientPixels.data() + (size_t)y * rowBytes + (size_t)(left - srcX) * 4,
                                    bgraPixels + (size_t)sy * srcStride + (size_t)left * 4,
                                    (size_t)(right - left) * 4);
                    }
                    bgraPixels = s_croppedClientPixels.data();
                    width = (uint32_t)clientW;
                    height = (uint32_t)clientH;
                    pitch = (uint32_t)rowBytes;
                }
            }
        }
    }

    static int presentLog = 0;
    if (presentLog++ < 12) {
        LOG_INFO << "[DDraw] PresentDirectDrawPixels hwnd=0x" << std::hex << targetHwnd
                 << std::dec << " size=" << width << "x" << height
                 << " pitch=" << pitch << std::endl;
    }
    // Inspect the actual client crop, rather than the head of the desktop-sized
    // primary. A black border there says nothing about a movie in its middle.
    s_desktop->SetFramebuffer(targetHwnd, s_desktop->GetRenderer(), bgraPixels, width, height);
    return true;
}

bool DDraw::VulkanDirectDrawPresenting() {
    if (s_ddrawBackend != RenderBackend::Native_Vulkan_2D) return false;
    auto& surfaces = DDraw::DDrawSurfaceInternal::GetSurfaces();
    if (surfaces.empty()) return false;
    // A primary from another display mode is stale: real hardware loses it on
    // SetDisplayMode. Half-Life keeps its 320x240 game surfaces while its Esc menu
    // switches to 640x480 and draws with GDI; presenting the old primary showed the
    // menu's corner zoomed 4x with no buttons. Let the desktop compositor present.
    const DDraw::InternalSurface* primary =
        DDraw::DDrawSurfaceInternal::GetSurface(DDraw::DDrawSurfaceInternal::GetPrimarySurface());
    if (!primary) return false;
    if (primary && s_ddrawWidth > 0 && s_ddrawHeight > 0 &&
        ((uint32_t)primary->width != (uint32_t)s_ddrawWidth ||
         (uint32_t)primary->height != (uint32_t)s_ddrawHeight))
        return false;
    // Games that only use DirectDraw to switch display mode and draw via GDI
    // (BitBlt to the window DC) never write to the primary surface. Let the
    // desktop compositor present until the primary surface is actually written.
    if (primary && !primary->everDirty.load(std::memory_order_acquire))
        return false;
    return true;
}

// The window of the clipper attached to the primary surface, if it is open.
uint32_t DDraw::PrimaryClipperHwnd() {
    const DDraw::InternalSurface* primary =
        DDraw::DDrawSurfaceInternal::GetSurface(DDraw::DDrawSurfaceInternal::GetPrimarySurface());
    if (!primary || !primary->clipperAddr || !s_desktop) return 0;
    const DDraw::InternalClipper* clipper = DDraw::DDrawInternal::GetClipper(primary->clipperAddr);
    if (!clipper || !clipper->hasHwnd || !clipper->hWnd) return 0;
    return s_desktop->IsWindowOpen(clipper->hWnd) ? clipper->hWnd : 0;
}

void DDraw::RenderDirectDrawFrame() {
    // Game-override present suppression: when presentOnPeekMessage or
    // presentOnGetMessage is active, only authorised callers (PeekMessageA /
    // GetMessageA) may proceed.  All other call sites (Blt, BltFast,
    // Lock/Unlock, Flip, GDI drawing, palette changes) hit this gate and
    // return early, preventing intermediate frame states from being shown.
    if (s_instance) {
        const auto& gs = s_instance->m_gameSettings;
        if ((gs.presentOnPeekMessage || gs.presentOnGetMessage) &&
            !s_presentAllowedByGameOverride &&
            !s_presentOverrideActive.load(std::memory_order_acquire)) {
            return;
        }
    }

    static int frameGateCount = 0;
    frameGateCount++;
    if ((frameGateCount % 60) == 1) {
        LOG_INFO << "[DDrawRender] RenderDirectDrawFrame passed gate #" << frameGateCount
                 << " allowed=" << s_presentAllowedByGameOverride << std::endl;
    }

    // DXVK presents D3D8/9 frames itself; the window's swapchain is its.
    if (s_ddrawBackend == RenderBackend::DXVK_Vulkan_3D) {
        return;
    }
    // No current-mode primary: the desktop compositor owns the screen (see
    // VulkanDirectDrawPresenting); a present here would flash the stale frame.
    if (s_ddrawBackend == RenderBackend::Native_Vulkan_2D && !VulkanDirectDrawPresenting()) {
        return;
    }
    if (s_ddrawBackend == RenderBackend::Native_Vulkan_2D &&
        s_mainThreadId != 0 &&
        (uint32_t)SDL_GetCurrentThreadID() != s_mainThreadId &&
        !s_presentAllowedByGameOverride) {
        return;
    }

    static int frameCount = 0;
    frameCount++;
    
    // Log on first call and every 60 frames thereafter
    if (frameCount == 1 || frameCount % 60 == 0) {
        LOG_INFO << "[DDrawRendering] RenderDirectDrawFrame frame=" << frameCount 
                  << " s_desktop=" << s_desktop << " s_ddrawHwnd=0x" << std::hex << s_ddrawHwnd
                  << " backend=" << (int)s_ddrawBackend
                  << " registry=" << DDraw::DDrawSurfaceInternal::GetSurfaceRegistryAddress()
                  << " surfaceCount=" << std::dec << DDraw::DDrawSurfaceInternal::GetSurfaces().size()
                  << std::endl;
    }
    
    if (!s_desktop) {
        LOG_INFO << "[DDrawRender] BAIL: no s_desktop" << std::endl;
        return;
    }

    if (s_ddrawBackend == RenderBackend::None && DDraw::DDrawSurfaceInternal::GetSurfaces().empty()) {
        LOG_INFO << "[DDrawRender] BAIL: no backend or surfaces" << std::endl;
        return;
    }

    if (s_ddrawHwnd == 0 && DDraw::g_ddrawDetached) return; // left exclusive mode for no window
    uint32_t targetHwnd = s_ddrawHwnd;
    // A windowed title names its window by the clipper on the primary (Gothic: cooperative
    // level for NULL, clipper on its game window, while Union's splash window is newer).
    // That is where Windows shows the primary, so the guesses below do not apply.
    const uint32_t clipperHwnd = PrimaryClipperHwnd();
    if (clipperHwnd) {
        if (clipperHwnd != s_ddrawHwnd) {
            LOG_INFO << "[DDrawRendering] Binding DDraw HWND to primary clipper window 0x" << std::hex
                     << clipperHwnd << " (was 0x" << s_ddrawHwnd << ")" << std::dec << std::endl;
            s_ddrawHwnd = clipperHwnd;
            RetireFallbackDirectDrawWindow(clipperHwnd);
        }
        targetHwnd = clipperHwnd;
    }
    uint32_t preferredHwnd = clipperHwnd ? 0 : ResolveTopLevelWindow(true);
    // A dialog the game owns through the DirectDraw window (Motocross Madness' "choose a
    // 3-D card" box while its main window is hidden) is not the game surface. Adopting it
    // made the primary cover the dialog; leave it to the desktop compositor instead.
    if (preferredHwnd != 0 && preferredHwnd != targetHwnd && targetHwnd != 0 && s_desktop) {
        if (auto* pw = s_desktop->GetWindow(preferredHwnd)) {
            if (pw->ownerHandle == targetHwnd && !pw->fullscreen) preferredHwnd = 0;
        }
    }
    if (preferredHwnd != 0 && preferredHwnd != targetHwnd) {
        LOG_INFO << "[DDrawRendering] Rebinding DDraw HWND from 0x" << std::hex << targetHwnd
                 << " to 0x" << preferredHwnd << std::dec << std::endl;
        s_ddrawHwnd = preferredHwnd;
        targetHwnd = preferredHwnd;
        RetireFallbackDirectDrawWindow(preferredHwnd);
    }

    // Lazy-binding fallback: if no HWND was provided via SetCooperativeLevel
    // and ResolveTopLevelWindow found nothing, create a fallback DirectDraw window.
    // Mirrors the same logic in PresentSnapshot (ddraw_internal.cpp).
    if (targetHwnd == 0) {
        preferredHwnd = EnsureDirectDrawWindow();
        if (preferredHwnd != 0) {
            LOG_INFO << "[DDrawRendering] Lazy-binding DDraw HWND to fallback 0x"
                     << std::hex << preferredHwnd << std::dec << std::endl;
            s_ddrawHwnd = preferredHwnd;
            targetHwnd = preferredHwnd;
        }
    }

    if (targetHwnd == 0 || !s_desktop->IsWindowOpen(targetHwnd)) {
        LOG_INFO << "[DDrawRender] BAIL: target HWND 0x" << std::hex << targetHwnd
                 << " not open" << std::dec << std::endl;
        return;
    }
    
    // Lock-free surface read: check `locked` flag atomically instead of
    // taking the DDraw mutex. Guest-thread Vulkan presents are suppressed,
    // so only the main thread submits Vulkan work now.
    // Find the primary surface from DDrawSurfaceInternal
    uint32_t primaryAddr = DDraw::DDrawSurfaceInternal::GetPrimarySurface();
    DDraw::InternalSurface* primary = DDraw::DDrawSurfaceInternal::GetSurface(primaryAddr);

    if (!primary) {
        auto& surfaces = DDraw::DDrawSurfaceInternal::GetSurfaces();
        for (auto& pair : surfaces) {
            if (pair.second.isPrimary && !pair.second.released) {
                primaryAddr = pair.first;
                primary = &pair.second;
                LOG_INFO << "[DDrawRendering] Recovered primary from surface map: 0x"
                         << std::hex << primaryAddr << std::dec << std::endl;
                break;
            }
        }
    }

    if (!primary) {
        uint32_t lastTouched = DDraw::DDrawSurfaceInternal::GetLastTouchedSurface();
        DDraw::InternalSurface* touched = DDraw::DDrawSurfaceInternal::GetSurface(lastTouched);
        if (touched && !touched->released && !touched->isBackBuffer) {
            primaryAddr = lastTouched;
            primary = touched;
            primary->isPrimary = true;
            LOG_INFO << "[DDrawRendering] Promoted last touched surface to primary: 0x"
                     << std::hex << primaryAddr << std::dec << std::endl;
        }
    }
    
    if (!primary) {
        LOG_INFO << "[DDrawRender] BAIL: no primary surface" << std::endl;
        return;
    }
    if (primary->width == 0 || primary->height == 0) {
        LOG_INFO << "[DDrawRender] BAIL: zero dimensions " << primary->width << "x" << primary->height << std::endl;
        return;
    }

    // Atomic check: skip if guest is currently writing to the surface (Lock held).
    if (primary->locked.load(std::memory_order_acquire)) {
        LOG_INFO << "[DDrawRender] BAIL: surface locked" << std::endl;
        return;
    }

    // Zero-copy: Get pointer directly from guest memory
    const uint8_t* src = DDraw::Host::GetEngine()->GetPointer(primary->guestBufferAddr);
    if (!src) {
        LOG_INFO << "[DDrawRender] BAIL: GetPointer null for guestBuf=0x"
                 << std::hex << primary->guestBufferAddr << std::dec << std::endl;
        return;
    }

    // Torn-frame detection: re-check locked flag.
    if (primary->locked.load(std::memory_order_acquire)) {
        LOG_INFO << "[DDrawRender] BAIL: surface locked (recheck)" << std::endl;
        return;
    }

    // Diagnostic: log raw pixel data on first primary frame and periodically.
    static bool loggedFirstPrimaryFrame = false;
    if (!loggedFirstPrimaryFrame || frameCount % 60 == 0) {
        loggedFirstPrimaryFrame = true;
        int nonZero = 0;
        size_t sampleSize = 1024;
        size_t totalPixels = (size_t)primary->width * primary->height * (primary->bpp / 8);
        size_t startOffset = totalPixels / 2;
        if (startOffset + sampleSize > totalPixels) startOffset = totalPixels > sampleSize ? totalPixels - sampleSize : 0;
        
        for (size_t i = 0; i < sampleSize; i++) {
            if (src[startOffset + i]) nonZero++;
        }

        char hexBuf[128];
        char* pBuf = hexBuf;
        for (int i = 0; i < 16; i++) pBuf += sprintf(pBuf, "%02X ", src[i]);

        LOG_INFO << "[DDrawRendering] Surface 0x" << std::hex << primary->guestBufferAddr
                  << std::dec << " bpp=" << primary->bpp << " " << primary->width << "x" << primary->height
                  << " center-sample: " << nonZero << "/" << sampleSize << " non-zero bytes"
                  << " head: " << hexBuf
                  << " paletteAddr=0x" << std::hex << primary->paletteAddr << std::dec << std::endl;
    }

    // Some legacy titles keep writing to the locked primary surface pointer
    // without issuing explicit blit/flip paths that toggle our dirty bit.
    // Treat dirty as a hint, not a hard gate.
    // Keep polling retained primary pointers and refreshing the host cursor,
    // but avoid uploading/presenting unchanged frames at the main-loop rate.
    // Explicit updates bypass the limit; this gate only runs on the main thread.
    if (s_ddrawBackend == RenderBackend::Native_Vulkan_2D &&
        s_mainThreadId != 0 && (uint32_t)SDL_GetCurrentThreadID() == s_mainThreadId) {
        static uint64_t lastRefreshUs = 0;
        static uint32_t lastPrimary = 0;
        const uint64_t nowUs = SDL_GetPerformanceCounter() * 1000000ULL / SDL_GetPerformanceFrequency();
        if (lastPrimary == primaryAddr && !primary->isDirty.load(std::memory_order_acquire) &&
            nowUs >= lastRefreshUs && nowUs - lastRefreshUs < 8333) return;
        lastRefreshUs = nowUs;
        lastPrimary = primaryAddr;
    }
    bool wasDirty = primary->isDirty.exchange(false);
    if (wasDirty && g_nativeFramePresentedCallback && s_ddrawBackend != RenderBackend::Native_Vulkan_2D) {
        g_nativeFramePresentedCallback();
    }
    // --- GPU compute path (Vulkan backend, 8/16bpp) ---
    // Upload raw pixels + palette to GPU, let compute shader convert.
    // This avoids the expensive CPU-side loop for palette lookup / mask expansion.
    static bool s_loggedBackendOnce = false;
    if (!s_loggedBackendOnce) {
        s_loggedBackendOnce = true;
        LOG_INFO_ALWAYS << "[DDrawDiag] backend=" << (int)s_ddrawBackend << std::endl;
    }
    const bool scaleViewport = DDraw::HasPresentationViewport(
        primary->width, primary->height,
        primary->presentationViewportWidth, primary->presentationViewportHeight);
    // Vulkan presents independently of Desktop::RenderCursor. Compose a
    // requested system arrow here instead of bypassing it via a direct upload.
    const bool vulkanBackend = s_ddrawBackend == RenderBackend::Native_Vulkan_2D;
    const auto* customCursor = vulkanBackend ? DDraw::CurrentCustomCursor() : nullptr;
    const bool drawSystemCursor = vulkanBackend &&
        ((GetInstance() && GetInstance()->GetGameSettings().forceFullscreenCursorVisible) ||
         (IsCursorVisible() && (GetCurrentCursorHandle() == 1 || GetCurrentCursorHandle() == 0xE000)) ||
         customCursor);
    // A direct D3D flip left the frame on the GPU (the primary's guest memory is stale).
    if (s_ddrawBackend == RenderBackend::Native_Vulkan_2D && !scaleViewport && !drawSystemCursor &&
        DDraw::D3DInternal::PresentGpuFront(primaryAddr, wasDirty)) {
        return;
    }
    // The paths below read the primary's guest memory, which a direct flip left stale
    // (a drawn system cursor or a scaled viewport rules out presenting the GPU copy).
    DDraw::D3DInternal::MaterializeGpuFront(primaryAddr);
    if (s_ddrawBackend == RenderBackend::Native_Vulkan_2D &&
        (primary->bpp == 8 || primary->bpp == 16) && !scaleViewport && !drawSystemCursor) {
        // For 8bpp: build a resolved palette array (256 uint32, 0xAABBGGRR)
        // applying index shift + Win9x logical palette rules on CPU (only 256 entries).
        uint32_t resolvedPal[256];
        bool hasPalette = false;

        if (primary->bpp == 8) {
            DDraw::InternalPalette paletteObj;
            bool paletteFound = false;
            if (primary->paletteAddr) {
                paletteFound = DDraw::DDrawInternal::GetPalette(primary->paletteAddr, paletteObj);
            }
            uint32_t gdiPalette[256] = {};
            const bool hasGdiPalette = !paletteFound && Gdi32::s_lastRealizedPalette &&
                Gdi32::GetGdiPaletteEntries(Gdi32::s_lastRealizedPalette, gdiPalette, 256);
            if (!paletteFound && !hasGdiPalette) {
                paletteFound = DDraw::DDrawInternal::GetAnyPalette(paletteObj);
            }
            if (hasGdiPalette) {
                hasPalette = true;
                for (int i = 0; i < 256; ++i) resolvedPal[i] = gdiPalette[i] | 0xff000000u;
            }

            if (paletteFound && !IsZeroPalette(paletteObj)) {
                hasPalette = true;
                User32::Host* host = User32::GetInstance();
                bool forceWin9x = (host && host->GetGameSettings().forceWin9xLogicalPalette);
                int idxShift = host ? host->GetGameSettings().paletteIndexShift : 0;
                if (host && host->GetGameSettings().paletteIndexShiftNon256Only &&
                    (paletteObj.dwFlags & kDDPCAPS_ALLOW256) != 0)
                    idxShift = 0;

                for (int i = 0; i < 256; i++) {
                    uint32_t resolvedIdx = (uint32_t)i;
                    // Apply ResolvePaletteIndex logic
                    if ((paletteObj.dwFlags & kDDPCAPS_8BIT) != 0 && i < 236) {
                        if (forceWin9x) {
                            resolvedIdx = (uint32_t)(i + 10);
                        }
                    }
                    // Per-title pixel index remap
                    if (idxShift != 0) {
                        int si = (int)resolvedIdx - idxShift;
                        if (si < 0) si = 0;
                        if (si > 255) si = 255;
                        resolvedIdx = (uint32_t)si;
                    }

                    const auto& e = paletteObj.entries[resolvedIdx];
                    resolvedPal[i] = ((uint32_t)255 << 24) |  // A
                                      ((uint32_t)e.peBlue << 16) |  // B
                                      ((uint32_t)e.peGreen << 8) |  // G
                                      ((uint32_t)e.peRed);          // R
                }

                // Diag: log palette state every 2s (GPU path, unfiltered)
                static uint32_t s_lastGpuPalLog = 0;
                uint32_t diagNow = SDL_GetTicks();
                if (diagNow - s_lastGpuPalLog > 2000) {
                    s_lastGpuPalLog = diagNow;
                    uint8_t p0 = src[0], p10 = src[10], p100 = src[100];
                    LOG_INFO_ALWAYS << "[DDrawDiag] GPU bpp=8 pal=0x" << std::hex << primary->paletteAddr
                        << " flags=0x" << paletteObj.dwFlags << std::dec
                        << " pix[0]=" << (int)p0 << "->RGB=0x" << std::hex << resolvedPal[p0]
                        << " pix[10]=" << (int)p10 << "->RGB=0x" << resolvedPal[p10]
                        << " pix[100]=" << (int)p100 << "->RGB=0x" << resolvedPal[p100]
                        << " pal[0]=0x" << resolvedPal[0]
                        << " pal[10]=0x" << resolvedPal[10]
                        << " pal[20]=0x" << resolvedPal[20]
                        << " forceWin9x=" << forceWin9x
                        << " idxShift=" << idxShift << std::dec << std::endl;
                }
            }
        }

        if (g_vulkanPresenter.PresentRawSurface(
                src, hasPalette ? resolvedPal : nullptr,
                primary->width, primary->height,
                primary->pitch, primary->bpp,
                primary->rBitMask, primary->gBitMask, primary->bBitMask,
                hasPalette,
                wasDirty))
        {
            // GPU path succeeded — skip CPU conversion
            return;
        }
        // GPU path failed — fall through to CPU conversion
        LOG_INFO << "[DDrawRendering] GPU compute path failed, falling back to CPU" << std::endl;
    }

    if (primary->bpp == 32 && primary->pitch == (uint32_t)primary->width * 4 && !drawSystemCursor) {
        if (scaleViewport) {
            static std::vector<uint8_t> s_scaledViewportBuffer;
            DDraw::ScalePresentationViewport(src, primary->width, primary->height, primary->pitch,
                                      primary->presentationViewportWidth,
                                      primary->presentationViewportHeight,
                                      s_scaledViewportBuffer);
            PR::IpcPerf::FrameSite site("render.frame32_scaled");
            PresentDirectDrawPixels(targetHwnd, s_scaledViewportBuffer.data(),
                                    primary->width, primary->height,
                                    primary->width * 4, wasDirty);
        } else {
            PR::IpcPerf::FrameSite site("render.frame32");
            PresentDirectDrawPixels(targetHwnd, src, primary->width, primary->height,
                                    primary->pitch, wasDirty);
        }
        return;
    }

    // Convert to RGBA32 for Desktop::SetFramebuffer
    static std::vector<uint8_t> s_conversionBuffer;
    size_t neededSize = (size_t)primary->width * primary->height * 4;
    if (s_conversionBuffer.size() != neededSize) {
        s_conversionBuffer.resize(neededSize);
    }
    
    uint8_t* rgbaPixels = s_conversionBuffer.data();
    
    if (primary->bpp == 8) {
        // Find the palette for this surface
        DDraw::InternalPalette paletteObj;
        const uint8_t (*paletteEntries)[4] = nullptr;
        
        static uint32_t fallbackPalette[256];
        bool paletteFound = false;
        if (primary->paletteAddr) {
            if (DDraw::DDrawInternal::GetPalette(primary->paletteAddr, paletteObj)) {
                paletteFound = true;
                static uint32_t lastLoggedPal = 0;
                if (lastLoggedPal != primary->paletteAddr) {
                    LOG_INFO << "[DDrawRendering] Switched to palette 0x" << std::hex << primary->paletteAddr << std::dec << std::endl;
                    LOG_INFO << "[DDrawRendering]   Entry[0]: R=" << (int)paletteObj.entries[0].peRed 
                              << " G=" << (int)paletteObj.entries[0].peGreen 
                              << " B=" << (int)paletteObj.entries[0].peBlue << std::endl;
                    
                    // Also log entry 52 (0x34) which is commonly used for background in this game
                    LOG_INFO << "[DDrawRendering]   Entry[52]: R=" << (int)paletteObj.entries[52].peRed 
                              << " G=" << (int)paletteObj.entries[52].peGreen 
                              << " B=" << (int)paletteObj.entries[52].peBlue << std::endl;
                              
                    lastLoggedPal = primary->paletteAddr;
                }
            }
        }
        
        // Fallback: If no attached palette found, try to use ANY available palette
        if (!paletteFound && Gdi32::s_lastRealizedPalette &&
            Gdi32::GetGdiPaletteEntries(Gdi32::s_lastRealizedPalette, fallbackPalette, 256)) {
            paletteEntries = (const uint8_t(*)[4])fallbackPalette;
        }
        if (!paletteFound && !paletteEntries) {
            if (DDraw::DDrawInternal::GetAnyPalette(paletteObj)) {
                paletteFound = true;
                if (primary->paletteAddr == 0) {
                    DDraw::DDrawInternal::PaletteAddRef(paletteObj.guestObjAddr);
                    primary->paletteAddr = paletteObj.guestObjAddr;
                    LOG_INFO << "[DDrawRendering] Bound fallback palette 0x" << std::hex
                             << primary->paletteAddr << " to primary surface 0x"
                             << primaryAddr << std::dec << std::endl;
                }
                static bool loggedFallback = false;
                if (!loggedFallback) {
                    LOG_INFO << "[DDrawRendering] WARNING: No attached palette. Using fallback (ANY available palette)." << std::endl;
                    loggedFallback = true;
                }
            } else {
                 static bool loggedMissing = false;
                 if (!loggedMissing) {
                     LOG_INFO << "[DDrawRendering] ERROR: No palettes available at all!" << std::endl;
                     loggedMissing = true;
                 }
            }
        }

        if (paletteFound) {
            if (IsZeroPalette(paletteObj)) {
                static uint32_t lastZeroPal = 0;
                if (lastZeroPal != primary->paletteAddr) {
                    LOG_INFO << "[DDrawRendering] palette 0x" << std::hex
                             << primary->paletteAddr << " is still all zero; using fallbacks instead of skipping"
                             << std::dec << std::endl;
                    lastZeroPal = primary->paletteAddr;
                }
                // Clear paletteFound so that we fall back to GDI realized/created palette or default VGA palette
                paletteFound = false;
            } else {
                paletteEntries = (const uint8_t(*)[4])paletteObj.entries;
            }
        }
        
        // GDI Palette Fallback - try realized palette first, then last created
        uint32_t gdiPalToUse = Gdi32::s_lastRealizedPalette;
        if (gdiPalToUse == 0) {
            gdiPalToUse = Gdi32::s_lastCreatedGdiPalette;
        }

        if (!paletteEntries && gdiPalToUse != 0) {
            if (Gdi32::GetGdiPaletteEntries(gdiPalToUse, fallbackPalette, 256)) {
                paletteEntries = (const uint8_t(*)[4])fallbackPalette;
                static uint32_t lastLoggedGdiPal = 0;
                if (lastLoggedGdiPal != gdiPalToUse) {
                    LOG_INFO << "[DDrawRendering] SUCCESS: Using fallback GDI palette 0x" << std::hex << gdiPalToUse << std::dec << std::endl;
                    lastLoggedGdiPal = gdiPalToUse;
                }
            } else {
                static uint32_t lastFailedGdiPal = 0;
                if (lastFailedGdiPal != gdiPalToUse) {
                    LOG_INFO << "[DDrawRendering] FAILED to get entries for GDI palette 0x" << std::hex << gdiPalToUse << std::dec << std::endl;
                    lastFailedGdiPal = gdiPalToUse;
                }
            }
        } else if (!paletteEntries) {
            static bool loggedGdiMissing = false;
            if (!loggedGdiMissing) {
                LOG_INFO << "[DDrawRendering] No GDI palette realized or created yet" << std::endl;
                loggedGdiMissing = true;
            }
        }

        // Default Windows VGA palette if all fallbacks fail
        static uint8_t defaultPalette[256][4];
        if (!paletteEntries) {
            // Only log this once to avoid spam
            static bool loggedMissingPal = false;
            if (!loggedMissingPal) {
               LOG_INFO << "[DDrawRendering] No DirectDraw or GDI palette. Using default Windows VGA palette." << std::endl;
               loggedMissingPal = true;
            }

            // Initialize with standard Windows VGA palette (only once)
            static bool paletteInitialized = false;
            if (!paletteInitialized) {
                paletteInitialized = true;
                
                // Standard Windows VGA palette: 256 colors
                // First 16 colors: basic colors (VGA)
                // Colors 16-231: 6x6x6 RGB cube
                // Colors 232-255: grayscale ramp
                
                // VGA colors 0-15
                const uint8_t vgaColors[16][3] = {
                    {0, 0, 0},       // Black
                    {0, 0, 128},     // Dark Blue
                    {0, 128, 0},     // Dark Green
                    {0, 128, 128},   // Dark Cyan
                    {128, 0, 0},     // Dark Red
                    {128, 0, 128},   // Dark Magenta
                    {128, 128, 0},   // Dark Yellow/Brown
                    {192, 192, 192}, // Light Gray
                    {128, 128, 128}, // Dark Gray
                    {0, 0, 255},     // Blue
                    {0, 255, 0},     // Green
                    {0, 255, 255},   // Cyan
                    {255, 0, 0},     // Red
                    {255, 0, 255},   // Magenta
                    {255, 255, 0},   // Yellow
                    {255, 255, 255}  // White
                };
                
                for (int i = 0; i < 16; i++) {
                    defaultPalette[i][0] = vgaColors[i][0];
                    defaultPalette[i][1] = vgaColors[i][1];
                    defaultPalette[i][2] = vgaColors[i][2];
                    defaultPalette[i][3] = 255;
                }
                
                // 6x6x6 RGB cube (216 colors) from index 16 to 231
                int idx = 16;
                for (int r = 0; r < 6; r++) {
                    for (int g = 0; g < 6; g++) {
                        for (int b = 0; b < 6; b++) {
                            defaultPalette[idx][0] = (r * 255) / 5;  // Red
                            defaultPalette[idx][1] = (g * 255) / 5;  // Green
                            defaultPalette[idx][2] = (b * 255) / 5;  // Blue
                            defaultPalette[idx][3] = 255;
                            idx++;
                        }
                    }
                }
                
                // Grayscale ramp (24 colors) from index 232 to 255
                for (int i = 0; i < 24; i++) {
                    uint8_t gray = (i * 255) / 23;
                    defaultPalette[232 + i][0] = gray;
                    defaultPalette[232 + i][1] = gray;
                    defaultPalette[232 + i][2] = gray;
                    defaultPalette[232 + i][3] = 255;
                }
            }
            paletteEntries = (const uint8_t(*)[4])defaultPalette;
        }

        uint8_t indexMap[256];
        if (paletteFound) {
            for (int i = 0; i < 256; i++) {
                indexMap[i] = ResolvePaletteIndex(paletteObj, (uint8_t)i);
            }
        }

        // Diag: log palette state every 2s (CPU path, unfiltered)
        {
            static uint32_t s_lastCpuPalLog = 0;
            uint32_t now = SDL_GetTicks();
            if (paletteEntries && now - s_lastCpuPalLog > 2000) {
                s_lastCpuPalLog = now;
                uint8_t p0 = src[0], p10 = src[10], p100 = src[100];
                uint8_t r0 = paletteFound ? indexMap[p0] : p0;
                uint8_t r10 = paletteFound ? indexMap[p10] : p10;
                uint8_t r100 = paletteFound ? indexMap[p100] : p100;
                LOG_INFO_ALWAYS << "[DDrawDiag] CPU bpp=8 pal=0x" << std::hex << primary->paletteAddr << std::dec
                         << " flags=0x" << std::hex << paletteObj.dwFlags << std::dec
                         << " pix[0]=" << (int)p0 << "->idx=" << (int)r0
                         << " RGB=(" << (int)paletteEntries[r0][0] << "," << (int)paletteEntries[r0][1] << "," << (int)paletteEntries[r0][2] << ")"
                         << " pix[10]=" << (int)p10 << "->idx=" << (int)r10
                         << " RGB=(" << (int)paletteEntries[r10][0] << "," << (int)paletteEntries[r10][1] << "," << (int)paletteEntries[r10][2] << ")"
                         << " pal[0]=(" << (int)paletteEntries[0][0] << "," << (int)paletteEntries[0][1] << "," << (int)paletteEntries[0][2] << ")"
                         << " pal[10]=(" << (int)paletteEntries[10][0] << "," << (int)paletteEntries[10][1] << "," << (int)paletteEntries[10][2] << ")"
                         << " pal[20]=(" << (int)paletteEntries[20][0] << "," << (int)paletteEntries[20][1] << "," << (int)paletteEntries[20][2] << ")"
                         << std::endl;
            }
        }

        for (int y = 0; y < (int)primary->height; y++) {
            const uint8_t* srcRow = src + y * primary->pitch;
            uint8_t* dstRow = rgbaPixels + (y * primary->width * 4);
            for (int x = 0; x < (int)primary->width; x++) {
                uint8_t index = srcRow[x];
                if (paletteFound) {
                    index = indexMap[index];
                }
                uint8_t* dst = dstRow + (x * 4);
                dst[0] = paletteEntries[index][2]; // Blue
                dst[1] = paletteEntries[index][1]; // Green
                dst[2] = paletteEntries[index][0]; // Red
                dst[3] = 255;
            }
        }

        if (frameCount % 60 == 0 && paletteEntries) {
            const int cx = primary->width / 2;
            const int cy = primary->height / 2;
            const uint8_t sourceIndex = src[cy * primary->pitch + cx];
            const uint8_t centerIndex = paletteFound ? ResolvePaletteIndex(paletteObj, sourceIndex) : sourceIndex;
            const uint8_t pr = paletteEntries[centerIndex][0];
            const uint8_t pg = paletteEntries[centerIndex][1];
            const uint8_t pb = paletteEntries[centerIndex][2];
            // Also capture what actually went into the BGRA output buffer for that pixel
            const uint8_t* centerDst = rgbaPixels + (cy * primary->width + cx) * 4;
            LOG_INFO << "[DDrawRendering] center index=" << (int)sourceIndex
                     << " resolved=" << (int)centerIndex
                     << " palEntry[R,G,B]=(" << (int)pr << "," << (int)pg << "," << (int)pb << ")"
                     << " bgraOut[B,G,R,A]=(" << (int)centerDst[0] << "," << (int)centerDst[1]
                     << "," << (int)centerDst[2] << "," << (int)centerDst[3] << ")"
                     << " pal=0x" << std::hex << primary->paletteAddr << std::dec << std::endl;

            // Log first non-grayscale entry so we can verify channel order end-to-end
            for (int pi = 0; pi < 256; ++pi) {
                if (paletteEntries[pi][0] != paletteEntries[pi][1] || paletteEntries[pi][1] != paletteEntries[pi][2]) {
                    LOG_INFO << "[DDrawRendering] first-color entry[" << pi << "]"
                             << " stored[0,1,2]=(" << (int)paletteEntries[pi][0]
                             << "," << (int)paletteEntries[pi][1] << "," << (int)paletteEntries[pi][2] << ")"
                             << " (expect [0]=peRed [1]=peGreen [2]=peBlue)" << std::endl;
                    break;
                }
            }
        }
    }
    
    // Timer for 16bpp conversion timing (used in log below)
    std::chrono::high_resolution_clock::time_point tConvStart16;
    bool timed16bpp = false;
    
    if (primary->bpp == 16) {
        timed16bpp = true;
        tConvStart16 = std::chrono::high_resolution_clock::now();
        const uint32_t rMask = primary->rBitMask ? primary->rBitMask : 0xF800;
        const uint32_t gMask = primary->gBitMask ? primary->gBitMask : 0x07E0;
        const uint32_t bMask = primary->bBitMask ? primary->bBitMask : 0x001F;
        const int w = (int)primary->width;
        const int h = (int)primary->height;
        const int pitch = (int)primary->pitch;

        InitExpandTables();

        // Fast path: RGB565 (0xF800/0x07E0/0x001F)
        if (rMask == 0xF800 && gMask == 0x07E0 && bMask == 0x001F) {
            for (int y = 0; y < h; y++) {
                const uint16_t* src16 = (const uint16_t*)(src + y * pitch);
                uint8_t* dstRow = rgbaPixels + (y * w * 4);
                for (int x = 0; x < w; x++) {
                    uint16_t p = src16[x];
                    uint8_t* dst = dstRow + (x * 4);
                    dst[0] = s_expand5[p & 0x1F];             // Blue
                    dst[1] = s_expand6[(p >> 5) & 0x3F];      // Green
                    dst[2] = s_expand5[(p >> 11) & 0x1F];     // Red
                    dst[3] = 255;
                }
            }
        }
        // Fast path: RGB555 (0x7C00/0x03E0/0x001F)
        else if (rMask == 0x7C00 && gMask == 0x03E0 && bMask == 0x001F) {
            for (int y = 0; y < h; y++) {
                const uint16_t* src16 = (const uint16_t*)(src + y * pitch);
                uint8_t* dstRow = rgbaPixels + (y * w * 4);
                for (int x = 0; x < w; x++) {
                    uint16_t p = src16[x];
                    uint8_t* dst = dstRow + (x * 4);
                    dst[0] = s_expand5[p & 0x1F];             // Blue
                    dst[1] = s_expand5[(p >> 5) & 0x1F];      // Green
                    dst[2] = s_expand5[(p >> 10) & 0x1F];     // Red
                    dst[3] = 255;
                }
            }
        }
        // Generic fallback: precompute ChannelInfo once, reuse per pixel
        else {
            ChannelInfo ciR = GetChannelInfo(rMask);
            ChannelInfo ciG = GetChannelInfo(gMask);
            ChannelInfo ciB = GetChannelInfo(bMask);
            for (int y = 0; y < h; y++) {
                const uint16_t* src16 = (const uint16_t*)(src + y * pitch);
                uint8_t* dstRow = rgbaPixels + (y * w * 4);
                for (int x = 0; x < w; x++) {
                    uint16_t p = src16[x];
                    uint8_t* dst = dstRow + (x * 4);
                    dst[0] = ExpandMaskedChannelFast(p, ciB);
                    dst[1] = ExpandMaskedChannelFast(p, ciG);
                    dst[2] = ExpandMaskedChannelFast(p, ciR);
                    dst[3] = 255;
                }
            }
        }
    }
    
    if (primary->bpp == 32) {
        // Direct copy! We switched Desktop to use BGRA32, which matches DDraw's native 32bpp (XRGB/ARGB).
        if (primary->pitch == (uint32_t)primary->width * 4) {
            std::memcpy(rgbaPixels, src, (size_t)primary->width * primary->height * 4);
        } else {
            // Row-by-row if pitch doesn't match width
            for (int y = 0; y < (int)primary->height; y++) {
                std::memcpy(rgbaPixels + (y * primary->width * 4), src + (y * primary->pitch), primary->width * 4);
            }
        }
    }
    
    if (scaleViewport) {
        static std::vector<uint8_t> s_scaledViewportBuffer;
        DDraw::ScalePresentationViewport(rgbaPixels, primary->width, primary->height,
                                         primary->width * 4,
                                         primary->presentationViewportWidth,
                                         primary->presentationViewportHeight,
                                         s_scaledViewportBuffer);
        rgbaPixels = s_scaledViewportBuffer.data();
    }

    // Render the system arrow into the converted frame before presentation.
    if (customCursor) {
        DDraw::CompositeCustomCursor(rgbaPixels, primary->width, primary->height, *customCursor);
    } else if (drawSystemCursor) {
        Desktop* d = User32::GetDesktop();
        if (d) {
            int cx = d->GetMouseX();
            int cy = d->GetMouseY();
            d->MapHostToGuest(cx, cy, cx, cy);
            if (cx > -12 && cy > -17 && cx < (int)primary->width && cy < (int)primary->height) {
                static const uint8_t CURSOR[17][12] = {
                    {1,0,0,0,0,0,0,0,0,0,0,0},{1,1,0,0,0,0,0,0,0,0,0,0},
                    {1,2,1,0,0,0,0,0,0,0,0,0},{1,2,2,1,0,0,0,0,0,0,0,0},
                    {1,2,2,2,1,0,0,0,0,0,0,0},{1,2,2,2,2,1,0,0,0,0,0,0},
                    {1,2,2,2,2,2,1,0,0,0,0,0},{1,2,2,2,2,2,2,1,0,0,0,0},
                    {1,2,2,2,2,2,2,2,1,0,0,0},{1,2,2,2,2,2,2,2,2,1,0,0},
                    {1,2,2,2,2,2,2,2,2,2,1,0},{1,2,2,2,2,2,2,1,1,1,1,1},
                    {1,2,2,2,1,2,2,1,0,0,0,0},{1,2,2,1,0,1,2,2,1,0,0,0},
                    {1,2,1,0,0,1,2,2,1,0,0,0},{1,1,0,0,0,0,1,2,2,1,0,0},
                    {0,0,0,0,0,0,1,1,1,0,0,0}
                };
                for (int row = 0; row < 17; row++) {
                    for (int col = 0; col < 12; col++) {
                        uint8_t p = CURSOR[row][col];
                        if (p == 0) continue;
                        int px = cx + col, py = cy + row;
                        if (px < 0 || px >= (int)primary->width || py < 0 || py >= (int)primary->height) continue;
                        uint8_t* d2 = rgbaPixels + ((size_t)py * primary->width + px) * 4;
                        if (p == 1) { d2[0]=0; d2[1]=0; d2[2]=0; d2[3]=255; }
                        else { d2[0]=255; d2[1]=255; d2[2]=255; d2[3]=255; }
                    }
                }
            }
        }
    }
    PR::IpcPerf::FrameSite site("render.converted");
    if (!PresentDirectDrawPixels(targetHwnd, rgbaPixels, primary->width, primary->height, primary->width * 4, wasDirty)) {
        static bool rendererWarned = false;
        if (!rendererWarned && s_ddrawBackend == RenderBackend::SDL_Renderer_2D) {
            LOG_INFO << "[DDrawRendering] Desktop renderer not yet available" << std::endl;
            rendererWarned = true;
        }
    }

    // Timing instrumentation (every 60 frames)
    static int s_timingFrame = 0;
    if (++s_timingFrame % 60 == 0 && primary->bpp == 16) {
        auto tConvEnd = std::chrono::high_resolution_clock::now();
        auto convUs = std::chrono::duration_cast<std::chrono::microseconds>(tConvEnd - tConvStart16).count();
        LOG_INFO << "[DDrawTiming] 16bpp->32bpp conversion took " << convUs << " us" << std::endl;
    }
}
