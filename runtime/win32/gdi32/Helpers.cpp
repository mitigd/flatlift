// Description: Cross-file shared helpers (non-static) used by multiple GDI sub-files
#include "gdi32.hpp"
#include "internal.hpp"
#include "StretchMap.h"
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
#include <unordered_map>
#include <vector>
#include <cmath>

namespace Gdi32 {


// ============================================================

// 16bpp DIB/DDB pixel -> 8-bit channels. BI_BITFIELDS bitmaps use their masks
// (R5G6B5, ...); anything else is X1R5G5B5. Each channel is scaled to the
// full 0..255 range (top bits replicated), so white reads back as 0xFFFFFF.
static inline uint8_t Expand16Channel(uint32_t v, uint32_t mask) {
    if (!mask) return 0;
    int shift = 0;
    while (!(mask & 1u)) { mask >>= 1; ++shift; }
    int bits = 0;
    while (mask & 1u) { mask >>= 1; ++bits; }
    uint32_t c = (v >> shift) & ((1u << bits) - 1);
    if (bits >= 8) return (uint8_t)(c >> (bits - 8));
    uint32_t out = c << (8 - bits);
    for (int have = bits; have < 8; have += bits) out |= out >> bits;
    return (uint8_t)out;
}
void Decode16(uint16_t c16, const GdiBitmap& bmp, uint8_t& r, uint8_t& g, uint8_t& b) {
    const bool fields = bmp.biCompression == 3 && bmp.rMask && bmp.gMask && bmp.bMask;
    r = Expand16Channel(c16, fields ? bmp.rMask : 0x7C00);
    g = Expand16Channel(c16, fields ? bmp.gMask : 0x03E0);
    b = Expand16Channel(c16, fields ? bmp.bMask : 0x001F);
}
// 32bpp BI_BITFIELDS with masks other than 00FF0000/0000FF00/000000FF.
// The standard masks are the BI_RGB layout, top byte included, and GDI
// treats them exactly like BI_RGB.
bool HasCustom32Masks(const GdiBitmap& bmp) {
    return bmp.bpp == 32 && bmp.biCompression == 3 && bmp.rMask && bmp.gMask && bmp.bMask &&
           !(bmp.rMask == 0xFF0000 && bmp.gMask == 0xFF00 && bmp.bMask == 0xFF);
}
bool Same32Masks(const GdiBitmap& a, const GdiBitmap& b) {
    return a.rMask == b.rMask && a.gMask == b.gMask && a.bMask == b.bMask;
}
void Decode32(uint32_t c32, const GdiBitmap& bmp, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (HasCustom32Masks(bmp)) {
        r = Expand16Channel(c32, bmp.rMask);
        g = Expand16Channel(c32, bmp.gMask);
        b = Expand16Channel(c32, bmp.bMask);
    } else {
        b = (uint8_t)c32; g = (uint8_t)(c32 >> 8); r = (uint8_t)(c32 >> 16);
    }
}

// 8-bit channels -> 16bpp pixel, the inverse of Decode16 (masks for
// BI_BITFIELDS, else X1R5G5B5).
static inline uint32_t Pack16Channel(uint32_t v, uint32_t mask) {
    if (!mask) return 0;
    int shift = 0, bits = 0;
    while (!(mask & (1u << shift))) ++shift;
    while (shift + bits < 32 && (mask & (1u << (shift + bits)))) ++bits;
    return (bits >= 8 ? (v << (shift + bits - 8)) : ((v >> (8 - bits)) << shift)) & mask;
}
uint16_t Encode16(uint8_t r, uint8_t g, uint8_t b, const GdiBitmap& bmp) {
    const bool fields = bmp.biCompression == 3 && bmp.rMask && bmp.gMask && bmp.bMask;
    return (uint16_t)(Pack16Channel(r, fields ? bmp.rMask : 0x7C00) |
                      Pack16Channel(g, fields ? bmp.gMask : 0x03E0) |
                      Pack16Channel(b, fields ? bmp.bMask : 0x001F));
}

// Effective 16bpp masks: BI_BITFIELDS masks, else X1R5G5B5.
bool Same16Format(const GdiBitmap& a, const GdiBitmap& b) {
    auto m = [](const GdiBitmap& x, int i) -> uint32_t {
        const bool f = x.biCompression == 3 && x.rMask && x.gMask && x.bMask;
        static const uint32_t def[3] = {0x7C00, 0x03E0, 0x001F};
        return f ? (i == 0 ? x.rMask : i == 1 ? x.gMask : x.bMask) : def[i];
    };
    return a.bpp == 16 && b.bpp == 16 && m(a, 0) == m(b, 0) && m(a, 1) == m(b, 1) && m(a, 2) == m(b, 2);
}

// Colour -> colour-table index when converting a blit source into an
// indexed DIB, as Wine's convert_to_8/4/1: nearest entry by squared
// distance, first match wins. quantize looks the colour up by the 5 msbs
// of each channel (centred: (c & 0xF8) | 4), which is what Windows does for
// a direct-colour BitBlt source into 8bpp and AlphaBlend into 8/4bpp.
uint32_t IndexedBlitIndex(const GdiBitmap& dst, uint8_t r, uint8_t g, uint8_t b, bool quantize) {
    if (quantize) { r = (r & 0xF8) | 4; g = (g & 0xF8) | 4; b = (b & 0xF8) | 4; }
    const size_t n = std::min(dst.colorTable.size(), (size_t)1 << dst.bpp);
    uint32_t best = 0, bestDiff = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        const uint32_t q = dst.colorTable[i];
        const int dr = (int)r - (int)((q >> 16) & 0xFF), dg = (int)g - (int)((q >> 8) & 0xFF), db = (int)b - (int)(q & 0xFF);
        const uint32_t d = (uint32_t)(dr * dr + dg * dg + db * db);
        if (d == 0) return (uint32_t)i;
        if (d < bestDiff) { bestDiff = d; best = (uint32_t)i; }
    }
    return best;
}
// Wine's ordered-dither matrix (dibdrv/primitives.c), used when a pattern
// brush is converted for a 1bpp DIB.
static const uint8_t kBayer16[16][16] = {
    {   0, 128,  32, 160,   8, 136,  40, 168,   2, 130,  34, 162,  10, 138,  42, 170 },
    { 192,  64, 224,  96, 200,  72, 232, 104, 194,  66, 226,  98, 202,  74, 234, 106 },
    {  48, 176,  16, 144,  56, 184,  24, 152,  50, 178,  18, 146,  58, 186,  26, 154 },
    { 240, 112, 208,  80, 248, 120, 216,  88, 242, 114, 210,  82, 250, 122, 218,  90 },
    {  12, 140,  44, 172,   4, 132,  36, 164,  14, 142,  46, 174,   6, 134,  38, 166 },
    { 204,  76, 236, 108, 196,  68, 228, 100, 206,  78, 238, 110, 198,  70, 230, 102 },
    {  60, 188,  28, 156,  52, 180,  20, 148,  62, 190,  30, 158,  54, 182,  22, 150 },
    { 252, 124, 220,  92, 244, 116, 212,  84, 254, 126, 222,  94, 246, 118, 214,  86 },
    {   3, 131,  35, 163,  11, 139,  43, 171,   1, 129,  33, 161,   9, 137,  41, 169 },
    { 195,  67, 227,  99, 203,  75, 235, 107, 193,  65, 225,  97, 201,  73, 233, 105 },
    {  51, 179,  19, 147,  59, 187,  27, 155,  49, 177,  17, 145,  57, 185,  25, 153 },
    { 243, 115, 211,  83, 251, 123, 219,  91, 241, 113, 209,  81, 249, 121, 217,  89 },
    {  15, 143,  47, 175,   7, 135,  39, 167,  13, 141,  45, 173,   5, 133,  37, 165 },
    { 207,  79, 239, 111, 199,  71, 231, 103, 205,  77, 237, 109, 197,  69, 229, 101 },
    {  63, 191,  31, 159,  55, 183,  23, 151,  61, 189,  29, 157,  53, 181,  21, 149 },
    { 255, 127, 223,  95, 247, 119, 215,  87, 253, 125, 221,  93, 245, 117, 213,  85 },
};
// A pattern-brush colour dithered to black or white at pattern position
// (x, y), as Windows realizes a pattern for a one-bit target: black stays
// black, any other colour turns white once its luminance plus the matrix
// value reaches 255 (so white always stays white).
bool DitherMonoWhite(uint8_t r, uint8_t g, uint8_t b, int x, int y) {
    if (!(r | g | b)) return false;
    return (30 * r + 59 * g + 11 * b) / 100 + kBayer16[y & 15][x & 15] >= 255;
}
// That black or white, then the nearest entry of a 1bpp DIB's colour table.
uint32_t DitherMonoIndex(const GdiBitmap& dst, uint8_t r, uint8_t g, uint8_t b, int x, int y) {
    const uint8_t v = DitherMonoWhite(r, g, b, x, y) ? 255 : 0;
    return IndexedBlitIndex(dst, v, v, v, false);
}

// Two indexed DIBs of one depth whose colour tables match (Wine's
// color_tables_match): blits copy and ROP the raw indices.
bool SameIndexedFormat(const GdiBitmap& a, const GdiBitmap& b) {
    if (a.bpp > 8 || a.bpp != b.bpp || !a.guestBitsAddr || !b.guestBitsAddr) return false;
    const size_t n = (size_t)1 << a.bpp;
    if (a.colorTable.size() < n || b.colorTable.size() < n) return a.colorTable == b.colorTable;
    for (size_t i = 0; i < n; ++i)
        if ((a.colorTable[i] & 0xFFFFFF) != (b.colorTable[i] & 0xFFFFFF)) return false;
    return true;
}
// Read / write index x of a 1/4/8bpp row.
uint32_t GetIndexedPixel(const uint8_t* row, int x, int bpp) {
    if (bpp == 8) return row[x];
    if (bpp == 4) return (x & 1) ? (row[x >> 1] & 0x0F) : (row[x >> 1] >> 4);
    return (row[x >> 3] >> (7 - (x & 7))) & 1;
}
void PutIndexedPixel(uint8_t* row, int x, int bpp, uint32_t idx) {
    if (bpp == 8) { row[x] = (uint8_t)idx; return; }
    if (bpp == 4) {
        uint8_t& v = row[x >> 1];
        v = (x & 1) ? (uint8_t)((v & 0xF0) | (idx & 0x0F)) : (uint8_t)((v & 0x0F) | ((idx & 0x0F) << 4));
        return;
    }
    const uint8_t bit = (uint8_t)(0x80 >> (x & 7));
    row[x >> 3] = (idx & 1) ? (uint8_t)(row[x >> 3] | bit) : (uint8_t)(row[x >> 3] & ~bit);
}

