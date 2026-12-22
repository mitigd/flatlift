// Description: GDI object creation â€” pens, brushes, stock objects, fonts
#include "gdi32.hpp"
#include "internal.hpp"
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

namespace Gdi32 {

// ============================================================

void* CreateSolidBrush(uint32_t color) {
    LOG_INFO << "[GDI32] CreateSolidBrush(color=0x" << std::hex << color << std::dec << ")" << std::endl;
    uint32_t handle = s_nextBrushHandle++;
    
    // Wrap around if we exceed the brush handle range (0x7000-0x8000)
    if (s_nextBrushHandle >= 0x8000) {
        s_nextBrushHandle = 0x7000;
    }
    
    GdiBrush brush;
    brush.handle = handle;
    brush.color = color;
    brush.style = 0; // BS_SOLID
    brush.hatch = 0;
    s_brushes[handle] = brush;
    return (void*)(uintptr_t)handle;
}

void* CreateBrushIndirect(const void* lpbm) {
    if (!lpbm) return nullptr;
    uint32_t style = guest::rd32((uintptr_t)lpbm);
    uint32_t color = guest::rd32((uintptr_t)lpbm + 4);
    uint32_t hatch = guest::rd32((uintptr_t)lpbm + 8);
    
    LOG_INFO << "[GDI32] CreateBrushIndirect(style=" << style << ", color=0x" << std::hex << color << ", hatch=" << hatch << std::dec << ")" << std::endl;
    
    if (style == 0) { // BS_SOLID
        return CreateSolidBrush(color);
    } else if (style == 2) { // BS_HATCHED
        return CreateHatchBrush(hatch, color);
    } else if (style == 1) { // BS_NULL / BS_HOLLOW
        return (void*)(uintptr_t)0xF005; // NULL_BRUSH
    } else if (style == 3 || style == 7) { // BS_PATTERN / BS_PATTERN8X8
        return CreatePatternBrush((void*)(uintptr_t)hatch);
    } else if (style == 5) { // BS_DIBPATTERN
        return CreateDIBPatternBrush((void*)(uintptr_t)hatch, color);
    } else if (style == 6) { // BS_DIBPATTERNPT
        return CreateDIBPatternBrushPt((const void*)(uintptr_t)hatch, color);
    }
    return nullptr; // BS_INDEXED(4), BS_DIBPATTERN8X8(8), BS_MONOPATTERN(9), etc.
}

void* CreateHatchBrush(int iHatch, uint32_t color) {
    LOG_INFO << "[GDI32] CreateHatchBrush(hatch=" << iHatch << ", color=0x" << std::hex << color << std::dec << ")" << std::endl;
    if (iHatch < 0 || iHatch >= 12) return nullptr; // HS_API_MAX = 12
    uint32_t handle = s_nextBrushHandle++;
    if (s_nextBrushHandle >= 0x8000) s_nextBrushHandle = 0x7000;
    GdiBrush brush;
    brush.handle = handle;
    brush.color = color;
    if (iHatch <= 5) { // HS_HORIZONTAL..HS_DIAGCROSS
        brush.style = 2; // BS_HATCHED
        brush.hatch = (uint32_t)iHatch;
    } else {
        brush.style = 0; // BS_SOLID
        brush.hatch = 0;
    }
    s_brushes[handle] = brush;
    return (void*)(uintptr_t)handle;
}

void* CreatePatternBrush(void* hbmp) {
    LOG_INFO << "[GDI32] CreatePatternBrush(hbmp=0x" << std::hex << (uint32_t)(uintptr_t)hbmp << std::dec << ")" << std::endl;
    uint32_t bmpHandle = (uint32_t)(uintptr_t)hbmp;
    if (bmpHandle == 0) return nullptr;
    uint32_t handle = s_nextBrushHandle++;
    if (s_nextBrushHandle >= 0x8000) s_nextBrushHandle = 0x7000;
    GdiBrush brush;
    brush.handle = handle;
    brush.style = 3; // BS_PATTERN
    brush.color = 0;
    brush.hatch = bmpHandle;
    brush.dibHandle = bmpHandle;
    auto bmpIt = s_bitmaps.find(bmpHandle);
    if (bmpIt != s_bitmaps.end() && !bmpIt->second.pixels.empty()) {
        brush.patternW = bmpIt->second.width;
        brush.patternH = bmpIt->second.height;
        brush.patternPixels = bmpIt->second.pixels;
        brush.patternMono = bmpIt->second.monochrome;
    }
    s_brushes[handle] = brush;
    return (void*)(uintptr_t)handle;
}

int SetBrushOrgEx(void* hdc, int nXOrg, int nYOrg, void* lppt) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    
    LOG_INFO << "[GDI32] SetBrushOrgEx(hdc=0x" << std::hex << dcHandle << std::dec << ", x=" << nXOrg << ", y=" << nYOrg << ")" << std::endl;
    
