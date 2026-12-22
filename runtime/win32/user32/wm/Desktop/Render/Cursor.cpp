// Description: Cursor rendering â€” custom bitmaps, Win95 fallback arrow
#include "ArrowCursorMask.h"
#include "user32_internal.hpp"
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>

// ============================================================

// Win16 LoadCursor memory is a Windows 3.x CURSORSHAPE (see MyLoadCursor16):
// xHot, yHot, cx, cy, cbWidth, Planes, BitsPixel, then AND and XOR masks
// top-down. Decoded every frame because games (SQ4) rewrite it in place.
namespace User32 {
static bool DecodeWin16Cursor(const Gdi32::GdiBitmap& bmp, std::vector<uint8_t>& out,
                              int& hotX, int& hotY) {
    if (bmp.cursorResourceBytes < 12 || !bmp.guestBitsAddr) return false;
    const uint8_t* raw = guest::ptr(bmp.guestBitsAddr);
    if (!raw) return false;
    auto word = [&](size_t at) -> uint16_t {
        return (uint16_t)(raw[at] | (raw[at + 1] << 8));
    };
    const int width = word(4);
    const int height = word(6);
    const size_t pitch = word(8);
    if (width != bmp.width || height != bmp.height || pitch < ((size_t)width + 7) / 8 ||
        raw[10] != 1 || raw[11] != 1 ||
        12 + pitch * height * 2 > bmp.cursorResourceBytes) return false;
    hotX = (int16_t)word(0);
    hotY = (int16_t)word(2);
    const uint8_t* andPlane = raw + 12;
    const uint8_t* xorPlane = andPlane + pitch * height;
    out.resize((size_t)width * height * 4);
    for (int y = 0; y < height; ++y) {
        const uint8_t* andRow = andPlane + (size_t)y * pitch;
        const uint8_t* xorRow = xorPlane + (size_t)y * pitch;
        for (int x = 0; x < width; ++x) {
            const bool andBit = (andRow[x / 8] >> (7 - x % 8)) & 1;
            const bool xorBit = (xorRow[x / 8] >> (7 - x % 8)) & 1;
            // AND=1 XOR=0 transparent; AND=0 XOR picks black/white;
            // AND=1 XOR=1 inverts the screen, approximated as white.
            const uint8_t c = xorBit ? 255 : 0;
            uint8_t* dst = out.data() + ((size_t)y * width + x) * 4;
            dst[0] = c; dst[1] = c; dst[2] = c;
            dst[3] = andBit && !xorBit ? 0 : 255;
        }
    }
    return true;
}

bool Desktop::RenderCursor(SDL_Renderer *renderer, int originX, int originY) {
    bool topLevelFullscreen = false;
    uint32_t topLevelHandle = 0;
    const VirtualWindow* topWin = nullptr;
    for (auto it = windows.rbegin(); it != windows.rend(); ++it) {
        if (!it->visible || it->parentHandle != 0) continue;
        topLevelFullscreen = it->fullscreen;
        topLevelHandle = it->handle;
        topWin = &(*it);
        break;
    }

    int x = mouseX;
    int y = mouseY;

    // Force the standard arrow cursor over popup menus, the menu bar, and
    // non-client chrome so a game's blank/hidden client cursor never flickers
    // or disappears while navigating menus.
    bool forceMenuArrow = hasActivePopup;
    // A fullscreen window's non-client area is just its detached menu bar
    // when shown, so the game keeps its own cursor over the picture.
    if (!forceMenuArrow && topWin) {
        SDL_Rect wr = RenderedTopLevelRect(*topWin);
        const NcLayout ncCur = NonClientLayout(*topWin, true);
        if (x >= wr.x && y >= wr.y && x < wr.x + wr.w && y < wr.y + wr.h) {
            if (x < wr.x + ncCur.client.left || y < wr.y + ncCur.client.top ||
                x >= wr.x + wr.w - ncCur.client.right || y >= wr.y + wr.h - ncCur.client.bottom) {
                forceMenuArrow = true;
            }
        }
    }

    // Over bare desktop the desktop window's arrow shows, whatever a game's
    // SetCursor(NULL) did to its own windows. Mouse capture keeps the game's
    // cursor, since the captured window still owns the pointer there.
    bool overBareDesktop = !forceMenuArrow && GetCaptureWindow() == 0;
    for (auto it = windows.rbegin(); overBareDesktop && it != windows.rend(); ++it) {
        if (!it->visible || it->parentHandle != 0) continue;
        const SDL_Rect wr = RenderedTopLevelRect(*it);
        if (x >= wr.x && y >= wr.y && x < wr.x + wr.w && y < wr.y + wr.h) overBareDesktop = false;
    }

    // Hit tests above use desktop coordinates; drawing is relative to the
    // caller's origin (where a letterboxed source frame starts).
    x -= originX;
    y -= originY;

    // A window mirrored from a child process shows that child's cursor: this
    // process's USER32 state belongs to the launcher, not the running game.
    const RemoteCursor* remote = FindRemoteCursor(topLevelHandle);
    const bool cursorVisible = remote ? remote->visible : IsCursorVisible();
    const uint32_t ddrawHandle = remote ? remote->ddrawHostHandle : GetDirectDrawWindowHandle();
    // ShowCursor(FALSE) hides the pointer everywhere, desktop included.
    if (overBareDesktop && cursorVisible) forceMenuArrow = true;
    if (!forceMenuArrow && !cursorVisible) {
        return false;
    }

    bool fullscreenCursorHack = false;
    bool hideFullscreenCursor = false;
    bool forceFullscreenCursorVisible = false;
    int fullscreenCursorHideMs = 3000;
    if (GetInstance()) {
        const auto& settings = GetInstance()->GetGameSettings();
        fullscreenCursorHack = settings.fullscreenCursorHack;
        hideFullscreenCursor = settings.hideFullscreenCursor;
        forceFullscreenCursorVisible = settings.forceFullscreenCursorVisible;
        fullscreenCursorHideMs = std::max(0, settings.fullscreenCursorHideMs);
    }

    if (topLevelFullscreen && hideFullscreenCursor && !forceMenuArrow) {
        return false;
    }

    if (!forceMenuArrow &&
        DDraw::s_ddrawBackend == DDraw::RenderBackend::Native_Vulkan_2D &&
        topLevelFullscreen && forceFullscreenCursorVisible &&
        topLevelHandle == ddrawHandle && ddrawHandle != 0) {
        return false;
    }

    if (topLevelFullscreen && fullscreenCursorHack && !forceFullscreenCursorVisible) {
        uint32_t now = SDL_GetTicks();
        if (now - lastCursorActivityTick >= (uint32_t)fullscreenCursorHideMs) {
            return false;
        }
    }

    // Draws a BGRA cursor image at the mouse position; false if it could not.
    auto drawCursorImage = [&](const uint8_t* pixels, int w, int h, int hotX, int hotY) -> bool {
        if (!renderer) return true;
        // NOTE: You should ideally cache this texture instead of recreating it every frame!
        SDL_Texture* tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_BGRA32, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!tex) return false;
        SDL_UpdateTexture(tex, nullptr, pixels, w * 4);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_Rect dst = {x - hotX, y - hotY, w, h};
        SDL_RenderTexture(renderer, tex, nullptr, &dst);
        SDL_DestroyTexture(tex);
        return true;
    };

