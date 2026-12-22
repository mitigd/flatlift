#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "surface_main.h"
#include "ddraw_internal.h"
#include "d3d_internal.h"
#include "boundary.hpp"
#include "diagnostics/log.h"
#include <iostream>
#include <array>
#include <cstring>
#include <cstdint>
#include <stdint.h>
#include "ddraw_errors.h"
#include "diagnostics/PerfCounters.h"
#include <cstdio>
#include <cstdlib>

namespace DDraw {

// Host-only fullscreen composes at (0,0). Ordinary windowed primaries retain
// screen coordinates for both blits and locks; the presenter crops the client.
static void AdjustPrimaryWindowedCoords(const InternalSurface* dest, int32_t& dstX, int32_t& dstY) {
    if (!dest || !dest->isPrimary || !User32::s_desktop || DDraw::s_ddrawHwnd == 0) return;
    VirtualWindow* win = User32::s_desktop->GetWindow(DDraw::s_ddrawHwnd);
    if (win && win->parentHandle == 0 && win->hostFullscreenOverride) {
        // Use guest-visible client insets (forRender=false) to match ClientToScreen,
        // even when hostFullscreenOverride hides the rendered non-client chrome.
        const Desktop::NcLayout nc = User32::s_desktop->NonClientLayout(*win);
        dstX -= (win->rect.x + nc.client.left);
        dstY -= (win->rect.y + nc.client.top);
    }
}

// A Blt to a flip-chain primary is left for the next Flip to present, unless
// the guest has stopped flipping and now copies frames to the front buffer
// itself. Ancient Evil (ddw16.dll) flips a few frames, then switches to
// back-buffer -> primary Blts for the rest of the game.
static bool ShouldPresentPrimaryBlt(const InternalSurface* surface) {
    if (!surface || !surface->isPrimary) return false;
    if (surface->backBufferAddr == 0) return true;
    constexpr uint64_t kFlipIdleMs = 250;
    uint64_t lastFlip = DDrawSurfaceInternal::GetLastPrimaryFlipTicks();
    return lastFlip == 0 || SDL_GetTicks() - lastFlip > kFlipIdleMs;
}

struct ClipRect {
    int32_t left, top, right, bottom;
};

// Blt/BltFast between DXT surfaces: blocks can only move whole, so copy the full
// surface between matching formats and sizes and refuse anything else.
static int CopyCompressedSurface(InternalSurface* dest, InternalSurface* src) {
    if (dest->fourCC != src->fourCC || dest->width != src->width || dest->height != src->height)
        return 0x80004001; // DDERR_UNSUPPORTED
    auto* engine = DDraw::Host::GetEngine();
    uint8_t* dstBase = engine ? engine->GetPointer(dest->guestBufferAddr) : nullptr;
    const uint8_t* srcBase = engine ? engine->GetPointer(src->guestBufferAddr) : nullptr;
    if (!dstBase || !srcBase) return 0x80004005;
    std::memmove(dstBase, srcBase, DxtLinearSize(dest->fourCC, dest->width, dest->height));
    dest->uniquenessValue++;
    return 0;
}

static std::vector<ClipRect> GetClipList(InternalSurface* dest) {
    std::vector<ClipRect> list;
    if (dest->clipperAddr != 0) {
        InternalClipper* clipper = DDrawInternal::GetClipper(dest->clipperAddr);
        if (clipper) {
            if (clipper->clipRectCountActual > 0) {
                for (uint32_t i = 0; i < clipper->clipRectCountActual; ++i) {
                    list.push_back({
                        clipper->clipRects[i * 4 + 0],
                        clipper->clipRects[i * 4 + 1],
                        clipper->clipRects[i * 4 + 2],
                        clipper->clipRects[i * 4 + 3]
                    });
                }
                return list;
            }
        }
    }
    list.push_back({ 0, 0, (int32_t)dest->width, (int32_t)dest->height });
    return list;
}

// Blt from a YUV FOURCC surface: converts (BT.601, video range) and stretches
// into a 16 or 32bpp RGB destination; between YUV surfaces only a whole-surface
// copy of the same format and size. No clipper, colour key or effects.
static int YuvBlt(InternalSurface* dest, InternalSurface* src, void* lpDestRect, void* lpSrcRect) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    uint8_t* dstBase = engine ? engine->GetPointer(dest->guestBufferAddr) : nullptr;
    const uint8_t* srcBase = engine ? engine->GetPointer(src->guestBufferAddr) : nullptr;
    if (!dstBase || !srcBase) return 0x80004005;
    if (dest->yuvFourCC) {
        if (dest->yuvFourCC != src->yuvFourCC || dest->width != src->width || dest->height != src->height)
            return 0x80004001; // DDERR_UNSUPPORTED
        const size_t bytes = (size_t)src->pitch * src->height * (IsPlanarYuv(src->yuvFourCC) ? 3 : 2) / 2;
        std::memmove(dstBase, srcBase, bytes);
        dest->uniquenessValue++;
        return 0;
    }
    if (!src->yuvFourCC || (dest->bpp != 16 && dest->bpp != 32)) return 0x80004001; // DDERR_UNSUPPORTED

    auto readRect = [&](void* p, int32_t r[4], uint32_t w, uint32_t h) {
        r[0] = 0; r[1] = 0; r[2] = (int32_t)w; r[3] = (int32_t)h;
        if (const int32_t* g = p ? (const int32_t*)engine->GetPointer((uint32_t)(uintptr_t)p) : nullptr)
            std::memcpy(r, g, 16);
    };
    int32_t sr[4], dr[4];
    readRect(lpSrcRect, sr, src->width, src->height);
    readRect(lpDestRect, dr, dest->width, dest->height);
    if (sr[0] < 0 || sr[1] < 0 || sr[2] > (int32_t)src->width || sr[3] > (int32_t)src->height ||
        dr[0] < 0 || dr[1] < 0 || dr[2] > (int32_t)dest->width || dr[3] > (int32_t)dest->height ||
        sr[2] <= sr[0] || sr[3] <= sr[1] || dr[2] <= dr[0] || dr[3] <= dr[1])
        return DDERR_INVALIDRECT;

    const uint32_t fcc = src->yuvFourCC, pitch = src->pitch, H = src->height;
    auto sample = [&](uint32_t x, uint32_t y, int& Y, int& U, int& V) {
        if (fcc == kFourCC_YUY2 || fcc == kFourCC_UYVY) {
            const uint8_t* m = srcBase + (size_t)y * pitch + (x & ~1u) * 2; // one macropixel: 2 pixels
            const bool uyvy = fcc == kFourCC_UYVY;
            Y = m[(uyvy ? 1 : 0) + (x & 1) * 2];
            U = m[uyvy ? 0 : 1];
            V = m[uyvy ? 2 : 3];
        } else {
            Y = srcBase[(size_t)y * pitch + x];
            const uint8_t* chroma = srcBase + (size_t)pitch * H;
            if (fcc == kFourCC_NV12) {
                const uint8_t* c = chroma + (size_t)(y / 2) * pitch + (x / 2) * 2;
                U = c[0];
                V = c[1];
            } else { // YV12: V plane, then U, each pitch/2 wide and H/2 high
                const size_t off = (size_t)(y / 2) * (pitch / 2) + x / 2;
                V = chroma[off];
                U = chroma[(size_t)(H / 2) * (pitch / 2) + off];
            }
        }
    };
    auto clamp8 = [](double v) { return (uint32_t)std::min(255.0, std::max(0.0, v + 0.5)); };
    const int32_t dw = dr[2] - dr[0], dh = dr[3] - dr[1], sw = sr[2] - sr[0], sh = sr[3] - sr[1];
    for (int32_t y = 0; y < dh; ++y) {
        const uint32_t sy = sr[1] + (uint32_t)((int64_t)y * sh / dh);
        uint8_t* row = dstBase + (size_t)(dr[1] + y) * dest->pitch;
        for (int32_t x = 0; x < dw; ++x) {
            const uint32_t sx = sr[0] + (uint32_t)((int64_t)x * sw / dw);
            int Y, U, V;
            sample(sx, sy, Y, U, V);
            const double c = 1.164383 * (Y - 16), d = U - 128, e = V - 128;
            const uint32_t R = clamp8(c + 1.596027 * e);
            const uint32_t G = clamp8(c - 0.391762 * d - 0.812968 * e);
            const uint32_t B = clamp8(c + 2.017232 * d);
            if (dest->bpp == 32) {
                ((uint32_t*)row)[dr[0] + x] = (R << 16) | (G << 8) | B;
            } else {
                const bool is555 = dest->gBitMask == 0x03E0;
                ((uint16_t*)row)[dr[0] + x] = is555 ? (uint16_t)(((R >> 3) << 10) | ((G >> 3) << 5) | (B >> 3))
                                                    : (uint16_t)(((R >> 3) << 11) | ((G >> 2) << 5) | (B >> 3));
            }
        }
    }
    if (ShouldPresentPrimaryBlt(dest)) dest->MarkDirty();
    dest->uniquenessValue++;
    return 0;
}

namespace {
// The bits of a colour key that a surface's pixels can hold. A key is compared per
// channel, so bits outside the pixel are ignored: a 16-bit key passed sign-extended
// (0xFFFFF81F) keys 0xF81F. Only narrower-than-32-bit surfaces are trimmed, where the
// extra bits could never match a pixel anyway.
uint32_t ColorKeyBits(const InternalSurface* s) {
    if (s->bpp == 8) return 0xFFu;
    if (s->bpp == 16 || s->bpp == 24) {
        const uint32_t channels = s->rBitMask | s->gBitMask | s->bBitMask;
        const uint32_t width = s->bpp == 16 ? 0xFFFFu : 0xFFFFFFu;
        return channels ? (channels & width) : width;
    }
    return 0xFFFFFFFFu;
}
}  // namespace