    auto it = s_deviceContexts.find(dcHandle);
    if (it != s_deviceContexts.end()) {
        // Save the previous org point if requested
        if (lppt) {
            int* ppt = (int*)guest::ptr((uintptr_t)lppt);
            if (ppt) {
                ppt[0] = it->second.brushOrgX;
                ppt[1] = it->second.brushOrgY;
            }
        }
        
        // Set the new brush org
        it->second.brushOrgX = nXOrg;
        it->second.brushOrgY = nYOrg;
        return 1; // Success
    }
    
    return 0; // Failure
}

int GetBrushOrgEx(void* hdc, void* lppt) {
    if (lppt) { guest::wr32((uintptr_t)lppt, 0); guest::wr32((uintptr_t)lppt+4, 0); }
    return 1;
}

void* CreatePen(int iStyle, int cWidth, uint32_t color) {
    LOG_INFO << "[GDI32] CreatePen(style=" << iStyle << ", width=" << cWidth << ", color=0x" << std::hex << color << std::dec << ")" << std::endl;
    if (iStyle == 5) { // PS_NULL returns stock NULL_PEN
        return (void*)(uintptr_t)0xF008;
    }
    uint32_t handle = s_nextPenHandle++;
    
    // Wrap around if we exceed the pen handle range (0x8000-0x9000)
    if (s_nextPenHandle >= 0x9000) {
        s_nextPenHandle = 0x8000;
    }
    
    GdiPen pen;
    pen.handle = handle;
    pen.style = (iStyle >= 0 && iStyle <= 6) ? iStyle : 0; // PS_SOLID..PS_INSIDEFRAME
    pen.width = std::abs(cWidth);
    pen.color = color;
    pen.isExt = false;
    s_pens[handle] = pen;
    return (void*)(uintptr_t)handle;
}

void* CreatePenIndirect(const void* lplp) {
    if (!lplp) return nullptr;
    int style = (int)guest::rd32((uintptr_t)lplp);
    int width = (int)guest::rd32((uintptr_t)lplp + 4);
    uint32_t color = guest::rd32((uintptr_t)lplp + 12);
    LOG_INFO << "[GDI32] CreatePenIndirect(style=" << style << ", width=" << width << ", color=0x" << std::hex << color << std::dec << ")" << std::endl;
    return CreatePen(style, width, color);
}

