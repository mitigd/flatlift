// === GDI font APIs on the font engine (gdi32/FontEngine.cpp) ===
//
// The engine answers every GDI font and text call for every game. The Tt*
// hooks return false (and Font.cpp / Drawing.cpp's 8x16 font answers) only
// when the engine can't: no fonts installed (tools/install_fonts.py) or a DC
// with nothing PixelTarget can draw on. s_trueTypeGdiText stays as the
// switch those fallbacks test; it is always on.
#include "gdi32.hpp"
#include "FontEngine.h"
#include "internal.hpp"
#include "PixelTarget.h"
#include <algorithm>
#include <filesystem>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace Gdi32 {

bool s_trueTypeGdiText = true; // the engine is the default (Phase 4)

namespace {

constexpr uint32_t kGdiError = 0xFFFFFFFF;

// Code page 1252 bytes 0x80..0x9F (the rest is Latin 1).
const uint16_t kCp1252High[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};
uint16_t AnsiToUnicode(uint8_t c) { return (c >= 0x80 && c < 0xA0) ? kCp1252High[c - 0x80] : c; }
int UnicodeToAnsi(uint32_t u) {
    if (u < 0x80 || (u >= 0xA0 && u < 0x100)) return (int)u;
    for (int i = 0; i < 32; ++i) if (kCp1252High[i] == u) return 0x80 + i;
    return -1;
}

// Logical -> device scale of a DC along x and y: the world transform
// (GM_ADVANCED only) followed by the mapping mode's extents.
void DcScale(const GdiContext& ctx, double& sx, double& sy) {
    double vx = 1.0, vy = 1.0;
    if (ctx.mapMode != 1 && ctx.windowExtX && ctx.viewportExtX) vx = (double)ctx.viewportExtX / ctx.windowExtX;
    if (ctx.mapMode != 1 && ctx.windowExtY && ctx.viewportExtY) vy = (double)ctx.viewportExtY / ctx.windowExtY;
    if (ctx.graphicsMode == 2) {
        const float* m = ctx.worldTransform; // eM11, eM12, eM21, eM22
        sx = std::hypot(m[0] * vx, m[1] * vy);
        sy = std::hypot(m[2] * vx, m[3] * vy);
    } else {
        sx = std::fabs(vx);
        sy = std::fabs(vy);
    }
    if (!(sx > 0)) sx = 1.0;
    if (!(sy > 0)) sy = 1.0;
}

// Device distances back to logical units, as GDI reports font metrics.
struct LogUnits {
    double sx = 1.0, sy = 1.0;
    explicit LogUnits(const GdiContext& ctx) { DcScale(ctx, sx, sy); }
    int X(int v) const { return sx == 1.0 ? v : (int)std::lround(v / sx); }
    int Y(int v) const { return sy == 1.0 ? v : (int)std::lround(v / sy); }
};

LogUnits LogUnitsFor(uint32_t dc) {
    static const GdiContext kIdentity{};
    auto it = s_deviceContexts.find(dc);
    return LogUnits(it == s_deviceContexts.end() ? kIdentity : it->second);
}

// The DC's font, realized at device size: the logical height and width
// scaled by the DC's logical -> device transform (MM_TEXT: 1:1).
fe::Font* FontForDC(uint32_t dc) {
    auto it = s_deviceContexts.find(dc);
    if (it == s_deviceContexts.end()) return nullptr;
    const GdiContext& ctx = it->second;
    LogFontW lf;
    if (!GetFontLogFont(ctx.selectedFont, lf) && !GetFontLogFont(0xF00D, lf)) return nullptr;
    double sx, sy;
    DcScale(ctx, sx, sy);
    if (sx != 1.0 || sy != 1.0) {
        lf.height = (int)std::lround(lf.height * sy);
        lf.width = (int)std::lround(lf.width * sx);
    }
    return fe::Realize(lf, true);
}

// A device-unit TEXTMETRIC in the DC's logical units.
fe::TextMetric LogicalTM(const fe::TextMetric& dev, const LogUnits& u) {
    fe::TextMetric tm = dev;
    tm.height = u.Y(dev.height); tm.ascent = u.Y(dev.ascent); tm.descent = u.Y(dev.descent);
    tm.intLeading = u.Y(dev.intLeading); tm.extLeading = u.Y(dev.extLeading);
    tm.aveWidth = u.X(dev.aveWidth); tm.maxWidth = u.X(dev.maxWidth); tm.overhang = u.X(dev.overhang);
    return tm;
}

// A "glyph index" from the API (GetGlyphIndices, ETO_GLYPH_INDEX, *I
// functions) -> FreeType glyph: raster fonts use the code page byte.
uint32_t GidFromIndex(fe::Font& f, uint32_t idx) {
    return f.face->scalable ? idx : fe::GlyphIndex(f, idx & 0xFF);
}

// Unicode code point -> glyph index in this font (raster fonts are indexed by
// their 1252 byte). Missing glyphs map to the default glyph.
uint32_t GlyphFor(fe::Font& f, uint32_t ch, bool* missing = nullptr) {
    uint32_t g;
    if (!f.face->scalable) {
        const int b = UnicodeToAnsi(ch);
        g = b < 0 ? 0 : fe::GlyphIndex(f, (uint32_t)b);
    } else {
        g = fe::GlyphIndex(f, ch);
    }
    if (missing) *missing = g == 0;
    return g ? g : fe::DefaultGlyph(f);
}

std::vector<uint32_t> ReadCodes(const void* guestPtr, uint32_t count, bool wide) {
    std::vector<uint32_t> out;
    if (!guestPtr) return out;
    const uint8_t* p = guest::ptr((uintptr_t)guestPtr);
    if (!p) return out;
    out.resize(count);
    for (uint32_t i = 0; i < count; i++) out[i] = wide ? (uint32_t)(p[i * 2] | (p[i * 2 + 1] << 8)) : AnsiToUnicode(p[i]);
    return out;
}

// TEXTMETRICW (60 bytes) or TEXTMETRICA (56 bytes).
void WriteTM(uint8_t* p, const fe::TextMetric& tm, bool wide) {
    memset(p, 0, wide ? 60 : 56);
    const int32_t v[11] = {tm.height, tm.ascent, tm.descent, tm.intLeading, tm.extLeading, tm.aveWidth,
                           tm.maxWidth, tm.weight, tm.overhang, tm.aspectX, tm.aspectY};
    memcpy(p, v, sizeof(v));
    const uint8_t flags[5] = {tm.italic, tm.underlined, tm.struckOut, tm.pitchAndFamily, tm.charSet};
    if (wide) {
        const uint16_t c[4] = {(uint16_t)tm.firstChar, (uint16_t)tm.lastChar, (uint16_t)tm.defaultChar, (uint16_t)tm.breakChar};
        memcpy(p + 44, c, 8);
        memcpy(p + 52, flags, 5);
    } else {
        // Wine text_metric_WtoA.
        uint32_t first, last;
        if (tm.charSet == 2) {
            // Symbol fonts: 0x1E .. the OS/2 range shifted to start at 0x20 (Windows; Wine keeps 0xFF).
            first = 0x1E;
            last = tm.os2Last >= tm.os2First && tm.os2Last ? std::min<uint32_t>(tm.os2Last - tm.os2First + 0x20, 0xFF) : 0xFF;
        }
        else if (tm.pitchAndFamily & 0x04) { first = tm.defaultChar - 1; last = std::min<uint32_t>(tm.lastChar, 0xFF); }
        else { first = std::min<uint32_t>(tm.firstChar, 0xFF); last = std::min<uint32_t>(tm.lastChar, 0xFF); }
        p[44] = (uint8_t)first; p[45] = (uint8_t)last; p[46] = (uint8_t)tm.defaultChar; p[47] = (uint8_t)tm.breakChar;
        memcpy(p + 48, flags, 5);
    }
}

int Advance(fe::Font& f, uint32_t ch) { return fe::GetGlyph(f, GlyphFor(f, ch)).incX; }

// Guest scratch for enumeration callbacks, one block per nesting level
// (AllocateGuest never frees).
uint32_t EnumScratch(int depth) {
    static std::vector<uint32_t> blocks;
    while ((int)blocks.size() <= depth) blocks.push_back(guest::alloc(1024));
    return blocks[(size_t)depth];
}

} // namespace

// ------------------------------------------------------------- gated hooks

bool TtGetTextMetrics(void* hdc, void* lptm, bool wide) {
    if (!s_trueTypeGdiText || !lptm) return false;
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    uint8_t* p = guest::ptr((uintptr_t)lptm);
    if (!f || !p) return false;
    WriteTM(p, LogicalTM(fe::ScaledTM(*f), LogUnitsFor((uint32_t)(uintptr_t)hdc)), wide);
    return true;
}

namespace {
std::vector<int> RunAdvances(fe::Font& f, GdiContext& ctx, const std::vector<uint32_t>& glyphs,
                             const std::vector<uint32_t>* codes, std::vector<int>* logicalExtra = nullptr);
}

bool TtGetTextExtent(void* hdc, const void* str, int count, void* lpSize, bool wide) {
    if (!s_trueTypeGdiText || !lpSize) return false;
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f) return false;
    int total = 0, extraTotal = 0;
    auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (dcIt == s_deviceContexts.end()) return false;
    {
        std::vector<uint32_t> codes = ReadCodes(str, count < 0 ? 0 : (uint32_t)count, wide), glyphs;
        for (uint32_t c : codes) glyphs.push_back(GlyphFor(*f, c));
        std::vector<int> extra;
        const std::vector<int> adv = RunAdvances(*f, dcIt->second, glyphs, &codes, &extra);
        for (size_t i = 0; i < adv.size(); ++i) { total += adv[i]; extraTotal += extra[i]; }
    }
    const LogUnits u(dcIt->second);
    guest::wr32((uintptr_t)lpSize, (uint32_t)(u.X(total) + extraTotal));
    guest::wr32((uintptr_t)lpSize + 4, count > 0 ? (uint32_t)u.Y(fe::ScaledTM(*f).height) : 0u); // empty string: 0x0
    return true;
}

// first..last characters, or (glyphList / glyph indices) as given.
int TtGetCharABCWidths(void* hdc, uint32_t first, uint32_t last, const void* glyphList, void* abc) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f || !abc || last < first) return 0;
    const uint32_t n = last - first + 1;
    std::vector<uint32_t> list;
    if (glyphList) list = ReadCodes(glyphList, n, true);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t gid = glyphList ? list[i] : first + i;
        const fe::Glyph& g = fe::GetGlyph(*f, glyphList || first == 0xFFFFFFFF ? gid : GlyphFor(*f, gid));
        guest::wr32((uintptr_t)abc + i * 12 + 0, (uint32_t)g.abcA);
        guest::wr32((uintptr_t)abc + i * 12 + 4, (uint32_t)g.abcB);
        guest::wr32((uintptr_t)abc + i * 12 + 8, (uint32_t)g.abcC);
    }
    return 1;
}

int TtGetCharWidths(void* hdc, uint32_t first, uint32_t last, const void* glyphList, void* widths) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f || !widths || last < first) return 0;
    const uint32_t n = last - first + 1;
    std::vector<uint32_t> list;
    if (glyphList) list = ReadCodes(glyphList, n, true);
    for (uint32_t i = 0; i < n; i++) {
        const fe::Glyph& g = glyphList ? fe::GetGlyph(*f, list[i]) : fe::GetGlyph(*f, GlyphFor(*f, first + i));
        guest::wr32((uintptr_t)widths + i * 4, (uint32_t)g.incX);
    }
    return 1;
}

// ------------------------------------------------------------ text output
// ExtTextOut on the engine, for every surface PixelTarget reaches (DIB
// sections, DDBs, DirectDraw surfaces, windows). Positions and lpDx are
// logical; the DC mapping is a scale + offset (TransformLPtoDP).

namespace {

// Per-glyph device advances: lpDx when given, else the advance plus
// SetTextCharacterExtra and the SetTextJustification share of each break char.
// Those extras are logical units. With logicalExtra, they are returned there
// per glyph and left out of the device advances, so a measurement can add them
// after converting to logical units (as GDI does); otherwise they are scaled to
// the device and added. Without codes (glyph indices), a break is the break
// character's glyph.
std::vector<int> RunAdvances(fe::Font& f, GdiContext& ctx, const std::vector<uint32_t>& glyphs,
                             const std::vector<uint32_t>* codes, std::vector<int>* logicalExtra) {
    std::vector<int> adv(glyphs.size());
    const fe::TextMetric tm = fe::ScaledTM(f);
    const uint32_t breakGlyph = codes ? 0 : GlyphFor(f, tm.breakChar);
    int rem = ctx.breakRem;
    double sx, sy;
    DcScale(ctx, sx, sy);
    if (logicalExtra) logicalExtra->assign(glyphs.size(), 0);
    for (size_t i = 0; i < glyphs.size(); ++i) {
        int extra = ctx.textCharExtra;
        const bool isBreak = codes ? (i < codes->size() && (*codes)[i] == tm.breakChar) : glyphs[i] == breakGlyph;
        if (isBreak && (ctx.breakExtra || rem > 0)) {
            extra += ctx.breakExtra;
            if (rem > 0) { ++extra; --rem; }
        }
        adv[i] = fe::GetGlyph(f, glyphs[i]).incX;
        if (logicalExtra) (*logicalExtra)[i] = extra;
        else adv[i] += sx == 1.0 ? extra : (int)std::lround(extra * sx);
    }
    return adv;
}

double MapScaleX(const GdiContext& ctx) { double sx, sy; DcScale(ctx, sx, sy); return sx; }
double MapScaleY(const GdiContext& ctx) { double sx, sy; DcScale(ctx, sx, sy); return sy; }

uint32_t ColorRefToPixel(uint32_t c) { return ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF); }

// GASP_DOGRAY at this ppem (no gasp table: anti-alias every size).
bool GaspAllowsGray(const fe::Font& f) {
    FT_Face ft = f.face->ft;
    FT_ULong len = 0;
    if (FT_Load_Sfnt_Table(ft, FT_MAKE_TAG('g', 'a', 's', 'p'), 0, nullptr, &len) || len < 4) return true;
    std::vector<uint8_t> t(len);
    if (FT_Load_Sfnt_Table(ft, FT_MAKE_TAG('g', 'a', 's', 'p'), 0, t.data(), &len)) return true;
    const int n = (t[2] << 8) | t[3];
    for (int i = 0; i < n && 4 + (size_t)i * 4 + 4 <= t.size(); ++i) {
        const int maxPpem = (t[4 + i * 4] << 8) | t[5 + i * 4];
        const int behaviour = (t[6 + i * 4] << 8) | t[7 + i * 4];
        if (f.ppem <= maxPpem) return (behaviour & 0x0002) != 0;
    }
    return true;
}

// Anti-aliased text on a direct-colour target: coverage is one of the 17
// levels GetGlyphOutline(GGO_GRAY4_BITMAP) reports. Levels 0-1 leave the
// pixel alone and 16 paints the text colour; in between, each channel moves
// from the destination toward the text colour, limited by a gamma ramp: for
// level k the channel ends up no darker than ramp[k] of the text value and
// no lighter than ramp[16 - k] blended up from it.
uint8_t BlendTextChannel(uint8_t dst, uint8_t text, int level) {
    static const uint8_t kRamp[17] = {0,    0x4d, 0x68, 0x7c, 0x8c, 0x9a, 0xa7, 0xb2, 0xbd,
                                      0xc7, 0xd0, 0xd9, 0xe1, 0xe9, 0xf0, 0xf8, 0xff};
    if (level >= 16) return text;
    if (level <= 1 || dst == text) return dst;
    if (dst > text) {
        // Lighter destination: scale its distance above the text value into
        // the room left between the text value and the level's lightest result.
        const uint32_t lightest = kRamp[16 - level] + ((0xFFu - kRamp[16 - level]) * text) / 0xFF;
        return (uint8_t)(text + ((uint32_t)(dst - text) * (lightest - text)) / (0xFFu - text));
    }
    // Darker destination: scale its distance below the text value into the
    // room between the level's darkest result and the text value.
    const uint32_t darkest = (kRamp[level] * (uint32_t)text) / 0xFF;
    return (uint8_t)(text - ((uint32_t)(text - dst) * (text - darkest)) / text);
}