int DDrawSurfaceInternal::Blt(uint32_t guestDestSurfAddr, void* lpDestRect, uint32_t guestSrcSurfAddr, void* lpSrcRect, uint32_t dwFlags, void* lpDDBltFx) {
    DDrawInternal::ServiceHostEvents();
    std::unique_lock<std::recursive_mutex> lock(DDrawInternal::GetMutex());

    InternalSurface* dest = GetSurface(guestDestSurfAddr);
    InternalSurface* src = GetSurface(guestSrcSurfAddr);
    // A copy into a render target whose frame is still on the GPU may be done there
    // (D3DInternal::TryGpuBlt, just before the copy kernel). Reading the frame back waits
    // until the Blt turns out to need the CPU: every path below that touches the
    // destination's memory calls materializeDest() first.
    bool destMaterialized = !(src && D3DInternal::IsGpuBltTarget(guestDestSurfAddr));
    auto materializeDest = [&] {
        if (destMaterialized) return;
        destMaterialized = true;
        D3DInternal::OnRenderTargetAccess(guestDestSurfAddr);
    };
    if (destMaterialized) D3DInternal::OnRenderTargetAccess(guestDestSurfAddr);
    if (src) D3DInternal::OnRenderTargetAccess(guestSrcSurfAddr);

    if (!dest) {
        LOG_INFO << "[DDrawSurfaceInternal] Blt: Dest surface 0x" << std::hex << guestDestSurfAddr << " not found" << std::dec << std::endl;
        return 0x80004005;
    }
    if (src && (dest->ddsCaps & 0x00020000 /*DDSCAPS_ZBUFFER*/)) {
        int32_t y1 = 0, y2 = (int32_t)dest->height;
        if (lpDestRect && s_engine) {
            if (const int32_t* r = (const int32_t*)s_engine->GetPointer((uint32_t)(uintptr_t)lpDestRect)) {
                y1 = r[1];
                y2 = r[3];
            }
        }
        D3DInternal::OnDepthWrite(guestDestSurfAddr, y1, y2);
    }

    // ================================================================
    // Phase 1: Validation — surface lookup, lost check, DONOTWAIT
    // ================================================================
    if (dest->isLost || (src && src->isLost)) {
        LOG_INFO << "[DDrawSurfaceInternal] Blt FAILED: surface is lost" << std::endl;
        return DDERR_SURFACELOST;
    }

    // DDBLT_DONOTWAIT = 0x08000000: return WASSTILLDRAWING if surface busy
    constexpr uint32_t DDBLT_DONOTWAIT = 0x08000000;
    if (dwFlags & DDBLT_DONOTWAIT) {
        if (dest->locked || (src && src->locked)) {
            LOG_INFO << "[DDrawSurfaceInternal] Blt DONOTWAIT: surface busy, returning WASSTILLDRAWING" << std::endl;
            return DDERR_WASSTILLDRAWING;
        }
    }

    // A clipper without a window or a clip list clips everything away: Windows
    // fails the Blt (test_clipper_blt).
    if (dest->clipperAddr) {
        const InternalClipper* c = DDrawInternal::GetClipper(dest->clipperAddr);
        if (c && !c->hasHwnd && c->clipRectCountActual == 0) return DDERR_NOCLIPLIST;
    }

    if (src && (dest->fourCC || src->fourCC || dest->yuvFourCC || src->yuvFourCC)) materializeDest();
    if (src && (dest->fourCC || src->fourCC)) return CopyCompressedSurface(dest, src);
    if (src && (dest->yuvFourCC || src->yuvFourCC)) return YuvBlt(dest, src, lpDestRect, lpSrcRect);

    auto validRect = [&](void* guestRect, uint32_t w, uint32_t h, bool checkBounds) -> bool {
        if (!guestRect || !s_engine) return true;
        const uint8_t* rPtr = s_engine->GetPointer((uint32_t)(uintptr_t)guestRect);
        if (!rPtr) return false;
        const int32_t left = *(const int32_t*)(rPtr + 0);
        const int32_t top = *(const int32_t*)(rPtr + 4);
        const int32_t right = *(const int32_t*)(rPtr + 8);
        const int32_t bottom = *(const int32_t*)(rPtr + 12);
        if (left >= right || top >= bottom) return false;
        if (checkBounds && (left < 0 || top < 0 || right > (int32_t)w || bottom > (int32_t)h)) return false;
        return true;
    };
    // Without a source only a fill (COLORFILL, DEPTHFILL, ROP) can blit; Windows
    // rejects anything else before looking at the rects (test_blt).
    constexpr uint32_t kSourcelessOps = 0x400 /*COLORFILL*/ | 0x02000000 /*DEPTHFILL*/ | 0x20000 /*ROP*/;
    if (!src && !(dwFlags & kSourcelessOps)) return DDERR_INVALIDPARAMS;
    // Fills and ROPs take their colour, depth or code from a DDBLTFX; a fill
    // never takes a source surface, and COLORFILL with ROP is not a blit.
    // All of this before the rects (test_color_fill).
    {
        const bool fill = (dwFlags & (0x400 | 0x02000000)) != 0;
        if ((fill || (dwFlags & 0x20000)) && !lpDDBltFx) return DDERR_INVALIDPARAMS;
        if ((dwFlags & 0x400) && (dwFlags & 0x20000)) return DDERR_INVALIDPARAMS;
        if (fill && guestSrcSurfAddr) return DDERR_INVALIDPARAMS;
        if ((dwFlags & 0x400) && dest->fourCC) return 0x80004001; // E_NOTIMPL: no colour fill of DXTn
    }
    if (!validRect(lpDestRect, dest->width, dest->height, dest->clipperAddr == 0)) {
        return DDERR_INVALIDRECT;
    }
    if (src && !validRect(lpSrcRect, src->width, src->height, true)) {
        return DDERR_INVALIDRECT;
    }

    // Log the Blt call
    LOG_INFO << "[DDrawDiag] Blt dstHostId=" << dest->hostId << " dstGuest=0x" << std::hex << guestDestSurfAddr
              << " srcHostId=" << std::dec << (src ? src->hostId : -1) << " srcGuest=0x" << std::hex << (src ? guestSrcSurfAddr : 0)
              << " " << (dest->isPrimary ? "PRIMARY" : "") << " " << (src ? "" : "COLORFILL")
              << " flags=0x" << dwFlags
              << std::dec << std::endl;
    LOG_INFO << "[DDrawSurfaceInternal] Blt Dest=0x" << std::hex << guestDestSurfAddr
              << " (Primary=" << dest->isPrimary << " BackBuf=" << dest->isBackBuffer << " w=" << dest->width << " h=" << dest->height << ")"
              << " Src=0x" << (src ? guestSrcSurfAddr : 0)
              << (src ? "" : " (COLORFILL?)")
              << " Flags=0x" << dwFlags << std::dec << std::endl;

    // Handle DDBLT_COLORFILL (0x400) - fill with solid color, no source needed
    // === Phase 2: Color Fill (DDBLT_COLORFILL) ===
    bool hasOverrideFillColor = false;
    uint32_t overrideFillColor = 0;
colorfill:
    if ((dwFlags & 0x400) && !src) {
        materializeDest(); // a ROP WHITENESS/BLACKNESS fill: the source was dropped above
        // COLORFILL on Z-buffer surface → DDERR_INVALIDPARAMS (DDBLT_ROP BLACKNESS/WHITENESS is allowed)
        constexpr uint32_t DDSCAPS_ZBUFFER = 0x00020000;
        if (!hasOverrideFillColor && (dest->ddsCaps & DDSCAPS_ZBUFFER)) {
            LOG_INFO << "[DDrawSurfaceInternal] Blt COLORFILL on Z-buffer: DDERR_INVALIDPARAMS" << std::endl;
            return DDERR_INVALIDPARAMS;
        }
        uint32_t fillColor = 0;
        if (hasOverrideFillColor) {
            fillColor = overrideFillColor;
        } else if (lpDDBltFx && s_engine) {
            uint8_t* fxPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpDDBltFx);
            if (fxPtr) {
                fillColor = *(uint32_t*)(fxPtr + 80); // dwFillColor at offset 80
            }
        }

        // Parse destination rect
        int32_t dstX = 0, dstY = 0, dstW = (int32_t)dest->width, dstH = (int32_t)dest->height;
        if (lpDestRect && s_engine) {
            uint8_t* rPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpDestRect);
            if (rPtr) {
                dstX = *(int32_t*)(rPtr + 0);
                dstY = *(int32_t*)(rPtr + 4);
                int32_t rRight = *(int32_t*)(rPtr + 8);
                int32_t rBottom = *(int32_t*)(rPtr + 12);
                dstW = rRight - dstX;
                dstH = rBottom - dstY;
            }
        }

        AdjustPrimaryWindowedCoords(dest, dstX, dstY);

        uint8_t* dstBase = s_engine->GetPointer(dest->guestBufferAddr);
        if (!dstBase) return 0x80004005;

        std::vector<ClipRect> clipList = GetClipList(dest);
        for (const auto& r : clipList) {
            // Intersect destination rect with clip rect
            int32_t clipDstLeft = std::max(dstX, r.left);
            int32_t clipDstTop = std::max(dstY, r.top);
            int32_t clipDstRight = std::min(dstX + dstW, r.right);
            int32_t clipDstBottom = std::min(dstY + dstH, r.bottom);

            // Clip to surface bounds
            int32_t clipX = std::max(0, clipDstLeft);
            int32_t clipY = std::max(0, clipDstTop);
            int32_t clipW = std::min((int32_t)dest->width, clipDstRight) - clipX;
            int32_t clipH = std::min((int32_t)dest->height, clipDstBottom) - clipY;

            if (clipW <= 0 || clipH <= 0) continue;

            LOG_INFO << "[DDrawSurfaceInternal] Blt COLORFILL: color=0x" << std::hex << fillColor
                      << " rect=(" << std::dec << clipX << "," << clipY << "," << clipW << "," << clipH << ")" << std::endl;

            if (dest->bpp == 16) {
                uint16_t fillColor16 = (uint16_t)fillColor;
                for (int32_t row = 0; row < clipH; row++) {
                    uint16_t* dstRow = (uint16_t*)(dstBase + (clipY + row) * dest->pitch + clipX * 2);
                    for (int32_t col = 0; col < clipW; col++) {
                        dstRow[col] = fillColor16;
                    }
                }
            } else if (dest->bpp == 32) {
                for (int32_t row = 0; row < clipH; row++) {
                    uint32_t* dstRow = (uint32_t*)(dstBase + (clipY + row) * dest->pitch + clipX * 4);
                    for (int32_t col = 0; col < clipW; col++) {
                        dstRow[col] = fillColor;
                    }
                }
            } else if (dest->bpp == 8) {
                uint8_t fillColor8 = (uint8_t)fillColor;
                for (int32_t row = 0; row < clipH; row++) {
                    uint8_t* dstRow = dstBase + (clipY + row) * dest->pitch + clipX;
                    std::memset(dstRow, fillColor8, clipW);
                }
            }
        }

        // Sync to internal buffer
        if (!dest->pixels.empty()) {
            std::memcpy(dest->pixels.data(), dstBase, dest->pixels.size());
        }
        dest->uniquenessValue++;

        // Render if primary
        if (dest->isPrimary) {
           if (ShouldPresentPrimaryBlt(dest)) {
               LOG_INFO << "[DDrawSurfaceInternal] Blt COLORFILL to Primary - Triggering Render" << std::endl;
               dest->MarkDirty();
               if (DDraw::ShouldPresentDirectDrawNow(false)) {
                   DDraw::RenderDirectDrawFrame();
               }
           } else {
               LOG_INFO << "[DDrawSurfaceInternal] Blt COLORFILL to Primary - Flip-chain deferred" << std::endl;
           }
        }

        return 0; // DD_OK
    }

    // === Phase 2b: Depth Fill (DDBLT_DEPTHFILL) ===
    // DDBLT_DEPTHFILL = 0x02000000: Z-buffer clear
    constexpr uint32_t DDBLT_DEPTHFILL = 0x02000000;
    if (dwFlags & DDBLT_DEPTHFILL) {
        constexpr uint32_t DDSCAPS_ZBUFFER = 0x00020000;
        if (!(dest->ddsCaps & DDSCAPS_ZBUFFER)) {
            LOG_INFO << "[DDrawSurfaceInternal] Blt DEPTHFILL on non-Z-buffer: DDERR_INVALIDPARAMS" << std::endl;
            return DDERR_INVALIDPARAMS;
        }
        // Tomb Raider II clears its z-buffer this way every frame instead of through the
        // viewport. Fill the guest memory and clear the depth image of any device
        // rendering with this z-buffer (GPU depth never reaches guest memory).
        uint32_t fillDepth = 0;
        if (lpDDBltFx && s_engine) {
            if (uint8_t* fxPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpDDBltFx))
                fillDepth = *(uint32_t*)(fxPtr + 80); // dwFillDepth
        }
        int32_t x1 = 0, y1 = 0, x2 = (int32_t)dest->width, y2 = (int32_t)dest->height;
        if (lpDestRect && s_engine) {
            if (uint8_t* rPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpDestRect)) {
                x1 = std::max(0, *(int32_t*)(rPtr + 0));
                y1 = std::max(0, *(int32_t*)(rPtr + 4));
                x2 = std::min((int32_t)dest->width, *(int32_t*)(rPtr + 8));
                y2 = std::min((int32_t)dest->height, *(int32_t*)(rPtr + 12));
            }
        }
        uint8_t* dstBase = dest->guestBufferAddr ? s_engine->GetPointer(dest->guestBufferAddr) : nullptr;
        if (dstBase && x2 > x1 && y2 > y1) {
            for (int32_t y = y1; y < y2; y++) {
                uint8_t* row = dstBase + (size_t)y * dest->pitch;
                if (dest->bpp == 16) {
                    for (int32_t x = x1; x < x2; x++) ((uint16_t*)row)[x] = (uint16_t)fillDepth;
                } else if (dest->bpp == 32) {
                    for (int32_t x = x1; x < x2; x++) ((uint32_t*)row)[x] = fillDepth;
                } else if (dest->bpp == 24) {
                    for (int32_t x = x1; x < x2; x++) std::memcpy(row + x * 3, &fillDepth, 3);
                }
            }
            if (dest->pixels.size() >= (size_t)dest->height * dest->pitch)
                std::memcpy(dest->pixels.data(), dstBase, (size_t)dest->height * dest->pitch);
            dest->uniquenessValue++;
            D3DInternal::OnDepthFill(guestDestSurfAddr, x1, y1, x2, y2, fillDepth);
        }
        LOG_INFO << "[DDrawSurfaceInternal] Blt DEPTHFILL depth=0x" << std::hex << fillDepth << std::dec
                 << " rect=(" << x1 << "," << y1 << "," << x2 << "," << y2 << ")" << std::endl;
        return 0; // DD_OK
    }

    // === Phase 3: Flag Validation (DDROPS, OVERRIDE, unsupported, ROP) ===

    // DDBLT_DDROPS = 0x00001000: uses dwDDROP field, not supported
    constexpr uint32_t DDBLT_DDROPS = 0x00001000;
    if (dwFlags & DDBLT_DDROPS) {
        LOG_INFO << "[DDrawSurfaceInternal] Blt DDBLT_DDROPS: unsupported, returning DDERR_NORASTEROPHW" << std::endl;
        return DDERR_NORASTEROPHW;
    }

    // DDBLT_KEYSRCOVERRIDE requires fx!=NULL and no DDBLT_KEYSRC
    constexpr uint32_t DDBLT_KEYSRCOVERRIDE = 0x00010000;
    if ((dwFlags & DDBLT_KEYSRCOVERRIDE) && (!lpDDBltFx || (dwFlags & 0x8000 /* DDBLT_KEYSRC */))) {
        LOG_INFO << "[DDrawSurfaceInternal] Blt KEYSRCOVERRIDE: invalid params" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // DDBLT_KEYDESTOVERRIDE = 0x00004000: requires fx!=NULL and no DDBLT_KEYDEST
    constexpr uint32_t DDBLT_KEYDESTOVERRIDE = 0x00004000;
    if ((dwFlags & DDBLT_KEYDESTOVERRIDE) && (!lpDDBltFx || (dwFlags & 0x2000 /* DDBLT_KEYDEST */))) {
        LOG_INFO << "[DDrawSurfaceInternal] Blt KEYDESTOVERRIDE: invalid params" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // Strip unsupported alpha/Z flags (WINE strips these with a WARN).
    // Values from ddraw.h: DDBLT_ALPHADEST(0x1) | ALPHADESTCONSTOVERRIDE(0x2) |
    // ALPHADESTNEG(0x4) | ALPHADESTSURFACEOVERRIDE(0x8) | ALPHAEDGEBLEND(0x10) |
    // ALPHASRC(0x20) | ALPHASRCCONSTOVERRIDE(0x40) | ALPHASRCNEG(0x80) |
    // ALPHASRCSURFACEOVERRIDE(0x100) | ZBUFFER(0x80000) | ZBUFFERDESTCONSTOVERRIDE(0x100000) |
    // ZBUFFERDESTOVERRIDE(0x200000) | ZBUFFERSRCCONSTOVERRIDE(0x400000) | ZBUFFERSRCOVERRIDE(0x800000)
    constexpr uint32_t DDBLT_UNSUPPORTED_FLAGS =
          0x00000001  // DDBLT_ALPHADEST
        | 0x00000002  // DDBLT_ALPHADESTCONSTOVERRIDE
        | 0x00000004  // DDBLT_ALPHADESTNEG
        | 0x00000008  // DDBLT_ALPHADESTSURFACEOVERRIDE
        | 0x00000010  // DDBLT_ALPHAEDGEBLEND
        | 0x00000020  // DDBLT_ALPHASRC
        | 0x00000040  // DDBLT_ALPHASRCCONSTOVERRIDE
        | 0x00000080  // DDBLT_ALPHASRCNEG
        | 0x00000100  // DDBLT_ALPHASRCSURFACEOVERRIDE
        | 0x00080000  // DDBLT_ZBUFFER
        | 0x00100000  // DDBLT_ZBUFFERDESTCONSTOVERRIDE
        | 0x00200000  // DDBLT_ZBUFFERDESTOVERRIDE
        | 0x00400000  // DDBLT_ZBUFFERSRCCONSTOVERRIDE
        | 0x00800000; // DDBLT_ZBUFFERSRCOVERRIDE
    if (dwFlags & DDBLT_UNSUPPORTED_FLAGS) {
        uint32_t stripped = dwFlags & DDBLT_UNSUPPORTED_FLAGS;
        dwFlags &= ~DDBLT_UNSUPPORTED_FLAGS;
        LOG_INFO << "[DDrawSurfaceInternal] Blt: ignoring unsupported alpha/Z flags 0x"
                 << std::hex << stripped << std::dec << std::endl;
    }

    // DDBLT_ROP = 0x20000: apply ROP code from DDBLTFX
    constexpr uint32_t DDBLT_ROP = 0x00020000;
    if (dwFlags & DDBLT_ROP) {
        uint8_t ropCode = 0xCC; // SRCCOPY default
        if (lpDDBltFx && s_engine) {
            uint8_t* fxPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpDDBltFx);
            if (fxPtr) {
                // dwROP at offset 8 is a GDI raster op: the ROP3 index is byte 2
                // (SRCCOPY = 0x00CC0020, WHITENESS = 0x00FF0062, BLACKNESS = 0x00000042).
                // V-Rally copies every texture with SRCCOPY. Accept a bare index too.
                uint32_t rop = *(uint32_t*)(fxPtr + 8);
                if (rop > 0xFF) ropCode = (uint8_t)(rop >> 16);
                else ropCode = (rop == 0x42) ? 0x00 : (uint8_t)rop;
            }
        }
        // Only SRCCOPY(0xCC), WHITENESS(0xFF), BLACKNESS(0x00) supported
        if ((ropCode == 0xFF || ropCode == 0x00) && (dest->fourCC || dest->yuvFourCC)) {
            return DDERR_NORASTEROPHW;
        }
        if (ropCode == 0xFF /* WHITENESS */) {
            dwFlags &= ~DDBLT_ROP;  // strip ROP, convert to COLORFILL
            dwFlags |= 0x400;       // DDBLT_COLORFILL
            hasOverrideFillColor = true;
            overrideFillColor = 0xFFFFFFFF;
            src = nullptr; // COLORFILL uses no source
            LOG_INFO << "[DDrawSurfaceInternal] Blt ROP WHITENESS → COLORFILL" << std::endl;
            // Re-run COLORFILL path
            goto colorfill;
        } else if (ropCode == 0x00 /* BLACKNESS */) {
            dwFlags &= ~DDBLT_ROP;
            dwFlags |= 0x400;       // DDBLT_COLORFILL
            hasOverrideFillColor = true;
            overrideFillColor = 0x00000000;
            src = nullptr;
            LOG_INFO << "[DDrawSurfaceInternal] Blt ROP BLACKNESS → COLORFILL" << std::endl;
            goto colorfill;
        } else if (ropCode != 0xCC) {
            LOG_INFO << "[DDrawSurfaceInternal] Blt ROP 0x" << std::hex << (int)ropCode
                     << " unsupported, returning DDERR_NORASTEROPHW" << std::dec << std::endl;
            return DDERR_NORASTEROPHW;
        }
        // ropCode == 0xCC (SRCCOPY): fall through to normal blit
    }

    // DDBLT_ALPHABLEND = 0x00100000: alpha blend using DDBLTFX
    constexpr uint32_t DDBLT_ALPHABLEND = 0x00100000;
    bool useAlphaBlend = (dwFlags & DDBLT_ALPHABLEND) != 0;
    uint32_t alphaValue = 255; // default fully opaque
    uint32_t alphaDDFXFlags = 0;
    if (useAlphaBlend) {
        LOG_INFO << "[DDrawSurfaceInternal] Blt DDBLT_ALPHABLEND set" << std::endl;
        if (lpDDBltFx && s_engine) {
            uint8_t* fxPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpDDBltFx);
            if (fxPtr) {
                // dwDDFX at offset 4 contains the alpha blend mode
                alphaDDFXFlags = *(uint32_t*)(fxPtr + 4);
                // DDBLTFX_ALPHABLEND_SRCALPHA = 0x1: constant source alpha
                // DDBLTFX_ALPHABLEND_DESTALPHA = 0x2: constant dest alpha
                // DDBLTFX_ALPHABLEND_SRCPIXELALPHA = 0x4: per-pixel source alpha
                // DDBLTFX_ALPHABLEND_DESTPIXELALPHA = 0x8: per-pixel dest alpha
                if (alphaDDFXFlags & 0x1) {
                    // dwAlphaSrcConst at offset 76 (union with lpDDSAlphaSrc)
                    alphaValue = *(uint8_t*)(fxPtr + 76);
                    LOG_INFO << "[DDrawSurfaceInternal] Alpha blend: SRCALPHA, alpha=" << (int)alphaValue << std::endl;
                } else if (alphaDDFXFlags & 0x2) {
                    // dwAlphaDestConst at offset 68 (union with lpDDSAlphaDest)
                    alphaValue = *(uint8_t*)(fxPtr + 68);
                    LOG_INFO << "[DDrawSurfaceInternal] Alpha blend: DESTALPHA, alpha=" << (int)alphaValue << std::endl;
                } else {
                    LOG_INFO << "[DDrawSurfaceInternal] Alpha blend: unknown mode, dwDDFX=0x" << std::hex << alphaDDFXFlags << std::dec << std::endl;
                }
            }
        }
    }

    // Mirror flags from DDBLTFX.dwDDFX, honored only with DDBLT_DDFX (0x800).
    // Radau im Bau passes a stale DDBLTFX with dwFlags=0 whose dwDDFX holds
    // MIRRORLEFTRIGHT|MIRRORUPDOWN; real DirectDraw ignores it, so must we.
    constexpr uint32_t DDBLT_DDFX = 0x00000800;
    bool mirrorLR = false, mirrorUD = false;
    if ((dwFlags & DDBLT_DDFX) && lpDDBltFx && s_engine) {
        uint8_t* fxPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpDDBltFx);
        if (fxPtr) {
            uint32_t ddfx = *(uint32_t*)(fxPtr + 4);  // dwDDFX at offset 4
            constexpr uint32_t DDBLTFX_MIRRORLEFTRIGHT = 0x00000002;
            constexpr uint32_t DDBLTFX_MIRRORUPDOWN    = 0x00000004;
            mirrorLR = (ddfx & DDBLTFX_MIRRORLEFTRIGHT) != 0;
            mirrorUD = (ddfx & DDBLTFX_MIRRORUPDOWN) != 0;
            if (mirrorLR || mirrorUD) {
                LOG_INFO << "[DDrawSurfaceInternal] Blt mirror: LR=" << mirrorLR << " UD=" << mirrorUD << std::endl;
            }
        }
    }
    bool useMirror = mirrorLR || mirrorUD;

    // === Phase 4: Source Setup & Clipping ===

    // For non-colorfill operations, source is required
    if (!src) return DDERR_INVALIDPARAMS;

    // Legacy 8-bit titles often attach the palette to only one surface in the
    // blit chain. Keep source and destination aligned so indexed blits render
    // against the same palette later when the primary is presented.
    if (dest->bpp == 8 && src->bpp == 8) {
        if (src->paletteAddr == 0 && dest->paletteAddr != 0) {
            src->paletteAddr = dest->paletteAddr;
            DDrawInternal::PaletteAddRef(src->paletteAddr);
            LOG_INFO << "[DDrawSurfaceInternal] Blt inherited source palette from dest: src=0x"
                     << std::hex << guestSrcSurfAddr << " pal=0x" << src->paletteAddr << std::dec << std::endl;
        } else if (dest->paletteAddr == 0 && src->paletteAddr != 0) {
            dest->paletteAddr = src->paletteAddr;
            DDrawInternal::PaletteAddRef(dest->paletteAddr);
            LOG_INFO << "[DDrawSurfaceInternal] Blt inherited dest palette from src: dest=0x"
                     << std::hex << guestDestSurfAddr << " pal=0x" << dest->paletteAddr << std::dec << std::endl;
        } else if (dest->paletteAddr == 0 && src->paletteAddr == 0) {
            InternalPalette anyPalette;
            if (DDrawInternal::GetAnyPalette(anyPalette)) {
                src->paletteAddr = anyPalette.guestObjAddr;
                DDrawInternal::PaletteAddRef(anyPalette.guestObjAddr);
                if (dest != src) {
                    dest->paletteAddr = anyPalette.guestObjAddr;
                    DDrawInternal::PaletteAddRef(anyPalette.guestObjAddr);
                }
                LOG_INFO << "[DDrawSurfaceInternal] Blt bound fallback palette to src=0x"
                         << std::hex << guestSrcSurfAddr << " dest=0x" << guestDestSurfAddr
                         << " pal=0x" << anyPalette.guestObjAddr << std::dec << std::endl;
            }
        }
    }

    // Bounds and Rects
    int32_t srcX = 0, srcY = 0, srcW = (int32_t)src->width, srcH = (int32_t)src->height;
    int32_t dstX = 0, dstY = 0, dstW = (int32_t)dest->width, dstH = (int32_t)dest->height;

    int32_t rawSrcLeft = 0, rawSrcTop = 0, rawSrcRight = 0, rawSrcBottom = 0;
    bool haveSrcRect = false;
    if (lpSrcRect && s_engine) {
        uint8_t* rPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpSrcRect);
        if (rPtr) {
            rawSrcLeft = *(int32_t*)(rPtr + 0);
            rawSrcTop = *(int32_t*)(rPtr + 4);
            rawSrcRight = *(int32_t*)(rPtr + 8);
            rawSrcBottom = *(int32_t*)(rPtr + 12);
            haveSrcRect = true;
            srcX = rawSrcLeft;
            srcY = rawSrcTop;
            srcW = rawSrcRight - srcX;
            srcH = rawSrcBottom - srcY;
        }
    }
    int32_t rawDstLeft = 0, rawDstTop = 0, rawDstRight = 0, rawDstBottom = 0;
    bool haveDstRect = false;
    if (lpDestRect && s_engine) {
        uint8_t* rPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpDestRect);
        if (rPtr) {
            rawDstLeft = *(int32_t*)(rPtr + 0);
            rawDstTop = *(int32_t*)(rPtr + 4);
            rawDstRight = *(int32_t*)(rPtr + 8);
            rawDstBottom = *(int32_t*)(rPtr + 12);
            haveDstRect = true;
            dstX = rawDstLeft;
            dstY = rawDstTop;
            dstW = rawDstRight - dstX;
            dstH = rawDstBottom - dstY;
        }
    }

    AdjustPrimaryWindowedCoords(dest, dstX, dstY);

    // Heroes II keeps composing the full 640x480 source into the original
    // 486x366 window rectangle after SetDisplayMode. That rectangle is the
    // active content area of the shared primary surface, not a letterboxed
    // presentation target. Remember it so the final GDI+DDraw image can be
    // scaled together after all primary-surface writes have landed.
    if (dest->isPrimary && src && User32::GetInstance() &&
        User32::GetInstance()->GetGameSettings().scalePrimaryContentToDisplayMode &&
        srcX == 0 && srcY == 0 && srcW == (int32_t)src->width &&
        srcH == (int32_t)src->height && dstX == 0 && dstY == 0) {
        if (dstW == (int32_t)dest->width && dstH == (int32_t)dest->height) {
            dest->presentationViewportWidth = 0;
            dest->presentationViewportHeight = 0;
        } else if (dstW > 0 && dstH > 0 &&
                   dstW <= (int32_t)dest->width && dstH <= (int32_t)dest->height &&
                   (uint64_t)dstW * 4 >= (uint64_t)dest->width * 3 &&
                   (uint64_t)dstH * 4 >= (uint64_t)dest->height * 3) {
            const uint64_t sourceAspect = (uint64_t)srcW * dest->height;
            const uint64_t destAspect = (uint64_t)dstW * dest->height;
            const uint64_t surfaceAspect = (uint64_t)dstH * dest->width;
            const uint64_t aspectError = destAspect > surfaceAspect
                ? destAspect - surfaceAspect : surfaceAspect - destAspect;
            if (aspectError * 100 <= sourceAspect * 2) {
                const bool changed = dest->presentationViewportWidth != (uint32_t)dstW ||
                                     dest->presentationViewportHeight != (uint32_t)dstH;
                dest->presentationViewportWidth = (uint32_t)dstW;
                dest->presentationViewportHeight = (uint32_t)dstH;
                if (changed) {
                    LOG_INFO << "[DDrawSurfaceInternal] Primary content viewport="
                             << dstW << "x" << dstH << " in mode surface="
                             << dest->width << "x" << dest->height << std::endl;
                }
            }
        }
    }

    // prevent division by zero
    if (dstW <= 0 || dstH <= 0 || srcW <= 0 || srcH <= 0) return 0;

    // Pace full-frame primary-surface Blts (windowed / DDSCL_NORMAL games that
    // never call Flip) to frameRateLimit when opted in by GameSettings.
    if (User32::GetInstance() &&
        User32::GetInstance()->GetGameSettings().pacePrimaryBlt &&
        dest->isPrimary && src && !src->isPrimary &&
        dstW >= 200 && dstH >= 150 && ShouldPresentPrimaryBlt(dest)) {
        lock.unlock();
        if (DDraw::WaitForFlipSlot()) return 0; // parked for frame limit; re-issued later
        lock.lock();
        dest = GetSurface(guestDestSurfAddr);
        src = GetSurface(guestSrcSurfAddr);
        if (!dest || !src) return 0;
    }

    // Clipping for Destination
    int32_t clipDstX = std::max(0, dstX);
    int32_t clipDstY = std::max(0, dstY);
    int32_t clipDstW = std::min((int32_t)dest->width, dstX + dstW) - clipDstX;
    int32_t clipDstH = std::min((int32_t)dest->height, dstY + dstH) - clipDstY;

    if (clipDstW <= 0 || clipDstH <= 0) return 0; // Nothing to do
    bool isScaling = (srcW != dstW) || (srcH != dstH);

    // Calculate scaling factors (16.16 fixed point)
    // We want to map destination pixels to source pixels.
    // ratio = srcDim / dstDim
    uint32_t ratioX = (uint32_t)((uint64_t)srcW * 65536 / dstW);
    uint32_t ratioY = (uint32_t)((uint64_t)srcH * 65536 / dstH);

    uint8_t* dstBase = s_engine->GetPointer(dest->guestBufferAddr);
    uint8_t* srcBase = s_engine->GetPointer(src->guestBufferAddr);
    if (!dstBase || !srcBase) return 0;

    // Color Key Flags
    // DDBLT_KEYSRC = 0x8000 / DDBLT_KEYDEST = 0x2000 use the surfaces' keys;
    // DDBLT_KEYSRCOVERRIDE = 0x10000 / DDBLT_KEYDESTOVERRIDE = 0x4000 take them
    // from DDBLTFX.ddckSrcColorkey (+92) / ddckDestColorkey (+84). WarGames draws
    // every sprite with KEYSRCOVERRIDE (magenta key).
    bool useColorKey = (dwFlags & 0x00008000) && src->hasCKSrcBlt;
    bool useDestColorKey = (dwFlags & 0x00002000) && dest->hasCKDestBlt;
    uint32_t srcKeyLow = src->ckSrcBltLow, srcKeyHigh = src->ckSrcBltHigh;
    uint32_t dstKeyLow = dest->ckDestBltLow, dstKeyHigh = dest->ckDestBltHigh;
    if ((dwFlags & 0x00014000) && lpDDBltFx && s_engine) {
        if (uint8_t* fxPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpDDBltFx)) {
            if (dwFlags & 0x00010000) {
                useColorKey = true;
                srcKeyLow = *(uint32_t*)(fxPtr + 92);
                srcKeyHigh = *(uint32_t*)(fxPtr + 96);
            }
            if (dwFlags & 0x00004000) {
                useDestColorKey = true;
                dstKeyLow = *(uint32_t*)(fxPtr + 84);
                dstKeyHigh = *(uint32_t*)(fxPtr + 88);
            }
        }
    }
    srcKeyLow &= ColorKeyBits(src);
    srcKeyHigh &= ColorKeyBits(src);
    dstKeyLow &= ColorKeyBits(dest);
    dstKeyHigh &= ColorKeyBits(dest);
    // A single-value key leaves dwColorSpaceHighValue at 0 or below the low value.
    if (srcKeyHigh < srcKeyLow) srcKeyHigh = srcKeyLow;
    if (dstKeyHigh < dstKeyLow) dstKeyHigh = dstKeyLow;
    bool useImplicitColorKey = false;
    uint32_t implicitColorKeyLow = 0;
    uint32_t implicitColorKeyHigh = 0;

    if (dest->bpp == 8 && src->bpp == 8) {
        static int diag8bppBltCount = 0;
        if (diag8bppBltCount < 40) {
            const int sampleSrcX = std::min<int>((int)src->width - 1, std::max<int>(0, srcX));
            const int sampleSrcY = std::min<int>((int)src->height - 1, std::max<int>(0, srcY));
            const int sampleDstX = std::min<int>((int)dest->width - 1, std::max<int>(0, dstX));
            const int sampleDstY = std::min<int>((int)dest->height - 1, std::max<int>(0, dstY));
            const uint8_t srcPix = srcBase[sampleSrcY * src->pitch + sampleSrcX];
            const uint8_t dstPixBefore = dstBase[sampleDstY * dest->pitch + sampleDstX];
            const int srcMidX = std::min<int>((int)src->width - 1, std::max<int>(0, (srcX + (srcW / 2))));
            const int srcMidY = std::min<int>((int)src->height - 1, std::max<int>(0, (srcY + (srcH / 2))));
            const int srcMidPix = (int)srcBase[srcMidY * src->pitch + srcMidX];
            LOG_INFO << "[DDraw8Diag] Blt dest=0x" << std::hex << guestDestSurfAddr
                     << " src=0x" << guestSrcSurfAddr
                     << " flags=0x" << dwFlags
                     << std::dec
                     << " rawSrcRect=" << (haveSrcRect ? "(" + std::to_string(rawSrcLeft) + "," + std::to_string(rawSrcTop) + "," + std::to_string(rawSrcRight) + "," + std::to_string(rawSrcBottom) + ")" : "<none>")
                     << " rawDstRect=" << (haveDstRect ? "(" + std::to_string(rawDstLeft) + "," + std::to_string(rawDstTop) + "," + std::to_string(rawDstRight) + "," + std::to_string(rawDstBottom) + ")" : "<none>")
                     << " dstRect=(" << dstX << "," << dstY << "," << dstW << "x" << dstH << ")"
                     << " srcRect=(" << srcX << "," << srcY << "," << srcW << "x" << srcH << ")"
                     << " srcCK=" << src->hasCKSrcBlt
                     << "[" << src->ckSrcBltLow << "," << src->ckSrcBltHigh << "]"
                     << " dstCK=" << dest->hasCKSrcBlt
                     << "[" << dest->ckDestBltLow << "," << dest->ckDestBltHigh << "]"
                     << " sample src=" << (int)srcPix
                     << " srcMid=" << srcMidPix
                     << " dstBefore=" << (int)dstPixBefore
                     << " primary(dst/src)=" << dest->isPrimary << "/" << src->isPrimary
                     << std::endl;
            diag8bppBltCount++;
        }
    }

    // A plain or source-keyed 1:1 copy between 16-bit surfaces into a GPU-resident render
    // target: recorded on the GPU (same clipping and key test as the kernel below).
    if (!destMaterialized) {
        if (!isScaling && !useMirror && !useAlphaBlend && !useDestColorKey && !useImplicitColorKey &&
            dest->bpp == 16 && src->bpp == 16) {
            std::vector<std::array<int32_t, 4>> rects;
            for (const auto& r : GetClipList(dest)) {
                const int32_t x1 = std::max(0, std::max(dstX, r.left));
                const int32_t y1 = std::max(0, std::max(dstY, r.top));
                const int32_t x2 = std::min((int32_t)dest->width, std::min(dstX + dstW, r.right));
                const int32_t y2 = std::min((int32_t)dest->height, std::min(dstY + dstH, r.bottom));
                if (x2 > x1 && y2 > y1) rects.push_back({x1, y1, x2 - x1, y2 - y1});
            }
            if (!rects.empty() &&
                D3DInternal::TryGpuBlt(guestDestSurfAddr, guestSrcSurfAddr, srcX, srcY, dstX, dstY, rects,
                                       useColorKey, srcKeyLow, srcKeyHigh)) {
                dest->uniquenessValue++;
                return 0; // DD_OK
            }
        } else {
            char why[160];
            snprintf(why, sizeof(why), "blt: scale=%d mirror=%d alpha=%d destKey=%d bpp=%u<-%u src=%dx%d@%d,%d dst=%dx%d@%d,%d",
                     isScaling, useMirror, useAlphaBlend, useDestColorKey, dest->bpp, src->bpp,
                     srcW, srcH, srcX, srcY, dstW, dstH, dstX, dstY);
            D3DInternal::NoteGpuBltSkipped(why, guestDestSurfAddr);
        }
        materializeDest();
    }

    // === Phase 5: Blit Kernel — per-pixel copy loops ===
    std::vector<ClipRect> clipList = GetClipList(dest);
    for (const auto& r : clipList) {
        // Intersect destination rect with clip rect
        int32_t clipDstLeft = std::max(dstX, r.left);
        int32_t clipDstTop = std::max(dstY, r.top);
        int32_t clipDstRight = std::min(dstX + dstW, r.right);
        int32_t clipDstBottom = std::min(dstY + dstH, r.bottom);

        // Clipping for Destination
        int32_t clipDstX = std::max(0, clipDstLeft);
        int32_t clipDstY = std::max(0, clipDstTop);
        int32_t clipDstW = std::min((int32_t)dest->width, clipDstRight) - clipDstX;
        int32_t clipDstH = std::min((int32_t)dest->height, clipDstBottom) - clipDstY;

        if (clipDstW <= 0 || clipDstH <= 0) continue;

        int32_t dstDiffX = clipDstX - dstX;
        int32_t dstDiffY = clipDstY - dstY;

        uint32_t startSrcFixedX = (srcX << 16) + dstDiffX * ratioX;
        uint32_t startSrcFixedY = (srcY << 16) + dstDiffY * ratioY;

        // Helper macro for stepping through source
        #define SRC_PTR(type, pitch, yFixed, xFixed) \
            (type*)(srcBase + ((yFixed) >> 16) * (pitch) + (((xFixed) >> 16) * sizeof(type)))

        if (dest->bpp == 16 && src->bpp == 32) {
            // 32 -> 16 scaling
            for (int32_t row = 0; row < clipDstH; row++) {
                uint32_t currY = startSrcFixedY + row * ratioY;
                if ((currY >> 16) >= (uint32_t)src->height) break; // clipped

                uint16_t* d = (uint16_t*)(dstBase + (clipDstY + row) * dest->pitch + (clipDstX * 2));

                for (int32_t col = 0; col < clipDstW; col++) {
                    uint32_t currX = startSrcFixedX + col * ratioX;
                    if ((currX >> 16) >= (uint32_t)src->width) break;

                    uint32_t* s = SRC_PTR(uint32_t, src->pitch, currY, currX);
                    uint32_t p = *s;
                    const uint32_t srcKeyMask = (src->aBitMask == 0) ? 0x00FFFFFFu : 0xFFFFFFFFu;
                    const uint32_t sp = p & srcKeyMask;

                    if ((useColorKey && sp >= (srcKeyLow & srcKeyMask) && sp <= (srcKeyHigh & srcKeyMask)) ||
                        (useImplicitColorKey && sp >= (implicitColorKeyLow & srcKeyMask) && sp <= (implicitColorKeyHigh & srcKeyMask)) ||
                        (useDestColorKey && d[col] >= dstKeyLow && d[col] <= dstKeyHigh)) continue;

                    uint8_t b = p & 0xFF;
                    uint8_t g = (p >> 8) & 0xFF;
                    uint8_t r = (p >> 16) & 0xFF;
                    // RGB555: 0RRRRRGGGGGBBBBB
                    d[col] = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
                }
            }
        } else if (dest->bpp == 32 && src->bpp == 16) {
            // 16 -> 32 scaling with format conversion
            // Source surface bit masks, fall back to 5-6-5
            const uint32_t srcRMask = src->rBitMask ? src->rBitMask : 0xF800;
            const uint32_t srcGMask = src->gBitMask ? src->gBitMask : 0x07E0;
            const uint32_t srcBMask = src->bBitMask ? src->bBitMask : 0x001F;

            for (int32_t row = 0; row < clipDstH; row++) {
                uint32_t currY = mirrorUD
                    ? (startSrcFixedY + (int32_t)(clipDstH - 1 - row) * ratioY)
                    : (startSrcFixedY + row * ratioY);
                if ((currY >> 16) >= (uint32_t)src->height) break;

                uint32_t* d = (uint32_t*)(dstBase + (clipDstY + row) * dest->pitch + (clipDstX * 4));

                for (int32_t col = 0; col < clipDstW; col++) {
                    uint32_t currX = mirrorLR
                        ? (startSrcFixedX + (int32_t)(clipDstW - 1 - col) * ratioX)
                        : (startSrcFixedX + col * ratioX);
                    if ((currX >> 16) >= (uint32_t)src->width) break;

                    uint16_t* s = SRC_PTR(uint16_t, src->pitch, currY, currX);
                    uint16_t p = *s;

                    if ((useColorKey && p >= srcKeyLow && p <= srcKeyHigh) ||
                        (useImplicitColorKey && p >= implicitColorKeyLow && p <= implicitColorKeyHigh) ||
                        (useDestColorKey && d[col] >= dstKeyLow && d[col] <= dstKeyHigh)) continue;

                    // Extract channels using source bit masks
                    uint32_t rShift = 0, gShift = 0, bShift = 0;
                    uint32_t rMax = 0, gMax = 0, bMax = 0;

                    if (srcRMask) {
                        while (((srcRMask >> rShift) & 1u) == 0u && rShift < 32) ++rShift;
                        rMax = srcRMask >> rShift;
                    } else { rMax = 0; }
                    if (srcGMask) {
                        while (((srcGMask >> gShift) & 1u) == 0u && gShift < 32) ++gShift;
                        gMax = srcGMask >> gShift;
                    } else { gMax = 0; }
                    if (srcBMask) {
                        while (((srcBMask >> bShift) & 1u) == 0u && bShift < 32) ++bShift;
                        bMax = srcBMask >> bShift;
                    } else { bMax = 0; }

                    uint8_t r = (rMax > 0) ? (uint8_t)((((p & srcRMask) >> rShift) * 255u) / rMax) : 0;
                    uint8_t g = (gMax > 0) ? (uint8_t)((((p & srcGMask) >> gShift) * 255u) / gMax) : 0;
                    uint8_t b = (bMax > 0) ? (uint8_t)((((p & srcBMask) >> bShift) * 255u) / bMax) : 0;

                    // Alpha blend support
                    if (useAlphaBlend) {
                        uint32_t dp = d[col];
                        uint8_t sa = (uint8_t)alphaValue;
                        uint8_t inv = (uint8_t)(255 - sa);
                        uint8_t dr = (dp >> 16) & 0xFF, dg = (dp >> 8) & 0xFF, db = dp & 0xFF;
                        r = (uint8_t)(((uint32_t)r * sa + (uint32_t)dr * inv) / 255);
                        g = (uint8_t)(((uint32_t)g * sa + (uint32_t)dg * inv) / 255);
                        b = (uint8_t)(((uint32_t)b * sa + (uint32_t)db * inv) / 255);
                    }

                    // Write 32-bit ARGB (DDraw native format: 0xAARRGGBB)
                    d[col] = 0xFF000000 | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
                }
            }
        } else if (dest->bpp == src->bpp) {
            if (!isScaling && !useColorKey && !useDestColorKey && !useImplicitColorKey && !useAlphaBlend && !useMirror) {
                // Fast Path: Direct 1:1 memcpy
                uint32_t bpp = dest->bpp / 8;
                uint32_t srcClippedX = srcX + dstDiffX;
                uint32_t srcClippedY = srcY + dstDiffY;

                for (int32_t row = 0; row < clipDstH; row++) {
                    uint8_t* s = srcBase + (srcClippedY + row) * src->pitch + (srcClippedX * bpp);
                    uint8_t* d = dstBase + (clipDstY + row) * dest->pitch + (clipDstX * bpp);
                    std::memcpy(d, s, clipDstW * bpp);
                }
            } else {
                // Scaling or ColorKey path
                if (dest->bpp == 16) {
                    for (int32_t row = 0; row < clipDstH; row++) {
                        uint32_t currY = mirrorUD
                            ? (startSrcFixedY + (int32_t)(clipDstH - 1 - row) * ratioY)
                            : (startSrcFixedY + row * ratioY);
                        if ((currY >> 16) >= (uint32_t)src->height) break;

                        uint16_t* d = (uint16_t*)(dstBase + (clipDstY + row) * dest->pitch + (clipDstX * 2));
                        uint32_t rowOffset = (currY >> 16) * src->pitch;

                        for (int32_t col = 0; col < clipDstW; col++) {
                            uint32_t currX = mirrorLR
                                ? (startSrcFixedX + (int32_t)(clipDstW - 1 - col) * ratioX)
                                : (startSrcFixedX + col * ratioX);
                            // Manual inlining for speed
                            uint16_t* s = (uint16_t*)(srcBase + rowOffset + ((currX >> 16) * 2));
                            uint16_t p = *s;

                            if ((useColorKey && p >= srcKeyLow && p <= srcKeyHigh) ||
                                (useImplicitColorKey && p >= implicitColorKeyLow && p <= implicitColorKeyHigh) ||
                                (useDestColorKey && d[col] >= dstKeyLow && d[col] <= dstKeyHigh)) continue;
                            d[col] = p;
                        }
                    }
                } else if (dest->bpp == 32) {
                    const uint32_t srcKeyMask = (src->aBitMask == 0) ? 0x00FFFFFFu : 0xFFFFFFFFu;
                    const uint32_t dstKeyMask = (dest->aBitMask == 0) ? 0x00FFFFFFu : 0xFFFFFFFFu;
                    for (int32_t row = 0; row < clipDstH; row++) {
                        uint32_t currY = mirrorUD
                            ? (startSrcFixedY + (int32_t)(clipDstH - 1 - row) * ratioY)
                            : (startSrcFixedY + row * ratioY);
                        uint32_t* d = (uint32_t*)(dstBase + (clipDstY + row) * dest->pitch + (clipDstX * 4));
                        uint32_t rowOffset = (currY >> 16) * src->pitch;

                        for (int32_t col = 0; col < clipDstW; col++) {
                            uint32_t currX = mirrorLR
                                ? (startSrcFixedX + (int32_t)(clipDstW - 1 - col) * ratioX)
                                : (startSrcFixedX + col * ratioX);
                            uint32_t* s = (uint32_t*)(srcBase + rowOffset + ((currX >> 16) * 4));
                            uint32_t p = *s;
                            const uint32_t sp = p & srcKeyMask;
                            const uint32_t dp = d[col] & dstKeyMask;
                            if ((useColorKey && sp >= (srcKeyLow & srcKeyMask) && sp <= (srcKeyHigh & srcKeyMask)) ||
                                (useImplicitColorKey && sp >= (implicitColorKeyLow & srcKeyMask) && sp <= (implicitColorKeyHigh & srcKeyMask)) ||
                                (useDestColorKey && dp >= (dstKeyLow & dstKeyMask) && dp <= (dstKeyHigh & dstKeyMask))) continue;
                            if (useAlphaBlend) {
                                uint32_t dp = d[col];
                                uint8_t sa = (uint8_t)alphaValue;
                                uint8_t inv = (uint8_t)(255 - sa);
                                uint8_t sr = (p >> 16) & 0xFF, sg = (p >> 8) & 0xFF, sb = p & 0xFF;
                                uint8_t dr = (dp >> 16) & 0xFF, dg = (dp >> 8) & 0xFF, db = dp & 0xFF;
                                uint8_t r = (uint8_t)(((uint32_t)sr * sa + (uint32_t)dr * inv) / 255);
                                uint8_t g = (uint8_t)(((uint32_t)sg * sa + (uint32_t)dg * inv) / 255);
                                uint8_t b = (uint8_t)(((uint32_t)sb * sa + (uint32_t)db * inv) / 255);
                                d[col] = 0xFF000000 | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
                            } else {
                                d[col] = p;
                            }
                        }
                    }
                } else if (dest->bpp == 8) {
                    for (int32_t row = 0; row < clipDstH; row++) {
                        uint32_t currY = mirrorUD
                            ? (startSrcFixedY + (int32_t)(clipDstH - 1 - row) * ratioY)
                            : (startSrcFixedY + row * ratioY);
                        uint8_t* d = dstBase + (clipDstY + row) * dest->pitch + clipDstX;
                        uint32_t rowOffset = (currY >> 16) * src->pitch;

                        for (int32_t col = 0; col < clipDstW; col++) {
                            uint32_t currX = mirrorLR
                                ? (startSrcFixedX + (int32_t)(clipDstW - 1 - col) * ratioX)
                                : (startSrcFixedX + col * ratioX);
                            uint8_t* s = srcBase + rowOffset + (currX >> 16);
                            uint8_t p = *s;
                            if ((useColorKey && p >= srcKeyLow && p <= srcKeyHigh) ||
                                (useImplicitColorKey && p >= implicitColorKeyLow && p <= implicitColorKeyHigh) ||
                                (useDestColorKey && d[col] >= dstKeyLow && d[col] <= dstKeyHigh)) continue;
                            d[col] = p;
                        }
                    }
                } else {
                    // Fallback (non-optimized scaling for odd BPP?)
                    // Just do basic copy if 1:1, else unsupported
                    if (!isScaling) {
                        uint32_t bpp = dest->bpp / 8;
                        uint32_t srcClippedX = srcX + dstDiffX;
                        uint32_t srcClippedY = srcY + dstDiffY;
                        for (int32_t row = 0; row < clipDstH; row++) {
                            uint8_t* s = srcBase + (srcClippedY + row) * src->pitch + (srcClippedX * bpp);
                            uint8_t* d = dstBase + (clipDstY + row) * dest->pitch + (clipDstX * bpp);
                            std::memcpy(d, s, clipDstW * bpp);
                        }
                    }
                }
            }
        }
    }