// 8-bit channels -> 32bpp pixel through custom BI_BITFIELDS masks, as
// Wine's put_field: wider channels get zero low bits, narrower ones keep
// the top bits, and bits outside the masks are 0.
uint32_t Encode32(uint8_t r, uint8_t g, uint8_t b, const GdiBitmap& bmp) {
    return Pack16Channel(r, bmp.rMask) | Pack16Channel(g, bmp.gMask) | Pack16Channel(b, bmp.bMask);
}
// COLORREF-order (0x00BBGGRR) -> custom-mask pixel.
uint32_t Encode32Ref(uint32_t ref, const GdiBitmap& bmp) {
    return Encode32((uint8_t)ref, (uint8_t)(ref >> 8), (uint8_t)(ref >> 16), bmp);
}
// Store a colour into a 32bpp pixel: custom masks encode through them,
// anything else is B,G,R plus the given top byte.
void Put32(uint8_t* p, uint8_t r, uint8_t g, uint8_t b, uint8_t top, const GdiBitmap& bmp) {
    if (HasCustom32Masks(bmp)) { *(uint32_t*)p = Encode32(r, g, b, bmp); return; }
    p[0] = b; p[1] = g; p[2] = r; p[3] = top;
}

// Previously static helpers promoted to non-static for cross-file access.
void ApplyTransform(int windowOrgX, int windowOrgY, int viewportOrgX, int viewportOrgY, int& x, int& y) {
    x = x - windowOrgX + viewportOrgX;
    y = y - windowOrgY + viewportOrgY;
}

uint8_t ResolveToNearestIndex(uint32_t color, uint32_t paletteAddr) {
    // If it is a GDI logical palette handle (0x5000-0x6000) or 0
    if (paletteAddr == 0 || (paletteAddr >= 0x5000 && paletteAddr <= 0x6000)) {
        uint32_t gdiPal = paletteAddr;
        if (gdiPal == 0) {
            gdiPal = s_lastRealizedPalette;
            if (gdiPal == 0) gdiPal = s_lastCreatedGdiPalette;
        }
        
        if (gdiPal >= 0x5000 && gdiPal <= 0x6000) {
            uint32_t gdiEntries[256];
            if (GetGdiPaletteEntries(gdiPal, gdiEntries, 256)) {
                uint8_t r = color & 0xFF;
                uint8_t g = (color >> 8) & 0xFF;
                uint8_t b = (color >> 16) & 0xFF;
                int minDistance = 1000000;
                uint8_t bestIndex = 0;
                for (int i = 0; i < 256; i++) {
                    uint32_t entry = gdiEntries[i];
                    int dr = r - (entry & 0xFF);
                    int dg = g - ((entry >> 8) & 0xFF);
                    int db = b - ((entry >> 16) & 0xFF);
                    int dist = dr*dr + dg*dg + db*db;
                    if (dist < minDistance) {
                        minDistance = dist;
                        bestIndex = (uint8_t)i;
                        if (dist == 0) break;
                    }
                }
                return bestIndex;
            }
        }
        return (uint8_t)color;
    }

    // Otherwise, check if it is a valid DirectDraw palette guest memory address
    DDraw::InternalPalette pal;
    if (DDraw::DDrawInternal::GetPalette(paletteAddr, pal)) {
        uint8_t r = color & 0xFF;
        uint8_t g = (color >> 8) & 0xFF;
        uint8_t b = (color >> 16) & 0xFF;
        int minDistance = 1000000;
        uint8_t bestIndex = 0;
        for (int i = 0; i < 256; i++) {
            int dr = r - pal.entries[i].peRed;
            int dg = g - pal.entries[i].peGreen;
            int db = b - pal.entries[i].peBlue;
            int dist = dr*dr + dg*dg + db*db;
            if (dist < minDistance) {
                minDistance = dist;
                bestIndex = (uint8_t)i;
                if (dist == 0) break;
            }
        }
        return bestIndex;
    }

    return (uint8_t)color;
}

bool ResolvePaletteIndexToRgb(uint8_t idx, uint32_t paletteAddr, uint8_t& r, uint8_t& g, uint8_t& b) {
    uint32_t pal = paletteAddr;
    if (pal == 0) pal = s_lastRealizedPalette;
    if (pal == 0) pal = s_lastCreatedGdiPalette;
    if (pal == 0) return false;

    uint32_t entries[256];
    if (!GetGdiPaletteEntries(pal, entries, 256)) return false;
    uint32_t color = entries[idx];
    r = (uint8_t)(color & 0xFF);
    g = (uint8_t)((color >> 8) & 0xFF);
    b = (uint8_t)((color >> 16) & 0xFF);
    return true;
}

// DIB_PAL_COLORS entry: a WORD index into the DC's logical palette, wrapped
// modulo the palette's size (gdi32:bitmap test_SetDIBits). With no palette
// selected, falls back to ResolvePaletteIndexToRgb's last-realized palette.
bool ResolveDibPalColor(uint16_t palIdx, uint32_t hPalette, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (hPalette != 0 && hPalette != 0xF00F) {
        auto it = s_palettes.find(hPalette);
        if (it != s_palettes.end() && !it->second.entries.empty()) {
            const uint32_t c = it->second.entries[palIdx % it->second.entries.size()];
            r = (uint8_t)c; g = (uint8_t)(c >> 8); b = (uint8_t)(c >> 16);
            return true;
        }
    }
    if (hPalette == 0xF00F) {
        const uint32_t c = ResolveColor(0x01000000u | (palIdx % 20u), 0xF00F);
        r = (uint8_t)c; g = (uint8_t)(c >> 8); b = (uint8_t)(c >> 16);
        return true;
    }
    return ResolvePaletteIndexToRgb((uint8_t)palIdx, hPalette, r, g, b);
}

void MarkPrimarySurfaceDirty() {
    uint32_t primaryAddr = DDraw::DDrawSurfaceInternal::GetPrimarySurface();
    if (primaryAddr != 0) {
        auto primary = DDraw::DDrawSurfaceInternal::GetSurface(primaryAddr);
        if (primary) {
            primary->MarkDirty();
        }
    }
}


uint32_t ResolveColor(uint32_t colorRef, uint32_t hPalette) {
    LOG_DEBUG << "[GDI32] ResolveColor(colorRef=0x" << std::hex << colorRef << ", hPalette=0x" << hPalette << std::dec << ")" << std::endl;
    // Check if it's a palette index (0x0100iiii) or palette-relative RGB (0x02bbggrr)
    // For 0x02..., we just interpret as RGB.
    // For 0x01..., we need to look it up.
    
    if (colorRef & 0x01000000u) {
        // Palette Index
        uint16_t index = (uint16_t)(colorRef & 0xFFFF);
        
        uint32_t palToUse = hPalette;
        if (palToUse == 0) {
            palToUse = s_lastRealizedPalette;
            if (palToUse == 0) palToUse = s_lastCreatedGdiPalette;
        }
        
        // DEFAULT_PALETTE: its 20 entries; out-of-range indices give entry 0.
        if (palToUse == 0xF00F) {
            static const uint32_t kDefault20[20] = { // COLORREF 0x00BBGGRR
                0x000000, 0x000080, 0x008000, 0x008080, 0x800000, 0x800080, 0x808000, 0xC0C0C0,
                0xC0DCC0, 0xF0CAA6, 0xF0FBFF, 0xA4A0A0, 0x808080, 0x0000FF, 0x00FF00, 0x00FFFF,
                0xFF0000, 0xFF00FF, 0xFFFF00, 0xFFFFFF
            };
            return kDefault20[index < 20 ? index : 0];
        }

        // Lookup in GdiPalette if available; out-of-range indices map to entry 0.
        if (palToUse != 0) {
             auto it = s_palettes.find(palToUse);
             if (it != s_palettes.end() && !it->second.entries.empty()) {
                 return it->second.entries[index < it->second.entries.size() ? index : 0] & 0xFFFFFF;
             }
        }
        
        // Fallback simple default VGA palette if index < 20 and no logical palette matches
        if (index < 20) {
             static const uint32_t vgaPalette[20] = {
                 0x000000, 0x000080, 0x008000, 0x008080, 0x800000, 0x800080, 0x808000, 0xC0C0C0,
                 0xC0DCC0, 0xA6CAF0, 0xFFFBF0, 0xA0A0A4, 0x808080, 0xFF0000, 0x00FF00, 0xFFFF00,
                 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF
             };
             return vgaPalette[index] & 0xFFFFFF;
        }
        
        return 0x000000; // Default black
    }
    
    // DIBINDEX has no RGB meaning without a destination colour table.
    if ((colorRef >> 16) == 0x10FF) return 0;
    // RGB (0x00bbggrr)
    return colorRef & 0xFFFFFF;
}

// True when hdc draws into a monochrome DDB.
bool IsMonoDC(uint32_t hdc) {
    auto it = s_deviceContexts.find(hdc);
    if (it == s_deviceContexts.end() || it->second.ddrawSurfaceAddr || !it->second.selectedBitmap) return false;
    auto bmpIt = s_bitmaps.find(it->second.selectedBitmap);
    return bmpIt != s_bitmaps.end() && bmpIt->second.monochrome;
}

// Nearest of black/white (COLORREF in, 0 or 0xFFFFFF out), as SetPixel,
// GetPixel and GetNearestColor resolve colours on a monochrome DDB.
uint32_t NearestMonoColor(uint32_t rgb) {
    const int r = rgb & 0xFF, g = (rgb >> 8) & 0xFF, b = (rgb >> 16) & 0xFF;
    const int toBlack = r * r + g * g + b * b;
    const int toWhite = (255 - r) * (255 - r) + (255 - g) * (255 - g) + (255 - b) * (255 - b);
    return toBlack < toWhite ? 0x000000 : 0xFFFFFF;
}

// Pen and brush colours on a monochrome DDB: exact black/white map to
// themselves, the DC background colour to its nearest pixel, and anything
// else to the opposite pixel (gdi32:bitmap test_bitmap_colors / is_black_pen).
uint32_t MonoPenBrushColor(uint32_t hdc, uint32_t rgb) {
    rgb &= 0xFFFFFF;
    if (rgb == 0x000000 || rgb == 0xFFFFFF) return rgb;
    auto it = s_deviceContexts.find(hdc);
    if (it == s_deviceContexts.end()) return NearestMonoColor(rgb);
    const uint32_t bk = ResolveDCColor(it->second.bkColor, it->second) & 0xFFFFFF;
    const uint32_t bkPixel = NearestMonoColor(bk);
    return rgb == bk ? bkPixel : (bkPixel ^ 0xFFFFFF);
}

