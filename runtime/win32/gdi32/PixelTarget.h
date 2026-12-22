/* Per-pixel access to whatever a DC draws on: a DIB section, a host DDB, a
 * DirectDraw surface or a window's pixel layer (BGRA order, 0xAARRGGBB).
 * Used by AlphaBlend/GradientFill (Blend.cpp) and TrueType text. */
#pragma once
#include "internal.hpp"
#include <climits>

namespace Gdi32 {

struct PixelTarget {
    enum Kind { None, GuestDib, HostDdb, DDrawSurf, Window } kind = None;
    int width = 0, height = 0;
    bool quantizeIndexed = false;     // AlphaBlend: 8/4bpp DIB colours by their 5 msbs
    bool hasAlpha = false;            // the top byte is real (32bpp DIB / 32bpp CreateBitmap DDB)
    GdiBitmap* bmp = nullptr;
    uint32_t dcHandle = 0, palette = 0;
    uint8_t* ddPixels = nullptr; int ddPitch = 0, ddBpp = 0; uint32_t ddPalette = 0; uint32_t ddSurface = 0;
    uint32_t hwnd = 0; std::vector<uint8_t> accum; int accW = 0, accH = 0;
    int minX = INT32_MAX, minY = INT32_MAX, maxX = INT32_MIN, maxY = INT32_MIN; // window: touched area
    // Indexed DIB: the last colour put and its table index. A fill or a run of
    // text writes one colour many times, and the nearest-entry search per pixel
    // made a full-bitmap ExtTextOut(ETO_OPAQUE) take a second.
    bool lastIndexValid = false, lastIndexOk = false;
    uint32_t lastIndexPx = 0, lastIndex = 0;

    uint8_t* dibRow(int y) const {
        const uint32_t row = bmp->topDown ? (uint32_t)y : (uint32_t)(bmp->height - 1 - y);
        return guest::ptr(bmp->guestBitsAddr + row * bmp->DibPitch());
    }

    static uint32_t QuadFromIndex(const GdiBitmap& b, uint32_t idx) {
        return idx < b.colorTable.size() ? (b.colorTable[idx] & 0xFFFFFF) : 0;
    }
    static uint32_t Pack16(uint32_t px, const GdiBitmap* b) {
        return Encode16((uint8_t)(px >> 16), (uint8_t)(px >> 8), (uint8_t)px, *b);
    }

