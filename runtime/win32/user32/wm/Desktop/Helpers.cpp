// Description: Shared non-static helpers (s_font, SanitizeForTTF, BuildMouseKeyFlags), included first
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

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <cstdint>
#include <string>

// Shared font pointer (non-static, shared across Window.cpp and Render.cpp)
namespace User32 {
TTF_Font* s_font = nullptr;

} // namespace User32
#include "../Common/FontPath.h"
#include <unordered_map>

// The system face at the size of a GDI font height (LOGFONT lfHeight: < 0 is
// the character/em height, > 0 the cell height, ~1.17 em for DejaVu Sans).
// 0 means no font is known; use the default 14pt face. Exile's console uses a
// 12px MS Sans Serif; drawn at 14pt its lines ran past the panel's edge.
namespace User32 {
TTF_Font* FontForGdiHeight(int lfHeight) {
  if (lfHeight == 0 || !TTF_WasInit()) return s_font;
  int pt = lfHeight < 0 ? -lfHeight : (lfHeight * 6 + 3) / 7;
  if (pt < 6) pt = 6;
  if (pt > 72) pt = 72;
  static std::unordered_map<int, TTF_Font*> cache;
  auto it = cache.find(pt);
  if (it != cache.end()) return it->second ? it->second : s_font;
  TTF_Font* f = nullptr;
  const std::string& path = FindSystemFontPath();
  if (!path.empty()) f = TTF_OpenFont(path.c_str(), pt);
  cache[pt] = f;
  return f ? f : s_font;
}

// Forward declaration for button click handler defined in win32/user32/Dialog.cpp
extern "C" void Desktop_SendButtonClick(uint32_t parentHandle,
                                        uint32_t controlId,
                                        uint32_t buttonHandle);

static bool IsValidUtf8(const std::string& s) {
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        const unsigned char c = (unsigned char)s[i];
        int extra;
        if (c < 0x80) { ++i; continue; }
        if (c >= 0xC2 && c <= 0xDF) extra = 1;
        else if (c >= 0xE0 && c <= 0xEF) extra = 2;
        else if (c >= 0xF0 && c <= 0xF4) extra = 3;
        else return false;
        if (i + extra >= n) return false;
        for (int k = 1; k <= extra; ++k)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        i += extra + 1;
    }
    return true;
}

static void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) out += (char)cp;
    else if (cp < 0x800) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
    } else {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

// Guest window text is ANSI (code page 1252); host-built text is UTF-8.
// Text that is not valid UTF-8 is decoded as 1252, so "w\xE4hlen" draws as
// "wählen" instead of a replacement glyph.
std::string AnsiToUtf8ForTTF(const std::string& s) {
    bool ascii = true;
    for (unsigned char c : s) if (c >= 0x80) { ascii = false; break; }
    if (ascii || IsValidUtf8(s)) return s;
    static const uint16_t k1252[32] = {
        0x20AC,0x0081,0x201A,0x0192,0x201E,0x2026,0x2020,0x2021,
        0x02C6,0x2030,0x0160,0x2039,0x0152,0x008D,0x017D,0x008F,
        0x0090,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,
        0x02DC,0x2122,0x0161,0x203A,0x0153,0x009D,0x017E,0x0178,
    };
    std::string out;
    out.reserve(s.size() + s.size() / 4);
    for (unsigned char c : s) {
        if (c < 0x80) out += (char)c;
        else if (c < 0xA0) AppendUtf8(out, k1252[c - 0x80]);
        else AppendUtf8(out, c);
    }
    return out;
}

// SDL_ttf renders unsupported control characters (e.g. \t) as tofu squares.
// Expand tabs to spaces and strip other non-printable control chars before rendering.
std::string SanitizeForTTF(const std::string& s, int tabWidth) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : AnsiToUtf8ForTTF(s)) {
        if (c == '\t') {
            out.append(tabWidth, ' ');
        } else if (c == '\n' || c == '\r' || c >= 0x20) {
            out += (char)c;
        }
    }
    return out;
}