bool DibColorToIndex(uint32_t hbmp, uint32_t hdc, uint32_t colorRef, uint32_t& idx, uint32_t& rgb) {
    auto bmpIt = s_bitmaps.find(hbmp);
    if (bmpIt == s_bitmaps.end()) return false;
    const GdiBitmap& bmp = bmpIt->second;
    if (!bmp.guestBitsAddr || bmp.bpp > 8 || bmp.colorTable.empty() || !bmp.palIndices.empty()) return false;
    const auto quadToRgb = [](uint32_t q) { return ((q & 0xFF) << 16) | (q & 0xFF00) | ((q >> 16) & 0xFF); };
    const uint32_t n = (uint32_t)bmp.colorTable.size();
    if ((colorRef >> 16) == 0x10FF) { // DIBINDEX(i)
        idx = colorRef & 0xFFFF;
        if (idx >= (1u << bmp.bpp)) idx = 0;
        rgb = idx < n ? quadToRgb(bmp.colorTable[idx]) : 0;
        return true;
    }
    auto dcIt = s_deviceContexts.find(hdc);
    const uint32_t target = dcIt != s_deviceContexts.end() ? ResolveDCColor(colorRef, dcIt->second)
                                                            : (colorRef & 0xFFFFFF);
    const int tr = target & 0xFF, tg = (target >> 8) & 0xFF, tb = (target >> 16) & 0xFF;
    int best = 0x7FFFFFFF;
    idx = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t q = bmp.colorTable[i];
        const int dr = (int)((q >> 16) & 0xFF) - tr, dg = (int)((q >> 8) & 0xFF) - tg, db = (int)(q & 0xFF) - tb;
        const int dist = dr * dr + dg * dg + db * db;
        if (dist < best) { best = dist; idx = i; if (!dist) break; }
    }
    rgb = quadToRgb(bmp.colorTable[idx]);
    return true;
}

// Index of a pen / solid or hatch brush / text colour on an indexed DIB, as
// Wine's get_pixel_color(mono_fixup = TRUE): on a 1bpp DIB a colour that is
// neither table entry takes the background's index when it is the DC
// background colour, the other index otherwise.
bool DibFgIndex(uint32_t hbmp, uint32_t hdc, uint32_t colorRef, uint32_t& idx) {
    uint32_t rgb = 0;
    if (!DibColorToIndex(hbmp, hdc, colorRef, idx, rgb)) return false;
    auto bIt = s_bitmaps.find(hbmp);
    const GdiBitmap& bmp = bIt->second;
    if (bmp.bpp != 1 || bmp.colorTable.size() < 2 || (colorRef >> 16) == 0x10FF) return true;
    auto dcIt = s_deviceContexts.find(hdc);
    if (dcIt == s_deviceContexts.end()) return true;
    const uint32_t target = ResolveDCColor(colorRef, dcIt->second) & 0xFFFFFF;
    for (uint32_t i = 0; i < 2; ++i) {
        const uint32_t q = bmp.colorTable[i];
        if ((((q & 0xFF) << 16) | (q & 0xFF00) | ((q >> 16) & 0xFF)) == target) { idx = i; return true; }
    }
    const uint32_t bk = dcIt->second.bkColor;
    uint32_t bkIdx = 0;
    DibColorToIndex(hbmp, hdc, bk, bkIdx, rgb);
    idx = (colorRef == bk) ? bkIdx : (bkIdx ^ 1u);
    return true;
}
// Background index next to fgIdx (dashed pens, opaque hatches): the DC
// background colour, except on 1bpp, where it is the inverse of the
// foreground unless the foreground is the background colour itself.
uint32_t DibBgIndex(uint32_t hbmp, uint32_t hdc, uint32_t fgColorRef, uint32_t fgIdx, uint32_t fallback) {
    auto bIt = s_bitmaps.find(hbmp);
    auto dcIt = s_deviceContexts.find(hdc);
    if (bIt == s_bitmaps.end() || dcIt == s_deviceContexts.end()) return fallback;
    if (bIt->second.bpp == 1) return (fgColorRef != dcIt->second.bkColor) ? (fgIdx ^ 1u) : fgIdx;
    uint32_t idx = 0, rgb = 0;
    return DibColorToIndex(hbmp, hdc, dcIt->second.bkColor, idx, rgb) ? idx : fallback;
}

bool GetGdiPaletteEntries(uint32_t handle, uint32_t* entries, int maxEntries) {
    auto it = s_palettes.find(handle);
    if (it == s_palettes.end()) return false;
    
    int count = std::min((int)it->second.entries.size(), maxEntries);
    for (int i = 0; i < count; i++) {
        uint32_t pe = it->second.entries[i];
        uint8_t r = pe & 0xFF;
        uint8_t g = (pe >> 8) & 0xFF;
        uint8_t b = (pe >> 16) & 0xFF;
        
        // Store as R, G, B, A in bytes within the uint32_t to match DDraw expectations.
        entries[i] = (255 << 24) | (b << 16) | (g << 8) | r;
    }
    return true;
}

void* CreateDirectDrawSurfaceDC(uint32_t surfaceAddr, uint32_t preferredHandle) {
    LOG_INFO << "[GDI32] CreateDirectDrawSurfaceDC(surfaceAddr=0x" << std::hex << surfaceAddr << std::dec << ")" << std::endl;
    // Reuse the surface's previous DC handle when still free: some games
    // (Barbie Pet Rescue) cache the HDC across ReleaseDC/GetDC cycles.
    uint32_t handle = (preferredHandle >= 0x1000 && preferredHandle < 0x2FFE &&
                       s_deviceContexts.find(preferredHandle) == s_deviceContexts.end())
                          ? preferredHandle
                          : AllocDCHandle();
    
    GdiContext ctx;
    ctx.handle = handle;
    ctx.targetWindow = 0;
    ctx.isMemDC = true;
    ctx.ddrawSurfaceAddr = surfaceAddr;
    ctx.textColor = 0x00000000;
    ctx.bkColor = 0x00FFFFFF;
    ctx.bkMode = 1; // TRANSPARENT
    ctx.selectedBitmap = 0;
    ctx.selectedBrush = 0xF000; // WHITE_BRUSH
    ctx.selectedPen = 0xF007; // BLACK_PEN
    ctx.selectedFont = 0xF00D; // SYSTEM_FONT
    ctx.selectedPalette = 0; // Stock DEFAULT_PALETTE (0xF00F), not an IDirectDrawPalette*

    // Create a DIBSection wrapper bitmap for GetCurrentObject(OBJ_BITMAP),
    // GetObjectA(DIBSECTION), and GetDIBColorTable.
    auto surface = DDraw::DDrawSurfaceInternal::GetSurface(surfaceAddr);
    int clientX = 0, clientY = 0;
    if (surface && surface->isPrimary && DDraw::CooperativeWindow() != 0 &&
        User32::WindowedClientOrigin(DDraw::CooperativeWindow(), clientX, clientY)) {
        ctx.viewportOrgX = -clientX;
        ctx.viewportOrgY = -clientY;
    }
    if (surface) {
        uint32_t bmpHandle = AllocBitmapHandle();
        if (bmpHandle) {
            GdiBitmap bmp;
            bmp.handle = bmpHandle;
            bmp.width = (int)surface->width;
            bmp.height = (int)surface->height;
            bmp.bpp = (int)surface->bpp;
            bmp.guestBitsAddr = surface->guestBufferAddr;
            bmp.isDDrawDIB = true;
            if (surface->bpp == 16) {
                bmp.biCompression = 3; // BI_BITFIELDS
                bmp.rMask = surface->rBitMask ? surface->rBitMask : 0xF800;
                bmp.gMask = surface->gBitMask ? surface->gBitMask : 0x07E0;
                bmp.bMask = surface->bBitMask ? surface->bBitMask : 0x001F;
            }
            if (surface->bpp <= 8) {
                bmp.colorTable.resize(256, 0);
                uint32_t palAddr = surface->paletteAddr;
                if (palAddr == 0) {
                    uint32_t primaryAddr = DDraw::DDrawSurfaceInternal::GetPrimarySurface();
                    if (primaryAddr != 0) {
                        auto primary = DDraw::DDrawSurfaceInternal::GetSurface(primaryAddr);
                        if (primary && primary->paletteAddr != 0) palAddr = primary->paletteAddr;
                    }
                }
                DDraw::InternalPalette pal;
                if (palAddr != 0 && DDraw::DDrawInternal::GetPalette(palAddr, pal)) {
                    for (int i = 0; i < 256; ++i) {
                        const auto& e = pal.entries[i];
                        bmp.colorTable[i] = (uint32_t)e.peBlue | ((uint32_t)e.peGreen << 8) | ((uint32_t)e.peRed << 16);
                    }
                }
            }
            s_bitmaps[bmpHandle] = std::move(bmp);
            ctx.selectedBitmap = bmpHandle;
        }
    }
    
    s_deviceContexts[handle] = ctx;
    return (void*)(uintptr_t)handle;
}

void DestroyDirectDrawSurfaceDC(void* hdc) {
    uint32_t handle = (uint32_t)(uintptr_t)hdc;
    LOG_INFO << "[GDI32] DestroyDirectDrawSurfaceDC(hdc=0x" << std::hex << handle << std::dec << ")" << std::endl;
    auto it = s_deviceContexts.find(handle);
    if (it != s_deviceContexts.end()) {
        if (it->second.ddrawSurfaceAddr) {
            DDraw::DDrawSurfaceInternal::Synchronize(it->second.ddrawSurfaceAddr);
            auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
            if (surface) {
                surface->MarkDirty();
                MarkPrimarySurfaceDirty();  // Ensure primary surface is also marked dirty for deferred present thread
            }
            if (DDraw::ShouldPresentDirectDrawNow(false)) {
                DDraw::RenderDirectDrawFrame();
            }
        }
        if (it->second.selectedBitmap != 0) {
            auto bmpIt = s_bitmaps.find(it->second.selectedBitmap);
            if (bmpIt != s_bitmaps.end() && bmpIt->second.isDDrawDIB) {
                s_bitmaps.erase(bmpIt);
            }
        }
    }
    DeleteDC(hdc);
}


// ---------------------------------------------------------------------------
// Palette animation of already-drawn pixels.
// A 256-colour display recolours the screen when AnimatePalette changes the
// system palette; this engine converts DIB_PAL_COLORS pixels to true colour at
// draw time, so a game that draws a picture while its palette is faded to black
// and then fades in (KQ7's static title/scene images) stayed black.  Remember
// the palette index behind every pixel a window received and re-colour those
// pixels when the palette changes.
struct IndexedWindowLayer {
    uint32_t palette = 0;
    int w = 0, h = 0;
    std::vector<uint16_t> idx;     // palette index, 0x100 = not palette driven
    std::vector<uint32_t> shadow;  // BGRA last written for that pixel
};
static std::unordered_map<uint32_t, IndexedWindowLayer> s_indexedLayers;
static bool s_indexedRefreshing = false;

