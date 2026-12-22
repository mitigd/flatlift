// Description: Drawing primitives â€” text, shapes, blits, and printing
#include "gdi32.hpp"
#include "internal.hpp"
#include "StretchMap.h"
#include "Rop2.h"
#include "BitmapFont.h"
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
#include <cmath>
#include <climits>
#include <vector>

namespace Gdi32 {

// ============================================================

// lfHeight of the DC's selected font, 0 for none or a stock font: the desktop
// renders window text at that size (FontForGdiHeight) instead of one default.
static int SelectedFontHeight(const GdiContext& ctx) {
    auto f = s_fonts.find(ctx.selectedFont);
    return f != s_fonts.end() ? f->second.height : 0;
}

// Raster ops whose result does not depend on the destination: they paint the
// whole rect opaquely.
static inline bool RopCoversDest(uint32_t rop) {
    return rop == 0xCC0020 /*SRCCOPY*/ || rop == 0xF00021 /*PATCOPY*/ ||
           rop == 0x000042 /*BLACKNESS*/ || rop == 0xFF0062 /*WHITENESS*/ ||
           rop == 0x330008 /*NOTSRCCOPY*/;
}

// Text drawn on a memory DC lands in the selected bitmap, as GDI does. Glyphs come
// from the built-in 8x16 font. `format` uses DrawText flags (0 for TextOut).
static bool DrawTextIntoSelectedBitmap(GdiContext& ctx, const std::string& text,
                                       int left, int top, int right, int bottom, uint32_t format) {
    if (ctx.selectedBitmap == 0 || ctx.ddrawSurfaceAddr != 0) return false;
    auto bmpIt = s_bitmaps.find(ctx.selectedBitmap);
    if (bmpIt == s_bitmaps.end()) return false;
    GdiBitmap& bmp = bmpIt->second;
    if (bmp.bpp != 8 && bmp.bpp != 16 && bmp.bpp != 24 && bmp.bpp != 32) return false;
    if (bmp.guestBitsAddr == 0 && bmp.pixels.empty()) return false;

    const int charW = 8, lineH = 16;
    const int width = right - left;
    const bool wordBreak = (format & 0x0010) != 0;

    // Split into lines: explicit newlines, then greedy word wrap.
    std::vector<std::string> lines;
    std::string cur;
    auto flush = [&]() { lines.push_back(cur); cur.clear(); };
    std::string word;
    auto flushWord = [&]() {
        if (word.empty()) return;
        if (wordBreak && width > 0 && !cur.empty() && (int)(cur.size() + word.size()) * charW > width) flush();
        cur += word;
        word.clear();
    };
    for (size_t i = 0; i < text.size(); ++i) {
        char ch = text[i];
        if (ch == '\r' || ch == '\n') {
            flushWord();
            if (ch == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            flush();
        } else if (ch == ' ' && wordBreak) {
            flushWord();
            cur += ' ';
        } else {
            word += ch;
        }
    }
    flushWord();
    if (!cur.empty() || lines.empty()) flush();

    const int totalH = (int)lines.size() * lineH;
    int y = top;
    if (format & 0x0008) y = bottom - totalH;                 // DT_BOTTOM
    else if (format & 0x0004) y = top + (bottom - top - totalH) / 2; // DT_VCENTER

    const uint32_t color = ResolveDCColor(ctx.textColor, ctx);
    const uint8_t r = color & 0xFF, g = (color >> 8) & 0xFF, b = (color >> 16) & 0xFF;
    const uint8_t paletteIdx = (bmp.bpp == 8)
        ? (uint8_t)GetNearestPaletteIndex((void*)(uintptr_t)ctx.selectedPalette, (uint32_t)(r | (g << 8) | (b << 16)))
        : 0;
    const int pitch = (bmp.guestBitsAddr != 0) ? (int)bmp.DibPitch() : (bmp.width * (bmp.bpp / 8));

    for (const std::string& line : lines) {
        const int lineW = (int)line.size() * charW;
        int x = left;
        if (format & 0x0001) x = left + (width - lineW) / 2;      // DT_CENTER
        else if (format & 0x0002) x = right - lineW;              // DT_RIGHT
        for (char ch : line) {
            const uint8_t* glyph = Font::g_font8x16[(uint8_t)ch];
            for (int gy = 0; gy < lineH; ++gy) {
                int py = y + gy;
                if (py < 0 || py >= bmp.height) continue;
                uint8_t* row;
                if (bmp.guestBitsAddr != 0) {
                    uint32_t yCoord = bmp.topDown ? py : (bmp.height - 1 - py);
                    row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
                } else {
                    row = bmp.pixels.data() + (size_t)py * pitch;
                }
                if (!row) continue;
                for (int gx = 0; gx < charW; ++gx) {
                    if (!(glyph[gy] & (0x80 >> gx))) continue;
                    int px = x + gx;
                    if (px < 0 || px >= bmp.width) continue;
                    if (bmp.bpp == 32) Put32(row + px * 4, r, g, b, 255, bmp);
                    else if (bmp.bpp == 24) { uint8_t* p = row + px * 3; p[0] = b; p[1] = g; p[2] = r; }
                    else if (bmp.bpp == 16) *(uint16_t*)(row + px * 2) = Encode16(r, g, b, bmp);
                    else row[px] = paletteIdx;
                }
            }
            x += charW;
        }
        y += lineH;
    }
    return true;
}

int TextOutA(void* hdc, int x, int y, const char* lpString, int c) {
    if (c > 0 && TtExtTextOut(hdc, x, y, 0, nullptr, lpString, (uint32_t)c, nullptr, false)) return 1;
    if (DrawSymbolFontText(hdc, x, y, lpString, c)) return 1; // 8x16 path only: the engine draws symbol fonts itself
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    // No characters draw nothing (and leave a TA_UPDATECP position where it
    // is). Pandora's Box clears its status line with TextOut(hdc, 405, 595, "", 0)
    // on the window DC several times a second; queuing those as empty text
    // commands kept the window off the direct present path.
    if (c == 0) return 1;
    
    std::string text;
    if (lpString) {
        const char* ptr = (const char*)guest::ptr((uintptr_t)lpString);
        if (ptr) {
             text.assign(ptr, c);
        }
    }
    
    // TA_UPDATECP: the text goes at the current position, not (x, y), and moves it.
    // Revenant draws "Name: " then "Locke" this way after one MoveToEx; at (x, y)
    // every value landed on top of its label.
    const bool updateCP = (it->second.textAlign & 1) != 0;
    if (updateCP) {
        x = it->second.currentX;
        y = it->second.currentY;
    }

    LOG_INFO << "[TextOutA] x=" << x << " y=" << y << " text='" << text << "' len=" << c << std::endl;
    
    int devX = x;
    int devY = y;
    ApplyTransform(it->second.windowOrgX, it->second.windowOrgY, it->second.viewportOrgX, it->second.viewportOrgY, devX, devY);

    // Calculate text dimensions from selected font
    int fontHeight = 16;
    int charWidth = 8;
    uint32_t fontHandle = it->second.selectedFont;
    auto fi = s_fonts.find(fontHandle);
    if (fi != s_fonts.end()) {
        int h = fi->second.height;
        fontHeight = (h < 0) ? -h : (h > 0 ? h : 16);
        charWidth = fontHeight / 2; // approximate: proportional width ≈ height/2
        if (fi->second.pitchAndFamily & 1) charWidth = 8; // fixed pitch
    }
    int textWidth = c * charWidth;
    int textHeight = fontHeight;

    // Adjust X/Y based on alignment (TA_CENTER, TA_RIGHT, TA_BOTTOM, etc)
    // Note: TA_LEFT = 0, TA_TOP = 0 default
    uint32_t align = it->second.textAlign;
    
    // Horizontal Alignment (TA_RIGHT=2 is a subset of TA_CENTER=6)
    if ((align & 6) == 6) { // TA_CENTER
        devX -= textWidth / 2;
    } else if (align & 2) { // TA_RIGHT
        devX -= textWidth;
    }
    if (updateCP && (align & 6) != 6) // TA_CENTER leaves the position alone
        it->second.currentX = (align & 2) ? x - textWidth : x + textWidth;
    
    // Vertical Alignment (TA_BOTTOM=8, TA_BASELINE=24)
    if (align & 8) { // TA_BOTTOM
        devY -= textHeight;
    } else if (align & 24) { // TA_BASELINE (treat as bottom approx)
        devY -= textHeight; // TODO: refined baseline offset
    }

    if (DrawTextIntoSelectedBitmap(it->second, text, devX, devY, devX + textWidth, devY + textHeight, 0))
        return 1;

    // Check if drawing to a DirectDraw surface
    if (it->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
        if (surface) {
            uint32_t pixelsAddr = surface->guestBufferAddr;
            if (pixelsAddr) {
                uint8_t* pixels = guest::ptr(pixelsAddr);
                if (pixels) {
                    LOG_INFO << "[GDI32] TextOutA drawing to DDraw surface 0x" << std::hex << it->second.ddrawSurfaceAddr 
                             << " color=0x" << it->second.textColor << std::dec << std::endl;

                    uint32_t color = ResolveDCColor(it->second.textColor, it->second);
                    uint8_t r = color & 0xFF;
                    uint8_t g = (color >> 8) & 0xFF;
                    uint8_t b = (color >> 16) & 0xFF;

                    // OPAQUE background: fill text bounding rect with bkColor before drawing glyphs
                    if (it->second.bkMode == 2) { // OPAQUE
                        uint32_t bkCol = ResolveDCColor(it->second.bkColor, it->second);
                        uint8_t br = bkCol & 0xFF;
                        uint8_t bg_ = (bkCol >> 8) & 0xFF;
                        uint8_t bb = (bkCol >> 16) & 0xFF;
                        for (int ry = devY; ry < devY + textHeight; ry++) {
                            for (int rx = devX; rx < devX + textWidth; rx++) {
                                if (rx < 0 || rx >= (int)surface->width || ry < 0 || ry >= (int)surface->height) continue;
                                if (surface->bpp == 16) {
                                    uint16_t c16 = ((br >> 3) << 11) | ((bg_ >> 2) << 5) | (bb >> 3);
                                    *(uint16_t*)(pixels + (ry * surface->pitch + rx * 2)) = c16;
                                } else if (surface->bpp == 32) {
                                    uint8_t* p = pixels + (ry * surface->pitch + rx * 4);
                                    p[0] = bb; p[1] = bg_; p[2] = br; p[3] = 255;
                                } else if (surface->bpp == 24) {
                                    uint8_t* p = pixels + (ry * surface->pitch + rx * 3);
                                    p[0] = bb; p[1] = bg_; p[2] = br;
                                } else if (surface->bpp == 8) {
                                    uint8_t idx = ResolveToNearestIndex(bkCol, surface->paletteAddr);
                                    pixels[ry * surface->pitch + rx] = idx;
                                }
                            }
                        }
                    }

                    for (char c_char : text) {
                        uint8_t u_idx = (uint8_t)c_char;
                        const uint8_t* glyph = Font::g_font8x16[u_idx];
                        for (int gy = 0; gy < 16; gy++) {
                            uint8_t row = glyph[gy];
                            for (int gx = 0; gx < 8; gx++) {
                                if (row & (0x80 >> gx)) {
                                    int px = devX + gx;
                                    int py = devY + gy;
                                    if (px >= 0 && px < (int)surface->width && py >= 0 && py < (int)surface->height) {
                                        if (surface->bpp == 16) {
                                            uint16_t c16 = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                                            *(uint16_t*)(pixels + (py * surface->pitch + px * 2)) = c16;
                                        } else if (surface->bpp == 32) {
                                            uint8_t* p = pixels + (py * surface->pitch + px * 4);
                                            p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
                                        } else if (surface->bpp == 24) {
                                            uint8_t* p = pixels + (py * surface->pitch + px * 3);
                                            p[0] = b; p[1] = g; p[2] = r;
                                        } else if (surface->bpp == 8) {
                                            uint8_t index = ResolveToNearestIndex(color, surface->paletteAddr);
                                            pixels[py * surface->pitch + px] = index;
                                        }
                                    }
                                }
                            }
                        }
                        devX += charWidth;
                    }
                    surface->MarkDirty();
                    MarkPrimarySurfaceDirty();  // Ensure primary surface is also marked dirty for deferred present thread
                }
            }
        }
        return 1;
    }

    if (it->second.bkMode == 2) // OPAQUE
        User32::SurfaceFill(it->second.targetWindow, devX, devY, textWidth, textHeight,
                            ResolveDCColor(it->second.bkColor, it->second), it->second.isWindowDC);
    DrawFallbackText(it->second, devX, devY, 0, text, ResolveDCColor(it->second.textColor, it->second));
    return 1;
}

int TextOutW(void* hdc, int x, int y, const wchar_t* lpString, int c) {
    if (c > 0 && TtExtTextOut(hdc, x, y, 0, nullptr, lpString, (uint32_t)c, nullptr, true)) return 1;
    LOG_INFO << "[GDI32] TextOutW(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", x=" << x << ", y=" << y << ", c=" << c << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (c == 0) return 1; // nothing to draw, as in MyTextOutA
    
    std::string text;
    if (lpString) {
        // Guest text is UTF-16; host wchar_t is 4 bytes on Linux, so never index it directly.
        std::wstring wtext = c > 0 ? guest::read_wstring(lpString, (uint32_t)c) : std::wstring();
        {
            // Convert wide character string to UTF-8
            for (size_t i = 0; i < wtext.size() && wtext[i]; i++) {
                wchar_t wc = wtext[i];
                if (wc <= 0x7F) {
                    // ASCII
                    text += (char)wc;
                } else if (wc <= 0x7FF) {
                    // 2-byte sequence
                    text += (char)(0xC0 | ((wc >> 6) & 0x1F));
                    text += (char)(0x80 | (wc & 0x3F));
                } else if (wc <= 0xFFFF) {
                    // 3-byte sequence
                    text += (char)(0xE0 | ((wc >> 12) & 0x0F));
                    text += (char)(0x80 | ((wc >> 6) & 0x3F));
                    text += (char)(0x80 | (wc & 0x3F));
                }
            }
        }
    }
    
    int devX = x;
    int devY = y;
    ApplyTransform(it->second.windowOrgX, it->second.windowOrgY, it->second.viewportOrgX, it->second.viewportOrgY, devX, devY);

    // Font dimensions (same as TextOutA)
    int fontHeight = 16;
    int charWidth = 8;
    uint32_t fontHandle = it->second.selectedFont;
    auto fi = s_fonts.find(fontHandle);
    if (fi != s_fonts.end()) {
        int h = fi->second.height;
        fontHeight = (h < 0) ? -h : (h > 0 ? h : 16);
        charWidth = fontHeight / 2;
        if (fi->second.pitchAndFamily & 1) charWidth = 8;
    }

    // Check if drawing to a DirectDraw surface
    if (it->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
        if (surface) {
            uint32_t pixelsAddr = surface->guestBufferAddr;
            if (pixelsAddr) {
                uint8_t* pixels = guest::ptr(pixelsAddr);
                if (pixels) {
                    uint32_t color = it->second.textColor;
                    uint8_t r = color & 0xFF;
                    uint8_t g = (color >> 8) & 0xFF;
                    uint8_t b = (color >> 16) & 0xFF;
                    
                    for (int idx = 0; idx < c && idx < (int)text.length(); idx++) {
                        uint8_t u_idx = (uint8_t)text[idx];
                        const uint8_t* glyph = Font::g_font8x16[u_idx];
                        for (int gy = 0; gy < 16; gy++) {
                            uint8_t row = glyph[gy];
                            for (int gx = 0; gx < 8; gx++) {
                                if (row & (0x80 >> gx)) {
                                    int px = devX + gx;
                                    int py = devY + gy;
                                    if (px >= 0 && px < (int)surface->width && py >= 0 && py < (int)surface->height) {
                                        if (surface->bpp == 16) {
                                            uint16_t c16 = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                                            *(uint16_t*)(pixels + (py * surface->pitch + px * 2)) = c16;
                                        } else if (surface->bpp == 32) {
                                            uint8_t* p = pixels + (py * surface->pitch + px * 4);
                                            p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
                                        } else if (surface->bpp == 8) {
                                            pixels[py * surface->pitch + px] = (uint8_t)(color & 0xFF);
                                        }
                                    }
                                }
                            }
                        }
                        devX += charWidth;
                    }
                    surface->MarkDirty();
                }
            }
        }
        return 1;
    }

    DrawFallbackText(it->second, devX, devY, 0, text, it->second.textColor);
    return 1;
}

int ExtTextOutA(void* hdc, int x, int y, uint32_t options, const void* lprect, const char* lpString, uint32_t c, const void* lpDx) {
    if ((int32_t)c < 0) { guest::set_last_error(87); return 0; }
    if (TtExtTextOut(hdc, x, y, options, lprect, lpString, c, (const int*)lpDx, false)) return 1;
    // Basic wrapper to MyTextOutA but handles options?
    // Simplification: call MyTextOutA directly.
    LOG_INFO << "[ExtTextOutA] x=" << x << " y=" << y << " c=" << c << " options=0x" << std::hex << options << std::dec << std::endl;
    return TextOutA(hdc, x, y, lpString, c);
}

int ExtTextOutW(void* hdc, int x, int y, uint32_t fuOptions, const void* lprc, const wchar_t* lpString, uint32_t cbCount, const int* lpDx) {
    if ((int32_t)cbCount < 0) { guest::set_last_error(87); return 0; }
    LOG_INFO << "[ExtTextOutW] x=" << x << " y=" << y << " c=" << cbCount << " options=0x" << std::hex << fuOptions << std::dec << std::endl;
    if (TtExtTextOut(hdc, x, y, fuOptions, lprc, lpString, cbCount, lpDx, true)) return 1;
    // Delegate to TextOutW (same as ExtTextOutA delegates to TextOutA)
    return TextOutW(hdc, x, y, lpString, (int)cbCount);
}

// True when the DC's brush is hatched or tiles a bitmap (BS_HATCHED,
// BS_PATTERN, BS_DIBPATTERN, BS_DIBPATTERNPT), whose colour field is not
// what it paints.
// A window DC tiles only BS_PATTERN brushes (ddbOnly).
static bool RectangleBrushIsPattern(const GdiContext& ctx, bool ddbOnly) {
    if (ctx.selectedBrush == 0 || ctx.selectedBrush >= 0xF000) return false;
    auto brIt = s_brushes.find(ctx.selectedBrush);
    if (brIt == s_brushes.end()) return false;
    const uint32_t style = brIt->second.style;
    if (ddbOnly) return style == 3;
    return (style == 2 && brIt->second.hatch < 6) || style == 3 || style == 5 || style == 6;
}

int Rectangle(void* hdc, int left, int top, int right, int bottom) {
    LOG_INFO << "[GDI32] Rectangle(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", left=" << left << ", top=" << top << ", right=" << right << ", bottom=" << bottom << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    
    int devLeft = left;
    int devTop = top;
    int devRight = right;
    int devBottom = bottom;
    if (it->second.pathRecording) {
        TransformLPtoDP(it->second, devLeft, devTop);
        TransformLPtoDP(it->second, devRight, devBottom);
        if (devLeft > devRight) std::swap(devLeft, devRight);
        if (devTop > devBottom) std::swap(devTop, devBottom);
        if (it->second.graphicsMode != 2 && (devLeft == devRight || devTop == devBottom)) return 1;
        int adj = (it->second.graphicsMode == 2) ? 0 : -1;
        int r = devRight + adj;
        int b = devBottom + adj;
        if (it->second.arcDirection == 2) { // AD_CLOCKWISE
            it->second.pathData.push_back({r, b, 6});
            it->second.pathData.push_back({devLeft, b, 2});
            it->second.pathData.push_back({devLeft, devTop, 2});
            it->second.pathData.push_back({r, devTop, 3});
        } else {
            it->second.pathData.push_back({r, devTop, 6});
            it->second.pathData.push_back({devLeft, devTop, 2});
            it->second.pathData.push_back({devLeft, b, 2});
            it->second.pathData.push_back({r, b, 3});
        }
        return 1;
    }
    // Rectangle includes its right border after RTL mirroring, as PatBlt
    // does; unlike a recorded path this correction precedes the transform.
    if (it->second.layout & 1) { --devLeft; --devRight; }
    TransformLPtoDP(it->second, devLeft, devTop);
    TransformLPtoDP(it->second, devRight, devBottom);
    if (devLeft > devRight) std::swap(devLeft, devRight);
    if (devTop > devBottom) std::swap(devTop, devBottom);
    if (devLeft == devRight || devTop == devBottom) return 1;
    // A DC with no bitmap or surface (a display or window DC) gets no bounds
    // from the fill and outline paths below; record the rectangle's box.
    if (it->second.selectedBitmap == 0 && it->second.ddrawSurfaceAddr == 0)
        AccumulateDCBounds(it->second, devLeft, devTop, devRight, devBottom);
    
    // Draw Background (Brush)
    if (it->second.selectedBrush != 0) {
        uint32_t brushColor = 0xFFFFFF; // Default white
        if (it->second.selectedBrush >= 0xF000) {
            // Stock Objects
            switch (it->second.selectedBrush - 0xF000) {
                case 0: brushColor = 0xFFFFFF; break; // WHITE_BRUSH
                case 1: brushColor = 0xC0C0C0; break; // LTGRAY_BRUSH
                case 2: brushColor = 0x808080; break; // GRAY_BRUSH
                case 3: brushColor = 0x404040; break; // DKGRAY_BRUSH
                case 4: brushColor = 0x000000; break; // BLACK_BRUSH
                case 5: brushColor = 0xFFFFFFFF; break; // NULL_BRUSH
            }
        } else {
             auto brushIt = s_brushes.find(it->second.selectedBrush);
             if (brushIt != s_brushes.end()) {
                 brushColor = brushIt->second.color;
             }
        }
        
        // Resolve palette indices
        if (brushColor != 0xFFFFFFFF) {
            brushColor = ResolveDCColor(brushColor, it->second);
            if (IsMonoDC(it->first)) brushColor = MonoPenBrushColor(it->first, brushColor);
        }
        
        if (brushColor != 0xFFFFFFFF) { // Not NULL_BRUSH
            uint8_t brushR = brushColor & 0xFF;
            uint8_t brushG = (brushColor >> 8) & 0xFF;
            uint8_t brushB = (brushColor >> 16) & 0xFF;
    
            // Check if drawing to a DirectDraw surface
            if (it->second.ddrawSurfaceAddr != 0) {
                auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
                if (surface) {
                    uint32_t pixelsAddr = surface->guestBufferAddr;
                    if (pixelsAddr) {
                        uint8_t* pixels = guest::ptr(pixelsAddr);
                        if (pixels) {
                            LOG_INFO << "[GDI32] Rectangle drawing to DDraw surface 0x" << std::hex << it->second.ddrawSurfaceAddr 
                                     << " color=0x" << brushColor << std::dec << std::endl;
                            uint8_t ddrawPaletteFill = 0;
                            if (surface->bpp == 8) {
                                uint32_t rgb = (brushB << 16) | (brushG << 8) | brushR;
                                ddrawPaletteFill = ResolveToNearestIndex(rgb, surface->paletteAddr);
                            }
                            for (int y = devTop; y < devBottom; y++) {
                                for (int x = devLeft; x < devRight; x++) {
                                    if (x >= 0 && x < (int)surface->width && y >= 0 && y < (int)surface->height) {
                                        if (surface->bpp == 16) {
                                            uint16_t c16 = ((brushR >> 3) << 11) | ((brushG >> 2) << 5) | (brushB >> 3);
                                            *(uint16_t*)(pixels + (y * surface->pitch + x * 2)) = c16;
                                        } else if (surface->bpp == 32) {
                                            uint8_t* p = pixels + (y * surface->pitch + x * 4);
                                            p[0] = brushB; p[1] = brushG; p[2] = brushR; p[3] = 255;
                                        } else if (surface->bpp == 24) {
                                            uint8_t* p = pixels + (y * surface->pitch + x * 3);
                                            p[0] = brushB; p[1] = brushG; p[2] = brushR;
                                        } else if (surface->bpp == 8) {
                                            pixels[y * surface->pitch + x] = ddrawPaletteFill;
                                        }
                                    }
                                }
                            }
                        }
                    }
                    surface->MarkDirty();
                    MarkPrimarySurfaceDirty();  // Ensure primary surface is also marked dirty for deferred present thread
                    if (DDraw::ShouldPresentDirectDrawNow(false)) {
                        DDraw::RenderDirectDrawFrame();
                    }
                }
            } else if (RectangleBrushIsPattern(it->second, it->second.selectedBitmap == 0)) {
                // Hatched and pattern brushes tile through PatBlt's brush
                // paths. The fill stops short of the right and bottom edges,
                // and of the left and top ones too when a pen outlines it.
                const bool nullPen = it->second.selectedPen == 0 || it->second.selectedPen == 0xF008;
                int32_t l = devLeft + (nullPen ? 0 : 1), t = devTop + (nullPen ? 0 : 1);
                int32_t r = devRight - 1, b = devBottom - 1;
                if (r > l && b > t) {
                    TransformDPtoLP(it->second, l, t);
                    TransformDPtoLP(it->second, r, b);
                    const uint32_t rop2 = (it->second.rop2 >= 1 && it->second.rop2 <= 16) ? it->second.rop2 : 13;
                    PatBltInternal(hdc, std::min(l, r), std::min(t, b), std::abs(r - l), std::abs(b - t),
                                   Rop2AsPatRop3(rop2), false);
                    it = s_deviceContexts.find(dcHandle);
                    if (it == s_deviceContexts.end()) return 1;
                }
            } else if (it->second.selectedBitmap != 0) {
                auto bmpIt = s_bitmaps.find(it->second.selectedBitmap);
                if (bmpIt != s_bitmaps.end()) {
                    GdiBitmap& bmp = bmpIt->second;
                    int pitch = (bmp.guestBitsAddr != 0) ? (int)bmp.DibPitch() : (bmp.width * (bmp.bpp / 8));
                    uint32_t brushRgb = (brushB << 16) | (brushG << 8) | brushR;
                    uint8_t paletteFill = (bmp.bpp == 8) ? (uint8_t)GetNearestPaletteIndex((void*)(uintptr_t)it->second.selectedPalette, brushRgb) : 0;
                    // An 8bpp DIB section fills with its own colour table's index.
                    if (bmp.bpp == 8) {
                        uint32_t idx = 0, dummyRgb = 0;
                        (void)dummyRgb;
                        if (DibFgIndex(bmp.handle, it->first, brushColor, idx)) paletteFill = (uint8_t)idx;
                    }
                    for (int y = devTop + 1; y < devBottom - 1; y++) {
                        if (y < 0 || y >= bmp.height) continue;
                        uint8_t* row = nullptr;
                        if (bmp.guestBitsAddr != 0) {
                            uint32_t yCoord = bmp.topDown ? y : (bmp.height - 1 - y);
                            row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
                        } else {
                            row = bmp.pixels.data() + y * pitch;
                        }
                        if (!row) continue;
                        for (int x = devLeft + 1; x < devRight - 1; x++) {
                            if (x < 0 || x >= bmp.width) continue;
                            if (it->second.hasAppClipRegion) {
                                bool ok = false;
                                if (it->second.clipRects.empty()) {
                                    ok = (x >= it->second.clipLeft && x < it->second.clipRight &&
                                          y >= it->second.clipTop && y < it->second.clipBottom);
                                } else {
                                    for (const auto& rc : it->second.clipRects) {
                                        if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom) { ok = true; break; }
                                    }
                                }
                                if (!ok) continue;
                            }
                            if (bmp.bpp == 32) {
                                Put32(row + x * 4, brushR, brushG, brushB, (bmp.guestBitsAddr != 0) ? 0 : 255, bmp);
                            } else if (bmp.bpp == 24) {
                                uint8_t* p = row + x * 3;
                                p[0] = brushB; p[1] = brushG; p[2] = brushR;
                            } else if (bmp.bpp == 16) {
                                *(uint16_t*)(row + x * 2) = Encode16(brushR, brushG, brushB, bmp);
                            } else if (bmp.bpp == 8) {
                                row[x] = paletteFill;
                            } else if (bmp.bpp == 4 || bmp.bpp == 1) {
                                uint32_t idx = 0, dummyRgb = 0;
                                (void)dummyRgb;
                                if (!DibFgIndex(bmp.handle, it->first, brushColor, idx))
                                    idx = paletteFill;
                                if (bmp.bpp == 1) {
                                    if (idx & 1) row[x >> 3] |= (0x80 >> (x & 7));
                                    else row[x >> 3] &= ~(0x80 >> (x & 7));
                                } else {
                                    if (x & 1) row[x >> 1] = (row[x >> 1] & 0xF0) | (idx & 0x0F);
                                    else row[x >> 1] = (row[x >> 1] & 0x0F) | ((idx & 0x0F) << 4);
                                }
                            }
                        }
                    }
                }
            } else if (devRight > devLeft && devBottom > devTop &&
                       (int64_t)(devRight - devLeft) * (devBottom - devTop) <= (1 << 24) &&
                       User32::SurfaceExists(it->second.targetWindow, it->second.isWindowDC)) {
                // Same as FillRect: the fill honours the DC's clip region.
                const int w = devRight - devLeft, h = devBottom - devTop;
                std::vector<uint8_t> fill((size_t)w * h * 4);
                for (size_t i = 0; i < fill.size(); i += 4) {
                    fill[i] = brushB; fill[i + 1] = brushG; fill[i + 2] = brushR; fill[i + 3] = 255;
                }
                User32::SurfaceDropTextUnder(it->second.targetWindow, devLeft, devTop, w, h, it->second.isWindowDC);
                BlitToWindowClipped(it->second, fill.data(), devLeft, devTop, w, h);
            } else {
                User32::SurfaceFill(it->second.targetWindow, devLeft, devTop, devRight - devLeft,
                                    devBottom - devTop, brushColor, it->second.isWindowDC);
            }
        }
    }
    
    // Draw Outline (Pen) - using 4 lines
    if (it->second.selectedPen != 0) {
        uint32_t penColor = 0; // Black default
        // Handle stock pens too
        if (it->second.selectedPen >= 0xF000) {
             switch(it->second.selectedPen - 0xF000) {
                 case 6: penColor = 0xFFFFFF; break; // WHITE_PEN
                 case 7: penColor = 0; break; // BLACK_PEN
                 case 8: penColor = 0xFFFFFFFF; break; // NULL_PEN
             }
        } else {
            auto penIt = s_pens.find(it->second.selectedPen);
            if (penIt != s_pens.end()) {
                penColor = penIt->second.color;
            }
        }
        
        if (penColor != 0xFFFFFFFF) {
            penColor = ResolveDCColor(penColor, it->second);
            if (IsMonoDC(it->first)) penColor = MonoPenBrushColor(it->first, penColor);
            // Outline into the window's pixel layer, as LineTo does.
            const bool outlineToAccum = it->second.selectedBitmap == 0 &&
                                        it->second.targetWindow != 0 &&
                                        User32::SurfaceExists(it->second.targetWindow, it->second.isWindowDC);

            int dashStep = 0;
            auto drawOutlineLine = [&](int x1, int y1, int x2, int y2) {
                if (outlineToAccum) {
                    // SurfaceLine takes 0x00RRGGBB; penColor is a COLORREF.
                    const uint32_t rgb = ((penColor & 0xFF) << 16) | (penColor & 0xFF00) |
                                         ((penColor >> 16) & 0xFF);
                    User32::SurfaceLine(it->second.targetWindow, x1, y1, x2, y2, rgb,
                                                   13, false, it->second.isWindowDC);
                    return;
                } else if (it->second.selectedBitmap != 0) {
                    const int steps = std::max(std::abs(x2 - x1), std::abs(y2 - y1));
                    // These outline endpoints are already in device space.
                    // LineTo expects logical coordinates and transforms them.
                    TransformDPtoLP(it->second, x1, y1);
                    TransformDPtoLP(it->second, x2, y2);
                    int savedX = it->second.currentX;
                    int savedY = it->second.currentY;
                    it->second.currentX = x1;
                    it->second.currentY = y1;
                    LineToInternal(hdc, x2, y2, dashStep);
                    dashStep += steps;
                    it->second.currentX = savedX;
                    it->second.currentY = savedY;
                } else {
                    User32::SurfaceLine(it->second.targetWindow, x1, y1, x2, y2,
                                        ((penColor & 0xFF) << 16) | (penColor & 0xFF00) | ((penColor >> 16) & 0xFF),
                                        13, false, it->second.isWindowDC);
                }
            };

            // Cosmetic rectangle dashes continue around the perimeter,
            // starting at the upper-right corner and proceeding left.
            // A 1x1 rectangle has four coincident endpoints and draws no pixels.
            drawOutlineLine(devRight - 1, devTop, devLeft, devTop);
            drawOutlineLine(devLeft, devTop, devLeft, devBottom - 1);
            drawOutlineLine(devLeft, devBottom - 1, devRight - 1, devBottom - 1);
            drawOutlineLine(devRight - 1, devBottom - 1, devRight - 1, devTop);
        }
    }
    
    return 1;
}

int MoveToEx(void* hdc, int x, int y, void* lppt) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    if (lppt) {
        uint8_t* ptr = guest::ptr((uintptr_t)lppt);
        if (ptr) {
            *(int32_t*)ptr = it->second.currentX;
            *(int32_t*)(ptr + 4) = it->second.currentY;
        }
    }