bool TargetIsIndexed(const PixelTarget& t) {
    if (t.kind == PixelTarget::GuestDib) return t.bmp->bpp <= 8;
    if (t.kind == PixelTarget::HostDdb) return t.bmp->monochrome || t.bmp->bpp == 8;
    if (t.kind == PixelTarget::DDrawSurf) return t.ddBpp <= 8;
    return false;
}

// XP's "standard" font smoothing (on by default): anti-alias TrueType text
// where the font's gasp table asks for gray, never raster fonts or
// palettized/monochrome targets; NONANTIALIASED_QUALITY turns it off,
// ANTIALIASED/CLEARTYPE qualities force it.
bool UseAntialias(const fe::Font& f, const PixelTarget& t) {
    if (!f.face->scalable || TargetIsIndexed(t)) return false;
    switch (f.lf.quality) {
    case 3: return false;                  // NONANTIALIASED_QUALITY
    case 4: case 5: case 6: return true;   // ANTIALIASED / CLEARTYPE / CLEARTYPE_NATURAL
    default: return GaspAllowsGray(f);
    }
}

} // namespace

// glyphs are FreeType glyph indices; codes (when not ETO_GLYPH_INDEX) the
// characters, for break-char justification. dxLog: lpDx (pairs with ETO_PDY).
static bool EngineTextOut(uint32_t dc, int x, int y, uint32_t options, const int* rectLog,
                          const std::vector<uint32_t>& glyphs, const std::vector<uint32_t>* codes,
                          const std::vector<int>* dxLog) {
    auto dcIt = s_deviceContexts.find(dc);
    if (dcIt == s_deviceContexts.end()) return false;
    GdiContext& ctx = dcIt->second;
    fe::Font* f = FontForDC(dc);
    if (!f) return false;
    PixelTarget t;
    if (!OpenPixelTarget(dc, t)) return false;
    const fe::TextMetric tm = fe::ScaledTM(*f);
    const double sx = MapScaleX(ctx), sy = MapScaleY(ctx);
    const uint32_t align = ctx.textAlign;
    const bool updateCP = (align & 1) != 0;
    if (updateCP) { x = ctx.currentX; y = ctx.currentY; }
    int32_t px = x, py = y;
    TransformLPtoDP(ctx, px, py);

    // Advances in device units.
    std::vector<int> adv, advY(glyphs.size(), 0);
    if (dxLog && !dxLog->empty()) {
        const bool pdy = (options & 0x2000) != 0; // ETO_PDY
        adv.resize(glyphs.size());
        for (size_t i = 0; i < glyphs.size(); ++i) {
            const size_t k = pdy ? i * 2 : i;
            adv[i] = k < dxLog->size() ? (int)std::lround((*dxLog)[k] * sx) : fe::GetGlyph(*f, glyphs[i]).incX;
            if (pdy && k + 1 < dxLog->size()) advY[i] = -(int)std::lround((*dxLog)[k + 1] * sy);
        }
    } else {
        adv = RunAdvances(*f, ctx, glyphs, codes);
    }
    int total = 0;
    for (int a : adv) total += a;

    int penX = px;
    if ((align & 6) == 6) penX -= total / 2;      // TA_CENTER
    else if (align & 2) penX -= total;            // TA_RIGHT
    int baseline;
    if ((align & 24) == 24) baseline = py;        // TA_BASELINE
    else if (align & 8) baseline = py - tm.descent; // TA_BOTTOM
    else baseline = py + tm.ascent;               // TA_TOP
    const int cellTop = baseline - tm.ascent, cellBottom = baseline + tm.descent;

    // Rectangle in device space (normalized).
    bool haveRect = rectLog != nullptr;
    int rl = 0, rt = 0, rr = 0, rb = 0;
    if (haveRect) {
        int32_t x0 = rectLog[0], y0 = rectLog[1], x1 = rectLog[2], y1 = rectLog[3];
        TransformLPtoDP(ctx, x0, y0);
        TransformLPtoDP(ctx, x1, y1);
        rl = std::min(x0, x1); rr = std::max(x0, x1); rt = std::min(y0, y1); rb = std::max(y0, y1);
    }
    const bool clipped = haveRect && (options & 0x0004); // ETO_CLIPPED
    auto regionVisible = [&](int X, int Y) { return BitBltPointVisible(ctx, X, Y); };
    auto inside = [&](int X, int Y) {
        if (X < 0 || Y < 0 || X >= t.width || Y >= t.height) return false;
        if (clipped && (X < rl || X >= rr || Y < rt || Y >= rb)) return false;
        return regionVisible(X, Y);
    };
    const uint32_t fg = ColorRefToPixel(ResolveDCColor(ctx.textColor, ctx) & 0xFFFFFF);
    const uint32_t bg = ColorRefToPixel(ResolveDCColor(ctx.bkColor, ctx) & 0xFFFFFF);
    auto fill = [&](int l, int tp, int r, int b, bool clipToRect) {
        for (int Y = std::max(tp, 0); Y < std::min(b, t.height); ++Y)
            for (int X = std::max(l, 0); X < std::min(r, t.width); ++X) {
                if (clipToRect ? !inside(X, Y) : !regionVisible(X, Y)) continue;
                t.put(X, Y, bg);
            }
    };
    if ((options & 0x0002) && haveRect) fill(rl, rt, rr, rb, false); // ETO_OPAQUE
    else if (ctx.bkMode == 2 && !glyphs.empty()) fill(penX, cellTop, penX + total, cellBottom, true); // OPAQUE

    const bool aa = UseAntialias(*f, t);
    int pen = penX, penY = baseline;
    for (size_t i = 0; i < glyphs.size(); ++i) {
        const fe::Glyph& g = fe::GetGlyph(*f, glyphs[i], !aa, aa);
        const std::vector<uint8_t>& cov = aa ? g.alpha : g.mono;
        const int gx = pen + g.originX, gy = penY - g.originY;
        if (!cov.empty())
            for (int yy = 0; yy < g.blackY; ++yy)
                for (int xx = 0; xx < g.blackX; ++xx) {
                    uint32_t a = cov[(size_t)yy * g.blackX + xx];
                    if (!a) continue;
                    const int X = gx + xx, Y = gy + yy;
                    if (!inside(X, Y)) continue;
                    if (!aa || a >= 255) { t.put(X, Y, fg); continue; }
                    const int level = (int)((a * 16 + 127) / 255);
                    if (level <= 1) continue;
                    if (level >= 16) { t.put(X, Y, fg); continue; }
                    const uint32_t d = t.get(X, Y);
                    uint32_t out = 0;
                    for (int sh = 0; sh < 24; sh += 8)
                        out |= (uint32_t)BlendTextChannel((uint8_t)(d >> sh), (uint8_t)(fg >> sh), level) << sh;
                    t.put(X, Y, out | (d & 0xFF000000u));
                }
        pen += adv[i];
        penY += advY[i];
    }

    // Underline / strikeout across the advance box.
    if ((f->lf.underline || f->lf.strikeOut) && total > 0) {
        int ulPos = 1, ulSize = 1, soPos = std::max(1, tm.ascent / 3), soSize = 1;
        if (f->face->scalable) {
            FT_Face ft = f->face->ft;
            const FT_Fixed em = FT_MulDiv(f->ppem, 1 << 16, ft->units_per_EM);
            if (TT_Postscript* post = (TT_Postscript*)FT_Get_Sfnt_Table(ft, FT_SFNT_POST)) {
                ulPos = -(int)FT_MulFix(post->underlinePosition, em);
                ulSize = std::max(1, (int)FT_MulFix(post->underlineThickness, em));
            }
            if (TT_OS2* os2 = (TT_OS2*)FT_Get_Sfnt_Table(ft, FT_SFNT_OS2)) {
                soPos = (int)FT_MulFix(os2->yStrikeoutPosition, em);
                soSize = std::max(1, (int)FT_MulFix(os2->yStrikeoutSize, em));
            }
        } else if (tm.descent < 2) {
            ulPos = 0;
        }
        auto bar = [&](int top, int h) {
            for (int Y = top; Y < top + h; ++Y)
                for (int X = penX; X < penX + total; ++X) if (inside(X, Y)) t.put(X, Y, fg);
        };
        if (f->lf.underline) bar(baseline + ulPos - ulSize / 2, ulSize);
        if (f->lf.strikeOut) bar(baseline - soPos - soSize / 2, soSize);
    }
    t.finish();
    if (updateCP && (align & 6) != 6) {
        const int moved = (int)std::lround(total / sx);
        ctx.currentX = (align & 2) ? x - moved : x + moved;
    }
    return true;
}

bool TtExtTextOut(void* hdc, int x, int y, uint32_t options, const void* lprc, const void* str,
                             uint32_t count, const int* lpDx, bool wide) {
    if (!s_trueTypeGdiText || count > 0x10000000u) return false;
    const uint32_t dc = (uint32_t)(uintptr_t)hdc;
    fe::Font* f = FontForDC(dc);
    if (!f) return false;
    int rect[4] = {0, 0, 0, 0};
    bool haveRect = false;
    if (lprc) if (const uint8_t* rp = guest::ptr((uintptr_t)lprc)) { memcpy(rect, rp, 16); haveRect = true; }
    std::vector<uint32_t> glyphs, codes;
    if (options & 0x0010) { // ETO_GLYPH_INDEX: 16-bit glyph indices
        if (const uint8_t* p = str ? guest::ptr((uintptr_t)str) : nullptr)
            for (uint32_t i = 0; i < count; ++i) glyphs.push_back(GidFromIndex(*f, (uint32_t)(p[i * 2] | (p[i * 2 + 1] << 8))));
    } else {
        codes = ReadCodes(str, count, wide);
        for (uint32_t c : codes) glyphs.push_back(GlyphFor(*f, c));
    }
    std::vector<int> dxv;
    if (lpDx && count) {
        const uint32_t n = (options & 0x2000) ? count * 2 : count;
        if (const uint8_t* dp = guest::ptr((uintptr_t)lpDx)) { dxv.resize(n); memcpy(dxv.data(), dp, n * 4); }
    }
    return EngineTextOut(dc, x, y, options, haveRect ? rect : nullptr, glyphs,
                         (options & 0x0010) ? nullptr : &codes, dxv.empty() ? nullptr : &dxv);
}

// Text width/height on the engine for DrawText/TabbedTextOut (device units).
static int MeasureRun(fe::Font& f, GdiContext& ctx, const std::wstring& s) {
    std::vector<uint32_t> codes(s.begin(), s.end()), glyphs;
    for (uint32_t c : codes) glyphs.push_back(GlyphFor(f, c));
    int w = 0;
    for (int a : RunAdvances(f, ctx, glyphs, &codes)) w += a;
    return w;
}

static bool DrawRun(uint32_t dc, int x, int y, uint32_t options, const int* rect, const std::wstring& s) {
    fe::Font* f = FontForDC(dc);
    if (!f) return false;
    std::vector<uint32_t> codes(s.begin(), s.end()), glyphs;
    for (uint32_t c : codes) glyphs.push_back(GlyphFor(*f, c));
    return EngineTextOut(dc, x, y, options, rect, glyphs, &codes, nullptr);
}

// ------------------------------------------------------------ exported APIs

// GetCharWidth(32)A/W and GetCharABCWidthsA/W. A ranges are single-byte
// (ANSI code page) and converted to Unicode; W ranges are UTF-16 code points.
// Bad arguments fail without touching the buffer. The engine answers when it
// is enabled (s_trueTypeGdiText), else the 8x16 font's constant widths.
static int CharWidths(void* hdc, uint32_t first, uint32_t last, void* out, bool abc, bool wide) {
    if (!out || last < first ||
        s_deviceContexts.find((uint32_t)(uintptr_t)hdc) == s_deviceContexts.end()) {
        guest::set_last_error(87);
        return 0;
    }
    if (!wide && (first > 0xFF || last > 0xFF)) { guest::set_last_error(87); return 0; }
    if (wide && last > 0xFFFF) { guest::set_last_error(87); return 0; }
    fe::Font* f = s_trueTypeGdiText ? FontForDC((uint32_t)(uintptr_t)hdc) : nullptr;
    if (abc && f && !f->face->scalable) { guest::set_last_error(87); return 0; } // XP: TrueType only
    const LogUnits u = LogUnitsFor((uint32_t)(uintptr_t)hdc);
    for (uint32_t c = first; c <= last; ++c) {
        const uint32_t i = c - first;
        if (f) {
            const fe::Glyph& g = fe::GetGlyph(*f, GlyphFor(*f, wide ? c : AnsiToUnicode((uint8_t)c)));
            if (abc) {
                guest::wr32((uintptr_t)out + i * 12 + 0, (uint32_t)u.X(g.abcA));
                guest::wr32((uintptr_t)out + i * 12 + 4, (uint32_t)u.X(g.abcB));
                guest::wr32((uintptr_t)out + i * 12 + 8, (uint32_t)u.X(g.abcC));
            } else {
                guest::wr32((uintptr_t)out + i * 4, (uint32_t)u.X(g.incX));
            }
        } else if (abc) {
            guest::wr32((uintptr_t)out + i * 12 + 0, 0);
            guest::wr32((uintptr_t)out + i * 12 + 4, 8);
            guest::wr32((uintptr_t)out + i * 12 + 8, 0);
        } else {
            guest::wr32((uintptr_t)out + i * 4, 8);
        }
    }
    return 1;
}

int GetCharABCWidthsW(void* hdc, uint32_t first, uint32_t last, void* abc) { return CharWidths(hdc, first, last, abc, true, true); }
int GetCharABCWidthsA(void* hdc, uint32_t first, uint32_t last, void* abc) { return CharWidths(hdc, first, last, abc, true, false); }
int GetCharWidthW(void* hdc, uint32_t first, uint32_t last, void* widths) { return CharWidths(hdc, first, last, widths, false, true); }
int GetCharWidthA(void* hdc, uint32_t first, uint32_t last, void* widths) { return CharWidths(hdc, first, last, widths, false, false); }
int GetCharWidth32W(void* hdc, uint32_t first, uint32_t last, void* widths) { return CharWidths(hdc, first, last, widths, false, true); }
int GetCharWidth32A(void* hdc, uint32_t first, uint32_t last, void* widths) { return CharWidths(hdc, first, last, widths, false, false); }

int GetCharABCWidthsI(void* hdc, uint32_t first, uint32_t count, const void* glyphs, void* abc) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f || !count || !abc) { guest::set_last_error(87); return 0; }
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t gid = first + i;
        if (glyphs) gid = guest::rd32((uintptr_t)glyphs + i * 2) & 0xFFFF;
        const fe::Glyph& g = fe::GetGlyph(*f, GidFromIndex(*f, gid));
        guest::wr32((uintptr_t)abc + i * 12 + 0, (uint32_t)g.abcA);
        guest::wr32((uintptr_t)abc + i * 12 + 4, (uint32_t)g.abcB);
        guest::wr32((uintptr_t)abc + i * 12 + 8, (uint32_t)g.abcC);
    }
    return 1;
}

