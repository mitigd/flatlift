#include "gdi32.hpp"
#include "internal.hpp"
#include "PixelTarget.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace Gdi32 {
// === GdiAlphaBlend / GdiGradientFill ===
// Included by the gdi32 aggregator after Drawing.cpp (uses Decode16,
// TransformLPtoDP, ResolveToNearestIndex, MarkPrimarySurfaceDirty).
//
// Both work through PixelTarget: per-pixel read/write of a DC's surface in
// BGRA order (0xAARRGGBB), whatever it is backed by: a DIB section, a host
// DDB, a DirectDraw surface or a window's GDI accumulation buffer.

bool OpenPixelTarget(uint32_t dcHandle, PixelTarget& t) {
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return false;
    const GdiContext& ctx = it->second;
    t.dcHandle = dcHandle;
    t.palette = ctx.selectedPalette;
    if (ctx.ddrawSurfaceAddr) {
        auto s = DDraw::DDrawSurfaceInternal::GetSurface(ctx.ddrawSurfaceAddr);
        if (!s) return false;
        t.ddPixels = guest::ptr(s->guestBufferAddr);
        if (!t.ddPixels) return false;
        t.kind = PixelTarget::DDrawSurf;
        t.ddSurface = ctx.ddrawSurfaceAddr;
        t.ddPitch = (int)s->pitch; t.ddBpp = (int)s->bpp; t.ddPalette = s->paletteAddr;
        t.width = (int)s->width; t.height = (int)s->height;
        return true;
    }
    if (ctx.selectedBitmap) {
        auto bIt = s_bitmaps.find(ctx.selectedBitmap);
        if (bIt == s_bitmaps.end()) return false;
        t.bmp = &bIt->second;
        t.width = t.bmp->width; t.height = t.bmp->height;
        if (t.bmp->guestBitsAddr) {
            t.kind = PixelTarget::GuestDib;
            t.hasAlpha = t.bmp->bpp == 32 && !HasCustom32Masks(*t.bmp);
            return true;
        }
        const size_t need = (size_t)t.width * t.height *
                            ((t.bmp->bpp == 32 || t.bmp->monochrome) ? 4 : (size_t)t.bmp->bpp / 8);
        if (t.bmp->pixels.size() < need || need == 0) return false;
        t.kind = PixelTarget::HostDdb;
        t.hasAlpha = !t.bmp->monochrome && t.bmp->ddbDepth == 32;
        return true;
    }
    if (ctx.targetWindow) {
        t.kind = PixelTarget::Window;
        t.hwnd = ctx.targetWindow;
        t.isWindowDC = ctx.isWindowDC;
        if (!User32::SurfaceCopy(t.hwnd, t.accum, t.accW, t.accH, t.isWindowDC)) return false;
        t.width = t.accW; t.height = t.accH;
        return true;
    }
    return false;
}

namespace {

// Logical rectangle -> device rectangle (x, y, signed width/height).
void LogicalToDevice(const GdiContext& ctx, int x, int y, int w, int h,
                     int& dx, int& dy, int& dw, int& dh) {
    int32_t ax = x, ay = y, bx = x + w, by = y + h;
    TransformLPtoDP(ctx, ax, ay);
    TransformLPtoDP(ctx, bx, by);
    dx = ax; dy = ay; dw = bx - ax; dh = by - ay;
}

inline uint8_t BlendByte(uint32_t dst, uint32_t src, uint32_t alpha) {
    dst &= 0xFF; src &= 0xFF;
    return (uint8_t)((src * alpha + dst * (255 - alpha) + 127) / 255);
}

} // namespace