// Strip mnemonic prefixes (&X -> X, && -> &) from text for rendering
std::string StripMnemonics(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '&') {
            if (i + 1 < text.size() && text[i + 1] == '&') {
                result += '&';
                ++i;
            }
        } else {
            result += text[i];
        }
    }
    return result;
}

// ---- control text ----------------------------------------------------------
// HLE controls draw their caption with the font the program gave them
// (WM_SETFONT / the dialog font) through the GDI font engine, so text fits the
// control as laid out for that font. Without one they keep the desktop face.
// Text is ANSI (code page 1252), like VirtualWindow::title.

static bool ControlLogFont(const VirtualWindow& win, Gdi32::LogFontW& lf) {
  if (!win.font.Set()) return false;
  lf = Gdi32::LogFontW{};
  lf.height = win.font.height;
  lf.weight = win.font.weight;
  lf.italic = win.font.italic;
  lf.charSet = win.font.charSet;
  lf.quality = win.font.quality;
  lf.pitchAndFamily = win.font.pitchAndFamily;
  for (const char* p = win.font.face; *p; ++p) lf.faceName += (wchar_t)(unsigned char)*p;
  return true;
}

// Tabs to spaces, other control characters dropped (as SanitizeForTTF, in ANSI).
static std::string ControlTextLine(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c == '\t') out.append(4, ' ');
    else if (c >= 0x20) out += (char)c;
  }
  return out;
}

static SDL_Surface* CoverageSurface(const std::vector<uint8_t>& cov, int w, int h, SDL_Color color) {
  SDL_Surface* s = SDL_CreateSurface(std::max(1, w), std::max(1, h), SDL_PIXELFORMAT_ARGB8888);
  if (!s) return nullptr;
  SDL_SetSurfaceBlendMode(s, SDL_BLENDMODE_BLEND);
  const uint32_t rgb = ((uint32_t)color.r << 16) | ((uint32_t)color.g << 8) | color.b;
  for (int y = 0; y < s->h; ++y) {
    uint32_t* row = (uint32_t*)((uint8_t*)s->pixels + (size_t)y * s->pitch);
    for (int x = 0; x < s->w; ++x) {
      const uint8_t a = (x < w && y < h) ? cov[(size_t)y * w + x] : 0;
      row[x] = ((uint32_t)a << 24) | rgb;
    }
  }
  return s;
}

// Height of one line of the control's text.
int ControlLineSkip(const VirtualWindow& win) {
  Gdi32::LogFontW lf;
  int w = 0, h = 0;
  if (ControlLogFont(win, lf) && EngineTextSize(lf, "", w, h) && h > 0) return h;
  return s_font ? TTF_GetFontLineSkip(s_font) : 16;
}

void ControlTextSize(const VirtualWindow& win, const std::string& ansi, int* w, int* h) {
  Gdi32::LogFontW lf;
  int tw = 0, th = 0;
  if (!(ControlLogFont(win, lf) && EngineTextSize(lf, ControlTextLine(ansi), tw, th))) {
    tw = th = 0;
    if (s_font) TTF_GetStringSize(s_font, SanitizeForTTF(ansi).c_str(), 0, &tw, &th);
  }
  if (w) *w = tw;
  if (h) *h = th;
}

// One line of text (newlines dropped).
SDL_Surface* ControlRenderText(const VirtualWindow& win, const std::string& ansi, SDL_Color color) {
  Gdi32::LogFontW lf;
  if (ControlLogFont(win, lf)) {
    std::vector<uint8_t> cov;
    int w = 0, h = 0;
    if (EngineRasterize(lf, ControlTextLine(ansi), cov, w, h)) {
      if (w <= 0 || h <= 0) return nullptr;
      return CoverageSurface(cov, w, h, color);
    }
  }
  if (!s_font) return nullptr;
  const std::string utf8 = SanitizeForTTF(ansi);
  return utf8.empty() ? nullptr : TTF_RenderText_Blended(s_font, utf8.c_str(), 0, color);
}