    uint32_t get(int x, int y) const {
        switch (kind) {
        case GuestDib: {
            const uint8_t* row = dibRow(y);
            if (!row) return 0;
            switch (bmp->bpp) {
            case 32: {
                uint32_t c32 = *(const uint32_t*)(row + x * 4);
                if (HasCustom32Masks(*bmp)) {
                    uint8_t r, g, b;
                    Decode32(c32, *bmp, r, g, b);
                    return b | (g << 8) | (r << 16);
                }
                return c32;
            }
            case 24: return row[x * 3] | (row[x * 3 + 1] << 8) | (row[x * 3 + 2] << 16);
            case 16: { uint8_t r, g, b; Decode16(*(const uint16_t*)(row + x * 2), *bmp, r, g, b); return b | (g << 8) | (r << 16); }
            case 8: return QuadFromIndex(*bmp, row[x]);
            case 4: return QuadFromIndex(*bmp, (x & 1) ? (row[x >> 1] & 0xF) : (row[x >> 1] >> 4));
            case 1: return QuadFromIndex(*bmp, (row[x >> 3] >> (7 - (x & 7))) & 1);
            }
            return 0;
        }
        case HostDdb: {
            if (bmp->bpp == 32 || bmp->monochrome) {
                const uint8_t* p = bmp->pixels.data() + ((size_t)y * bmp->width + x) * 4;
                return p[0] | (p[1] << 8) | (p[2] << 16) | (hasAlpha ? (uint32_t)p[3] << 24 : 0u);
            }
            const size_t bpp = (size_t)bmp->bpp / 8;
            const uint8_t* p = bmp->pixels.data() + ((size_t)y * bmp->width + x) * bpp;
            if (bmp->bpp == 24) return p[0] | (p[1] << 8) | (p[2] << 16);
            if (bmp->bpp == 16) { uint8_t r, g, b; Decode16(*(const uint16_t*)p, *bmp, r, g, b); return b | (g << 8) | (r << 16); }
            if (bmp->bpp == 8) {
                uint8_t r = 0, g = 0, b = 0;
                if (!ResolvePaletteIndexToRgb(*p, palette, r, g, b)) r = g = b = *p;
                return b | (g << 8) | (r << 16);
            }
            return 0;
        }
        case DDrawSurf: {
            const uint8_t* row = ddPixels + (size_t)y * ddPitch;
            if (ddBpp == 32) return *(const uint32_t*)(row + x * 4) & 0xFFFFFF;
            if (ddBpp == 24) return row[x * 3] | (row[x * 3 + 1] << 8) | (row[x * 3 + 2] << 16);
            if (ddBpp == 16) {
                const uint16_t c = *(const uint16_t*)(row + x * 2);
                const uint32_t r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
                return ((b << 3) | (b >> 2)) | (((g << 2) | (g >> 4)) << 8) | (((r << 3) | (r >> 2)) << 16);
            }
            if (ddBpp == 8) {
                uint8_t r = 0, g = 0, b = 0;
                if (!ResolvePaletteIndexToRgb(row[x], ddPalette, r, g, b)) r = g = b = row[x];
                return b | (g << 8) | (r << 16);
            }
            return 0;
        }
        case Window: {
            if (x >= accW || y >= accH) return 0;
            const uint8_t* p = accum.data() + ((size_t)y * accW + x) * 4;
            return p[0] | (p[1] << 8) | (p[2] << 16);
        }
        default: return 0;
        }
    }