int GetCharWidthI(void* hdc, uint32_t first, uint32_t count, const void* glyphs, void* widths) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f || !count || !widths) { guest::set_last_error(87); return 0; }
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t gid = glyphs ? (guest::rd32((uintptr_t)glyphs + i * 2) & 0xFFFF) : first + i;
        guest::wr32((uintptr_t)widths + i * 4, (uint32_t)fe::GetGlyph(*f, GidFromIndex(*f, gid)).incX);
    }
    return 1;
}

static int FloatWidths(void* hdc, uint32_t first, uint32_t last, void* out, bool abc, bool wide) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f || !out || last < first) { guest::set_last_error(87); return 0; }
    if ((!wide && last > 0xFF) || last > 0xFFFF) { guest::set_last_error(87); return 0; }
    for (uint32_t c = first; c <= last; ++c) {
        const uint32_t ch = wide ? c : AnsiToUnicode((uint8_t)c);
        const fe::Glyph& g = fe::GetGlyph(*f, GlyphFor(*f, ch));
        if (abc) {
            const float v[3] = {(float)g.abcA, (float)g.abcB, (float)g.abcC};
            for (int k = 0; k < 3; ++k) { uint32_t b; memcpy(&b, &v[k], 4); guest::wr32((uintptr_t)out + (c - first) * 12 + k * 4, b); }
        } else {
            const float v = (float)g.incX / 16.0f; // Windows: widths in 1/16ths here (Wine: |eM11| / 16)
            uint32_t b; memcpy(&b, &v, 4);
            guest::wr32((uintptr_t)out + (c - first) * 4, b);
        }
    }
    return 1;
}
int GetCharABCWidthsFloatW(void* hdc, uint32_t first, uint32_t last, void* abcf) { return FloatWidths(hdc, first, last, abcf, true, true); }
int GetCharABCWidthsFloatA(void* hdc, uint32_t first, uint32_t last, void* abcf) { return FloatWidths(hdc, first, last, abcf, true, false); }
int GetCharWidthFloatW(void* hdc, uint32_t first, uint32_t last, void* w) { return FloatWidths(hdc, first, last, w, false, true); }
int GetCharWidthFloatA(void* hdc, uint32_t first, uint32_t last, void* w) { return FloatWidths(hdc, first, last, w, false, false); }

// GetGlyphIndicesA/W: 0xFFFF (GGI_MARK_NONEXISTING_GLYPHS) or the default glyph for missing ones.
static uint32_t GlyphIndices(void* hdc, const void* str, int count, void* out, uint32_t flags, bool wide) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f || count < 0) return kGdiError;
    std::vector<uint32_t> codes = ReadCodes(str, (uint32_t)count, wide);
    // Missing glyphs: 0xFFFF with GGI_MARK_NONEXISTING_GLYPHS, else the
    // default glyph (TrueType: OS/2 usDefaultChar's glyph; raster: tmDefaultChar).
    uint32_t defGlyph = 0;
    if (f->face->scalable) {
        if (TT_OS2* os2 = (TT_OS2*)FT_Get_Sfnt_Table(f->face->ft, FT_SFNT_OS2))
            defGlyph = os2->usDefaultChar ? fe::GlyphIndex(*f, os2->usDefaultChar) : 0; // 0: .notdef
    } else {
        defGlyph = f->tm.defaultChar;
    }
    for (int i = 0; i < count; ++i) {
        uint32_t g;
        if (f->face->scalable) {
            g = fe::GlyphIndex(*f, codes[(size_t)i]);
            if (!g) g = (flags & 1) ? 0xFFFF : defGlyph;
        } else {
            // Raster fonts: the "glyph index" is the code page byte.
            const int b = UnicodeToAnsi(codes[(size_t)i]);
            const bool have = b >= 0 && (uint32_t)b >= f->tm.firstChar && (uint32_t)b <= f->tm.lastChar &&
                              fe::GlyphIndex(*f, (uint32_t)b);
            g = have ? (uint32_t)b : ((flags & 1) ? 0xFFFF : defGlyph);
        }
        if (out) guest::wr16((uintptr_t)out + i * 2, (uint16_t)g);
    }
    return (uint32_t)count;
}
uint32_t GetGlyphIndicesW(void* hdc, const wchar_t* str, int c, void* pgi, uint32_t fl) { return GlyphIndices(hdc, str, c, pgi, fl, true); }
uint32_t GetGlyphIndicesA(void* hdc, const char* str, int c, void* pgi, uint32_t fl) { return GlyphIndices(hdc, str, c, pgi, fl, false); }

int GetTextCharsetInfo(void* hdc, void* lpSig, uint32_t flags) {
    (void)flags;
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f) return 1; // DEFAULT_CHARSET
    if (lpSig) {
        uint8_t sig[24] = {};
        memcpy(sig, f->face->usb, 16);
        memcpy(sig + 16, &f->face->csb0, 4);
        if (uint8_t* p = guest::ptr((uintptr_t)lpSig)) memcpy(p, sig, 24);
    }
    return f->charset;
}

int GetTextCharset(void* hdc) { return GetTextCharsetInfo(hdc, nullptr, 0); }

uint32_t GetFontData(void* hdc, uint32_t table, uint32_t offset, void* buffer, uint32_t cb) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f) return kGdiError;
    uint8_t* p = buffer ? guest::ptr((uintptr_t)buffer) : nullptr;
    const long r = fe::FontData(*f, table, offset, p, p ? cb : 0);
    return r < 0 ? kGdiError : (uint32_t)r;
}

// ------------------------------------------------------------ GetKerningPairs
// The font's `kern` table: format 0 subtables with horizontal kerning (not
// minimum values, not cross-stream), glyph pairs turned into character pairs
// through the cmap (each glyph's lowest character), amounts scaled to the
// realized size and given in logical units. Raster fonts have none.
namespace {

struct KernPair { uint16_t first, second; int amount; };

std::vector<KernPair> FontKernPairs(fe::Font& f, const LogUnits& u) {
    std::vector<KernPair> out;
    if (!f.face->scalable) return out;
    const long len = fe::FontData(f, 0x6E72656B /* 'kern' as GetFontData takes it */, 0, nullptr, 0);
    if (len < 4) return out;
    std::vector<uint8_t> k((size_t)len);
    if (fe::FontData(f, 0x6E72656B, 0, k.data(), (uint32_t)len) != len) return out;
    auto be16 = [&](size_t o) -> uint32_t { return o + 2 <= k.size() ? (uint32_t)((k[o] << 8) | k[o + 1]) : 0u; };

    // Glyph -> lowest character mapping to it.
    std::map<uint32_t, uint32_t> charOf;
    {
        std::lock_guard<std::recursive_mutex> lock(fe::g_lock);
        FT_Face ft = f.face->ft;
        fe::Activate(f);
        FT_UInt gid = 0;
        for (FT_ULong c = FT_Get_First_Char(ft, &gid); gid; c = FT_Get_Next_Char(ft, c, &gid))
            if (c <= 0xFFFF) charOf.emplace(gid, (uint32_t)c);
    }
    // Scaled from the requested height, unrounded: a cell height over the
    // font's win ascent + descent, a character height over the em. Not the
    // realized ppem, which a VDMX entry can make smaller (XP: Arial at cell
    // height 12 realizes ppem 9, yet kerns as at 10.74).
    FT_Face ft = f.face->ft;
    const double em = ft->units_per_EM ? ft->units_per_EM : 2048;
    double emPx = f.ppem;
    if (f.lf.height < 0) emPx = -f.lf.height;
    else if (f.lf.height > 0) {
        TT_OS2* os2 = (TT_OS2*)FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
        const int units = os2 ? os2->usWinAscent + std::abs((int16_t)os2->usWinDescent) : 0;
        if (units > 0) emPx = (double)f.lf.height * em / units;
    }
    const double scale = emPx * f.scaleX / em;

    const uint32_t nTables = be16(2);
    size_t o = 4;
    for (uint32_t t = 0; t < nTables && o + 6 <= k.size(); ++t) {
        const uint32_t subLen = be16(o + 2), coverage = be16(o + 4);
        const bool horizontal = (coverage & 1) != 0, minimum = (coverage & 2) != 0, cross = (coverage & 4) != 0;
        if ((coverage >> 8) == 0 && horizontal && !minimum && !cross) {
            const uint32_t nPairs = be16(o + 6);
            for (uint32_t i = 0; i < nPairs; ++i) {
                const size_t e = o + 14 + (size_t)i * 6;
                if (e + 6 > k.size()) break;
                auto a = charOf.find(be16(e)), b = charOf.find(be16(e + 2));
                if (a == charOf.end() || b == charOf.end()) continue;
                const double dev = (int16_t)be16(e + 4) * scale;
                const int devRounded = (int)(dev < 0 ? std::ceil(dev - 0.5) : std::floor(dev + 0.5));
                out.push_back({(uint16_t)a->second, (uint16_t)b->second, u.X(devRounded)});
            }
        }
        if (subLen < 6) break;
        o += subLen;
    }
    return out;
}

uint32_t KerningPairs(void* hdc, uint32_t nPairs, void* buffer, bool wide) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f) return 0;
    if (buffer && !nPairs) { guest::set_last_error(87); return 0; } // ERROR_INVALID_PARAMETER (XP)
    std::vector<KernPair> pairs = FontKernPairs(*f, LogUnitsFor((uint32_t)(uintptr_t)hdc));
    if (!wide) {
        // ANSI: both characters in the code page.
        std::vector<KernPair> ansi;
        for (const KernPair& p : pairs) {
            const int a = UnicodeToAnsi(p.first), b = UnicodeToAnsi(p.second);
            if (a >= 0 && b >= 0) ansi.push_back({(uint16_t)a, (uint16_t)b, p.amount});
        }
        pairs.swap(ansi);
    }
    if (!buffer) return (uint32_t)pairs.size();
    const uint32_t n = std::min<uint32_t>(nPairs, (uint32_t)pairs.size());
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t at = (uint32_t)(uintptr_t)buffer + i * 8;
        guest::wr16(at, pairs[i].first);
        guest::wr16(at + 2, pairs[i].second);
        guest::wr32(at + 4, (uint32_t)pairs[i].amount);
    }
    return n;
}

} // namespace

uint32_t GetKerningPairsW(void* hdc, uint32_t nPairs, void* buffer) { return KerningPairs(hdc, nPairs, buffer, true); }
uint32_t GetKerningPairsA(void* hdc, uint32_t nPairs, void* buffer) { return KerningPairs(hdc, nPairs, buffer, false); }

// GLYPHSET: cbThis, flAccel, cGlyphsSupported, cRanges, WCRANGE[] { wcLow, cGlyphs }.
uint32_t GetFontUnicodeRanges(void* hdc, void* lpgs) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f) return 0;
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    uint32_t total = 0;
    FT_Face ft = f->face->ft;
    if (f->face->scalable) {
        fe::Activate(*f);
        FT_UInt gi;
        for (FT_ULong c = FT_Get_First_Char(ft, &gi); gi; c = FT_Get_Next_Char(ft, c, &gi)) {
            if (c > 0xFFFF) break;
            uint32_t ch = (uint32_t)c;
            if (ft->charmap && ft->charmap->encoding == FT_ENCODING_MS_SYMBOL && ch >= 0xF000 && ch < 0xF100) ch -= 0xF000;
            if (!ranges.empty() && ranges.back().first + ranges.back().second == ch) ranges.back().second++;
            else ranges.push_back({ch, 1});
            ++total;
        }
    } else {
        for (uint32_t b = f->tm.firstChar; b <= f->tm.lastChar && b < 256; ++b) {
            const uint32_t ch = AnsiToUnicode((uint8_t)b);
            if (!ranges.empty() && ranges.back().first + ranges.back().second == ch) ranges.back().second++;
            else ranges.push_back({ch, 1});
            ++total;
        }
    }
    const uint32_t size = 16 + (uint32_t)ranges.size() * 4;
    if (!lpgs) return size;
    uint8_t* p = guest::ptr((uintptr_t)lpgs);
    if (!p) return 0;
    const uint32_t hdr[4] = {size, 0, total, (uint32_t)ranges.size()};
    memcpy(p, hdr, 16);
    for (size_t i = 0; i < ranges.size(); ++i) {
        const uint16_t r[2] = {(uint16_t)ranges[i].first, (uint16_t)ranges[i].second};
        memcpy(p + 16 + i * 4, r, 4);
    }
    return size;
}

// Face name the DC's font reports. Without installed fonts (tools/install_fonts.py)
// the engine has no faces: report the LOGFONT's name, as before the engine.
static bool ReportedFaceName(void* hdc, std::wstring& name) {
    if (fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc)) { name = f->reportedName; return true; }
    auto it = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (it == s_deviceContexts.end()) return false;
    LogFontW lf;
    if (!GetFontLogFont(it->second.selectedFont, lf)) lf.faceName = L"System";
    name = lf.faceName.empty() ? L"System" : lf.faceName;
    return true;
}

int GetTextFaceW(void* hdc, int nCount, wchar_t* lpFaceName) {
    std::wstring name;
    if (!ReportedFaceName(hdc, name)) return 0;
    const int len = (int)name.size() + 1;
    if (!lpFaceName) return len;
    if (nCount <= 0) return 0;
    const int n = std::min(nCount, len);
    for (int i = 0; i < n - 1; ++i) guest::wr16((uintptr_t)lpFaceName + i * 2, (uint16_t)name[(size_t)i]);
    guest::wr16((uintptr_t)lpFaceName + (n - 1) * 2, 0);
    return n;
}

int GetTextFaceA(void* hdc, int nCount, char* lpFaceName) {
    std::wstring wname;
    if (!ReportedFaceName(hdc, wname)) return 0;
    std::string name;
    for (wchar_t c : wname) { int b = UnicodeToAnsi(c); name += (char)(b < 0 ? '?' : b); }
    const int len = (int)name.size() + 1;
    if (!lpFaceName) return len;
    if (nCount <= 0) return 0;
    const int n = std::min(nCount, len);
    for (int i = 0; i < n - 1; ++i) guest::wr8((uintptr_t)lpFaceName + i, (uint8_t)name[(size_t)i]);
    guest::wr8((uintptr_t)lpFaceName + n - 1, 0);
    return n - 1; // A: characters copied, without the terminator
}

// ---------------------------------------------------- GetOutlineTextMetrics