#undef SRC_PTR

    // === Phase 6: Present — mark dirty, trigger render if primary ===
    if (dest->isPrimary) {
        // Diagnostic: dump indices used in first few rows to debug palette offset
        static int bltDiagCount = 0;
        if (bltDiagCount < 20 && dest->bpp == 8 && s_engine) {
            uint8_t* primBuf = s_engine->GetPointer(dest->guestBufferAddr);
            if (primBuf) {
                int hist[32] = {};
                for (int y = 0; y < 4 && y < (int)dest->height; y++) {
                    for (int x = 0; x < (int)dest->width; x++) {
                        uint8_t idx = primBuf[y * dest->pitch + x];
                        if (idx > 0 && idx < 32) hist[idx]++;
                    }
                }
                LOG_INFO << "[BltDiag] frame=" << bltDiagCount << " primary first indices used (top-32): ";
                for (int i = 0; i < 32; i++) if (hist[i] > 0) LOG_INFO << i << ":" << hist[i] << " ";
                LOG_INFO << std::endl;
                int sampleRow = 100;
                if (sampleRow < (int)dest->height) {
                    LOG_INFO << "[BltDiag] frame=" << bltDiagCount << " row" << sampleRow << " bytes: ";
                    for (int x = 0; x < 64 && x < (int)dest->width; x++)
                        LOG_INFO << std::hex << (int)primBuf[sampleRow * dest->pitch + x] << " ";
                    LOG_INFO << std::dec << std::endl;
                }
            }
            bltDiagCount++;
        }
        if (ShouldPresentPrimaryBlt(dest)) {
            dest->MarkDirty();
            if (DDraw::D3DInternal::HasActiveDevice() ||
                DDraw::ShouldPresentDirectDrawNow(false)) {
                LOG_INFO << "[DDrawSurfaceInternal] Blt COPY to Primary - Triggering Render" << std::endl;
                DDraw::RenderDirectDrawFrame();
            } else {
                 LOG_INFO << "[DDrawSurfaceInternal] Blt COPY to Primary - Deferred" << std::endl;
            }
        } else {
            LOG_INFO << "[DDrawSurfaceInternal] Blt COPY to Primary - Flip-chain deferred" << std::endl;
        }

        // Diagnostic: verify pixel data at sample points in the primary buffer
        if (s_engine && dest->pitch > 0) {
            uint8_t* pokeCheck = s_engine->GetPointer(dest->guestBufferAddr);
            if (pokeCheck) {
                int sampleRow = 20, sampleCol = 10; // first written row/col
                uint32_t* samplePix = (uint32_t*)(pokeCheck + sampleRow * dest->pitch + sampleCol * 4);
                uint32_t pix00 = samplePix[0];  // pixel at (20,10) - should be COLORFILL 0x80 or yellow
                uint32_t pixCen = samplePix[100]; // pixel at (20,110) - further in
                LOG_INFO << "[PrimaryDiag] guestBuf=0x" << std::hex << dest->guestBufferAddr
                         << " pitch=" << std::dec << dest->pitch
                         << " sample(20,10)=0x" << std::hex << pix00
                         << " sample(20,110)=0x" << pixCen
                         << " head16=";
                uint16_t* headW = (uint16_t*)pokeCheck;
                for (int i = 0; i < 8; i++) LOG_INFO << std::hex << (int)headW[i] << " ";
                LOG_INFO << std::dec << std::endl;
            }
        }
    }

    dest->uniquenessValue++;
    return 0; // DD_OK
}