void* ExtCreatePen(uint32_t dwPenStyle, uint32_t dwWidth, const void* lplb, uint32_t dwStyleCount, const uint32_t* lpStyle) {
    LOG_INFO << "[GDI32] ExtCreatePen(style=0x" << std::hex << dwPenStyle << std::dec
             << ", width=" << dwWidth << ", styleCount=" << dwStyleCount << ")" << std::endl;
    if (!lplb) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return nullptr;
    }

    uint32_t penType = dwPenStyle & 0xF;
    if (penType == 7) { // PS_USERSTYLE
        if ((int32_t)dwStyleCount < 0) return nullptr;
        if (dwStyleCount == 0 || dwStyleCount > 16 || !lpStyle) {
            guest::set_last_error(87);
            return nullptr;
        }
    } else {
        if (dwStyleCount != 0 || lpStyle != nullptr) {
            guest::set_last_error(87);
            return nullptr;
        }
    }

    uint32_t brushStyle = guest::rd32((uintptr_t)lplb);
    uint32_t color = guest::rd32((uintptr_t)lplb + 4);
    uint32_t hatch = guest::rd32((uintptr_t)lplb + 8);

    if (penType == 5) { // PS_NULL returns stock NULL_PEN
        return (void*)(uintptr_t)0xF008;
    }

    if ((dwPenStyle & 0x000F0000) == 0) { // PS_COSMETIC
        if (penType == 6 || penType > 8 || dwWidth != 1 || brushStyle != 0) {
            guest::set_last_error(87);
            return nullptr;
        }
    } else if ((dwPenStyle & 0x000F0000) == 0x00010000) { // PS_GEOMETRIC
        if (penType > 7) {
            guest::set_last_error(87);
            return nullptr;
        }
    }

    std::vector<uint32_t> entries;
    if (penType == 7) {
        bool anyPositive = false;
        for (uint32_t i = 0; i < dwStyleCount; ++i) {
            uint32_t val = guest::rd32((uintptr_t)lpStyle + i * 4);
            if ((int32_t)val < 0) {
                guest::set_last_error(87);
                return nullptr;
            }
            if (val > 0) anyPositive = true;
            entries.push_back(val);
        }
        if (!anyPositive) {
            guest::set_last_error(87);
            return nullptr;
        }
    }

    uint32_t handle = s_nextPenHandle++;
    if (s_nextPenHandle >= 0x9000) s_nextPenHandle = 0x8000;
    GdiPen pen;
    pen.handle = handle;
    if (brushStyle == 1) { // BS_NULL -> LOGPEN PS_NULL
        pen.style = 5;
        pen.width = 0;
        pen.color = 0;
        pen.isExt = false;
    } else if (brushStyle == 0 || brushStyle == 2 || brushStyle == 3 || brushStyle == 5 || brushStyle == 6) {
        pen.style = (int)dwPenStyle;
        pen.width = std::abs((int32_t)dwWidth);
        if (brushStyle == 3) { // BS_PATTERN
            pen.brushStyle = 3;
            pen.color = 0;
        } else if (brushStyle == 5 || brushStyle == 6) { // BS_DIBPATTERN / BS_DIBPATTERNPT
            pen.brushStyle = 6; // BS_DIBPATTERNPT
            pen.color = 0;
        } else {
            pen.brushStyle = brushStyle;
            pen.color = color;
        }
        pen.isExt = true;
        pen.hatch = hatch;
        pen.styleEntries = std::move(entries);
    } else {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER for BS_INDEXED, BS_PATTERN8X8, etc.
        return nullptr;
    }
    s_pens[handle] = pen;
    return (void*)(uintptr_t)handle;
}

void* GetStockObject(int i) {
    LOG_INFO << "[GDI32] GetStockObject(i=" << i << ")" << std::endl;
    return (void*)(uintptr_t)(0xF000 + i);
}

void* CreateHalftonePalette(void* hdc) {
    LOG_INFO << "[GDI32] CreateHalftonePalette(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    
    // Create a standard halftone palette (256 colors)
    uint32_t paletteHandle = s_nextPaletteHandle++;
    if (s_nextPaletteHandle >= 0x4000) {
        s_nextPaletteHandle = 0x2000;
    }
    
    GdiPalette palette;
    palette.handle = paletteHandle;
    palette.entries.resize(256, 0);

    static const uint8_t def20[20][3] = {
        {0x00,0x00,0x00}, {0x80,0x00,0x00}, {0x00,0x80,0x00}, {0x80,0x80,0x00}, {0x00,0x00,0x80},
        {0x80,0x00,0x80}, {0x00,0x80,0x80}, {0xC0,0xC0,0xC0}, {0xC0,0xDC,0xC0}, {0xA6,0xCA,0xF0},
        {0xFF,0xFB,0xF0}, {0xA0,0xA0,0xA4}, {0x80,0x80,0x80}, {0xFF,0x00,0x00}, {0x00,0xFF,0x00},
        {0xFF,0xFF,0x00}, {0x00,0x00,0xFF}, {0xFF,0x00,0xFF}, {0x00,0xFF,0xFF}, {0xFF,0xFF,0xFF}
    };
    for (int i = 0; i < 10; ++i) {
        palette.entries[i] = (def20[i][2] << 16) | (def20[i][1] << 8) | def20[i][0];
        palette.entries[246 + i] = (def20[10 + i][2] << 16) | (def20[10 + i][1] << 8) | def20[10 + i][0];
    }

    int idx = 10;
    for (int r = 0; r < 6; r++) {
        for (int g = 0; g < 6; g++) {
            for (int b = 0; b < 6; b++) {
                uint8_t rv = (r * 255) / 5;
                uint8_t gv = (g * 255) / 5;
                uint8_t bv = (b * 255) / 5;
                palette.entries[idx++] = (bv << 16) | (gv << 8) | rv;
            }
        }
    }
    while (idx < 246) {
        uint8_t gray = (uint8_t)((idx - 226) * 255 / 20);
        palette.entries[idx++] = (gray << 16) | (gray << 8) | gray;
    }
    
    s_palettes[paletteHandle] = palette;
    return (void*)(uintptr_t)paletteHandle;
}