    it->second.currentX = x;
    it->second.currentY = y;

    // Path recording: store PT_MOVETO
    if (it->second.pathRecording) {
        GdiPathPoint pt;
        pt.x = x; pt.y = y; pt.type = 6; // PT_MOVETO
        it->second.pathData.push_back(pt);
        if (!lppt) return 1; // skip actual drawing when recording
    }
    return 1;
}

int LineTo(void* hdc, int x, int y) {
    return LineToInternal(hdc, x, y, 0);
}

int LineToInternal(void* hdc, int x, int y, int dashStart) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    // Path recording: store PT_LINETO, update position, skip drawing
    if (it->second.pathRecording) {
        GdiPathPoint pt;
        pt.x = x; pt.y = y; pt.type = 2; // PT_LINETO
        it->second.pathData.push_back(pt);
        it->second.currentX = x;
        it->second.currentY = y;
        return 1;
    }
    
    int x1 = it->second.currentX;
    int y1 = it->second.currentY;
    int x2 = x;
    int y2 = y;
    
    // Update current position
    it->second.currentX = x;
    it->second.currentY = y;

    if (DrawWidePenLines(dcHandle, {{{x1, y1}, {x2, y2}}}, false)) return 1;
    
    int32_t devX1 = x1, devY1 = y1, devX2 = x2, devY2 = y2;
    TransformLPtoDP(it->second, devX1, devY1);
    TransformLPtoDP(it->second, devX2, devY2);

    uint32_t penColor = 0; // Black default
    int penStyle = 0;
    int penWidth = 1;
    if (it->second.selectedPen >= 0xF000) {
        switch(it->second.selectedPen - 0xF000) {
            case 6: penColor = 0xFFFFFF; break; // WHITE_PEN
            case 7: penColor = 0; break; // BLACK_PEN
            case 8: penColor = 0xFFFFFFFF; break; // NULL_PEN
        }
    } else {
        auto penIt = s_pens.find(it->second.selectedPen);
        if (penIt != s_pens.end()) {
            penColor = penIt->second.color;
            penStyle = penIt->second.style;
            penWidth = penIt->second.width;
        }
    }

    if (it->second.boundsEnabled) {
        int bLeft = std::min(devX1, devX2);
        int bTop = std::min(devY1, devY2);
        int bRight = std::max(devX1, devX2) + 1;
        int bBottom = std::max(devY1, devY2) + 1;
        if ((penStyle & 0x000F0000) == 0x00010000) { // PS_GEOMETRIC
            int inflate = penWidth + 2;
            uint32_t join = penStyle & 0x0000F000;
            uint32_t endcap = penStyle & 0x00000F00;
            if (join == 0x00002000) { // PS_JOIN_MITER
                inflate *= 5;
                if (endcap == 0x00000100) // PS_ENDCAP_SQUARE
                    inflate = (inflate * 3 + 1) / 2;
            } else {
                if (endcap == 0x00000100) // PS_ENDCAP_SQUARE
                    inflate = inflate - inflate / 4;
                else
                    inflate = (inflate + 1) / 2;
            }
            bLeft -= inflate;
            bTop -= inflate;
            bRight += inflate;
            bBottom += inflate;
        } else if (penWidth > 1) {
            int half = penWidth / 2;
            bLeft -= half;
            bTop -= half;
            bRight += half;
            bBottom += half;
        }
        AccumulateDCBounds(it->second, bLeft, bTop, bRight, bBottom);
    }
    
    if (penColor == 0xFFFFFFFF) return 1; // NULL_PEN
    const uint32_t penRef = penColor;
    penColor = ResolveDCColor(penColor, it->second);
    if (IsMonoDC(dcHandle)) penColor = MonoPenBrushColor(dcHandle, penColor);
    
    if (it->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
        if (surface) {
            uint32_t pixelsAddr = surface->guestBufferAddr;
            if (pixelsAddr) {
                uint8_t* pixels = guest::ptr(pixelsAddr);
                if (pixels) {
                    uint8_t r = (penColor >> 16) & 0xFF;
                    uint8_t g = (penColor >> 8) & 0xFF;
                    uint8_t b = penColor & 0xFF;
                    uint32_t rgb = (b << 16) | (g << 8) | r;
                    int sw = (int)surface->width, sh = (int)surface->height;
                    int sp = (int)surface->pitch;

                    if (devY1 == devY2) {
                        // ── Horizontal line fast path ──
                        int x1 = devX1, x2 = devX2;
                        if (x1 > x2) { int t = x1; x1 = x2; x2 = t; }
                        if (x1 < 0) x1 = 0;
                        if (x2 >= sw) x2 = sw - 1;
                        if (x1 <= x2 && (uint32_t)devY1 < (uint32_t)sh) {
                            uint8_t* row = pixels + devY1 * sp;
                            int count = x2 - x1 + 1;
                            if (surface->bpp == 32) {
                                uint8_t* dst = row + x1 * 4;
                                for (int i = 0; i < count; i++) { dst[0]=b; dst[1]=g; dst[2]=r; dst[3]=255; dst += 4; }
                            } else if (surface->bpp == 24) {
                                uint8_t* dst = row + x1 * 3;
                                for (int i = 0; i < count; i++) { dst[0]=b; dst[1]=g; dst[2]=r; dst += 3; }
                            } else if (surface->bpp == 16) {
                                uint16_t c16 = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                                uint16_t* dst = (uint16_t*)(row + x1 * 2);
                                for (int i = 0; i < count; i++) dst[i] = c16;
                            } else if (surface->bpp == 8) {
                                uint8_t idx = ResolveToNearestIndex(rgb, surface->paletteAddr);
                                memset(row + x1, idx, count);
                            }
                        }
                    } else if (devX1 == devX2) {
                        // ── Vertical line fast path ──
                        int y1 = devY1, y2 = devY2;
                        if (y1 > y2) { int t = y1; y1 = y2; y2 = t; }
                        if (y1 < 0) y1 = 0;
                        if (y2 >= sh) y2 = sh - 1;
                        if (y1 <= y2 && (uint32_t)devX1 < (uint32_t)sw) {
                            int x = devX1;
                            if (surface->bpp == 32) {
                                for (int y = y1; y <= y2; y++) {
                                    uint8_t* p = pixels + y * sp + x * 4;
                                    p[0]=b; p[1]=g; p[2]=r; p[3]=255;
                                }
                            } else if (surface->bpp == 24) {
                                for (int y = y1; y <= y2; y++) {
                                    uint8_t* p = pixels + y * sp + x * 3;
                                    p[0]=b; p[1]=g; p[2]=r;
                                }
                            } else if (surface->bpp == 16) {
                                uint16_t c16 = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                                for (int y = y1; y <= y2; y++)
                                    *(uint16_t*)(pixels + y * sp + x * 2) = c16;
                            } else if (surface->bpp == 8) {
                                uint8_t idx = ResolveToNearestIndex(rgb, surface->paletteAddr);
                                for (int y = y1; y <= y2; y++)
                                    pixels[y * sp + x] = idx;
                            }
                        }
                    } else {
                        // ── Diagonal: optimised Bresenham (resolve bpp outside loop) ──
                        int dx = abs(devX2 - devX1), sx = devX1 < devX2 ? 1 : -1;
                        int dy = -abs(devY2 - devY1), sy = devY1 < devY2 ? 1 : -1;
                        int err = dx + dy, e2;
                        int curX = devX1, curY = devY1;
                        if (surface->bpp == 32) {
                            while (true) {
                                if ((uint32_t)curX < (uint32_t)sw && (uint32_t)curY < (uint32_t)sh) {
                                    uint8_t* p = pixels + curY * sp + curX * 4;
                                    p[0]=b; p[1]=g; p[2]=r; p[3]=255;
                                }
                                if (curX == devX2 && curY == devY2) break;
                                e2 = 2 * err;
                                if (e2 >= dy) { err += dy; curX += sx; }
                                if (e2 <= dx) { err += dx; curY += sy; }
                            }
                        } else if (surface->bpp == 24) {
                            while (true) {
                                if ((uint32_t)curX < (uint32_t)sw && (uint32_t)curY < (uint32_t)sh) {
                                    uint8_t* p = pixels + curY * sp + curX * 3;
                                    p[0]=b; p[1]=g; p[2]=r;
                                }
                                if (curX == devX2 && curY == devY2) break;
                                e2 = 2 * err;
                                if (e2 >= dy) { err += dy; curX += sx; }
                                if (e2 <= dx) { err += dx; curY += sy; }
                            }
                        } else if (surface->bpp == 16) {
                            uint16_t c16 = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                            while (true) {
                                if ((uint32_t)curX < (uint32_t)sw && (uint32_t)curY < (uint32_t)sh)
                                    *(uint16_t*)(pixels + curY * sp + curX * 2) = c16;
                                if (curX == devX2 && curY == devY2) break;
                                e2 = 2 * err;
                                if (e2 >= dy) { err += dy; curX += sx; }
                                if (e2 <= dx) { err += dx; curY += sy; }
                            }
                        } else if (surface->bpp == 8) {
                            uint8_t idx = ResolveToNearestIndex(rgb, surface->paletteAddr);
                            while (true) {
                                if ((uint32_t)curX < (uint32_t)sw && (uint32_t)curY < (uint32_t)sh)
                                    pixels[curY * sp + curX] = idx;
                                if (curX == devX2 && curY == devY2) break;
                                e2 = 2 * err;
                                if (e2 >= dy) { err += dy; curX += sx; }
                                if (e2 <= dx) { err += dx; curY += sy; }
                            }
                        }
                    }
                    surface->MarkDirty();
                    // MarkPrimarySurfaceDirty deferred: caller responsible
                }
            }
        }
    } else if (it->second.selectedBitmap != 0) {
        auto bmpIt = s_bitmaps.find(it->second.selectedBitmap);
        if (bmpIt != s_bitmaps.end()) {
            GdiBitmap& bmp = bmpIt->second;
            int pitch = (bmp.guestBitsAddr != 0) ? (int)bmp.DibPitch() : (bmp.width * (bmp.bpp / 8));
            uint8_t r = penColor & 0xFF;
            uint8_t g = (penColor >> 8) & 0xFF;
            uint8_t b = (penColor >> 16) & 0xFF;
            uint32_t rgb = (b << 16) | (g << 8) | r;

            int adx = abs(devX2 - devX1), sx = devX1 < devX2 ? 1 : -1;
            int ady = abs(devY2 - devY1), sy = devY1 < devY2 ? 1 : -1;
            bool xMajor = (adx >= ady);
            int majorSteps = xMajor ? adx : ady;
            int err = xMajor ? (2 * ady - adx + (sy < 0 ? 0 : -1))
                             : (2 * adx - ady + (sx < 0 ? 0 : -1));

            const int rop2 = (it->second.rop2 >= 1 && it->second.rop2 <= 16) ? it->second.rop2 : kR2CopyPen;
            const bool copy = rop2 == kR2CopyPen;
            const uint32_t baseStyle = penStyle & 0xF;
            const bool opaqueBk = (it->second.bkMode == 2);
            uint32_t bkRgb = ResolveDCColor(it->second.bkColor, it->second);
            if (bmp.monochrome)
                bkRgb = penRef == it->second.bkColor ? penColor : (penColor ^ 0xFFFFFF);
            const uint8_t bkR = bkRgb & 0xFF, bkG = (bkRgb >> 8) & 0xFF, bkB = (bkRgb >> 16) & 0xFF;
            auto isDashOn = [&](int step) -> bool {
                switch (baseStyle) {
                case 1: return (step % 24) < 18; // PS_DASH
                case 2: return (step % 6) < 3;   // PS_DOT
                case 3: { int m = step % 24; return m < 9 || (m >= 15 && m < 18); } // PS_DASHDOT
                case 4: { int m = step % 24; return m < 9 || (m >= 12 && m < 15) || (m >= 18 && m < 21); } // PS_DASHDOTDOT
                case 8: return (step % 2) == 0;  // PS_ALTERNATE
                default: return true;
                }
            };
            // Indexed DIB: pen and background as colour-table indices; ROP2
            // runs on the index.
            const bool indexedDib = bmp.guestBitsAddr != 0 && bmp.bpp <= 8;
            uint32_t fgIdx = 0, bkIdx = 0;
            if (indexedDib) {
                if (!DibFgIndex(bmp.handle, it->first, penColor, fgIdx))
                    fgIdx = ResolveToNearestIndex(rgb, it->second.selectedPalette);
                bkIdx = DibBgIndex(bmp.handle, it->first, penColor, fgIdx,
                                   ResolveToNearestIndex(bkRgb, it->second.selectedPalette));
            }
            int curX = devX1, curY = devY1;
            for (int stepIdx = 0; stepIdx < majorSteps; ++stepIdx) {
                const bool dashOn = isDashOn(dashStart + stepIdx);
                if (dashOn || (opaqueBk && baseStyle != 8 && baseStyle != 0)) {
                const uint8_t pr = dashOn ? r : bkR;
                const uint8_t pg = dashOn ? g : bkG;
                const uint8_t pb = dashOn ? b : bkB;
                const uint32_t prgb = dashOn ? rgb : bkRgb;
                auto inClip = [&]() -> bool {
                    if (!it->second.hasAppClipRegion) return true;
                    if (it->second.clipRects.empty()) {
                        return curX >= it->second.clipLeft && curX < it->second.clipRight &&
                               curY >= it->second.clipTop && curY < it->second.clipBottom;
                    }
                    for (const auto& rc : it->second.clipRects) {
                        if (curX >= rc.left && curX < rc.right && curY >= rc.top && curY < rc.bottom) return true;
                    }
                    return false;
                };
                if (curX >= 0 && curX < bmp.width && curY >= 0 && curY < bmp.height && inClip()) {
                    uint8_t* row = nullptr;
                    if (bmp.guestBitsAddr != 0) {
                        uint32_t yCoord = bmp.topDown ? curY : (bmp.height - 1 - curY);
                        row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
                    } else {
                        row = bmp.pixels.data() + curY * pitch;
                    }
                    if (row && indexedDib) {
                        const uint32_t penIdx = dashOn ? fgIdx : bkIdx;
                        const uint32_t out = copy ? penIdx : ApplyRop2(rop2, penIdx, GetIndexedPixel(row, curX, bmp.bpp));
                        PutIndexedPixel(row, curX, bmp.bpp, out & ((1u << bmp.bpp) - 1));
                    } else if (row && !copy && bmp.bpp == 16) {
                        uint16_t* p = (uint16_t*)(row + curX * 2);
                        *p = (uint16_t)ApplyRop2(rop2, (uint32_t)Encode16(pr, pg, pb, bmp), (uint32_t)*p);
                    } else if (row && !copy && HasCustom32Masks(bmp)) {
                        uint32_t* p = (uint32_t*)(row + curX * 4);
                        *p = ApplyRop2(rop2, Encode32(pr, pg, pb, bmp), *p);
                    } else if (row && !copy && (bmp.bpp == 32 || bmp.bpp == 24)) {
                        uint8_t* p = row + curX * (bmp.bpp / 8);
                        p[0] = ApplyRop2(rop2, pb, p[0]);
                        p[1] = ApplyRop2(rop2, pg, p[1]);
                        p[2] = ApplyRop2(rop2, pr, p[2]);
                        if (bmp.bpp == 32) p[3] = ApplyRop2(rop2, 0, p[3]);
                    } else if (row && !copy && bmp.bpp == 8) {
                        row[curX] = ApplyRop2(rop2, ResolveToNearestIndex(prgb, it->second.selectedPalette), row[curX]);
                    } else if (row) {
                        if (bmp.bpp == 32) {
                            Put32(row + curX * 4, pr, pg, pb, (bmp.guestBitsAddr != 0) ? 0 : 255, bmp);
                        } else if (bmp.bpp == 24) {
                            uint8_t* p = row + curX * 3;
                            p[0] = pb; p[1] = pg; p[2] = pr;
                        } else if (bmp.bpp == 16) {
                            *(uint16_t*)(row + curX * 2) = Encode16(pr, pg, pb, bmp);
                        } else if (bmp.bpp == 8) {
                            row[curX] = ResolveToNearestIndex(prgb, it->second.selectedPalette);
                        } else if (bmp.bpp == 4 || bmp.bpp == 1) {
                            uint32_t penIdx = 0, dummyRgb = 0;
                            if (!DibColorToIndex(bmp.handle, it->first, prgb, penIdx, dummyRgb))
                                penIdx = ResolveToNearestIndex(prgb, it->second.selectedPalette);
                            if (bmp.bpp == 1) {
                                if (penIdx & 1) row[curX >> 3] |= (0x80 >> (curX & 7));
                                else row[curX >> 3] &= ~(0x80 >> (curX & 7));
                            } else {
                                if (curX & 1) row[curX >> 1] = (row[curX >> 1] & 0xF0) | (penIdx & 0x0F);
                                else row[curX >> 1] = (row[curX >> 1] & 0x0F) | ((penIdx & 0x0F) << 4);
                            }
                        }
                    }
                }
                }
                if (xMajor) {
                    curX += sx;
                    if (err >= 0) { curY += sy; err -= 2 * adx; }
                    err += 2 * ady;
                } else {
                    curY += sy;
                    if (err >= 0) { curX += sx; err -= 2 * ady; }
                    err += 2 * adx;
                }
            }
        }
    } else if (it->second.targetWindow != 0) {
        // LineTo leaves out the end point; only matters for non-copy modes,
        // where it keeps joined segments from inverting a pixel twice.
        const int rop2 = it->second.rop2;
        User32::SurfaceLine(it->second.targetWindow, devX1, devY1, devX2, devY2, penColor,
                                       rop2, rop2 != kR2CopyPen, it->second.isWindowDC);
    }
    
    return 1;
}

uint32_t SetPixel(void* hdc, int x, int y, uint32_t color) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0xFFFFFFFF;
    
    int devX = x, devY = y;
    ApplyTransform(it->second.windowOrgX, it->second.windowOrgY, it->second.viewportOrgX, it->second.viewportOrgY, devX, devY);
    
    bool pixelWritten = false;
    uint32_t resolvedColor = ResolveDCColor(color, it->second);
    if (IsMonoDC(dcHandle)) {
        resolvedColor = ((color >> 16) == 0x10FF)
            ? ((color & 0xFFFF) == 1 ? 0xFFFFFF : 0x000000)
            : NearestMonoColor(resolvedColor);
    }
    
    if (it->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
        if (surface) {
            uint32_t pixelsAddr = surface->guestBufferAddr;
            if (pixelsAddr) {
                uint8_t* pixels = guest::ptr(pixelsAddr);
                if (pixels) {
                    if (devX >= 0 && devX < (int)surface->width && devY >= 0 && devY < (int)surface->height) {
                        pixelWritten = true;
                        uint8_t r = resolvedColor & 0xFF;
                        uint8_t g = (resolvedColor >> 8) & 0xFF;
                        uint8_t b = (resolvedColor >> 16) & 0xFF;
                        uint32_t rgb = (r << 16) | (g << 8) | b;
                        
                        if (surface->bpp == 16) {
                            uint16_t c16 = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                            *(uint16_t*)(pixels + (devY * surface->pitch + devX * 2)) = c16;
                        } else if (surface->bpp == 32) {
                            uint8_t* p = pixels + (devY * surface->pitch + devX * 4);
                            p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
                        } else if (surface->bpp == 24) {
                            uint8_t* p = pixels + (devY * surface->pitch + devX * 3);
                            p[0] = b; p[1] = g; p[2] = r;
                        } else if (surface->bpp == 8) {
                            uint8_t index = ResolveToNearestIndex(rgb, surface->paletteAddr);
                            pixels[devY * surface->pitch + devX] = index;
                        }
                        surface->MarkDirty();
                        MarkPrimarySurfaceDirty();
                    }
                }
            }
        }
    } else if (it->second.selectedBitmap != 0) {
        auto bmpIt = s_bitmaps.find(it->second.selectedBitmap);
        if (bmpIt != s_bitmaps.end() && devX >= 0 && devX < bmpIt->second.width && devY >= 0 && devY < bmpIt->second.height) {
            GdiBitmap& bmp = bmpIt->second;
            int pitch = (bmp.guestBitsAddr != 0) ? (int)bmp.DibPitch() : (bmp.width * (bmp.bpp / 8));
            uint8_t* row = nullptr;
            if (bmp.guestBitsAddr != 0) {
                uint32_t yCoord = bmp.topDown ? devY : (bmp.height - 1 - devY);
                row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
            } else if (!bmp.pixels.empty()) {
                row = bmp.pixels.data() + devY * bmp.width * 4;
            }
            uint32_t dibIdx = 0, dibRgb = 0;
            if (row && DibColorToIndex(it->second.selectedBitmap, dcHandle, color, dibIdx, dibRgb)) {
                // Indexed DIB section: write the nearest colour-table index.
                pixelWritten = true;
                const int bit = devX * bmp.bpp;
                const uint8_t mask = (uint8_t)(((1u << bmp.bpp) - 1) << (8 - bmp.bpp - (bit & 7)));
                const int shift = 8 - bmp.bpp - (bit & 7);
                const uint32_t out = ApplyRop2(it->second.rop2, dibIdx, (uint32_t)((row[bit >> 3] & mask) >> shift));
                const uint8_t val = (uint8_t)(out << shift);
                row[bit >> 3] = (uint8_t)((row[bit >> 3] & ~mask) | (val & mask));
                resolvedColor = dibRgb;
            } else if (row) {
                pixelWritten = true;
                if (bmp.guestBitsAddr != 0 && bmp.bpp == 8) {
                    uint8_t outIdx = 0;
                    uint32_t outRgb = 0;
                    if (!bmp.palIndices.empty()) {
                        auto palIt = s_palettes.find(it->second.selectedPalette);
                        if ((color >> 16) == 0x10FF) { // DIBINDEX(n)
                            uint16_t rawIdx = (uint16_t)(color & 0xFFFF);
                            if (rawIdx < bmp.palIndices.size()) {
                                outIdx = (uint8_t)rawIdx;
                                uint16_t palIdx = bmp.palIndices[rawIdx];
                                if (palIt != s_palettes.end() && !palIt->second.entries.empty()) {
                                    outRgb = palIt->second.entries[palIdx % palIt->second.entries.size()] & 0xFFFFFF;
                                }
                            } else {
                                outIdx = (uint8_t)(rawIdx & 0xFF);
                                outRgb = 0;
                            }
                        } else if (palIt != s_palettes.end() && !palIt->second.entries.empty()) {
                            uint8_t r = color & 0xFF, g = (color >> 8) & 0xFF, b = (color >> 16) & 0xFF;
                            int bestDist = 0x7FFFFFFF;
                            uint16_t bestPal = 0;
                            for (size_t i = 0; i < palIt->second.entries.size(); ++i) {
                                uint32_t e = palIt->second.entries[i];
                                int dr = (int)(e & 0xFF) - r, dg = (int)((e >> 8) & 0xFF) - g, db = (int)((e >> 16) & 0xFF) - b;
                                int d = dr*dr + dg*dg + db*db;
                                if (d < bestDist) { bestDist = d; bestPal = (uint16_t)i; }
                            }
                            for (size_t j = 0; j < bmp.palIndices.size(); ++j) {
                                if (bmp.palIndices[j] == bestPal) { outIdx = (uint8_t)j; break; }
                            }
                            outRgb = palIt->second.entries[bestPal] & 0xFFFFFF;
                        }
                    } else {
                        outIdx = ResolveToNearestIndex(color, it->second.selectedPalette);
                        outRgb = color & 0xFFFFFF;
                    }
                    row[devX] = ApplyRop2(it->second.rop2, outIdx, row[devX]);
                    resolvedColor = outRgb;
                } else if (bmp.guestBitsAddr != 0 && HasCustom32Masks(bmp)) {
                    uint8_t r = resolvedColor & 0xFF, g = (resolvedColor >> 8) & 0xFF, b = (resolvedColor >> 16) & 0xFF;
                    const uint32_t c32 = Encode32(r, g, b, bmp);
                    uint32_t* p32 = (uint32_t*)(row + devX * 4);
                    *p32 = ApplyRop2(it->second.rop2, c32, *p32);
                    Decode32(c32, bmp, r, g, b);
                    resolvedColor = r | (g << 8) | (b << 16);
                } else if (bmp.guestBitsAddr != 0 && bmp.bpp == 32) {
                    uint8_t* p = row + devX * 4;
                    uint8_t pr = resolvedColor & 0xFF, pg = (resolvedColor >> 8) & 0xFF, pb = (resolvedColor >> 16) & 0xFF;
                    p[0] = ApplyRop2(it->second.rop2, pb, p[0]);
                    p[1] = ApplyRop2(it->second.rop2, pg, p[1]);
                    p[2] = ApplyRop2(it->second.rop2, pr, p[2]);
                    p[3] = ApplyRop2(it->second.rop2, (uint8_t)0, p[3]);
                    resolvedColor = pr | (pg << 8) | (pb << 16);
                } else if (bmp.guestBitsAddr != 0 && bmp.bpp == 24) {
                    uint8_t* p = row + devX * 3;
                    uint8_t pr = resolvedColor & 0xFF, pg = (resolvedColor >> 8) & 0xFF, pb = (resolvedColor >> 16) & 0xFF;
                    p[0] = ApplyRop2(it->second.rop2, pb, p[0]);
                    p[1] = ApplyRop2(it->second.rop2, pg, p[1]);
                    p[2] = ApplyRop2(it->second.rop2, pr, p[2]);
                    resolvedColor = pr | (pg << 8) | (pb << 16);
                } else if (bmp.guestBitsAddr != 0 && bmp.bpp == 16) {
                    uint16_t* p16 = (uint16_t*)(row + devX * 2);
                    uint8_t r = resolvedColor & 0xFF, g = (resolvedColor >> 8) & 0xFF, b = (resolvedColor >> 16) & 0xFF;
                    uint16_t c16 = Encode16(r, g, b, bmp);
                    *p16 = (uint16_t)ApplyRop2(it->second.rop2, (uint32_t)c16, (uint32_t)*p16);
                    Decode16(c16, bmp, r, g, b);
                    resolvedColor = r | (g << 8) | (b << 16);
                } else if (bmp.guestBitsAddr == 0) {
                    uint8_t* p = row + devX * 4;
                    uint8_t pr = resolvedColor & 0xFF, pg = (resolvedColor >> 8) & 0xFF, pb = (resolvedColor >> 16) & 0xFF;
                    p[0] = ApplyRop2(it->second.rop2, pb, p[0]);
                    p[1] = ApplyRop2(it->second.rop2, pg, p[1]);
                    p[2] = ApplyRop2(it->second.rop2, pr, p[2]);
                    p[3] = 255;
                    resolvedColor = pr | (pg << 8) | (pb << 16);
                }
            }
        }
    } else if (it->second.targetWindow != 0) {
        User32::SurfaceFill(it->second.targetWindow, devX, devY, 1, 1, resolvedColor, it->second.isWindowDC);
        // Cache pixel for GetPixel readback on desktop DCs
        it->second.pixelCache[((uint64_t)(uint32_t)devY << 32) | (uint32_t)devX] = resolvedColor;
        pixelWritten = true;
    }
    
    if (pixelWritten) {
        AccumulateDCBounds(it->second, devX, devY, devX + 1, devY + 1);
    }
    return pixelWritten ? resolvedColor : 0xFFFFFFFF;
}

uint32_t GetPixel(void* hdc, int x, int y) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0xFFFFFFFF;
    
    int devX = x, devY = y;
    ApplyTransform(it->second.windowOrgX, it->second.windowOrgY, it->second.viewportOrgX, it->second.viewportOrgY, devX, devY);
    
    if (it->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
        if (surface) {
            uint32_t pixelsAddr = surface->guestBufferAddr;
            if (pixelsAddr) {
                uint8_t* pixels = guest::ptr(pixelsAddr);
                if (pixels) {
                    if (devX >= 0 && devX < (int)surface->width && devY >= 0 && devY < (int)surface->height) {
                        if (surface->bpp == 16) {
                            uint16_t c16 = *(uint16_t*)(pixels + (devY * surface->pitch + devX * 2));
                            uint8_t r = (c16 >> 10) << 3;
                            uint8_t g = ((c16 >> 5) & 0x1F) << 3;
                            uint8_t b = (c16 & 0x1F) << 3;
                            return (b << 16) | (g << 8) | r;
                        } else if (surface->bpp == 32) {
                            uint8_t* p = pixels + (devY * surface->pitch + devX * 4);
                            return (p[2] << 16) | (p[1] << 8) | p[0];
                        } else if (surface->bpp == 24) {
                            uint8_t* p = pixels + (devY * surface->pitch + devX * 3);
                            return (p[2] << 16) | (p[1] << 8) | p[0];
                        } else if (surface->bpp == 8) {
                            uint8_t index = pixels[devY * surface->pitch + devX];
                            // Resolve index to RGB using the surface's palette
                            auto palIt = s_palettes.find(surface->paletteAddr);
                            if (palIt != s_palettes.end() && index < palIt->second.entries.size()) {
                                return palIt->second.entries[index] & 0xFFFFFF;
                            }
                            return 0; // Default to black if palette not found or index out of bounds
                        }
                    }
                }
            }
        }
    }
    
    if (it->second.selectedBitmap != 0) {
        auto bmpIt = s_bitmaps.find(it->second.selectedBitmap);
        if (bmpIt != s_bitmaps.end() && devX >= 0 && devX < bmpIt->second.width && devY >= 0 && devY < bmpIt->second.height) {
            const GdiBitmap& bmp = bmpIt->second;
            int pitch = (bmp.guestBitsAddr != 0) ? (int)bmp.DibPitch() : (bmp.width * 4);
            const uint8_t* row = nullptr;
            if (bmp.guestBitsAddr != 0) {
                uint32_t yCoord = bmp.topDown ? devY : (bmp.height - 1 - devY);
                row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
            } else if (!bmp.pixels.empty()) {
                row = bmp.pixels.data() + devY * pitch;
            }
            if (row && bmp.guestBitsAddr != 0 && (bmp.bpp == 1 || bmp.bpp == 4)) {
                const int bit = devX * bmp.bpp;
                const uint32_t idx = (row[bit >> 3] >> (8 - bmp.bpp - (bit & 7))) & ((1u << bmp.bpp) - 1);
                if (idx < bmp.colorTable.size()) {
                    const uint32_t q = bmp.colorTable[idx]; // B,G,R,0 -> COLORREF 0x00BBGGRR
                    return ((q & 0xFF) << 16) | (q & 0xFF00) | ((q >> 16) & 0xFF);
                }
                return idx ? 0xFFFFFF : 0;
            }
            if (row) {
                if (bmp.guestBitsAddr != 0 && bmp.bpp == 8) {
                    uint8_t idx = row[devX];
                    if (!bmp.palIndices.empty()) {
                        if (idx < bmp.palIndices.size()) {
                            uint16_t palIdx = bmp.palIndices[idx];
                            auto palIt = s_palettes.find(it->second.selectedPalette);
                            if (palIt != s_palettes.end() && !palIt->second.entries.empty()) {
                                return palIt->second.entries[palIdx % palIt->second.entries.size()] & 0xFFFFFF;
                            }
                        }
                        return 0;
                    }
                    if (idx < bmp.colorTable.size()) {
                        uint32_t q = bmp.colorTable[idx]; // B,G,R,0 -> COLORREF 0x00BBGGRR
                        return ((q & 0xFF) << 16) | (q & 0xFF00) | ((q >> 16) & 0xFF);
                    }
                    return 0;
                } else if (bmp.guestBitsAddr != 0 && HasCustom32Masks(bmp)) {
                    uint8_t r, g, b;
                    Decode32(*(const uint32_t*)(row + devX * 4), bmp, r, g, b);
                    return (b << 16) | (g << 8) | r;
                } else if (bmp.guestBitsAddr != 0 && bmp.bpp == 32) {
                    const uint8_t* p = row + devX * 4;
                    return (p[0] << 16) | (p[1] << 8) | p[2];
                } else if (bmp.guestBitsAddr != 0 && bmp.bpp == 24) {
                    const uint8_t* p = row + devX * 3;
                    return (p[0] << 16) | (p[1] << 8) | p[2];
                } else if (bmp.guestBitsAddr != 0 && bmp.bpp == 16) {
                    uint16_t c16 = *(const uint16_t*)(row + devX * 2);
                    uint8_t r, g, b;
                    Decode16(c16, bmp, r, g, b);
                    return (b << 16) | (g << 8) | r;
                } else if (bmp.guestBitsAddr == 0) {
                    const uint8_t* p = row + devX * 4;
                    return (p[0] << 16) | (p[1] << 8) | p[2];
                }
            }
        }
        return 0xFFFFFFFF;
    }
    
    // For Desktop DC, check pixel cache (populated by SetPixel/SetPixelV on this DC)
    auto cacheIt = it->second.pixelCache.find(((uint64_t)(uint32_t)devY << 32) | (uint32_t)devX);
    if (cacheIt != it->second.pixelCache.end()) {
        return cacheIt->second;
    }
    return 0xFFFFFFFF;
}