// IDirect3DTexture(1/2/3)::Load: copies the pixels plus the source's colour key.
// Games set the key on the system-memory copy and only ever Load it into
// the video-memory texture (Sonic R), so dropping the key leaves keyed texels opaque.
int DDrawSurfaceInternal::LoadTexture(uint32_t guestDestSurfAddr, uint32_t guestSrcSurfAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* dest = GetSurface(guestDestSurfAddr);
    InternalSurface* src = GetSurface(guestSrcSurfAddr);
    if (dest && src && src->paletteAddr) {
        if (!dest->paletteAddr) return DDERR_NOPALETTEATTACHED;
        InternalPalette srcPal{}, dstPal{};
        if (DDrawInternal::GetPalette(src->paletteAddr, srcPal) &&
            DDrawInternal::GetPalette(dest->paletteAddr, dstPal)) {
            std::memcpy(dstPal.entries, srcPal.entries, sizeof(dstPal.entries));
            DDrawInternal::UpdatePalette(dest->paletteAddr, dstPal);
        }
    }
    int hr = Blt(guestDestSurfAddr, nullptr, guestSrcSurfAddr, nullptr, 0x01000000 /*DDBLT_ROP*/, nullptr);
    if (hr != 0) return hr;
    dest = GetSurface(guestDestSurfAddr);
    src = GetSurface(guestSrcSurfAddr);
    if (!dest || !src) return hr;
    if (src->hasCKSrcBlt) {
        dest->hasCKSrcBlt = true;
        dest->ckSrcBltLow = src->ckSrcBltLow;
        dest->ckSrcBltHigh = src->ckSrcBltHigh;
    }
    dest->uniquenessValue++;
    return hr;
}