// ---------------------------------------------------------------- fonts

uint32_t CreateFontObject(const LogFontW& lfIn) {
    uint32_t handle = 0;
    for (uint32_t tries = 0; tries < 0x1000; ++tries) {
        uint32_t h = s_nextFontHandle++;
        if (s_nextFontHandle >= 0x7000 || s_nextFontHandle < 0x6000) s_nextFontHandle = 0x6000;
        if (h < 0x6000 || h >= 0x7000) continue;
        if (!s_fonts.count(h)) { handle = h; break; }
    }
    if (!handle) { guest::set_last_error(8); return 0; } // ERROR_NOT_ENOUGH_MEMORY

    GdiFont font;
    font.handle = handle;
    font.lf = lfIn;
    if (font.lf.faceName.size() > 31) font.lf.faceName.resize(31);
    LOG_INFO << "[GDI32] CreateFont 0x" << std::hex << handle << std::dec << " face='"
             << std::string(font.lf.faceName.begin(), font.lf.faceName.end()) << "' height=" << lfIn.height
             << " width=" << lfIn.width << " weight=" << lfIn.weight << " italic=" << (int)lfIn.italic
             << " charset=" << (int)lfIn.charSet << " pitchFamily=0x" << std::hex << (int)lfIn.pitchAndFamily
             << std::dec << std::endl;
    font.faceName = font.lf.faceName;
    font.height = font.lf.height;
    font.width = font.lf.width;
    font.escapement = font.lf.escapement;
    font.orientation = font.lf.orientation;
    font.weight = font.lf.weight;
    font.italic = font.lf.italic != 0;
    font.underline = font.lf.underline != 0;
    font.strikeOut = font.lf.strikeOut != 0;
    font.charSet = font.lf.charSet;
    font.quality = font.lf.quality;
    font.pitchAndFamily = font.lf.pitchAndFamily;
    s_fonts[handle] = font;
    return handle;
}

// XP's stock fonts at 96 dpi, ANSI code page (Wine dlls/win32u/gdiobj.c).
bool GetFontLogFont(uint32_t hfont, LogFontW& out) {
    auto it = s_fonts.find(hfont);
    if (it != s_fonts.end()) { out = it->second.lf; return true; }
    auto mk = [&](int h, int w, int weight, uint8_t cs, uint8_t pf, const wchar_t* face) {
        out = LogFontW();
        out.height = h; out.width = w; out.weight = weight; out.charSet = cs;
        out.pitchAndFamily = pf; out.faceName = face;
        return true;
    };
    switch (hfont) {
    case 0xF00A: return mk(12, 0, 400, 255, 0x31, L"");              // OEM_FIXED_FONT (Terminal)
    case 0xF00B: return mk(12, 0, 400, 0, 0x31, L"Courier");         // ANSI_FIXED_FONT
    case 0xF00C: return mk(12, 0, 400, 0, 0x22, L"MS Sans Serif");   // ANSI_VAR_FONT
    case 0xF00D: return mk(16, 7, 700, 0, 0x22, L"System");          // SYSTEM_FONT
    case 0xF00E: return mk(16, 0, 700, 0, 0x22, L"System");          // DEVICE_DEFAULT_FONT
    case 0xF010: return mk(16, 0, 400, 0, 0x31, L"Courier");         // SYSTEM_FIXED_FONT
    case 0xF011: return mk(-11, 0, 400, 0, 0x22, L"MS Shell Dlg");   // DEFAULT_GUI_FONT
    }
    return false;
}