// BLENDFUNCTION arrives by value: BlendOp (byte 0), BlendFlags (1),
// SourceConstantAlpha (2), AlphaFormat (3).
int GdiAlphaBlend(void* hdc, int x, int y, int cx, int cy, void* hdcSrc,
                                         int x1, int y1, int cx1, int cy1, const void* blendFunction) {
    const uint32_t bf = (uint32_t)(uintptr_t)blendFunction;
    const uint32_t sca = (bf >> 16) & 0xFF;
    const bool perPixel = ((bf >> 24) & 0x01) != 0; // AC_SRC_ALPHA
    const uint32_t srcDC = (uint32_t)(uintptr_t)hdcSrc, dstDC = (uint32_t)(uintptr_t)hdc;

    auto srcIt = s_deviceContexts.find(srcDC);
    if (srcIt == s_deviceContexts.end()) return 0; // no error set
    auto dstIt = s_deviceContexts.find(dstDC);
    if (dstIt == s_deviceContexts.end()) return 0;

    int sx, sy, sw, sh, dx, dy, dw, dh;
    LogicalToDevice(srcIt->second, x1, y1, cx1, cy1, sx, sy, sw, sh);
    LogicalToDevice(dstIt->second, x, y, cx, cy, dx, dy, dw, dh);

    PixelTarget src;
    const bool haveSrc = OpenPixelTarget(srcDC, src);
    const int srcW = haveSrc ? src.width : 1, srcH = haveSrc ? src.height : 1;
    if (sx < 0 || sy < 0 || sw < 0 || sh < 0 || cx1 < 0 || cy1 < 0 ||
        sw > srcW - sx || sh > srcH - sy) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    if (cx < 0 || cy < 0) { guest::set_last_error(87); return 0; }
    if (srcDC == dstDC && sx + sw > dx && sx < dx + dw && sy + sh > dy && sy < dy + dh) {
        guest::set_last_error(87); // overlapping source and destination
        return 0;
    }
    if (!haveSrc) return 0;

    // AC_SRC_ALPHA takes only 32bpp BI_RGB sources (or the equivalent bitfields).
    if (perPixel) {
        const GdiBitmap* b = src.bmp;
        bool ok = false;
        if (b && !b->monochrome && b->bpp == 32) {
            ok = b->biCompression == 0 ||
                 (b->biCompression == 3 && b->rMask == 0xFF0000 && b->gMask == 0xFF00 && b->bMask == 0xFF);
        }
        if (!ok) { guest::set_last_error(87); return 0; }
    }

    const bool srcTopIsAlpha = src.hasAlpha &&
        !(src.kind == PixelTarget::GuestDib && src.bmp && src.bmp->biCompression == 3);

    PixelTarget dst;
    if (!OpenPixelTarget(dstDC, dst)) return 1;
    dst.quantizeIndexed = true;
    if (dw == 0 || dh == 0 || sw == 0 || sh == 0) return 1;

    // Negative device extents (mirrored mapping) flip the destination.
    const int adw = std::abs(dw), adh = std::abs(dh);
    const int ox = dw < 0 ? dx + dw : dx, oy = dh < 0 ? dy + dh : dy;
    AccumulateDCBounds(dstIt->second, ox, oy, ox + adw, oy + adh);
    for (int j = 0; j < adh; ++j) {
        const int ty = oy + j;
        if (ty < 0 || ty >= dst.height) continue;
        const int jj = dh < 0 ? adh - 1 - j : j;
        const int py = sy + (int)((int64_t)jj * sh / adh);
        for (int i = 0; i < adw; ++i) {
            const int tx = ox + i;
            if (tx < 0 || tx >= dst.width) continue;
            if (!BitBltPointVisible(dstIt->second, tx, ty)) continue;
            const int ii = dw < 0 ? adw - 1 - i : i;
            const int px = sx + (int)((int64_t)ii * sw / adw);
            uint32_t s = src.get(px, py);
            if (!src.hasAlpha) s &= 0xFFFFFF;
            const uint32_t d = dst.get(tx, ty);
            uint32_t out;
            if (!perPixel) {
                // Only a 32bpp BI_RGB source blends its own top byte; any other
                // source is first converted to 32bpp bitfields and counts as
                // opaque, so the destination's top byte moves toward 255.
                const uint32_t srcTop = srcTopIsAlpha ? (s >> 24) : 255u;
                out = BlendByte(d, s, sca) | (BlendByte(d >> 8, s >> 8, sca) << 8) |
                      (BlendByte(d >> 16, s >> 16, sca) << 16) | ((uint32_t)BlendByte(d >> 24, srcTop, sca) << 24);
            } else {
                // Premultiplied source: scale by the constant alpha, then
                // dst = src + dst * (1 - srcAlpha).
                uint32_t b = s & 0xFF, g = (s >> 8) & 0xFF, r = (s >> 16) & 0xFF, a = s >> 24;
                if (sca != 255) {
                    b = (b * sca + 127) / 255; g = (g * sca + 127) / 255;
                    r = (r * sca + 127) / 255; a = (a * sca + 127) / 255;
                }
                const uint32_t inv = 255 - a;
                out = ((b + ((d & 0xFF) * inv + 127) / 255) & 0xFF) |
                      (((g + (((d >> 8) & 0xFF) * inv + 127) / 255) & 0xFF) << 8) |
                      (((r + (((d >> 16) & 0xFF) * inv + 127) / 255) & 0xFF) << 16) |
                      (((a + (((d >> 24) & 0xFF) * inv + 127) / 255) & 0xFF) << 24);
            }
            dst.put(tx, ty, out);
        }
    }
    dst.finish();
    return 1;
}