int PatBlt(void* hdc, int x, int y, int w, int h, uint32_t rop) {
    return PatBltInternal(hdc, x, y, w, h, rop, true);
}

int PatBltInternal(void* hdc, int x, int y, int w, int h, uint32_t rop, bool rtlCorrection) {
    LOG_INFO << "[GDI32] PatBlt(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", x=" << x << ", y=" << y << ", w=" << w << ", h=" << h << ", rop=0x" << std::hex << rop << std::dec << ")" << std::endl;
    LOG_INFO << "[GDI32] PatBlt: (" << x << "," << y << ") " << w << "x" << h << " ROP=" << std::hex << rop << std::dec << std::endl;
    
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (((rop ^ (rop >> 2)) & 0x330000) != 0) return 0; // PatBlt rejects ROPs that use source

    int32_t x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    TransformLPtoDP(it->second, x1, y1);
    TransformLPtoDP(it->second, x2, y2);
    if (rtlCorrection && (it->second.layout & 1)) { x1++; x2++; }
    int devX = std::min(x1, x2);
    int devY = std::min(y1, y2);
    int devW = std::abs(x2 - x1);
    int devH = std::abs(y2 - y1);
    if (it->second.boundsEnabled && devW != 0 && devH != 0) {
        AccumulateDCBounds(it->second, devX, devY, devX + devW, devY + devH);
    }
    
    // Get selected brush color
    uint32_t brushColor = 0xFFFFFF; // Default white
    if (rop == 0x00FF0062) { // WHITENESS
        brushColor = 0xFFFFFF;
    } else if (rop == 0x00000042) { // BLACKNESS
        brushColor = 0x000000;
    } else if (it->second.selectedBrush >= 0xF000) {
        // Stock Objects
        switch (it->second.selectedBrush - 0xF000) {
            case 0: brushColor = 0xFFFFFF; break; // WHITE_BRUSH
            case 1: brushColor = 0xC0C0C0; break; // LTGRAY_BRUSH
            case 2: brushColor = 0x808080; break; // GRAY_BRUSH
            case 3: brushColor = 0x404040; break; // DKGRAY_BRUSH
            case 4: brushColor = 0x000000; break; // BLACK_BRUSH
            case 5: brushColor = 0xFFFFFFFF; break; // NULL_BRUSH
        }
    } else if (it->second.selectedBrush != 0) {
         auto brushIt = s_brushes.find(it->second.selectedBrush);
         if (brushIt != s_brushes.end()) {
             brushColor = brushIt->second.color;
         }
    }
    
    const uint32_t brushRef = brushColor;
    // Resolve palette indices
    if (brushColor != 0xFFFFFFFF) {
        brushColor = ResolveDCColor(brushColor, it->second);
        if (IsMonoDC(dcHandle)) brushColor = (brushRef >> 16) == 0x10FF
            ? ((brushRef & 0xFFFF) == 1 ? 0xFFFFFF : 0)
            : MonoPenBrushColor(dcHandle, brushColor);
    }
    
    if (brushColor == 0xFFFFFFFF) return 1; // NULL_BRUSH or similar

    // Valid solid color
    uint8_t brushR = (brushColor >> 16) & 0xFF;
    uint8_t brushG = (brushColor >> 8) & 0xFF;
    uint8_t brushB = brushColor & 0xFF;
    uint32_t brushRgb = (brushB << 16) | (brushG << 8) | brushR;
    
    // Check if drawing to a DirectDraw surface
    if (it->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
        if (surface) {
            uint32_t pixelsAddr = surface->guestBufferAddr;
            if (pixelsAddr) {
                uint8_t* pixels = guest::ptr(pixelsAddr);
                if (pixels) {
                    LOG_INFO << "[GDI32] PatBlt drawing to DDraw surface 0x" << std::hex << it->second.ddrawSurfaceAddr 
                             << " color=0x" << brushColor << std::dec << " ROP=0x" << std::hex << rop << std::dec << std::endl;
                    for (int py = devY; py < devY + devH; py++) {
                        for (int px = devX; px < devX + devW; px++) {
                            if (px >= 0 && px < (int)surface->width && py >= 0 && py < (int)surface->height) {
                                if (surface->bpp == 16) {
                                    uint16_t c16 = ((brushR >> 3) << 11) | ((brushG >> 2) << 5) | (brushB >> 3);
                                    *(uint16_t*)(pixels + (py * surface->pitch + px * 2)) = c16;
                                } else if (surface->bpp == 32) {
                                    uint8_t* p = pixels + (py * surface->pitch + px * 4);
                                    // GDI leaves the top byte 0 on a 32bpp DIB; WHITENESS sets
                                    // every bit (ddraw test_user_memory_getdc).
                                    p[0] = brushB; p[1] = brushG; p[2] = brushR;
                                    p[3] = (rop == 0x00FF0062) ? 255 : 0;
                                } else if (surface->bpp == 24) {
                                    uint8_t* p = pixels + (py * surface->pitch + px * 3);
                                    p[0] = brushB; p[1] = brushG; p[2] = brushR;
                                } else if (surface->bpp == 8) {
                                    uint8_t index = ResolveToNearestIndex(brushRgb, surface->paletteAddr);
                                    pixels[py * surface->pitch + px] = index;
                                }
                            }
                        }
                    }
                    surface->MarkDirty();
                    MarkPrimarySurfaceDirty();  // Ensure primary surface is also marked dirty for deferred present thread
                    if (DDraw::ShouldPresentDirectDrawNow(false)) {
                        DDraw::RenderDirectDrawFrame();
                    }
                }
            }
        }
        return 1;
    }
    
    if (it->second.selectedBitmap != 0) {
        auto bmpIt = s_bitmaps.find(it->second.selectedBitmap);
        if (bmpIt != s_bitmaps.end()) {
            GdiBitmap& bmp = bmpIt->second;
            int pitch = (bmp.guestBitsAddr != 0) ? (int)bmp.DibPitch() : (bmp.width * (bmp.bpp / 8));

            // Helper to write a pattern pixel (b,g,r,a) into bmp with ROP3.
            auto writePatPixel = [&](uint8_t* row, int px, uint8_t b, uint8_t g, uint8_t r, uint8_t a, int forceIdx = -1) {
                uint32_t patPix = (uint32_t)b | ((uint32_t)g << 8) | ((uint32_t)r << 16) | ((uint32_t)a << 24);
                if (HasCustom32Masks(bmp)) {
                    uint32_t* p = (uint32_t*)(row + px * 4);
                    const uint32_t pv = Encode32(r, g, b, bmp);
                    *p = (rop == 0x00F00021) ? pv : Rop3Bits(rop, pv, 0, *p);
                } else if (bmp.bpp == 32) {
                    uint8_t* p = row + px * 4;
                    uint32_t dv = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
                    uint32_t out = (rop == 0x00F00021) ? patPix : Rop3Bits(rop, patPix, 0, dv);
                    p[0] = (uint8_t)out; p[1] = (uint8_t)(out >> 8); p[2] = (uint8_t)(out >> 16);
                    p[3] = (bmp.guestBitsAddr != 0 || bmp.ddbDepth == 32) ? (uint8_t)(out >> 24) : 255;
                } else if (bmp.bpp == 24) {
                    uint8_t* p = row + px * 3;
                    uint32_t dv = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
                    uint32_t out = (rop == 0x00F00021) ? patPix : Rop3Bits(rop, patPix, 0, dv);
                    p[0] = (uint8_t)out; p[1] = (uint8_t)(out >> 8); p[2] = (uint8_t)(out >> 16);
                } else if (bmp.bpp == 16) {
                    uint16_t* p16 = (uint16_t*)(row + px * 2);
                    const uint16_t pv = Encode16(r, g, b, bmp);
                    *p16 = (rop == 0x00F00021) ? pv : (uint16_t)Rop3Bits(rop, pv, 0, *p16);
                } else if (bmp.bpp <= 8) {
                    uint32_t cr = (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16);
                    uint32_t idx = 0, dummyRgb = 0;
                    if (forceIdx >= 0) idx = (uint32_t)forceIdx;
                    else if (!DibColorToIndex(bmp.handle, dcHandle, cr, idx, dummyRgb))
                        idx = ResolveToNearestIndex(cr, it->second.selectedPalette);
                    if (bmp.bpp == 8) {
                        row[px] = (rop == 0x00F00021) ? (uint8_t)idx : (uint8_t)Rop3Bits(rop, idx, 0, row[px]);
                    } else {
                        const int bit = px * bmp.bpp;
                        const int shift = 8 - bmp.bpp - (bit & 7);
                        const uint8_t mask = (uint8_t)(((1u << bmp.bpp) - 1) << shift);
                        uint8_t cur = (row[bit >> 3] & mask) >> shift;
                        uint8_t out = (rop == 0x00F00021) ? (uint8_t)idx : (uint8_t)Rop3Bits(rop, idx, 0, cur);
                        row[bit >> 3] = (uint8_t)((row[bit >> 3] & ~mask) | ((out << shift) & mask));
                    }
                }
            };

            const bool isBlackWhite = (rop == 0x00000042 || rop == 0x00FF0062);

            // Check for BS_DIBPATTERN (5) brush
            const GdiBrush* patBrush = nullptr;
            if (!isBlackWhite && it->second.selectedBrush < 0xF000) {
                auto brIt = s_brushes.find(it->second.selectedBrush);
                if (brIt != s_brushes.end() && brIt->second.style == 5 && brIt->second.hatch != 0) {
                    patBrush = &brIt->second;
                }
            }
            const uint8_t* patDib = patBrush ? guest::ptr(patBrush->hatch) : nullptr;
            if (patDib) {
                uint32_t biSize = *(const uint32_t*)(patDib + 0);
                int32_t patW = *(const int32_t*)(patDib + 4);
                int32_t rawPatH = *(const int32_t*)(patDib + 8);
                bool patTopDown = (rawPatH < 0);
                int32_t patH = patTopDown ? -rawPatH : rawPatH;
                uint16_t patBpp = *(const uint16_t*)(patDib + 14);
                uint32_t biClrUsed = (biSize >= 36) ? *(const uint32_t*)(patDib + 32) : 0;
                uint32_t nColors = (patBpp <= 8) ? (biClrUsed ? biClrUsed : (1u << patBpp)) : 0u;
                uint32_t tableBytes = (patBrush->type == 1) ? (nColors * 2) : (nColors * 4);
                const uint8_t* patTable = patDib + biSize;
                const uint8_t* patBits = patTable + tableBytes;
                int patPitch = ((patW * patBpp + 31) / 32) * 4;
                auto palIt = s_palettes.find(it->second.selectedPalette);
                const bool sameRaw555 = patBpp == 16 && bmp.guestBitsAddr != 0 && bmp.bpp == 16 &&
                    (bmp.biCompression != 3 || (bmp.rMask == 0x7C00 && bmp.gMask == 0x03E0 && bmp.bMask == 0x001F));
                if (patW > 0 && patH > 0) {
                    for (int py = devY; py < devY + devH; py++) {
                        if (py < 0 || py >= bmp.height) continue;
                        uint8_t* row = nullptr;
                        if (bmp.guestBitsAddr != 0) {
                            uint32_t yCoord = bmp.topDown ? py : (bmp.height - 1 - py);
                            row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
                        } else {
                            row = bmp.pixels.data() + py * pitch;
                        }
                        if (!row) continue;
                        int sy = ((py - it->second.brushOrgY) % patH + patH) % patH;
                        int srcY = patTopDown ? sy : (patH - 1 - sy);
                        const uint8_t* patRow = patBits + srcY * patPitch;
                        for (int px = devX; px < devX + devW; px++) {
                            if (px < 0 || px >= bmp.width) continue;
                            if (!BitBltPointVisible(it->second, px, py)) continue;
                            int sx = ((px - it->second.brushOrgX) % patW + patW) % patW;
                            uint8_t r = 0, g = 0, b = 0, a = 0;
                            if (patBpp <= 8) {
                                uint8_t ci = 0;
                                if (patBpp == 8) ci = patRow[sx];
                                else if (patBpp == 4) ci = (sx & 1) ? (patRow[sx >> 1] & 0x0F) : (patRow[sx >> 1] >> 4);
                                else ci = (patRow[sx >> 3] >> (7 - (sx & 7))) & 1;
                                if (patBrush->type == 1) { // DIB_PAL_COLORS
                                    uint16_t pi = ((const uint16_t*)patTable)[ci];
                                    if (palIt != s_palettes.end() && !palIt->second.entries.empty()) {
                                        uint32_t e = palIt->second.entries[pi % palIt->second.entries.size()];
                                        r = e & 0xFF; g = (e >> 8) & 0xFF; b = (e >> 16) & 0xFF;
                                    }
                                } else {
                                    const uint8_t* q = patTable + ci * 4;
                                    b = q[0]; g = q[1]; r = q[2];
                                }
                            } else if (patBpp == 16) {
                                uint16_t c16 = *(const uint16_t*)(patRow + sx * 2);
                                r = (uint8_t)((c16 >> 10) & 0x1F); r = (r << 3) | (r >> 2);
                                g = (uint8_t)((c16 >> 5) & 0x1F);  g = (g << 3) | (g >> 2);
                                b = (uint8_t)(c16 & 0x1F);         b = (b << 3) | (b >> 2);
                            } else if (patBpp == 32) {
                                const uint8_t* q = patRow + sx * 4;
                                b = q[0]; g = q[1]; r = q[2]; a = q[3];
                            } else if (patBpp == 24) {
                                const uint8_t* q = patRow + sx * 3;
                                b = q[0]; g = q[1]; r = q[2];
                            }
                            // Pattern converted for an indexed target: dithered
                            // to black/white for one bit per pixel (a 1bpp DIB
                            // or a monochrome DDB), direct colours by their
                            // 5 msbs for 8bpp.
                            int forceIdx = -1;
                            if (bmp.guestBitsAddr != 0 && !bmp.colorTable.empty()) {
                                if (bmp.bpp == 1) forceIdx = (int)DitherMonoIndex(bmp, r, g, b, sx, sy);
                                else if (bmp.bpp == 8 && patBpp > 8) forceIdx = (int)IndexedBlitIndex(bmp, r, g, b, true);
                            } else if (bmp.monochrome) {
                                r = g = b = DitherMonoWhite(r, g, b, sx, sy) ? 255 : 0;
                            }
                            // A 555 pattern on a 555 DIB keeps its raw words, the
                            // unused top bit included.
                            if (patBpp == 16 && sameRaw555) {
                                const uint16_t raw = *(const uint16_t*)(patRow + sx * 2);
                                uint16_t* p16 = (uint16_t*)(row + px * 2);
                                *p16 = (rop == 0x00F00021) ? raw : (uint16_t)Rop3Bits(rop, raw, 0, *p16);
                                continue;
                            }
                            writePatPixel(row, px, b, g, r, a, forceIdx);
                        }
                    }
                    return 1;
                }
            }

            // BS_PATTERN (DDB) brush: tile its pixel snapshot. A monochrome
            // pattern draws 0 bits in the text colour and 1 bits in the
            // background colour, or copies its bits onto a monochrome DDB.
            const GdiBrush* ddbPat = nullptr;
            if (!isBlackWhite && it->second.selectedBrush != 0 && it->second.selectedBrush < 0xF000) {
                auto brIt = s_brushes.find(it->second.selectedBrush);
                if (brIt != s_brushes.end() && brIt->second.style == 3 && brIt->second.patternW > 0 &&
                    brIt->second.patternH > 0 &&
                    brIt->second.patternPixels.size() >= (size_t)brIt->second.patternW * brIt->second.patternH * 4)
                    ddbPat = &brIt->second;
            }
            if (ddbPat) {
                const uint32_t fg = ResolveDCColor(it->second.textColor, it->second) & 0xFFFFFF;
                const uint32_t bg = ResolveDCColor(it->second.bkColor, it->second) & 0xFFFFFF;
                for (int py = devY; py < devY + devH; py++) {
                    if (py < 0 || py >= bmp.height) continue;
                    uint8_t* row = nullptr;
                    if (bmp.guestBitsAddr != 0) {
                        uint32_t yCoord = bmp.topDown ? py : (bmp.height - 1 - py);
                        row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
                    } else if (!bmp.pixels.empty()) {
                        row = bmp.pixels.data() + py * pitch;
                    }
                    if (!row) continue;
                    const int sy = ((py - it->second.brushOrgY) % ddbPat->patternH + ddbPat->patternH) % ddbPat->patternH;
                    for (int px = devX; px < devX + devW; px++) {
                        if (px < 0 || px >= bmp.width) continue;
                        if (!BitBltPointVisible(it->second, px, py)) continue;
                        const int sx = ((px - it->second.brushOrgX) % ddbPat->patternW + ddbPat->patternW) % ddbPat->patternW;
                        const uint8_t* sp = &ddbPat->patternPixels[((size_t)sy * ddbPat->patternW + sx) * 4];
                        uint32_t c; // COLORREF 0x00BBGGRR; host DDB pixels are B,G,R,A
                        if (ddbPat->patternMono) {
                            const bool set = sp[0] || sp[1] || sp[2];
                            c = bmp.monochrome ? (set ? 0xFFFFFF : 0) : (set ? bg : fg);
                        } else {
                            c = (uint32_t)sp[2] | ((uint32_t)sp[1] << 8) | ((uint32_t)sp[0] << 16);
                            if (bmp.monochrome) c = NearestMonoColor(c);
                        }
                        const uint8_t cr = c & 0xFF, cg = (c >> 8) & 0xFF, cb = (c >> 16) & 0xFF;
                        writePatPixel(row, px, cb, cg, cr, 0);
                    }
                }
                return 1;
            }

            // BS_HATCHED (2) brush: 6 standard 8x8 hatch patterns.
            const GdiBrush* hatchBr = nullptr;
            if (!isBlackWhite && it->second.selectedBrush != 0 && it->second.selectedBrush < 0xF000) {
                auto brIt = s_brushes.find(it->second.selectedBrush);
                if (brIt != s_brushes.end() && brIt->second.style == 2 && brIt->second.hatch < 6)
                    hatchBr = &brIt->second;
            }
            if (hatchBr) {
                static const uint8_t kHatch[6][8] = {
                    {0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00}, // HS_HORIZONTAL
                    {0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08}, // HS_VERTICAL
                    {0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01}, // HS_FDIAGONAL
                    {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80}, // HS_BDIAGONAL
                    {0x08, 0x08, 0x08, 0xFF, 0x08, 0x08, 0x08, 0x08}, // HS_CROSS
                    {0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81}, // HS_DIAGCROSS
                };
                uint32_t fg = ResolveDCColor(hatchBr->color, it->second) & 0xFFFFFF;
                uint32_t bg = ResolveDCColor(it->second.bkColor, it->second) & 0xFFFFFF;
                if (bmp.monochrome) {
                    fg = brushColor;
                    bg = hatchBr->color == it->second.bkColor ? fg : (fg ^ 0xFFFFFF);
                }
                const bool opaque = (it->second.bkMode == 2);
                const uint8_t fgR = fg & 0xFF, fgG = (fg >> 8) & 0xFF, fgB = (fg >> 16) & 0xFF;
                const uint8_t bgR = bg & 0xFF, bgG = (bg >> 8) & 0xFF, bgB = (bg >> 16) & 0xFF;
                int fgIdx = -1, bgIdx = -1;
                if (bmp.guestBitsAddr != 0 && bmp.bpp <= 8) {
                    uint32_t fi = 0;
                    if (DibFgIndex(bmp.handle, dcHandle, hatchBr->color, fi)) {
                        fgIdx = (int)fi;
                        bgIdx = (int)DibBgIndex(bmp.handle, dcHandle, hatchBr->color, fi, fi);
                    }
                }
                for (int py = devY; py < devY + devH; py++) {
                    if (py < 0 || py >= bmp.height) continue;
                    uint8_t* row = nullptr;
                    if (bmp.guestBitsAddr != 0) {
                        uint32_t yCoord = bmp.topDown ? py : (bmp.height - 1 - py);
                        row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
                    } else {
                        row = bmp.pixels.data() + py * pitch;
                    }
                    if (!row) continue;
                    const int sy = ((py - it->second.brushOrgY) % 8 + 8) % 8;
                    const uint8_t bits8 = kHatch[hatchBr->hatch][sy];
                    for (int px = devX; px < devX + devW; px++) {
                        if (px < 0 || px >= bmp.width) continue;
                        if (!BitBltPointVisible(it->second, px, py)) continue;
                        const int sx = ((px - it->second.brushOrgX) % 8 + 8) % 8;
                        const bool set = (bits8 & (0x80 >> sx)) != 0;
                        if (!set && !opaque) continue;
                        if (set) writePatPixel(row, px, fgB, fgG, fgR, 0, fgIdx);
                        else     writePatPixel(row, px, bgB, bgG, bgR, 0, bgIdx);
                    }
                }
                return 1;
            }

            // BLACKNESS/WHITENESS set every bit of a DIB pixel to 0/1
            // (alpha and the 16bpp top bit included; index 0/0xFF at 8bpp).
            if (bmp.guestBitsAddr != 0 && (rop == 0x00000042 || rop == 0x00FF0062)) {
                const uint8_t fill = (rop == 0x00FF0062) ? 0xFF : 0x00;
                const int x0 = std::max(devX, 0), x1 = std::min(devX + devW, bmp.width);
                for (int py = std::max(devY, 0); py < std::min(devY + devH, bmp.height) && x0 < x1; py++) {
                    uint32_t yCoord = bmp.topDown ? py : (bmp.height - 1 - py);
                    uint8_t* row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
                    if (!row) continue;
                    if (!it->second.hasAppClipRegion && bmp.bpp >= 8) {
                        const int bytes = bmp.bpp / 8;
                        std::memset(row + (size_t)x0 * bytes, fill, (size_t)(x1 - x0) * bytes);
                    } else if (bmp.bpp >= 8) {
                        const int bytes = bmp.bpp / 8;
                        for (int px = x0; px < x1; px++) {
                            if (BitBltPointVisible(it->second, px, py))
                                std::memset(row + (size_t)px * bytes, fill, bytes);
                        }
                    } else {
                        for (int px = x0; px < x1; px++) {
                            if (!BitBltPointVisible(it->second, px, py)) continue;
                            const int bit = px * bmp.bpp;
                            const uint8_t mask = (uint8_t)(((1u << bmp.bpp) - 1) << (8 - bmp.bpp - (bit & 7)));
                            row[bit >> 3] = (uint8_t)((row[bit >> 3] & ~mask) | (fill & mask));
                        }
                    }
                }
                return 1;
            }

            const uint8_t brR = brushColor & 0xFF;
            const uint8_t brG = (brushColor >> 8) & 0xFF;
            const uint8_t brB = (brushColor >> 16) & 0xFF;
            const uint32_t patPix = (uint32_t)brB | ((uint32_t)brG << 8) | ((uint32_t)brR << 16);
            uint32_t patIdx = 0, dummyRgb = 0;
            if (bmp.bpp <= 8) {
                (void)dummyRgb;
                if (!DibFgIndex(bmp.handle, dcHandle, brushRef, patIdx))
                    patIdx = ResolveToNearestIndex(brushColor & 0xFFFFFF, it->second.selectedPalette);
            }

            for (int py = devY; py < devY + devH; py++) {
                if (py < 0 || py >= bmp.height) continue;
                uint8_t* row = nullptr;
                if (bmp.guestBitsAddr != 0) {
                    uint32_t yCoord = bmp.topDown ? py : (bmp.height - 1 - py);
                    row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
                } else {
                    row = bmp.pixels.data() + py * pitch;
                }
                if (!row) continue;

                for (int px = devX; px < devX + devW; px++) {
                    if (px < 0 || px >= bmp.width) continue;
                    if (!BitBltPointVisible(it->second, px, py)) continue;
                    if (HasCustom32Masks(bmp)) {
                        uint32_t* p = (uint32_t*)(row + px * 4);
                        const uint32_t pv = Encode32(brR, brG, brB, bmp);
                        *p = (rop == 0x00F00021) ? pv : Rop3Bits(rop, pv, 0, *p);
                    } else if (bmp.bpp == 32) {
                        uint8_t* p = row + px * 4;
                        uint32_t dv = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
                        uint32_t out = (rop == 0x00F00021) ? patPix : Rop3Bits(rop, patPix, 0, dv);
                        p[0] = (uint8_t)out; p[1] = (uint8_t)(out >> 8); p[2] = (uint8_t)(out >> 16);
                        p[3] = (bmp.guestBitsAddr != 0) ? (uint8_t)(out >> 24) : 255;
                    } else if (bmp.bpp == 24) {
                        uint8_t* p = row + px * 3;
                        uint32_t dv = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
                        uint32_t out = (rop == 0x00F00021) ? patPix : Rop3Bits(rop, patPix, 0, dv);
                        p[0] = (uint8_t)out; p[1] = (uint8_t)(out >> 8); p[2] = (uint8_t)(out >> 16);
                    } else if (bmp.bpp == 16) {
                        uint16_t* p16 = (uint16_t*)(row + px * 2);
                        const uint16_t pv = Encode16(brR, brG, brB, bmp);
                        *p16 = (rop == 0x00F00021) ? pv : (uint16_t)Rop3Bits(rop, pv, 0, *p16);
                    } else if (bmp.bpp == 8) {
                        row[px] = (rop == 0x00F00021) ? (uint8_t)patIdx : (uint8_t)Rop3Bits(rop, patIdx, 0, row[px]);
                    } else if (bmp.bpp == 4 || bmp.bpp == 1) {
                        const int bit = px * bmp.bpp;
                        const int shift = 8 - bmp.bpp - (bit & 7);
                        const uint8_t mask = (uint8_t)(((1u << bmp.bpp) - 1) << shift);
                        uint8_t cur = (row[bit >> 3] & mask) >> shift;
                        uint8_t out = (rop == 0x00F00021) ? (uint8_t)patIdx : (uint8_t)Rop3Bits(rop, patIdx, 0, cur);
                        row[bit >> 3] = (uint8_t)((row[bit >> 3] & ~mask) | ((out << shift) & mask));
                    }
                }
            }
        }
        return 1;
    }

    // A BS_PATTERN (DDB) brush on a window DC tiles its pixel snapshot into the
    // window's pixel layer, as on a bitmap; a monochrome pattern draws 0
    // bits in the text colour and 1 bits in the background colour.
    if (rop == 0x00F00021 && devW > 0 && devH > 0 && (int64_t)devW * devH <= (1 << 24) &&
        it->second.selectedBrush != 0 && it->second.selectedBrush < 0xF000) {
        auto brIt = s_brushes.find(it->second.selectedBrush);
        if (brIt != s_brushes.end() && brIt->second.style == 3 && brIt->second.patternW > 0 &&
            brIt->second.patternH > 0 &&
            brIt->second.patternPixels.size() >= (size_t)brIt->second.patternW * brIt->second.patternH * 4) {
            const GdiBrush& pat = brIt->second;
            const uint32_t fg = ResolveDCColor(it->second.textColor, it->second) & 0xFFFFFF;
            const uint32_t bg = ResolveDCColor(it->second.bkColor, it->second) & 0xFFFFFF;
            std::vector<uint8_t> fill((size_t)devW * devH * 4);
            for (int yy = 0; yy < devH; ++yy) {
                const int sy = ((devY + yy - it->second.brushOrgY) % pat.patternH + pat.patternH) % pat.patternH;
                for (int xx = 0; xx < devW; ++xx) {
                    const int sx = ((devX + xx - it->second.brushOrgX) % pat.patternW + pat.patternW) % pat.patternW;
                    const uint8_t* sp = &pat.patternPixels[((size_t)sy * pat.patternW + sx) * 4];
                    uint8_t* d = &fill[((size_t)yy * devW + xx) * 4];
                    if (pat.patternMono) {
                        const uint32_t c = (sp[0] || sp[1] || sp[2]) ? bg : fg; // COLORREF 0x00BBGGRR
                        d[0] = (c >> 16) & 0xFF; d[1] = (c >> 8) & 0xFF; d[2] = c & 0xFF;
                    } else {
                        d[0] = sp[0]; d[1] = sp[1]; d[2] = sp[2];
                    }
                    d[3] = 255;
                }
            }
            User32::SurfaceDropTextUnder(it->second.targetWindow, devX, devY, devW, devH, it->second.isWindowDC);
            BlitToWindowClipped(it->second, fill.data(), devX, devY, devW, devH);
            return 1;
        }
    }

    // Fill the window's pixel layer within the DC's clip region.
    if (devW > 0 && devH > 0 && (int64_t)devW * devH <= (1 << 24) &&
        User32::SurfaceExists(it->second.targetWindow, it->second.isWindowDC)) {
        std::vector<uint8_t> fill((size_t)devW * devH * 4);
        for (size_t i = 0; i < fill.size(); i += 4) {
            fill[i] = brushB; fill[i + 1] = brushG; fill[i + 2] = brushR; fill[i + 3] = 255;
        }
        User32::SurfaceDropTextUnder(it->second.targetWindow, devX, devY, devW, devH, it->second.isWindowDC);
        BlitToWindowClipped(it->second, fill.data(), devX, devY, devW, devH);
        return 1;
    }

    User32::SurfaceFill(it->second.targetWindow, devX, devY, devW, devH, brushColor, it->second.isWindowDC);
    
    return 1;
}

static bool RopUsesSource(uint32_t rop) {
    switch (rop) {
        case 0x00000042: // BLACKNESS
        case 0x00FF0062: // WHITENESS
        case 0x00550009: // DSTINVERT
            return false;
        default:
            return true;
    }
}

static uint32_t ApplyRop(uint32_t rop, uint8_t srcR, uint8_t srcG, uint8_t srcB, uint8_t dstR, uint8_t dstG, uint8_t dstB, uint32_t pat = 0);

// ROP3 on whole values: bit i of the ROP code is the result for
// (P<<2)|(S<<1)|D == i, applied bitwise.
uint32_t Rop3Bits(uint32_t rop, uint32_t p, uint32_t s, uint32_t d) {
    const uint8_t code = (uint8_t)((rop >> 16) & 0xFF);
    uint32_t out = 0;
    for (int i = 0; i < 8; ++i) {
        if (!(code & (1u << i))) continue;
        out |= ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
    }
    return out;
}