static uint32_t OutlineTextMetrics(void* hdc, uint32_t cb, void* lpotm, bool wide) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f || !f->face->scalable) return 0;
    FT_Face ft = f->face->ft;
    TT_OS2* os2 = (TT_OS2*)FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
    TT_HoriHeader* hhea = (TT_HoriHeader*)FT_Get_Sfnt_Table(ft, FT_SFNT_HHEA);
    TT_Postscript* post = (TT_Postscript*)FT_Get_Sfnt_Table(ft, FT_SFNT_POST);
    if (!os2 || !hhea) return 0;
    const FT_Fixed emScale = FT_MulDiv(f->ppem, 1 << 16, ft->units_per_EM);
    const LogUnits u = LogUnitsFor((uint32_t)(uintptr_t)hdc);
    // Font-unit values scaled to the device size, then reported in logical units.
    auto SX = [&](FT_Long v) { return (int32_t)u.X((int)FT_MulFix(v, emScale)); };
    auto S = [&](FT_Long v) { return (int32_t)u.Y((int)FT_MulFix(v, emScale)); };
    const fe::TextMetric tm = LogicalTM(fe::ScaledTM(*f), u);

    std::wstring family = f->face->family, faceName = f->face->full, style = f->face->style;
    std::wstring fullName = fe::NameFromTable(ft, TT_NAME_ID_UNIQUE_ID);
    if (fullName.empty()) fullName = faceName;
    if (f->fakeBold || f->fakeItalic) {
        // Synthesised styles report the requested style.
        style = f->fakeBold ? (f->fakeItalic || f->face->italic ? L"Bold Italic" : L"Bold") : L"Italic";
        if (f->fakeBold && f->face->italic) style = L"Bold Italic";
        faceName = family + L" " + style;
    }
    const uint32_t tmSize = wide ? 60 : 56;
    const uint32_t base = 4 + tmSize + 152; // 216 (W) / 212 (A)
    auto strBytes = [&](const std::wstring& s) { return (uint32_t)(s.size() + 1) * (wide ? 2 : 1); };
    const uint32_t total = base + strBytes(family) + strBytes(faceName) + strBytes(style) + strBytes(fullName);
    if (!lpotm) return total;
    std::vector<uint8_t> buf(total, 0);
    uint8_t* p = buf.data();
    auto put = [&](uint32_t off, int32_t v) { memcpy(p + off, &v, 4); };
    put(0, (int32_t)total);
    WriteTM(p + 4, tm, wide);
    uint32_t o = 4 + tmSize;              // otmFiller
    p[o] = 0;
    memcpy(p + o + 1, os2->panose, 10);   // otmPanoseNumber
    o += 12;                              // -> otmfsSelection (DWORD aligned)
    uint32_t fsSel = os2->fsSelection;
    if (f->fakeItalic) fsSel |= 1;
    if (f->fakeBold) fsSel |= 1 << 5;
    put(o + 0, (int32_t)fsSel);
    put(o + 4, os2->fsType & 0x30E);
    put(o + 8, hhea->caret_Slope_Rise);
    put(o + 12, hhea->caret_Slope_Run);
    put(o + 16, 0);                       // otmItalicAngle
    put(o + 20, ft->units_per_EM);        // otmEMSquare
    put(o + 24, S(os2->sTypoAscender));
    put(o + 28, S(os2->sTypoDescender));
    put(o + 32, S(os2->sTypoLineGap));
    put(o + 36, S(os2->sCapHeight));
    put(o + 40, S(os2->sxHeight));
    put(o + 44, SX(ft->bbox.xMin)); put(o + 48, S(ft->bbox.yMax)); put(o + 52, SX(ft->bbox.xMax)); put(o + 56, S(ft->bbox.yMin));
    put(o + 60, tm.ascent);               // otmMacAscent
    put(o + 64, -tm.descent);             // otmMacDescent
    put(o + 68, S(hhea->Line_Gap));       // otmMacLineGap
    put(o + 72, 0);                       // otmusMinimumPPEM
    put(o + 76, SX(os2->ySubscriptXSize)); put(o + 80, S(os2->ySubscriptYSize));
    put(o + 84, SX(os2->ySubscriptXOffset)); put(o + 88, S(os2->ySubscriptYOffset));
    put(o + 92, SX(os2->ySuperscriptXSize)); put(o + 96, S(os2->ySuperscriptYSize));
    put(o + 100, SX(os2->ySuperscriptXOffset)); put(o + 104, S(os2->ySuperscriptYOffset));
    put(o + 108, S(os2->yStrikeoutSize)); put(o + 112, S(os2->yStrikeoutPosition));
    put(o + 116, post ? S(post->underlineThickness) : 0);
    put(o + 120, post ? S(post->underlinePosition) : 0);
    uint32_t off = base;
    auto putStr = [&](uint32_t field, const std::wstring& s) {
        put(field, (int32_t)off);
        for (wchar_t c : s) {
            if (wide) { p[off] = (uint8_t)c; p[off + 1] = (uint8_t)(c >> 8); off += 2; }
            else { int b = UnicodeToAnsi(c); p[off++] = (uint8_t)(b < 0 ? '?' : b); }
        }
        off += wide ? 2 : 1;
    };
    putStr(o + 124, family);
    putStr(o + 128, faceName);
    putStr(o + 132, style);
    putStr(o + 136, fullName);
    uint8_t* dst = guest::ptr((uintptr_t)lpotm);
    if (!dst) return 0;
    // A short buffer gets the fixed part only: no strings, name offsets NULL,
    // nothing written past cb; otmSize says what was returned.
    if (cb < total) {
        const uint32_t n = std::min(cb, base);
        for (uint32_t k = 0; k < 4; ++k) memset(p + o + 124 + k * 4, 0, 4);
        memcpy(p, &n, 4);
        memcpy(dst, p, n);
        return n;
    }
    memcpy(dst, p, total);
    return total;
}

uint32_t GetOutlineTextMetricsA(void* hdc, uint32_t cb, void* lpotm) { return OutlineTextMetrics(hdc, cb, lpotm, false); }
uint32_t GetOutlineTextMetricsW(void* hdc, uint32_t cb, void* lpotm) { return OutlineTextMetrics(hdc, cb, lpotm, true); }

// ------------------------------------------------------------ GetGlyphOutline

// GGO_NATIVE / GGO_BEZIER (Wine get_native_glyph_outline /
// get_bezier_glyph_outline): TTPOLYGONHEADER { cb, dwType, pfxStart } and
// TTPOLYCURVE { wType, cpfx, apfx[] } records, in POINTFX (16.16 FIXED).
namespace {

void PutPointFX(std::vector<uint8_t>* out, size_t at, const FT_Vector& v) {
    if (!out) return;
    auto fx = [](FT_Pos c) -> uint32_t {
        const int32_t value = (int32_t)(c >> 6);
        uint32_t fract = (uint32_t)(c & 0x3F) << 10;
        fract |= (fract >> 6) | (fract >> 12);
        return ((uint32_t)(uint16_t)value << 16) | (fract & 0xFFFF);
    };
    const uint32_t x = fx(v.x), y = fx(v.y);
    memcpy(out->data() + at, &x, 4);
    memcpy(out->data() + at + 4, &y, 4);
}
void Put32(std::vector<uint8_t>* out, size_t at, uint32_t v) { if (out) memcpy(out->data() + at, &v, 4); }
void Put16(std::vector<uint8_t>* out, size_t at, uint16_t v) { if (out) memcpy(out->data() + at, &v, 2); }

size_t NativeOutline(const FT_Outline& o, std::vector<uint8_t>* out) {
    size_t needed = 0;
    int point = 0;
    for (int contour = 0; contour < o.n_contours; ++contour) {
        if (point == o.contours[contour]) { ++point; continue; } // one-point contours are ignored
        const size_t phStart = needed;
        const int firstPt = point;
        Put32(out, needed + 4, 24); // TT_POLYGON_TYPE
        PutPointFX(out, needed + 8, o.points[point]);
        needed += 16;
        ++point;
        while (point <= o.contours[contour]) {
            const size_t pc = needed;
            const uint16_t type = (o.tags[point] & FT_CURVE_TAG_ON) ? 1 : 2; // TT_PRIM_LINE / TT_PRIM_QSPLINE
            uint32_t cpfx = 0;
            do {
                PutPointFX(out, pc + 4 + cpfx * 8, o.points[point]);
                ++cpfx; ++point;
            } while (point <= o.contours[contour] &&
                     (o.tags[point] & FT_CURVE_TAG_ON) == (o.tags[point - 1] & FT_CURVE_TAG_ON));
            if (point > o.contours[contour] && !(o.tags[point - 1] & FT_CURVE_TAG_ON)) {
                PutPointFX(out, pc + 4 + cpfx * 8, o.points[firstPt]);
                ++cpfx;
            } else if (point <= o.contours[contour] && (o.tags[point] & FT_CURVE_TAG_ON)) {
                PutPointFX(out, pc + 4 + cpfx * 8, o.points[point]);
                ++cpfx; ++point;
            }
            Put16(out, pc, type);
            Put16(out, pc + 2, (uint16_t)cpfx);
            needed += 4 + (size_t)cpfx * 8;
        }
        Put32(out, phStart, (uint32_t)(needed - phStart));
    }
    return needed;
}

size_t BezierOutline(const FT_Outline& o, std::vector<uint8_t>* out) {
    size_t needed = 0;
    int point = 0;
    for (int contour = 0; contour < o.n_contours; ++contour) {
        const size_t phStart = needed;
        const int firstPt = point;
        Put32(out, needed + 4, 24);
        PutPointFX(out, needed + 8, o.points[point]);
        needed += 16;
        ++point;
        while (point <= o.contours[contour]) {
            const size_t pc = needed;
            const uint16_t type = (o.tags[point] & FT_CURVE_TAG_ON) ? 1 : 3; // TT_PRIM_LINE / TT_PRIM_CSPLINE
            uint32_t cpfx = 0;
            do {
                if (type == 1) {
                    PutPointFX(out, pc + 4 + cpfx * 8, o.points[point]);
                    ++cpfx; ++point;
                } else {
                    FT_Vector c[4];
                    c[0] = o.points[point - 1];
                    if (!(o.tags[point - 1] & FT_CURVE_TAG_ON)) {
                        c[0].x = (c[0].x + o.points[point].x + 1) >> 1;
                        c[0].y = (c[0].y + o.points[point].y + 1) >> 1;
                    }
                    if (point + 1 > o.contours[contour]) c[3] = o.points[firstPt];
                    else {
                        c[3] = o.points[point + 1];
                        if (!(o.tags[point + 1] & FT_CURVE_TAG_ON)) {
                            c[3].x = (c[3].x + o.points[point].x + 1) >> 1;
                            c[3].y = (c[3].y + o.points[point].y + 1) >> 1;
                        }
                    }
                    c[1].x = (2 * o.points[point].x + 1) / 3;
                    c[1].y = (2 * o.points[point].y + 1) / 3;
                    c[2] = c[1];
                    c[1].x += (c[0].x + 1) / 3; c[1].y += (c[0].y + 1) / 3;
                    c[2].x += (c[3].x + 1) / 3; c[2].y += (c[3].y + 1) / 3;
                    PutPointFX(out, pc + 4 + cpfx * 8, c[1]);
                    PutPointFX(out, pc + 4 + (cpfx + 1) * 8, c[2]);
                    PutPointFX(out, pc + 4 + (cpfx + 2) * 8, c[3]);
                    cpfx += 3; ++point;
                }
            } while (point <= o.contours[contour] &&
                     (o.tags[point] & FT_CURVE_TAG_ON) == (o.tags[point - 1] & FT_CURVE_TAG_ON));
            if (point <= o.contours[contour] && (o.tags[point] & FT_CURVE_TAG_ON)) ++point;
            Put16(out, pc, type);
            Put16(out, pc + 2, (uint16_t)cpfx);
            needed += 4 + (size_t)cpfx * 8;
        }
        Put32(out, phStart, (uint32_t)(needed - phStart));
    }
    return needed;
}

// The glyph's outline in device space (26.6, y up): hinted unless asked not
// to, fake bold/italic applied, then the MAT2.
bool LoadOutline(fe::Font& f, uint32_t gid, bool unhinted, const int32_t m2[4], std::vector<uint8_t>* outBuf,
                 bool bezier, size_t& needed) {
    std::lock_guard<std::recursive_mutex> lock(fe::g_lock);
    FT_Face ft = f.face->ft;
    fe::Activate(f);
    FT_Int32 flags = FT_LOAD_NO_BITMAP | FT_LOAD_IGNORE_GLOBAL_ADVANCE_WIDTH | (unhinted ? FT_LOAD_NO_HINTING : 0);
    if (FT_Load_Glyph(ft, gid, flags) && (unhinted || FT_Load_Glyph(ft, gid, flags | FT_LOAD_NO_HINTING))) return false;
    FT_GlyphSlot slot = ft->glyph;
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE) return false;
    if (f.fakeBold) FT_Outline_Embolden(&slot->outline, FT_MulDiv(f.ppem, 1 << 6, 24));
    if (f.fakeItalic) { FT_Matrix shear = {0x10000, 0x0366A, 0, 0x10000}; FT_Outline_Transform(&slot->outline, &shear); }
    if (m2[0] != 0x10000 || m2[1] || m2[2] || m2[3] != 0x10000) {
        FT_Matrix m = {m2[0], m2[2], m2[1], m2[3]}; // xx, xy, yx, yy
        FT_Outline_Transform(&slot->outline, &m);
    }
    needed = bezier ? BezierOutline(slot->outline, nullptr) : NativeOutline(slot->outline, nullptr);
    if (outBuf) {
        outBuf->assign(needed, 0);
        if (bezier) BezierOutline(slot->outline, outBuf); else NativeOutline(slot->outline, outBuf);
    }
    return true;
}

} // namespace

static uint32_t GlyphOutline(void* hdc, uint32_t ch, uint32_t format, void* lpgm, uint32_t cb, void* buffer, const void* mat2) {
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f) return kGdiError;
    if (!mat2) return kGdiError; // no MAT2: fails without an error code
    const bool byIndex = (format & 0x80) != 0; // GGO_GLYPH_INDEX
    const uint32_t kind = format & 0x7F & ~0x100u;
    if (kind > 6) return kGdiError;
    if (!f->face->scalable) { guest::set_last_error(1003); return kGdiError; } // ERROR_CAN_NOT_COMPLETE (XP)
    if (byIndex && ch >= (uint32_t)f->face->ft->num_glyphs) return kGdiError; // nonexistent glyph index
    const uint32_t gid = byIndex ? ch : GlyphFor(*f, ch & 0xFFFF); // characters are WCHARs
    const bool mono = kind == 1;
    const fe::Glyph& g = fe::GetGlyph(*f, gid, mono, kind >= 4);
    const uint32_t rowBytes = mono ? (uint32_t)(((g.blackX + 31) / 32) * 4) : (uint32_t)((g.blackX + 3) & ~3);
    const uint32_t size = rowBytes * (uint32_t)g.blackY;
    const std::vector<uint8_t>& cov = mono ? g.mono : g.alpha;
    bool empty = true;
    for (uint8_t v : cov) if (v) { empty = false; break; }
    std::vector<uint8_t> outline;
    size_t outlineSize = 0;
    if (kind == 2 || kind == 3) {
        int32_t m2[4] = {0x10000, 0, 0, 0x10000};
        if (const uint8_t* mp = mat2 ? guest::ptr((uintptr_t)mat2) : nullptr) memcpy(m2, mp, 16);
        const bool wantData = buffer && cb;
        if (!LoadOutline(*f, gid, (format & 0x100) != 0, m2, wantData ? &outline : nullptr, kind == 3, outlineSize))
            return kGdiError;
        if (wantData && cb < outlineSize) return kGdiError;
    } else if (kind != 0) {
        if (empty && g.blackX <= 1 && g.blackY <= 1 && buffer && cb) return kGdiError; // empty glyph: gm untouched
        if (buffer && cb && cb < size) return kGdiError;
    }
    if (lpgm) {
        // MAT2 (four 16.16 FIXED: eM11, eM12, eM21, eM22) transforms the
        // metrics; the identity leaves them as they are.
        int32_t m2[4] = {0x10000, 0, 0, 0x10000};
        if (const uint8_t* mp = mat2 ? guest::ptr((uintptr_t)mat2) : nullptr) memcpy(m2, mp, 16);
        int blackX = g.blackX, blackY = g.blackY, originX = g.originX, originY = g.originY, incX = g.incX, incY = 0;
        if (m2[0] != 0x10000 || m2[1] || m2[2] || m2[3] != 0x10000) {
            // Points in 26.6, y up; FIXED * 26.6 -> 26.6.
            auto tx = [&](int64_t x, int64_t y) { return (x * m2[0] + y * m2[2]) >> 16; };
            auto ty = [&](int64_t x, int64_t y) { return (x * m2[1] + y * m2[3]) >> 16; };
            const int64_t x0 = (int64_t)g.originX << 6, x1 = (int64_t)(g.originX + g.blackX) << 6;
            const int64_t y0 = (int64_t)g.originY << 6, y1 = (int64_t)(g.originY - g.blackY) << 6;
            int64_t xmin = INT64_MAX, xmax = INT64_MIN, ymin = INT64_MAX, ymax = INT64_MIN;
            for (int64_t px : {x0, x1}) for (int64_t py : {y0, y1}) {
                const int64_t X = tx(px, py), Y = ty(px, py);
                xmin = std::min(xmin, X); xmax = std::max(xmax, X); ymin = std::min(ymin, Y); ymax = std::max(ymax, Y);
            }
            xmin &= -64; xmax = (xmax + 63) & -64; ymin &= -64; ymax = (ymax + 63) & -64;
            blackX = std::max<int>(1, (int)((xmax - xmin) >> 6));
            blackY = std::max<int>(1, (int)((ymax - ymin) >> 6));
            originX = (int)(xmin >> 6);
            originY = (int)(ymax >> 6);
            const int64_t ax = tx((int64_t)g.incX << 6, 0), ay = ty((int64_t)g.incX << 6, 0);
            incX = (int)(((ax + 63) & -64) >> 6);
            incY = (int)((-((ay + 63) & -64)) >> 6); // Wine get_advance_metric: y down
        }
        const uint32_t m = (uint32_t)(uintptr_t)lpgm;
        guest::wr32(m + 0, (uint32_t)blackX);
        guest::wr32(m + 4, (uint32_t)blackY);
        guest::wr32(m + 8, (uint32_t)originX);
        guest::wr32(m + 12, (uint32_t)originY);
        guest::wr16(m + 16, (uint16_t)incX);
        guest::wr16(m + 18, (uint16_t)incY);
    }
    if (kind == 0) return 1; // GGO_METRICS
    if (kind == 2 || kind == 3) {
        if (buffer && cb) {
            uint8_t* out = guest::ptr((uintptr_t)buffer);
            if (!out) return kGdiError;
            if (!outline.empty()) memcpy(out, outline.data(), outline.size());
        }
        return (uint32_t)outlineSize;
    }
    if (empty && g.blackX <= 1 && g.blackY <= 1) return 0;
    if (!buffer || cb == 0) return size;
    uint8_t* out = guest::ptr((uintptr_t)buffer);
    if (!out) return kGdiError;
    memset(out, 0, size);
    int32_t m2[4] = {0x10000, 0, 0, 0x10000};
    if (const uint8_t* mp = mat2 ? guest::ptr((uintptr_t)mat2) : nullptr) memcpy(m2, mp, 16);
    const bool flipX = m2[0] < 0 && m2[1] == 0 && m2[2] == 0;
    const bool flipY = m2[3] < 0 && m2[1] == 0 && m2[2] == 0;
    const int levels = kind == 4 ? 4 : (kind == 5 ? 16 : 64);
    for (int y = 0; y < g.blackY; y++) {
        const int sy = flipY ? (g.blackY - 1 - y) : y;
        for (int x = 0; x < g.blackX; x++) {
            const int sx = flipX ? (g.blackX - 1 - x) : x;
            const uint32_t a = cov.empty() ? 0 : cov[(size_t)sy * g.blackX + sx];
            if (mono) { if (a) out[(size_t)y * rowBytes + x / 8] |= (uint8_t)(0x80 >> (x & 7)); }
            else out[(size_t)y * rowBytes + x] = (uint8_t)((a * levels + 127) / 255);
        }
    }
    return size;
}

