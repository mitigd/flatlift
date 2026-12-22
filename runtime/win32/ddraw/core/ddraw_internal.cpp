#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include <iostream>
#include "../user32/wm/Common/IpcPerf.h"
#include <cstring>
#include <mutex>
#include <map>
#include <cstdint>
#include <algorithm>

#include "ddraw_internal.h"
#include "diagnostics/log.h"
#include "surface_main.h"
#include "d3d_internal.h"
#include "presentation_viewport.h"
#include "cursor_composite.h"
#include "diagnostics/PerfCounters.h"
#include "boundary.hpp"
#include <SDL3/SDL.h>

namespace DDraw {

uint8_t ResolvePaletteIndex(const InternalPalette& palette, uint8_t surfaceIndex) {
    if ((palette.dwFlags & kDDPCAPS_8BIT) != 0 && surfaceIndex < 236) {
        bool forceWin9x = (User32::GetInstance() && User32::GetInstance()->GetGameSettings().forceWin9xLogicalPalette);
        if (forceWin9x) {
            return (uint8_t)(surfaceIndex + 10);
        }
    }
    // Per-title pixel index remap: subtract given offset from surface index.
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

DDraw::Guest* DDrawInternal::s_engine = nullptr;
std::recursive_mutex DDrawInternal::s_mutex;
uint32_t DDrawInternal::s_hwnd = 0;
uint32_t DDrawInternal::s_bpp = 0; // 0 means not set
uint32_t DDrawInternal::s_prevModeWidth = 0;
uint32_t DDrawInternal::s_prevModeHeight = 0;
uint32_t DDrawInternal::s_prevModeBpp = 0;
bool DDrawInternal::s_hasSavedMode = false;
std::map<uint32_t, InternalPalette> DDrawInternal::s_palettes;
std::map<uint32_t, InternalClipper> DDrawInternal::s_clippers;
std::unique_ptr<std::thread> DDrawInternal::s_flushThread;
std::atomic<bool> DDrawInternal::s_stopFlushThread = false;

// Shared state for core/ subdir files
bool g_coopCalled = false;
uint32_t g_lastCoopHwnd = 0;
uint32_t g_lastCoopFlags = 0;
bool g_lastCoopFullscreen = false;
uint32_t g_exclusiveOwner = 0;
bool g_exclusiveAppInactive = false;

// Another window taking the foreground from an exclusive-mode window loses its
// video memory surfaces (ddraw test_lost_device); its return ends the inactive
// state, the surfaces stay lost until restored. Host focus changes (hwnd 0)
// don't count, nor do games that keep their focus (restrictFocusLoss), nor
// windows on the same thread as the exclusive owner (e.g. Half-Life switching
// from its launcher dialog to its game window).
void NotifyActivationChanged(uint32_t hwnd) {
    if (!g_exclusiveOwner || hwnd == 0) return;
    if (User32::GetInstance() && User32::GetInstance()->GetGameSettings().restrictFocusLoss) return;
    if (hwnd == g_exclusiveOwner) {
        g_exclusiveAppInactive = false;
        return;
    }
    if (User32::s_desktop) {
        VirtualWindow* ownerWin = User32::s_desktop->GetWindow(g_exclusiveOwner);
        VirtualWindow* newWin = User32::s_desktop->GetWindow(hwnd);
        if (ownerWin && newWin && ownerWin->ownerThreadId != 0 &&
            ownerWin->ownerThreadId == newWin->ownerThreadId) {
            g_exclusiveAppInactive = false;
            return;
        }
    }
    if (g_exclusiveAppInactive) return;
    g_exclusiveAppInactive = true;
    DDrawSurfaceInternal::MarkAllVideoSurfacesLost();
}
bool g_ddrawDetached = false;

void DDrawInternal::Initialize(DDraw::Guest* engine) {
    s_engine = engine;
    
    // Seed default BPP from game settings. Prefer true-color unless the user
    // explicitly forces a legacy lower-color mode.
    if (User32::GetInstance()) {
        const auto& settings = User32::GetInstance()->GetGameSettings();
        if (settings.force256Color) s_bpp = 8;
        else if (settings.force16BitColor) s_bpp = 16;
        else s_bpp = 32;
    } else {
        s_bpp = 32;
    }

    // Check if deferred present should be enabled.
    // In "flush-on-flip-only" mode, immediate flip presents are used instead.
    if (User32::GetInstance()) {
        const auto& settings = User32::GetInstance()->GetGameSettings();
        if (settings.deferredPresent && !settings.deferredFlushOnFlipOnly) {
            StartDeferredPresentThread();
        }
    }
}
void DDrawInternal::StartDeferredPresentThread() {
    if (s_flushThread) return;
    
    s_stopFlushThread = false;
    s_flushThread = std::make_unique<std::thread>([]() {
        LOG_INFO << "[DDrawInternal] PrimaryFlush thread started" << std::endl;
        
        while (!s_stopFlushThread) {
            // DXVK owns the window while a D3D8/9 device is alive.
            if (DDraw::s_ddrawBackend == DDraw::RenderBackend::DXVK_Vulkan_3D) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }

            const auto& settings = User32::GetInstance()->GetGameSettings();
            
            // 1. CONTROL RELAXATION
            int flushMs = std::max(0, std::min(100, settings.deferredPresentFlushMs));
            if (flushMs > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(flushMs));
            }
            
            // 2. CHECK FOR UPDATES
            // Claim and present the update under the same mutex as Flip. Checking
            // dirty before taking this lock can claim a frame that Flip is still
            // presenting; submitting outside it can send an older snapshot after
            // a newer synchronous Flip. Surface lookup also needs this lock.
            std::lock_guard<std::recursive_mutex> frameLock(s_mutex);
            uint32_t primaryAddr = DDrawSurfaceInternal::GetPrimarySurface();
            if (primaryAddr == 0) continue;
            
            InternalSurface* primary = DDrawSurfaceInternal::GetSurface(primaryAddr);
            if (!primary) continue;
            // A direct D3D flip left the frame on the GPU; guest memory is stale.
            if (D3DInternal::HasGpuFront(primaryAddr)) continue;
            
            if (DDrawSurfaceInternal::ClaimPrimaryDirty(primaryAddr)) {
                
                // 3. SNAPSHOT
                SurfaceSnapshot snapshot;
                {
                    std::lock_guard<std::recursive_mutex> lock(s_mutex);
                    if (primary->locked || !primary->isComplete) {
                        // The primary surface is currently locked or has an incomplete frame (e.g. between Flip and Lock).
                        // Skip taking a snapshot to prevent presenting incomplete frames.
                        // Re-mark it dirty so we attempt to flush it on the next cycle.
                        primary->MarkDirty();
                        continue;
                    }
                    
                    snapshot.width = primary->width;
                    snapshot.height = primary->height;
                    snapshot.presentationViewportWidth = primary->presentationViewportWidth;
                    snapshot.presentationViewportHeight = primary->presentationViewportHeight;
                    snapshot.bpp = primary->bpp;
                    snapshot.pitch = primary->pitch;
                    snapshot.paletteAddr = primary->paletteAddr;
                    snapshot.rBitMask = primary->rBitMask;
                    snapshot.gBitMask = primary->gBitMask;
                    snapshot.bBitMask = primary->bBitMask;
                    
                    // Copy pixels from guest memory (it's zero-copy in the game thread, 
                    // so we read from guest memory here)
                    const uint8_t* src = s_engine->GetPointer(primary->guestBufferAddr);
                    if (src) {
                        snapshot.pixels.assign(src, src + (size_t)primary->pitch * primary->height);
                        // Diag: check snapshot data at blitted offset (row 20, col 10 = byte 51240)
                        size_t pokeOff = 20 * primary->pitch + 10 * 4;
                        if (pokeOff + 16 <= snapshot.pixels.size()) {
                            uint32_t pixAt20_10 = *(uint32_t*)(snapshot.pixels.data() + pokeOff);
                            if (pixAt20_10 != 0) {
                                LOG_INFO << "[SnapDiag] FOUND DATA at (20,10)=0x" << std::hex << pixAt20_10 << std::dec << std::endl;
                            } else {
                                std::ostringstream oss;
                                oss << "[SnapDiag] STILL ZERO at (20,10) — data not in guest buffer! surrounding bytes:" << std::hex;
                                for (int i = -8; i < 24; i++) {
                                    oss << " " << (int)*(uint8_t*)(snapshot.pixels.data() + pokeOff + i);
                                }
                                LOG_INFO << oss.str() << std::endl;
                            }
                        }
                    }
                }
                
                // 4. PRESENT (Non-Blocking to Game)
                if (!snapshot.pixels.empty()) {
                    PresentSnapshot(snapshot);
                }
            }
        }
        
        LOG_INFO << "[DDrawInternal] PrimaryFlush thread stopping" << std::endl;
    });
}
void DDrawInternal::StopDeferredPresentThread() {
    if (s_flushThread) {
        s_stopFlushThread = true;
        if (s_flushThread->joinable()) {
            s_flushThread->join();
        }
        s_flushThread.reset();
    }
}
void DDrawInternal::PresentSnapshot(const SurfaceSnapshot& snapshot) {
    // This is a specialized version of RenderDirectDrawFrame that uses snapshot data
    if (!User32::GetInstance()) {
        LOG_INFO << "[DDrawInternal] PresentSnapshot skipped: no User32::Host instance" << std::endl;
        return;
    }

    const uint8_t* srcPixels = snapshot.external ? snapshot.external : snapshot.pixels.data();
    const size_t srcBytes = snapshot.external ? (size_t)snapshot.pitch * snapshot.height : snapshot.pixels.size();
    static int snapshotLogCount = 0;
    if (snapshotLogCount < 12) {
        int nonZero = 0;
        size_t sampleSize = std::min<size_t>(srcBytes, 1024);
        for (size_t i = 0; i < sampleSize; ++i) {
            if (srcPixels[i] != 0) ++nonZero;
        }
        LOG_INFO << "[DDrawInternal] PresentSnapshot "
                 << snapshot.width << "x" << snapshot.height << "@" << snapshot.bpp
                 << " viewport=" << snapshot.presentationViewportWidth << "x"
                 << snapshot.presentationViewportHeight
                 << " pitch=" << snapshot.pitch
                 << " bytes=" << srcBytes
                 << " nonZeroHead=" << nonZero << "/" << sampleSize
                 << " masks=0x" << std::hex << snapshot.rBitMask
                 << "/0x" << snapshot.gBitMask
                 << "/0x" << snapshot.bBitMask
                 << " first16=0x"
                 << (srcBytes >= 2 ? (uint32_t)(srcPixels[0] | (srcPixels[1] << 8)) : 0)
                 << " hwnd=0x" << std::hex << s_hwnd
                 << " hostHwnd=0x" << DDraw::s_ddrawHwnd << std::dec << std::endl;
        ++snapshotLogCount;
    }

    // Lazy-rebind: if cooperative level was set with hwnd=0, or this title
    // reached surface presentation before the real game window existed, bind to
    // the best current top-level target. This also lets a real game window
    // replace the emergency DirectDraw placeholder.
    // After a game leaves exclusive mode for a NULL window, nothing is presented: binding
    // to the top-level window drew DirectDraw over 3DMark's MFC frame after a test and
    // made the mouse map through the 1024x768 test mode.
    if (s_hwnd == 0 && g_ddrawDetached) return;
    // The primary's clipper window is where Windows shows a windowed primary.
    uint32_t resolved = DDraw::PrimaryClipperHwnd();
    if (!resolved) resolved = User32::ResolveTopLevelWindow(true);
    if (resolved != 0 && resolved != s_hwnd) {
        LOG_INFO << "[DDrawInternal] PresentSnapshot: binding hwnd 0x" << std::hex
                 << s_hwnd << " -> 0x" << resolved << std::dec << std::endl;
        s_hwnd = resolved;
        DDraw::s_ddrawHwnd = resolved;
        DDraw::RetireFallbackDirectDrawWindow(resolved);
    }
    if (s_hwnd == 0) {
        resolved = DDraw::s_ddrawHwnd;
        if (resolved == 0) {
            resolved = DDraw::EnsureDirectDrawWindow();
        }
        if (resolved != 0) {
            LOG_INFO << "[DDrawInternal] PresentSnapshot: lazy-binding hwnd to 0x" << std::hex << resolved << std::dec << std::endl;
            s_hwnd = resolved;
            DDraw::s_ddrawHwnd = resolved;
        } else {
            LOG_INFO << "[DDrawInternal] PresentSnapshot: no HWND available for "
                     << snapshot.width << "x" << snapshot.height << "@" << snapshot.bpp << std::endl;
            return;
        }
    }
    
    const uint64_t convStart = ::PerfNowNs(); // FL_PERF
    const bool vulkanBackend = DDraw::s_ddrawBackend == DDraw::RenderBackend::Native_Vulkan_2D;
    const auto* customCursor = vulkanBackend ? CurrentCustomCursor() : nullptr;
    const bool forcedCursor = vulkanBackend &&
                              ((User32::GetInstance() &&
                                User32::GetInstance()->GetGameSettings().forceFullscreenCursorVisible) ||
                               (User32::IsCursorVisible() &&
                                (User32::GetCurrentCursorHandle() == 1 || User32::GetCurrentCursorHandle() == 0xE000)) ||
                               customCursor);

    // Packed 32bpp frames the presenter can read as they are: no viewport scaling, no
    // drawn cursor. Both present paths copy synchronously, so skip the full-frame copy.
    if (snapshot.bpp == 32 && snapshot.pitch == snapshot.width * 4 && !forcedCursor &&
        !HasPresentationViewport(snapshot.width, snapshot.height,
                                 snapshot.presentationViewportWidth,
                                 snapshot.presentationViewportHeight)) {
        ::g_enginePerf.presentConvertNs.fetch_add(::PerfNowNs() - convStart); // FL_PERF
        PR::IpcPerf::FrameSite site("snapshot.direct32");
        const bool direct = DDraw::PresentDirectDrawPixels(s_hwnd, srcPixels, snapshot.width, snapshot.height, snapshot.pitch);
        if (!direct && snapshotLogCount < 24) {
            LOG_INFO << "[DDrawInternal] PresentSnapshot failed to queue framebuffer hwnd=0x"
                     << std::hex << s_hwnd << std::dec << std::endl;
            ++snapshotLogCount;
        }
        return;
    }

    // Convert to RGBA32 for Desktop::SetFramebuffer
    static std::vector<uint8_t> s_conversionBuffer;
    size_t neededSize = (size_t)snapshot.width * snapshot.height * 4;
    if (s_conversionBuffer.size() != neededSize) {
        s_conversionBuffer.resize(neededSize);
    }
    
    uint8_t* rgbaPixels = s_conversionBuffer.data();
    const uint8_t* src = srcPixels;

    if (snapshot.bpp == 8) {
        // Find palette
        InternalPalette paletteObj;
        const uint8_t (*paletteEntries)[4] = nullptr;
        static uint32_t fallbackPalette[256];
        static uint8_t defaultPalette[256][4];
        static bool defaultPaletteInitialized = false;
        
        if (snapshot.paletteAddr && GetPalette(snapshot.paletteAddr, paletteObj)) {
            paletteEntries = (const uint8_t(*)[4])paletteObj.entries;
        } else {
            uint32_t gdiPal = Gdi32::s_lastRealizedPalette;
            if (gdiPal && Gdi32::GetGdiPaletteEntries(gdiPal, fallbackPalette, 256)) {
                paletteEntries = (const uint8_t(*)[4])fallbackPalette;
            } else if (GetAnyPalette(paletteObj)) {
                paletteEntries = (const uint8_t(*)[4])paletteObj.entries;
            } else if (Gdi32::s_lastCreatedGdiPalette &&
                       Gdi32::GetGdiPaletteEntries(Gdi32::s_lastCreatedGdiPalette, fallbackPalette, 256)) {
                paletteEntries = (const uint8_t(*)[4])fallbackPalette;
            }
        }

        if (!paletteEntries) {
            if (!defaultPaletteInitialized) {
                defaultPaletteInitialized = true;

                const uint8_t vgaColors[16][3] = {
                    {0, 0, 0},       {0, 0, 128},     {0, 128, 0},     {0, 128, 128},
                    {128, 0, 0},     {128, 0, 128},   {128, 128, 0},   {192, 192, 192},
                    {128, 128, 128}, {0, 0, 255},     {0, 255, 0},     {0, 255, 255},
                    {255, 0, 0},     {255, 0, 255},   {255, 255, 0},   {255, 255, 255}
                };
                for (int i = 0; i < 16; ++i) {
                    defaultPalette[i][0] = vgaColors[i][0];
                    defaultPalette[i][1] = vgaColors[i][1];
                    defaultPalette[i][2] = vgaColors[i][2];
                    defaultPalette[i][3] = 255;
                }
                int idx = 16;
                for (int r = 0; r < 6; ++r) {
                    for (int g = 0; g < 6; ++g) {
                        for (int b = 0; b < 6; ++b) {
                            defaultPalette[idx][0] = (uint8_t)((r * 255) / 5);
                            defaultPalette[idx][1] = (uint8_t)((g * 255) / 5);
                            defaultPalette[idx][2] = (uint8_t)((b * 255) / 5);
                            defaultPalette[idx][3] = 255;
                            ++idx;
                        }
                    }
                }
                for (int i = 0; i < 24; ++i) {
                    const uint8_t gray = (uint8_t)((i * 255) / 23);
                    defaultPalette[232 + i][0] = gray;
                    defaultPalette[232 + i][1] = gray;
                    defaultPalette[232 + i][2] = gray;
                    defaultPalette[232 + i][3] = 255;
                }
            }
            paletteEntries = (const uint8_t(*)[4])defaultPalette;
        }

        uint8_t indexMap[256];
        bool useIndexMap = (paletteEntries == (const uint8_t(*)[4])paletteObj.entries);
        if (useIndexMap) {
            for (int i = 0; i < 256; i++) {
                indexMap[i] = ResolvePaletteIndex(paletteObj, (uint8_t)i);
            }
        }

        // Diag: log PresentSnapshot palette every 2s
        static uint32_t s_lastSnapDiag = 0;
        uint32_t diagNow = SDL_GetTicks();
        if (diagNow - s_lastSnapDiag > 2000 && paletteEntries) {
            s_lastSnapDiag = diagNow;
            uint8_t p0 = src[0], p10 = src[10], p100 = src[100];
            uint8_t r0 = useIndexMap ? indexMap[p0] : p0;
            uint8_t r10 = useIndexMap ? indexMap[p10] : p10;
            uint8_t r100 = useIndexMap ? indexMap[p100] : p100;
            LOG_INFO_ALWAYS << "[DDrawDiag] Snap pal=0x" << std::hex << snapshot.paletteAddr << std::dec
                << " flags=0x" << std::hex << paletteObj.dwFlags << std::dec
                << " pix[0]=" << (int)p0 << "->idx=" << (int)r0
                << " RGB=(" << (int)paletteEntries[r0][0] << "," << (int)paletteEntries[r0][1] << "," << (int)paletteEntries[r0][2] << ")"
                << " pix[10]=" << (int)p10 << "->idx=" << (int)r10
                << " RGB=(" << (int)paletteEntries[r10][0] << "," << (int)paletteEntries[r10][1] << "," << (int)paletteEntries[r10][2] << ")"
                << " pix[100]=" << (int)p100 << "->idx=" << (int)r100
                << " RGB=(" << (int)paletteEntries[r100][0] << "," << (int)paletteEntries[r100][1] << "," << (int)paletteEntries[r100][2] << ")"
                << " pal[0]=(" << (int)paletteEntries[0][0] << "," << (int)paletteEntries[0][1] << "," << (int)paletteEntries[0][2] << ")"
                << " pal[10]=(" << (int)paletteEntries[10][0] << "," << (int)paletteEntries[10][1] << "," << (int)paletteEntries[10][2] << ")"
                << " pal[20]=(" << (int)paletteEntries[20][0] << "," << (int)paletteEntries[20][1] << "," << (int)paletteEntries[20][2] << ")"
                << " pal[108]=(" << (int)paletteEntries[108][0] << "," << (int)paletteEntries[108][1] << "," << (int)paletteEntries[108][2] << ")"
                << " pal[113]=(" << (int)paletteEntries[113][0] << "," << (int)paletteEntries[113][1] << "," << (int)paletteEntries[113][2] << ")"
                << std::endl;
        }

        if (paletteEntries) {
            for (uint32_t y = 0; y < snapshot.height; y++) {
                const uint8_t* srcRow = src + y * snapshot.pitch;
                uint8_t* dstRow = rgbaPixels + (y * snapshot.width * 4);
                for (uint32_t x = 0; x < snapshot.width; x++) {
                    uint8_t index = srcRow[x];
                    if (useIndexMap) {
                        index = indexMap[index];
                    }
                    uint8_t* dst = dstRow + (x * 4);
                    dst[0] = paletteEntries[index][2]; // Blue
                    dst[1] = paletteEntries[index][1]; // Green
                    dst[2] = paletteEntries[index][0]; // Red
                    dst[3] = 255;
                }
            }
        }
    } else if (snapshot.bpp == 16) {
        const uint32_t rMask = snapshot.rBitMask ? snapshot.rBitMask : 0xF800;
        const uint32_t gMask = snapshot.gBitMask ? snapshot.gBitMask : 0x07E0;
        const uint32_t bMask = snapshot.bBitMask ? snapshot.bBitMask : 0x001F;
        auto expandChannel = [](uint16_t pixel, uint32_t mask) -> uint8_t {
            if (mask == 0) return 0;
            uint32_t shift = 0;
            while (((mask >> shift) & 1u) == 0) ++shift;
            const uint32_t maximum = mask >> shift;
            const uint32_t value = (pixel & mask) >> shift;
            return (uint8_t)((value * 255u + maximum / 2u) / maximum);
        };
        // Every 16-bit value expanded once per pixel format: expanding per
        // pixel (a shift search and a divide per channel) cost ~5 ms a frame.
        static uint32_t s_lutMasks[3] = {0, 0, 0};
        static std::vector<uint32_t> s_lut;
        if (s_lut.empty() || s_lutMasks[0] != rMask || s_lutMasks[1] != gMask || s_lutMasks[2] != bMask) {
            s_lut.resize(65536);
            for (uint32_t v = 0; v < 65536; v++) {
                const uint16_t p = (uint16_t)v;
                // BGRA bytes in memory: B, G, R, 255
                s_lut[v] = 0xFF000000u | ((uint32_t)expandChannel(p, rMask) << 16) |
                           ((uint32_t)expandChannel(p, gMask) << 8) | expandChannel(p, bMask);
            }
            s_lutMasks[0] = rMask; s_lutMasks[1] = gMask; s_lutMasks[2] = bMask;
        }
        const uint32_t* lut = s_lut.data();
        for (uint32_t y = 0; y < snapshot.height; y++) {
            const uint16_t* src16 = (const uint16_t*)(src + y * snapshot.pitch);
            uint32_t* dstRow = (uint32_t*)(rgbaPixels + (y * snapshot.width * 4));
            for (uint32_t x = 0; x < snapshot.width; x++) dstRow[x] = lut[src16[x]];
        }
    } else if (snapshot.bpp == 32) {
        if (snapshot.pitch == snapshot.width * 4) {
            std::memcpy(rgbaPixels, src, neededSize);
        } else {
            for (uint32_t y = 0; y < snapshot.height; y++) {
                std::memcpy(rgbaPixels + (y * snapshot.width * 4), src + (y * snapshot.pitch), snapshot.width * 4);
            }
        }
    }

    if (HasPresentationViewport(snapshot.width, snapshot.height,
                                snapshot.presentationViewportWidth,
                                snapshot.presentationViewportHeight)) {
        static std::vector<uint8_t> s_scaledViewportBuffer;
        ScalePresentationViewport(rgbaPixels, snapshot.width, snapshot.height,
                                  snapshot.width * 4,
                                  snapshot.presentationViewportWidth,
                                  snapshot.presentationViewportHeight,
                                  s_scaledViewportBuffer);
        rgbaPixels = s_scaledViewportBuffer.data();
    }

    // Render the requested system arrow into the RGBA buffer.
    // PresentSnapshot is the primary present path for DDraw V1 surfaces (GDI games).
    if (customCursor) {
        CompositeCustomCursor(rgbaPixels, snapshot.width, snapshot.height, *customCursor);
    } else if (forcedCursor) {
        Desktop* d = User32::GetDesktop();
        if (d) {
            int cx = d->GetMouseX();
            int cy = d->GetMouseY();
            // Convert host window coords (e.g. 1024x768) to guest framebuffer coords (e.g. 640x480)
            // so the cursor is drawn at the correct position in the snapshot RGBA buffer.
            d->MapHostToGuest(cx, cy, cx, cy);
            if (cx >= 0 && cy >= 0 && cx + 12 <= (int)snapshot.width && cy + 17 <= (int)snapshot.height) {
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
                        if (px < 0 || px >= (int)snapshot.width || py < 0 || py >= (int)snapshot.height) continue;
                        uint8_t* d2 = rgbaPixels + (py * snapshot.width + px) * 4;
                        if (p == 1) { d2[0]=0; d2[1]=0; d2[2]=0; d2[3]=255; }
                        else { d2[0]=255; d2[1]=255; d2[2]=255; d2[3]=255; }
                    }
                }
            }
        }
    }

    ::g_enginePerf.presentConvertNs.fetch_add(::PerfNowNs() - convStart); // FL_PERF
    PR::IpcPerf::FrameSite site("snapshot.converted");
    bool presented = DDraw::PresentDirectDrawPixels(s_hwnd, rgbaPixels, snapshot.width, snapshot.height, snapshot.width * 4);
    if (!presented && snapshotLogCount < 24) {
        LOG_INFO << "[DDrawInternal] PresentSnapshot failed to queue framebuffer hwnd=0x"
                 << std::hex << s_hwnd << std::dec << std::endl;
        ++snapshotLogCount;
    }
}
std::recursive_mutex& DDrawInternal::GetMutex() {
    return s_mutex;
}
uint32_t DDrawInternal::GetHwnd() {
    return s_hwnd;
}
void DDrawInternal::ServiceHostEvents() {
    User32::Host* host = User32::GetInstance();
    if (host) {
        User32::PumpSDLEvents();
    }
    User32::ProcessTimers();
}
void DDrawInternal::MapPixelFormatToGuest(uint32_t guestAddr, const InternalPixelFormat& pf) {
    if (!s_engine || !guestAddr) return;
    uint8_t* ptr = s_engine->GetPointer(guestAddr);
    if (!ptr) return;

    auto write32 = [&](uint32_t offset, uint32_t val) {
        *(uint32_t*)(ptr + offset) = val;
    };

    write32(0, 32); // dwSize
    write32(4, pf.dwFlags);
    write32(8, pf.dwFourCC);
    write32(12, pf.dwRGBBitCount);
    write32(16, pf.dwRBitMask);
    write32(20, pf.dwGBitMask);
    write32(24, pf.dwBBitMask);
    write32(28, pf.dwRGBAlphaBitMask);
}
void DDrawInternal::FillCaps(uint32_t guestAddr, uint32_t size) {
    if (!s_engine || !guestAddr) return;
    uint8_t* ptr = s_engine->GetPointer(guestAddr);
    if (!ptr) return;

    // DDCAPS version sizes (DX6 and DX7 share the 380-byte layout)
    constexpr uint32_t CAPS_DX1 = 172, CAPS_DX3 = 316, CAPS_DX5 = 364, CAPS_DX7 = 380;

    // Read dwSize from guest
    uint32_t dwCapSize = *(uint32_t*)ptr;
    if (dwCapSize != CAPS_DX1 && dwCapSize != CAPS_DX3 &&
        dwCapSize != CAPS_DX5 && dwCapSize != CAPS_DX7)
        dwCapSize = size;
    std::memset(ptr, 0, dwCapSize);
    *(uint32_t*)ptr = dwCapSize;

    auto write32 = [&](uint32_t off, uint32_t value) {
        if (off + sizeof(uint32_t) <= dwCapSize) {
            *(uint32_t*)(ptr + off) = value;
        }
    };

    // ROP helper lambda: set bit N in ROP bitmap at given offset
    auto setRop = [&](uint32_t off, uint32_t rop) {
        if (rop > 255) return;
        uint32_t d = rop >> 5, b = rop & 31;
        uint32_t wordOff = off + d * sizeof(uint32_t);
        if (d < 8 && wordOff + sizeof(uint32_t) <= dwCapSize) {
            *(uint32_t*)(ptr + wordOff) |= (1u << b);
        }
    };
    auto fillRops = [&](uint32_t off) {
        // Common GDI ROP3 codes used by DirectDraw
        setRop(off, 0x00); // BLACKNESS
        setRop(off, 0x11); // NOTSRCERASE
        setRop(off, 0x22); // NOTSRCCOPY
        setRop(off, 0x33); // SRCERASE
        setRop(off, 0x44); // DSTINVERT
        setRop(off, 0x55); // PATINVERT
        setRop(off, 0x66); // SRCINVERT
        setRop(off, 0x77); // SRCPAINT
        setRop(off, 0x88); // MERGEPAINT
        setRop(off, 0x99); // NOTSRCCOPY (redundant but safe)
        setRop(off, 0xAA); // SRCAND
        setRop(off, 0xBB); // MERGECOPY
        setRop(off, 0xCC); // SRCCOPY
        setRop(off, 0xDD); // SRCPAINT (redundant but safe)
        setRop(off, 0xEE); // NOTMIRRORSRCCOPY (Win2K+)
        setRop(off, 0xFF); // WHITENESS
    };

    // --- dwCaps (offset 4) ---
    // Software renderer caps: Blt, ColorFill, Stretch, GDI, Palette,
    // ReadScanline, ColorKey, Clip, SysMem, BltFlip, DonotWait
    uint32_t caps = 0x00000001 | 0x00000004 | 0x00000008 | 0x00000010 | 0x00000020 |
                    0x00000040 | 0x00000800 | 0x00002000 | 0x00008000 |
                    0x00040000 | 0x00200000 | 0x00800000 | 0x20000000;
    write32(4, caps);

    // --- dwCaps2 (offset 8) ---
    // CERTIFIED, CANRENDERWINDOWED, WIDESURFACES, CANMANAGERESOURCE. Vendor
    // drivers report CERTIFIED; without it some games warn about uncertified
    // DirectX drivers at startup.
    write32(8, 0x00000001 | 0x00080000 | 0x00008000 | 0x00000800);

    // --- dwCKeyCaps (offset 12) --- SrcBlt + DestBlt
    write32(12, 0x00000200 | 0x00000001);

    // --- dwFXCaps (offset 16) --- StretchX + StretchY
    write32(16, 0x00004000 | 0x00008000);

    // --- dwFXAlphaCaps (offset 20) --- no alpha
    write32(20, 0);

    // --- dwPalCaps (offset 24) --- 8-bit, Allow256, Initialize, PrimarySurface
    write32(24, kDDPCAPS_8BIT | kDDPCAPS_ALLOW256 | 0x00000008 | 0x00000010);

    // --- dwSVCaps (offset 28) --- no stereo
    write32(28, 0);

    // --- Alpha fields (offsets 32-52) ---
    for (int i = 32; i <= 52; i += 4) write32(i, 0);
    // --- dwZBufferBitDepths (offset 56): DDBD_16 | DDBD_24 | DDBD_32 ---
    write32(56, 0x400 | 0x200 | 0x100);

    // Surface types the device can create (DDSCAPS_*): back/front buffer,
    // complex, flip, offscreen plain, palette, primary, system and video
    // memory, texture, 3D device, visible, Z-buffer, mipmap. A 3D driver
    // reports these; Dinosaur World's DX7 display module rejects a device
    // whose ddsCaps lacks ZBUFFER and MIPMAP.
    const uint32_t surfaceCaps = 0x00000004 | 0x00000008 | 0x00000010 | 0x00000020 | 0x00000040 |
                                 0x00000100 | 0x00000200 | 0x00000800 | 0x00001000 | 0x00002000 |
                                 0x00004000 | 0x00008000 | 0x00020000 | 0x00400000;

    // --- dwVidMemTotal / Free (offsets 60, 64) ---
    write32(60, 128 * 1024 * 1024);
    write32(64, 128 * 1024 * 1024);

    // --- Overlays (68-76), FourCCs (72-76), Alignment (80-96) ---
    write32(68, 0);  // dwMaxVisibleOverlays
    write32(72, 0);  // dwCurrVisibleOverlays
    write32(76, 0);  // dwNumFourCCCodes
    write32(80, 1);  // dwAlignBoundarySrc
    write32(84, 1);  // dwAlignSizeSrc
    write32(88, 1);  // dwAlignBoundaryDest
    write32(92, 1);  // dwAlignSizeDest
    write32(96, 1);  // dwAlignStrideAlign

    // --- dwRops[8] (offset 100-131) ---
    fillRops(100);

    // --- ddsOldCaps (132): the DDSCAPS every DDCAPS version carries ---
    write32(132, surfaceCaps);
    // Overlay/video/codec stretch (136-156) and dwReserved1-3 (160-171) stay
    // zero. That ends the DX1 layout.

    // --- DX3+: SVB (172), VSB (216), SSB (260) caps + ROPs ---
    if (dwCapSize >= CAPS_DX3) {
        for (uint32_t off : {172u, 216u, 260u}) {
            write32(off, caps);
            write32(off + 4, 0x00000200 | 0x00000001);
            write32(off + 8, 0x00004000 | 0x00008000);
            fillRops(off + 12);
        }
    }

    // --- DX5+: video ports (304-308), dwSVBCaps2 (312), NLVB (316-363) ---
    if (dwCapSize >= CAPS_DX5) {
        write32(312, 0x00080000 | 0x00008000 | 0x00000800); // dwSVBCaps2
        write32(316, caps);                                 // dwNLVBCaps
        write32(324, 0x00000200 | 0x00000001);
        write32(328, 0x00004000 | 0x00008000);
        fillRops(332);
    }

    // --- DX6/7: DDSCAPS2 ddsCaps (364-379); dwCaps2/3/4 stay zero ---
    if (dwCapSize >= CAPS_DX7) write32(364, surfaceCaps);

    LOG_INFO << "[DDrawCaps] dwSize=" << dwCapSize
             << " caps=0x" << std::hex << caps
             << " caps2=0x" << *(uint32_t*)(ptr + 8)
             << " ckey=0x" << *(uint32_t*)(ptr + 12)
             << " fx=0x" << *(uint32_t*)(ptr + 16)
             << " pal=0x" << *(uint32_t*)(ptr + 24)
             << std::dec << std::endl;
}
void DDrawInternal::RegisterPalette(uint32_t guestAddr, const InternalPalette& palette) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    s_palettes[guestAddr] = palette;
}
bool DDrawInternal::GetPalette(uint32_t guestAddr, InternalPalette& palette) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    auto it = s_palettes.find(guestAddr);
    if (it != s_palettes.end()) {
        palette = it->second;
        return true;
    }
    return false;
}
bool DDrawInternal::GetAnyPalette(InternalPalette& palette) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    if (!s_palettes.empty()) {
        palette = s_palettes.begin()->second;
        return true;
    }
    return false;
}
void DDrawInternal::UpdatePalette(uint32_t guestAddr, const InternalPalette& palette) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    s_palettes[guestAddr] = palette;
}
void DDrawInternal::RegisterClipper(uint32_t guestAddr, const InternalClipper& clipper) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    s_clippers[guestAddr] = clipper;
}
InternalClipper* DDrawInternal::GetClipper(uint32_t guestAddr) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    auto it = s_clippers.find(guestAddr);
    return (it != s_clippers.end()) ? &it->second : nullptr;
}
uint32_t DDrawInternal::ClipperAddRef(uint32_t guestAddr) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    auto it = s_clippers.find(guestAddr);
    if (it != s_clippers.end()) {
        it->second.refCount++;
        return it->second.refCount;
    }
    return 0;
}
uint32_t DDrawInternal::ClipperRelease(uint32_t guestAddr) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    auto it = s_clippers.find(guestAddr);
    if (it != s_clippers.end()) {
        if (it->second.refCount > 0) it->second.refCount--;
        uint32_t ref = it->second.refCount;
        if (ref == 0) {
            LOG_INFO << "[DDrawClipper] Freeing clipper 0x" << std::hex << guestAddr << std::dec << std::endl;
            s_clippers.erase(it);
        }
        return ref;
    }
    return 0;
}
// The reference count lives in guest memory at palette+4 so the guest's inline
// AddRef/Release stubs (palette.cpp) can run without a VM exit; KQ8 makes ~600 of
// each per frame.
uint32_t DDrawInternal::PaletteAddRef(uint32_t guestAddr) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    auto it = s_palettes.find(guestAddr);
    if (it != s_palettes.end() && s_engine) {
        const uint32_t ref = s_engine->Read32(guestAddr + 4) + 1;
        s_engine->Write32(guestAddr + 4, ref);
        LOG_INFO << "[DDrawPalette] AddRef pal=0x" << std::hex << guestAddr
                 << " ref=" << std::dec << ref << std::endl;
        return ref;
    }
    LOG_INFO << "[DDrawPalette] AddRef FAILED: palette 0x" << std::hex << guestAddr << " not found" << std::dec << std::endl;
    return 0;
}
uint32_t DDrawInternal::PaletteRelease(uint32_t guestAddr) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    auto it = s_palettes.find(guestAddr);
    if (it != s_palettes.end() && s_engine) {
        uint32_t ref = s_engine->Read32(guestAddr + 4);
        if (ref > 0) {
            ref--;
            s_engine->Write32(guestAddr + 4, ref);
        }
        LOG_INFO << "[DDrawPalette] Release pal=0x" << std::hex << guestAddr
                 << " ref=" << std::dec << ref << std::endl;
        if (ref == 0) {
            LOG_INFO << "[DDrawPalette] Freeing palette 0x" << std::hex << guestAddr << std::dec << std::endl;
            const uint32_t held = it->second.heldDDraw;
            s_palettes.erase(it);
            if (held) DDraw::MyDD_Release((void*)(uintptr_t)held);
        }
        return ref;
    }
    LOG_INFO << "[DDrawPalette] Release FAILED: palette 0x" << std::hex << guestAddr << " not found" << std::dec << std::endl;
    return 0;
}

} // namespace DDraw