static bool GetBitBltSurfaceClipRect(const GdiContext& ctx, RECT& rect) {
    if (ctx.hasAppClipRegion) {
        rect.left = ctx.clipLeft;
        rect.top = ctx.clipTop;
        rect.right = ctx.clipRight;
        rect.bottom = ctx.clipBottom;
        return true;
    }

    if (ctx.selectedBitmap != 0) {
        const GdiBitmap* bmp = GetGdiBitmap(ctx.selectedBitmap);
        if (bmp) {
            rect.left = 0;
            rect.top = 0;
            rect.right = bmp->width;
            rect.bottom = bmp->height;
            return true;
        }
    }

    if (ctx.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(ctx.ddrawSurfaceAddr);
        if (surface) {
            rect.left = 0;
            rect.top = 0;
            rect.right = (LONG)surface->width;
            rect.bottom = (LONG)surface->height;
            return true;
        }
    }

    if (ctx.targetWindow != 0) {
        int clientW = 0;
        int clientH = 0;
        if (User32::SurfaceSize(ctx.targetWindow, clientW, clientH, ctx.isWindowDC)) {
            rect.left = 0;
            rect.top = 0;
            rect.right = clientW;
            rect.bottom = clientH;
            if (rect.right < rect.left) rect.right = rect.left;
            if (rect.bottom < rect.top) rect.bottom = rect.top;
            return true;
        }
    }

    rect.left = 0;
    rect.top = 0;
    rect.right = User32::display_mode().width;
    rect.bottom = User32::display_mode().height;
    return true;
}

// Also honors a Win16 visible region (SelectVisRgn).
static bool GetBitBltClipRect(const GdiContext& ctx, RECT& rect) {
    if (!GetBitBltSurfaceClipRect(ctx, rect)) return false;
    if (ctx.visRegion.active) {
        const auto& v = ctx.visRegion;
        rect.left = std::max<LONG>(rect.left, v.left);
        rect.top = std::max<LONG>(rect.top, v.top);
        rect.right = std::max<LONG>(rect.left, std::min<LONG>(rect.right, v.right));
        rect.bottom = std::max<LONG>(rect.top, std::min<LONG>(rect.bottom, v.bottom));
    }
    return true;
}

bool BitBltPointVisible(const GdiContext& ctx, int x, int y) {
    if (ctx.hasAppClipRegion && !ctx.clipRects.empty()) {
        // The app's clip region is intersected with the visible region (a
        // paint's update rect), as in Windows.
        const auto& v = ctx.visRegion;
        if (v.active && (x < v.left || x >= v.right || y < v.top || y >= v.bottom)) return false;
        for (const auto& rc : ctx.clipRects) {
            if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom) return true;
        }
        return false;
    }
    RECT clip{};
    if (!GetBitBltClipRect(ctx, clip)) return true;
    return x >= clip.left && x < clip.right && y >= clip.top && y < clip.bottom;
}

// A blit or fill into a window's GDI layer, limited to what the DC may draw on:
// its clip region and a paint's update region. Outside them the layer keeps its
// pixels. A VCL form repainting one hovered label redraws its whole background
// image; unclipped, that wiped the labels outside the update region.
void BlitToWindowClipped(const GdiContext& ctx, const uint8_t* rgba, int x, int y, int w, int h) {
    const uint32_t hwnd = ctx.targetWindow;
    if (!hwnd || w <= 0 || h <= 0) return;
    if (ctx.hasAppClipRegion && !ctx.clipRects.empty()) {
        std::vector<uint8_t> accum;
        int aw = 0, ah = 0;
        const bool haveAccum = User32::SurfaceCopy(hwnd, accum, aw, ah, ctx.isWindowDC);
        std::vector<uint8_t> out(rgba, rgba + (size_t)w * h * 4);
        bool anyVisible = false;
        for (int yy = 0; yy < h; ++yy)
            for (int xx = 0; xx < w; ++xx) {
                const int X = x + xx, Y = y + yy;
                if (BitBltPointVisible(ctx, X, Y)) { anyVisible = true; continue; }
                if (haveAccum && X >= 0 && Y >= 0 && X < aw && Y < ah)
                    std::memcpy(out.data() + ((size_t)yy * w + xx) * 4, accum.data() + ((size_t)Y * aw + X) * 4, 4);
            }
        if (anyVisible) User32::SurfaceBlit(hwnd, out.data(), x, y, w, h, ctx.isWindowDC);
        return;
    }
    RECT c{};
    if (!GetBitBltClipRect(ctx, c)) {
        User32::SurfaceBlit(hwnd, rgba, x, y, w, h, ctx.isWindowDC);
        return;
    }
    const int l = std::max<int>(x, c.left), t = std::max<int>(y, c.top);
    const int r = std::min<int>(x + w, c.right), b = std::min<int>(y + h, c.bottom);
    if (r <= l || b <= t) return;
    if (l == x && t == y && r == x + w && b == y + h) {
        User32::SurfaceBlit(hwnd, rgba, x, y, w, h, ctx.isWindowDC);
        return;
    }
    std::vector<uint8_t> sub((size_t)(r - l) * (b - t) * 4);
    for (int yy = t; yy < b; ++yy)
        std::memcpy(sub.data() + (size_t)(yy - t) * (r - l) * 4, rgba + ((size_t)(yy - y) * w + (l - x)) * 4,
                    (size_t)(r - l) * 4);
    User32::SurfaceBlit(hwnd, sub.data(), l, t, r - l, b - t, ctx.isWindowDC);
}

// SRCCOPY into a guest DIB section (memory DC) as row copies: what a texture
// loader does with every image it reads. The general per-pixel path costs ~2 ms
// for 256x256. Sources: another guest DIB section, or a bitmap whose pixels we
// hold (LoadImage/LoadBitmap DDBs: 32bpp top-down BGRx, the top byte kept only
// for a 32bpp CreateBitmap DDB, as the general path does). Same-format 16/24/32bpp
// copy rows as they are (a 32bpp top byte is kept, as GDI does DIB to DIB);
// 24 -> 32 writes a zero top byte, 32 -> 24 drops it. Returns false for
// anything else (palettes, custom masks, mismatched 16bpp formats).
static bool FastDibSrcCopy(const GdiBitmap& src, int sx, int sy,
                           const GdiBitmap& dst, int dx, int dy, int cx, int cy) {
    if (!dst.guestBitsAddr || &src == &dst) return false;
    if (src.monochrome || dst.monochrome) return false;
    const bool hostSrc = !src.guestBitsAddr;
    if (hostSrc && !(src.bpp == 32 && src.pixels.size() >= (size_t)src.width * src.height * 4)) return false;
    const int sb = src.bpp, db = dst.bpp;
    const bool same = !hostSrc && sb == db &&
                      (sb == 24 || (sb == 32 && !HasCustom32Masks(src) && !HasCustom32Masks(dst)) ||
                       (sb == 16 && Same16Format(src, dst)));
    const bool up = !hostSrc && sb == 24 && db == 32 && !HasCustom32Masks(dst);
    const bool down = sb == 32 && db == 24 && (hostSrc || !HasCustom32Masks(src));
    const bool host32 = hostSrc && db == 32 && !HasCustom32Masks(dst);
    if (!same && !up && !down && !host32) return false;
    const bool keepAlpha = !hostSrc || src.ddbDepth == 32;
    // Clip the rect to both bitmaps.
    if (sx < 0) { dx -= sx; cx += sx; sx = 0; }
    if (sy < 0) { dy -= sy; cy += sy; sy = 0; }
    if (dx < 0) { sx -= dx; cx += dx; dx = 0; }
    if (dy < 0) { sy -= dy; cy += dy; dy = 0; }
    cx = std::min({cx, src.width - sx, dst.width - dx});
    cy = std::min({cy, src.height - sy, dst.height - dy});
    if (cx <= 0 || cy <= 0) return true;
    const uint32_t dp = dst.DibPitch();
    const int sBpp = sb / 8, dBpp = db / 8;
    for (int row = 0; row < cy; ++row) {
        const uint8_t* s;
        if (hostSrc) {
            s = src.pixels.data() + ((size_t)(sy + row) * src.width + sx) * 4;  // always top-down
        } else {
            const uint32_t srow = src.topDown ? (uint32_t)(sy + row) : (uint32_t)(src.height - 1 - (sy + row));
            s = guest::ptr(src.guestBitsAddr + srow * src.DibPitch() + (uint32_t)sx * sBpp);
        }
        const uint32_t drow = dst.topDown ? (uint32_t)(dy + row) : (uint32_t)(dst.height - 1 - (dy + row));
        uint8_t* d = guest::ptr(dst.guestBitsAddr + drow * dp + (uint32_t)dx * dBpp);
        if (!s || !d) return false;
        if (same) {
            std::memmove(d, s, (size_t)cx * sBpp);
        } else if (host32) {
            if (keepAlpha) {
                std::memcpy(d, s, (size_t)cx * 4);
            } else {
                for (int i = 0; i < cx; ++i) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 0; s += 4; d += 4; }
            }
        } else if (up) {
            for (int i = 0; i < cx; ++i) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 0; s += 3; d += 4; }
        } else {
            for (int i = 0; i < cx; ++i) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; s += 4; d += 3; }
        }
    }
    return true;
}

int BitBlt(void* hdc, int x, int y, int cx, int cy, void* hdcSrc, int x1, int y1, uint32_t rop) {
    uint32_t dstDC = (uint32_t)(uintptr_t)hdc;
    uint32_t srcDC = (uint32_t)(uintptr_t)hdcSrc;
    
    auto dstIt = s_deviceContexts.find(dstDC);
    auto srcIt = s_deviceContexts.find(srcDC);
    
    if (dstIt == s_deviceContexts.end()) return 0;
    // A ROP3 reads the source iff its result differs between S=0 and S=1;
    // those that don't (BLACKNESS, WHITENESS, PATCOPY, DSTINVERT, ...) take
    // a NULL source DC.
    if (srcIt == s_deviceContexts.end()) {
        if ((((rop >> 2) ^ rop) & 0x330000) != 0) return 0;
        return PatBlt(hdc, x, y, cx, cy, rop);
    }

    // Apply transforms
    ApplyTransform(dstIt->second.windowOrgX, dstIt->second.windowOrgY, dstIt->second.viewportOrgX, dstIt->second.viewportOrgY, x, y);
    ApplyTransform(srcIt->second.windowOrgX, srcIt->second.windowOrgY, srcIt->second.viewportOrgX, srcIt->second.viewportOrgY, x1, y1);

    LOG_DEBUG << "[GDI32] BitBlt dst=0x" << std::hex << dstDC << " src=0x" << srcDC
             << " rop=0x" << rop
             << std::dec << " pos=(" << x << "," << y << ") size=" << cx << "x" << cy << " srcPos=(" << x1 << "," << y1 << ")" << std::endl;

    if (cx <= 0 || cy <= 0) return 1;

    // Source pixels: the DC's selected bitmap, or for a window DC (GetDC /
    // BeginPaint) a snapshot of what has been drawn into that window. Civ2 ToT
    // reads its button face back from the window DC into a memory DIB.
    GdiBitmap windowSnapshot{};
    GdiBitmap* srcBmpPtr = nullptr;
    if (srcIt->second.selectedBitmap == 0) {
        int snapW = 0, snapH = 0;
        if (srcIt->second.targetWindow != 0 &&
            User32::SurfaceCopy(srcIt->second.targetWindow, windowSnapshot.pixels, snapW, snapH, srcIt->second.isWindowDC)) {
            windowSnapshot.width = snapW;
            windowSnapshot.height = snapH;
            windowSnapshot.bpp = 32;
            windowSnapshot.topDown = true;
            srcBmpPtr = &windowSnapshot;
            LOG_INFO << "[GDI32] BitBlt: source is window 0x" << std::hex << srcIt->second.targetWindow
                     << std::dec << " (" << snapW << "x" << snapH << " retained pixels)" << std::endl;
        } else {
            LOG_INFO << "[GDI32] BitBlt: source DC 0x" << std::hex << srcDC
                     << " has no selected bitmap; no pixels copied" << std::dec << std::endl;
            if (RopUsesSource(rop)) return 0;
            return PatBlt(hdc, x, y, cx, cy, rop);
        }
    } else {
        auto bmpIt = s_bitmaps.find(srcIt->second.selectedBitmap);
        if (bmpIt != s_bitmaps.end()) srcBmpPtr = &bmpIt->second;
    }
    // Only the part of the source rect that lies inside a memory DC's bitmap is
    // copied; the rest of the destination is left as it was (games such as Bow
    // and Arrow blit a larger rect than the bitmap and rely on this).
    if (srcBmpPtr != nullptr && srcBmpPtr != &windowSnapshot && x1 >= 0 && y1 >= 0) {
        if (x1 >= srcBmpPtr->width || y1 >= srcBmpPtr->height) return 1;
        cx = std::min(cx, srcBmpPtr->width - x1);
        cy = std::min(cy, srcBmpPtr->height - y1);
    }
    AccumulateDCBounds(dstIt->second, x, y, x + cx, y + cy);
    if (srcBmpPtr != nullptr) {
        {
            GdiBitmap& srcBmp = *srcBmpPtr;
            LOG_INFO << "[GDI32] BitBlt srcState srcDC=0x" << std::hex << srcDC
                     << " dstDC=0x" << dstDC
                     << " srcBmp=0x" << srcBmp.handle
                     << std::dec
                     << " size=" << srcBmp.width << "x" << srcBmp.height
                     << " bpp=" << srcBmp.bpp
                     << " topDown=" << (srcBmp.topDown ? 1 : 0)
                     << " guestBits=0x" << std::hex << srcBmp.guestBitsAddr << std::dec
                     << " pixelsBytes=" << srcBmp.pixels.size()
                     << std::endl;
            if (!srcBmp.pixels.empty()) {
                const uint8_t* p0 = srcBmp.pixels.data();
                LOG_INFO << "[GDI32] BitBlt source bitmap=0x" << std::hex << srcBmp.handle << std::dec
                         << " size=" << srcBmp.width << "x" << srcBmp.height
                         << " bpp=" << srcBmp.bpp
                         << " sample(B,G,R)=("
                         << (int)p0[0] << "," << (int)p0[1] << "," << (int)p0[2] << ")"
                         << std::endl;
            } else {
                LOG_INFO << "[GDI32] BitBlt source bitmap=0x" << std::hex << srcBmp.handle << std::dec
                         << " size=" << srcBmp.width << "x" << srcBmp.height
                         << " bpp=" << srcBmp.bpp
                         << " guestBits=0x" << std::hex << srcBmp.guestBitsAddr << std::dec
                         << std::endl;
            }
            int srcPitch = (int)srcBmp.DibPitch();
            
            // Top byte of the last pixel read from a 32bpp DIB source (0 for
            // any other source): GDI keeps it when blitting DIB to DIB.
            uint8_t srcAlpha = 0;
            uint32_t srcRaw32 = 0;
            const uint32_t pat = BlitPatternColor(dstDC, dstIt->second);
            const uint8_t patAlpha = 0;
            // Source and destination DIBs with the same custom 32bpp masks:
            // GDI works on the raw pixel values, so read them undecoded.
            bool rawSame32 = false;
            if (HasCustom32Masks(srcBmp) && dstIt->second.selectedBitmap != 0) {
                auto dIt = s_bitmaps.find(dstIt->second.selectedBitmap);
                rawSame32 = dIt != s_bitmaps.end() && dIt->second.guestBitsAddr != 0 &&
                            HasCustom32Masks(dIt->second) && Same32Masks(srcBmp, dIt->second);
            }
            // Same for two 16bpp DIBs of one format: the whole word, bits
            // outside the masks included, is copied/ROPed as is.
            bool rawSame16 = false;
            uint16_t srcRaw16 = 0;
            // Indexed destination: raw indices when the colour tables match;
            // a direct-colour source is quantized into 8bpp (IndexedBlitIndex).
            bool rawSameIdx = false;
            uint32_t srcRawIdx = 0;
            const bool srcDirect = srcBmp.guestBitsAddr != 0 ? srcBmp.bpp > 8 : (!srcBmp.monochrome && srcBmp.bpp > 8);
            if (srcBmp.guestBitsAddr != 0 && srcBmp.bpp <= 8 && dstIt->second.selectedBitmap != 0) {
                auto dIt = s_bitmaps.find(dstIt->second.selectedBitmap);
                rawSameIdx = dIt != s_bitmaps.end() && SameIndexedFormat(srcBmp, dIt->second);
            }
            if (srcBmp.guestBitsAddr != 0 && srcBmp.bpp == 16 && dstIt->second.selectedBitmap != 0) {
                auto dIt = s_bitmaps.find(dstIt->second.selectedBitmap);
                rawSame16 = dIt != s_bitmaps.end() && dIt->second.guestBitsAddr != 0 &&
                            Same16Format(srcBmp, dIt->second);
            }
            auto getSrcPixelRaw = [&](int sx, int sy, uint8_t& r, uint8_t& g, uint8_t& b) {
                srcAlpha = 0;
                if (sx < 0 || sx >= srcBmp.width || sy < 0 || sy >= srcBmp.height) { r=g=b=0; return; }
                const uint8_t* rowPtr = nullptr;
                uint32_t y_coord = srcBmp.topDown ? sy : (srcBmp.height - 1 - sy);
                if (srcBmp.guestBitsAddr != 0) {
                    rowPtr = guest::ptr(srcBmp.guestBitsAddr + y_coord * srcPitch);
                } else if (!srcBmp.pixels.empty()) {
                    int localPitch = (srcBmp.width * (srcBmp.bpp / 8));
                    if (srcBmp.bpp == 32 && (int)srcBmp.pixels.size() >= srcBmp.width * srcBmp.height * 4) {
                        if (sx == 0 && sy == 0) {
                            LOG_INFO << "[GDI32] BitBlt getSrcPixel path=local32-topdown-assumed"
                                     << " bmp=0x" << std::hex << srcBmp.handle << std::dec
                                     << " localPitch=" << localPitch
                                     << std::endl;
                        }
                        rowPtr = srcBmp.pixels.data() + (sy * srcBmp.width * 4);
                    } else {
                        if (sx == 0 && sy == 0) {
                            LOG_INFO << "[GDI32] BitBlt getSrcPixel path=local-generic"
                                     << " bmp=0x" << std::hex << srcBmp.handle << std::dec
                                     << " localPitch=" << localPitch
                                     << " yCoord=" << y_coord
                                     << std::endl;
                        }
                        rowPtr = srcBmp.pixels.data() + y_coord * localPitch;
                    }
                }
                if (!rowPtr) { r=g=b=0; return; }

                if (srcBmp.guestBitsAddr != 0) {
                    if (srcBmp.bpp == 1) {
                        uint8_t packed = rowPtr[sx >> 3];
                        uint8_t bit = (packed >> (7 - (sx & 7))) & 1;
                        srcRawIdx = bit;
                        if (bit < srcBmp.colorTable.size()) {
                            const uint32_t color = srcBmp.colorTable[bit]; // RGBQUAD
                            b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
                        } else {
                            r = g = b = bit ? 255 : 0;
                        }
                    } else if (srcBmp.bpp == 4) {
                        uint8_t packed = rowPtr[sx >> 1];
                        uint8_t idx = (sx & 1) ? (packed & 0x0F) : (packed >> 4);
                        srcRawIdx = idx;
                        if (idx < srcBmp.colorTable.size()) {
                            uint32_t color = srcBmp.colorTable[idx];
                            b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
                        } else if (!ResolvePaletteIndexToRgb(idx, srcIt->second.selectedPalette, r, g, b)) {
                            r = g = b = (uint8_t)(idx * 17);
                        }
                    } else if (srcBmp.bpp == 8) {
                        uint8_t idx = rowPtr[sx];
                        srcRawIdx = idx;
                        if (idx < srcBmp.colorTable.size()) {
                            uint32_t color = srcBmp.colorTable[idx];
                            b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
                        } else if (!ResolvePaletteIndexToRgb(idx, srcIt->second.selectedPalette, r, g, b)) {
                            r = g = b = idx;
                        }
                    } else if (srcBmp.bpp == 32) {
                        const uint8_t* p = rowPtr + sx * 4;
                        srcRaw32 = *(const uint32_t*)p;
                        if (HasCustom32Masks(srcBmp) && !rawSame32) {
                            Decode32(*(const uint32_t*)p, srcBmp, r, g, b);
                            srcAlpha = 0;
                        } else {
                            b = p[0]; g = p[1]; r = p[2];
                            srcAlpha = p[3];
                        }
                    } else if (srcBmp.bpp == 24) {
                        const uint8_t* p = rowPtr + sx * 3;
                        b = p[0]; g = p[1]; r = p[2];
                    } else if (srcBmp.bpp == 16) {
                        uint16_t c16 = *(const uint16_t*)(rowPtr + sx * 2);
                        srcRaw16 = c16;
                        Decode16(c16, srcBmp, r, g, b);
                    } else { r=g=b=0; }
                } else if (!srcBmp.pixels.empty()) {
                    if (srcBmp.bpp == 1) {
                        uint8_t packed = rowPtr[sx >> 3];
                        uint8_t bit = (packed >> (7 - (sx & 7))) & 1;
                        r = g = b = bit ? 255 : 0;
                    } else if (srcBmp.bpp == 4) {
                        uint8_t packed = rowPtr[sx >> 1];
                        uint8_t idx = (sx & 1) ? (packed & 0x0F) : (packed >> 4);
                        if (idx < srcBmp.colorTable.size()) {
                            uint32_t color = srcBmp.colorTable[idx];
                            b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
                        } else if (!ResolvePaletteIndexToRgb(idx, srcIt->second.selectedPalette, r, g, b)) {
                            r = g = b = (uint8_t)(idx * 17);
                        }
                    } else if (srcBmp.bpp == 8) {
                        uint8_t idx = rowPtr[sx];
                        if (idx < srcBmp.colorTable.size()) {
                            uint32_t color = srcBmp.colorTable[idx];
                            b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
                        } else if (!ResolvePaletteIndexToRgb(idx, srcIt->second.selectedPalette, r, g, b)) {
                            r = g = b = idx;
                        }
                    } else if (srcBmp.bpp == 16) {
                        uint16_t c16 = *(const uint16_t*)(rowPtr + sx * 2);
                        Decode16(c16, srcBmp, r, g, b);
                    } else if (srcBmp.bpp == 24) {
                        const uint8_t* p = rowPtr + sx * 3;
                        b = p[0]; g = p[1]; r = p[2];
                    } else {
                        const uint8_t* p = rowPtr + sx * 4;
                        b = p[0]; g = p[1]; r = p[2];
                        // A 32bpp CreateBitmap DDB holds the caller's raw bytes.
                        if (srcBmp.ddbDepth == 32) srcAlpha = p[3];
                    }
                } else {
                    r=g=b=0;
                }
            };

            // GDI colour conversion between monochrome DDBs and everything else:
            //  colour -> mono: match the background in the source's native
            //                  format, including unused bits and indexed pixels.
            //  mono -> colour: 0 takes the destination text colour, 1 its
            //                  background colour.
            const bool srcMono = srcBmp.monochrome;
            const bool dstMono = IsMonoDC(dstIt->first);
            const uint32_t srcBk = ResolveDCColor(srcIt->second.bkColor, srcIt->second) & 0xFFFFFF;
            const uint32_t dstFg = ResolveDCColor(dstIt->second.textColor, dstIt->second) & 0xFFFFFF;
            const uint32_t dstBg = ResolveDCColor(dstIt->second.bkColor, dstIt->second) & 0xFFFFFF;
            uint32_t srcBkNative = 0;
            bool srcBkIndexed = false;
            if (dstMono && !srcMono && srcBmp.guestBitsAddr != 0) {
                if (srcBmp.bpp <= 8) {
                    uint32_t rgb = 0;
                    srcBkIndexed = DibColorToIndex(srcBmp.handle, srcIt->first, srcIt->second.bkColor, srcBkNative, rgb);
                } else if (srcBmp.bpp == 16) {
                    srcBkNative = Encode16(srcBk, srcBk >> 8, srcBk >> 16, srcBmp);
                } else if (HasCustom32Masks(srcBmp)) {
                    srcBkNative = Encode32(srcBk, srcBk >> 8, srcBk >> 16, srcBmp);
                } else {
                    srcBkNative = ((srcBk & 0xFF) << 16) | (srcBk & 0xFF00) | (srcBk >> 16);
                }
            }
            auto getSrcPixel = [&](int sx, int sy, uint8_t& r, uint8_t& g, uint8_t& b) {
                getSrcPixelRaw(sx, sy, r, g, b);
                if (dstMono && !srcMono) {
                    const uint32_t c = (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16);
                    bool white;
                    if (srcBkIndexed) {
                        white = (srcRawIdx == srcBkNative);
                    } else if (srcBmp.guestBitsAddr != 0 && srcBmp.bpp == 16) {
                        white = (srcRaw16 == srcBkNative);
                    } else if (srcBmp.guestBitsAddr != 0 && srcBmp.bpp == 32) {
                        white = (srcRaw32 == srcBkNative);
                    } else {
                        white = (c == srcBk);
                    }
                    r = g = b = white ? 255 : 0;
                } else if (srcMono && !dstMono) {
                    srcRawIdx = (r || g || b) ? 1u : 0u;
                    const uint32_t c = srcRawIdx ? dstBg : dstFg;
                    r = c & 0xFF; g = (c >> 8) & 0xFF; b = (c >> 16) & 0xFF;
                }
            };

            // Destination: DirectDraw Surface
            if (dstIt->second.ddrawSurfaceAddr != 0) {
                auto surface = DDraw::DDrawSurfaceInternal::GetSurface(dstIt->second.ddrawSurfaceAddr);
                if (surface) {
                    uint8_t* dstPixels = guest::ptr(surface->guestBufferAddr);
                    if (dstPixels) {
                        for (int dy = 0; dy < cy; dy++) {
                            int dY = y + dy;
                            if (dY < 0 || dY >= (int)surface->height) continue;
                            uint8_t* dstRow = dstPixels + dY * surface->pitch;
                            for (int dx = 0; dx < cx; dx++) {
                                int dX = x + dx;
                                if (dX < 0 || dX >= (int)surface->width) continue;
                                if (!BitBltPointVisible(dstIt->second, dX, dY)) continue;
                                uint8_t r, g, b;
                                getSrcPixel(x1 + dx, y1 + dy, r, g, b);
                                if (surface->bpp == 16) {
                                    uint16_t* dp = (uint16_t*)(dstRow + dX * 2);
                                    uint16_t old = *dp;
                                    if (rop == 0xCC0020) {
                                        *dp = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                                    } else {
                                        uint8_t dstR = ((old >> 11) & 0x1F) << 3;
                                        uint8_t dstG = ((old >> 5) & 0x3F) << 2;
                                        uint8_t dstB = (old & 0x1F) << 3;
                                        uint32_t result = ApplyRop(rop, r, g, b, dstR, dstG, dstB, pat);
                                        *dp = (((result & 0xFF) >> 3) << 11) |
                                              ((((result >> 8) & 0xFF) >> 2) << 5) |
                                              (((result >> 16) & 0xFF) >> 3);
                                    }
                                } else if (surface->bpp == 32) {
                                    uint8_t* p = dstRow + dX * 4;
                                    uint8_t dstB = p[0], dstG = p[1], dstR = p[2];
                                    if (rop == 0xCC0020) {
                                        p[0] = b; p[1] = g; p[2] = r;
                                    } else {
                                        uint32_t result = ApplyRop(rop, r, g, b, dstR, dstG, dstB, pat);
                                        p[0] = (result >> 16) & 0xFF;
                                        p[1] = (result >> 8) & 0xFF;
                                        p[2] = result & 0xFF;
                                    }
                                    p[3] = 255;
                                } else if (surface->bpp == 24) {
                                    uint8_t* p = dstRow + dX * 3;
                                    uint8_t dstB = p[0], dstG = p[1], dstR = p[2];
                                    if (rop == 0xCC0020) {
                                        p[0] = b; p[1] = g; p[2] = r;
                                    } else {
                                        uint32_t result = ApplyRop(rop, r, g, b, dstR, dstG, dstB, pat);
                                        p[0] = (result >> 16) & 0xFF;
                                        p[1] = (result >> 8) & 0xFF;
                                        p[2] = result & 0xFF;
                                    }
                                } else if (surface->bpp == 8) {
                                    uint32_t rgb = (b << 16) | (g << 8) | r;
                                    uint8_t index = ResolveToNearestIndex(rgb, surface->paletteAddr);
                                    dstRow[dX] = index;
                                }
                            }
                        }
                        surface->MarkDirty();
                        MarkPrimarySurfaceDirty();  // Ensure primary surface is also marked dirty for deferred present thread
                        if (DDraw::ShouldPresentDirectDrawNow(false)) {
                            DDraw::RenderDirectDrawFrame();
                        }
                        return 1;
                    }
                }
            }

            // Destination: Memory Bitmap
            if (dstIt->second.selectedBitmap != 0) {
                auto dstBmpIt = s_bitmaps.find(dstIt->second.selectedBitmap);
                if (dstBmpIt != s_bitmaps.end()) {
                    GdiBitmap& dstBmp = dstBmpIt->second;
                    if (rop == 0xCC0020 && srcBmpPtr != &windowSnapshot && x1 >= 0 && y1 >= 0 &&
                        FastDibSrcCopy(srcBmp, x1, y1, dstBmp, x, y, cx, cy))
                        return 1;
                    int dstPitch = (dstBmp.guestBitsAddr != 0) ? (int)dstBmp.DibPitch() : (dstBmp.width * (dstBmp.bpp / 8));
                    // Expand mono bits using the original COLORREFs so
                    // DIBINDEX selects a destination index directly.
                    uint32_t monoIndices[2] = {};
                    uint32_t monoRgb = 0;
                    const bool monoIndexed = srcMono && !dstMono &&
                        DibColorToIndex(dstBmp.handle, dstDC, dstIt->second.textColor, monoIndices[0], monoRgb) &&
                        DibColorToIndex(dstBmp.handle, dstDC, dstIt->second.bkColor, monoIndices[1], monoRgb);
                    uint32_t patIdx = 0;
                    bool patIdxReady = false;
                    const bool revY = (srcBmpPtr == &dstBmp && y > y1);
                    const bool revX = (srcBmpPtr == &dstBmp && x > x1);
                    for (int dy = revY ? (cy - 1) : 0; revY ? (dy >= 0) : (dy < cy); dy += revY ? -1 : 1) {
                        int dY = y + dy;
                        if (dY < 0 || dY >= dstBmp.height) continue;
                        uint32_t dy_coord = dstBmp.topDown ? dY : (dstBmp.height - 1 - dY);
                        uint8_t* dstRow = nullptr;
                        if (dstBmp.guestBitsAddr != 0) {
                            dstRow = guest::ptr(dstBmp.guestBitsAddr + dy_coord * dstPitch);
                        } else {
                            dstRow = dstBmp.pixels.data() + dY * dstPitch;
                        }
                        if (!dstRow) continue;

                        for (int dx = revX ? (cx - 1) : 0; revX ? (dx >= 0) : (dx < cx); dx += revX ? -1 : 1) {
                            int dX = x + dx;
                            if (dX < 0 || dX >= dstBmp.width) continue;
                            if (!BitBltPointVisible(dstIt->second, dX, dY)) continue;
                            uint8_t r, g, b;
                            getSrcPixel(x1 + dx, y1 + dy, r, g, b);
                            if (dstBmp.guestBitsAddr != 0) {
                                if (HasCustom32Masks(dstBmp)) {
                                    // Source converted to the destination format
                                    // (or taken raw when the formats match), ROP
                                    // on the raw pixel values.
                                    uint32_t* p = (uint32_t*)(dstRow + dX * 4);
                                    const uint32_t sv = rawSame32
                                        ? ((uint32_t)b | ((uint32_t)g << 8) | ((uint32_t)r << 16) | ((uint32_t)srcAlpha << 24))
                                        : Encode32(r, g, b, dstBmp);
                                    *p = (rop == 0xCC0020) ? sv : Rop3Bits(rop, Encode32Ref(pat, dstBmp), sv, *p);
                                } else if (dstBmp.bpp == 32) {
                                    uint8_t* p = dstRow + dX * 4;
                                    uint8_t dstB = p[0], dstG = p[1], dstR = p[2], dstA = p[3];
                                    // Converted sources and the brush have a 0 top byte.
                                    const uint8_t sA = (dstMono || srcMono) ? 0 : srcAlpha;
                                    if (rop == 0xCC0020) {
                                        p[0] = b; p[1] = g; p[2] = r;
                                    } else {
                                        uint32_t result = ApplyRop(rop, r, g, b, dstR, dstG, dstB, pat);
                                        p[0] = (result >> 16) & 0xFF;
                                        p[1] = (result >> 8) & 0xFF;
                                        p[2] = result & 0xFF;
                                    }
                                    p[3] = (uint8_t)Rop3Bits(rop, patAlpha, sA, dstA);
                                } else if (dstBmp.bpp == 16) {
                                    uint16_t* p = (uint16_t*)(dstRow + dX * 2);
                                    const uint16_t sv = (rawSame16 && !dstMono && !srcMono) ? srcRaw16 : Encode16(r, g, b, dstBmp);
                                    *p = (rop == 0xCC0020) ? sv
                                        : (uint16_t)Rop3Bits(rop, Encode16((uint8_t)pat, (uint8_t)(pat >> 8), (uint8_t)(pat >> 16), dstBmp), sv, *p);
                                } else if (dstBmp.bpp == 24) {
                                    uint8_t* p = dstRow + dX * 3;
                                    uint8_t dstB = p[0], dstG = p[1], dstR = p[2];
                                    if (rop == 0xCC0020) {
                                        p[0] = b; p[1] = g; p[2] = r;
                                    } else {
                                        uint32_t result = ApplyRop(rop, r, g, b, dstR, dstG, dstB, pat);
                                        p[0] = (result >> 16) & 0xFF;
                                        p[1] = (result >> 8) & 0xFF;
                                        p[2] = result & 0xFF;
                                    }
                                } else if (dstBmp.bpp <= 8) {
                                    // Source converted to the DIB's colour table
                                    // (raw when the tables match), ROP on indices.
                                    const int bpp = dstBmp.bpp;
                                    uint32_t sv;
                                    if (monoIndexed) sv = monoIndices[srcRawIdx];
                                    else if (rawSameIdx && !dstMono && !srcMono) sv = srcRawIdx;
                                    else if (!dstBmp.colorTable.empty())
                                        sv = IndexedBlitIndex(dstBmp, r, g, b, bpp == 8 && srcDirect && !srcMono && !dstMono);
                                    else
                                        sv = ResolveToNearestIndex((b << 16) | (g << 8) | r, dstIt->second.selectedPalette);
                                    uint32_t out = sv;
                                    if (rop != 0xCC0020) {
                                        if (!patIdxReady) {
                                            uint32_t dummyRgb = 0;
                                            (void)dummyRgb;
                                            if (!DibFgIndex(dstBmp.handle, dstIt->first, pat, patIdx))
                                                patIdx = ResolveToNearestIndex(pat, dstIt->second.selectedPalette);
                                            patIdxReady = true;
                                        }
                                        out = Rop3Bits(rop, patIdx, sv, GetIndexedPixel(dstRow, dX, bpp));
                                    }
                                    PutIndexedPixel(dstRow, dX, bpp, out & ((1u << bpp) - 1));
                                }
                            } else {
                                if (dstBmp.bpp == 32) {
                                    uint8_t* p = dstRow + dX * 4;
                                    uint8_t dstB = p[0], dstG = p[1], dstR = p[2];
                                    if (rop == 0xCC0020) {
                                        p[0] = b; p[1] = g; p[2] = r;
                                    } else {
                                        uint32_t result = ApplyRop(rop, r, g, b, dstR, dstG, dstB, pat);
                                        p[0] = (result >> 16) & 0xFF;
                                        p[1] = (result >> 8) & 0xFF;
                                        p[2] = result & 0xFF;
                                    }
                                    p[3] = 255;
                                } else if (dstBmp.bpp == 24) {
                                    uint8_t* p = dstRow + dX * 3;
                                    uint8_t dstB = p[0], dstG = p[1], dstR = p[2];
                                    if (rop == 0xCC0020) {
                                        p[0] = b; p[1] = g; p[2] = r;
                                    } else {
                                        uint32_t result = ApplyRop(rop, r, g, b, dstR, dstG, dstB, pat);
                                        p[0] = (result >> 16) & 0xFF;
                                        p[1] = (result >> 8) & 0xFF;
                                        p[2] = result & 0xFF;
                                    }
                                } else if (dstBmp.bpp == 16) {
                                    uint16_t* dp = (uint16_t*)(dstRow + dX * 2);
                                    uint16_t old = *dp;
                                    if (rop == 0xCC0020) {
                                        *dp = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                                    } else {
                                        uint8_t dstR = ((old >> 11) & 0x1F) << 3;
                                        uint8_t dstG = ((old >> 5) & 0x3F) << 2;
                                        uint8_t dstB = (old & 0x1F) << 3;
                                        uint32_t result = ApplyRop(rop, r, g, b, dstR, dstG, dstB, pat);
                                        *dp = (((result & 0xFF) >> 3) << 11) |
                                              ((((result >> 8) & 0xFF) >> 2) << 5) |
                                              (((result >> 16) & 0xFF) >> 3);
                                    }
                                } else if (dstBmp.bpp == 8) {
                                    uint32_t rgb = (b << 16) | (g << 8) | r;
                                    uint8_t index = ResolveToNearestIndex(rgb, dstIt->second.selectedPalette);
                                    dstRow[dX] = index;
                                }
                            }
                        }
                    }
                    return 1;
                }
            }

            // Fallback: Windowed rendering
            if (dstIt->second.targetWindow != 0) {
                std::vector<uint8_t> tmp(cx * cy * 4);
                std::vector<uint8_t> dstSnapshot;
                int dstW = 0, dstH = 0;
                if (rop != 0xCC0020) {
                    User32::SurfaceCopy(dstIt->second.targetWindow,
                                            dstSnapshot, dstW, dstH, dstIt->second.isWindowDC);
                }
                for (int dy = 0; dy < cy; dy++) {
                    for (int dx = 0; dx < cx; dx++) {
                        uint8_t r, g, b;
                        getSrcPixel(x1 + dx, y1 + dy, r, g, b);
                        uint8_t* out = tmp.data() + ((size_t)dy * cx + dx) * 4;
                        if (rop == 0xCC0020) {
                            out[0] = b; out[1] = g; out[2] = r;
                        } else {
                            const int dstX = x + dx, dstY = y + dy;
                            const uint8_t* old = nullptr;
                            if (dstX >= 0 && dstX < dstW && dstY >= 0 && dstY < dstH)
                                old = dstSnapshot.data() + ((size_t)dstY * dstW + dstX) * 4;
                            const uint32_t result = ApplyRop(rop, r, g, b,
                                old ? old[2] : 0, old ? old[1] : 0, old ? old[0] : 0, pat);
                            out[0] = (result >> 16) & 0xFF;
                            out[1] = (result >> 8) & 0xFF;
                            out[2] = result & 0xFF;
                        }
                        out[3] = 255;
                    }
                }
                // Route GDI BitBlt into the persistent gdiAccum instead of
                // creating a per-frame DrawCmd::BITMAP.  gdiAccum is rendered
                // as a persistent SDL texture (updated in-place via
                // SDL_UpdateTexture), avoiding texture create/destroy churn.
                static int logCount = 0;
                if (logCount++ < 12) {
                    LOG_INFO << "[GDI32] WindowBitmapCmd source=BitBlt hwnd=0x"
                             << std::hex << dstIt->second.targetWindow << std::dec
                             << " pos=(" << x << "," << y << ") size=" << cx << "x" << cy
                             << " srcDC=0x" << std::hex << srcDC << " dstDC=0x" << dstDC << std::dec
                             << std::endl;
                }
                static uint32_t s_windowBlitCalls = 0;
                if ((s_windowBlitCalls++ % 15) == 0 && cx > 0 && cy > 0) {
                    const uint8_t* mid = tmp.data() + ((size_t)(cy / 2) * cx + cx / 2) * 4;
                    LOG_INFO << "[GDI32] WindowBlit check hwnd=0x" << std::hex
                             << dstIt->second.targetWindow << std::dec
                             << " pos=(" << x << "," << y << ") size=" << cx << "x" << cy
                             << " srcBpp=" << srcBmp.bpp
                             << " midBGR=(" << (int)mid[0] << "," << (int)mid[1] << ","
                             << (int)mid[2] << ")" << std::endl;
                }
                if (RopCoversDest(rop))
                    User32::SurfaceDropTextUnder(dstIt->second.targetWindow, x, y, cx, cy, dstIt->second.isWindowDC);
                BlitToWindowClipped(dstIt->second, tmp.data(), x, y, cx, cy);
                return 1;
            }
        }
        if (RopUsesSource(rop)) return 0;
        return PatBlt(hdc, x, y, cx, cy, rop);
    }

    if (RopUsesSource(rop)) return 0;
    return PatBlt(hdc, x, y, cx, cy, rop);
}