// Any other write into a window's retained layer (FillRect, BitBlt, a blit of
// non-palette data...) means those pixels are no longer palette driven, even
// if the colour written happens to equal what was there.
void GdiIndexLayerInvalidate(uint32_t hwnd, int dx, int dy, int w, int h) {
    if (s_indexedRefreshing) return;
    auto it = s_indexedLayers.find(hwnd);
    if (it == s_indexedLayers.end()) return;
    IndexedWindowLayer& L = it->second;
    const int x0 = std::max(dx, 0), y0 = std::max(dy, 0);
    const int x1 = std::min(dx + w, L.w), y1 = std::min(dy + h, L.h);
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) L.idx[(size_t)y * L.w + x] = 0x100;
}

static void RecordIndexedBlit(uint32_t hwnd, uint32_t palette, int dx, int dy, int w, int h,
                              const std::vector<uint16_t>& idx, const uint8_t* bgra) {
    IndexedWindowLayer& L = s_indexedLayers[hwnd];
    L.palette = palette;
    const int needW = std::max(L.w, dx + w), needH = std::max(L.h, dy + h);
    if (needW != L.w || needH != L.h) {
        std::vector<uint16_t> ni((size_t)needW * needH, 0x100);
        std::vector<uint32_t> ns((size_t)needW * needH, 0);
        for (int y = 0; y < L.h; ++y) {
            memcpy(&ni[(size_t)y * needW], &L.idx[(size_t)y * L.w], (size_t)L.w * 2);
            memcpy(&ns[(size_t)y * needW], &L.shadow[(size_t)y * L.w], (size_t)L.w * 4);
        }
        L.idx.swap(ni); L.shadow.swap(ns); L.w = needW; L.h = needH;
    }
    if ((long)w * h > 100000) {
        uint32_t hist[257] = {};
        for (uint16_t v : idx) hist[std::min<int>(v, 256)]++;
        int top[3] = {-1, -1, -1};
        for (int k = 0; k < 3; ++k) {
            uint32_t best = 0;
            for (int i = 0; i <= 256; ++i) {
                if (i == top[0] || i == top[1]) continue;
                if (hist[i] > best) { best = hist[i]; top[k] = i; }
            }
        }
        LOG_INFO << "[GDI32] Indexed blit " << w << "x" << h << " pal=0x" << std::hex << palette << std::dec
                 << " topIdx=" << top[0] << "(" << (top[0] >= 0 ? hist[top[0]] : 0) << ") "
                 << top[1] << "(" << (top[1] >= 0 ? hist[top[1]] : 0) << ") "
                 << top[2] << "(" << (top[2] >= 0 ? hist[top[2]] : 0) << ")" << std::endl;
    }
    const uint32_t* src = (const uint32_t*)bgra;
    for (int y = 0; y < h; ++y) {
        const int ty = dy + y;
        if (ty < 0 || ty >= L.h) continue;
        for (int x = 0; x < w; ++x) {
            const int tx = dx + x;
            if (tx < 0 || tx >= L.w) continue;
            L.idx[(size_t)ty * L.w + tx] = idx[(size_t)y * w + x];
            L.shadow[(size_t)ty * L.w + tx] = src[(size_t)y * w + x];
        }
    }
}

void RefreshIndexedWindows(uint32_t palette) {
    if (s_indexedLayers.empty()) return;
    uint32_t entries[256] = {};  // palettes shorter than 256 leave the rest black
    if (!GetGdiPaletteEntries(palette, entries, 256)) return;
    for (auto& kv : s_indexedLayers) {
        IndexedWindowLayer& L = kv.second;
        if (L.palette != palette) continue;
        std::vector<uint8_t> accum;
        int aw = 0, ah = 0;
        if (!User32::SurfaceCopy(kv.first, accum, aw, ah)) continue;
        uint32_t* px = (uint32_t*)accum.data();
        bool changed = false;
        const int cw = std::min(L.w, aw), ch = std::min(L.h, ah);
        for (int y = 0; y < ch; ++y) {
            for (int x = 0; x < cw; ++x) {
                const uint16_t i = L.idx[(size_t)y * L.w + x];
                if (i > 255) continue;
                uint32_t& shadow = L.shadow[(size_t)y * L.w + x];
                uint32_t& cur = px[(size_t)y * aw + x];
                if (cur != shadow) continue;  // something else drew here since
                const uint32_t c = entries[i];
                const uint32_t next = 0xFF000000u | ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
                if (next != cur) { cur = next; changed = true; }
                shadow = next;
            }
        }
        if (changed) {
            s_indexedRefreshing = true;
            User32::SurfaceBlit(kv.first, accum.data(), 0, 0, aw, ah);
            s_indexedRefreshing = false;
        }
    }
}

bool IsDIBFormatSupported(uint16_t bpp, uint32_t compr) {
    switch (bpp) {
        case 1: case 4: case 8: case 24: return compr == 0; // BI_RGB
        case 16: case 32: return compr == 0 || compr == 3;  // BI_RGB or BI_BITFIELDS
        default: return false;
    }
}

// Decodes BI_RLE8 (compr==1) or BI_RLE4 (compr==2) into a flat 8bpp buffer
// (row 0 = first decoded scanline). outValid marks written vs delta-skipped pixels.
bool DecodeRLE(const uint8_t* src, uint32_t sizeImg, int width, int numRows,
                      uint32_t compr, std::vector<uint8_t>& outIdx, std::vector<uint8_t>& outValid) {
    if (!src || width <= 0 || numRows <= 0) return false;
    outIdx.assign((size_t)width * numRows, 0);
    outValid.assign((size_t)width * numRows, 0);
    int x = 0, y = 0;
    uint32_t p = 0;
    while (p + 1 < sizeImg) {
        uint8_t count = src[p++];
        uint8_t val = src[p++];
        if (count > 0) {
            for (uint8_t i = 0; i < count; ++i) {
                if (x >= 0 && x < width && y >= 0 && y < numRows) {
                    uint8_t idx = (compr == 1) ? val : ((i & 1) ? (val & 0x0F) : (val >> 4));
                    outIdx[(size_t)y * width + x] = idx;
                    outValid[(size_t)y * width + x] = 1;
                }
                x++;
            }
        } else if (val == 0) {
            x = 0;
            y++;
        } else if (val == 1) {
            break;
        } else if (val == 2) {
            if (p + 1 >= sizeImg) break;
            x += src[p++];
            y += src[p++];
        } else {
            uint8_t len = val;
            if (compr == 1) {
                for (uint8_t i = 0; i < len && p < sizeImg; ++i) {
                    uint8_t idx = src[p++];
                    if (x >= 0 && x < width && y >= 0 && y < numRows) {
                        outIdx[(size_t)y * width + x] = idx;
                        outValid[(size_t)y * width + x] = 1;
                    }
                    x++;
                }
                if (len & 1) p++;
            } else {
                uint8_t byteCount = (len + 1) / 2;
                for (uint8_t i = 0; i < len; ++i) {
                    uint32_t bp = p + (i >> 1);
                    if (bp >= sizeImg) break;
                    uint8_t b = src[bp];
                    uint8_t idx = (i & 1) ? (b & 0x0F) : (b >> 4);
                    if (x >= 0 && x < width && y >= 0 && y < numRows) {
                        outIdx[(size_t)y * width + x] = idx;
                        outValid[(size_t)y * width + x] = 1;
                    }
                    x++;
                }
                p += (byteCount + 1) & ~1u;
            }
        }
    }
    return true;
}