int GdiGradientFill(void* hdc, void* pVertex, uint32_t nVertex, void* pMesh,
                                           uint32_t nMesh, uint32_t ulMode) {
    LOG_INFO << "[GDI32] GradientFill(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", vertices=" << nVertex << ", meshes=" << nMesh << ", mode=" << ulMode << ")" << std::endl;
    if (!pVertex || !nVertex || !pMesh || !nMesh || ulMode > 2) { // GRADIENT_FILL_TRIANGLE = 2
        guest::set_last_error(87);
        return 0;
    }
    const uint8_t* verts = guest::ptr((uintptr_t)pVertex);
    const uint32_t* mesh = (const uint32_t*)guest::ptr((uintptr_t)pMesh);
    if (!verts || !mesh) return 0;
    const uint32_t perMesh = ulMode == 2 ? 3 : 2;
    for (uint32_t i = 0; i < nMesh * perMesh; ++i)
        if (mesh[i] >= nVertex) return 0; // no error set

    const uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) { guest::set_last_error(87); return 0; } // ERROR_INVALID_PARAMETER (gdi32:bitmap)

    // TRIVERTEX: LONG x, y; COLOR16 Red, Green, Blue, Alpha (16 bytes).
    struct Vtx { int x, y; uint32_t r, g, b, a; };
    std::vector<Vtx> v(nVertex);
    for (uint32_t i = 0; i < nVertex; ++i) {
        const uint8_t* p = verts + (size_t)i * 16;
        int32_t vx = *(const int32_t*)p, vy = *(const int32_t*)(p + 4);
        TransformLPtoDP(it->second, vx, vy);
        v[i] = {vx, vy, *(const uint16_t*)(p + 8), *(const uint16_t*)(p + 10),
                *(const uint16_t*)(p + 12), *(const uint16_t*)(p + 14)};
    }

    PixelTarget dst;
    const bool canDraw = OpenPixelTarget(dcHandle, dst);
    // Only a BI_RGB 32bpp DIB takes the vertex alpha; BI_BITFIELDS (even
    // with the standard masks) gets a 0 top byte.
    const bool gradAlpha = !(canDraw && dst.kind == PixelTarget::GuestDib && dst.bmp->biCompression == 3);
    // A 16bpp DIB gets each channel as a 5-bit level that rounds up where
    // its next four bits of fraction, plus this pixel's ordered-dither
    // threshold (0..15), reach a whole level; then its own masks pack it.
    const bool dither16 = canDraw && dst.kind == PixelTarget::GuestDib && dst.bmp->bpp == 16;
    // A monochrome DDB keeps its pixels (the bounds still accumulate).
    const bool monoDdb = canDraw && dst.kind == PixelTarget::HostDdb && dst.bmp->monochrome;
    auto plot = [&](int x, int y, uint32_t r16, uint32_t g16, uint32_t b16, uint32_t a16) {
        if (!canDraw || monoDdb || x < 0 || y < 0 || x >= dst.width || y >= dst.height) return;
        if (!BitBltPointVisible(it->second, x, y)) return;
        if (dither16) {
            // 4x4 Bayer threshold, built from the 2x2 pattern {0 2 / 3 1}:
            // the low bits of x and y pick the coarse step, the high bits
            // the fine one.
            auto bayer2 = [](int bx, int by) -> uint32_t { return (uint32_t)((by & 1) ? 3 - 2 * (bx & 1) : 2 * (bx & 1)); };
            const uint32_t threshold = 4 * bayer2(x, y) + bayer2(x >> 1, y >> 1);
            auto level5 = [threshold](uint32_t c16) -> uint32_t {
                const uint32_t fixed = c16 >> 7;                  // 5.4 fixed point
                uint32_t level = fixed >> 4;
                if ((fixed & 15) + threshold >= 16) ++level;
                if (level > 31) level = 31;
                return (level << 3) | (level >> 2);               // back to 8 bits
            };
            dst.put(x, y, level5(b16) | (level5(g16) << 8) | (level5(r16) << 16));
            return;
        }
        const uint32_t a = gradAlpha ? ((a16 >> 8) << 24) : 0u;
        dst.put(x, y, (b16 >> 8) | ((g16 >> 8) << 8) | ((r16 >> 8) << 16) | a);
    };
    // A 16-bit channel at position num of den between two vertices.
    auto lerp = [](uint32_t c0, uint32_t c1, int64_t num, int64_t den) -> uint32_t {
        if (den == 0) return c0;
        return (uint32_t)(((int64_t)c0 * (den - num) + (int64_t)c1 * num) / den);
    };

    bool ok = true;
    for (uint32_t m = 0; m < nMesh; ++m) {
        if (ulMode != 2) {
            Vtx a = v[mesh[m * 2]], b = v[mesh[m * 2 + 1]];
            if (ulMode == 0 && a.x > b.x) std::swap(a, b);       // horizontal: colours follow x
            if (ulMode == 1 && a.y > b.y) std::swap(a, b);       // vertical: colours follow y
            const int x0 = std::min(a.x, b.x), x1 = std::max(a.x, b.x);
            const int y0 = std::min(a.y, b.y), y1 = std::max(a.y, b.y);
            AccumulateDCBounds(it->second, x0, y0, x1, y1);
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    const int64_t num = ulMode == 0 ? x - x0 : y - y0;
                    const int64_t den = ulMode == 0 ? x1 - x0 : y1 - y0;
                    plot(x, y, lerp(a.r, b.r, num, den), lerp(a.g, b.g, num, den),
                         lerp(a.b, b.b, num, den), lerp(a.a, b.a, num, den));
                }
            continue;
        }
        Vtx t[3] = {v[mesh[m * 3]], v[mesh[m * 3 + 1]], v[mesh[m * 3 + 2]]};
        std::sort(t, t + 3, [](const Vtx& p, const Vtx& q) { return p.y < q.y; });
        if (t[0].y == t[2].y) continue; // nothing to draw
        const int64_t det = (int64_t)(t[1].x - t[0].x) * (t[2].y - t[0].y) -
                            (int64_t)(t[2].x - t[0].x) * (t[1].y - t[0].y);
        if (det == 0) { ok = false; continue; } // zero area across rows: fails
        AccumulateDCBounds(it->second,
                           std::min({t[0].x, t[1].x, t[2].x}), t[0].y,
                           std::max({t[0].x, t[1].x, t[2].x}), t[2].y);
        // Barycentric colour per pixel centre-row, left-inclusive spans.
        for (int y = t[0].y; y < t[2].y; ++y) {
            auto edgeX = [&](const Vtx& p, const Vtx& q) -> double {
                return p.x + (double)(q.x - p.x) * (y - p.y) / (double)(q.y - p.y);
            };
            double xl = edgeX(t[0], t[2]);
            double xr = (y < t[1].y) ? edgeX(t[0], t[1]) : edgeX(t[1], t[2]);
            if (xl > xr) std::swap(xl, xr);
            for (int x = (int)std::ceil(xl); x < (int)std::ceil(xr); ++x) {
                const int64_t w1 = (int64_t)(t[1].x - x) * (t[2].y - y) - (int64_t)(t[2].x - x) * (t[1].y - y);
                const int64_t w2 = (int64_t)(t[2].x - x) * (t[0].y - y) - (int64_t)(t[0].x - x) * (t[2].y - y);
                const int64_t w3 = det - w1 - w2;
                auto mix = [&](uint32_t c0, uint32_t c1, uint32_t c2) -> uint32_t {
                    const int64_t s = (int64_t)c0 * w1 + (int64_t)c1 * w2 + (int64_t)c2 * w3;
                    int64_t r = s / det;
                    return (uint32_t)std::clamp<int64_t>(r, 0, 0xFFFF);
                };
                plot(x, y, mix(t[0].r, t[1].r, t[2].r), mix(t[0].g, t[1].g, t[2].g),
                     mix(t[0].b, t[1].b, t[2].b), mix(t[0].a, t[1].a, t[2].a));
            }
        }
    }
    if (canDraw) dst.finish();
    return ok ? 1 : 0;
}

} // namespace Gdi32