// Per-channel ROP3 evaluation for source/destination-only raster ops (pattern
// treated as 0).  Index bit = (P<<2)|(S<<1)|D, result bit = rop8[index].
static inline uint8_t Rop3Channel(uint32_t rop, uint8_t s, uint8_t d) {
    const uint8_t code = (uint8_t)((rop >> 16) & 0xFF);
    uint8_t out = 0;
    if (code & 0x01) out |= (uint8_t)(~s & ~d);  // P=0,S=0,D=0
    if (code & 0x02) out |= (uint8_t)(~s &  d);  // P=0,S=0,D=1
    if (code & 0x04) out |= (uint8_t)( s & ~d);  // P=0,S=1,D=0
    if (code & 0x08) out |= (uint8_t)( s &  d);  // P=0,S=1,D=1
    if (code & 0x10) out |= (uint8_t)(0);        // P=1: pattern unsupported (0)
    return out;
}

// Apply a raster operation to source, destination and pattern colours.
// Colours in and out are COLORREF-ordered (0x00BBGGRR); pat is the DC brush.
static uint32_t ApplyRop(uint32_t rop, uint8_t srcR, uint8_t srcG, uint8_t srcB, uint8_t dstR, uint8_t dstG, uint8_t dstB, uint32_t pat) {
    const uint32_t sv = ((uint32_t)srcB << 16) | ((uint32_t)srcG << 8) | srcR;
    const uint32_t dv = ((uint32_t)dstB << 16) | ((uint32_t)dstG << 8) | dstR;
    return Rop3Bits(rop, pat & 0xFFFFFF, sv, dv) & 0xFFFFFF;
}

// Solid colour of the DC's brush (COLORREF) for the pattern term of a ROP3;
// 0 for a NULL or non-solid brush.
uint32_t BlitPatternColor(uint32_t dcHandle, const GdiContext& ctx) {
    uint32_t color = 0;
    const uint32_t hbr = ctx.selectedBrush;
    if (hbr >= 0xF000) {
        static const uint32_t kStock[5] = {0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0x000000};
        if (hbr - 0xF000 >= 5) return 0; // NULL_BRUSH, DC_BRUSH, ...
        color = kStock[hbr - 0xF000];
    } else {
        auto it = s_brushes.find(hbr);
        if (it == s_brushes.end() || it->second.style != 0) return 0;
        color = it->second.color;
    }
    color = ResolveDCColor(color, ctx) & 0xFFFFFF;
    if (IsMonoDC(dcHandle)) color = MonoPenBrushColor(dcHandle, color) & 0xFFFFFF;
    return color;
}

int StretchBlt(void* hdcDest, int xDest, int yDest, int wDest, int hDest, void* hdcSrc, int xSrc, int ySrc, int wSrc, int hSrc, uint32_t rop) {
    uint32_t dstDC = (uint32_t)(uintptr_t)hdcDest;
    uint32_t srcDC = (uint32_t)(uintptr_t)hdcSrc;

    auto dstIt = s_deviceContexts.find(dstDC);
    auto srcIt = s_deviceContexts.find(srcDC);
    if (dstIt == s_deviceContexts.end() || srcIt == s_deviceContexts.end()) return 1;

    // Apply transforms (including map mode / window-viewport scaling on extents)
    int xDest2 = xDest + wDest, yDest2 = yDest + hDest;
    TransformLPtoDP(dstIt->second, xDest, yDest);
    TransformLPtoDP(dstIt->second, xDest2, yDest2);
    wDest = xDest2 - xDest;
    hDest = yDest2 - yDest;

    int xSrc2 = xSrc + wSrc, ySrc2 = ySrc + hSrc;
    TransformLPtoDP(srcIt->second, xSrc, ySrc);
    TransformLPtoDP(srcIt->second, xSrc2, ySrc2);
    wSrc = xSrc2 - xSrc;
    hSrc = ySrc2 - ySrc;

    LOG_INFO << "[GDI32] StretchBlt dst=0x" << std::hex << (uintptr_t)hdcDest
             << " src=0x" << (uintptr_t)hdcSrc
             << " rop=0x" << rop << std::dec
             << " dst=(" << xDest << "," << yDest << ") " << wDest << "x" << hDest
             << " src=(" << xSrc << "," << ySrc << ") " << wSrc << "x" << hSrc << std::endl;

    if (wDest == 0 || hDest == 0 || wSrc == 0 || hSrc == 0) return 1;
    AccumulateDCBounds(dstIt->second, std::min(xDest, xDest2), std::min(yDest, yDest2),
                       std::max(xDest, xDest2), std::max(yDest, yDest2));

    // An axis negative on both sides cancels the mirroring: both rectangles
    // become the span [x + w, x), not the mirrored span [x + w + 1, x + 1).
    if (wDest < 0 && wSrc < 0) { xDest += wDest; wDest = -wDest; xSrc += wSrc; wSrc = -wSrc; }
    if (hDest < 0 && hSrc < 0) { yDest += hDest; hDest = -hDest; ySrc += hSrc; hSrc = -hSrc; }

    const int absWDest = std::abs(wDest), absHDest = std::abs(hDest);
    const int absWSrc = std::abs(wSrc), absHSrc = std::abs(hSrc);

    uint32_t bmpHandle = srcIt->second.selectedBitmap;
    auto bmpIt = s_bitmaps.find(bmpHandle);
    if (bmpIt == s_bitmaps.end()) return 1;

    GdiBitmap& bmp = bmpIt->second;
    int srcBmpW = bmp.width;
    int srcBmpH = bmp.height;
    bool topDown = bmp.topDown;
    uint32_t pitch = ((srcBmpW * bmp.bpp + 31) / 32) * 4;

    // Build internal buffer using nearest-neighbor scaling (or BLACKONWHITE/WHITEONBLACK when shrinking)
    std::vector<uint8_t> rgba((size_t)absWDest * absHDest * 4, 0);
    std::vector<uint8_t> srcTop;
    const bool hasSrcTop = (bmp.guestBitsAddr != 0 || bmp.ddbDepth == 32) && bmp.bpp == 32 && !bmp.monochrome;
    if (hasSrcTop)
        srcTop.assign((size_t)absWDest * absHDest, 0);

    auto sampleSrc = [&](int sx, int sy, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t& top) {
        r = g = b = top = 0;
        if (sx < 0 || sx >= srcBmpW || sy < 0 || sy >= srcBmpH) return;
        uint32_t srcRowIdx = topDown ? (uint32_t)sy : (uint32_t)(srcBmpH - 1 - sy);
        const uint8_t* srcRow = nullptr;
        if (bmp.guestBitsAddr != 0) {
            srcRow = guest::ptr(bmp.guestBitsAddr + srcRowIdx * pitch);
        } else if (!bmp.pixels.empty()) {
            srcRow = bmp.pixels.data() + (size_t)sy * (srcBmpW * 4);
        }
        if (!srcRow) return;
        if (bmp.guestBitsAddr != 0) {
            if (bmp.bpp == 1) {
                uint8_t packed = srcRow[sx >> 3];
                uint8_t bit = (packed >> (7 - (sx & 7))) & 1;
                if (bit < bmp.colorTable.size()) {
                    const uint32_t color = bmp.colorTable[bit];
                    b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
                } else {
                    r = g = b = bit ? 255 : 0;
                }
            } else if (bmp.bpp == 4) {
                uint8_t packed = srcRow[sx >> 1];
                uint8_t idx = (sx & 1) ? (packed & 0x0F) : (packed >> 4);
                uint32_t color = (idx < bmp.colorTable.size()) ? bmp.colorTable[idx] : 0;
                b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
            } else if (bmp.bpp == 8) {
                uint8_t idx = srcRow[sx];
                uint32_t color = (idx < bmp.colorTable.size()) ? bmp.colorTable[idx] : 0;
                b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
            } else if (bmp.bpp == 16) {
                uint16_t p = *(const uint16_t*)(srcRow + sx * 2);
                Decode16(p, bmp, r, g, b);
            } else if (bmp.bpp == 24) {
                const uint8_t* p = srcRow + sx * 3;
                b = p[0]; g = p[1]; r = p[2];
            } else if (bmp.bpp == 32) {
                const uint8_t* p = srcRow + sx * 4;
                if (HasCustom32Masks(bmp)) {
                    Decode32(*(const uint32_t*)p, bmp, r, g, b);
                } else {
                    b = p[0]; g = p[1]; r = p[2]; top = p[3];
                }
            }
        } else {
            if (bmp.bpp == 1) {
                uint8_t packed = srcRow[sx >> 3];
                uint8_t bit = (packed >> (7 - (sx & 7))) & 1;
                r = g = b = bit ? 255 : 0;
            } else if (bmp.bpp == 4) {
                uint8_t packed = srcRow[sx >> 1];
                uint8_t idx = (sx & 1) ? (packed & 0x0F) : (packed >> 4);
                uint32_t color = (idx < bmp.colorTable.size()) ? bmp.colorTable[idx] : 0;
                b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
            } else if (bmp.bpp == 8) {
                uint8_t idx = srcRow[sx];
                uint32_t color = (idx < bmp.colorTable.size()) ? bmp.colorTable[idx] : (uint32_t)idx * 0x010101;
                b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
            } else if (bmp.bpp == 16) {
                uint16_t p16 = *(const uint16_t*)(srcRow + sx * 2);
                Decode16(p16, bmp, r, g, b);
            } else if (bmp.bpp == 24) {
                const uint8_t* p = srcRow + sx * 3;
                b = p[0]; g = p[1]; r = p[2];
            } else {
                const uint8_t* p = srcRow + sx * 4;
                b = p[0]; g = p[1]; r = p[2]; top = p[3];
            }
        }
    };

    const int stretchMode = dstIt->second.stretchBltMode;
    const bool shrinkCombine = (stretchMode == 1 || stretchMode == 2) && (absWSrc > absWDest || absHSrc > absHDest);
    for (int dy = 0; dy < absHDest; dy++) {
        uint8_t* dstRow = rgba.data() + (size_t)dy * (absWDest * 4);
        int sy0 = (dy * absHSrc) / absHDest;
        int sy1 = shrinkCombine ? ((dy + 1) * absHSrc) / absHDest : (sy0 + 1);
        if (shrinkCombine && absHDest == 1 && hSrc > 1 && sy1 > sy0 + 1) sy1 = absHSrc - 1;
        if (sy1 <= sy0) sy1 = sy0 + 1;

        for (int dx = 0; dx < absWDest; dx++) {
            int sx0 = (dx * absWSrc) / absWDest;
            int sx1 = shrinkCombine ? ((dx + 1) * absWSrc) / absWDest : (sx0 + 1);
            if (shrinkCombine && absWDest == 1 && wSrc > 1 && sx1 > sx0 + 1) sx1 = absWSrc - 1;
            if (sx1 <= sx0) sx1 = sx0 + 1;

            uint8_t r = (stretchMode == 1 && shrinkCombine) ? 255 : 0;
            uint8_t g = r, b = r, top = r;
            for (int ky = sy0; ky < sy1; ++ky) {
                int sy = (hSrc < 0) ? (ySrc - ky) : (ySrc + ky);
                for (int kx = sx0; kx < sx1; ++kx) {
                    int sx = (wSrc < 0) ? (xSrc - kx) : (xSrc + kx);
                    uint8_t sr, sg, sb, st;
                    sampleSrc(sx, sy, sr, sg, sb, st);
                    if (!shrinkCombine) {
                        r = sr; g = sg; b = sb; top = st;
                    } else if (stretchMode == 1) {
                        r &= sr; g &= sg; b &= sb; top &= st;
                    } else {
                        r |= sr; g |= sg; b |= sb; top |= st;
                    }
                }
            }
            dstRow[dx * 4 + 0] = b; dstRow[dx * 4 + 1] = g; dstRow[dx * 4 + 2] = r; dstRow[dx * 4 + 3] = 255;
            if (hasSrcTop) srcTop[(size_t)dy * absWDest + dx] = top;
        }
    }

    // GDI colour conversion between monochrome and colour bitmaps (monochrome
    // bitmaps are stored as black/white BGRA with `monochrome` set).
    //  colour -> mono: pixels equal to the source DC's background colour become
    //                  1 (white), all others 0. Exile builds its transparency
    //                  masks this way; copying the colours instead made every
    //                  mask a colour image, so its menu text came out dark and
    //                  the shareware box opaque white.
    //  mono -> colour: 0 takes the destination DC's text colour, 1 its
    //                  background colour (black/white by default).
    {
        const GdiBitmap* dstBmpPtr = nullptr;
        if (dstIt->second.selectedBitmap != 0) {
            auto d = s_bitmaps.find(dstIt->second.selectedBitmap);
            if (d != s_bitmaps.end()) dstBmpPtr = &d->second;
        }
        const bool dstMono = dstBmpPtr && dstBmpPtr->monochrome;
        if (dstMono && bmp.guestBitsAddr != 0 && bmp.bpp == 1) {
            // 1bpp DIB -> monochrome DDB: each colour-table entry becomes 1
            // (white) when it is closer to the source DC's background colour
            // than to its text colour, else 0 (gdi32:bitmap test_bitmap_colors).
            const uint32_t bk = ResolveDCColor(srcIt->second.bkColor, srcIt->second);
            const uint32_t fg = ResolveDCColor(srcIt->second.textColor, srcIt->second);
            const auto dist = [](uint8_t b, uint8_t g, uint8_t r, uint32_t c) {
                const int dr = (int)r - (int)(c & 0xFF), dg = (int)g - (int)((c >> 8) & 0xFF),
                          db = (int)b - (int)((c >> 16) & 0xFF);
                return dr * dr + dg * dg + db * db;
            };
            for (size_t i = 0; i < rgba.size(); i += 4) {
                const uint8_t v = dist(rgba[i], rgba[i + 1], rgba[i + 2], bk) <
                                  dist(rgba[i], rgba[i + 1], rgba[i + 2], fg) ? 255 : 0;
                rgba[i] = rgba[i + 1] = rgba[i + 2] = v;
            }
        } else if (dstMono && !bmp.monochrome) {
            const uint32_t bk = ResolveDCColor(srcIt->second.bkColor, srcIt->second);
            const uint8_t bkR = bk & 0xFF, bkG = (bk >> 8) & 0xFF, bkB = (bk >> 16) & 0xFF;
            for (size_t i = 0; i < rgba.size(); i += 4) {
                const uint8_t v = (rgba[i] == bkB && rgba[i + 1] == bkG && rgba[i + 2] == bkR &&
                                   (srcTop.empty() || srcTop[i / 4] == 0)) ? 255 : 0;
                rgba[i] = rgba[i + 1] = rgba[i + 2] = v;
            }
        } else if (bmp.monochrome && !dstMono) {
            const uint32_t fg = ResolveDCColor(dstIt->second.textColor, dstIt->second);
            const uint32_t bg = ResolveDCColor(dstIt->second.bkColor, dstIt->second);
            for (size_t i = 0; i < rgba.size(); i += 4) {
                const uint32_t c = rgba[i] ? bg : fg; // COLORREF 0x00BBGGRR
                rgba[i] = (uint8_t)(c >> 16); rgba[i + 1] = (uint8_t)(c >> 8); rgba[i + 2] = (uint8_t)c;
            }
        }
        if (dstMono) srcTop.clear(); // converted to mono: no top byte
    }

    // Now blit 'rgba' (BGRA) to destination
    if (dstIt->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(dstIt->second.ddrawSurfaceAddr);
        if (surface) {
            uint8_t* dstPixels = guest::ptr(surface->guestBufferAddr);
            if (dstPixels) {
                for (int dy = 0; dy < absHDest; dy++) {
                    int dY = (hDest < 0) ? (yDest - dy) : (yDest + dy);
                    if (dY < 0 || dY >= (int)surface->height) continue;
                    uint8_t* dRow = dstPixels + dY * surface->pitch;
                    uint8_t* sRow = rgba.data() + (size_t)dy * (absWDest * 4);
                    for (int dx = 0; dx < absWDest; dx++) {
                        int dX = (wDest < 0) ? (xDest - dx) : (xDest + dx);
                        if (dX < 0 || dX >= (int)surface->width) continue;
                        uint8_t* sp = sRow + dx * 4; // sp[0]=B, sp[1]=G, sp[2]=R
                        if (surface->bpp == 16) {
                             *(uint16_t*)(dRow + dX * 2) = ((sp[2] >> 3) << 11) | ((sp[1] >> 2) << 5) | (sp[0] >> 3);
                        } else if (surface->bpp == 32) {
                             uint8_t* dp = dRow + dX * 4;
                             dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2];
                             // Apply ROP: read existing dest, combine with source
                             if (rop != 0xCC0020) { // Not SRCCOPY
                                 uint32_t result = ApplyRop(rop, sp[2], sp[1], sp[0], dp[2], dp[1], dp[0]);
                                 dp[0] = (result >> 16) & 0xFF;
                                 dp[1] = (result >> 8) & 0xFF;
                                 dp[2] = result & 0xFF;
                             }
                             dp[3] = 255;
                        } else if (surface->bpp == 24) {
                             uint8_t* dp = dRow + dX * 3;
                             dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; 
                        } else if (surface->bpp == 8) {
                             uint32_t rgb = (sp[0] << 16) | (sp[1] << 8) | sp[2];
                             uint8_t index = ResolveToNearestIndex(rgb, surface->paletteAddr);
                             dRow[dX] = index;
                        }
                    }
                }
                surface->MarkDirty();
                MarkPrimarySurfaceDirty();  // Ensure primary surface is also marked dirty for deferred present thread
                return 1;
            }
        }
    }

    if (dstIt->second.selectedBitmap != 0) {
        auto dstBmpIt = s_bitmaps.find(dstIt->second.selectedBitmap);
        if (dstBmpIt != s_bitmaps.end()) {
            GdiBitmap& dstBmp = dstBmpIt->second;
            int dpitch = (dstBmp.guestBitsAddr != 0) ? (int)dstBmp.DibPitch() : (dstBmp.width * 4);
            // Brush colour in BGRA pixel order for the ROP3 pattern term.
            const uint32_t patRef = BlitPatternColor(dstDC, dstIt->second);
            const uint32_t patPix = ((patRef & 0xFF) << 16) | (patRef & 0xFF00) | ((patRef >> 16) & 0xFF);
            auto ropPixel = [&](const uint8_t* sp, uint8_t* dp, int bytes, uint32_t srcTopByte) {
                uint32_t sv = (uint32_t)sp[0] | ((uint32_t)sp[1] << 8) | ((uint32_t)sp[2] << 16) | (srcTopByte << 24);
                uint32_t dv = (uint32_t)dp[0] | ((uint32_t)dp[1] << 8) | ((uint32_t)dp[2] << 16) |
                              (bytes == 4 ? ((uint32_t)dp[3] << 24) : 0u);
                const uint32_t out = Rop3Bits(rop, patPix, sv, dv);
                dp[0] = (uint8_t)out; dp[1] = (uint8_t)(out >> 8); dp[2] = (uint8_t)(out >> 16);
                if (bytes == 4) dp[3] = (uint8_t)(out >> 24);
            };
            // Same-size mirrored blits clip and place like Windows (StretchMap.h).
            const bool mirroredSameSize = absWDest == absWSrc && absHDest == absHSrc &&
                                          ((wDest < 0) != (wSrc < 0) || (hDest < 0) != (hSrc < 0));
            const auto yMap = gdi_stretch::AxisMap(yDest, hDest, ySrc, hSrc, dstBmp.height, srcBmpH,
                                                   mirroredSameSize, true);
            const auto xMap = gdi_stretch::AxisMap(xDest, wDest, xSrc, wSrc, dstBmp.width, srcBmpW,
                                                   mirroredSameSize, true);
            for (const auto& [dY, dy] : yMap) {
                uint32_t dy_coord = dstBmp.topDown ? dY : (dstBmp.height - 1 - dY);
                uint8_t* dRow = (dstBmp.guestBitsAddr != 0) ? guest::ptr(dstBmp.guestBitsAddr + dy_coord * dpitch) : (dstBmp.pixels.data() + dY * dpitch);
                if (!dRow) continue;
                uint8_t* sRow = rgba.data() + (size_t)dy * (absWDest * 4);
                for (const auto& [dX, dx] : xMap) {
                    uint8_t* sp = sRow + dx * 4;
                    if (dstBmp.guestBitsAddr != 0) {
                        if (HasCustom32Masks(dstBmp)) {
                            uint32_t* p = (uint32_t*)(dRow + dX * 4);
                            const uint32_t sv = Encode32(sp[2], sp[1], sp[0], dstBmp);
                            *p = Rop3Bits(rop, Encode32Ref(patRef, dstBmp), sv, *p);
                        } else if (dstBmp.bpp == 32) {
                            const uint32_t top = srcTop.empty() ? 0u : srcTop[(size_t)dy * absWDest + dx];
                            ropPixel(sp, dRow + dX * 4, 4, top);
                        } else if (dstBmp.bpp == 24) {
                            ropPixel(sp, dRow + dX * 3, 3, 0);
                        } else if (dstBmp.bpp == 16) {
                            // Pandora's Box: Focus Point stretches its picture
                            // pieces into a 16bpp DIB backbuffer.
                            uint16_t* p16 = (uint16_t*)(dRow + dX * 2);
                            const uint16_t sv = Encode16(sp[2], sp[1], sp[0], dstBmp);
                            *p16 = (uint16_t)Rop3Bits(rop, Encode16((uint8_t)patRef, (uint8_t)(patRef >> 8), (uint8_t)(patRef >> 16), dstBmp), sv, *p16);
                        } else if (dstBmp.bpp == 8) {
                            uint32_t rgb = (sp[0] << 16) | (sp[1] << 8) | sp[2];
                            uint8_t index = ResolveToNearestIndex(rgb, dstIt->second.selectedPalette);
                            dRow[dX] = index;
                        }
                    } else {
                        if (dstBmp.bpp == 32) {
                            // Host-side bitmaps are BGRA, same as `rgba`.
                            uint8_t* dp = dRow + dX * 4;
                            ropPixel(sp, dp, 3, 0);
                            dp[3] = 255;
                        } else if (dstBmp.bpp == 24) {
                            uint8_t* dp = dRow + dX * 3;
                            dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2];
                        } else if (dstBmp.bpp == 8) {
                            uint32_t rgb = (sp[2] << 16) | (sp[1] << 8) | sp[0];
                            uint8_t index = ResolveToNearestIndex(rgb, dstIt->second.selectedPalette);
                            dRow[dX] = index;
                        }
                    }
                }
            }
            return 1;
        }
    }

    if (dstIt->second.targetWindow != 0) {
        static int logCount = 0;
        if (logCount++ < 12) {
            LOG_INFO << "[GDI32] WindowBitmapCmd source=StretchBlt hwnd=0x"
                     << std::hex << dstIt->second.targetWindow << std::dec
                     << " pos=(" << xDest << "," << yDest << ") size=" << wDest << "x" << hDest
                     << " src=(" << xSrc << "," << ySrc << ") " << wSrc << "x" << hSrc
                     << std::endl;
        }
        // Write into persistent gdiAccum instead of creating a per-frame
        // DrawCmd::BITMAP.  This avoids SDL texture create/destroy churn
        // every frame and prevents blinking caused by the texture pipeline
        // flushing mid-frame.
        //
        // Raster ops other than SRCCOPY combine with what the window already
        // shows. Writing the source as-is turned Exile's transparent blits
        // (SRCINVERT, SRCAND mask, SRCINVERT) into a plain copy: an opaque
        // white box behind its shareware notice. Pattern-free ROPs only; the
        // pattern term stays 0 as in Rop3Channel.
        if (rop != 0xCC0020) {
            std::vector<uint8_t> accum;
            int aw = 0, ah = 0;
            const bool haveAccum = User32::SurfaceCopy(dstIt->second.targetWindow, accum, aw, ah, dstIt->second.isWindowDC);
            for (int dy = 0; dy < absHDest; ++dy) {
                const int y = (hDest < 0) ? (yDest - dy) : (yDest + dy);
                for (int dx = 0; dx < absWDest; ++dx) {
                    const int x = (wDest < 0) ? (xDest - dx) : (xDest + dx);
                    uint8_t* sp = rgba.data() + ((size_t)dy * absWDest + dx) * 4;
                    const uint8_t* dp = (haveAccum && x >= 0 && y >= 0 && x < aw && y < ah)
                        ? accum.data() + ((size_t)y * aw + x) * 4 : nullptr;
                    const uint8_t d0 = dp ? dp[0] : 0, d1 = dp ? dp[1] : 0, d2 = dp ? dp[2] : 0;
                    sp[0] = Rop3Channel(rop, sp[0], d0);
                    sp[1] = Rop3Channel(rop, sp[1], d1);
                    sp[2] = Rop3Channel(rop, sp[2], d2);
                    sp[3] = 255;
                }
            }
        }
        const int winX = (wDest < 0) ? (xDest - absWDest + 1) : xDest;
        const int winY = (hDest < 0) ? (yDest - absHDest + 1) : yDest;
        // The sampled buffer follows the signed destination direction; the
        // accumulation buffer expects rows in left-to-right, top-to-bottom order.
        if (wDest < 0 || hDest < 0) {
            for (int y = 0; y < absHDest; ++y) {
                for (int x = 0; x < absWDest; ++x) {
                    const int rx = wDest < 0 ? absWDest - 1 - x : x;
                    const int ry = hDest < 0 ? absHDest - 1 - y : y;
                    const size_t a = (size_t)y * absWDest + x;
                    const size_t b = (size_t)ry * absWDest + rx;
                    if (a < b) for (int c = 0; c < 4; ++c) std::swap(rgba[a * 4 + c], rgba[b * 4 + c]);
                }
            }
        }
        if (RopCoversDest(rop))
            User32::SurfaceDropTextUnder(dstIt->second.targetWindow, winX, winY, absWDest, absHDest, dstIt->second.isWindowDC);
        BlitToWindowClipped(dstIt->second, rgba.data(), winX, winY, absWDest, absHDest);
        return 1;
    }

    return 1;
}