// FL_PERF: one [BLTFASTSLOW] line per BltFast of 8 ms or more, split by stage.
// Every guest thread shares the vCPU, so a slow blit stalls them all.
struct BltFastPerf {
    bool on = ::PerfReportEnabled();
    uint64_t start = on ? ::PerfNowNs() : 0, last = start;
    uint64_t events = 0, lock = 0, rtAccess = 0, copy = 0, present = 0;
    uint32_t w = 0, h = 0, srcBpp = 0, dstBpp = 0;
    bool primary = false;
    void Mark(uint64_t& stage) {
        if (!on) return;
        const uint64_t now = ::PerfNowNs();
        stage += now - last;
        last = now;
    }
    ~BltFastPerf() {
        if (!on) return;
        const uint64_t total = ::PerfNowNs() - start;
        if (total < 8000000ull) return;
        std::fprintf(stderr,
            "[BLTFASTSLOW] %.2f ms: events=%.2f lock=%.2f rtAccess=%.2f copy=%.2f present=%.2f"
            " size=%ux%u bpp=%u->%u primary=%d\n",
            total / 1e6, events / 1e6, lock / 1e6, rtAccess / 1e6, copy / 1e6, present / 1e6,
            w, h, srcBpp, dstBpp, (int)primary);
    }
};

