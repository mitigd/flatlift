// Description: Font query APIs â€” text metrics, face name, extent, enumeration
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
#include <cmath>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <map>
#include <mutex>
#include <vector>
#include <SDL3_ttf/SDL_ttf.h>

namespace Gdi32 {

// ============================================================

int GetTextMetricsA(void* hdc, void* lptm) {
    if (TtGetTextMetrics(hdc, lptm, false)) return 1;
    LOG_INFO << "[GDI32] GetTextMetricsA(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    if (!lptm) return 0;
    uint8_t* ptr = guest::ptr((uintptr_t)lptm);
    if (!ptr) return 0;

    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    // Read selected font from DC (or use 8x16 default)
    int fontHeight = 16, fontWeight = 400;
    bool fontItalic = false, fontUnderline = false, fontStrikeOut = false;
    uint8_t fontPitch = 1; // TMPF_FIXED_PITCH

    uint32_t fontHandle = it->second.selectedFont;
    auto fi = s_fonts.find(fontHandle);
    if (fi != s_fonts.end()) {
        int h = fi->second.height;
        fontHeight = (h < 0) ? -h : (h > 0 ? h : 16);
        fontWeight = fi->second.weight;
        fontItalic = fi->second.italic;
        fontUnderline = fi->second.underline;
        fontStrikeOut = fi->second.strikeOut;
        if (!(fi->second.pitchAndFamily & 1)) fontPitch = 0; // not TMPF_FIXED_PITCH
    }

    int charWidth = fontHeight / 2; // approximate: width ≈ height/2 for proportional
    if (fontPitch == 1) charWidth = 8; // fixed pitch: use 8

    memset(ptr, 0, 56);
    *(int32_t*)(ptr + 0)  = fontHeight;     // tmHeight
    *(int32_t*)(ptr + 4)  = fontHeight * 13 / 16; // tmAscent (~80%)
    *(int32_t*)(ptr + 8)  = fontHeight * 3 / 16;  // tmDescent (~20%)
    *(int32_t*)(ptr + 12) = 0;              // tmInternalLeading
    *(int32_t*)(ptr + 16) = 0;              // tmExternalLeading
    *(int32_t*)(ptr + 20) = charWidth;      // tmAveCharWidth
    *(int32_t*)(ptr + 24) = charWidth;      // tmMaxCharWidth
    *(int32_t*)(ptr + 28) = fontWeight;     // tmWeight
    *(int32_t*)(ptr + 32) = 0;              // tmOverhang
    *(int32_t*)(ptr + 36) = 96;             // tmDigitizedAspectX
    *(int32_t*)(ptr + 40) = 96;             // tmDigitizedAspectY
    ptr[44] = 0;      // tmFirstChar
    ptr[45] = 255;    // tmLastChar
    ptr[46] = 0;      // tmDefaultChar
    ptr[47] = 0;      // tmBreakChar
    ptr[48] = (uint8_t)fontItalic;     // tmItalic
    ptr[49] = (uint8_t)fontUnderline;  // tmUnderlined
    ptr[50] = (uint8_t)fontStrikeOut;  // tmStruckOut
    ptr[51] = fontPitch;  // tmPitchAndFamily
    ptr[52] = 1;          // tmCharSet
    return 1;
}

int GetTextMetricsW(void* hdc, void* lptm) {
    if (TtGetTextMetrics(hdc, lptm, true)) return 1;
    // Delegate to GetTextMetricsA (same layout)
    return GetTextMetricsA(hdc, lptm);
}

// RASTERIZER_STATUS { SHORT nSize; SHORT wFlags; SHORT nLanguageID; }.
// TrueType is always available and enabled, as on Windows 95 and later.
int GetRasterizerCaps(void* lprs, uint32_t cb) {
    LOG_INFO << "[GDI32] GetRasterizerCaps(cb=" << cb << ")" << std::endl;
    if (!lprs) return 0;
    const uint16_t status[3] = {6, 0x0003 /* TT_AVAILABLE | TT_ENABLED */, 0};
    const uint32_t n = std::min<uint32_t>(cb, sizeof(status));
    if (n) guest::write((uintptr_t)lprs, status, n);
    return 1;
}

// ---- Wingdings ------------------------------------------------------------
// Microsoft's symbol font can't ship with the project. Use the user's
// wingding.ttf when one is around, otherwise draw the glyphs we know.

namespace {

bool IsWingdingsFace(const std::wstring& face) {
    std::wstring f = face;
    for (auto& c : f) c = (wchar_t)towlower(c);
    return f == L"wingdings";
}

std::string FindFileNoCase(const std::filesystem::path& dir, const std::string& lowerName) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return {};
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        std::string n = e.path().filename().string();
        std::transform(n.begin(), n.end(), n.begin(), ::tolower);
        if (n == lowerName && e.is_regular_file(ec)) return e.path().string();
    }
    return {};
}

