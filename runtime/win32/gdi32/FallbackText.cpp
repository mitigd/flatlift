// Text for a window DC when the TrueType engine has no face to draw it with.
// Text is drawn directly into the window layer instead of as queued draw commands; flatlift draws it into the
// window's pixel layer with the 8x16 bitmap font. Lines break at '\n' ('\r'
// dropped), as the desktop's text commands did; a wrap width (DT_WORDBREAK
// without DT_SINGLELINE) also breaks lines at that many pixels.
#include "gdi32.hpp"
#include "internal.hpp"
#include "BitmapFont.h"

namespace Gdi32 {

namespace {

bool IsUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const uint8_t b = (uint8_t)s[i];
        size_t n = b < 0x80 ? 1 : (b >> 5) == 0x6 ? 2 : (b >> 4) == 0xE ? 3 : (b >> 3) == 0x1E ? 4 : 0;
        if (n == 0 || i + n > s.size()) return false;
        for (size_t k = 1; k < n; ++k)
            if (((uint8_t)s[i + k] & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}

// Character codes of the text: UTF-8 decoded when it is valid UTF-8, else the
// ANSI bytes. The font holds ASCII 32-126; anything else above that shows as '?'.
std::vector<uint8_t> GlyphCodes(const std::string& s) {
    std::vector<uint8_t> out;
    const bool utf8 = IsUtf8(s);
    for (size_t i = 0; i < s.size();) {
        const uint8_t b = (uint8_t)s[i];
        uint32_t cp = b;
        size_t n = 1;
        if (utf8 && b >= 0x80) {
            n = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : 2;
            cp = b & (0x7F >> n);
            for (size_t k = 1; k < n; ++k) cp = (cp << 6) | ((uint8_t)s[i + k] & 0x3F);
        }
        i += n;
        out.push_back(cp < 0x7F ? (uint8_t)cp : (uint8_t)'?');
    }
    return out;
}

} // namespace

void DrawFallbackText(const GdiContext& ctx, int x, int y, int wrapWidth, const std::string& text, uint32_t color) {
    if (!ctx.targetWindow || text.empty()) return;
    const int perLine = wrapWidth > 0 ? std::max(1, wrapWidth / 8) : INT32_MAX;
    std::vector<std::vector<uint8_t>> lines(1);
    for (uint8_t c : GlyphCodes(text)) {
        if (c == '\n') { lines.emplace_back(); continue; }
        if (c == '\r') continue;
        if ((int)lines.back().size() >= perLine) lines.emplace_back();
        lines.back().push_back(c);
    }
    size_t cols = 0;
    for (const auto& l : lines) cols = std::max(cols, l.size());
    if (cols == 0) return;
    const int w = (int)cols * 8, h = (int)lines.size() * 16;
    std::vector<uint8_t> mask((size_t)w * h, 0);
    for (size_t row = 0; row < lines.size(); ++row) {
        for (size_t col = 0; col < lines[row].size(); ++col) {
            const uint8_t* glyph = Font::g_font8x16[lines[row][col]];
            for (int gy = 0; gy < 16; ++gy)
                for (int gx = 0; gx < 8; ++gx)
                    if (glyph[gy] & (0x80 >> gx))
                        mask[(row * 16 + gy) * (size_t)w + col * 8 + gx] = 1;
        }
    }
    User32::SurfaceFillMask(ctx.targetWindow, mask.data(), x, y, w, h, color, ctx.isWindowDC);
}

} // namespace Gdi32