uint32_t GetGlyphOutlineW(void* hdc, uint32_t ch, uint32_t format, void* lpgm, uint32_t cb, void* buffer, const void* mat2) {
    return GlyphOutline(hdc, ch, format, lpgm, cb, buffer, mat2);
}

uint32_t GetGlyphOutlineA(void* hdc, uint32_t ch, uint32_t format, void* lpgm, uint32_t cb, void* buffer, const void* mat2) {
    if (!(format & 0x80)) ch = AnsiToUnicode((uint8_t)ch);
    return GlyphOutline(hdc, ch, format, lpgm, cb, buffer, mat2);
}

// ---------------------------------------------- GetCharacterPlacement

static uint32_t CharacterPlacement(void* hdc, const void* str, int count, void* results, bool wide) {
    if (count <= 0) return 0; // nothing written for an empty string
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f) return 0;
    std::vector<uint32_t> codes = ReadCodes(str, (uint32_t)count, wide);
    std::vector<int> adv(codes.size());
    int total = 0;
    for (size_t i = 0; i < codes.size(); i++) { adv[i] = Advance(*f, codes[i]); total += adv[i]; }
    if (results) {
        const uint32_t r = (uint32_t)(uintptr_t)results;
        const uint32_t outStr = guest::rd32(r + 4), order = guest::rd32(r + 8), dx = guest::rd32(r + 12), caret = guest::rd32(r + 16);
        const uint32_t cls = guest::rd32(r + 20), glyphs = guest::rd32(r + 24);
        const uint32_t nGlyphs = guest::rd32(r + 28);
        const uint32_t n = std::min<uint32_t>((uint32_t)codes.size(), nGlyphs ? nGlyphs : (uint32_t)codes.size());
        int run = 0;
        const uint8_t* src = guest::ptr((uintptr_t)str);
        for (uint32_t i = 0; i < n; i++) {
            if (outStr && src) { if (wide) guest::wr16(outStr + i * 2, (uint16_t)codes[i]); else guest::wr8(outStr + i, src[i]); }
            if (order) guest::wr32(order + i * 4, i);
            if (dx) guest::wr32(dx + i * 4, (uint32_t)adv[i]);
            if (caret) guest::wr32(caret + i * 4, (uint32_t)run);
            if (cls) guest::wr8(cls + i, 0);
            if (glyphs) {
                uint32_t g;
                if (f->face->scalable) g = GlyphFor(*f, codes[i]);
                else { const int b = UnicodeToAnsi(codes[i]); g = b < 0 ? f->tm.defaultChar : (uint32_t)b; } // raster: code byte
                guest::wr16(glyphs + i * 2, (uint16_t)g);
            }
            run += adv[i];
        }
        guest::wr32(r + 28, n);
        guest::wr32(r + 32, n);
    }
    return (uint32_t)(total & 0xFFFF) | ((uint32_t)fe::ScaledTM(*f).height << 16);
}

uint32_t GetCharacterPlacementW(void* hdc, const wchar_t* str, int count, int maxExtent, void* results, uint32_t flags) {
    (void)maxExtent; (void)flags;
    return CharacterPlacement(hdc, str, count, results, true);
}

uint32_t GetCharacterPlacementA(void* hdc, const char* str, int count, int maxExtent, void* results, uint32_t flags) {
    (void)maxExtent; (void)flags;
    return CharacterPlacement(hdc, str, count, results, false);
}

uint32_t GetFontLanguageInfo(void* hdc) {
    (void)hdc;
    return 0; // no GCP_* shaping required
}

// --------------------------------------------------- GetTextExtentExPoint

// str: characters (A/W), or with byIndex 16-bit glyph indices (the I version).
static int TextExtentEx(void* hdc, const void* str, int count, int maxExt, int* lpnFit, int* alpDx, void* lpSize, bool wide,
                        bool byIndex = false) {
    if (count < 0) { guest::set_last_error(87); return 0; }
    // A negative maximum is "no limit"; the A version only takes -1.
    if (!wide && maxExt < -1) { guest::set_last_error(87); return 0; }
    if (maxExt < 0) maxExt = INT32_MAX;
    fe::Font* f = FontForDC((uint32_t)(uintptr_t)hdc);
    if (!f) return 0;
    auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (dcIt == s_deviceContexts.end()) return 0;
    std::vector<uint32_t> codes, glyphs;
    if (byIndex) {
        const uint8_t* p = count && str ? guest::ptr((uintptr_t)str) : nullptr;
        if (count && !p) return 0;
        for (int i = 0; i < count; ++i) glyphs.push_back(GidFromIndex(*f, (uint32_t)(p[i * 2] | (p[i * 2 + 1] << 8))));
    } else {
        codes = ReadCodes(str, (uint32_t)count, wide);
        for (uint32_t c : codes) glyphs.push_back(GlyphFor(*f, c));
    }
    std::vector<int> extra;
    const std::vector<int> adv = RunAdvances(*f, dcIt->second, glyphs, byIndex ? nullptr : &codes, &extra);
    const LogUnits u(dcIt->second);
    int total = 0, extraTotal = 0, fit = 0;
    for (int i = 0; i < count; ++i) {
        total += adv[(size_t)i];
        extraTotal += extra[(size_t)i];
        const int logTotal = u.X(total) + extraTotal;
        if (alpDx) guest::wr32((uintptr_t)alpDx + i * 4, (uint32_t)logTotal);
        if (logTotal <= maxExt) fit = i + 1;
    }
    if (lpnFit) guest::wr32((uintptr_t)lpnFit, (uint32_t)fit);
    if (lpSize) {
        guest::wr32((uintptr_t)lpSize, (uint32_t)(u.X(total) + extraTotal));
        guest::wr32((uintptr_t)lpSize + 4, count > 0 ? (uint32_t)u.Y(fe::ScaledTM(*f).height) : 0u);
    }
    return 1;
}

// 8x16 font widths (engine off), as before the engine.
static int LegacyTextExtentExA(void* hdc, const char* lpszStr, int cchString, int nMaxExtent, int* lpnFit, int* alpDx, void* lpSize) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    LOG_INFO << "[GDI32] GetTextExtentExPointA(hdc=0x" << std::hex << dcHandle << std::dec << ", cchString=" << cchString << ", nMaxExtent=" << nMaxExtent << ")" << std::endl;
    
    // Delegate to GetTextExtentPointA for the lpSize calculation
    int ret = GetTextExtentPointA(hdc, lpszStr, cchString, lpSize);
    
    int charWidth = 8;
    uint32_t fontHandle = 0;
    if (s_deviceContexts.count(dcHandle)) {
        fontHandle = s_deviceContexts[dcHandle].selectedFont;
        if (s_fonts.count(fontHandle)) {
            int h = s_fonts[fontHandle].height;
            if (h < 0) h = -h;
            if (h == 0) h = 16;
            charWidth = h / 2;
        }
    }
    
    // Calculate how many characters fit
    int fit = 0;
    if (lpnFit) {
        for (int i = 0; i < cchString; i++) {
            if ((i + 1) * charWidth > nMaxExtent) break;
            fit = i + 1;
        }
        guest::wr32((uintptr_t)lpnFit, fit);
    }
    
    // Write partial widths if requested
    if (alpDx) {
        for (int i = 0; i < fit; i++) {
            guest::wr32((uintptr_t)alpDx + i*4, (i + 1) * charWidth);
        }
    }
    
    return ret;
}

int GetTextExtentExPointA(void* hdc, const char* str, int count, int maxExt, int* lpnFit, int* alpDx, void* lpSize) {
    if (count < 0) { guest::set_last_error(87); return 0; }
    if (!s_trueTypeGdiText) return LegacyTextExtentExA(hdc, str, count, maxExt, lpnFit, alpDx, lpSize);
    return TextExtentEx(hdc, str, count, maxExt, lpnFit, alpDx, lpSize, false);
}

int GetTextExtentExPointW(void* hdc, const wchar_t* str, int count, int maxExt, int* lpnFit, int* alpDx, void* lpSize) {
    return TextExtentEx(hdc, str, count, maxExt, lpnFit, alpDx, lpSize, true);
}

int GetTextExtentExPointI(void* hdc, const uint16_t* indices, int count, int maxExt, int* lpnFit, int* alpDx, void* lpSize) {
    return TextExtentEx(hdc, indices, count, maxExt, lpnFit, alpDx, lpSize, true, true);
}

int GetTextExtentPointI(void* hdc, const uint16_t* indices, int count, void* lpSize) {
    return TextExtentEx(hdc, indices, count, -1, nullptr, nullptr, lpSize, true, true);
}

// ------------------------------------------------------------- enumeration