struct SymbolFace {
    TTF_Font* font = nullptr;
    int ascent = 0;
};

std::mutex g_symbolMutex;
std::map<int, SymbolFace> g_wingdingsByEm;

// lfHeight < 0: em height; > 0: cell height (ascent + descent); 0: default.
SymbolFace* OpenWingdings(const std::string& path, int lfHeight) {
    if (!TTF_WasInit() && TTF_Init() == -1) return nullptr;
    auto open = [&](int em) -> SymbolFace* {
        em = std::clamp(em, 1, 512);
        auto it = g_wingdingsByEm.find(em);
        if (it != g_wingdingsByEm.end()) return it->second.font ? &it->second : nullptr;
        SymbolFace f;
        f.font = TTF_OpenFont(path.c_str(), em);
        if (f.font) {
            TTF_SetFontHinting(f.font, TTF_HINTING_NORMAL);
            f.ascent = TTF_GetFontAscent(f.font);
        }
        auto& slot = g_wingdingsByEm[em] = f;
        return slot.font ? &slot : nullptr;
    };
    int h = lfHeight == 0 ? -13 : lfHeight;
    if (h < 0) return open(-h);
    SymbolFace* probe = open(h);
    if (!probe) return nullptr;
    int cell = TTF_GetFontHeight(probe->font);
    if (cell <= h || cell <= 0) return probe;
    return open(std::max(1, (h * h + cell / 2) / cell));
}

// Aliased glyph mask, top-down, with the baseline `ascent` rows below its top.
struct GlyphMask {
    int w = 0, h = 0, ascent = 0;
    std::vector<uint8_t> bits;
};

bool RenderFromFont(SymbolFace& face, uint8_t ch, GlyphMask& out) {
    // Symbol fonts map their glyphs at U+F000 + code; plain codes are a fallback.
    uint32_t code = 0xF000u | ch;
    if (!TTF_FontHasGlyph(face.font, code)) code = ch;
    if (!TTF_FontHasGlyph(face.font, code)) return false;
    SDL_Color white = {255, 255, 255, 255};
    SDL_Surface* s = TTF_RenderGlyph_Solid(face.font, code, white);
    if (!s) return false;
    out.w = s->w;
    out.h = s->h;
    out.ascent = face.ascent;
    out.bits.assign((size_t)out.w * out.h, 0);
    SDL_LockSurface(s);
    for (int y = 0; y < s->h; ++y) {
        const uint8_t* row = (const uint8_t*)s->pixels + (size_t)y * s->pitch;
        for (int x = 0; x < s->w; ++x) out.bits[(size_t)y * out.w + x] = row[x] ? 1 : 0;
    }
    SDL_UnlockSurface(s);
    SDL_DestroySurface(s);
    return true;
}

// Approximation of Wingdings 0xFF, the waving four-pane flag with the trail of
// squares on its left, scaled into a cell `cellH` pixels tall.
void RenderFlagFallback(int cellH, GlyphMask& out) {
    cellH = std::max(1, cellH);
    out.h = cellH;
    out.w = std::max(1, (cellH * 9 + 5) / 10);
    out.ascent = std::max(1, (cellH * 8 + 5) / 10);
    out.bits.assign((size_t)out.w * out.h, 0);
    if (cellH < 6) {
        // Too small for any detail: a solid block, as the real glyph rasterises.
        const int s = std::max(1, cellH / 2);
        for (int y = out.ascent - s; y < out.ascent; ++y)
            for (int x = (out.w - s) / 2; x < (out.w - s) / 2 + s; ++x)
                if (y >= 0 && x >= 0 && x < out.w) out.bits[(size_t)y * out.w + x] = 1;
        return;
    }
    const double top = 0.12, bottom = 0.80; // glyph extent within the cell
    const double flagL = 0.30, flagR = 1.00;
    const double amp = 0.05;
    const double pi = 3.14159265358979;
    for (int py = 0; py < out.h; ++py) {
        for (int px = 0; px < out.w; ++px) {
            const double u = (px + 0.5) / out.w;
            const double v = (py + 0.5) / out.h;
            bool on = false;
            if (u >= flagL && u <= flagR) {
                const double fu = (u - flagL) / (flagR - flagL);
                const double vv = (v - amp * std::sin(fu * 2.0 * pi)) ;
                const double fv = (vv - top) / (bottom - top);
                if (fv >= 0.0 && fv <= 1.0) {
                    const bool gapU = fu > 0.46 && fu < 0.54;
                    const bool gapV = fv > 0.46 && fv < 0.54;
                    on = !gapU && !gapV;
                }
            } else if (u < flagL - 0.03) {
                // Trail: two rows of squares shrinking to the left.
                for (int k = 0; k < 3 && !on; ++k) {
                    const double size = 0.08 - 0.02 * k;
                    const double cu = flagL - 0.08 - 0.09 * k;
                    for (int row = 0; row < 2 && !on; ++row) {
                        const double cv = top + (row == 0 ? 0.24 : 0.68) * (bottom - top) + amp * 0.5;
                        on = std::fabs(u - cu) <= size / 2 && std::fabs(v - cv) <= size / 2;
                    }
                }
            }
            if (on) out.bits[(size_t)py * out.w + px] = 1;
        }
    }
}

} // namespace