int DDrawSurfaceInternal::BltFast(uint32_t guestDestSurfAddr, uint32_t x, uint32_t y, uint32_t guestSrcSurfAddr, void* lpSrcRect, uint32_t dwFlags) {
    BltFastPerf perf;
    DDrawInternal::ServiceHostEvents();
    perf.Mark(perf.events);
    // A scene the GPU is still running must finish before either surface is read or
    // written. Waiting here holds the vCPU every guest thread shares (a 30+ ms first
    // frame of a new room starved the audio mixer into an underrun), so park this
    // thread and re-issue the call, as Flip does. Nothing above has side effects.
    // FL_GPU_PARK=0 waits inline instead.
    static const bool gpuPark = [] {
        const char* e = std::getenv("FL_GPU_PARK");
        return !(e && e[0] == '0');
    }();
    // A copy over a whole z-buffer, with no colour key to leave holes, replaces every
    // depth value: the GPU's depth there needs no readback (or wait) first.
    bool fullDepthOverwrite = false;
    {
        std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
        const InternalSurface* d = GetSurface(guestDestSurfAddr);
        const InternalSurface* sr = GetSurface(guestSrcSurfAddr);
        if (d && sr && (d->ddsCaps & 0x00020000 /*DDSCAPS_ZBUFFER*/) && x == 0 && y == 0 &&
            !((dwFlags & 1) && sr->hasCKSrcBlt) && !((dwFlags & 2) && d->hasCKDestBlt)) {
            int32_t w = (int32_t)sr->width, h = (int32_t)sr->height;
            bool rectOk = true;
            if (lpSrcRect && s_engine) {
                const int32_t* r = (const int32_t*)s_engine->GetPointer((uint32_t)(uintptr_t)lpSrcRect);
                if (r) { w = r[2] - r[0]; h = r[3] - r[1]; } else rectOk = false;
            }
            fullDepthOverwrite = rectOk && w == (int32_t)d->width && h == (int32_t)d->height;
        }
    }
    if (gpuPark && s_engine && s_engine->SupportsDeferredTrapReturn() && !s_engine->InGuestCallback() &&
        ((!fullDepthOverwrite && D3DInternal::WouldWaitForScene(guestDestSurfAddr)) ||
         D3DInternal::WouldWaitForScene(guestSrcSurfAddr))) {
        perf.on = false;
        s_engine->ThreadSleep(1);
        s_engine->DeferCurrentTrapReturn();
        return 0;
    }
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    perf.Mark(perf.lock);

    InternalSurface* dest = GetSurface(guestDestSurfAddr);
    InternalSurface* src = GetSurface(guestSrcSurfAddr);
    if (!fullDepthOverwrite || !D3DInternal::DiscardGpuDepth(guestDestSurfAddr))
        D3DInternal::OnRenderTargetAccess(guestDestSurfAddr);
    D3DInternal::OnRenderTargetAccess(guestSrcSurfAddr);
    perf.Mark(perf.rtAccess);

    if (!dest) {
        LOG_INFO << "[DDrawSurfaceInternal] BltFast: Destination surface 0x" << std::hex << guestDestSurfAddr << " not found" << std::dec << std::endl;
        return 0x80004005;
    }
    if (!src) {
        LOG_INFO << "[DDrawSurfaceInternal] BltFast: Source surface 0x" << std::hex << guestSrcSurfAddr << " not found" << std::dec << std::endl;
        return 0x80004005;
    }
    if (dest->ddsCaps & 0x00020000 /*DDSCAPS_ZBUFFER*/) {
        int32_t h = (int32_t)src->height;
        if (lpSrcRect && s_engine) {
            if (const int32_t* r = (const int32_t*)s_engine->GetPointer((uint32_t)(uintptr_t)lpSrcRect)) h = r[3] - r[1];
        }
        D3DInternal::OnDepthWrite(guestDestSurfAddr, (int32_t)y, (int32_t)y + h);
    }

    // === Phase 1: Validation ===
    if (dest->isLost || src->isLost) {
        LOG_INFO << "[DDrawSurfaceInternal] BltFast FAILED: surface is lost" << std::endl;
        return DDERR_SURFACELOST;
    }
    // BltFast never clips: a destination with a clipper is refused (test_clipper_blt).
    if (dest->clipperAddr) return DDERR_BLTFASTCANTCLIP;

    // DDBLTFAST_DONOTWAIT = 0x20
    if (dwFlags & 0x20) {
        if (dest->locked || src->locked) {
            LOG_INFO << "[DDrawSurfaceInternal] BltFast DONOTWAIT: surface busy" << std::endl;
            return DDERR_WASSTILLDRAWING;
        }
    }

    if (dest->fourCC || src->fourCC) return CopyCompressedSurface(dest, src);

    LOG_INFO << "[DDrawSurfaceInternal] BltFast: Dest=0x" << std::hex << guestDestSurfAddr
              << " (Primary=" << dest->isPrimary << " BackBuf=" << dest->isBackBuffer << " BPP=" << dest->bpp << " w=" << dest->width << " h=" << dest->height << ")"
              << " Src=0x" << guestSrcSurfAddr
              << " (BPP=" << src->bpp << " w=" << src->width << " h=" << src->height << ")"
              << " x=" << std::dec << x << " y=" << y << " Flags=0x" << std::hex << dwFlags << std::dec << std::endl;

    if (!dest || !src) return 0x80004005;

    // Bounds and Rects (Signed for clipping)
    int32_t srcX = 0, srcY = 0, srcW = (int32_t)src->width, srcH = (int32_t)src->height;
    int32_t dstX = (int32_t)x, dstY = (int32_t)y;

    LOG_INFO << "[DDrawDiag] BltFast dstHostId=" << dest->hostId << " srcHostId=" << src->hostId
              << " src=(" << srcX << "," << srcY << ") dst=(" << x << "," << y << ")"
              << " flags=0x" << std::hex << dwFlags << std::dec << std::endl;

    if (lpSrcRect && s_engine) {
        uint8_t* rPtr = s_engine->GetPointer((uint32_t)(uintptr_t)lpSrcRect);
        if (!rPtr) return DDERR_INVALIDRECT;
        srcX = *(int32_t*)(rPtr + 0);
        srcY = *(int32_t*)(rPtr + 4);
        int32_t rRight = *(int32_t*)(rPtr + 8);
        int32_t rBottom = *(int32_t*)(rPtr + 12);
        srcW = rRight - srcX;
        srcH = rBottom - srcY;
        if (srcX < 0 || srcY < 0 || rRight > (int32_t)src->width || rBottom > (int32_t)src->height ||
            srcW <= 0 || srcH <= 0) {
            LOG_INFO_ALWAYS << "[DDrawSurfaceInternal] BltFast invalid source rect (" << srcX << "," << srcY
                            << "," << rRight << "," << rBottom << ") surface=" << src->width << "x" << src->height << std::endl;
            return DDERR_INVALIDRECT;
        }
    }
    if (dstX < 0 || dstY < 0 || (int64_t)dstX + srcW > dest->width || (int64_t)dstY + srcH > dest->height) {
        LOG_INFO_ALWAYS << "[DDrawSurfaceInternal] BltFast invalid destination (" << dstX << "," << dstY
                        << ") size=" << srcW << "x" << srcH << " surface=" << dest->width << "x" << dest->height << std::endl;
        return DDERR_INVALIDRECT;
    }

    AdjustPrimaryWindowedCoords(dest, dstX, dstY);

    uint8_t* dstBase = s_engine->GetPointer(dest->guestBufferAddr);
    uint8_t* srcBase = s_engine->GetPointer(src->guestBufferAddr);
    if (!dstBase || !srcBase) return 0;

    // BltFast Color Key Check
    // DDBLTFAST_SRCCOLORKEY = 1, DDBLTFAST_DESTCOLORKEY = 2
    bool useColorKey = (dwFlags & 1) && src->hasCKSrcBlt;
    bool useDestColorKey = (dwFlags & 2) && dest->hasCKDestBlt;
    uint32_t srcKeyLow = src->ckSrcBltLow & ColorKeyBits(src);
    uint32_t srcKeyHigh = src->ckSrcBltHigh & ColorKeyBits(src);
    uint32_t dstKeyLow = dest->ckDestBltLow & ColorKeyBits(dest);
    uint32_t dstKeyHigh = dest->ckDestBltHigh & ColorKeyBits(dest);
    if (srcKeyHigh < srcKeyLow) srcKeyHigh = srcKeyLow;
    if (dstKeyHigh < dstKeyLow) dstKeyHigh = dstKeyLow;
    bool useImplicitColorKey = false;
    uint32_t implicitColorKeyLow = 0;
    uint32_t implicitColorKeyHigh = 0;
    bool useAlphaBlend = false;
    uint32_t alphaValue = 255;

    // Mirror flags (BltFast doesn't get DDBLTFX, no mirror support in fast path)
    bool mirrorLR = false, mirrorUD = false, useMirror = false;

#if LOGGING_ENABLED
    // Scan actual pixel bytes (not row padding) so a black border cannot hide
    // a populated image. Limit the extra work to the first 60 RGB24 blits.
    static unsigned rgb24DiagnosticCount = 0;
    const bool diagnoseRGB24 = src->bpp == 24 && dest->bpp == 16 &&
                               rgb24DiagnosticCount < 60;
    unsigned diagnosticId = 0;
    const auto logPixels = [&](const char* stage, const InternalSurface* surface,
                               const uint8_t* pixels) {
        const uint32_t bytesPerPixel = surface->bpp / 8;
        uint64_t nonzero = 0;
        int64_t firstX = -1, firstY = -1;
        uint32_t firstPixel = 0;
        for (uint32_t py = 0; py < surface->height; ++py) {
            const uint8_t* row = pixels + size_t(py) * surface->pitch;
            for (uint32_t px = 0; px < surface->width; ++px) {
                uint32_t pixel = 0;
                for (uint32_t b = 0; b < bytesPerPixel; ++b)
                    pixel |= uint32_t(row[size_t(px) * bytesPerPixel + b]) << (8 * b);
                if (!pixel) continue;
                ++nonzero;
                if (firstX < 0) { firstX = px; firstY = py; firstPixel = pixel; }
            }
        }
        LOG_INFO << "[DDraw24Diag] blit=" << diagnosticId << " stage=" << stage
                 << " buffer=0x" << std::hex << surface->guestBufferAddr << std::dec
                 << " size=" << surface->width << "x" << surface->height
                 << " bpp=" << surface->bpp << " pitch=" << surface->pitch
                 << " nonzeroPixels=" << nonzero
                 << " first=(" << firstX << "," << firstY << ") value=0x"
                 << std::hex << firstPixel << std::dec << std::endl;
    };
    if (diagnoseRGB24) {
        diagnosticId = ++rgb24DiagnosticCount;
        logPixels("source", src, srcBase);
        logPixels("destination-before", dest, dstBase);
    }
#endif

    std::vector<ClipRect> clipList = GetClipList(dest);
    for (const auto& r : clipList) {
        int32_t clipDstLeft = std::max(dstX, r.left);
        int32_t clipDstTop = std::max(dstY, r.top);
        int32_t clipDstRight = std::min(dstX + srcW, r.right);
        int32_t clipDstBottom = std::min(dstY + srcH, r.bottom);

        int32_t clipDstX = std::max(0, clipDstLeft);
        int32_t clipDstY = std::max(0, clipDstTop);
        int32_t clipDstW = std::min((int32_t)dest->width, clipDstRight) - clipDstX;
        int32_t clipDstH = std::min((int32_t)dest->height, clipDstBottom) - clipDstY;

        if (clipDstW <= 0 || clipDstH <= 0) continue;

        int32_t diffX = clipDstX - dstX;
        int32_t diffY = clipDstY - dstY;
        int32_t clipSrcX = srcX + diffX;
        int32_t clipSrcY = srcY + diffY;

        if (clipSrcX < 0) {
            int32_t d = -clipSrcX;
            clipSrcX += d;
            clipDstX += d;
            clipDstW -= d;
        }
        if (clipSrcY < 0) {
            int32_t d = -clipSrcY;
            clipSrcY += d;
            clipDstY += d;
            clipDstH -= d;
        }
        if (clipSrcX + clipDstW > (int32_t)src->width) {
            clipDstW = src->width - clipSrcX;
        }
        if (clipSrcY + clipDstH > (int32_t)src->height) {
            clipDstH = src->height - clipSrcY;
        }

        if (clipDstW <= 0 || clipDstH <= 0) continue;

        if (dest->bpp == 8 && src->bpp == 8) {
            static int diag8bppBltFastCount = 0;
            if (diag8bppBltFastCount < 40) {
                const int sampleSrcX = std::min<int>((int)src->width - 1, std::max<int>(0, clipSrcX));
                const int sampleSrcY = std::min<int>((int)src->height - 1, std::max<int>(0, clipSrcY));
                const int sampleDstX = std::min<int>((int)dest->width - 1, std::max<int>(0, clipDstX));
                const int sampleDstY = std::min<int>((int)dest->height - 1, std::max<int>(0, clipDstY));
                const uint8_t srcPix = srcBase[sampleSrcY * src->pitch + sampleSrcX];
                const uint8_t dstPixBefore = dstBase[sampleDstY * dest->pitch + sampleDstX];
                LOG_INFO << "[DDraw8Diag] BltFast dest=0x" << std::hex << guestDestSurfAddr
                         << " src=0x" << guestSrcSurfAddr
                         << " flags=0x" << dwFlags
                         << std::dec
                         << " dst=(" << x << "," << y << ")"
                         << " srcRect=(" << srcX << "," << srcY << "," << srcW << "x" << srcH << ")"
                         << " srcCK=" << src->hasCKSrcBlt
                         << "[" << src->ckSrcBltLow << "," << src->ckSrcBltHigh << "]"
                         << " dstCK=" << dest->hasCKSrcBlt
                         << "[" << dest->ckDestBltLow << "," << dest->ckDestBltHigh << "]"
                         << " sample src=" << (int)srcPix
                         << " dstBefore=" << (int)dstPixBefore
                         << " primary(dst/src)=" << dest->isPrimary << "/" << src->isPrimary
                         << std::endl;
                diag8bppBltFastCount++;
            }
        }

        // === Phase 2: Blit Kernel ===
        if (dest->bpp == 16 && src->bpp == 24) {
#if LOGGING_ENABLED
            if (diagnoseRGB24) {
                LOG_INFO << "[DDraw24Diag] blit=" << diagnosticId
                         << " copy src=(" << clipSrcX << "," << clipSrcY
                         << ") dst=(" << clipDstX << "," << clipDstY
                         << ") size=" << clipDstW << "x" << clipDstH
                         << " keys=" << useColorKey << "," << useDestColorKey
                         << " masks=0x" << std::hex << dest->rBitMask << "/"
                         << dest->gBitMask << "/" << dest->bBitMask
                         << std::dec << std::endl;
            }
#endif
            // Packed RGB24 has three bytes per pixel, including at the end
            // of a row: never read it through a uint32_t pointer.
            const auto packChannel = [](uint32_t value, uint32_t mask) -> uint32_t {
                if (!mask) return 0;
                unsigned shift = 0;
                while (!(mask & 1)) { mask >>= 1; ++shift; }
                return ((value * mask + 127) / 255) << shift;
            };
            const uint32_t rm = dest->rBitMask ? dest->rBitMask : 0xF800;
            const uint32_t gm = dest->gBitMask ? dest->gBitMask : 0x07E0;
            const uint32_t bm = dest->bBitMask ? dest->bBitMask : 0x001F;
            for (int32_t row = 0; row < clipDstH; ++row) {
                const uint8_t* s = srcBase + (clipSrcY + row) * src->pitch + clipSrcX * 3;
                uint16_t* d = (uint16_t*)(dstBase + (clipDstY + row) * dest->pitch + clipDstX * 2);
                for (int32_t col = 0; col < clipDstW; ++col) {
                    const uint32_t p = s[col * 3] | (uint32_t(s[col * 3 + 1]) << 8) |
                                       (uint32_t(s[col * 3 + 2]) << 16);
                    if ((useColorKey && p >= srcKeyLow && p <= srcKeyHigh) ||
                        (useImplicitColorKey && p >= implicitColorKeyLow && p <= implicitColorKeyHigh) ||
                        (useDestColorKey && d[col] >= dstKeyLow && d[col] <= dstKeyHigh)) continue;
                    d[col] = packChannel((p >> 16) & 255, rm) |
                             packChannel((p >> 8) & 255, gm) | packChannel(p & 255, bm);
                }
            }
        } else if (dest->bpp == 16 && src->bpp == 32) {
            for (int32_t row = 0; row < clipDstH; row++) {
                uint32_t* srcRow = (uint32_t*)(srcBase + (clipSrcY + row) * src->pitch + (clipSrcX * 4));
                uint16_t* dstRow = (uint16_t*)(dstBase + (clipDstY + row) * dest->pitch + (clipDstX * 2));
                for (int32_t col = 0; col < clipDstW; col++) {
                    uint32_t p = srcRow[col];
                    if ((useColorKey && p >= srcKeyLow && p <= srcKeyHigh) ||
                        (useImplicitColorKey && p >= implicitColorKeyLow && p <= implicitColorKeyHigh) ||
                        (useDestColorKey && dstRow[col] >= dstKeyLow && dstRow[col] <= dstKeyHigh)) continue;

                    dstRow[col] = (((p >> 16) & 0xF8) << 7) | (((p >> 8) & 0xF8) << 2) | ((p >> 3) & 0x1F);
                }
            }
        } else if (dest->bpp == src->bpp) {
            if (!useColorKey && !useDestColorKey && !useImplicitColorKey && !useAlphaBlend && !useMirror) {
                uint32_t bpp = dest->bpp / 8;
                for (int32_t row = 0; row < clipDstH; row++) {
                    uint8_t* s = srcBase + (clipSrcY + row) * src->pitch + (clipSrcX * bpp);
                    uint8_t* d = dstBase + (clipDstY + row) * dest->pitch + (clipDstX * bpp);
                    std::memcpy(d, s, clipDstW * bpp);
                }
            } else {
                // Per-pixel copy with colorkey
                if (dest->bpp == 16) {
                    for (int32_t row = 0; row < clipDstH; row++) {
                        int32_t srcRow = mirrorUD ? (clipSrcY + clipDstH - 1 - row) : (clipSrcY + row);
                        uint16_t* s = (uint16_t*)(srcBase + srcRow * src->pitch + (clipSrcX * 2));
                        uint16_t* d = (uint16_t*)(dstBase + (clipDstY + row) * dest->pitch + (clipDstX * 2));
                        for (int32_t col = 0; col < clipDstW; col++) {
                            uint16_t p = s[mirrorLR ? clipDstW - 1 - col : col];
                            if ((useColorKey && p >= srcKeyLow && p <= srcKeyHigh) ||
                                (useImplicitColorKey && p >= implicitColorKeyLow && p <= implicitColorKeyHigh) ||
                                (useDestColorKey && d[col] >= dstKeyLow && d[col] <= dstKeyHigh)) continue;
                            d[col] = p;
                        }
                    }
                } else if (dest->bpp == 32) {
                    for (int32_t row = 0; row < clipDstH; row++) {
                        int32_t srcRow = mirrorUD ? (clipSrcY + clipDstH - 1 - row) : (clipSrcY + row);
                        uint32_t* s = (uint32_t*)(srcBase + srcRow * src->pitch + (clipSrcX * 4));
                        uint32_t* d = (uint32_t*)(dstBase + (clipDstY + row) * dest->pitch + (clipDstX * 4));
                        for (int32_t col = 0; col < clipDstW; col++) {
                            uint32_t p = s[mirrorLR ? clipDstW - 1 - col : col];
                            if ((useColorKey && p >= srcKeyLow && p <= srcKeyHigh) ||
                                (useImplicitColorKey && p >= implicitColorKeyLow && p <= implicitColorKeyHigh) ||
                                (useDestColorKey && d[col] >= dstKeyLow && d[col] <= dstKeyHigh)) continue;
                            if (useAlphaBlend) {
                                uint32_t dp = d[col];
                                uint8_t sa = (uint8_t)alphaValue;
                                uint8_t inv = (uint8_t)(255 - sa);
                                uint8_t sr = (p >> 16) & 0xFF, sg = (p >> 8) & 0xFF, sb = p & 0xFF;
                                uint8_t dr = (dp >> 16) & 0xFF, dg = (dp >> 8) & 0xFF, db = dp & 0xFF;
                                uint8_t r = (uint8_t)(((uint32_t)sr * sa + (uint32_t)dr * inv) / 255);
                                uint8_t g = (uint8_t)(((uint32_t)sg * sa + (uint32_t)dg * inv) / 255);
                                uint8_t b = (uint8_t)(((uint32_t)sb * sa + (uint32_t)db * inv) / 255);
                                d[col] = 0xFF000000 | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
                            } else {
                                d[col] = p;
                            }
                        }
                    }
                } else if (dest->bpp == 8) {
                    // 8-bit Color Key match
                    for (int32_t row = 0; row < clipDstH; row++) {
                        int32_t srcRow = mirrorUD ? (clipSrcY + clipDstH - 1 - row) : (clipSrcY + row);
                        uint8_t* s = srcBase + srcRow * src->pitch + clipSrcX;
                        uint8_t* d = dstBase + (clipDstY + row) * dest->pitch + clipDstX;
                        for (int32_t col = 0; col < clipDstW; col++) {
                            uint8_t p = s[mirrorLR ? clipDstW - 1 - col : col];
                            if ((useColorKey && p >= srcKeyLow && p <= srcKeyHigh) ||
                                (useImplicitColorKey && p >= implicitColorKeyLow && p <= implicitColorKeyHigh) ||
                                (useDestColorKey && d[col] >= dstKeyLow && d[col] <= dstKeyHigh)) continue;
                            d[col] = p;
                        }
                    }
                } else {
                    // Fallback for 24-bit (slow byte copy)
                    uint32_t bpp = dest->bpp / 8;
                    for (int32_t row = 0; row < clipDstH; row++) {
                        uint8_t* s = srcBase + (clipSrcY + row) * src->pitch + (clipSrcX * bpp);
                        uint8_t* d = dstBase + (clipDstY + row) * dest->pitch + (clipDstX * bpp);
                        std::memcpy(d, s, clipDstW * bpp);
                    }
                }
            }
        }
    }

#if LOGGING_ENABLED
    if (diagnoseRGB24) logPixels("destination-after", dest, dstBase);
#endif
    perf.Mark(perf.copy);
    perf.w = (uint32_t)srcW; perf.h = (uint32_t)srcH;
    perf.srcBpp = src->bpp; perf.dstBpp = dest->bpp; perf.primary = dest->isPrimary;

    if (dest->isPrimary) {
        const GameSettings* gs = User32::GetInstance() ? &User32::GetInstance()->GetGameSettings() : nullptr;
        const bool suppressImmediatePresent = gs && (gs->presentOnPeekMessage || gs->presentOnGetMessage);
        const bool colorkey = (dwFlags & 0x11) != 0;
        const bool suppressColorkeyPresent = gs && gs->presentOnlyOnColorkeyBlt && colorkey;
        if (ShouldPresentPrimaryBlt(dest) && !suppressColorkeyPresent) {
            dest->MarkDirty();
            if (!suppressImmediatePresent && DDraw::ShouldPresentDirectDrawNow(false)) {
                DDraw::RenderDirectDrawFrame();
            }
        }
        perf.Mark(perf.present);
    }

    dest->uniquenessValue++;
    return 0; // DD_OK
}

} // namespace DDraw