namespace {

struct EnumCharset { uint32_t mask; uint8_t charset; int script; };

std::vector<EnumCharset> EnumCharsetList(uint32_t charset) {
    std::vector<EnumCharset> list;
    if (const fe::Tci* t = fe::TciFromCharset(charset)) {
        int script = 0;
        for (int i = 0; i < 32; ++i) if (t->csb0 & (1u << i)) script = i;
        list.push_back({t->csb0, t->charset, script});
        return list;
    }
    uint32_t mask = 1; // ANSI first (code page 1252)
    list.push_back({1, 0, 0});
    for (int i = 0; i < 32; ++i) {
        const uint32_t bit = 1u << i;
        if (bit & mask) continue;
        const fe::Tci* t = fe::TciFromBit(bit);
        if (!t) continue;
        list.push_back({bit, t->charset, i});
        mask |= bit;
    }
    if (~mask) list.push_back({~mask, 1, -1}); // DEFAULT_CHARSET catch-all
    return list;
}

const wchar_t* ScriptName(int script) {
    switch (script) {
    case 0: return L"Western"; case 1: return L"Central European"; case 2: return L"Cyrillic";
    case 3: return L"Greek"; case 4: return L"Turkish"; case 5: return L"Hebrew"; case 6: return L"Arabic";
    case 7: return L"Baltic"; case 8: return L"Vietnamese"; case 16: return L"Thai"; case 17: return L"Japanese";
    case 18: return L"CHINESE_GB2312"; case 19: return L"Hangul"; case 20: return L"CHINESE_BIG5";
    case 21: return L"Hangul(Johab)"; case 31: return L"Symbol"; case 32: return L"OEM/DOS";
    }
    return L"Other";
}

struct EnumData {
    LogFontW lf;       // elfLogFont
    std::wstring fullName, style;
    fe::TextMetric tm;            // ntmTm (TEXTMETRIC part)
    uint32_t ntmFlags = 0, sizeEM = 0, cellHeight = 0, avgWidth = 0;
    uint32_t usb[4] = {}, csb0 = 0;
    uint32_t type = 0;            // RASTER/DEVICE/TRUETYPE_FONTTYPE
};

// Wine get_face_enum_data.
bool FaceEnumData(const fe::Face* face, EnumData& d) {
    LogFontW lf;
    lf.faceName = face->family;
    lf.weight = face->weight;
    lf.italic = face->italic;
    if (face->scalable) lf.height = -(int)face->ft->units_per_EM;
    lf.charSet = 1;
    fe::Font* f = fe::Realize(lf, true);
    if (!f || f->face != face) {
        // Realize may pick another face of the family; force this one.
        f = nullptr;
    }
    fe::Font tmp;
    if (!f) {
        // Build an unshared font for exactly this face.
        tmp.face = face; tmp.lf = lf; tmp.charset = 0;
        if (face->scalable) {
            if (FT_New_Size(face->ft, &tmp.size)) return false;
            FT_Activate_Size(tmp.size);
            tmp.ppem = (int)face->ft->units_per_EM;
            FT_Set_Pixel_Sizes(face->ft, 0, (FT_UInt)tmp.ppem);
            fe::ComputeOutlineTM(tmp);
        } else {
            if (FT_New_Size(face->ft, &tmp.size)) return false;
            FT_Activate_Size(tmp.size);
            if (face->ft->num_fixed_sizes > 0) FT_Select_Size(face->ft, 0);
            fe::ComputeBitmapTM(tmp);
        }
        f = &tmp;
    }
    fe::TextMetric t = f->tm;
    if (face->scalable) {
        const int em = (int)face->ft->units_per_EM;
        const int cell = t.height / std::max(1, (-lf.height) / em);
        fe::TextMetric n = t;
        n.height = (int)((int64_t)32 * cell / em);
        auto sc = [&](int v) { return t.height ? (int)((int64_t)n.height * v / t.height) : 0; };
        n.ascent = sc(t.ascent);
        n.descent = n.height - n.ascent;
        n.intLeading = sc(t.intLeading);
        n.extLeading = sc(t.extLeading);
        n.aveWidth = sc(t.aveWidth);
        n.maxWidth = sc(t.maxWidth);
        d.tm = n;
        d.sizeEM = (uint32_t)em;
        d.cellHeight = (uint32_t)cell;
        d.avgWidth = (uint32_t)f->ntmAvgWidth;
    } else {
        d.tm = t;
        d.sizeEM = (uint32_t)(t.height - t.intLeading);
        d.cellHeight = (uint32_t)t.height;
        d.avgWidth = (uint32_t)t.aveWidth;
    }
    if (f == &tmp && tmp.size) FT_Done_Size(tmp.size);
    d.ntmFlags = (face->italic ? 0x01u : 0u) | (face->bold ? 0x20u : 0u); // style bits, not the weight
    if (!d.ntmFlags) d.ntmFlags = 0x40; // NTM_REGULAR
    memcpy(d.usb, face->usb, 16);
    d.csb0 = face->csb0;
    d.type = 0;
    if (d.tm.pitchAndFamily & 0x04) d.type |= 4;     // TRUETYPE_FONTTYPE
    if (d.tm.pitchAndFamily & 0x08) d.type |= 2;     // DEVICE_FONTTYPE
    if (!(d.tm.pitchAndFamily & 0x02)) d.type |= 1;  // RASTER_FONTTYPE
    d.lf = LogFontW();
    d.lf.height = d.tm.height;
    d.lf.width = d.tm.aveWidth;
    d.lf.weight = d.tm.weight;
    d.lf.italic = d.tm.italic;
    d.lf.underline = d.tm.underlined;
    d.lf.strikeOut = d.tm.struckOut;
    d.lf.outPrecision = 3;   // OUT_STROKE_PRECIS
    d.lf.clipPrecision = 2;  // CLIP_STROKE_PRECIS
    d.lf.quality = 1;        // DRAFT_QUALITY
    d.lf.pitchAndFamily = (uint8_t)((d.tm.pitchAndFamily & 0xF1) + 1);
    d.lf.faceName = face->family;
    d.fullName = face->full;
    d.style = face->style;
    return true;
}

// ENUMLOGFONTEXW (LOGFONTW 92 + FullName 128 + Style 64 + Script 64 = 348) or
// ENUMLOGFONTEXA (60 + 64 + 32 + 32 = 188); NEWTEXTMETRICEXW (60 + 16 + 24 = 100... see below).
void WriteEnumStructs(uint8_t* elf, uint8_t* ntm, const EnumData& d, const std::wstring& script, bool wide) {
    auto putLf = [&](uint8_t* p) {
        memcpy(p + 0, &d.lf.height, 4); memcpy(p + 4, &d.lf.width, 4);
        memset(p + 8, 0, 8);
        memcpy(p + 16, &d.lf.weight, 4);
        p[20] = d.lf.italic; p[21] = d.lf.underline; p[22] = d.lf.strikeOut; p[23] = d.lf.charSet;
        p[24] = d.lf.outPrecision; p[25] = d.lf.clipPrecision; p[26] = d.lf.quality; p[27] = d.lf.pitchAndFamily;
    };
    auto putStr = [&](uint8_t* p, const std::wstring& s, size_t maxChars) {
        const size_t n = std::min(s.size(), maxChars - 1);
        for (size_t i = 0; i < n; ++i) {
            if (wide) { p[i * 2] = (uint8_t)s[i]; p[i * 2 + 1] = (uint8_t)(s[i] >> 8); }
            else { int b = UnicodeToAnsi(s[i]); p[i] = (uint8_t)(b < 0 ? '?' : b); }
        }
    };
    if (wide) {
        memset(elf, 0, 348);
        putLf(elf);
        putStr(elf + 28, d.lf.faceName, 32);
        putStr(elf + 92, d.fullName, 64);
        putStr(elf + 220, d.style, 32);
        putStr(elf + 284, script, 32);
    } else {
        memset(elf, 0, 188);
        putLf(elf);
        putStr(elf + 28, d.lf.faceName, 32);
        putStr(elf + 60, d.fullName, 64);
        putStr(elf + 124, d.style, 32);
        putStr(elf + 156, script, 32);
    }
    // NEWTEXTMETRICW: TEXTMETRICW (57 bytes) + pad + ntmFlags, ntmSizeEM, ntmCellHeight, ntmAvgWidth;
    // then FONTSIGNATURE (24). W: 60 + 16 = 76 (+24 = 100); A: 56 + 16 = 72 (+24 = 96).
    const uint32_t tmSize = wide ? 60 : 56;
    memset(ntm, 0, tmSize + 40);
    WriteTM(ntm, d.tm, wide);
    const uint32_t ex[4] = {d.ntmFlags, d.sizeEM, d.cellHeight, d.avgWidth};
    memcpy(ntm + tmSize, ex, 16);
    memcpy(ntm + tmSize + 16, d.usb, 16);
    memcpy(ntm + tmSize + 32, &d.csb0, 4);
}

int g_enumDepth = 0;

// Wine font_EnumFonts; `ex` enumerates every charset (EnumFontFamiliesEx),
// else only the first one per face (EnumFontFamilies / EnumFonts).
int EnumFontsImpl(const LogFontW* filter, uint32_t proc, uint32_t lparam, bool wide, bool ex) {
    if (!proc) return 0;
    std::lock_guard<std::recursive_mutex> lock(fe::g_lock);
    fe::Init();
    const fe::CharsetSubst* charsetSubst =
        filter && !filter->faceName.empty() ? fe::CharsetSubstitute(filter->faceName) : nullptr;
    // A charset-qualified substitute lists its family in that charset only.
    const uint32_t charset = charsetSubst ? charsetSubst->charset : (filter ? filter->charSet : 1);
    std::vector<EnumCharset> charsets = EnumCharsetList(charset);
    const uint32_t scratch = EnumScratch(g_enumDepth);
    const uint32_t elfAddr = scratch, ntmAddr = scratch + 512;
    int ret = 1;

    auto emitFace = [&](const fe::Family& fam, const fe::Face* face, const std::wstring* orig) -> bool {
        if (face->notEnum) return true;
        EnumData d;
        if (!FaceEnumData(face, d)) return true;
        if (!fe::SameName(fam.name, face->family)) { d.lf.faceName = fam.name; d.fullName = face->full; }
        if (orig) d.lf.faceName = *orig;
        bool done = false;
        for (const EnumCharset& cs : charsets) {
            if (done) break;
            std::wstring script;
            if (face->csb0 == 0) {
                d.lf.charSet = d.tm.charSet = 255;
                script = ScriptName(32);
                done = true;
            } else {
                if (!(face->csb0 & cs.mask)) continue;
                if (cs.charset == 1 && (face->csb0 & ~cs.mask)) continue;
                d.lf.charSet = d.tm.charSet = cs.charset;
                script = ScriptName(cs.script);
            }
            uint8_t* elf = guest::ptr(elfAddr);
            uint8_t* ntm = guest::ptr(ntmAddr);
            if (!elf || !ntm) return false;
            WriteEnumStructs(elf, ntm, d, script, wide);
            ++g_enumDepth;
            const uint32_t r = guest::call(proc, {elfAddr, ntmAddr, d.type, lparam});
            --g_enumDepth;
            ret = (int)r;
            if (!r) return false;
            if (!ex) done = true;
        }
        return true;
    };

    if (filter && !filter->faceName.empty()) {
        const wchar_t* subst = charsetSubst ? charsetSubst->to : fe::Substitute(filter->faceName);
        const std::wstring name = subst ? std::wstring(subst) : filter->faceName;
        const std::wstring* orig = subst ? &filter->faceName : nullptr;
        std::vector<const fe::Family*> fams;
        for (const fe::Family& fam : fe::g_families) fams.push_back(&fam);
        for (const fe::Family* fam : fams) {
            const bool byFamily = fe::FamilyHasName(*fam, name);
            bool famMatch = byFamily;
            if (!famMatch) for (const fe::Face* f : fam->faces) if (fe::SameName(f->full, name)) famMatch = true;
            if (!famMatch) continue;
            for (const fe::Face* face : fam->faces) {
                if (!byFamily && !fe::SameName(face->full, name)) continue;
                if (!emitFace(*fam, face, orig)) return ret;
            }
        }
    } else {
        std::vector<const fe::Family*> sorted;
        for (const fe::Family& fam : fe::g_families) sorted.push_back(&fam);
        std::sort(sorted.begin(), sorted.end(), [](const fe::Family* a, const fe::Family* b) { return fe::Lower(a->name) < fe::Lower(b->name); });
        for (const fe::Family* fam : sorted) {
            const fe::Face* first = nullptr;
            for (const fe::Face* f : fam->faces) if (!f->notEnum) { first = f; break; }
            if (first && !emitFace(*fam, first, nullptr)) return ret;
        }
    }
    return ret;
}

LogFontW LogFontFromGuest(const void* lplf, bool wide) {
    LogFontW lf;
    lf.charSet = 1;
    const uint8_t* p = lplf ? guest::ptr((uintptr_t)lplf) : nullptr;
    if (!p) return lf;
    lf.charSet = p[23];
    for (int i = 0; i < 31; ++i) {
        const uint16_t c = wide ? (uint16_t)(p[28 + i * 2] | (p[29 + i * 2] << 8)) : AnsiToUnicode(p[28 + i]);
        if (!c) break;
        lf.faceName += (wchar_t)c;
    }
    return lf;
}

LogFontW LogFontFromName(const void* name, bool wide) {
    LogFontW lf;
    lf.charSet = 1;
    if (!name) return lf;
    if (wide) lf.faceName = guest::read_wstring((const wchar_t*)name);
    else for (unsigned char c : guest::read_string((const char*)name)) lf.faceName += (wchar_t)AnsiToUnicode(c);
    if (lf.faceName.size() > 31) lf.faceName.resize(31);
    return lf;
}

} // namespace

int EnumFontFamiliesExA(void* hdc, void* lpLogfont, void* lpProc, int32_t lParam, uint32_t dwFlags) {
    (void)hdc; (void)dwFlags;
    LogFontW lf = LogFontFromGuest(lpLogfont, false);
    return EnumFontsImpl(lpLogfont ? &lf : nullptr, (uint32_t)(uintptr_t)lpProc, (uint32_t)lParam, false, true);
}

int EnumFontFamiliesExW(void* hdc, void* lpLogfont, void* lpProc, int32_t lParam, uint32_t dwFlags) {
    (void)hdc; (void)dwFlags;
    LogFontW lf = LogFontFromGuest(lpLogfont, true);
    return EnumFontsImpl(lpLogfont ? &lf : nullptr, (uint32_t)(uintptr_t)lpProc, (uint32_t)lParam, true, true);
}

int EnumFontFamiliesA(void* hdc, const char* lpszFamily, void* lpEnumFontFamProc, uint32_t lParam) {
    (void)hdc;
    LogFontW lf = LogFontFromName(lpszFamily, false);
    return EnumFontsImpl(&lf, (uint32_t)(uintptr_t)lpEnumFontFamProc, lParam, false, false);
}

int EnumFontFamiliesW(void* hdc, const wchar_t* lpszFamily, void* lpEnumFontFamProc, uint32_t lParam) {
    (void)hdc;
    LogFontW lf = LogFontFromName(lpszFamily, true);
    return EnumFontsImpl(&lf, (uint32_t)(uintptr_t)lpEnumFontFamProc, lParam, true, false);
}

int EnumFontsA(void* hdc, const char* lpFaceName, void* lpProc, int32_t lParam) {
    (void)hdc;
    LogFontW lf = LogFontFromName(lpFaceName, false);
    return EnumFontsImpl(&lf, (uint32_t)(uintptr_t)lpProc, (uint32_t)lParam, false, false);
}

int EnumFontsW(void* hdc, const wchar_t* lpFaceName, void* lpProc, int32_t lParam) {
    (void)hdc;
    LogFontW lf = LogFontFromName(lpFaceName, true);
    return EnumFontsImpl(&lf, (uint32_t)(uintptr_t)lpProc, (uint32_t)lParam, true, false);
}

// ------------------------------------------------------- font resources

namespace {

std::string WideToAnsi(const std::wstring& w) {
    std::string s;
    for (wchar_t c : w) { int b = UnicodeToAnsi(c); s += (char)(b < 0 ? '?' : b); }
    return s;
}

std::vector<uint8_t> ReadHostFile(const std::string& path) {
    std::vector<uint8_t> data;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n > 0 && n < (64 << 20)) {
            data.resize((size_t)n);
            if (fread(data.data(), 1, data.size(), f) != data.size()) data.clear();
        }
        fclose(f);
    }
    return data;
}

// A .fot (NE "TrueType resource file", as CreateScalableFontResource writes
// it): resource 0x80CC holds the TTF's file name, resource 0x8007 the font
// directory whose dfType bit 0x80 marks a hidden font (Wine get_scalable_filename).
bool ReadFot(const std::string& hostPath, std::string& ttfName, bool& hidden) {
    std::vector<uint8_t> d = ReadHostFile(hostPath);
    auto w16 = [&](size_t o) -> uint32_t { return o + 2 <= d.size() ? (uint32_t)(d[o] | (d[o + 1] << 8)) : 0; };
    auto w32 = [&](size_t o) -> uint32_t { return o + 4 <= d.size() ? (w16(o) | (w16(o + 2) << 16)) : 0; };
    if (d.size() < 0x40 || w16(0) != 0x5A4D) return false;
    const size_t ne = w32(0x3C);
    if (ne + 0x40 > d.size() || w16(ne) != 0x454E) return false;
    const size_t rsrc = ne + w16(ne + 0x24);
    auto find = [&](uint32_t type, size_t& off, size_t& len) -> bool {
        const uint32_t align = w16(rsrc);
        size_t p = rsrc + 2;
        while (p + 8 <= d.size()) {
            const uint32_t id = w16(p), count = w16(p + 2);
            if (!id) return false;
            if (id == type && count) {
                off = (size_t)w16(p + 8) << align;
                len = (size_t)w16(p + 10) << align;
                return off + len <= d.size();
            }
            p += 8 + (size_t)count * 12;
        }
        return false;
    };
    size_t off, len;
    if (!find(0x8007, off, len) || len < 72) return false;
    hidden = (d[off + 70] & 0x80) != 0;
    if (!find(0x80CC, off, len)) return false;
    const auto* nul = (const uint8_t*)memchr(d.data() + off, 0, len);
    if (!nul) return false;
    ttfName.assign((const char*)d.data() + off, (const char*)nul);
    return true;
}

bool HasPathSeparator(const std::string& p) { return p.find('\\') != std::string::npos || p.find('/') != std::string::npos; }

// Wine add_font_resource: the path as given; a bare name also as a font in
// the system font directory (ours: the engine's fonts directory).
int AddFontFile(const std::string& guestPath, uint32_t flags) {
    if (guestPath.empty()) return 0;
    int n = fe::AddResource(guest::host_path(guestPath), flags);
    if (!n && !HasPathSeparator(guestPath)) n = fe::AddResource(fe::FontsDir() + "/" + guestPath, flags);
    return n;
}

bool RemoveFontFile(const std::string& guestPath, uint32_t flags) {
    if (guestPath.empty()) return false;
    if (fe::RemoveResource(guest::host_path(guestPath), flags)) return true;
    return !HasPathSeparator(guestPath) && fe::RemoveResource(fe::FontsDir() + "/" + guestPath, flags);
}

int AddFontResourceImpl(const std::string& file, uint32_t flags) {
    if (int n = AddFontFile(file, flags)) return n;
    std::string ttf;
    bool hidden = false;
    if (!ReadFot(guest::host_path(file), ttf, hidden)) return 0;
    if (hidden) flags |= 0x30; // FR_PRIVATE | FR_NOT_ENUM
    return AddFontFile(ttf, flags);
}