int DrawTextA(void* hdc, const char* lpchText, int cchText, void* lprc, uint32_t format) {
    if (int r = 0; TtDrawText(hdc, lpchText, cchText, lprc, format, false, r)) return r;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end() || !lpchText || !lprc) return 0;
    
    // Read text
    std::string text;
    if (cchText == -1) {
        text = guest::read_string(lpchText);
    } else if (cchText > 0) {
        const char* ptr = (const char*)guest::ptr((uintptr_t)lpchText);
        if (ptr) {
            text.assign(ptr, cchText);
        }
    }
    
    // Handle mnemonic prefixes unless DT_NOPREFIX (0x0800) is set.
    // && -> &  (literal ampersand)
    // &X -> X  (mnemonic prefix; X would normally be underlined)
    if (!(format & 0x0800)) {
        std::string processed;
        processed.reserve(text.size());
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '&') {
                if (i + 1 < text.size() && text[i + 1] == '&') {
                    processed += '&';
                    ++i; // skip second &
                }
                // else: single & is a mnemonic prefix — skip it (next char follows)
            } else {
                processed += text[i];
            }
        }
        text = std::move(processed);
    }

    LOG_INFO << "[DrawTextA] Called with text='" << text << "' cchText=" << cchText << " format=0x" << std::hex << format << std::dec << std::endl;
    
    // Read RECT from guest memory
    int32_t* rect = (int32_t*)guest::ptr((uintptr_t)lprc);
    if (!rect) return 0;
    
    int left = rect[0];
    int top = rect[1];
    int right = rect[2];
    int bottom = rect[3];
    
    if (left >= right || top >= bottom) return 0;
    
    int width = right - left;
    int height = bottom - top;
    
    // Resolve color
    uint32_t color = ResolveDCColor(it->second.textColor, it->second);
    uint8_t r = color & 0xFF;
    uint8_t g = (color >> 8) & 0xFF;
    uint8_t b = (color >> 16) & 0xFF;
    
    // Handle DT_CALCRECT (0x0400)
    if (format & 0x0400) {
        int textWidth = (int)text.length() * 8;
        int textHeight = 16;
        if ((format & 0x0010) && width > 0) { // DT_WORDBREAK
             int lines = (textWidth + width - 1) / width;
             if (lines < 1) lines = 1;
             textHeight = lines * 16;
        } else {
             rect[2] = left + textWidth;
        }
        rect[3] = top + textHeight;
        return textHeight;
    }
    
    // Determine alignment
    // int alignX = 0; // DT_LEFT default
    // if (format & 0x0002) alignX = 1; // DT_CENTER
    // if (format & 0x0004) alignX = 2; // DT_RIGHT
    
    int alignY = 0; // DT_TOP default
    if (format & 0x0004) alignY = 1; // DT_VCENTER (0x20 is DT_SINGLELINE)
    if (format & 0x0008) alignY = 2; // DT_BOTTOM

    // The rectangle is in logical coordinates; draw in device coordinates
    // like TextOut and the blits. Exile centres its 533x433 view in a larger
    // window with SetViewportOrg(372,241); its labels landed 372,241 up-left.
    // (DT_CALCRECT above stays logical, as it reports back to the caller.)
    ApplyTransform(it->second.windowOrgX, it->second.windowOrgY, it->second.viewportOrgX, it->second.viewportOrgY, left, top);
    ApplyTransform(it->second.windowOrgX, it->second.windowOrgY, it->second.viewportOrgX, it->second.viewportOrgY, right, bottom);

    if (DrawTextIntoSelectedBitmap(it->second, text, left, top, right, bottom, format)) {
        int lineCount = 1;
        for (char ch : text) if (ch == '\n') ++lineCount;
        return lineCount * 16;
    }

    // Check if drawing to a DirectDraw surface
    if (it->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
        if (surface) {
            uint32_t pixelsAddr = surface->guestBufferAddr;
            if (pixelsAddr) {
                uint8_t* pixels = guest::ptr(pixelsAddr);
                if (pixels) {
                    // Simple rendering: draw each character
                    int devX = left;
                    int devY = top;
                    
                    // Apply vertical alignment
                    if (alignY == 1) devY = top + (height - 16) / 2;
                    else if (alignY == 2) devY = bottom - 16;

                    // OPAQUE background: fill the full lprc rect with bkColor before drawing glyphs
                    if (it->second.bkMode == 2) { // OPAQUE
                        uint32_t bkCol = ResolveDCColor(it->second.bkColor, it->second);
                        uint8_t br = bkCol & 0xFF;
                        uint8_t bg_ = (bkCol >> 8) & 0xFF;
                        uint8_t bb = (bkCol >> 16) & 0xFF;
                        for (int ry = top; ry < bottom; ry++) {
                            for (int rx = left; rx < right; rx++) {
                                if (rx < 0 || rx >= (int)surface->width || ry < 0 || ry >= (int)surface->height) continue;
                                if (surface->bpp == 16) {
                                    uint16_t c16 = ((br >> 3) << 11) | ((bg_ >> 2) << 5) | (bb >> 3);
                                    *(uint16_t*)(pixels + (ry * surface->pitch + rx * 2)) = c16;
                                } else if (surface->bpp == 32) {
                                    uint8_t* p = pixels + (ry * surface->pitch + rx * 4);
                                    p[0] = bb; p[1] = bg_; p[2] = br; p[3] = 255;
                                } else if (surface->bpp == 8) {
                                    uint8_t idx = ResolveToNearestIndex(bkCol, surface->paletteAddr);
                                    pixels[ry * surface->pitch + rx] = idx;
                                }
                            }
                        }
                    }

                    for (size_t i = 0; i < text.length(); i++) {
                        // Handle newline characters
                        if (text[i] == '\n') {
                            devX = left;
                            devY += 16;
                            if (devY + 16 > bottom) break;
                            continue;
                        }
                        if (text[i] == '\r') {
                            // Skip \r and subsequent \n if present
                            if (i + 1 < text.length() && text[i + 1] == '\n') {
                                i++; // Skip the \n
                            }
                            devX = left;
                            devY += 16;
                            if (devY + 16 > bottom) break;
                            continue;
                        }
                        
                        uint8_t u_idx = (uint8_t)text[i];
                        const uint8_t* glyph = Font::g_font8x16[u_idx];
                        
                        // Check wrapping if DT_WORDBREAK
                        if ((format & 0x0010) && (devX + 8 > right)) {
                            devX = left;
                            devY += 16;
                            if (devY + 16 > bottom) break;
                        }
                        
                        for (int gy = 0; gy < 16; gy++) {
                            uint8_t row = glyph[gy];
                            for (int gx = 0; gx < 8; gx++) {
                                if (row & (0x80 >> gx)) {
                                    int px = devX + gx;
                                    int py = devY + gy;
                                    if (px >= 0 && px < (int)surface->width && py >= 0 && py < (int)surface->height) {
                                        if (surface->bpp == 16) {
                                            uint16_t c16 = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                                            *(uint16_t*)(pixels + (py * surface->pitch + px * 2)) = c16;
                                        } else if (surface->bpp == 32) {
                                            uint8_t* p = pixels + (py * surface->pitch + px * 4);
                                            p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
                                        } else if (surface->bpp == 8) {
                                            pixels[py * surface->pitch + px] = (uint8_t)(color & 0xFF);
                                        }
                                    }
                                }
                            }
                        }
                        devX += 8;
                    }
                    surface->MarkDirty();
                }
            }
        }
        int textWidth = (int)text.length() * 8;
        int textHeight = 16;
        int lineCount = 1;
        
        // Count newline characters
        for (size_t i = 0; i < text.length(); i++) {
            if (text[i] == '\n') {
                lineCount++;
            } else if (text[i] == '\r') {
                if (i + 1 < text.length() && text[i + 1] == '\n') {
                    i++; // Skip \n in \r\n sequence
                }
                lineCount++;
            }
        }
        
        if ((format & 0x0010) && width > 0) { // DT_WORDBREAK
             int lines = (textWidth + width - 1) / width;
             if (lines < 1) lines = 1;
             textHeight = lines * 16;
        } else {
             textHeight = lineCount * 16;
        }
        return textHeight;
    }
    
    // DT_WORDBREAK without DT_SINGLELINE wraps at the rectangle width (Delphi
    // word-wrapped TLabels); a plain line would run past the right edge.
    const bool wrapped = (format & 0x0010) && !(format & 0x0020);
    DrawFallbackText(it->second, left, top, wrapped ? width : 0, text, it->second.textColor);
    
    int textWidth = (int)text.length() * 8;
    int textHeight = 16;
    int lineCount = 1;
    
    // Count newline characters
    for (size_t i = 0; i < text.length(); i++) {
        if (text[i] == '\n') {
            lineCount++;
        } else if (text[i] == '\r') {
            if (i + 1 < text.length() && text[i + 1] == '\n') {
                i++; // Skip \n in \r\n sequence
            }
            lineCount++;
        }
    }
    
    if ((format & 0x0010) && width > 0) { // DT_WORDBREAK
         int lines = (textWidth + width - 1) / width;
         if (lines < 1) lines = 1;
         textHeight = lines * 16;
    } else {
         textHeight = lineCount * 16;
    }
    return textHeight;
}

int DrawTextW(void* hdc, const wchar_t* lpchText, int cchText, void* lprc, uint32_t format) {
    if (int r = 0; TtDrawText(hdc, lpchText, cchText, lprc, format, true, r)) return r;
    LOG_INFO << "[GDI32] DrawTextW(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", cchText=" << cchText << ", format=0x" << std::hex << format << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end() || !lpchText || !lprc) return 0;
    
    // Read text and convert to string
    std::string text;
    if (cchText == -1) {
        std::wstring wtext = guest::read_wstring(lpchText);
        text = std::string(wtext.begin(), wtext.end()); // Simple ASCII conversion
    } else if (cchText > 0) {
        // Guest text is UTF-16; host wchar_t is 4 bytes on Linux, so never index it directly.
        std::wstring wtext = guest::read_wstring(lpchText, (uint32_t)cchText);
        {
            // Convert wide character string to UTF-8
            for (size_t i = 0; i < wtext.size() && wtext[i]; i++) {
                wchar_t wc = wtext[i];
                if (wc <= 0x7F) {
                    text += (char)wc;
                } else if (wc <= 0x7FF) {
                    text += (char)(0xC0 | ((wc >> 6) & 0x1F));
                    text += (char)(0x80 | (wc & 0x3F));
                } else if (wc <= 0xFFFF) {
                    text += (char)(0xE0 | ((wc >> 12) & 0x0F));
                    text += (char)(0x80 | ((wc >> 6) & 0x3F));
                    text += (char)(0x80 | (wc & 0x3F));
                }
            }
        }
    }

    // Handle mnemonic prefixes unless DT_NOPREFIX (0x0800) is set.
    if (!(format & 0x0800)) {
        std::string processed;
        processed.reserve(text.size());
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '&') {
                if (i + 1 < text.size() && text[i + 1] == '&') {
                    processed += '&';
                    ++i; // skip second &
                }
                // else: mnemonic prefix — skip it
            } else {
                processed += text[i];
            }
        }
        text = std::move(processed);
    }
    
    // Read RECT from guest memory
    int32_t* rect = (int32_t*)guest::ptr((uintptr_t)lprc);
    if (!rect) return 0;
    
    int left = rect[0];
    int top = rect[1];
    int right = rect[2];
    int bottom = rect[3];
    
    if (left >= right || top >= bottom) return 0;
    
    int width = right - left;
    int height = bottom - top;
    
    // Resolve color
    uint32_t color = ResolveDCColor(it->second.textColor, it->second);
    uint8_t r = color & 0xFF;
    uint8_t g = (color >> 8) & 0xFF;
    uint8_t b = (color >> 16) & 0xFF;
    
    // Handle DT_CALCRECT (0x0400)
    if (format & 0x0400) {
        int textWidth = (int)text.length() * 8;
        int textHeight = 16;
        if ((format & 0x0010) && width > 0) { // DT_WORDBREAK
             int lines = (textWidth + width - 1) / width;
             if (lines < 1) lines = 1;
             textHeight = lines * 16;
        } else {
             rect[2] = left + textWidth;
        }
        rect[3] = top + textHeight;
        return textHeight;
    }
    
    // Determine alignment
    // int alignX = 0; // DT_LEFT default
    // if (format & 0x0002) alignX = 1; // DT_CENTER
    // if (format & 0x0004) alignX = 2; // DT_RIGHT
    
    int alignY = 0; // DT_TOP default
    if (format & 0x0004) alignY = 1; // DT_VCENTER (0x20 is DT_SINGLELINE)
    if (format & 0x0008) alignY = 2; // DT_BOTTOM

    // Logical -> device coordinates, as in MyDrawTextA.
    ApplyTransform(it->second.windowOrgX, it->second.windowOrgY, it->second.viewportOrgX, it->second.viewportOrgY, left, top);
    ApplyTransform(it->second.windowOrgX, it->second.windowOrgY, it->second.viewportOrgX, it->second.viewportOrgY, right, bottom);

    // Check if drawing to a DirectDraw surface
    if (it->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
        if (surface) {
            uint32_t pixelsAddr = surface->guestBufferAddr;
            if (pixelsAddr) {
                uint8_t* pixels = guest::ptr(pixelsAddr);
                if (pixels) {
                    LOG_INFO << "[GDI32] DrawTextA drawing to DDraw surface 0x" << std::hex << it->second.ddrawSurfaceAddr 
                             << " color=0x" << it->second.textColor << std::dec << std::endl;
                    
                    uint32_t resColor = ResolveDCColor(it->second.textColor, it->second);
                    uint8_t r = resColor & 0xFF;
                    uint8_t g = (resColor >> 8) & 0xFF;
                    uint8_t b = (resColor >> 16) & 0xFF;

                    int devX = left;
                    int devY = top;
                    
                    // Apply vertical alignment
                    if (alignY == 1) devY = top + (height - 16) / 2;
                    else if (alignY == 2) devY = bottom - 16;

                    // OPAQUE background: fill the full lprc rect with bkColor before drawing glyphs
                    if (it->second.bkMode == 2) { // OPAQUE
                        uint32_t bkCol = ResolveDCColor(it->second.bkColor, it->second);
                        uint8_t br = bkCol & 0xFF;
                        uint8_t bg_ = (bkCol >> 8) & 0xFF;
                        uint8_t bb = (bkCol >> 16) & 0xFF;
                        for (int ry = top; ry < bottom; ry++) {
                            for (int rx = left; rx < right; rx++) {
                                if (rx < 0 || rx >= (int)surface->width || ry < 0 || ry >= (int)surface->height) continue;
                                if (surface->bpp == 16) {
                                    uint16_t c16 = ((br >> 3) << 11) | ((bg_ >> 2) << 5) | (bb >> 3);
                                    *(uint16_t*)(pixels + (ry * surface->pitch + rx * 2)) = c16;
                                } else if (surface->bpp == 32) {
                                    uint8_t* p = pixels + (ry * surface->pitch + rx * 4);
                                    p[0] = bb; p[1] = bg_; p[2] = br; p[3] = 255;
                                } else if (surface->bpp == 8) {
                                    uint8_t idx = ResolveToNearestIndex(bkCol, surface->paletteAddr);
                                    pixels[ry * surface->pitch + rx] = idx;
                                }
                            }
                        }
                    }

                    for (size_t i = 0; i < text.length(); i++) {
                        uint8_t u_idx = (uint8_t)text[i];
                        const uint8_t* glyph = Font::g_font8x16[u_idx];
                        
                        // Check wrapping if DT_WORDBREAK
                        if ((format & 0x0010) && (devX + 8 > right)) {
                            devX = left;
                            devY += 16;
                            if (devY + 16 > bottom) break;
                        }
                        
                        for (int gy = 0; gy < 16; gy++) {
                            uint8_t row = glyph[gy];
                            for (int gx = 0; gx < 8; gx++) {
                                if (row & (0x80 >> gx)) {
                                    int px = devX + gx;
                                    int py = devY + gy;
                                    if (px >= 0 && px < (int)surface->width && py >= 0 && py < (int)surface->height) {
                                        if (surface->bpp == 16) {
                                            uint16_t c16 = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                                            *(uint16_t*)(pixels + (py * surface->pitch + px * 2)) = c16;
                                        } else if (surface->bpp == 32) {
                                            uint8_t* p = pixels + (py * surface->pitch + px * 4);
                                            p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
                                        } else if (surface->bpp == 8) {
                                            uint8_t index = ResolveToNearestIndex(resColor, surface->paletteAddr);
                                            pixels[py * surface->pitch + px] = index;
                                        }
                                    }
                                }
                            }
                        }
                        devX += 8;
                    }
                    surface->MarkDirty();
                    if (DDraw::ShouldPresentDirectDrawNow(false)) {
                        DDraw::RenderDirectDrawFrame();
                    }
                }
            }
        }
        int textWidth = (int)text.length() * 8;
        int textHeight = 16;
        if ((format & 0x0010) && width > 0) { // DT_WORDBREAK
             int lines = (textWidth + width - 1) / width;
             if (lines < 1) lines = 1;
             textHeight = lines * 16;
        }
        return textHeight;
    }
    
    // DT_WORDBREAK without DT_SINGLELINE wraps at the rectangle width (Delphi
    // word-wrapped TLabels); a plain line would run past the right edge.
    const bool wrapped = (format & 0x0010) && !(format & 0x0020);
    DrawFallbackText(it->second, left, top, wrapped ? width : 0, text, it->second.textColor);
    
    int textWidth = (int)text.length() * 8;
    int textHeight = 16;
    if ((format & 0x0010) && width > 0) { // DT_WORDBREAK
         int lines = (textWidth + width - 1) / width;
         if (lines < 1) lines = 1;
         textHeight = lines * 16;
    }
    return textHeight;
}

uint32_t GetNearestColor(void* hdc, uint32_t color) {
    LOG_INFO << "[GDI32] GetNearestColor(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", color=0x" << color << std::dec << ")" << std::endl;
    const uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it != s_deviceContexts.end() && IsMonoDC(dcHandle)) {
        if ((color >> 16) == 0x10FF)
            return (color & 0xFFFF) == 1 ? 0xFFFFFF : 0x000000;
        return NearestMonoColor(ResolveDCColor(color, it->second));
    }
    uint32_t dibIdx = 0, dibRgb = 0;
    if (it != s_deviceContexts.end() && DibColorToIndex(it->second.selectedBitmap, dcHandle, color, dibIdx, dibRgb))
        return dibRgb;
    return color; // We support 32-bit color, so exact match.
}

int ArcTo(void* hdc, int left, int top, int right, int bottom, int xRadial1, int yRadial1, int xRadial2, int yRadial2) {
    LOG_INFO << "[GDI32] ArcTo(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", rect=" << left << "," << top << "," << right << "," << bottom << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it != s_deviceContexts.end()) {
        it->second.currentX = xRadial2;
        it->second.currentY = yRadial2;
    }
    return 1;
}

int PolylineTo(void* hdc, const void* lppt, uint32_t cCount) {
    LOG_INFO << "[GDI32] PolylineTo(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", count=" << cCount << ")" << std::endl;
    if (!lppt || cCount == 0) return 0;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    uintptr_t p = (uintptr_t)lppt + (cCount - 1) * 8;
    it->second.currentX = (int32_t)guest::rd32(p);
    it->second.currentY = (int32_t)guest::rd32(p + 4);
    return 1;
}

int PolyDraw(void* hdc, const void* lppt, const uint8_t* lpbTypes, int cCount) {
    LOG_INFO << "[GDI32] PolyDraw(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", count=" << cCount << ")" << std::endl;
    if (!lppt || !lpbTypes || cCount <= 0) return 0;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    const uint8_t* types = guest::ptr((uintptr_t)lpbTypes);
    if (!types) return 0;

    // Validate types: PT_BEZIERTO (4) must occur in triples.
    for (int i = 0; i < cCount; ) {
        uint8_t t = types[i];
        uint8_t base = t & ~1u; // strip PT_CLOSEFIGURE (1)
        if (base == 6) { // PT_MOVETO
            if (t & 1u) return 0; // PT_CLOSEFIGURE not valid with PT_MOVETO
            ++i;
        } else if (base == 2) { // PT_LINETO
            ++i;
        } else if (base == 4) { // PT_BEZIERTO
            if (i + 2 >= cCount) return 0;
            uint8_t t1 = types[i + 1];
            uint8_t t2 = types[i + 2];
            if ((t & 1u) || (t1 != 4) || ((t2 & ~1u) != 4)) return 0;
            i += 3;
        } else {
            return 0;
        }
    }

    if (it->second.pathRecording) {
        for (int i = 0; i < cCount; ++i) {
            GdiPathPoint pt;
            pt.x = (int32_t)guest::rd32((uintptr_t)lppt + i * 8);
            pt.y = (int32_t)guest::rd32((uintptr_t)lppt + i * 8 + 4);
            pt.type = types[i];
            it->second.pathData.push_back(pt);
        }
    }

    uintptr_t p = (uintptr_t)lppt + (cCount - 1) * 8;
    it->second.currentX = (int32_t)guest::rd32(p);
    it->second.currentY = (int32_t)guest::rd32(p + 4);
    return 1;
}

int PolyBezierTo(void* hdc, const void* lppt, uint32_t cCount) {
    LOG_INFO << "[GDI32] PolyBezierTo(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", count=" << cCount << ")" << std::endl;
    if (!lppt || cCount == 0) return 0;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    uintptr_t p = (uintptr_t)lppt + (cCount - 1) * 8;
    it->second.currentX = (int32_t)guest::rd32(p);
    it->second.currentY = (int32_t)guest::rd32(p + 4);
    return 1;
}

int GetCurrentPositionEx(void* hdc, void* lpPoint) {
    LOG_INFO << "[GDI32] GetCurrentPositionEx(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle) && lpPoint) {
        auto& ctx = s_deviceContexts[dcHandle];
        guest::wr32((uintptr_t)lpPoint, ctx.currentX);
        guest::wr32((uintptr_t)lpPoint + 4, ctx.currentY);
        return 1;
    }
    return 0;
}

int SetPixelV(void* hdc, int x, int y, uint32_t crColor) {
    // SetPixelV is SetPixel without returning the old color
    uint32_t prev = SetPixel(hdc, x, y, crColor);
    return (prev != 0xFFFFFFFF) ? 1 : 0;
}

int PolyPolygon(void* hdc, const void* lpPoints, const int* lpPolyCounts, int nCount) {
    LOG_INFO << "[GDI32] PolyPolygon(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", count=" << nCount << ")" << std::endl;
    if (!lpPoints || !lpPolyCounts || nCount <= 0) return 0;
    uintptr_t p = (uintptr_t)lpPoints;
    for (int i = 0; i < nCount; i++) {
        int nPoints = (int)guest::rd32((uintptr_t)(lpPolyCounts + i));
        if (nPoints >= 2) {
            Polygon(hdc, (const void*)p, nPoints);
        }
        p += nPoints * 8;
    }
    return nCount;
}

int AngleArc(void* hdc, int x, int y, uint32_t r, float startAngle, float sweepAngle) {
    LOG_INFO << "[GDI32] AngleArc(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", center=" << x << "," << y << " r=" << r
             << ", start=" << startAngle << " sweep=" << sweepAngle << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (r == 0) return 0;

    int savedX = it->second.currentX;
    int savedY = it->second.currentY;

    const float PI = 3.14159265358979323846f;
    float startRad = startAngle * PI / 180.0f;
    float sweepRad = sweepAngle * PI / 180.0f;

    // Start point of the arc
    int sx = (int)(x + r * cosf(startRad) + 0.5f);
    int sy = (int)(y - r * sinf(startRad) + 0.5f);

    // Draw line from current position to arc start
    LineTo(hdc, sx, sy);

    // Draw the arc
    const int STEPS = std::max(1, (int)(std::abs(sweepAngle) / 5.0f)); // ~5 degrees per step
    float step = sweepRad / STEPS;
    for (int i = 1; i <= STEPS; i++) {
        float a = startRad + step * i;
        int Px = (int)(x + r * cosf(a) + 0.5f);
        int Py = (int)(y - r * sinf(a) + 0.5f);
        LineTo(hdc, Px, Py);
    }

    // Current position is at arc endpoint (already set by last LineTo)
    return 1;
}

int DrawEscape(void* hdc, int iEscape, int cjIn, const char* lpIn, void* lpOut) { return 0; }

int Polygon(void* hdc, const void* lpPoints, int nCount) {
    LOG_INFO << "[GDI32] Polygon(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", count=" << nCount << ")" << std::endl;
    if (!lpPoints || nCount < 2) return 0;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    int savedX = it->second.currentX;
    int savedY = it->second.currentY;

    uintptr_t p = (uintptr_t)lpPoints;

    // Interior: even-odd scanline fill with the selected brush (PATCOPY spans),
    // sampled at pixel centres. The outline below is drawn on top with the pen.
    if (nCount >= 3) {
        std::vector<std::pair<int, int>> pts((size_t)nCount);
        int minY = INT_MAX, maxY = INT_MIN;
        for (int i = 0; i < nCount; i++) {
            pts[i].first  = (int32_t)guest::rd32(p + i * 8);
            pts[i].second = (int32_t)guest::rd32(p + i * 8 + 4);
            minY = std::min(minY, pts[i].second);
            maxY = std::max(maxY, pts[i].second);
        }
        std::vector<int> xs;
        for (int y = minY; y < maxY; y++) {
            xs.clear();
            const double sy = y + 0.5;
            for (int i = 0; i < nCount; i++) {
                const auto& a = pts[i];
                const auto& b = pts[(i + 1) % nCount];
                if (a.second == b.second) continue;
                const double y0 = std::min(a.second, b.second), y1 = std::max(a.second, b.second);
                if (sy < y0 || sy >= y1) continue;
                const double t = (sy - a.second) / (double)(b.second - a.second);
                xs.push_back((int)std::ceil(a.first + t * (b.first - a.first) - 0.5));
            }
            std::sort(xs.begin(), xs.end());
            for (size_t k = 0; k + 1 < xs.size(); k += 2) {
                if (xs[k + 1] > xs[k]) PatBlt(hdc, xs[k], y, xs[k + 1] - xs[k], 1, 0x00F00021);
            }
        }
    }

    int32_t px = (int32_t)guest::rd32(p);
    int32_t py = (int32_t)guest::rd32(p + 4);
    MoveToEx(hdc, px, py, nullptr);
    for (int i = 1; i < nCount; i++) {
        px = (int32_t)guest::rd32(p + i * 8);
        py = (int32_t)guest::rd32(p + i * 8 + 4);
        LineTo(hdc, px, py);
    }
    // Close the polygon: line back to first point
    px = (int32_t)guest::rd32(p);
    py = (int32_t)guest::rd32(p + 4);
    LineTo(hdc, px, py);

    it->second.currentX = savedX;
    it->second.currentY = savedY;
    return 1;
}

int Ellipse(void* hdc, int left, int top, int right, int bottom) {
    LOG_INFO << "[GDI32] Ellipse(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", " << left << "," << top << "," << right << "," << bottom << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    if (it->second.pathRecording) {
        int l = left, t = top, r = right, b = bottom;
        TransformLPtoDP(it->second, l, t);
        TransformLPtoDP(it->second, r, b);
        if (l > r) std::swap(l, r);
        if (t > b) std::swap(t, b);
        if (it->second.graphicsMode != 2 && (l == r || t == b)) return 1;
        int adj = (it->second.graphicsMode == 2) ? 0 : -1;
        r += adj; b += adj;
        int icx = (int)std::lround((l + r) * 0.5f);
        int icy = (int)std::lround((t + b) * 0.5f);
        int kx = (int)std::lround((r - l) * 0.5f * 0.55228475f);
        int ky = (int)std::lround((b - t) * 0.5f * 0.55228475f);
        auto& pd = it->second.pathData;
        pd.push_back({r, icy, 6});
        if (it->second.arcDirection == 2) {
            pd.push_back({r, icy + ky, 4}); pd.push_back({icx + kx, b, 4}); pd.push_back({icx, b, 4});
            pd.push_back({icx - kx, b, 4}); pd.push_back({l, icy + ky, 4}); pd.push_back({l, icy, 4});
            pd.push_back({l, icy - ky, 4}); pd.push_back({icx - kx, t, 4}); pd.push_back({icx, t, 4});
            pd.push_back({icx + kx, t, 4}); pd.push_back({r, icy - ky, 4}); pd.push_back({r, icy, 5});
        } else {
            pd.push_back({r, icy - ky, 4}); pd.push_back({icx + kx, t, 4}); pd.push_back({icx, t, 4});
            pd.push_back({icx - kx, t, 4}); pd.push_back({l, icy - ky, 4}); pd.push_back({l, icy, 4});
            pd.push_back({l, icy + ky, 4}); pd.push_back({icx - kx, b, 4}); pd.push_back({icx, b, 4});
            pd.push_back({icx + kx, b, 4}); pd.push_back({r, icy + ky, 4}); pd.push_back({r, icy, 5});
        }
        return 1;
    }

    // Normalize
    if (left > right)  std::swap(left, right);
    if (top > bottom)  std::swap(top, bottom);

    int savedX = it->second.currentX;
    int savedY = it->second.currentY;

    float adj = (it->second.graphicsMode == 2) ? 0.0f : -1.0f;
    float cx = (left + right + adj) * 0.5f;
    float cy = (top + bottom + adj) * 0.5f;
    float rx = (right - left + adj) * 0.5f;
    float ry = (bottom - top + adj) * 0.5f;

    if (rx <= 0.0f || ry <= 0.0f) {
        // Degenerate: draw nothing (or could draw a line/point)
        it->second.currentX = savedX;
        it->second.currentY = savedY;
        return 1;
    }

    const int STEPS = 72;
    const float PI = 3.14159265358979323846f;

    // Move to first point (rightmost)
    MoveToEx(hdc, (int)(cx + rx + 0.5f), (int)(cy + 0.5f), nullptr);
    for (int i = 1; i <= STEPS; i++) {
        float angle = 2.0f * PI * i / STEPS;
        int ex = (int)(cx + rx * cosf(angle) + 0.5f);
        int ey = (int)(cy + ry * sinf(angle) + 0.5f);
        LineTo(hdc, ex, ey);
    }

    it->second.currentX = savedX;
    it->second.currentY = savedY;
    return 1;
}