    // If USER32 has an active cursor handle with bitmap data, draw that first.
    bool hasCustomCursorBitmap = false;
    if (!forceMenuArrow) {
        if (remote) {
            if (!remote->pixels.empty()) {
                hasCustomCursorBitmap = true;
                if (drawCursorImage(remote->pixels.data(), remote->width, remote->height,
                                    remote->hotspotX, remote->hotspotY)) return true;
            }
        } else if (uint32_t cursorHandle = GetCurrentCursorHandle();
                   cursorHandle != 0 && (cursorHandle < 0xE000 || cursorHandle >= 0xE100)) {
            // Stock IDC_* handles (0xE000+, LoadSystemCursorHandle) have no bitmap and
            // fall through to the arrow below. Skipping the lookup also keeps this
            // render thread out of Gdi32::s_bitmaps, which the guest thread mutates unlocked:
            // Half-Life's menu crashed here as soon as its arrow cursor was shown.
            const Gdi32::GdiBitmap* cursorBmp = Gdi32::GetGdiBitmap(cursorHandle);
            if (cursorBmp && !cursorBmp->pixels.empty() && cursorBmp->bpp == 32) {
                hasCustomCursorBitmap = true;
                std::vector<uint8_t> livePixels;
                const uint8_t* pixels = cursorBmp->pixels.data();
                int hotX = cursorBmp->hotspotX, hotY = cursorBmp->hotspotY;
                if (cursorBmp->cursorResourceBytes) {
                    if (!DecodeWin16Cursor(*cursorBmp, livePixels, hotX, hotY)) {
                        static bool loggedDecodeFail = false;
                        if (!loggedDecodeFail) {
                            LOG_INFO << "[Desktop] Win16 cursor handle=0x" << std::hex << cursorHandle
                                     << std::dec << " decode failed (guestBitsAddr=0x" << std::hex
                                     << cursorBmp->guestBitsAddr << std::dec << " bytes="
                                     << cursorBmp->cursorResourceBytes << ")" << std::endl;
                            loggedDecodeFail = true;
                        }
                        return false;
                    }
                    pixels = livePixels.data();
                    static bool loggedWin16Cursor = false;
                    if (!loggedWin16Cursor) {
                        LOG_INFO << "[Desktop] Rendering live Win16 cursor handle=0x" << std::hex
                                 << cursorHandle << std::dec << " size=" << cursorBmp->width
                                 << "x" << cursorBmp->height << std::endl;
                        loggedWin16Cursor = true;
                    }
                }
                if (drawCursorImage(pixels, cursorBmp->width, cursorBmp->height, hotX, hotY)) return true;
            }
        }

        // A non-null USER32 cursor is an explicit request for a system pointer,
        // including in fullscreen (AoE2, Aleph One). Games drawing their own
        // pointer or hiding it for mouselook clear that handle; suppress the
        // fallback arrow in that case.
        const bool systemCursorRequested = !remote && GetCurrentCursorHandle() != 0;
        const bool cursorHidden = topLevelFullscreen || (!remote && IsCursorCleared());
        if (cursorHidden && !systemCursorRequested && !fullscreenCursorHack &&
            !hasCustomCursorBitmap && !forceFullscreenCursorVisible) {
            return false;
        }
    }

    // =========================================================================
    // Fallback: Authentic, Pixel-Perfect Windows 95/98 Arrow Cursor
    // =========================================================================

if (!renderer) return true;

// Draw the cursor pixel-by-pixel from the static matrix
for (int row = 0; row < ArrowCursorMask::kHeight; ++row) {
    for (int col = 0; col < ArrowCursorMask::kWidth; ++col) {
        uint8_t pixelType = ArrowCursorMask::kPixels[row][col];
        
        if (pixelType == 1) {
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255); // Black Outline
            SDL_RenderPoint(renderer, x + col, y + row);
        } else if (pixelType == 2) {
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255); // White Fill
            SDL_RenderPoint(renderer, x + col, y + row);
        }
    }
}
return true;
}
} // namespace User32
