/* GDI font engine (FreeType): faces, realized fonts and the operations the
 * text entry points (TrueTypeText.cpp) use. Implementation: FontEngine.cpp. */
#pragma once
#include "gdi32.hpp"
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
#include FT_TRUETYPE_IDS_H
#include FT_SFNT_NAMES_H
#include FT_WINFONTS_H
#include FT_OUTLINE_H
#include FT_SIZES_H
#include <map>
#include <memory>
#include <mutex>

namespace Gdi32::fe {

struct Face {
    std::string path;
    long index = 0;
    FT_Face ft = nullptr;
    bool scalable = false;           // TrueType outlines (else a .fon raster font)
    std::wstring family, style, full;
    int weight = 400;
    bool bold = false, italic = false;
    uint32_t csb0 = 0;               // FONTSIGNATURE fsCsb[0]
    uint32_t usb[4] = {};
    int rasterHeight = 0, rasterIL = 0; // raster: pixel height, internal leading
    bool notEnum = false;            // FR_NOT_ENUM / hidden .fot / memory fonts
    std::vector<std::wstring> familyAlts; // name ID 1 in other languages
};

struct Family {
    std::wstring name;
    std::vector<Face*> faces;
};

struct Tci { uint8_t charset; uint16_t acp; uint32_t csb0; };

struct Glyph {
    bool loaded = false;
    int originX = 0, originY = 0;   // ink box: left and top relative to pen/baseline (y up)
    int blackX = 1, blackY = 1;
    int incX = 0;                   // advance
    int abcA = 0, abcB = 1, abcC = 0;
    std::vector<uint8_t> alpha;     // blackX * blackY coverage (0..255), anti-aliased
    std::vector<uint8_t> mono;      // blackX * blackY 0/1, hinted for mono
    bool haveAlpha = false, haveMono = false;
};

struct TextMetric {
    int height, ascent, descent, intLeading, extLeading, aveWidth, maxWidth, weight, overhang;
    int aspectX, aspectY;
    uint32_t firstChar, lastChar, defaultChar, breakChar;
    uint8_t italic, underlined, struckOut, pitchAndFamily, charSet;
    uint32_t os2First = 0, os2Last = 0; // OS/2 usFirst/LastCharIndex (symbol fonts' TEXTMETRICA range)
};

struct Font {
    const Face* face = nullptr;
    LogFontW lf;
    std::wstring reportedName;
    uint8_t charset = 0;
    FT_Size size = nullptr;
    int ppem = 0;
    int yMax = 0, yMin = 0;         // VDMX
    int scaleY = 1;                 // raster integer scaling
    int aveWidth = 0;               // requested lfWidth
    double scaleX = 1.0;
    bool fakeBold = false, fakeItalic = false;
    TextMetric tm{};                // unscaled
    int ntmAvgWidth = 0;
    std::unordered_map<uint32_t, Glyph> glyphs;
};

struct CharsetSubst { const wchar_t* from; const wchar_t* to; uint8_t charset; };

constexpr size_t kTciCount = 17;
extern const Tci kTci[kTciCount];
extern std::recursive_mutex g_lock;
extern FT_Library g_ft;
extern std::vector<Family> g_families;

std::wstring Lower(std::wstring s);
bool SameName(const std::wstring& a, const std::wstring& b);
std::wstring NameFromTable(FT_Face f, FT_UShort id);
const Tci* TciFromCharset(uint32_t cs);
const Tci* TciFromBit(uint32_t bit);
std::string FontsDir();
void Init();
const wchar_t* Substitute(const std::wstring& name);
const CharsetSubst* CharsetSubstitute(const std::wstring& name);
bool FamilyHasName(const Family& f, const std::wstring& name);
void ComputeOutlineTM(Font& font);
void ComputeBitmapTM(Font& font);
Font* Realize(const LogFontW& lfIn, bool canUseBitmap);
void Activate(Font& f);
TextMetric ScaledTM(const Font& f);
uint32_t GlyphIndex(Font& f, uint32_t ch);
uint32_t DefaultGlyph(Font& f);
const Glyph& GetGlyph(Font& f, uint32_t gid, bool wantMono = false, bool wantAlpha = false);
long FontData(Font& f, uint32_t tableTag, uint32_t offset, uint8_t* buf, uint32_t size);
int AddResource(const std::string& hostPath, uint32_t flags);
bool RemoveResource(const std::string& hostPath, uint32_t flags);
uint32_t AddMemResource(const uint8_t* data, size_t size, uint32_t* count);
bool RemoveMemResource(uint32_t handle);

} // namespace Gdi32::fe