// LOGFONTA (60 bytes) / LOGFONTW (92 bytes) from guest memory.
static LogFontW ReadGuestLogFont(const uint8_t* p, bool wide) {
    LogFontW lf;
    memcpy(&lf.height, p + 0, 4); memcpy(&lf.width, p + 4, 4);
    memcpy(&lf.escapement, p + 8, 4); memcpy(&lf.orientation, p + 12, 4);
    memcpy(&lf.weight, p + 16, 4);
    lf.italic = p[20]; lf.underline = p[21]; lf.strikeOut = p[22]; lf.charSet = p[23];
    lf.outPrecision = p[24]; lf.clipPrecision = p[25]; lf.quality = p[26]; lf.pitchAndFamily = p[27];
    for (int i = 0; i < 32; ++i) {
        uint16_t c = wide ? (uint16_t)(p[28 + i * 2] | (p[29 + i * 2] << 8)) : p[28 + i];
        if (!c) break;
        if (i == 31) break; // LF_FACESIZE - 1 characters
        lf.faceName += (wchar_t)(wide ? c : (wchar_t)(uint8_t)c);
    }
    return lf;
}

void* CreateFontIndirectA(const void* lplf) {
    if (!lplf) { guest::set_last_error(87); return 0; }
    const uint8_t* ptr = guest::ptr((uintptr_t)lplf);
    if (!ptr) return 0;
    return (void*)(uintptr_t)CreateFontObject(ReadGuestLogFont(ptr, false));
}

void* CreateFontIndirectW(const void* lplf) {
    if (!lplf) { guest::set_last_error(87); return 0; }
    const uint8_t* ptr = guest::ptr((uintptr_t)lplf);
    if (!ptr) return 0;
    return (void*)(uintptr_t)CreateFontObject(ReadGuestLogFont(ptr, true));
}

static LogFontW MakeLogFont(int h, int w, int esc, int orient, int weight, uint32_t it, uint32_t ul,
                                      uint32_t so, uint32_t cs, uint32_t outp, uint32_t clipp, uint32_t q,
                                      uint32_t pf) {
    LogFontW lf;
    lf.height = h; lf.width = w; lf.escapement = esc; lf.orientation = orient; lf.weight = weight;
    lf.italic = (uint8_t)it; lf.underline = (uint8_t)ul; lf.strikeOut = (uint8_t)so; lf.charSet = (uint8_t)cs;
    lf.outPrecision = (uint8_t)outp; lf.clipPrecision = (uint8_t)clipp; lf.quality = (uint8_t)q;
    lf.pitchAndFamily = (uint8_t)pf;
    return lf;
}

void* CreateFontA(int cHeight, int cWidth, int cEscapement, int cOrientation, int cWeight, uint32_t bItalic, uint32_t bUnderline, uint32_t bStrikeOut, uint32_t iCharSet, uint32_t iOutPrecision, uint32_t iClipPrecision, uint32_t iQuality, uint32_t iPitchAndFamily, const char* pszFaceName) {
    LogFontW lf = MakeLogFont(cHeight, cWidth, cEscapement, cOrientation, cWeight, bItalic, bUnderline, bStrikeOut,
                              iCharSet, iOutPrecision, iClipPrecision, iQuality, iPitchAndFamily);
    if (pszFaceName) {
        std::string face = guest::read_string(pszFaceName);
        for (unsigned char c : face) { if (lf.faceName.size() >= 31) break; lf.faceName += (wchar_t)c; }
    }
    return (void*)(uintptr_t)CreateFontObject(lf);
}

void* CreateFontW(int nHeight, int nWidth, int nEscapement, int nOrientation, int fnWeight, uint32_t fdwItalic, uint32_t fdwUnderline, uint32_t fdwStrikeOut, uint32_t fdwCharSet, uint32_t fdwOutputPrecision, uint32_t fdwClipPrecision, uint32_t fdwQuality, uint32_t fdwPitchAndFamily, const wchar_t* lpszFace) {
    LogFontW lf = MakeLogFont(nHeight, nWidth, nEscapement, nOrientation, fnWeight, fdwItalic, fdwUnderline,
                              fdwStrikeOut, fdwCharSet, fdwOutputPrecision, fdwClipPrecision, fdwQuality,
                              fdwPitchAndFamily);
    if (lpszFace) {
        lf.faceName = guest::read_wstring(lpszFace);
        if (lf.faceName.size() > 31) lf.faceName.resize(31);
    }
    return (void*)(uintptr_t)CreateFontObject(lf);
}

int UnrealizeObject(void* hgdiobj) {
    LOG_INFO << "[GDI32] UnrealizeObject(hgdiobj=0x" << std::hex << (uint32_t)(uintptr_t)hgdiobj << std::dec << ")" << std::endl;
    return 1;
}

} // namespace Gdi32