int StretchDIBitsInternal(void* hdc, int xDest, int yDest, int DestWidth, int DestHeight,
    int xSrc, int ySrc, int SrcWidth, int SrcHeight, const void* lpBits, const void* lpbmi,
    uint32_t iUsage, uint32_t rop, bool isSetDIBits, uint32_t startScan, uint32_t cLines) {
    
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    
    // Apply transform to destination coordinates
    const int rawXDest = xDest, rawYDest = yDest;
    if (isSetDIBits) {
        TransformLPtoDP(it->second, xDest, yDest);
        if (it->second.layout & 1) xDest -= (DestWidth - 1);
    } else {
        ApplyTransform(it->second.windowOrgX, it->second.windowOrgY, it->second.viewportOrgX, it->second.viewportOrgY, xDest, yDest);
    }
    if (isSetDIBits)
        LOG_INFO << "[GDI32] DIBits logical=(" << rawXDest << "," << rawYDest << ") winOrg=(" << it->second.windowOrgX << ","
                 << it->second.windowOrgY << ") vpOrg=(" << it->second.viewportOrgX << "," << it->second.viewportOrgY << ")" << std::endl;

    if (isSetDIBits) {
        LOG_INFO << "[GDI32] SetDIBitsToDevice(hdc=0x" << std::hex << (uintptr_t)hdc << std::dec 
                 << ", dest=(" << xDest << "," << yDest << ") size=" << DestWidth << "x" << DestHeight 
                 << " StartScan=" << startScan << " cLines=" << cLines
                 << " src=(" << xSrc << "," << ySrc << "))" << std::endl;
    } else {
        LOG_INFO << "[GDI32] StretchDIBits(hdc=0x" << std::hex << (uintptr_t)hdc << std::dec 
                 << ", dest=" << xDest << "," << yDest << " " << DestWidth << "x" << DestHeight 
                 << ", src=" << xSrc << "," << ySrc << " " << SrcWidth << "x" << SrcHeight
                 << ", usage=" << iUsage << ", rop=0x" << std::hex << rop << std::dec << ")" << std::endl;
    }
    
    // Read BITMAPINFOHEADER and bits
    if (!lpbmi || !lpBits) return 0;
    uint8_t* bmiPtr = guest::ptr((uintptr_t)lpbmi);
    uint8_t* bitsPtr = guest::ptr((uintptr_t)lpBits);
    if (!bmiPtr || !bitsPtr) return 0;
    
    uint32_t bmiSize = *(uint32_t*)bmiPtr;
    bool coreHeader = (bmiSize == 12); // BITMAPCOREHEADER uses WORD width/height and RGBTRIPLE palette entries
    uint32_t compr = 0, sizeImg = 0;
    if (!coreHeader && bmiSize >= 40) {
        uint16_t planes = *(const uint16_t*)(bmiPtr + 12);
        uint16_t bpp = *(const uint16_t*)(bmiPtr + 14);
        compr = *(const uint32_t*)(bmiPtr + 16);
        sizeImg = *(const uint32_t*)(bmiPtr + 20);
        bool rleOk = (sizeImg != 0) && ((bpp == 4 && compr == 2) || (bpp == 8 && compr == 1));
        if ((planes == 0 && !rleOk) || iUsage > 2 || (!IsDIBFormatSupported(bpp, compr) && !rleOk)) return 0;
    }
    int32_t biWidth = 0;
    int32_t biHeight = 0;
    uint16_t biBitCount = 0;
    if (coreHeader) {
        biWidth = *(const uint16_t*)(bmiPtr + 4);
        biHeight = *(const uint16_t*)(bmiPtr + 6);
        biBitCount = *(const uint16_t*)(bmiPtr + 10);
    } else {
        biWidth = *(const int32_t*)(bmiPtr + 4);
        biHeight = *(const int32_t*)(bmiPtr + 8);
        biBitCount = *(const uint16_t*)(bmiPtr + 14);
    }
    bool topDown = (!coreHeader && biHeight < 0);
    if (biHeight < 0) biHeight = -biHeight;
    if (biWidth <= 0 || biHeight <= 0) return 0;
    const int origYSrc = ySrc;
    const uint16_t origBiBitCount = biBitCount;
    const bool isRLE = (compr == 1 && biBitCount == 8) || (compr == 2 && biBitCount == 4);
    if (isRLE && topDown) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    // Negative extents, as Windows (Wine's nulldrv_StretchDIBits). A ROP other
    // than SRCCOPY turns an axis with equal negative extents positive by moving
    // both origins by the extent (off by one, as Windows does). An axis then
    // negative on both sides draws unmirrored over its bounding span
    // [x + w + 1, x + 1). The bottom-origin flip of ySrc below applies to the
    // raw source values, so the source y is normalized to land there after it.
    const bool nonStretchFromOrigin = xSrc == 0 && ySrc == 0 && SrcWidth == DestWidth && SrcHeight == DestHeight;
    const bool srcYFlips = !topDown || (rop == 0x00CC0020 && !nonStretchFromOrigin);
    if (!isSetDIBits) {
        if (rop != 0x00CC0020) {
            if (DestWidth < 0 && DestWidth == SrcWidth) {
                xDest += DestWidth; xSrc += SrcWidth; DestWidth = -DestWidth; SrcWidth = -SrcWidth;
            }
            if (DestHeight < 0 && DestHeight == SrcHeight) {
                yDest += DestHeight; ySrc += SrcHeight; DestHeight = -DestHeight; SrcHeight = -SrcHeight;
            }
        }
        if (DestWidth < 0 && SrcWidth < 0) {
            xDest += DestWidth + 1; DestWidth = -DestWidth;
            xSrc += SrcWidth + 1; SrcWidth = -SrcWidth;
        }
        if (DestHeight < 0 && SrcHeight < 0) {
            yDest += DestHeight + 1; DestHeight = -DestHeight;
            // Flipped: biHeight - y - h, then + h + 1; written so the flip below gives it.
            ySrc += srcYFlips ? SrcHeight - 1 : SrcHeight + 1;
            SrcHeight = -SrcHeight;
        }
    }
    if (!isSetDIBits && (SrcWidth <= 0 || SrcHeight <= 0 || DestWidth == 0 || DestHeight == 0)) {
        return 0;
    }
    if (DestWidth != 0 && DestHeight != 0) {
        AccumulateDCBounds(it->second, std::min(xDest, xDest + DestWidth), std::min(yDest, yDest + DestHeight),
                           std::max(xDest, xDest + DestWidth), std::max(yDest, yDest + DestHeight));
    }
    if (isRLE && isSetDIBits) {
        if (cLines == 0) return 0;
        startScan = 0;
        cLines = (uint32_t)biHeight;
    }

    // StretchDIBits measures ySrc from the bottom row of a bottom-up DIB; the
    // row math below counts from the top. Director 4 updates dirty rectangles
    // this way (dest y=147 with ySrc=179 for 154 rows of 480), and reading from
    // the top pulled the wrong, black rows. Full-height blits are unaffected.
    // A top-down DIB is measured the same way for a SRCCOPY that isn't a
    // same-size copy from the origin (Windows quirk, see Wine's StretchDIBits).
    if (!isSetDIBits && SrcHeight > 0 && srcYFlips)
        ySrc = biHeight - ySrc - SrcHeight;

    // GDI clips the source rectangle to the DIB: destination pixels whose source
    // lies outside it are left alone, not painted black. A sprite drawn as a
    // SRCAND mask plus SRCPAINT image from a DIB narrower than the requested
    // rectangle otherwise gains a black column. Unscaled blits only; ySrc counts
    // from the top here.
    if (!isSetDIBits && SrcWidth == DestWidth && SrcHeight == DestHeight && DestWidth > 0 && DestHeight > 0) {
        if (xSrc < 0) { xDest -= xSrc; DestWidth += xSrc; SrcWidth += xSrc; xSrc = 0; }
        if (xSrc + SrcWidth > biWidth) { const int over = xSrc + SrcWidth - biWidth; SrcWidth -= over; DestWidth -= over; }
        if (ySrc < 0) { yDest -= ySrc; DestHeight += ySrc; SrcHeight += ySrc; ySrc = 0; }
        if (ySrc + SrcHeight > biHeight) { const int over = ySrc + SrcHeight - biHeight; SrcHeight -= over; DestHeight -= over; }
        if (DestWidth <= 0 || DestHeight <= 0) return 0;
    }
    // StretchDIBits returns the DIB's height (negated for a top-down DIB with a
    // ROP other than SRCCOPY), except for a same-size top-down SRCCOPY from the
    // origin, which returns the source scan lines it copied after clipping.
    const int stretchRet = (topDown && rop == 0x00CC0020 && nonStretchFromOrigin && SrcHeight > 0)
        ? SrcHeight : ((!topDown || rop == 0x00CC0020) ? biHeight : -biHeight);

    // SetDIBitsToDevice measures ySrc from the bottom of a bottom-up DIB too:
    // the source rect's top row is bottom-up row ySrc+h-1, i.e. buffer row
    // ySrc+h-1-y-startScan for dest row y.  The code below counts rows from
    // the top (buffer row startScan+cLines-1-sy), so convert once here.
    // SCI's dirty-rect blits only landed right for a band centred in the
    // 480-line buffer; KQ7's 200-line logo band was cut off at the top.
    if (!topDown && isSetDIBits)
        ySrc = 2 * (int)startScan + (int)cLines - ySrc - SrcHeight;

    if (isSetDIBits)
        LOG_INFO << "[GDI32] SetDIBitsToDevice DIB " << biWidth << "x" << biHeight
                 << (topDown ? " top-down" : " bottom-up") << " usage=" << iUsage << std::endl;

    int srcPitch = ((biWidth * biBitCount + 31) / 32) * 4;
    std::vector<uint8_t> rleIdx, rleValid;
    if ((compr == 1 && biBitCount == 8) || (compr == 2 && biBitCount == 4)) {
        int rleRows = isSetDIBits ? (int)cLines : biHeight;
        if (DecodeRLE(bitsPtr, sizeImg, biWidth, rleRows, compr, rleIdx, rleValid)) {
            bitsPtr = rleIdx.data();
            biBitCount = 8;
            srcPitch = biWidth;
        }
    }
    
    // Color table for 8bpp (if present)
    const uint8_t* colorTablePtr = nullptr;
    if (biBitCount <= 8) {
        colorTablePtr = bmiPtr + bmiSize;
    }

    // TEMP KQ7: raw DIB_PAL_COLORS table words and raw pixel values of big blits.
    if (isSetDIBits && iUsage == 1 && biBitCount == 8 && colorTablePtr &&
        (long)DestWidth * DestHeight > 100000) {
        const uint16_t* tw = (const uint16_t*)colorTablePtr;
        std::ostringstream t;
        t << "[GDI32] PAL_COLORS table clrUsed=" << (coreHeader ? 0 : *(const uint32_t*)(bmiPtr + 32))
          << " T[0..11]=" << std::hex;
        for (int i = 0; i < 12; ++i) t << tw[i] << " ";
        t << " T[230..255]=";
        for (int i = 230; i < 256; ++i) t << tw[i] << " ";
        uint32_t hist[256] = {};
        for (int y = 0; y < DestHeight; ++y) {
            int sy = ySrc + y;
            if (sy < (int)startScan || sy >= (int)(startScan + cLines)) continue;
            int actualSy = topDown ? (sy - (int)startScan) : ((int)(startScan + cLines - 1) - sy);
            const uint8_t* row = bitsPtr + (size_t)actualSy * srcPitch;
            for (int x = 0; x < DestWidth; ++x) {
                int sx = xSrc + x;
                if (sx >= 0 && sx < biWidth) hist[row[sx]]++;
            }
        }
        t << std::dec << " topRaw=";
        for (int k = 0; k < 4; ++k) {
            int best = -1;
            for (int i = 0; i < 256; ++i) if (hist[i] && (best < 0 || hist[i] > hist[best])) best = i;
            if (best < 0) break;
            t << best << "(" << hist[best] << ",T=" << tw[best] << ") ";
            hist[best] = 0;
        }
        LOG_INFO << t.str() << std::endl;
    }

    struct GdiRGB { uint8_t r, g, b; } paletteCache[256];
    if (biBitCount <= 8) {
        const uint32_t clrUsed = (!coreHeader && bmiSize >= 40) ? *(const uint32_t*)(bmiPtr + 32) : 0;
        for (int i = 0; i < 256; ++i) {
            uint8_t r = 0, g = 0, b = 0;
            if (clrUsed != 0 && (uint32_t)i >= clrUsed) {
                paletteCache[i] = {0, 0, 0};
                continue;
            }
            if (!colorTablePtr) {
                if (!ResolvePaletteIndexToRgb((uint8_t)i, it->second.selectedPalette, r, g, b)) {
                    r = g = b = (uint8_t)i;
                }
            } else if (iUsage == 1) {
                // DIB_PAL_COLORS: WORD indices into the DC's selected palette.
                const uint16_t palIdx = *(const uint16_t*)(colorTablePtr + (size_t)i * 2);
                if (!ResolveDibPalColor(palIdx, it->second.selectedPalette, r, g, b)) {
                    r = g = b = (uint8_t)palIdx;
                }
            } else {
                if (coreHeader) {
                    const uint8_t* e = colorTablePtr + ((size_t)i * 3);
                    b = e[0]; g = e[1]; r = e[2];
                } else {
                    const uint8_t* e = colorTablePtr + ((size_t)i * 4);
                    b = e[0]; g = e[1]; r = e[2];
                }
            }
            paletteCache[i] = {r, g, b};
        }
    }

    auto decodePaletteIndex = [&](uint8_t idx, uint8_t& r, uint8_t& g, uint8_t& b) {
        const auto& c = paletteCache[idx];
        r = c.r;
        g = c.g;
        b = c.b;
    };
    // StretchDIBits has no source DC. For a monochrome DDB, match raw
    // source pixels against default white (the nearest table entry for an
    // indexed source), before scaling. The destination DC's colours do not
    // supply a source background colour.
    const bool monoDdbStretch = !isSetDIBits && IsMonoDC(dcHandle);
    uint32_t monoBackground = 0x00FFFFFF;
    if (monoDdbStretch && biBitCount <= 8) {
        uint32_t best = 0xFFFFFFFFu;
        for (uint32_t i = 0; i < (1u << origBiBitCount); ++i) {
            const auto& c = paletteCache[i];
            const int dr = 255 - c.r, dg = 255 - c.g, db = 255 - c.b;
            const uint32_t distance = dr * dr + dg * dg + db * db;
            if (distance < best) { best = distance; monoBackground = i; }
        }
    } else if (monoDdbStretch && (biBitCount == 16 || compr == 3)) {
        if (compr == 3) {
            const uint32_t* masks = (const uint32_t*)(bmiPtr + 40);
            monoBackground = Pack16Channel(255, masks[0]) | Pack16Channel(255, masks[1]) | Pack16Channel(255, masks[2]);
        } else monoBackground = 0x7FFF;
    }
    LOG_INFO << "[GDI32] StretchDIBitsInternal source bpp=" << biBitCount << " topDown=" << topDown
             << " selectedPalette=0x" << std::hex << it->second.selectedPalette << std::dec 
             << " isSetDIBits=" << isSetDIBits << " startScan=" << startScan << " cLines=" << cLines << std::endl;

    auto getSrcPixel = [&](int sx, int sy, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t& a) {
        if (sx < 0 || sx >= biWidth) { r=g=b=0; a=255; return; }
        
        int actualSy = 0;
        if (isSetDIBits) {
            if (sy < (int)startScan || sy >= (int)(startScan + cLines)) { r=g=b=0; a=255; return; }
            actualSy = (int)(startScan + cLines - 1) - sy;
        } else {
            if (sy < 0 || sy >= biHeight) { r=g=b=0; a=255; return; }
            actualSy = topDown ? sy : (biHeight - 1 - sy);
        }
        
        uint8_t* row = bitsPtr + actualSy * srcPitch;
        a = 255;
        if (monoDdbStretch) {
            uint32_t pixel = 0;
            if (biBitCount <= 8) pixel = GetIndexedPixel(row, sx, biBitCount);
            else if (biBitCount == 16) pixel = *(const uint16_t*)(row + sx * 2);
            else if (biBitCount == 24) pixel = row[sx*3] | (row[sx*3+1] << 8) | (row[sx*3+2] << 16);
            else if (biBitCount == 32) pixel = *(const uint32_t*)(row + sx * 4);
            r = g = b = pixel == monoBackground ? 255 : 0;
            return;
        }
        if (biBitCount == 1) {
            uint8_t packed = row[sx >> 3];
            uint8_t idx = (packed >> (7 - (sx & 7))) & 1;
            decodePaletteIndex(idx, r, g, b);
        } else if (biBitCount == 4) {
            uint8_t packed = row[sx >> 1];
            uint8_t idx = (sx & 1) ? (packed & 0x0F) : (packed >> 4);
            decodePaletteIndex(idx, r, g, b);
        } else if (biBitCount == 8) {
            uint8_t idx = row[sx];
            decodePaletteIndex(idx, r, g, b);
        } else if (biBitCount == 16) {
            uint16_t c16 = *(uint16_t*)(row + sx * 2);
            r = (c16 >> 10) << 3; g = ((c16 >> 5) & 0x1F) << 3; b = (c16 & 0x1F) << 3;
        } else if (biBitCount == 24) {
            b = row[sx*3+0]; g = row[sx*3+1]; r = row[sx*3+2];
        } else if (biBitCount == 32) {
            b = row[sx*4+0]; g = row[sx*4+1]; r = row[sx*4+2]; a = row[sx*4+3];
        } else { r=g=b=0; }
    };

    auto setDIBitsSy = [&](int y) -> int {
        int yOff = (SrcHeight > 0 && DestHeight > 0) ? (y * SrcHeight) / DestHeight : y;
        return topDown ? (origYSrc + SrcHeight - 1 - yOff) : (ySrc + yOff);
    };

    // Build intermediate BGRA buffer using nearest-neighbor scaling (or BLACKONWHITE/WHITEONBLACK when shrinking)
    const int absDestW = std::abs(DestWidth), absDestH = std::abs(DestHeight);
    std::vector<uint8_t> rgba((size_t)absDestW * absDestH * 4);

    // Fast path: 8-bit indexed -> BGRA bulk conversion using a pre-built palette LUT
    if (biBitCount == 8 && SrcWidth == DestWidth && SrcHeight == DestHeight && !isSetDIBits && DestWidth > 0 && DestHeight > 0) {
        uint32_t palLUT[256];
        for (int i = 0; i < 256; i++) {
            uint8_t r, g, b;
            decodePaletteIndex((uint8_t)i, r, g, b);
            if (monoDdbStretch) r = g = b = (uint32_t)i == monoBackground ? 255 : 0;
            palLUT[i] = ((uint32_t)b << 0) | ((uint32_t)g << 8) | ((uint32_t)r << 16) | (255u << 24);
        }
        for (int y = 0; y < DestHeight; y++) {
            int sy = ySrc + y;
            if (sy < 0 || sy >= biHeight) continue;
            int actualSy = topDown ? sy : (biHeight - 1 - sy);
            const uint8_t* srcRow = bitsPtr + actualSy * srcPitch;
            uint8_t* dstRow = rgba.data() + y * (DestWidth * 4);
            uint32_t* dst32 = (uint32_t*)dstRow;
            for (int x = 0; x < DestWidth; x++) {
                int sx = xSrc + x;
                if (sx < 0 || sx >= biWidth) { dst32[x] = 0; continue; }
                dst32[x] = palLUT[srcRow[sx]];
            }
        }
    } else if (biBitCount == 8 && isSetDIBits && SrcWidth == DestWidth && SrcHeight == DestHeight && DestWidth > 0 && DestHeight > 0) {
        // SetDIBitsToDevice variant with startScan/cLines, same 1:1 blit
        uint32_t palLUT[256];
        for (int i = 0; i < 256; i++) {
            uint8_t r, g, b;
            decodePaletteIndex((uint8_t)i, r, g, b);
            palLUT[i] = ((uint32_t)b << 0) | ((uint32_t)g << 8) | ((uint32_t)r << 16) | (255u << 24);
        }
        for (int y = 0; y < DestHeight; y++) {
            int sy = setDIBitsSy(y);
            if (sy < (int)startScan || sy >= (int)(startScan + cLines)) continue;
            int actualSy = (int)(startScan + cLines - 1) - sy;
            const uint8_t* srcRow = bitsPtr + actualSy * srcPitch;
            uint8_t* dstRow = rgba.data() + y * (DestWidth * 4);
            uint32_t* dst32 = (uint32_t*)dstRow;
            for (int x = 0; x < DestWidth; x++) {
                int sx = xSrc + x;
                if (sx < 0 || sx >= biWidth) { dst32[x] = 0; continue; }
                dst32[x] = palLUT[srcRow[sx]];
            }
        }
    } else {
        const int stretchMode = it->second.stretchBltMode;
        const bool shrinkCombine = !isSetDIBits && (stretchMode == 1 || stretchMode == 2) &&
                                   (SrcWidth > absDestW || SrcHeight > absDestH);
        for (int y = 0; y < absDestH; y++) {
            uint8_t* dstRow = rgba.data() + (size_t)y * (absDestW * 4);
            if (!shrinkCombine) {
                int sy = isSetDIBits ? setDIBitsSy(y) : (ySrc + (y * SrcHeight) / absDestH);
                for (int x = 0; x < absDestW; x++) {
                    int sx = xSrc + (x * SrcWidth) / absDestW;
                    uint8_t r, g, b, a;
                    getSrcPixel(sx, sy, r, g, b, a);
                    dstRow[x * 4 + 0] = b; dstRow[x * 4 + 1] = g; dstRow[x * 4 + 2] = r; dstRow[x * 4 + 3] = a;
                }
            } else {
                int sy0 = (y * SrcHeight) / absDestH;
                int sy1 = ((y + 1) * SrcHeight) / absDestH;
                if (sy1 <= sy0) sy1 = sy0 + 1;
                for (int x = 0; x < absDestW; x++) {
                    int sx0 = (x * SrcWidth) / absDestW;
                    int sx1 = ((x + 1) * SrcWidth) / absDestW;
                    if (sx1 <= sx0) sx1 = sx0 + 1;
                    uint8_t r = (stretchMode == 1) ? 255 : 0;
                    uint8_t g = r, b = r, a = r;
                    for (int ky = sy0; ky < sy1; ++ky) {
                        for (int kx = sx0; kx < sx1; ++kx) {
                            uint8_t sr, sg, sb, sa;
                            getSrcPixel(xSrc + kx, ySrc + ky, sr, sg, sb, sa);
                            if (stretchMode == 1) { r &= sr; g &= sg; b &= sb; a &= sa; }
                            else                  { r |= sr; g |= sg; b |= sb; a |= sa; }
                        }
                    }
                    dstRow[x * 4 + 0] = b; dstRow[x * 4 + 1] = g; dstRow[x * 4 + 2] = r; dstRow[x * 4 + 3] = a;
                }
            }
        }
    }

    // Blit to Destination
    if (it->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
        if (surface) {
            uint8_t* dstPixels = guest::ptr(surface->guestBufferAddr);
            if (dstPixels) {
                LOG_INFO << "[GDI32] StretchDIBits drawing to DDraw surface 0x" << std::hex << it->second.ddrawSurfaceAddr << std::dec << std::endl;
                for (int y = 0; y < DestHeight; y++) {
                    int dY = yDest + y;
                    if (dY < 0 || dY >= (int)surface->height) continue;
                    uint8_t* dRow = dstPixels + dY * surface->pitch;
                    uint8_t* sRow = rgba.data() + y * (DestWidth * 4);
                    for (int x = 0; x < DestWidth; x++) {
                        int dX = xDest + x;
                        if (dX < 0 || dX >= (int)surface->width) continue;
                        uint8_t* sp = sRow + x * 4;
                         if (surface->bpp == 16) {
                             uint32_t rMask = surface->rBitMask ? surface->rBitMask : 0xF800;
                             uint16_t c16;
                             if (rMask == 0x7C00) { // 5-5-5
                                 c16 = ((sp[2] >> 3) << 10) | ((sp[1] >> 3) << 5) | (sp[0] >> 3);
                             } else { // 5-6-5
                                 c16 = ((sp[2] >> 3) << 11) | ((sp[1] >> 2) << 5) | (sp[0] >> 3);
                             }
                             *(uint16_t*)(dRow + dX * 2) = c16;
                        } else if (surface->bpp == 32) {
                             uint8_t* dp = dRow + dX * 4;
                             dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = 255;
                        } else if (surface->bpp == 24) {
                             uint8_t* dp = dRow + dX * 3;
                             dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2];
                        } else if (surface->bpp == 8) {
                             if (biBitCount == 8) {
                                 // Preserve source palette index directly for indexed->indexed blits.
                                 int sy = ySrc + (y * SrcHeight) / DestHeight;
                                 int sx = xSrc + (x * SrcWidth) / DestWidth;
                                 bool inBounds = false;
                                 int actualSy = 0;
                                 if (isSetDIBits) {
                                     inBounds = (sx >= 0 && sx < biWidth && sy >= (int)startScan && sy < (int)(startScan + cLines));
                                     if (inBounds) {
                                         actualSy = topDown ? (sy - (int)startScan) : ((int)(startScan + cLines - 1) - sy);
                                     }
                                 } else {
                                     inBounds = (sx >= 0 && sx < biWidth && sy >= 0 && sy < biHeight);
                                     if (inBounds) {
                                         actualSy = topDown ? sy : (biHeight - 1 - sy);
                                     }
                                 }
                                 if (inBounds) {
                                     const uint8_t* srcRowIdx = bitsPtr + actualSy * srcPitch;
                                     dRow[dX] = srcRowIdx[sx];
                                 } else {
                                     dRow[dX] = 0;
                                 }
                             } else {
                                 uint32_t rgb = (sp[0] << 16) | (sp[1] << 8) | sp[2];
                                 uint8_t index = ResolveToNearestIndex(rgb, surface->paletteAddr);
                                 dRow[dX] = index;
                             }
                        }
                    }
                }
                surface->MarkDirty();
                if (DDraw::ShouldPresentDirectDrawNow(false)) {
                    DDraw::RenderDirectDrawFrame();
                }
                return stretchRet;
            }
        }
    }

    if (it->second.selectedBitmap != 0) {
        auto dstBmpIt = s_bitmaps.find(it->second.selectedBitmap);
        if (dstBmpIt != s_bitmaps.end()) {
            GdiBitmap& dstBmp = dstBmpIt->second;
            int dpitch = (dstBmp.guestBitsAddr != 0) ? (int)dstBmp.DibPitch() : (dstBmp.width * 4);
            // ROP3 for StretchDIBits (SetDIBits/SetDIBitsToDevice always copy).
            // Pixels in BGRA order; the brush (pattern) has a 0 top byte.
            const bool plainCopy = (rop == 0xCC0020);
            uint32_t patRef = plainCopy ? 0u : BlitPatternColor((uint32_t)(uintptr_t)hdc, it->second);
            if (monoDdbStretch && !plainCopy) patRef = MonoPenBrushColor(dcHandle, patRef);
            const uint32_t patPix = ((patRef & 0xFF) << 16) | (patRef & 0xFF00) | ((patRef >> 16) & 0xFF);
            uint32_t patIdx = 0;
            bool patIdxReady = false;
            auto ropWrite = [&](const uint8_t* sp, uint8_t* dp, int bytes, uint32_t srcTop) {
                const uint32_t sv = (uint32_t)sp[0] | ((uint32_t)sp[1] << 8) | ((uint32_t)sp[2] << 16) | (srcTop << 24);
                const uint32_t dv = (uint32_t)dp[0] | ((uint32_t)dp[1] << 8) | ((uint32_t)dp[2] << 16) |
                                    (bytes == 4 ? ((uint32_t)dp[3] << 24) : 0u);
                const uint32_t out = plainCopy ? sv : Rop3Bits(rop, patPix, sv, dv);
                dp[0] = (uint8_t)out; dp[1] = (uint8_t)(out >> 8); dp[2] = (uint8_t)(out >> 16);
                if (bytes == 4) dp[3] = (uint8_t)(out >> 24);
            };
            // Same-size mirrored blits clip and place like Windows (StretchMap.h).
            const bool mirroredSameSize = !isSetDIBits && (DestWidth < 0 || DestHeight < 0) &&
                                          std::abs(DestWidth) == SrcWidth && std::abs(DestHeight) == SrcHeight;
            const auto yMap = gdi_stretch::AxisMap(yDest, DestHeight, ySrc, SrcHeight, dstBmp.height, biHeight,
                                                   mirroredSameSize, true);
            const auto xMap = gdi_stretch::AxisMap(xDest, DestWidth, xSrc, SrcWidth, dstBmp.width, biWidth,
                                                   mirroredSameSize, true);
            for (const auto& [dY, y] : yMap) {
                int sy = isSetDIBits ? setDIBitsSy(y) : (ySrc + (SrcHeight > 0 && absDestH > 0 ? (y * SrcHeight) / absDestH : y));
                if (isSetDIBits && (sy < (int)startScan || sy >= (int)(startScan + cLines))) continue;
                const int rowSy = sy;
                uint32_t dy_coord = dstBmp.topDown ? dY : (dstBmp.height - 1 - dY);
                uint8_t* dRow = (dstBmp.guestBitsAddr != 0) ? guest::ptr(dstBmp.guestBitsAddr + dy_coord * dpitch) : (dstBmp.pixels.data() + dY * dpitch);
                if (!dRow) continue;
                uint8_t* sRow = rgba.data() + (size_t)y * (absDestW * 4);
                int rleActualSy = isSetDIBits
                    ? ((int)(startScan + cLines - 1) - sy)
                    : (topDown ? sy : (biHeight - 1 - sy));
                for (const auto& [dX, x] : xMap) {
                    int sx = xSrc + (SrcWidth > 0 && absDestW > 0 ? (x * SrcWidth) / absDestW : x);
                    const int colSx = sx;
                    if (isSetDIBits && (sx < 0 || sx >= biWidth)) continue;
                    // StretchDIBits clips the source rectangle to the DIB: a pixel whose
                    // source lies outside it is left alone, not painted black.
                    if (!isSetDIBits && (sx < 0 || sx >= biWidth || sy < 0 || sy >= biHeight)) continue;
                    // Pixels an RLE stream skips are left alone only by SetDIBits*
                    // and by a same-size SRCCOPY StretchDIBits from the origin; any
                    // other StretchDIBits draws them as colour index 0 (Windows,
                    // per Wine's nulldrv_StretchDIBits want_clip).
                    if (!rleValid.empty() && (isSetDIBits || (rop == 0x00CC0020 && nonStretchFromOrigin))) {
                        int maxRleRows = isSetDIBits ? (int)cLines : biHeight;
                        if (sx < 0 || sx >= biWidth || rleActualSy < 0 || rleActualSy >= maxRleRows ||
                            !rleValid[(size_t)rleActualSy * biWidth + sx]) {
                            continue;
                        }
                    }
                    uint8_t* sp = sRow + x * 4;
                    if (dstBmp.guestBitsAddr != 0) {
                        if (HasCustom32Masks(dstBmp)) {
                            uint32_t* p = (uint32_t*)(dRow + dX * 4);
                            const uint32_t sv = Encode32(sp[2], sp[1], sp[0], dstBmp);
                            *p = plainCopy ? sv : Rop3Bits(rop, Encode32Ref(patRef, dstBmp), sv, *p);
                        } else if (dstBmp.bpp == 32) {
                            ropWrite(sp, dRow + dX * 4, 4, (origBiBitCount == 32) ? sp[3] : 0u);
                        } else if (dstBmp.bpp == 24) {
                            ropWrite(sp, dRow + dX * 3, 3, 0);
                        } else if (dstBmp.bpp == 16) {
                            uint16_t* p16 = (uint16_t*)(dRow + dX * 2);
                            const uint16_t sv = Encode16(sp[2], sp[1], sp[0], dstBmp);
                            *p16 = plainCopy ? sv : (uint16_t)Rop3Bits(rop, Encode16((uint8_t)patRef, (uint8_t)(patRef >> 8), (uint8_t)(patRef >> 16), dstBmp), sv, *p16);
                        } else if (!isSetDIBits && dstBmp.bpp <= 8 && !dstBmp.colorTable.empty() && dstBmp.palIndices.empty()) {
                            // As BitBlt: the colour converted to the DIB's own table (by
                            // the 5 msbs for a direct-colour source into 8bpp), ROP on indices.
                            const int ibpp = dstBmp.bpp;
                            const uint32_t sv = IndexedBlitIndex(dstBmp, sp[2], sp[1], sp[0], ibpp == 8 && origBiBitCount > 8);
                            uint32_t out = sv;
                            if (!plainCopy) {
                                if (!patIdxReady) {
                                    if (!DibFgIndex(dstBmp.handle, (uint32_t)(uintptr_t)hdc, patRef, patIdx))
                                        patIdx = IndexedBlitIndex(dstBmp, patRef & 0xFF, (patRef >> 8) & 0xFF, (patRef >> 16) & 0xFF, false);
                                    patIdxReady = true;
                                }
                                out = Rop3Bits(rop, patIdx, sv, GetIndexedPixel(dRow, dX, ibpp));
                            }
                            PutIndexedPixel(dRow, dX, ibpp, out & ((1u << ibpp) - 1));
                        } else if (dstBmp.bpp == 8) {
                            if (biBitCount == 8) {
                                int sy = isSetDIBits ? ySrc + (y * SrcHeight) / DestHeight : rowSy;
                                int sx = isSetDIBits ? xSrc + (x * SrcWidth) / DestWidth : colSx;
                                bool inBounds = false;
                                int actualSy = 0;
                                if (isSetDIBits) {
                                    inBounds = (sx >= 0 && sx < biWidth && sy >= (int)startScan && sy < (int)(startScan + cLines));
                                    if (inBounds) {
                                        actualSy = topDown ? (sy - (int)startScan) : ((int)(startScan + cLines - 1) - sy);
                                    }
                                } else {
                                    inBounds = (sx >= 0 && sx < biWidth && sy >= 0 && sy < biHeight);
                                    if (inBounds) {
                                        actualSy = topDown ? sy : (biHeight - 1 - sy);
                                    }
                                }
                                if (inBounds) {
                                    const uint8_t* srcRowIdx = bitsPtr + actualSy * srcPitch;
                                    dRow[dX] = srcRowIdx[sx];
                                } else {
                                    dRow[dX] = 0;
                                }
                            } else {
                                uint32_t rgb = (sp[0] << 16) | (sp[1] << 8) | sp[2];
                                uint8_t index = ResolveToNearestIndex(rgb, it->second.selectedPalette);
                                dRow[dX] = index;
                            }
                        } else if (dstBmp.bpp == 4 || dstBmp.bpp == 1) {
                            uint32_t cr = sp[2] | (sp[1] << 8) | (sp[0] << 16);
                            uint32_t idx = 0, dummyRgb = 0;
                            if (!DibColorToIndex(dstBmp.handle, it->first, cr, idx, dummyRgb)) {
                                idx = (dstBmp.bpp == 1)
                                    ? (((int)sp[0] + (int)sp[1] + (int)sp[2] >= 384) ? 1u : 0u)
                                    : (uint32_t)ResolveToNearestIndex(cr, it->second.selectedPalette);
                            }
                            if (dstBmp.bpp == 1) {
                                if (idx & 1) dRow[dX >> 3] |= (0x80 >> (dX & 7));
                                else dRow[dX >> 3] &= ~(0x80 >> (dX & 7));
                            } else {
                                if (dX & 1) dRow[dX >> 1] = (dRow[dX >> 1] & 0xF0) | (idx & 0x0F);
                                else dRow[dX >> 1] = (dRow[dX >> 1] & 0x0F) | ((idx & 0x0F) << 4);
                            }
                        }
                    } else {
                        uint8_t* dp = dRow + dX * 4;
                        // `rgba` already stores pixels in BGRA order to match our internal bitmap storage.
                        ropWrite(sp, dp, 3, 0);
                        dp[3] = 255;
                    }
                }
            }
            if (isSetDIBits) {
                if (isRLE) return biHeight;
                if (topDown) return std::min((int)cLines, biHeight);
                return std::min((int)cLines, std::max(0, std::min(biHeight, origYSrc + SrcHeight) - (int)startScan));
            }
            return stretchRet;
        }
    }

    if (it->second.targetWindow != 0) {
        // Remember the palette index behind each pixel so AnimatePalette can
        // recolour what is already on screen.
        std::vector<uint16_t> pendingIdx;
        uint32_t pendingPal = 0;
        {
            std::vector<uint16_t> idxv((size_t)DestWidth * DestHeight, 0x100);
            if (biBitCount == 8 && iUsage == 1 && colorTablePtr) {
                for (int y = 0; y < DestHeight; ++y) {
                    const int sy = ySrc + (y * SrcHeight) / DestHeight;
                    int actualSy;
                    if (isSetDIBits) {
                        if (sy < (int)startScan || sy >= (int)(startScan + cLines)) continue;
                        actualSy = topDown ? (sy - (int)startScan) : ((int)(startScan + cLines - 1) - sy);
                    } else {
                        if (sy < 0 || sy >= biHeight) continue;
                        actualSy = topDown ? sy : (biHeight - 1 - sy);
                    }
                    const uint8_t* row = bitsPtr + (size_t)actualSy * srcPitch;
                    for (int x = 0; x < DestWidth; ++x) {
                        const int sx = xSrc + (x * SrcWidth) / DestWidth;
                        if (sx < 0 || sx >= biWidth) continue;
                        idxv[(size_t)y * DestWidth + x] =
                            *(const uint16_t*)(colorTablePtr + (size_t)row[sx] * 2) & 0xFF;
                    }
                }
            }
            uint32_t pal = it->second.selectedPalette;
            if (pal == 0) pal = s_lastRealizedPalette;
            if (pal == 0) pal = s_lastCreatedGdiPalette;
            pendingIdx = std::move(idxv);
            pendingPal = pal;
        }

        // Fallback: write to persistent gdiAccum instead of per-frame BITMAP command
        {
            static int logCount = 0;
            if (logCount++ < 12) {
                LOG_INFO << "[GDI32] WindowBitmapCmd source=StretchDIBits hwnd=0x"
                         << std::hex << it->second.targetWindow << std::dec
                         << " pos=(" << xDest << "," << yDest << ") size=" << DestWidth << "x" << DestHeight
                         << " src=(" << xSrc << "," << ySrc << ") " << SrcWidth << "x" << SrcHeight
                         << " bpp=" << biBitCount
                         << " setDIBits=" << (isSetDIBits ? 1 : 0)
                         << std::endl;
            }
            BlitToWindowClipped(it->second, rgba.data(), xDest, yDest, DestWidth, DestHeight);
            RecordIndexedBlit(it->second.targetWindow, pendingPal, xDest, yDest, DestWidth, DestHeight,
                              pendingIdx, rgba.data());
        }
        return stretchRet;
    }

    return stretchRet;
}