std::string FindWingdingsFontFile() {
    static std::once_flag once;
    static std::string found;
    std::call_once(once, [] {
        namespace fs = std::filesystem;
        std::vector<fs::path> dirs;
        const fs::path exeDir = std::string(g_game_dir);
        if (!exeDir.empty()) {
            dirs.push_back(exeDir / "Windows" / "Fonts"); // guest C:\Windows\Fonts
            dirs.push_back(exeDir / "Fonts");
            dirs.push_back(exeDir);
        }
#ifdef _WIN32
        if (const char* windir = std::getenv("WINDIR")) dirs.push_back(fs::path(windir) / "Fonts");
#else
        if (const char* home = std::getenv("HOME")) {
            dirs.push_back(fs::path(home) / ".local/share/fonts");
            dirs.push_back(fs::path(home) / ".fonts");
        }
        for (const char* d : {"/usr/share/fonts/TTF", "/usr/share/fonts/truetype/msttcorefonts",
                              "/usr/share/fonts/msttcorefonts", "/usr/share/fonts/truetype",
                              "/usr/share/fonts", "/usr/local/share/fonts"})
            dirs.push_back(d);
#endif
        for (const auto& d : dirs) {
            found = FindFileNoCase(d, "wingding.ttf");
            if (!found.empty()) break;
        }
        LOG_INFO << "[GDI32] Wingdings font: " << (found.empty() ? "not found, using built-in glyphs" : found) << std::endl;
    });
    return found;
}

bool DrawSymbolFontText(void* hdc, int x, int y, const char* lpString, int c) {
    if (c <= 0 || !lpString) return false;
    auto it = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (it == s_deviceContexts.end()) return false;
    GdiContext& ctx = it->second;
    auto fi = s_fonts.find(ctx.selectedFont);
    if (fi == s_fonts.end() || !IsWingdingsFace(fi->second.faceName)) return false;
    // Window DCs only; memory and DirectDraw DCs keep the existing text paths.
    if (ctx.selectedBitmap != 0 || ctx.ddrawSurfaceAddr != 0 || ctx.targetWindow == 0) return false;
    const uint8_t* str = guest::ptr((uintptr_t)lpString);
    if (!str) return false;

    const int lfHeight = fi->second.height;
    std::vector<GlyphMask> glyphs;
    {
        std::lock_guard<std::mutex> lock(g_symbolMutex);
        const std::string path = FindWingdingsFontFile();
        SymbolFace* face = path.empty() ? nullptr : OpenWingdings(path, lfHeight);
        const int cellH = lfHeight > 0 ? lfHeight : (lfHeight < 0 ? (-lfHeight * 6 + 2) / 5 : 16);
        for (int i = 0; i < c; ++i) {
            GlyphMask g;
            if (!(face && RenderFromFont(*face, str[i], g))) {
                if (str[i] != 0xFF) {
                    // Only the flag is drawn without the font; leave a blank advance.
                    g.h = cellH; g.w = std::max(1, cellH / 2); g.ascent = (cellH * 4) / 5;
                    g.bits.assign((size_t)g.w * g.h, 0);
                } else {
                    RenderFlagFallback(cellH, g);
                }
            }
            glyphs.push_back(std::move(g));
        }
    }

    int totalW = 0, cellH = 0, ascent = 0;
    for (const auto& g : glyphs) {
        totalW += g.w;
        cellH = std::max(cellH, g.h);
        ascent = std::max(ascent, g.ascent);
    }
    if (totalW <= 0 || cellH <= 0) return true;

    const bool updateCP = (ctx.textAlign & 1) != 0;
    if (updateCP) { x = ctx.currentX; y = ctx.currentY; }
    int devX = x, devY = y;
    ApplyTransform(ctx.windowOrgX, ctx.windowOrgY, ctx.viewportOrgX, ctx.viewportOrgY, devX, devY);

    const uint32_t align = ctx.textAlign;
    if ((align & 6) == 6) devX -= totalW / 2;     // TA_CENTER
    else if (align & 2) devX -= totalW;           // TA_RIGHT
    if ((align & 0x18) == 0x18) devY -= ascent;   // TA_BASELINE
    else if (align & 8) devY -= cellH;            // TA_BOTTOM
    if (updateCP && (align & 6) != 6) ctx.currentX = (align & 2) ? x - totalW : x + totalW;

    // Compose the string into one mask so it is a single accumulator write.
    std::vector<uint8_t> mask((size_t)totalW * cellH, 0);
    int penX = 0;
    for (const auto& g : glyphs) {
        const int oy = ascent - g.ascent;
        for (int gy = 0; gy < g.h; ++gy) {
            const int my = gy + oy;
            if (my < 0 || my >= cellH) continue;
            for (int gx = 0; gx < g.w; ++gx)
                if (g.bits[(size_t)gy * g.w + gx]) mask[(size_t)my * totalW + penX + gx] = 1;
        }
        penX += g.w;
    }

    if (ctx.bkMode == 2) { // OPAQUE
        std::vector<uint8_t> full(mask.size(), 1);
        User32::SurfaceFillMask(ctx.targetWindow, full.data(), devX, devY, totalW, cellH,
                                      ResolveDCColor(ctx.bkColor, ctx), ctx.isWindowDC);
    }
    User32::SurfaceFillMask(ctx.targetWindow, mask.data(), devX, devY, totalW, cellH,
                                  ResolveDCColor(ctx.textColor, ctx), ctx.isWindowDC);
    return true;
}