int RoundRect(void* hdc, int left, int top, int right, int bottom, int width, int height) {
    LOG_INFO << "[GDI32] RoundRect(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", " << left << "," << top << "," << right << "," << bottom
             << ", corner=" << width << "x" << height << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    if (it->second.pathRecording) {
        int l = left, t = top, r = right, b = bottom;
        TransformLPtoDP(it->second, l, t);
        TransformLPtoDP(it->second, r, b);
        if (l > r) std::swap(l, r);
        if (t > b) std::swap(t, b);
        if (it->second.graphicsMode != 2 && (l == r || t == b)) return 1;
        int adj = (it->second.graphicsMode == 2) ? 0 : -1;
        r += adj; b += adj;
        int wDev = std::abs(width * it->second.viewportExtX / (it->second.windowExtX ? it->second.windowExtX : 1));
        int hDev = std::abs(height * it->second.viewportExtY / (it->second.windowExtY ? it->second.windowExtY : 1));
        int rx = std::min(wDev / 2, (r - l) / 2);
        int ry = std::min(hDev / 2, (b - t) / 2);
        auto& pd = it->second.pathData;
        if (rx <= 0 || ry <= 0) {
            if (it->second.arcDirection == 2) {
                pd.push_back({r, b, 6}); pd.push_back({l, b, 2}); pd.push_back({l, t, 2}); pd.push_back({r, t, 3});
            } else {
                pd.push_back({r, t, 6}); pd.push_back({l, t, 2}); pd.push_back({l, b, 2}); pd.push_back({r, b, 3});
            }
            return 1;
        }
        int kx = (int)std::lround(rx * (1.0f - 0.55228475f));
        int ky = (int)std::lround(ry * (1.0f - 0.55228475f));
        if (it->second.arcDirection == 2) {
            pd.push_back({r, b - ry, 6});
            pd.push_back({r, b - ky, 4}); pd.push_back({r - kx, b, 4}); pd.push_back({r - rx, b, 4});
            pd.push_back({l + rx, b, 2});
            pd.push_back({l + kx, b, 4}); pd.push_back({l, b - ky, 4}); pd.push_back({l, b - ry, 4});
            pd.push_back({l, t + ry, 2});
            pd.push_back({l, t + ky, 4}); pd.push_back({l + kx, t, 4}); pd.push_back({l + rx, t, 4});
            pd.push_back({r - rx, t, 2});
            pd.push_back({r - kx, t, 4}); pd.push_back({r, t + ky, 4}); pd.push_back({r, t + ry, 5});
        } else {
            pd.push_back({r, t + ry, 6});
            pd.push_back({r, t + ky, 4}); pd.push_back({r - kx, t, 4}); pd.push_back({r - rx, t, 4});
            pd.push_back({l + rx, t, 2});
            pd.push_back({l + kx, t, 4}); pd.push_back({l, t + ky, 4}); pd.push_back({l, t + ry, 4});
            pd.push_back({l, b - ry, 2});
            pd.push_back({l, b - ky, 4}); pd.push_back({l + kx, b, 4}); pd.push_back({l + rx, b, 4});
            pd.push_back({r - rx, b, 2});
            pd.push_back({r - kx, b, 4}); pd.push_back({r, b - ky, 4}); pd.push_back({r, b - ry, 5});
        }
        return 1;
    }

    if (left > right)  std::swap(left, right);
    if (top > bottom)  std::swap(top, bottom);

    int savedX = it->second.currentX;
    int savedY = it->second.currentY;

    int r = (it->second.graphicsMode == 2) ? right : right - 1;
    int b = (it->second.graphicsMode == 2) ? bottom : bottom - 1;
    if (r < left || b < top) {
        it->second.currentX = savedX;
        it->second.currentY = savedY;
        return 1;
    }

    // Clamp corner dimensions (negative width/height use absolute value)
    width = std::abs(width);
    height = std::abs(height);
    int rx = std::min(width / 2, (r - left) / 2);
    int ry = std::min(height / 2, (b - top) / 2);

    if (rx <= 0 || ry <= 0) {
        // Degenerate: draw regular rectangle
        MoveToEx(hdc, left, top, nullptr);
        LineTo(hdc, r, top);
        LineTo(hdc, r, b);
        LineTo(hdc, left, b);
        LineTo(hdc, left, top);
        it->second.currentX = savedX;
        it->second.currentY = savedY;
        return 1;
    }

    const int ARC_STEPS = 18; // per quarter-ellipse
    const float PI = 3.14159265358979323846f;

    // Top edge: draw from (left+rx, top) to (r-rx, top)
    MoveToEx(hdc, left + rx, top, nullptr);
    LineTo(hdc, r - rx, top);

    // Top-right corner: pi/2 down to 0
    int cx = r - rx, cy = top + ry;
    for (int i = 1; i <= ARC_STEPS; i++) {
        float a = (PI / 2.0f) * (1.0f - (float)i / ARC_STEPS);
        LineTo(hdc, (int)(cx + rx * cosf(a) + 0.5f), (int)(cy - ry * sinf(a) + 0.5f));
    }

    // Right edge: (r, top+ry) down to (r, b-ry)
    LineTo(hdc, r, b - ry);

    // Bottom-right corner: 0 down to -pi/2
    cx = r - rx; cy = b - ry;
    for (int i = 1; i <= ARC_STEPS; i++) {
        float a = -(PI / 2.0f) * ((float)i / ARC_STEPS);
        LineTo(hdc, (int)(cx + rx * cosf(a) + 0.5f), (int)(cy - ry * sinf(a) + 0.5f));
    }

    // Bottom edge: (r-rx, b) to (left+rx, b)
    LineTo(hdc, left + rx, b);

    // Bottom-left corner: -pi/2 down to -pi
    cx = left + rx; cy = b - ry;
    for (int i = 1; i <= ARC_STEPS; i++) {
        float a = -(PI / 2.0f) - (PI / 2.0f) * ((float)i / ARC_STEPS);
        LineTo(hdc, (int)(cx + rx * cosf(a) + 0.5f), (int)(cy - ry * sinf(a) + 0.5f));
    }

    // Left edge: (left, b-ry) up to (left, top+ry)
    LineTo(hdc, left, top + ry);

    // Top-left corner: pi down to pi/2
    cx = left + rx; cy = top + ry;
    for (int i = 1; i <= ARC_STEPS; i++) {
        float a = PI - (PI / 2.0f) * ((float)i / ARC_STEPS);
        LineTo(hdc, (int)(cx + rx * cosf(a) + 0.5f), (int)(cy - ry * sinf(a) + 0.5f));
    }

    // Close back to start
    LineTo(hdc, left + rx, top);

    it->second.currentX = savedX;
    it->second.currentY = savedY;
    return 1;
}

int PolyBezier(void* hdc, const void* lppt, uint32_t cPoints) {
    LOG_INFO << "[GDI32] PolyBezier(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", count=" << cPoints << ")" << std::endl;
    if (!lppt || cPoints < 4) return 0;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    // Path recording: store PT_BEZIERTOs (3 per curve, after initial PT_MOVETO)
    if (it->second.pathRecording) {
        uintptr_t p = (uintptr_t)lppt;
        // First point of first curve is PT_MOVETO
        GdiPathPoint pt0;
        pt0.x = (int32_t)guest::rd32(p);
        pt0.y = (int32_t)guest::rd32(p + 4);
        pt0.type = 6; // PT_MOVETO
        it->second.pathData.push_back(pt0);
        // Remaining points are PT_BEZIERTO (3 per curve)
        for (uint32_t i = 1; i < cPoints; i++) {
            GdiPathPoint pt;
            pt.x = (int32_t)guest::rd32(p + i * 8);
            pt.y = (int32_t)guest::rd32(p + i * 8 + 4);
            pt.type = 4; // PT_BEZIERTO
            it->second.pathData.push_back(pt);
        }
        it->second.currentX = (int32_t)guest::rd32(p + (cPoints - 1) * 8);
        it->second.currentY = (int32_t)guest::rd32(p + (cPoints - 1) * 8 + 4);
        return 1;
    }

    int savedX = it->second.currentX;
    int savedY = it->second.currentY;

    // Batch-read all points from guest memory
    int numCurves = (cPoints - 1) / 3;
    int32_t* pts = (int32_t*)guest::ptr((uintptr_t)lppt);
    if (!pts) return 0;

    for (int c = 0; c < numCurves; c++) {
        int idx = c * 3;
        int32_t p0x = pts[(idx + 0) * 2];
        int32_t p0y = pts[(idx + 0) * 2 + 1];
        int32_t p1x = pts[(idx + 1) * 2];
        int32_t p1y = pts[(idx + 1) * 2 + 1];
        int32_t p2x = pts[(idx + 2) * 2];
        int32_t p2y = pts[(idx + 2) * 2 + 1];
        int32_t p3x = pts[(idx + 3) * 2];
        int32_t p3y = pts[(idx + 3) * 2 + 1];

        // Adaptive subdivision: approximate bezier arc length via control polygon
        float chordLen = sqrtf((float)(p3x-p0x)*(p3x-p0x) + (float)(p3y-p0y)*(p3y-p0y));
        float ctrlDist = sqrtf((float)(p1x-p0x)*(p1x-p0x) + (float)(p1y-p0y)*(p1y-p0y))
                       + sqrtf((float)(p2x-p1x)*(p2x-p1x) + (float)(p2y-p1y)*(p2y-p1y))
                       + sqrtf((float)(p3x-p2x)*(p3x-p2x) + (float)(p3y-p2y)*(p3y-p2y));
        float estLen = (chordLen + ctrlDist) * 0.5f;
        int subdiv = (int)(estLen * 0.125f);  // ~8px per segment
        if (subdiv < 3) subdiv = 3;
        if (subdiv > 24) subdiv = 24;

        MoveToEx(hdc, p0x, p0y, nullptr);
        for (int i = 1; i <= subdiv; i++) {
            float t = (float)i / subdiv;
            float u = 1.0f - t;
            float tt = t * t, uu = u * u;
            float bx = uu*u * p0x + 3*uu*t * p1x + 3*u*tt * p2x + tt*t * p3x;
            float by = uu*u * p0y + 3*uu*t * p1y + 3*u*tt * p2y + tt*t * p3y;
            LineTo(hdc, (int)(bx + 0.5f), (int)(by + 0.5f));
        }
    }

    it->second.currentX = savedX;
    it->second.currentY = savedY;
    MarkPrimarySurfaceDirty();
    return 1;
}

int Polyline(void* hdc, const void* lppt, int cPoints) {
    LOG_INFO << "[GDI32] Polyline(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", count=" << cPoints << ")" << std::endl;
    if (!lppt || cPoints < 2) return 0;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    // Path recording: store PT_MOVETO + PT_LINETOs
    if (it->second.pathRecording) {
        uintptr_t p = (uintptr_t)lppt;
        for (int i = 0; i < cPoints; i++) {
            GdiPathPoint pt;
            pt.x = (int32_t)guest::rd32(p + i * 8);
            pt.y = (int32_t)guest::rd32(p + i * 8 + 4);
            pt.type = (i == 0) ? 6 : 2; // PT_MOVETO for first, PT_LINETO for rest
            it->second.pathData.push_back(pt);
        }
        // Update current pos to last point
        it->second.currentX = (int32_t)guest::rd32(p + (cPoints - 1) * 8);
        it->second.currentY = (int32_t)guest::rd32(p + (cPoints - 1) * 8 + 4);
        return 1;
    }

    // Save current position (Polyline doesn't change it)
    int savedX = it->second.currentX;
    int savedY = it->second.currentY;

    uintptr_t p = (uintptr_t)lppt;
    {
        std::vector<std::pair<int32_t, int32_t>> line((size_t)cPoints);
        for (int i = 0; i < cPoints; i++)
            line[(size_t)i] = {(int32_t)guest::rd32(p + i * 8), (int32_t)guest::rd32(p + i * 8 + 4)};
        if (DrawWidePenLines(dcHandle, {line}, false)) return 1;
    }

    // Read first point and move there
    int32_t px = (int32_t)guest::rd32(p);
    int32_t py = (int32_t)guest::rd32(p + 4);
    MoveToEx(hdc, px, py, nullptr);

    // Draw lines to remaining points
    for (int i = 1; i < cPoints; i++) {
        px = (int32_t)guest::rd32(p + i * 8);
        py = (int32_t)guest::rd32(p + i * 8 + 4);
        LineTo(hdc, px, py);
    }

    // Restore position
    it->second.currentX = savedX;
    it->second.currentY = savedY;
    return 1;
}

int PolyPolyline(void* hdc, const void* lpPoints, const int* lpPolyCounts, int nCount) {
    LOG_INFO << "[GDI32] PolyPolyline(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", count=" << nCount << ")" << std::endl;
    if (!lpPoints || !lpPolyCounts || nCount <= 0) return 0;
    uintptr_t p = (uintptr_t)lpPoints;
    {
        // A wide pen strokes every polyline into one outline.
        std::vector<std::vector<std::pair<int32_t, int32_t>>> lines;
        uintptr_t q = p;
        for (int i = 0; i < nCount; i++) {
            const int nPoints = (int)guest::rd32((uintptr_t)(lpPolyCounts + i));
            if (nPoints >= 2) {
                std::vector<std::pair<int32_t, int32_t>> line((size_t)nPoints);
                for (int k = 0; k < nPoints; k++)
                    line[(size_t)k] = {(int32_t)guest::rd32(q + k * 8), (int32_t)guest::rd32(q + k * 8 + 4)};
                lines.push_back(std::move(line));
            }
            q += (uintptr_t)nPoints * 8;
        }
        if (DrawWidePenLines((uint32_t)(uintptr_t)hdc, lines, false)) return 1;
    }
    for (int i = 0; i < nCount; i++) {
        int nPoints = (int)guest::rd32((uintptr_t)(lpPolyCounts + i));
        if (nPoints < 2) { p += nPoints * 8; continue; }
        Polyline(hdc, (const void*)p, nPoints);
        p += nPoints * 8;
    }
    return 1;
}

int PolyTextOutA(void* hdc, const void* pptxt, int cStrings) {
    LOG_INFO << "[GDI32] PolyTextOutA(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", strings=" << cStrings << ")" << std::endl;
    if (!pptxt || cStrings <= 0) return 0;
    // POLYTEXTA: { int x; int y; UINT n; LPCSTR lpstr; UINT uiFlags; RECT rcl; int* pdx; }
    // sizeof(POLYTEXTA) = 4+4+4+4+4+16+4 = 40 bytes
    uintptr_t p = (uintptr_t)pptxt;
    for (int i = 0; i < cStrings; i++) {
        int32_t tx     = (int32_t)guest::rd32(p);
        int32_t ty     = (int32_t)guest::rd32(p + 4);
        uint32_t n     = guest::rd32(p + 8);
        uint32_t strAddr = guest::rd32(p + 12);
        // uiFlags at +16, rcl at +20 (16 bytes), pdx at +36. Each entry is an ExtTextOut.
        const uint32_t flags = guest::rd32(p + 16), pdx = guest::rd32(p + 36);
        if (strAddr || (flags & 0x0002))
            ExtTextOutA(hdc, tx, ty, flags, (const void*)(uintptr_t)(p + 20), (const char*)(uintptr_t)strAddr, n,
                          (const void*)(uintptr_t)pdx); // guest addresses
        p += 40;
    }
    return 1;
}

int PolyTextOutW(void* hdc, const void* pptxt, int cStrings) {
    LOG_INFO << "[GDI32] PolyTextOutW(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", strings=" << cStrings << ")" << std::endl;
    if (!pptxt || cStrings <= 0) return 0;
    // POLYTEXTW: { int x; int y; UINT n; LPCWSTR lpstr; UINT uiFlags; RECT rcl; int* pdx; }
    // sizeof(POLYTEXTW) = 40 bytes
    uintptr_t p = (uintptr_t)pptxt;
    for (int i = 0; i < cStrings; i++) {
        int32_t tx     = (int32_t)guest::rd32(p);
        int32_t ty     = (int32_t)guest::rd32(p + 4);
        uint32_t n     = guest::rd32(p + 8);
        uint32_t strAddr = guest::rd32(p + 12);
        const uint32_t flags = guest::rd32(p + 16), pdx = guest::rd32(p + 36);
        if (strAddr || (flags & 0x0002))
            ExtTextOutW(hdc, tx, ty, flags, (const void*)(uintptr_t)(p + 20), (const wchar_t*)(uintptr_t)strAddr, n,
                          (const int*)(uintptr_t)pdx); // guest addresses
        p += 40;
    }
    return 1;
}

int Arc(void* hdc, int left, int top, int right, int bottom, int xr1, int yr1, int xr2, int yr2) {
    LOG_INFO << "[GDI32] Arc(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    if (left > right)  std::swap(left, right);
    if (top > bottom)  std::swap(top, bottom);

    int savedX = it->second.currentX;
    int savedY = it->second.currentY;

    float adj = (it->second.graphicsMode == 2) ? 0.0f : -1.0f;
    float cx = (left + right + adj) * 0.5f;
    float cy = (top + bottom + adj) * 0.5f;
    float rx = (right - left + adj) * 0.5f;
    float ry = (bottom - top + adj) * 0.5f;

    if (rx <= 0.0f || ry <= 0.0f) {
        it->second.currentX = savedX;
        it->second.currentY = savedY;
        return 1;
    }

    float startAngle = atan2f(-(yr1 - cy) / ry, (xr1 - cx) / rx);
    float endAngle   = atan2f(-(yr2 - cy) / ry, (xr2 - cx) / rx);

    // Arc direction depends on DC state (SetArcDirection), default is counterclockwise (AD_COUNTERCLOCKWISE=1)
    const float PI = 3.14159265358979323846f;
    bool ccw = (it->second.arcDirection != 2);
    float sweep = endAngle - startAngle;
    if (!ccw) sweep = -sweep;
    if (sweep <= 0.0f) sweep += 2.0f * PI;

    int steps = std::max(72, (int)(sweep * std::max(rx, ry) * 1.5f));
    float a = startAngle;
    float step = sweep / steps;
    if (!ccw) step = -step;

    MoveToEx(hdc, (int)(cx + rx * cosf(a) + 0.5f), (int)(cy - ry * sinf(a) + 0.5f), nullptr);
    for (int i = 1; i <= steps; i++) {
        a = startAngle + step * i;
        LineTo(hdc, (int)(cx + rx * cosf(a) + 0.5f), (int)(cy - ry * sinf(a) + 0.5f));
    }

    it->second.currentX = savedX;
    it->second.currentY = savedY;
    return 1;
}

int Pie(void* hdc, int left, int top, int right, int bottom, int xr1, int yr1, int xr2, int yr2) {
    // Pie = arc + lines from endpoints to center
    int result = Arc(hdc, left, top, right, bottom, xr1, yr1, xr2, yr2);
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it != s_deviceContexts.end()) {
        int cx = (left + right) / 2;
        int cy = (top + bottom) / 2;
        int savedX = it->second.currentX;
        int savedY = it->second.currentY;
        MoveToEx(hdc, cx, cy, nullptr);
        LineTo(hdc, xr1, yr1);
        MoveToEx(hdc, cx, cy, nullptr);
        LineTo(hdc, xr2, yr2);
        it->second.currentX = savedX;
        it->second.currentY = savedY;
    }
    return result;
}

int Chord(void* hdc, int left, int top, int right, int bottom, int xr1, int yr1, int xr2, int yr2) {
    // Chord = arc + line between endpoints
    int result = Arc(hdc, left, top, right, bottom, xr1, yr1, xr2, yr2);
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it != s_deviceContexts.end()) {
        int savedX = it->second.currentX;
        int savedY = it->second.currentY;
        MoveToEx(hdc, xr1, yr1, nullptr);
        LineTo(hdc, xr2, yr2);
        it->second.currentX = savedX;
        it->second.currentY = savedY;
    }
    return result;
}

int PlgBlt(void* hdc, const void* lpPoint, void* hdcSrc, int xSrc, int ySrc, int cx, int cy, void* hbmMask, int xMask, int yMask) {
    LOG_INFO << "[GDI32] PlgBlt(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", src=" << xSrc << "," << ySrc << " " << cx << "x" << cy << ")" << std::endl;

    if (!lpPoint || cx <= 0 || cy <= 0) return 0;

    uint32_t dstDC = (uint32_t)(uintptr_t)hdc;
    uint32_t srcDC = (uint32_t)(uintptr_t)hdcSrc;
    auto dstIt = s_deviceContexts.find(dstDC);
    auto srcIt = s_deviceContexts.find(srcDC);
    if (dstIt == s_deviceContexts.end() || srcIt == s_deviceContexts.end()) return 0;

    // Read 3 destination points from guest memory: [A, B, C]
    uintptr_t pp = (uintptr_t)lpPoint;
    int Ax = (int32_t)guest::rd32(pp);
    int Ay = (int32_t)guest::rd32(pp + 4);
    int Bx = (int32_t)guest::rd32(pp + 8);
    int By = (int32_t)guest::rd32(pp + 12);
    int Cx = (int32_t)guest::rd32(pp + 16);
    int Cy = (int32_t)guest::rd32(pp + 20);

    // D = B + C - A  (computed 4th corner of parallelogram)
    int Dx = Bx + Cx - Ax;
    int Dy = By + Cy - Ay;

    // Get source bitmap
    uint32_t bmpHandle = srcIt->second.selectedBitmap;
    auto bmpIt = s_bitmaps.find(bmpHandle);
    if (bmpIt == s_bitmaps.end()) return 0;
    GdiBitmap& srcBmp = bmpIt->second;
    int srcPitch = (int)srcBmp.DibPitch();

    // Source pixel reader
    auto readSrc = [&](int sx, int sy, uint8_t& r, uint8_t& g, uint8_t& b) -> bool {
        if (sx < 0 || sx >= srcBmp.width || sy < 0 || sy >= srcBmp.height) return false;
        uint32_t yc = srcBmp.topDown ? sy : (srcBmp.height - 1 - sy);
        const uint8_t* row = guest::ptr(srcBmp.guestBitsAddr + yc * srcPitch);
        if (!row) return false;
        if (srcBmp.bpp == 32) { const uint8_t* p = row + sx * 4; b = p[0]; g = p[1]; r = p[2]; }
        else if (srcBmp.bpp == 24) { const uint8_t* p = row + sx * 3; b = p[0]; g = p[1]; r = p[2]; }
        else if (srcBmp.bpp == 16) { uint16_t c16 = *(uint16_t*)(row + sx * 2); r = (c16 >> 10) << 3; g = ((c16 >> 5) & 0x1F) << 3; b = (c16 & 0x1F) << 3; }
        else return false;
        return true;
    };

    // Destination: DDraw surface
    if (dstIt->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(dstIt->second.ddrawSurfaceAddr);
        if (!surface) return 0;
        uint8_t* dstPixels = guest::ptr(surface->guestBufferAddr);
        if (!dstPixels) return 0;

        // Bounding box of destination parallelogram
        int bminX = std::min({Ax, Bx, Cx, Dx});
        int bmaxX = std::max({Ax, Bx, Cx, Dx});
        int bminY = std::min({Ay, By, Cy, Dy});
        int bmaxY = std::max({Ay, By, Cy, Dy});

        // Edge functions for point-in-parallelogram test
        // Using cross products: sign of (AB x AP), (BC x BP), (CD x CP), (DA x DP)
        auto cross = [](int ax, int ay, int bx, int by, int px, int py) -> int {
            return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
        };

        // UV vectors for source mapping: A=origin, AB=u-axis, AC=v-axis
        int ABx = Bx - Ax, ABy = By - Ay;
        int ACx = Cx - Ax, ACy = Cy - Ay;
        // Compute determinant for inverse: abx*acy - aby*acx
        int det = ABx * ACy - ABy * ACx;
        if (det == 0) return 0;

        float invDet = 1.0f / det;

        for (int py = bminY; py <= bmaxY; py++) {
            if (py < 0 || py >= (int)surface->height) continue;
            for (int px = bminX; px <= bmaxX; px++) {
                if (px < 0 || px >= (int)surface->width) continue;

                // Point in parallelogram: all 4 cross products must have same sign
                int c1 = cross(Ax, Ay, Bx, By, px, py);
                int c2 = cross(Bx, By, Dx, Dy, px, py);
                int c3 = cross(Dx, Dy, Cx, Cy, px, py);
                int c4 = cross(Cx, Cy, Ax, Ay, px, py);
                if (!((c1 >= 0 && c2 >= 0 && c3 >= 0 && c4 >= 0) ||
                      (c1 <= 0 && c2 <= 0 && c3 <= 0 && c4 <= 0)))
                    continue;

                // Compute barycentric (u, v) coordinates
                int dx = px - Ax, dy = py - Ay;
                float u = (dx * ACy - dy * ACx) * invDet;
                float v = (ABx * dy - ABy * dx) * invDet;
                if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) continue;

                // Map to source
                int sx = xSrc + (int)(u * cx + 0.5f);
                int sy = ySrc + (int)(v * cy + 0.5f);

                uint8_t r, g, b;
                if (!readSrc(sx, sy, r, g, b)) continue;

                if (surface->bpp == 32) {
                    uint8_t* p = dstPixels + py * surface->pitch + px * 4;
                    p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
                } else if (surface->bpp == 24) {
                    uint8_t* p = dstPixels + py * surface->pitch + px * 3;
                    p[0] = b; p[1] = g; p[2] = r;
                } else if (surface->bpp == 16) {
                    uint16_t c16 = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                    *(uint16_t*)(dstPixels + py * surface->pitch + px * 2) = c16;
                }
            }
        }
        surface->MarkDirty();
        MarkPrimarySurfaceDirty();
        if (DDraw::ShouldPresentDirectDrawNow(false)) {
            DDraw::RenderDirectDrawFrame();
        }
        return 1;
    }

    return 0;
}

int MaskBlt(void* hdc, int x, int y, int cx, int cy, void* hdcSrc, int xSrc, int ySrc, void* hbmMask, int xMask, int yMask, uint32_t rop) { return 0; }

int FloodFill(void* hdc, int x, int y, uint32_t crColor) {
    return ExtFloodFill(hdc, x, y, crColor, 0 /*FLOODFILLBORDER*/);
}

int ExtFloodFill(void* hdc, int x, int y, uint32_t crColor, uint32_t fuFillType) {
    LOG_INFO << "[GDI32] ExtFloodFill(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", (" << x << "," << y << "), color=0x" << std::hex << crColor << std::dec
             << ", type=" << fuFillType << ")" << std::endl;

    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    // Memory DC with a selected bitmap: fill with the DC's current brush.
    if (it->second.ddrawSurfaceAddr == 0 && it->second.selectedBitmap != 0) {
        auto bmpIt = s_bitmaps.find(it->second.selectedBitmap);
        if (bmpIt == s_bitmaps.end()) return 0;
        GdiBitmap& bmp = bmpIt->second;
        if (fuFillType > 1) return 0;
        const int bw = bmp.width, bh = bmp.height;
        TransformLPtoDP(it->second, x, y);
        if (x < 0 || x >= bw || y < 0 || y >= bh || !BitBltPointVisible(it->second, x, y)) return 0;
        const bool indexedDib = bmp.guestBitsAddr != 0 && bmp.bpp <= 8;
        const int pitch = bmp.guestBitsAddr ? (int)bmp.DibPitch() : bw * (bmp.bpp / 8);
        auto rowPtr = [&](int py) -> uint8_t* {
            if (bmp.guestBitsAddr) {
                const int row = bmp.topDown ? py : bh - 1 - py;
                return guest::ptr(bmp.guestBitsAddr + row * pitch);
            }
            return bmp.pixels.empty() ? nullptr : bmp.pixels.data() + (size_t)py * pitch;
        };
        // Compare in the target's native pixel format, including unused bits.
        auto getPx = [&](const uint8_t* row, int px) -> uint32_t {
            if (indexedDib) return GetIndexedPixel(row, px, bmp.bpp);
            if (bmp.bpp == 32) return *(const uint32_t*)(row + px * 4);
            if (bmp.bpp == 24) return row[px*3] | (row[px*3+1] << 8) | (row[px*3+2] << 16);
            if (bmp.bpp == 16) return *(const uint16_t*)(row + px * 2);
            return row[px]; // 8bpp host DDB
        };
        auto colorPixel = [&](uint32_t color, bool foreground) -> uint32_t {
            uint32_t idx = 0, rgb = 0;
            if (indexedDib) {
                if (foreground && DibFgIndex(bmp.handle, dcHandle, color, idx)) return idx;
                if (DibColorToIndex(bmp.handle, dcHandle, color, idx, rgb)) return idx;
                return ResolveToNearestIndex(ResolveDCColor(color, it->second), it->second.selectedPalette);
            }
            rgb = ResolveDCColor(color, it->second);
            if (bmp.monochrome) {
                rgb = foreground ? MonoPenBrushColor(dcHandle, rgb) : NearestMonoColor(rgb);
                return rgb | 0xFF000000u;
            }
            const uint8_t r = rgb, g = rgb >> 8, b = rgb >> 16;
            if (HasCustom32Masks(bmp)) return Encode32(r, g, b, bmp);
            if (bmp.bpp == 16) return Encode16(r, g, b, bmp);
            if (bmp.bpp == 8) return ResolveToNearestIndex(rgb, it->second.selectedPalette);
            return (r << 16) | (g << 8) | b;
        };
        const uint32_t border = colorPixel(crColor, false);
        auto shouldFill = [&](int px, int py) {
            if (px < 0 || px >= bw || py < 0 || py >= bh || !BitBltPointVisible(it->second, px, py)) return false;
            const uint8_t* row = rowPtr(py);
            if (!row) return false;
            const uint32_t pixel = getPx(row, px);
            return fuFillType == 0 ? pixel != border : pixel == border;
        };
        if (!shouldFill(x, y)) return 0;

        uint32_t fillColor = 0;
        const uint32_t brush = it->second.selectedBrush;
        if (brush >= 0xF000 && brush <= 0xF005) {
            static const uint32_t stock[] = {0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0x000000};
            if (brush == 0xF005) return 1; // NULL_BRUSH
            fillColor = stock[brush - 0xF000];
        } else {
            auto brushIt = s_brushes.find(brush);
            if (brushIt == s_brushes.end()) return 0;
            if (brushIt->second.style == 1) return 1; // BS_NULL
            fillColor = brushIt->second.color;
        }
        const uint32_t fill = colorPixel(fillColor, true);
        // A separate visited map lets the search cross pixels that already
        // equal the brush colour, and terminate when the ROP leaves them alone.
        std::vector<uint8_t> visited((size_t)bw * bh, 0);
        std::vector<std::pair<int,int>> stack{{x, y}};
        int left = bw, top = bh, right = 0, bottom = 0;
        while (!stack.empty()) {
            const auto [px, py] = stack.back();
            stack.pop_back();
            if (px < 0 || px >= bw || py < 0 || py >= bh) continue;
            uint8_t& seen = visited[(size_t)py * bw + px];
            if (seen) continue;
            seen = 1;
            if (!shouldFill(px, py)) continue;
            uint8_t* row = rowPtr(py);
            const uint32_t out = ApplyRop2(it->second.rop2, fill, getPx(row, px));
            if (indexedDib) PutIndexedPixel(row, px, bmp.bpp, out);
            else if (bmp.bpp == 32) *(uint32_t*)(row + px * 4) = out;
            else if (bmp.bpp == 24) {
                row[px*3] = out; row[px*3+1] = out >> 8; row[px*3+2] = out >> 16;
            } else if (bmp.bpp == 16) *(uint16_t*)(row + px * 2) = out;
            else row[px] = out;
            left = std::min(left, px); top = std::min(top, py);
            right = std::max(right, px + 1); bottom = std::max(bottom, py + 1);
            stack.push_back({px + 1, py}); stack.push_back({px - 1, py});
            stack.push_back({px, py + 1}); stack.push_back({px, py - 1});
        }
        if (left < right && top < bottom) AccumulateDCBounds(it->second, left, top, right, bottom);
        return 1;
    }

    // Only DDraw surface path for now
    if (it->second.ddrawSurfaceAddr == 0) return 0;
    auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
    if (!surface) return 0;
    uint8_t* pixels = guest::ptr(surface->guestBufferAddr);
    if (!pixels) return 0;

    int w = (int)surface->width;
    int h = (int)surface->height;
    if (x < 0 || x >= w || y < 0 || y >= h) return 0;

    // Get fill color from current brush (simplify: use solid white or white)
    uint32_t fillColor = it->second.bkColor;
    uint8_t fillR = fillColor & 0xFF;
    uint8_t fillG = (fillColor >> 8) & 0xFF;
    uint8_t fillB = (fillColor >> 16) & 0xFF;

    // Read the target pixel at (x,y)
    uint32_t targetColor = 0;
    if (surface->bpp == 32) {
        uint8_t* p = pixels + y * surface->pitch + x * 4;
        targetColor = p[0] | (p[1] << 8) | (p[2] << 16);
    } else if (surface->bpp == 24) {
        uint8_t* p = pixels + y * surface->pitch + x * 3;
        targetColor = p[0] | (p[1] << 8) | (p[2] << 16);
    } else if (surface->bpp == 16) {
        uint16_t c16 = *(uint16_t*)(pixels + y * surface->pitch + x * 2);
        targetColor = ((c16 >> 10) << 3) | (((c16 >> 5) & 0x1F) << 3) | ((c16 & 0x1F) << 3);
        targetColor = targetColor | (targetColor << 8) | (targetColor << 16);
    } else {
        return 0; // 8bpp not supported for flood fill yet
    }

    // Resolve crColor to match surface format
    uint32_t borderColor = crColor & 0x00FFFFFF;

    // FLOODFILLBORDER=0: fill until border color is hit
    // FLOODFILLSURFACE=1: fill pixels matching target color
    auto shouldFill = [&](uint32_t pixel) -> bool {
        if (fuFillType == 0) // FLOODFILLBORDER
            return pixel != borderColor;
        else // FLOODFILLSURFACE
            return pixel == targetColor;
    };

    // Check if start pixel should be filled
    if (!shouldFill(targetColor)) return 1;
    if (targetColor == fillColor) return 1; // already filled

    // BFS flood fill with reasonable limit
    const int MAX_PIXELS = w * h; // safety: max entire surface
    std::deque<std::pair<int,int>> queue;
    queue.push_back({x, y});
    int filled = 0;

    // Helper to set a pixel
    auto setPixel = [&](int px, int py) {
        if (surface->bpp == 32) {
            uint8_t* p = pixels + py * surface->pitch + px * 4;
            p[0] = fillB; p[1] = fillG; p[2] = fillR; p[3] = 255;
        } else if (surface->bpp == 24) {
            uint8_t* p = pixels + py * surface->pitch + px * 3;
            p[0] = fillB; p[1] = fillG; p[2] = fillR;
        } else if (surface->bpp == 16) {
            uint16_t c16 = ((fillR >> 3) << 11) | ((fillG >> 2) << 5) | (fillB >> 3);
            *(uint16_t*)(pixels + py * surface->pitch + px * 2) = c16;
        }
    };

    // Helper to get pixel color (same format as targetColor: 0x00BBGGRR)
    auto getPixelColor = [&](int px, int py) -> uint32_t {
        if (surface->bpp == 32) {
            uint8_t* p = pixels + py * surface->pitch + px * 4;
            return p[0] | (p[1] << 8) | (p[2] << 16);
        } else if (surface->bpp == 24) {
            uint8_t* p = pixels + py * surface->pitch + px * 3;
            return p[0] | (p[1] << 8) | (p[2] << 16);
        } else {
            uint16_t c16 = *(uint16_t*)(pixels + py * surface->pitch + px * 2);
            uint32_t c = ((c16 >> 10) << 3) | (((c16 >> 5) & 0x1F) << 3) | ((c16 & 0x1F) << 3);
            return c | (c << 8) | (c << 16); // replicate to RGB
        }
    };

    while (!queue.empty() && filled < MAX_PIXELS) {
        auto [px, py] = queue.front();
        queue.pop_front();
        if (px < 0 || px >= w || py < 0 || py >= h) continue;
        uint32_t pc = getPixelColor(px, py);
        if (!shouldFill(pc)) continue;
        if (pc == fillColor) continue; // already filled

        setPixel(px, py);
        filled++;

        queue.push_back({px + 1, py});
        queue.push_back({px - 1, py});
        queue.push_back({px, py + 1});
        queue.push_back({px, py - 1});
    }

    surface->MarkDirty();
    MarkPrimarySurfaceDirty();
    if (DDraw::ShouldPresentDirectDrawNow(false)) {
        DDraw::RenderDirectDrawFrame();
    }
    return 1;
}