// ============================================================

void* ResetDCA(void* hdc, const void* lpdm) {
    LOG_INFO << "[GDI32] ResetDCA hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << std::endl;
    // Return the same DC handle - passthrough
    return hdc;
}

bool GetDCBoundsTargetSize(const GdiContext& ctx, int& outW, int& outH) {
    if (ctx.selectedBitmap) {
        auto bitIt = s_bitmaps.find(ctx.selectedBitmap);
        if (bitIt != s_bitmaps.end()) {
            outW = bitIt->second.width;
            outH = bitIt->second.height;
            return true;
        }
    }
    if (ctx.ddrawSurfaceAddr) {
        auto surf = DDraw::DDrawSurfaceInternal::GetSurface(ctx.ddrawSurfaceAddr);
        if (surf) {
            outW = (int)surf->width;
            outH = (int)surf->height;
            return true;
        }
    }
    if (ctx.isMemDC) {
        outW = 1;
        outH = 1;
        return true;
    }
    outW = User32::display_mode().width > 0 ? User32::display_mode().width : 640;
    outH = User32::display_mode().height > 0 ? User32::display_mode().height : 480;
    return false;
}

void GetDCDisplayMetrics(int& horzRes, int& vertRes, int& horzSize, int& vertSize) {
    horzRes = User32::display_mode().width > 0 ? User32::display_mode().width : 640;
    vertRes = User32::display_mode().height > 0 ? User32::display_mode().height : 480;
    horzSize = (horzRes * 254) / (96 * 10);
    vertSize = (vertRes * 254) / (96 * 10);
}