int GetTextExtentPointA(void* hdc, const char* lpString, int cbString, void* lpSize) {
    if (cbString < 0) { guest::set_last_error(87); return 0; } // negative counts fail (gdi32:font test_text_extents)
    if (TtGetTextExtent(hdc, lpString, cbString, lpSize, false)) return 1;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    LOG_INFO << "[GDI32] GetTextExtentPointA(hdc=0x" << std::hex << dcHandle << std::dec << ", cbString=" << cbString << ")" << std::endl;
    
    int width = cbString * 8; 
    int height = 16;
    
    if (s_deviceContexts.count(dcHandle)) {
        uint32_t fontHandle = s_deviceContexts[dcHandle].selectedFont;
        if (s_fonts.count(fontHandle)) {
            height = s_fonts[fontHandle].height;
            if (height < 0) height = -height;
            if (height == 0) height = 16;
            width = cbString * (height / 2); 
        }
    }

    if (lpSize) {
        guest::wr32((uintptr_t)lpSize, width);
        guest::wr32((uintptr_t)lpSize + 4, height);
    }
    return 1;
}

int GetTextExtentPoint32A(void* hdc, const char* lpString, int c, void* lpSize) {
    if (c < 0) { guest::set_last_error(87); return 0; } // negative counts fail (gdi32:font test_text_extents)
    LOG_INFO << "[GDI32] GetTextExtentPoint32A(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", c=" << c << ")" << std::endl;
    return GetTextExtentPointA(hdc, lpString, c, lpSize);
}

int GetTextExtentPoint32W(void* hdc, const wchar_t* lpString, int c, void* lpSize) {
    if (c < 0) { guest::set_last_error(87); return 0; } // negative counts fail (gdi32:font test_text_extents)
    if (TtGetTextExtent(hdc, lpString, c, lpSize, true)) return 1;
    LOG_INFO << "[GDI32] GetTextExtentPoint32W(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", c=" << c << ")" << std::endl;
    if (lpSize) {
        // [VM] UNIMPLEMENTED: GDI32.dll!GetTextExtentPoint32W (returning 8*c x 16)
        guest::wr32((uintptr_t)lpSize, c * 8);
        guest::wr32((uintptr_t)lpSize + 4, 16);
        return 1;
    }
    return 0;
}

int GetTextExtentPointW(void* hdc, const wchar_t* lpString, int cbString, void* lpSize) {
    if (cbString < 0) { guest::set_last_error(87); return 0; } // negative counts fail (gdi32:font test_text_extents)
    if (TtGetTextExtent(hdc, lpString, cbString, lpSize, true)) return 1;
    LOG_INFO << "[GDI32] GetTextExtentPointW(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", cbString=" << cbString << ")" << std::endl;
    if (lpSize) {
        guest::wr32((uintptr_t)lpSize, cbString * 8);
        guest::wr32((uintptr_t)lpSize + 4, 16);
        return 1;
    }
    return 0;
}

} // namespace Gdi32