// Word-wrapped at wrapWidth, breaking at newlines too.
SDL_Surface* ControlRenderTextWrapped(const VirtualWindow& win, const std::string& ansi, SDL_Color color, int wrapWidth) {
  Gdi32::LogFontW lf;
  int probeW = 0, lineH = 0;
  if (!(ControlLogFont(win, lf) && EngineTextSize(lf, "", probeW, lineH) && lineH > 0)) {
    if (!s_font) return nullptr;
    const std::string utf8 = SanitizeForTTF(ansi);
    return utf8.empty() ? nullptr : TTF_RenderText_Blended_Wrapped(s_font, utf8.c_str(), 0, color, (Uint32)std::max(1, wrapWidth));
  }
  auto width = [&](const std::string& s) { int w = 0, h = 0; EngineTextSize(lf, s, w, h); return w; };
  std::vector<std::string> lines;
  std::string text;
  for (char c : ansi) if (c != '\r') text += c;
  size_t start = 0;
  while (start <= text.size()) {
    size_t nl = text.find('\n', start);
    const std::string para = ControlTextLine(text.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
    // Greedy word wrap; a word wider than the line stays whole, as DT_WORDBREAK does.
    std::string line;
    size_t i = 0;
    while (i < para.size()) {
      size_t sp = para.find(' ', i);
      const std::string word = para.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
      const std::string candidate = line.empty() ? word : line + " " + word;
      if (!line.empty() && width(candidate) > wrapWidth) {
        lines.push_back(line);
        line = word;
      } else {
        line = candidate;
      }
      if (sp == std::string::npos) break;
      i = sp + 1;
    }
    lines.push_back(line);
    if (nl == std::string::npos) break;
    start = nl + 1;
  }
  int maxW = 0;
  std::vector<std::vector<uint8_t>> covs(lines.size());
  std::vector<int> widths(lines.size(), 0);
  for (size_t i = 0; i < lines.size(); ++i) {
    int w = 0, h = 0;
    if (EngineRasterize(lf, lines[i], covs[i], w, h) && h == lineH) widths[i] = w;
    else covs[i].clear();
    maxW = std::max(maxW, widths[i]);
  }
  if (maxW <= 0) return nullptr;
  std::vector<uint8_t> all((size_t)maxW * lineH * lines.size(), 0);
  for (size_t i = 0; i < lines.size(); ++i)
    for (int y = 0; y < lineH && widths[i] > 0; ++y)
      std::memcpy(all.data() + ((i * lineH + y) * (size_t)maxW), covs[i].data() + (size_t)y * widths[i], widths[i]);
  return CoverageSurface(all, maxW, lineH * (int)lines.size(), color);
}

uint32_t BuildMouseKeyFlags(Uint32 mouseState, SDL_Keymod mods) {
    uint32_t flags = 0;
    if (mouseState & SDL_BUTTON_MASK(SDL_BUTTON_LEFT)) flags |= 0x0001;
    if (mouseState & SDL_BUTTON_MASK(SDL_BUTTON_RIGHT)) flags |= 0x0002;
    if (mods & SDL_KMOD_SHIFT) flags |= 0x0004;
    if (mods & SDL_KMOD_CTRL) flags |= 0x0008;
    if (mouseState & SDL_BUTTON_MASK(SDL_BUTTON_MIDDLE)) flags |= 0x0010;
    return flags;
}

uint32_t BuildMouseKeyFlagsForButtonEvent(const SDL_Event& event) {
    Uint32 mouseState = SDL_GetMouseState(nullptr, nullptr);
    Uint32 buttonMask = 0;
    if (event.button.button == SDL_BUTTON_LEFT) buttonMask = SDL_BUTTON_MASK(SDL_BUTTON_LEFT);
    else if (event.button.button == SDL_BUTTON_RIGHT) buttonMask = SDL_BUTTON_MASK(SDL_BUTTON_RIGHT);
    else if (event.button.button == SDL_BUTTON_MIDDLE) buttonMask = SDL_BUTTON_MASK(SDL_BUTTON_MIDDLE);

    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) mouseState |= buttonMask;
    else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) mouseState &= ~buttonMask;

    return BuildMouseKeyFlags(mouseState, SDL_GetModState());
}

uint32_t BuildCurrentMouseKeyFlags() {
    return BuildMouseKeyFlags(SDL_GetMouseState(nullptr, nullptr), SDL_GetModState());
}
} // namespace User32