void TransformLPtoDP(const GdiContext& ctx, int32_t& x, int32_t& y) {
    double wx = (double)x * ctx.worldTransform[0] + (double)y * ctx.worldTransform[2] + ctx.worldTransform[4];
    double wy = (double)x * ctx.worldTransform[1] + (double)y * ctx.worldTransform[3] + ctx.worldTransform[5];
    double winExtX = ctx.windowExtX != 0 ? (double)ctx.windowExtX : 1.0;
    double winExtY = ctx.windowExtY != 0 ? (double)ctx.windowExtY : 1.0;
    double dx = (wx - ctx.windowOrgX) * ctx.viewportExtX / winExtX + ctx.viewportOrgX;
    double dy = (wy - ctx.windowOrgY) * ctx.viewportExtY / winExtY + ctx.viewportOrgY;
    x = (int32_t)std::llround(dx);
    y = (int32_t)std::llround(dy);
    if (ctx.layout & 1) { // LAYOUT_RTL
        int w = 0, h = 0;
        GetDCBoundsTargetSize(ctx, w, h);
        x = (w - 1) - x;
    }
}

void LogicalPointToDevice(uint32_t hdc, int32_t& x, int32_t& y) {
    auto it = s_deviceContexts.find(hdc);
    if (it != s_deviceContexts.end()) TransformLPtoDP(it->second, x, y);
}