bool RemoveFontResourceImpl(const std::string& file, uint32_t flags) {
    if (RemoveFontFile(file, flags)) return true;
    std::string ttf;
    bool hidden = false;
    if (!ReadFot(guest::host_path(file), ttf, hidden)) return false;
    if (hidden) flags |= 0x30;
    return RemoveFontFile(ttf, flags);
}

// Wine create_fot: the NE "TrueType resource file" layout.
bool WriteFot(const std::string& hostPath, const std::string& fontFile, bool hiddenFont,
              const std::string& family, const std::string& face, const std::string& style) {
    std::vector<uint8_t> fontdir(251, 0);
    auto put16 = [](std::vector<uint8_t>& b, size_t o, uint32_t v) { b[o] = (uint8_t)v; b[o + 1] = (uint8_t)(v >> 8); };
    auto put32 = [&](std::vector<uint8_t>& b, size_t o, uint32_t v) { put16(b, o, v & 0xFFFF); put16(b, o + 2, v >> 16); };
    put16(fontdir, 0, 1);                 // num_of_resources
    put16(fontdir, 4, 0x200);             // dfVersion
    put32(fontdir, 6, 117 + 31);          // dfSize = offsetof(szFaceName[LF_FACESIZE - 1])
    memcpy(fontdir.data() + 10, "Wine fontdir", 12);
    put16(fontdir, 70, 0x4003 | (hiddenFont ? 0x80 : 0)); // dfType
    put16(fontdir, 74, 72); put16(fontdir, 76, 72);       // dfVertRes, dfHorizRes
    put32(fontdir, 109, 118);                              // dfFace = offsetof(szFaceName)
    size_t pos = 118;
    for (const std::string* n : {&family, &face, &style}) {
        const size_t len = std::min<size_t>(n->size(), 31);
        if (pos + len + 1 > fontdir.size()) break;
        memcpy(fontdir.data() + pos, n->data(), len);
        pos += len + 1;
    }

    std::string lastPart = fontFile;
    if (size_t sl = lastPart.find_last_of('\\'); sl != std::string::npos) lastPart = lastPart.substr(sl + 1);
    const size_t importLen = lastPart.size() + 1;
    const size_t dot = lastPart.find('.');
    const size_t resLen = dot != std::string::npos ? dot : importLen - 1;
    const std::string nonRes = std::string("FONTRES:") + face;
    const size_t fileLen = fontFile.size() + 1;

    const uint32_t lfanew = 0x40 + 0x40;  // DOS header + dos_string
    const uint32_t neSize = 0x40, rsrcTabSize = 2 + 8 + 12 + 8 + 12 + 2 + 8;
    const uint32_t rsrctab = neSize;
    const uint32_t restab = rsrctab + rsrcTabSize;
    const uint32_t imptab = restab + 1 + (uint32_t)resLen + 2 + 3;
    const uint32_t enttab = imptab + 1 + (uint32_t)importLen;
    const uint32_t cbenttab = 2;
    const uint32_t nrestab = enttab + cbenttab + 2 + lfanew;
    const uint32_t cbnrestab = 1 + (uint32_t)nonRes.size() + 2 + 1;
    const uint32_t scalOff = (nrestab + cbnrestab + 0xF) >> 4, scalLen = (uint32_t)((fileLen + 0xF) >> 4);
    const uint32_t dirOff = scalOff + scalLen, dirLen = (uint32_t)((fontdir.size() + 0xF) >> 4);
    std::vector<uint8_t> f((size_t)(dirOff + dirLen) << 4, 0);
    if (f.size() < (size_t)lfanew + neSize + rsrcTabSize) return false;
    put16(f, 0, 0x5A4D); put32(f, 0x3C, lfanew);
    memcpy(f.data() + 0x40, "This is a TrueType resource file", 32);
    const size_t ne = lfanew;
    put16(f, ne + 0x00, 0x454E); f[ne + 2] = 5; f[ne + 3] = 1;
    put16(f, ne + 0x04, enttab); put16(f, ne + 0x06, cbenttab);
    put16(f, ne + 0x0C, 0x8000);          // NE_FFLAGS_LIBMODULE
    put16(f, ne + 0x20, cbnrestab);
    put16(f, ne + 0x22, neSize); put16(f, ne + 0x24, rsrctab); put16(f, ne + 0x26, restab);
    put16(f, ne + 0x28, imptab); put16(f, ne + 0x2A, imptab); put32(f, ne + 0x2C, nrestab);
    put16(f, ne + 0x32, 4); put16(f, ne + 0x34, 2); f[ne + 0x36] = 0x02; // NE_OSFLAGS_WINDOWS
    put16(f, ne + 0x3E, 0x300);
    size_t r = ne + rsrctab;
    put16(f, r, 4); r += 2;                                           // align
    put16(f, r, 0x8007); put16(f, r + 2, 1); r += 8;                  // fontdir type
    put16(f, r, dirOff); put16(f, r + 2, dirLen); put16(f, r + 4, 0x0C50); put16(f, r + 6, 0x2C); r += 12;
    put16(f, r, 0x80CC); put16(f, r + 2, 1); r += 8;                  // scalable type
    put16(f, r, scalOff); put16(f, r + 2, scalLen); put16(f, r + 4, 0x0C50); put16(f, r + 6, 0x8001); r += 12;
    r += 2;                                                           // end of resources
    f[r] = 7; memcpy(f.data() + r + 1, "FONTDIR", 7);
    size_t p = ne + restab;
    f[p] = (uint8_t)resLen; memcpy(f.data() + p + 1, lastPart.data(), resLen);
    p = ne + imptab;
    f[p] = (uint8_t)importLen; memcpy(f.data() + p + 1, lastPart.c_str(), importLen);
    p = nrestab;
    f[p] = (uint8_t)nonRes.size(); memcpy(f.data() + p + 1, nonRes.data(), nonRes.size());
    memcpy(f.data() + ((size_t)scalOff << 4), fontFile.c_str(), fileLen);
    memcpy(f.data() + ((size_t)dirOff << 4), fontdir.data(), fontdir.size());

    std::error_code ec;
    if (std::filesystem::exists(hostPath, ec)) { guest::set_last_error(80); return false; } // ERROR_FILE_EXISTS
    FILE* out = fopen(hostPath.c_str(), "wb");
    if (!out) { guest::set_last_error(5); return false; }
    const bool ok = fwrite(f.data(), 1, f.size(), out) == f.size();
    fclose(out);
    return ok;
}

bool CreateScalableFontResourceImpl(uint32_t hidden, const std::string& fot, const std::string* fontFile,
                                    const std::string* fontPath) {
    if (!fontFile) { guest::set_last_error(87); return false; }
    std::string path = *fontFile;
    if (fontPath && !fontPath->empty()) path = *fontPath + "\\" + *fontFile;
    // Wine NtGdiMakeFontDir: the file must be a TrueType font.
    std::vector<uint8_t> data = ReadHostFile(guest::host_path(path));
    std::lock_guard<std::recursive_mutex> lock(fe::g_lock);
    fe::Init();
    FT_Face ft = nullptr;
    if (data.empty() || !fe::g_ft || FT_New_Memory_Face(fe::g_ft, data.data(), (FT_Long)data.size(), 0, &ft)) {
        guest::set_last_error(87);
        return false;
    }
    const bool tt = FT_IS_SFNT(ft) && FT_IS_SCALABLE(ft);
    std::string family, face, style;
    if (tt) {
        family = WideToAnsi(fe::NameFromTable(ft, TT_NAME_ID_FONT_FAMILY));
        face = WideToAnsi(fe::NameFromTable(ft, TT_NAME_ID_FULL_NAME));
        style = WideToAnsi(fe::NameFromTable(ft, TT_NAME_ID_FONT_SUBFAMILY));
    }
    FT_Done_Face(ft);
    if (!tt) { guest::set_last_error(87); return false; }
    return WriteFot(guest::host_path(fot), *fontFile, hidden != 0, family, face, style);
}

std::string GuestA(const char* p) { return p ? guest::read_string(p) : std::string(); }
std::string GuestW(const wchar_t* p) { return p ? WideToAnsi(guest::read_wstring(p)) : std::string(); }

} // namespace

int AddFontResourceA(const char* f) { return AddFontResourceImpl(GuestA(f), 0); }
int AddFontResourceW(const wchar_t* f) { return AddFontResourceImpl(GuestW(f), 0); }
int AddFontResourceExA(const char* f, uint32_t flags, void* dv) { (void)dv; return AddFontResourceImpl(GuestA(f), flags); }
int AddFontResourceExW(const wchar_t* f, uint32_t flags, void* dv) { (void)dv; return AddFontResourceImpl(GuestW(f), flags); }
int RemoveFontResourceA(const char* f) { return RemoveFontResourceImpl(GuestA(f), 0) ? 1 : 0; }
int RemoveFontResourceW(const wchar_t* f) { return RemoveFontResourceImpl(GuestW(f), 0) ? 1 : 0; }
int RemoveFontResourceExA(const char* f, uint32_t flags, void* dv) { (void)dv; return RemoveFontResourceImpl(GuestA(f), flags) ? 1 : 0; }
int RemoveFontResourceExW(const wchar_t* f, uint32_t flags, void* dv) { (void)dv; return RemoveFontResourceImpl(GuestW(f), flags) ? 1 : 0; }

void* AddFontMemResourceEx(void* data, uint32_t size, void* dv, uint32_t* count) {
    (void)dv;
    if (!data || !size || !count) { guest::set_last_error(87); return nullptr; }
    const uint8_t* p = guest::ptr((uintptr_t)data);
    uint32_t n = 0;
    const uint32_t h = p ? fe::AddMemResource(p, size, &n) : 0;
    guest::wr32((uintptr_t)count, n);
    return (void*)(uintptr_t)h;
}

int RemoveFontMemResourceEx(void* handle) {
    return fe::RemoveMemResource((uint32_t)(uintptr_t)handle) ? 1 : 0;
}

int CreateScalableFontResourceA(uint32_t hidden, const char* fot, const char* file, const char* path) {
    std::string f = GuestA(file), d = GuestA(path);
    return CreateScalableFontResourceImpl(hidden, GuestA(fot), file ? &f : nullptr, path ? &d : nullptr) ? 1 : 0;
}

int CreateScalableFontResourceW(uint32_t hidden, const wchar_t* fot, const wchar_t* file, const wchar_t* path) {
    std::string f = GuestW(file), d = GuestW(path);
    return CreateScalableFontResourceImpl(hidden, GuestW(fot), file ? &f : nullptr, path ? &d : nullptr) ? 1 : 0;
}

// ------------------------------------------------------ TranslateCharsetInfo

// Charset <-> ANSI code page <-> font signature bit, Windows' table
// (gdi32:font test_TranslateCharsetInfo). TCI_SRCFONTSIG reads fsCsb[0]
// through the pointer and uses its lowest set bit.
int TranslateCharsetInfo(uint32_t* src, void* lpCs, uint32_t flags) {
    if (!lpCs) return 0;
    const uint32_t value = (uint32_t)(uintptr_t)src;
    const fe::Tci* hit = nullptr;
    switch (flags) {
    case 1: hit = fe::TciFromCharset(value); break;                                  // TCI_SRCCHARSET
    case 2: for (const fe::Tci& t : fe::kTci) if (t.acp == value) { hit = &t; break; } break; // TCI_SRCCODEPAGE
    case 3: {                                                                         // TCI_SRCFONTSIG
        const uint8_t* sig = src ? guest::ptr(value) : nullptr;
        if (!sig) return 0;
        const uint32_t csb0 = *(const uint32_t*)sig;
        if (!csb0) return 0;
        hit = fe::TciFromBit(csb0 & (~csb0 + 1));
        break;
    }
    default: return 0;
    }
    if (!hit) return 0;
    uint8_t* p = guest::ptr((uintptr_t)lpCs);
    if (!p) return 0;
    memset(p, 0, 32); // CHARSETINFO: ciCharset, ciACP, FONTSIGNATURE { fsUsb[4], fsCsb[2] }
    const uint32_t cs = hit->charset, acp = hit->acp;
    memcpy(p + 0, &cs, 4);
    memcpy(p + 4, &acp, 4);
    memcpy(p + 24, &hit->csb0, 4);
    return 1;
}

// ------------------------------------------------- DrawText / TabbedTextOut
// On the engine while it is enabled (s_trueTypeGdiText); same semantics as
// user32's DrawText (Wine dlls/user32/text.c): alignment, single-line vertical
// placement, word breaking, tabs, '&' prefixes, end ellipsis, DT_CALCRECT.

namespace {

constexpr uint32_t DT_CENTER_ = 0x1, DT_RIGHT_ = 0x2, DT_VCENTER_ = 0x4, DT_BOTTOM_ = 0x8, DT_WORDBREAK_ = 0x10,
                   DT_SINGLELINE_ = 0x20, DT_EXPANDTABS_ = 0x40, DT_TABSTOP_ = 0x80, DT_NOCLIP_ = 0x100,
                   DT_EXTERNALLEADING_ = 0x200, DT_CALCRECT_ = 0x400, DT_NOPREFIX_ = 0x800,
                   DT_END_ELLIPSIS_ = 0x8000, DT_HIDEPREFIX_ = 0x100000, DT_PREFIXONLY_ = 0x200000;

// Next tab field after `x`; negative stops right-align the following field.
int NextTab(int x, int origin, int nTabs, const std::vector<int>& tabs, int defWidth, int fieldWidth = 0) {
    const int64_t rel = (int64_t)x - origin;
    if (nTabs == 1 && !tabs.empty() && tabs[0] != 0) {
        const bool right = tabs[0] < 0;
        const int64_t step = right ? -(int64_t)tabs[0] : tabs[0];
        const int64_t end = rel + (right ? fieldWidth : 0);
        int64_t index = end / step;
        if (end < 0 && end % step) --index;
        return (int)(origin + (index + 1) * step - (right ? fieldWidth : 0));
    }
    for (int i = 0; i < nTabs && i < (int)tabs.size(); ++i) {
        const bool right = tabs[(size_t)i] < 0;
        const int64_t stop = right ? -(int64_t)tabs[(size_t)i] : tabs[(size_t)i];
        if (stop > rel + (right ? fieldWidth : 0))
            return (int)(origin + stop - (right ? fieldWidth : 0));
    }
    if (defWidth <= 0) defWidth = 1;
    int64_t index = rel / defWidth;
    if (rel < 0 && rel % defWidth) --index;
    return (int)(origin + (index + 1) * defWidth);
}

// Width of a line with tabs expanded (device).
int LineWidth(fe::Font& f, GdiContext& ctx, const std::wstring& line, int defTab) {
    int x = 0;
    size_t start = 0;
    for (size_t i = 0; i <= line.size(); ++i) {
        if (i == line.size() || line[i] == L'\t') {
            x += MeasureRun(f, ctx, line.substr(start, i - start));
            if (i < line.size()) x = NextTab(x, 0, 0, {}, defTab);
            start = i + 1;
        }
    }
    return x;
}

} // namespace