int GdiTransparentBlt(void* hdc, int x, int y, int cx, int cy, void* hdcSrc, int x1, int y1, int cx1, int cy1, uint32_t crTransparent) {
    uint32_t dstDC = (uint32_t)(uintptr_t)hdc;
    uint32_t srcDC = (uint32_t)(uintptr_t)hdcSrc;
    
    auto dstIt = s_deviceContexts.find(dstDC);
    auto srcIt = s_deviceContexts.find(srcDC);
    if (dstIt == s_deviceContexts.end() || srcIt == s_deviceContexts.end()) return 0;

    if (cx <= 0 || cy <= 0 || cx1 <= 0 || cy1 <= 0) return 1;

    ApplyTransform(dstIt->second.windowOrgX, dstIt->second.windowOrgY, dstIt->second.viewportOrgX, dstIt->second.viewportOrgY, x, y);
    ApplyTransform(srcIt->second.windowOrgX, srcIt->second.windowOrgY, srcIt->second.viewportOrgX, srcIt->second.viewportOrgY, x1, y1);

    uint32_t bmpHandle = srcIt->second.selectedBitmap;
    auto bmpIt = s_bitmaps.find(bmpHandle);
    if (bmpIt == s_bitmaps.end()) return 0;

    GdiBitmap& srcBmp = bmpIt->second;
    int srcPitch = (int)srcBmp.DibPitch();
    uint8_t keyR = crTransparent & 0xFF;
    uint8_t keyG = (crTransparent >> 8) & 0xFF;
    uint8_t keyB = (crTransparent >> 16) & 0xFF;

    LOG_INFO << "[GDI32] TransparentBlt dst=0x" << std::hex << dstDC << " src=0x" << srcDC
             << std::dec << " pos=(" << x << "," << y << ") size=" << cx << "x" << cy
             << " key=0x" << std::hex << crTransparent << std::dec << std::endl;

    // Helper: read source pixel into RGB
    auto getSrcPixel = [&](int sx, int sy, uint8_t& r, uint8_t& g, uint8_t& b) {
        if (sx < 0 || sx >= srcBmp.width || sy < 0 || sy >= srcBmp.height) { r=g=b=0; return; }
        uint32_t y_coord = srcBmp.topDown ? sy : (srcBmp.height - 1 - sy);
        const uint8_t* rowPtr = nullptr;
        if (srcBmp.guestBitsAddr != 0) {
            rowPtr = guest::ptr(srcBmp.guestBitsAddr + y_coord * srcPitch);
        } else if (!srcBmp.pixels.empty()) {
            int localPitch = (srcBmp.width * (srcBmp.bpp / 8));
            if (srcBmp.bpp == 32 && (int)srcBmp.pixels.size() >= srcBmp.width * srcBmp.height * 4) {
                rowPtr = srcBmp.pixels.data() + (sy * srcBmp.width * 4);
            } else {
                rowPtr = srcBmp.pixels.data() + y_coord * localPitch;
            }
        }
        if (!rowPtr) { r=g=b=0; return; }

        if (srcBmp.guestBitsAddr != 0) {
            if (srcBmp.bpp == 8) {
                uint8_t idx = rowPtr[sx];
                if (idx < srcBmp.colorTable.size()) {
                    uint32_t c = srcBmp.colorTable[idx];
                    b = c & 0xFF; g = (c >> 8) & 0xFF; r = (c >> 16) & 0xFF;
                } else if (!ResolvePaletteIndexToRgb(idx, srcIt->second.selectedPalette, r, g, b)) {
                    r = g = b = idx;
                }
            } else if (srcBmp.bpp == 16) {
                uint16_t c16 = *(const uint16_t*)(rowPtr + sx * 2);
                r = (c16 >> 10) << 3; g = ((c16 >> 5) & 0x1F) << 3; b = (c16 & 0x1F) << 3;
            } else if (srcBmp.bpp == 24) {
                const uint8_t* p = rowPtr + sx * 3;
                b = p[0]; g = p[1]; r = p[2];
            } else if (srcBmp.bpp == 32) {
                const uint8_t* p = rowPtr + sx * 4;
                b = p[0]; g = p[1]; r = p[2];
            } else if (srcBmp.bpp == 1) {
                uint8_t packed = rowPtr[sx >> 3];
                uint8_t bit = (packed >> (7 - (sx & 7))) & 1;
                r = g = b = bit ? 255 : 0;
            } else { r=g=b=0; }
        } else if (!srcBmp.pixels.empty()) {
            if (srcBmp.bpp == 8) {
                uint8_t idx = rowPtr[sx];
                if (idx < srcBmp.colorTable.size()) {
                    uint32_t c = srcBmp.colorTable[idx];
                    b = c & 0xFF; g = (c >> 8) & 0xFF; r = (c >> 16) & 0xFF;
                } else if (!ResolvePaletteIndexToRgb(idx, srcIt->second.selectedPalette, r, g, b)) {
                    r = g = b = idx;
                }
            } else if (srcBmp.bpp == 16) {
                uint16_t c16 = *(const uint16_t*)(rowPtr + sx * 2);
                r = (c16 >> 10) << 3; g = ((c16 >> 5) & 0x1F) << 3; b = (c16 & 0x1F) << 3;
            } else if (srcBmp.bpp == 24) {
                const uint8_t* p = rowPtr + sx * 3;
                b = p[0]; g = p[1]; r = p[2];
            } else {
                const uint8_t* p = rowPtr + sx * 4;
                b = p[0]; g = p[1]; r = p[2];
            }
        } else { r=g=b=0; }
    };

    // DirectDraw surface destination (primary game path)
    if (dstIt->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(dstIt->second.ddrawSurfaceAddr);
        if (surface) {
            uint8_t* dstPixels = guest::ptr(surface->guestBufferAddr);
            if (dstPixels) {
                for (int dy = 0; dy < cy; dy++) {
                    int dY = y + dy;
                    if (dY < 0 || dY >= (int)surface->height) continue;
                    uint8_t* dstRow = dstPixels + dY * surface->pitch;
                    for (int dx = 0; dx < cx; dx++) {
                        int dX = x + dx;
                        if (dX < 0 || dX >= (int)surface->width) continue;
                        uint8_t r, g, b;
                        getSrcPixel(x1 + dx, y1 + dy, r, g, b);
                        // Skip transparent pixels
                        if (r == keyR && g == keyG && b == keyB) continue;
                        if (surface->bpp == 16) {
                            *(uint16_t*)(dstRow + dX * 2) = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                        } else if (surface->bpp == 32) {
                            uint8_t* p = dstRow + dX * 4;
                            p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
                        } else if (surface->bpp == 24) {
                            uint8_t* p = dstRow + dX * 3;
                            p[0] = b; p[1] = g; p[2] = r;
                        } else if (surface->bpp == 8) {
                            uint32_t rgb = (b << 16) | (g << 8) | r;
                            uint8_t idx = ResolveToNearestIndex(rgb, surface->paletteAddr);
                            dstRow[dX] = idx;
                        }
                    }
                }
                surface->MarkDirty();
                MarkPrimarySurfaceDirty();
                if (DDraw::ShouldPresentDirectDrawNow(false)) {
                    DDraw::RenderDirectDrawFrame();
                }
                return 1;
            }
        }
    }

    // Memory bitmap destination
    if (dstIt->second.selectedBitmap != 0) {
        auto dstBmpIt = s_bitmaps.find(dstIt->second.selectedBitmap);
        if (dstBmpIt != s_bitmaps.end()) {
            GdiBitmap& dstBmp = dstBmpIt->second;
            int dstPitch = (dstBmp.guestBitsAddr != 0) ? (int)dstBmp.DibPitch() : (dstBmp.width * (dstBmp.bpp / 8));
            for (int dy = 0; dy < cy; dy++) {
                int dY = y + dy;
                if (dY < 0 || dY >= dstBmp.height) continue;
                uint32_t dy_coord = dstBmp.topDown ? dY : (dstBmp.height - 1 - dY);
                uint8_t* dstRow = nullptr;
                if (dstBmp.guestBitsAddr != 0) {
                    dstRow = guest::ptr(dstBmp.guestBitsAddr + dy_coord * dstPitch);
                } else {
                    dstRow = dstBmp.pixels.data() + dY * dstPitch;
                }
                if (!dstRow) continue;
                for (int dx = 0; dx < cx; dx++) {
                    int dX = x + dx;
                    if (dX < 0 || dX >= dstBmp.width) continue;
                    uint8_t r, g, b;
                    getSrcPixel(x1 + dx, y1 + dy, r, g, b);
                    if (r == keyR && g == keyG && b == keyB) continue;
                    if (dstBmp.guestBitsAddr != 0) {
                        if (dstBmp.bpp == 32) {
                            uint8_t* p = dstRow + dX * 4;
                            p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
                        } else if (dstBmp.bpp == 24) {
                            uint8_t* p = dstRow + dX * 3;
                            p[0] = b; p[1] = g; p[2] = r;
                        } else if (dstBmp.bpp == 8) {
                            uint32_t rgb = (b << 16) | (g << 8) | r;
                            uint8_t idx = ResolveToNearestIndex(rgb, dstIt->second.selectedPalette);
                            dstRow[dX] = idx;
                        }
                    } else {
                        if (dstBmp.bpp == 32) {
                            uint8_t* p = dstRow + dX * 4;
                            p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
                        } else if (dstBmp.bpp == 24) {
                            uint8_t* p = dstRow + dX * 3;
                            p[0] = b; p[1] = g; p[2] = r;
                        } else if (dstBmp.bpp == 8) {
                            uint32_t rgb = (b << 16) | (g << 8) | r;
                            uint8_t idx = ResolveToNearestIndex(rgb, dstIt->second.selectedPalette);
                            dstRow[dX] = idx;
                        }
                    }
                }
            }
            return 1;
        }
    }

    // Fallback: windowed rendering with transparency
    if (dstIt->second.targetWindow != 0) {
        std::vector<uint8_t> tmp(cx * cy * 4, 0);
        for (int dy = 0; dy < cy; dy++) {
            for (int dx = 0; dx < cx; dx++) {
                uint8_t r, g, b;
                getSrcPixel(x1 + dx, y1 + dy, r, g, b);
                if (r == keyR && g == keyG && b == keyB) {
                    tmp[(dy * cx + dx) * 4 + 3] = 0; // fully transparent
                } else {
                    tmp[(dy * cx + dx) * 4 + 0] = b;
                    tmp[(dy * cx + dx) * 4 + 1] = g;
                    tmp[(dy * cx + dx) * 4 + 2] = r;
                    tmp[(dy * cx + dx) * 4 + 3] = 255;
                }
            }
        }
        static int logCount = 0;
        if (logCount++ < 12) {
            LOG_INFO << "[GDI32] WindowBitmapCmd source=TransparentBlt hwnd=0x"
                     << std::hex << dstIt->second.targetWindow << std::dec
                     << " pos=(" << x << "," << y << ") size=" << cx << "x" << cy
                     << std::endl;
        }
        BlitToWindowClipped(dstIt->second, tmp.data(), x, y, cx, cy);
        return 1;
    }

    return 0;
}

// GdiAlphaBlend / GdiGradientFill: gdi32/Blend.cpp

int StartDocA(void* hdc, const void* lpdi) {
    LOG_INFO << "[GDI32] StartDocA(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    return 1;
}

int EndDoc(void* hdc) {
    LOG_INFO << "[GDI32] EndDoc(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    return 1;
}

int StartPage(void* hdc) {
    LOG_INFO << "[GDI32] StartPage(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    return 1;
}

int EndPage(void* hdc) {
    LOG_INFO << "[GDI32] EndPage(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    return 1;
}

void* SetAbortProc(void* hdc, void* lpfn) {
    LOG_INFO << "[GDI32] SetAbortProc(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", lpfn=0x" << (uint32_t)(uintptr_t)lpfn << std::dec << ")" << std::endl;
    return (void*)1;
}

int AbortDoc(void* hdc) {
    LOG_INFO << "[GDI32] AbortDoc(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    return 1;
}

int Escape(void* hdc, int nEscape, int cbInput, const char* lpszInData, void* lpvOutData) {
    LOG_INFO << "[GDI32] Escape(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", nEscape=" << std::dec << nEscape << ")" << std::endl;
    return 1;
}

int EnumMetaFile(void* hdc, void* hmf, void* lpMetaFunc, int32_t lParam) {
    LOG_INFO << "[GDI32] EnumMetaFile(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", hmf=0x" << (uint32_t)(uintptr_t)hmf
             << ", cb=0x" << (uint32_t)(uintptr_t)lpMetaFunc << std::dec << ")" << std::endl;
    return 1;
}

int PlayMetaFile(void* hdc, void* hmf) {
    LOG_INFO << "[GDI32] PlayMetaFile(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", hmf=0x" << (uint32_t)(uintptr_t)hmf << std::dec << ")" << std::endl;
    return 1;
}

int PlayMetaFileRecord(void* hdc, void* lpHandletable, void* lpMetaRecord, uint32_t nHandles) {
    LOG_INFO << "[GDI32] PlayMetaFileRecord(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", nHandles=" << nHandles << ")" << std::endl;
    return 1;
}

void* CopyMetaFileW(void* hSrc, const wchar_t* lpszFile) {
    LOG_INFO << "[GDI32] CopyMetaFileW(hSrc=0x" << std::hex << (uint32_t)(uintptr_t)hSrc << std::dec << ")" << std::endl;
    return NULL;
}

void* CreateMetaFileA(const char* lpszFile) {
    std::string file = lpszFile ? guest::read_string(lpszFile) : "";
    LOG_INFO << "[GDI32] CreateMetaFileA(lpszFile=" << (file.empty() ? "NULL" : file) << ")" << std::endl;
    return NULL;
}

void* CopyMetaFileA(void* hSrc, const char* lpszFile) {
    LOG_INFO << "[GDI32] CopyMetaFileA(hSrc=0x" << std::hex << (uint32_t)(uintptr_t)hSrc << std::dec << ")" << std::endl;
    return NULL;
}

void* CloseMetaFile(void* hdc) {
    LOG_INFO << "[GDI32] CloseMetaFile(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    return NULL;
}

int DeleteMetaFile(void* hmf) {
    LOG_INFO << "[GDI32] DeleteMetaFile(hmf=0x" << std::hex << (uint32_t)(uintptr_t)hmf << std::dec << ")" << std::endl;
    return 1;
}

int32_t GdiGetCharDimensions(void* hdc, void* lptm, int32_t* height) {
    int32_t ave = 8;
    int32_t h = 16;
    if (lptm && GetTextMetricsW(hdc, lptm)) {
        h = (int32_t)guest::rd32((uintptr_t)lptm);          // tmHeight
        ave = (int32_t)guest::rd32((uintptr_t)lptm + 20);   // tmAveCharWidth
    }
    if (height) guest::wr32((uintptr_t)height, (uint32_t)h);
    return ave;
}

int ExtEscape(void* hdc, int iEscape, int cjInput, const char* lpInData, int cjOutput, char* lpOutData) {
    (void)hdc; (void)iEscape; (void)cjInput; (void)lpInData; (void)cjOutput; (void)lpOutData;
    return 0;
}

void* CreateMetaFileW(const wchar_t* lpszFile) { (void)lpszFile; return nullptr; }
void* SetMetaFileBitsEx(uint32_t cbBuffer, const uint8_t* lpData) { (void)cbBuffer; (void)lpData; return nullptr; }
uint32_t GetMetaFileBitsEx(void* hmf, uint32_t cbBuffer, void* lpvData) { (void)hmf; (void)cbBuffer; (void)lpvData; return 0; }
void* CopyEnhMetaFileW(void* hemfSrc, const wchar_t* lpszFile) { (void)hemfSrc; (void)lpszFile; return nullptr; }
int DeleteEnhMetaFile(void* hemf) { (void)hemf; return 1; }
uint32_t GetEnhMetaFileBits(void* hemf, uint32_t cbBuffer, uint8_t* lpbBuffer) { (void)hemf; (void)cbBuffer; (void)lpbBuffer; return 0; }
uint32_t GetEnhMetaFileHeader(void* hemf, uint32_t cbBuffer, void* lpemh) { (void)hemf; (void)cbBuffer; (void)lpemh; return 0; }
void* SetEnhMetaFileBits(uint32_t cbBuffer, const uint8_t* lpData) { (void)cbBuffer; (void)lpData; return nullptr; }
int PlayEnhMetaFile(void* hdc, void* hemf, const void* lprect) { (void)hdc; (void)hemf; (void)lprect; return 0; }
uint32_t GetWinMetaFileBits(void* hemf, uint32_t cbBuffer, uint8_t* lpbBuffer, int fnMapMode, void* hdcRef) { (void)hemf; (void)cbBuffer; (void)lpbBuffer; (void)fnMapMode; (void)hdcRef; return 0; }
void* SetWinMetaFileBits(uint32_t cbBuffer, const uint8_t* lpbBuffer, void* hdcRef, const void* lpmfp) { (void)cbBuffer; (void)lpbBuffer; (void)hdcRef; (void)lpmfp; return nullptr; }

int GetDeviceGammaRamp(void* hdc, void* lpRamp) { return 0; }

int SetDeviceGammaRamp(void* hdc, void* lpRamp) { return 0; }

int BeginPath(void* hdc) {
    LOG_INFO << "[GDI32] BeginPath(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    it->second.pathRecording = true;
    it->second.hasPath = false;
    it->second.pathData.clear();
    return 1;
}

int EndPath(void* hdc) {
    LOG_INFO << "[GDI32] EndPath(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (!it->second.pathRecording) {
        guest::set_last_error(1003); // ERROR_CAN_NOT_COMPLETE
        return 0;
    }
    it->second.pathRecording = false;
    it->second.hasPath = true;
    return 1;
}

int AbortPath(void* hdc) {
    LOG_INFO << "[GDI32] AbortPath(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    it->second.pathRecording = false;
    it->second.hasPath = false;
    it->second.pathData.clear();
    return 1;
}

int CloseFigure(void* hdc) {
    LOG_INFO << "[GDI32] CloseFigure(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (!it->second.pathRecording) {
        guest::set_last_error(1003); // ERROR_CAN_NOT_COMPLETE
        return 0;
    }
    if (!it->second.pathData.empty()) {
        it->second.pathData.back().type |= 1; // PT_CLOSEFIGURE on last point
    }
    return 1;
}

int StrokePath(void* hdc) {
    LOG_INFO << "[GDI32] StrokePath(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    if (it->second.pathRecording || !it->second.hasPath) {
        guest::set_last_error(1003);
        return 0;
    }

    auto path = it->second.pathData;
    it->second.hasPath = false;
    it->second.pathData.clear();
    if (path.empty()) return 1;

    int savedX = it->second.currentX;
    int savedY = it->second.currentY;
    int subStartX = 0, subStartY = 0;
    bool hasSubStart = false;

    for (size_t i = 0; i < path.size(); i++) {
        uint8_t type = path[i].type;
        if (type == 6) { // PT_MOVETO
            MoveToEx(hdc, path[i].x, path[i].y, nullptr);
            subStartX = path[i].x;
            subStartY = path[i].y;
            hasSubStart = true;
        } else if (type == 2) { // PT_LINETO
            LineTo(hdc, path[i].x, path[i].y);
        } else if (type == 4) { // PT_BEZIERTO
            // Need 3 consecutive points (this + next 2) for cubic Bezier
            if (i + 2 < path.size()) {
                int cx = it->second.currentX, cy = it->second.currentY;
                int p1x = path[i].x,   p1y = path[i].y;
                int p2x = path[i+1].x, p2y = path[i+1].y;
                int p3x = path[i+2].x, p3y = path[i+2].y;
                const int STEPS = 20;
                for (int s = 1; s <= STEPS; s++) {
                    float t = (float)s / STEPS, u = 1.0f - t;
                    float bx = u*u*u*cx + 3*u*u*t*p1x + 3*u*t*t*p2x + t*t*t*p3x;
                    float by = u*u*u*cy + 3*u*u*t*p1y + 3*u*t*t*p2y + t*t*t*p3y;
                    LineTo(hdc, (int)(bx + 0.5f), (int)(by + 0.5f));
                }
                i += 2; // skip the 2 extra Bezier control points
            }
        } else if (type == 1) { // PT_CLOSEFIGURE
            if (hasSubStart) LineTo(hdc, subStartX, subStartY);
        }
    }

    it->second.currentX = savedX;
    it->second.currentY = savedY;
    return 1;
}

int FillPath(void* hdc) {
    LOG_INFO << "[GDI32] FillPath(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    if (it->second.pathRecording || !it->second.hasPath) {
        guest::set_last_error(1003);
        return 0;
    }

    auto path = it->second.pathData;
    it->second.hasPath = false;
    it->second.pathData.clear();
    if (path.empty()) return 1;

    // Accumulate sub-polygons (sequences of points between PT_MOVETO and PT_CLOSEFIGURE/next PT_MOVETO)
    struct SubPoly { std::vector<std::pair<int,int>> pts; };
    std::vector<SubPoly> polys;
    SubPoly* cur = nullptr;

    for (size_t i = 0; i < path.size(); i++) {
        uint8_t type = path[i].type;
        if (type == 6) { // PT_MOVETO
            polys.push_back(SubPoly());
            cur = &polys.back();
            cur->pts.push_back({path[i].x, path[i].y});
        } else if (type == 2 || type == 4) { // PT_LINETO or PT_BEZIERTO
            if (cur) cur->pts.push_back({path[i].x, path[i].y});
        } else if (type == 1) { // PT_CLOSEFIGURE
            if (cur && !cur->pts.empty()) {
                cur->pts.push_back(cur->pts[0]); // close loop
                cur = nullptr;
            }
        }
    }

    // Draw each sub-polygon outline (fill would need scanline fill)
    int savedX = it->second.currentX;
    int savedY = it->second.currentY;

    for (auto& poly : polys) {
        if (poly.pts.size() < 2) continue;
        MoveToEx(hdc, poly.pts[0].first, poly.pts[0].second, nullptr);
        for (size_t i = 1; i < poly.pts.size(); i++) {
            LineTo(hdc, poly.pts[i].first, poly.pts[i].second);
        }
        // Close if not already closed
        if (poly.pts.size() > 2 &&
            (poly.pts[0].first != poly.pts.back().first ||
             poly.pts[0].second != poly.pts.back().second)) {
            LineTo(hdc, poly.pts[0].first, poly.pts[0].second);
        }
    }

    it->second.currentX = savedX;
    it->second.currentY = savedY;
    return 1;
}

int StrokeAndFillPath(void* hdc) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (it->second.pathRecording || !it->second.hasPath) {
        guest::set_last_error(1003);
        return 0;
    }
    auto saved = it->second.pathData;
    StrokePath(hdc);
    it->second.hasPath = true;
    it->second.pathData = std::move(saved);
    return FillPath(hdc);
}

int SelectClipPath(void* hdc, int iMode) {
    LOG_INFO << "[GDI32] SelectClipPath(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", mode=" << iMode << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (it->second.pathRecording || !it->second.hasPath) {
        guest::set_last_error(1003);
        return 0;
    }

    auto path = it->second.pathData;
    it->second.hasPath = false;
    it->second.pathData.clear();
    if (path.empty()) {
        return 0;
    }

    int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    for (auto& pt : path) {
        if (pt.type == 1) continue; // PT_CLOSEFIGURE has no point
        minX = std::min(minX, pt.x);
        minY = std::min(minY, pt.y);
        maxX = std::max(maxX, pt.x);
        maxY = std::max(maxY, pt.y);
    }
    if (minX == INT_MAX) return 0;

    void* hrgn = CreateRectRgn(minX, minY, maxX, maxY);
    if (hrgn) {
        ExtSelectClipRgn(hdc, hrgn, iMode);
        DeleteObject(hrgn);
    }
    return 1;
}

int FlattenPath(void* hdc) {
    LOG_INFO << "[GDI32] FlattenPath(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (it->second.pathRecording || !it->second.hasPath) {
        guest::set_last_error(1003);
        return 0;
    }
    if (!it->second.pathData.empty()) {
        auto orig = it->second.pathData;
        it->second.pathData.clear();
        // Produce a widened outline around each subpath so GetPath reflects widened geometry.
        for (size_t i = 0; i < orig.size(); ++i) {
            it->second.pathData.push_back({orig[i].x - 1, orig[i].y - 1, (uint8_t)(i == 0 ? 6 : 2)});
        }
        for (size_t i = orig.size(); i-- > 0;) {
            it->second.pathData.push_back({orig[i].x + 1, orig[i].y + 1, (uint8_t)(i == 0 ? 3 : 2)});
        }
    }
    return 1;
}

int WidenPath(void* hdc) {
    LOG_INFO << "[GDI32] WidenPath(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (it->second.pathRecording || !it->second.hasPath) {
        guest::set_last_error(1003);
        return 0;
    }
    if (!it->second.pathData.empty()) {
        auto orig = it->second.pathData;
        it->second.pathData.clear();
        // Produce a widened outline around each subpath so GetPath reflects widened geometry.
        for (size_t i = 0; i < orig.size(); ++i) {
            it->second.pathData.push_back({orig[i].x - 1, orig[i].y - 1, (uint8_t)(i == 0 ? 6 : 2)});
        }
        for (size_t i = orig.size(); i-- > 0;) {
            it->second.pathData.push_back({orig[i].x + 1, orig[i].y + 1, (uint8_t)(i == 0 ? 3 : 2)});
        }
    }
    return 1;
}

int GetPath(void* hdc, void* lpPoints, void* lpTypes, int nSize) {
    LOG_INFO << "[GDI32] GetPath(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return -1;
    if (it->second.pathRecording || !it->second.hasPath) {
        guest::set_last_error(1003);
        return -1;
    }
    auto& path = it->second.pathData;
    if (nSize == 0) return (int)path.size();
    if (nSize < (int)path.size()) {
        guest::set_last_error(122); // ERROR_INSUFFICIENT_BUFFER
        return -1;
    }

    uint8_t* ptBuf = guest::ptr((uintptr_t)lpPoints);
    uint8_t* tyBuf = guest::ptr((uintptr_t)lpTypes);
    if (!ptBuf && nSize > 0) return -1;

    for (size_t i = 0; i < path.size() && i < (size_t)nSize; i++) {
        if (ptBuf) {
            *(int32_t*)(ptBuf + i * 8) = path[i].x;
            *(int32_t*)(ptBuf + i * 8 + 4) = path[i].y;
        }
        if (tyBuf) tyBuf[i] = path[i].type;
    }
    return (int)std::min((size_t)nSize, path.size());
}

void* PathToRegion(void* hdc) {
    LOG_INFO << "[GDI32] PathToRegion(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return nullptr;
    if (it->second.pathRecording || !it->second.hasPath) {
        guest::set_last_error(1003);
        return nullptr;
    }
    auto path = it->second.pathData;
    it->second.hasPath = false;
    it->second.pathData.clear();
    if (path.empty()) return nullptr;

    int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    for (auto& pt : path) {
        if (pt.type == 1) continue;
        minX = std::min(minX, pt.x);
        minY = std::min(minY, pt.y);
        maxX = std::max(maxX, pt.x);
        maxY = std::max(maxY, pt.y);
    }
    if (minX == INT_MAX) return CreateRectRgn(0, 0, 0, 0);
    return CreateRectRgn(minX, minY, maxX, maxY);
}

int LineDDA(int nXStart, int nYStart, int nXEnd, int nYEnd, void* lpLineFunc, void* lpData) {
    LOG_INFO << "[GDI32] LineDDA(" << nXStart << "," << nYStart << "->" << nXEnd << "," << nYEnd << ")" << std::endl;
    if (!lpLineFunc) return 0;
    uint32_t fn = (uint32_t)(uintptr_t)lpLineFunc;
    uint32_t data = (uint32_t)(uintptr_t)lpData;
    int x = nXStart, y = nYStart;
    int dx = nXEnd - nXStart;
    int dy = nYEnd - nYStart;
    int sx = (dx < 0) ? -1 : 1;
    int sy = (dy < 0) ? -1 : 1;
    dx = std::abs(dx);
    dy = std::abs(dy);
    if (dx > dy) {
        int err = dx / 2;
        for (int i = 0; i < dx; ++i) {
            guest::call(fn, {(uint32_t)x, (uint32_t)y, data});
            x += sx;
            err -= dy;
            if (err < 0) { y += sy; err += dx; }
        }
    } else {
        int err = dy / 2;
        for (int i = 0; i < dy; ++i) {
            guest::call(fn, {(uint32_t)x, (uint32_t)y, data});
            y += sy;
            err -= dx;
            if (err < 0) { x += sx; err += dy; }
        }
    }
    return 1;
}

} // namespace Gdi32