void TransformDPtoLP(const GdiContext& ctx, int32_t& x, int32_t& y) {
    int32_t dx = x;
    int32_t dy = y;
    if (ctx.layout & 1) { // LAYOUT_RTL
        int w = 0, h = 0;
        GetDCBoundsTargetSize(ctx, w, h);
        dx = (w - 1) - dx;
    }
    double vpExtX = ctx.viewportExtX != 0 ? (double)ctx.viewportExtX : 1.0;
    double vpExtY = ctx.viewportExtY != 0 ? (double)ctx.viewportExtY : 1.0;
    double wx = (dx - ctx.viewportOrgX) * (double)ctx.windowExtX / vpExtX + ctx.windowOrgX;
    double wy = (dy - ctx.viewportOrgY) * (double)ctx.windowExtY / vpExtY + ctx.windowOrgY;
    double det = (double)ctx.worldTransform[0] * ctx.worldTransform[3] -
                 (double)ctx.worldTransform[1] * ctx.worldTransform[2];
    if (std::fabs(det) > 1e-12) {
        double tx = wx - ctx.worldTransform[4];
        double ty = wy - ctx.worldTransform[5];
        double lx = (tx * ctx.worldTransform[3] - ty * ctx.worldTransform[2]) / det;
        double ly = (-tx * ctx.worldTransform[1] + ty * ctx.worldTransform[0]) / det;
        x = (int32_t)std::llround(lx);
        y = (int32_t)std::llround(ly);
    } else {
        x = (int32_t)std::llround(wx);
        y = (int32_t)std::llround(wy);
    }
}

static bool IsIdentityWorldTransform(const float xf[6]) {
    return xf[0] == 1.0f && xf[1] == 0.0f && xf[2] == 0.0f &&
           xf[3] == 1.0f && xf[4] == 0.0f && xf[5] == 0.0f;
}

void AdjustIsotropicViewportExt(GdiContext& ctx) {
    if (ctx.mapMode != 7) return; // MM_ISOTROPIC
    int64_t absVx = std::abs((int64_t)ctx.viewportExtX);
    int64_t absVy = std::abs((int64_t)ctx.viewportExtY);
    int64_t absWx = std::abs((int64_t)ctx.windowExtX);
    int64_t absWy = std::abs((int64_t)ctx.windowExtY);
    if (absWx == 0 || absWy == 0) return;
    if (absVx * absWy > absVy * absWx) {
        int32_t signX = (ctx.viewportExtX < 0) ? -1 : 1;
        ctx.viewportExtX = signX * (int32_t)((absVy * absWx) / absWy);
    } else if (absVy * absWx > absVx * absWy) {
        int32_t signY = (ctx.viewportExtY < 0) ? -1 : 1;
        ctx.viewportExtY = signY * (int32_t)((absVx * absWy) / absWx);
    }
}

void AccumulateDCBounds(GdiContext& ctx, int left, int top, int right, int bottom) {
    if (!ctx.boundsEnabled) return;
    // Not clipped to the target here: GetBoundsRect clips to whatever bitmap
    // is selected when it is read, so drawing done while a small bitmap was
    // selected still counts in full once a larger one is (XP).
    if (ctx.hasAppClipRegion) {
        if (left < ctx.clipLeft) left = ctx.clipLeft;
        if (top < ctx.clipTop) top = ctx.clipTop;
        if (right > ctx.clipRight) right = ctx.clipRight;
        if (bottom > ctx.clipBottom) bottom = ctx.clipBottom;
    }
    if (left >= right || top >= bottom) return;
    if (!ctx.boundsSet) {
        ctx.boundsLeft = left;
        ctx.boundsTop = top;
        ctx.boundsRight = right;
        ctx.boundsBottom = bottom;
        ctx.boundsSet = true;
    } else {
        if (left < ctx.boundsLeft) ctx.boundsLeft = left;
        if (top < ctx.boundsTop) ctx.boundsTop = top;
        if (right > ctx.boundsRight) ctx.boundsRight = right;
        if (bottom > ctx.boundsBottom) ctx.boundsBottom = bottom;
    }
}

} // namespace Gdi32