static int EngineDrawText(uint32_t dc, std::wstring text, void* lprc, uint32_t format, void* params) {
    auto dcIt = s_deviceContexts.find(dc);
    fe::Font* f = FontForDC(dc);
    uint8_t* rp = lprc ? guest::ptr((uintptr_t)lprc) : nullptr;
    if (dcIt == s_deviceContexts.end() || !f || !rp) return 0;
    GdiContext& ctx = dcIt->second;
    int32_t rc[4];
    memcpy(rc, rp, 16);
    const fe::TextMetric tm = fe::ScaledTM(*f);
    const LogUnits units(ctx);
    const int yDirection = ctx.mapMode != 1 && (int64_t)ctx.viewportExtY * ctx.windowExtY < 0 ? -1 : 1;
    const int lineH = yDirection * std::max(1, units.Y(tm.height + ((format & DT_EXTERNALLEADING_) ? tm.extLeading : 0)));
    const uintptr_t paramAddr = (uintptr_t)params;
    const int leftMargin = params ? (int32_t)guest::rd32(paramAddr + 8) : 0;
    const int rightMargin = params ? (int32_t)guest::rd32(paramAddr + 12) : 0;
    rc[0] += leftMargin;
    rc[2] -= rightMargin;
    int tabLength = 8;
    if (format & DT_TABSTOP_) {
        tabLength = params ? (int32_t)guest::rd32(paramAddr + 4) : (int)((format >> 8) & 0xFF);
        if (!tabLength) tabLength = 8;
        // DrawText encodes its tab length in the flag byte; DrawTextEx supplies
        // it independently, so its DT_CALCRECT and other flags must survive.
        if (!params) format &= ~0xFF00u;
    }
    const int defTab = tabLength * tm.aveWidth;
    const int rectW = rc[2] - rc[0];

    // Prefix processing: strip '&' (unless DT_NOPREFIX), remember the underlined char.
    struct Line { std::wstring s; int prefixAt = -1; size_t sourceEnd = 0; };
    auto stripPrefix = [&](const std::wstring& in, int& at, std::vector<size_t>& sourceEnds) {
        at = -1;
        if (format & DT_NOPREFIX_) {
            for (size_t i = 0; i < in.size(); ++i) sourceEnds.push_back(i + 1);
            return in;
        }
        std::wstring out;
        for (size_t i = 0; i < in.size(); ++i) {
            if (in[i] == L'&' && i + 1 < in.size()) {
                ++i;
                if (in[i] != L'&' && at < 0 && !(format & DT_HIDEPREFIX_)) at = (int)out.size();
            } else if (in[i] == L'&') {
                continue;
            }
            out += in[i];
            sourceEnds.push_back(i + 1);
        }
        return out;
    };

    // Split into lines (hard breaks unless DT_SINGLELINE), then word-wrap.
    std::vector<Line> lines;
    std::vector<std::wstring> hard;
    std::vector<size_t> hardStarts{0};
    if (format & DT_SINGLELINE_) {
        std::wstring one;
        for (wchar_t c : text) if (c != L'\r' && c != L'\n') one += c;
        hard.push_back(one);
    } else {
        std::wstring cur;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == L'\r' || text[i] == L'\n') {
                hard.push_back(cur);
                cur.clear();
                if (text[i] == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') ++i;
                hardStarts.push_back(i + 1);
            } else {
                cur += text[i];
            }
        }
        hard.push_back(cur);
    }
    auto width = [&](const std::wstring& s) {
        return units.X((format & DT_EXPANDTABS_) ? LineWidth(*f, ctx, s, defTab) : MeasureRun(*f, ctx, s));
    };
    for (size_t hi = 0; hi < hard.size(); ++hi) {
        const std::wstring& h = hard[hi];
        Line base;
        std::vector<size_t> sourceEnds;
        base.s = stripPrefix(h, base.prefixAt, sourceEnds);
        base.sourceEnd = hi + 1 < hardStarts.size() ? hardStarts[hi + 1] : text.size();
        if (!(format & DT_WORDBREAK_) || (format & DT_SINGLELINE_) || rectW <= 0) { lines.push_back(base); continue; }
        size_t pos = 0;
        const std::wstring& s = base.s;
        while (pos < s.size() || (pos == 0 && s.empty())) {
            if (s.empty()) { lines.push_back(base); break; }
            size_t end = pos, lastBreak = std::wstring::npos;
            while (end < s.size()) {
                if (width(s.substr(pos, end - pos + 1)) > rectW) break;
                if (s[end] == L' ' || s[end] == L'\t') lastBreak = end;
                ++end;
            }
            if (end < s.size()) {
                if (lastBreak != std::wstring::npos && lastBreak >= pos) end = lastBreak; // break at the last space
                else if (!(format & 0x2000 /* DT_EDITCONTROL */)) {
                    // Ordinary word wrapping keeps an oversized word intact.
                    while (end < s.size() && s[end] != L' ' && s[end] != L'\t') ++end;
                } else if (end == pos) end = pos + 1; // edit controls may split words
            }
            Line l;
            l.s = s.substr(pos, end - pos);
            if (base.prefixAt >= (int)pos && base.prefixAt < (int)end) l.prefixAt = base.prefixAt - (int)pos;
            pos = end;
            while (pos < s.size() && (s[pos] == L' ' || s[pos] == L'\t')) ++pos;
            l.sourceEnd = pos < s.size() ? hardStarts[hi] + (pos ? sourceEnds[pos - 1] : 0) : base.sourceEnd;
            lines.push_back(l);
        }
    }
    // End ellipsis: trim to fit with "...".
    if (format & DT_END_ELLIPSIS_)
        for (Line& l : lines)
            if (width(l.s) > rectW && rectW > 0) {
                while (!l.s.empty() && width(l.s + L"...") > rectW) l.s.pop_back();
                l.s += L"...";
            }

    int maxW = 0;
    for (const Line& l : lines) maxW = std::max(maxW, width(l.s));
    const int textH = lineH * (int)lines.size();
    int y = rc[1];
    if (format & DT_SINGLELINE_) {
        if (format & DT_VCENTER_) y = rc[1] + ((rc[3] - rc[1]) - lineH) / 2;
        else if (format & DT_BOTTOM_) y = rc[3] - lineH;
    }
    if (format & DT_CALCRECT_) {
        if (params) guest::wr32(paramAddr + 16, (uint32_t)text.size());
        const int w = maxW;
        if (format & DT_CENTER_) { const int c = (rc[0] + rc[2]) / 2; rc[0] = c - w / 2; rc[2] = rc[0] + w; }
        else if (format & DT_RIGHT_) rc[0] = rc[2] - w;
        else rc[2] = rc[0] + w;
        // An empty string measures one line but has an empty calculated
        // rectangle unless DT_SINGLELINE requests that line's full height.
        rc[3] = rc[1] + (text.empty() && !(format & DT_SINGLELINE_) ? 0 : textH);
        rc[0] -= leftMargin;
        rc[2] += rightMargin;
        memcpy(rp, rc, 16);
        if ((format & DT_SINGLELINE_) && (format & (DT_VCENTER_ | DT_BOTTOM_))) {
            const int height = y + lineH - rc[1];
            return height ? height : 1;
        }
        return textH;
    }

    const uint32_t savedAlign = ctx.textAlign;
    ctx.textAlign = 0; // DrawText positions each line itself (TA_LEFT | TA_TOP)
    const uint32_t opts = (format & DT_NOCLIP_) ? 0u : 0x0004u; // ETO_CLIPPED
    for (const Line& l : lines) {
        // DT_EDITCONTROL draws only complete lines inside the clipping rectangle.
        if ((format & 0x2000 /* DT_EDITCONTROL */) && !(format & DT_NOCLIP_) &&
            yDirection * ((int64_t)y + lineH - rc[3]) > 0) break;
        if (params) guest::wr32(paramAddr + 16, (uint32_t)l.sourceEnd);
        const int w = width(l.s);
        int x = rc[0];
        if (format & DT_CENTER_) x = rc[0] + (rectW - w) / 2;
        else if (format & DT_RIGHT_) x = rc[2] - w;
        if (!(format & DT_PREFIXONLY_)) {
            if (format & DT_EXPANDTABS_) {
                int cx = 0;
                size_t start = 0;
                for (size_t i = 0; i <= l.s.size(); ++i)
                    if (i == l.s.size() || l.s[i] == L'\t') {
                        const std::wstring seg = l.s.substr(start, i - start);
                        DrawRun(dc, x + cx, y, opts, rc, seg);
                        cx += units.X(MeasureRun(*f, ctx, seg));
                        if (i < l.s.size()) cx = NextTab(cx, 0, 0, {}, units.X(defTab));
                        start = i + 1;
                    }
            } else {
                DrawRun(dc, x, y, opts, rc, l.s);
            }
        }
        if (l.prefixAt >= 0 && l.prefixAt < (int)l.s.size()) {
            // Underscore under the prefixed character, in the text colour.
            const int ux = x + units.X(MeasureRun(*f, ctx, l.s.substr(0, (size_t)l.prefixAt)));
            const int uw = MeasureRun(*f, ctx, l.s.substr((size_t)l.prefixAt, 1));
            PixelTarget t;
            if (OpenPixelTarget(dc, t)) {
                int32_t dx0 = ux, dy0 = y + tm.ascent + 1;
                TransformLPtoDP(ctx, dx0, dy0);
                const uint32_t fg = ColorRefToPixel(ResolveDCColor(ctx.textColor, ctx) & 0xFFFFFF);
                for (int X = dx0; X < dx0 + uw; ++X)
                    if (X >= 0 && dy0 >= 0 && X < t.width && dy0 < t.height && BitBltPointVisible(ctx, X, dy0)) t.put(X, dy0, fg);
                t.finish();
            }
        }
        y += lineH;
    }
    ctx.textAlign = savedAlign;
    return (format & DT_SINGLELINE_) && (format & (DT_VCENTER_ | DT_BOTTOM_)) ? (y - rc[1]) : textH;
}

static std::wstring GuestText(const void* str, int count, bool wide) {
    std::wstring out;
    if (!str) return out;
    if (count < 0) {
        if (wide) out = guest::read_wstring((const wchar_t*)str);
        else for (unsigned char c : guest::read_string((const char*)str)) out += (wchar_t)AnsiToUnicode(c);
        return out;
    }
    for (uint32_t c : ReadCodes(str, (uint32_t)count, wide)) out += (wchar_t)c;
    return out;
}

// The engine draws into pixels: a DC's bitmap or surface, or a window's pixel layer.
static bool EngineCanDraw(uint32_t dc) {
    auto it = s_deviceContexts.find(dc);
    if (it == s_deviceContexts.end()) return false;
    const GdiContext& ctx = it->second;
    if (ctx.ddrawSurfaceAddr || ctx.selectedBitmap) return true;
    return ctx.targetWindow && User32::SurfaceExists(ctx.targetWindow, ctx.isWindowDC);
}

bool TtDrawText(void* hdc, const void* str, int count, void* lprc, uint32_t format, bool wide, int& result, void* params) {
    if (!s_trueTypeGdiText) return false;
    const uint32_t dc = (uint32_t)(uintptr_t)hdc;
    fe::Font* font = FontForDC(dc);
    if (!font) return false;
    if (params) guest::wr32((uintptr_t)params + 16, 0);
    // ANSI's NULL/-1 input is an empty string; Unicode NULL input is invalid.
    // Unicode's zero count returns a height for nonempty input without touching
    // the rectangle, while ANSI's zero count always returns zero.
    if ((!wide && count == 0) || (!str && (wide || count != -1))) {
        result = 0;
        return true;
    }
    if (wide && count == 0) {
        const uint8_t* first = str ? guest::ptr((uintptr_t)str) : nullptr;
        result = first ? fe::ScaledTM(*font).height : 0;
        return true;
    }
    if (!(format & DT_CALCRECT_) && !EngineCanDraw(dc)) return false;
    result = EngineDrawText(dc, GuestText(str, count, wide), lprc, format, params);
    return true;
}

// TabbedTextOut / GetTabbedTextExtent: (height << 16) | width.
static uint32_t EngineTabbed(uint32_t dc, int x, int y, const std::wstring& s, int nTabs, const int* tabsGuest,
                             int origin, bool draw) {
    auto dcIt = s_deviceContexts.find(dc);
    fe::Font* f = FontForDC(dc);
    if (dcIt == s_deviceContexts.end() || !f) return 0;
    GdiContext& ctx = dcIt->second;
    const fe::TextMetric tm = fe::ScaledTM(*f);
    std::vector<int> tabs;
    if (tabsGuest && nTabs > 0)
        for (int i = 0; i < nTabs; ++i) tabs.push_back((int)guest::rd32((uintptr_t)tabsGuest + i * 4));
    if (!tabsGuest) nTabs = 0;
    const int defTab = 8 * tm.aveWidth;
    int cx = 0;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i)
        if (i == s.size() || s[i] == L'\t') {
            const std::wstring seg = s.substr(start, i - start);
            const int width = MeasureRun(*f, ctx, seg);
            if (start) cx = NextTab(x + cx, origin, nTabs, tabs, defTab, width) - x;
            if (draw && !seg.empty()) DrawRun(dc, x + cx, y, 0, nullptr, seg);
            cx += width;
            start = i + 1;
        }
    return ((uint32_t)tm.height << 16) | ((uint32_t)cx & 0xFFFF);
}

bool TtTabbedText(void* hdc, int x, int y, const void* str, int count, int nTabs, const int* tabs,
                             int origin, bool wide, bool draw, uint32_t& result) {
    if (!s_trueTypeGdiText) return false;
    if (count == 0) { result = 0; return true; }
    const uint32_t dc = (uint32_t)(uintptr_t)hdc;
    if (!FontForDC(dc)) return false;
    if (draw && !EngineCanDraw(dc)) return false;
    const std::wstring text = GuestText(str, count, wide);
    result = text.empty() ? 0 : EngineTabbed(dc, x, y, text, nTabs, tabs, origin, draw);
    return true;
}

// ---- text for the Desktop's own control drawing -------------------------------

static fe::Font* DesktopFont(const LogFontW& lf) { return fe::Realize(lf, true); }

bool EngineTextSize(const LogFontW& lf, const std::string& ansi, int& w, int& lineHeight) {
    fe::Font* f = DesktopFont(lf);
    if (!f) return false;
    w = 0;
    for (unsigned char c : ansi) w += fe::GetGlyph(*f, GlyphFor(*f, AnsiToUnicode(c))).incX;
    lineHeight = fe::ScaledTM(*f).height;
    return true;
}

bool EngineRasterize(const LogFontW& lf, const std::string& ansi, std::vector<uint8_t>& coverage,
                                int& w, int& h) {
    fe::Font* f = DesktopFont(lf);
    if (!f) return false;
    const fe::TextMetric tm = fe::ScaledTM(*f);
    std::vector<uint32_t> glyphs;
    glyphs.reserve(ansi.size());
    w = 0;
    for (unsigned char c : ansi) {
        glyphs.push_back(GlyphFor(*f, AnsiToUnicode(c)));
        w += fe::GetGlyph(*f, glyphs.back()).incX;
    }
    h = tm.height;
    if (w <= 0 || h <= 0) { coverage.clear(); return true; }
    coverage.assign((size_t)w * h, 0);
    // HLE desktop controls are 32-bit alpha-blended (CoverageSurface); smooth
    // scalable faces unless the guest explicitly requested NONANTIALIASED_QUALITY.
    const bool aa = f->face->scalable && f->lf.quality != 3;
    int pen = 0;
    for (uint32_t gid : glyphs) {
        const fe::Glyph& g = fe::GetGlyph(*f, gid, !aa, aa);
        const std::vector<uint8_t>& cov = aa ? g.alpha : g.mono;
        const int gx = pen + g.originX, gy = tm.ascent - g.originY;
        if (!cov.empty())
            for (int yy = 0; yy < g.blackY; ++yy)
                for (int xx = 0; xx < g.blackX; ++xx) {
                    const int X = gx + xx, Y = gy + yy;
                    if (X < 0 || Y < 0 || X >= w || Y >= h) continue;
                    const uint8_t a = aa ? cov[(size_t)yy * g.blackX + xx]
                                         : (cov[(size_t)yy * g.blackX + xx] ? 255 : 0);
                    uint8_t& d = coverage[(size_t)Y * w + X];
                    d = std::max(d, a);
                }
        pen += g.incX;
    }
    return true;
}

} // namespace Gdi32