    void put(int x, int y, uint32_t px) {
        switch (kind) {
        case GuestDib: {
            uint8_t* row = dibRow(y);
            if (!row) return;
            switch (bmp->bpp) {
            case 32:
                *(uint32_t*)(row + x * 4) = HasCustom32Masks(*bmp)
                    ? Encode32((uint8_t)(px >> 16), (uint8_t)(px >> 8), (uint8_t)px, *bmp) : px;
                return;
            case 24: row[x * 3] = (uint8_t)px; row[x * 3 + 1] = (uint8_t)(px >> 8); row[x * 3 + 2] = (uint8_t)(px >> 16); return;
            case 16: *(uint16_t*)(row + x * 2) = (uint16_t)Pack16(px, bmp); return;
            default: {
                uint32_t idx = 0, rgb = 0;
                const uint32_t colorRef = ((px & 0xFF) << 16) | (px & 0xFF00) | ((px >> 16) & 0xFF);
                if (quantizeIndexed && bmp->bpp >= 4 && !bmp->colorTable.empty())
                    idx = IndexedBlitIndex(*bmp, (uint8_t)(px >> 16), (uint8_t)(px >> 8), (uint8_t)px, true);
                else {
                    if (!lastIndexValid || lastIndexPx != px) {
                        lastIndexOk = DibColorToIndex(bmp->handle, dcHandle, colorRef, lastIndex, rgb);
                        lastIndexPx = px;
                        lastIndexValid = true;
                    }
                    if (!lastIndexOk) return;
                    idx = lastIndex;
                }
                if (bmp->bpp == 8) row[x] = (uint8_t)idx;
                else if (bmp->bpp == 4) {
                    uint8_t& b = row[x >> 1];
                    b = (x & 1) ? (uint8_t)((b & 0xF0) | (idx & 0xF)) : (uint8_t)((b & 0x0F) | (idx << 4));
                } else if (bmp->bpp == 1) {
                    uint8_t& b = row[x >> 3];
                    const uint8_t bit = (uint8_t)(0x80 >> (x & 7));
                    b = idx ? (uint8_t)(b | bit) : (uint8_t)(b & ~bit);
                }
                return;
            }
            }
        }
        case HostDdb: {
            if (bmp->bpp == 32 || bmp->monochrome) {
                uint8_t* p = bmp->pixels.data() + ((size_t)y * bmp->width + x) * 4;
                if (bmp->monochrome) {
                    const uint32_t c = NearestMonoColor(((px & 0xFF) << 16) | (px & 0xFF00) | ((px >> 16) & 0xFF));
                    p[0] = p[1] = p[2] = c ? 255 : 0; p[3] = 255;
                    return;
                }
                p[0] = (uint8_t)px; p[1] = (uint8_t)(px >> 8); p[2] = (uint8_t)(px >> 16);
                p[3] = hasAlpha ? (uint8_t)(px >> 24) : 255;
                return;
            }
            const size_t bpp = (size_t)bmp->bpp / 8;
            uint8_t* p = bmp->pixels.data() + ((size_t)y * bmp->width + x) * bpp;
            if (bmp->bpp == 24) { p[0] = (uint8_t)px; p[1] = (uint8_t)(px >> 8); p[2] = (uint8_t)(px >> 16); }
            else if (bmp->bpp == 16) *(uint16_t*)p = (uint16_t)Pack16(px, bmp);
            else if (bmp->bpp == 8) {
                if (!lastIndexValid || lastIndexPx != px) {
                    lastIndex = ResolveToNearestIndex(((px & 0xFF) << 16) | (px & 0xFF00) | ((px >> 16) & 0xFF), palette);
                    lastIndexOk = true;
                    lastIndexPx = px;
                    lastIndexValid = true;
                }
                *p = (uint8_t)lastIndex;
            }
            return;
        }
        case DDrawSurf: {
            uint8_t* row = ddPixels + (size_t)y * ddPitch;
            const uint32_t r = (px >> 16) & 0xFF, g = (px >> 8) & 0xFF, b = px & 0xFF;
            if (ddBpp == 32) *(uint32_t*)(row + x * 4) = (px & 0xFFFFFF) | 0xFF000000u;
            else if (ddBpp == 24) { row[x * 3] = (uint8_t)b; row[x * 3 + 1] = (uint8_t)g; row[x * 3 + 2] = (uint8_t)r; }
            else if (ddBpp == 16) *(uint16_t*)(row + x * 2) = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            else if (ddBpp == 8) row[x] = ResolveToNearestIndex((b << 16) | (g << 8) | r, ddPalette);
            return;
        }
        case Window: {
            if (x >= accW || y >= accH) return;
            uint8_t* p = accum.data() + ((size_t)y * accW + x) * 4;
            p[0] = (uint8_t)px; p[1] = (uint8_t)(px >> 8); p[2] = (uint8_t)(px >> 16); p[3] = 255;
            minX = std::min(minX, x); minY = std::min(minY, y);
            maxX = std::max(maxX, x); maxY = std::max(maxY, y);
            return;
        }
        default: return;
        }
    }

    // Push the result out (DirectDraw dirty marking, window pixel layer).
    bool isWindowDC = false;
    void finish() {
        if (kind == DDrawSurf) {
            if (auto s = DDraw::DDrawSurfaceInternal::GetSurface(ddSurface)) s->MarkDirty();
            MarkPrimarySurfaceDirty();
            if (DDraw::ShouldPresentDirectDrawNow(false)) DDraw::RenderDirectDrawFrame();
        } else if (kind == Window && maxX >= minX && maxY >= minY) {
            const int w = maxX - minX + 1, h = maxY - minY + 1;
            std::vector<uint8_t> tile((size_t)w * h * 4);
            for (int y = 0; y < h; ++y)
                std::memcpy(tile.data() + (size_t)y * w * 4,
                            accum.data() + ((size_t)(minY + y) * accW + minX) * 4, (size_t)w * 4);
            User32::SurfaceBlit(hwnd, tile.data(), minX, minY, w, h, isWindowDC);
        }
    }
};

// Sets up access to a DC's pixels. Fails for DCs with nothing to draw on.
bool OpenPixelTarget(uint32_t dcHandle, PixelTarget& t);

} // namespace Gdi32
