// === GDI font engine (FreeType) ===
//
// Fonts come from FL_FONT_DIR, else Wine's /usr/share/wine/fonts: Wine's TrueType
// fonts and .fon raster fonts (plus Liberation, if present), registered under
// the Windows family names they stand in for (Arial, Times New Roman, Courier
// New). Matching, TEXTMETRIC and glyph metrics follow Wine's win32u
// (font.c/freetype.c), which in turn follow Windows.
//
// Coordinates: everything here is in device pixels; the callers apply the DC
// mapping. Glyphs are addressed by FreeType glyph index.
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
#include FT_TRUETYPE_IDS_H
#include FT_SFNT_NAMES_H
#include FT_WINFONTS_H
#include FT_OUTLINE_H
#include FT_BITMAP_H
#include FT_SIZES_H
#include FT_MODULE_H
#include FT_DRIVER_H

#include "FontEngine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace Gdi32 {

namespace fe {

// ------------------------------------------------------------------ registry



std::recursive_mutex g_lock;
FT_Library g_ft = nullptr;
bool g_inited = false;
std::vector<std::unique_ptr<Face>> g_faces;
std::vector<Family> g_families;

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

// Face names compare case-insensitively on their first LF_FACESIZE - 1
// characters, as a LOGFONT holds them (Wine facename_compare).
bool SameName(const std::wstring& a, const std::wstring& b) {
    return Lower(a.substr(0, 31)) == Lower(b.substr(0, 31));
}

// Bitmap-strike sources of the .fon files: not registered.
bool IsFonSource(const std::string& file) {
    static const char* kSkip[] = {"ms_sans_serif.ttf", "courier.ttf", "small_fonts.ttf", "small_fonts_jp.ttf",
                                  "system.ttf", "fixedsys.ttf", "fixedsys_jp.ttf"};
    for (const char* s : kSkip) if (file == s) return true;
    return false;
}

std::wstring NameFromTable(FT_Face f, FT_UShort id) {
    // Prefer Windows/Unicode English (0x409), then any Windows/Unicode, then Mac Roman.
    FT_UInt n = FT_Get_Sfnt_Name_Count(f);
    int best = -1, bestScore = 0;
    for (FT_UInt i = 0; i < n; ++i) {
        FT_SfntName nm;
        if (FT_Get_Sfnt_Name(f, i, &nm) || nm.name_id != id) continue;
        int score = 0;
        if (nm.platform_id == TT_PLATFORM_MICROSOFT && (nm.encoding_id == TT_MS_ID_UNICODE_CS || nm.encoding_id == TT_MS_ID_SYMBOL_CS))
            score = nm.language_id == 0x409 ? 3 : 2;
        else if (nm.platform_id == TT_PLATFORM_MACINTOSH && nm.encoding_id == TT_MAC_ID_ROMAN && nm.language_id == 0)
            score = 1;
        if (score > bestScore) { bestScore = score; best = (int)i; }
    }
    if (best < 0) return L"";
    FT_SfntName nm;
    FT_Get_Sfnt_Name(f, (FT_UInt)best, &nm);
    std::wstring out;
    if (nm.platform_id == TT_PLATFORM_MICROSOFT)
        for (FT_UInt i = 0; i + 1 < nm.string_len; i += 2) out += (wchar_t)((nm.string[i] << 8) | nm.string[i + 1]);
    else
        for (FT_UInt i = 0; i < nm.string_len; ++i) out += (wchar_t)nm.string[i];
    return out;
}

// Every Windows-platform family name (ID 1) other than `primary`.
std::vector<std::wstring> AltFamilyNames(FT_Face f, const std::wstring& primary) {
    std::vector<std::wstring> out;
    const FT_UInt n = FT_Get_Sfnt_Name_Count(f);
    for (FT_UInt i = 0; i < n; ++i) {
        FT_SfntName nm;
        if (FT_Get_Sfnt_Name(f, i, &nm) || nm.name_id != TT_NAME_ID_FONT_FAMILY || nm.platform_id != TT_PLATFORM_MICROSOFT) continue;
        std::wstring s;
        for (FT_UInt k = 0; k + 1 < nm.string_len; k += 2) s += (wchar_t)((nm.string[k] << 8) | nm.string[k + 1]);
        if (s.empty() || s == primary || std::find(out.begin(), out.end(), s) != out.end()) continue;
        out.push_back(s);
    }
    return out;
}

std::wstring Widen(const char* s) {
    std::wstring w;
    if (s) for (; *s; ++s) w += (wchar_t)(unsigned char)*s;
    return w;
}

// TCI table: charset <-> code page <-> fsCsb[0] bit.
const Tci kTci[kTciCount] = {
    {0, 1252, 0x00000001}, {238, 1250, 0x00000002}, {204, 1251, 0x00000004}, {161, 1253, 0x00000008},
    {162, 1254, 0x00000010}, {177, 1255, 0x00000020}, {178, 1256, 0x00000040}, {186, 1257, 0x00000080},
    {163, 1258, 0x00000100}, {222, 874, 0x00010000}, {128, 932, 0x00020000}, {134, 936, 0x00040000},
    {129, 949, 0x00080000}, {136, 950, 0x00100000}, {130, 1361, 0x00200000}, {254, 65001, 0x04000000},
    {2, 42, 0x80000000},
};
const Tci* TciFromCharset(uint32_t cs) { for (auto& t : kTci) if (t.charset == cs) return &t; return nullptr; }
const Tci* TciFromBit(uint32_t bit) { for (auto& t : kTci) if (t.csb0 == bit) return &t; return nullptr; }

std::string FontsDir() {
    if (const char* dir = getenv("FL_FONT_DIR"); dir && *dir) return dir;
    return "/usr/share/wine/fonts";
}

void AddFace(std::unique_ptr<Face> face) {
    Face* f = face.get();
    g_faces.push_back(std::move(face));
    // Within a family: regular, bold, italic, bold italic (load order within
    // a style), so the family's first face - what EnumFontFamilies reports for
    // it - is the regular one, whatever order the files were found in.
    auto styleRank = [](const Face* x) { return (x->bold || x->weight > 550 ? 1 : 0) + (x->italic ? 2 : 0); };
    for (auto& fam : g_families)
        if (SameName(fam.name, f->family)) {
            auto at = std::find_if(fam.faces.begin(), fam.faces.end(),
                                   [&](const Face* x) { return styleRank(x) > styleRank(f); });
            fam.faces.insert(at, f);
            return;
        }
    g_families.push_back({f->family, {f}});
}

// Registers every face in a file; returns how many.
int LoadFile(const std::string& path, const void* memData = nullptr, size_t memSize = 0,
             std::vector<Face*>* out = nullptr) {
    int added = 0;
    for (long index = 0;; ++index) {
        FT_Face ft = nullptr;
        FT_Error err = memData ? FT_New_Memory_Face(g_ft, (const FT_Byte*)memData, (FT_Long)memSize, index, &ft)
                               : FT_New_Face(g_ft, path.c_str(), index, &ft);
        if (err) break;
        auto face = std::make_unique<Face>();
        face->path = path;
        face->index = index;
        face->ft = ft;
        face->scalable = FT_IS_SCALABLE(ft) && FT_IS_SFNT(ft);
        face->italic = (ft->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
        face->bold = (ft->style_flags & FT_STYLE_FLAG_BOLD) != 0;
        if (face->scalable) {
            face->family = NameFromTable(ft, TT_NAME_ID_FONT_FAMILY);
            face->style = NameFromTable(ft, TT_NAME_ID_FONT_SUBFAMILY);
            face->full = NameFromTable(ft, TT_NAME_ID_FULL_NAME);
            if (face->family.empty()) face->family = Widen(ft->family_name);
            if (face->style.empty()) face->style = Widen(ft->style_name);
            if (TT_OS2* os2 = (TT_OS2*)FT_Get_Sfnt_Table(ft, FT_SFNT_OS2)) {
                face->weight = os2->usWeightClass ? os2->usWeightClass : 400;
                face->csb0 = (uint32_t)os2->ulCodePageRange1;
                face->usb[0] = (uint32_t)os2->ulUnicodeRange1; face->usb[1] = (uint32_t)os2->ulUnicodeRange2;
                face->usb[2] = (uint32_t)os2->ulUnicodeRange3; face->usb[3] = (uint32_t)os2->ulUnicodeRange4;
                if (os2->fsSelection & 1) face->italic = true;
                if (os2->fsSelection & 0x20) face->bold = true;
            } else {
                face->weight = face->bold ? 700 : 400;
            }
            if (!face->csb0) {
                // No code page bits: a symbol cmap means SYMBOL_CHARSET, else Latin 1.
                bool symbol = false;
                for (int i = 0; i < ft->num_charmaps; ++i)
                    if (ft->charmaps[i]->encoding == FT_ENCODING_MS_SYMBOL) symbol = true;
                face->csb0 = symbol ? 0x80000000u : 0x00000001u;
            }
            if (face->full.empty()) face->full = face->family + L" " + face->style;
            face->familyAlts = AltFamilyNames(ft, face->family);
        } else {
            FT_WinFNT_HeaderRec hdr;
            if (FT_Get_WinFNT_Header(ft, &hdr)) { FT_Done_Face(ft); continue; }
            // FreeType leaves an FNT face without a selected charmap, so every
            // FT_Get_Char_Index was 0; its one charmap maps the code page byte.
            if (!ft->charmap && ft->num_charmaps > 0) FT_Set_Charmap(ft, ft->charmaps[0]);
            face->family = Widen(ft->family_name);
            face->style = Widen(ft->style_name);
            face->full = face->family;
            face->weight = hdr.weight;
            face->italic = hdr.italic != 0;
            face->bold = hdr.weight > 400; // Wine get_ntm_flags: raster fonts above FW_NORMAL are NTM_BOLD
            face->rasterHeight = hdr.pixel_height;
            face->rasterIL = hdr.internal_leading;
            if (const Tci* t = TciFromCharset(hdr.charset)) face->csb0 = t->csb0;
            else if (hdr.charset == 255) face->csb0 = 0x40000000u; // OEM
        }
        if (out) out->push_back(face.get());
        AddFace(std::move(face));
        ++added;
        if (index + 1 >= ft->num_faces) break;
    }
    return added;
}

void Init() {
    if (g_inited) return;
    g_inited = true;
    if (FT_Init_FreeType(&g_ft)) { g_ft = nullptr; return; }
    // GDI uses the classic TrueType bytecode interpreter (v35), whose hinted
    // advance widths are what Windows reports.
    FT_UInt v35 = TT_INTERPRETER_VERSION_35;
    FT_Property_Set(g_ft, "truetype", "interpreter-version", &v35);

    const std::string dir = FontsDir();
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string ext = e.path().extension().string();
        for (auto& c : ext) c = (char)tolower((unsigned char)c);
        if (ext != ".ttf" && ext != ".otf" && ext != ".ttc" && ext != ".fon") continue;
        if (IsFonSource(e.path().filename().string())) continue;
        files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());
    for (auto& f : files) LoadFile(f.string());
}

// ---------------------------------------------------------------- substitutes

// Font substitutes, as Wine sets them up for an English locale: an English
// XP's FontSubstitutes restricted to fonts we have (MS Shell Dlg is Microsoft
// Sans Serif on XP; Tahoma here, as in Wine). A substitute's name is what
// GetTextFace and enumeration by that name report.
//
// Arial, Times New Roman and Courier New are deliberately not substitutes
// for Liberation (Wine's default too): the tests take "Arial is installed"
// to mean the real Arial and then check Arial's own names and metrics.
// Requests for them still land on Liberation through the fallbacks below
// (FallbackHint), reported under Liberation's names.
const wchar_t* Substitute(const std::wstring& name) {
    static const struct { const wchar_t* from; const wchar_t* to; } kSubst[] = {
        {L"MS Shell Dlg", L"Tahoma"},       {L"MS Shell Dlg 2", L"Tahoma"},
        {L"Microsoft Sans Serif", L"Tahoma"},
        {L"Helv", L"MS Sans Serif"},
    };
    for (auto& s : kSubst) if (SameName(name, s.from)) return s.to;
    return nullptr;
}

bool IsSubstituteName(const std::wstring& name) { return Substitute(name) != nullptr; }

// Charset-qualified substitutes, as an English XP's FontSubstitutes key lists
// them ("Arial CE,238" = "Arial,238"): the name stands for the family only
// when the requested charset is that charset. Enumerating the name lists the
// family in that charset.
const CharsetSubst* CharsetSubstitute(const std::wstring& name) {
    static const CharsetSubst kSubst[] = {
        {L"Arial Baltic", L"Arial", 186},           {L"Arial CE", L"Arial", 238},
        {L"Arial CYR", L"Arial", 204},              {L"Arial Greek", L"Arial", 161},
        {L"Arial TUR", L"Arial", 162},              {L"Courier New Baltic", L"Courier New", 186},
        {L"Courier New CE", L"Courier New", 238},   {L"Courier New CYR", L"Courier New", 204},
        {L"Courier New Greek", L"Courier New", 161}, {L"Courier New TUR", L"Courier New", 162},
        {L"Times New Roman Baltic", L"Times New Roman", 186}, {L"Times New Roman CE", L"Times New Roman", 238},
        {L"Times New Roman CYR", L"Times New Roman", 204},    {L"Times New Roman Greek", L"Times New Roman", 161},
        {L"Times New Roman TUR", L"Times New Roman", 162},
    };
    for (auto& s : kSubst) if (SameName(name, s.from)) return &s;
    return nullptr;
}

// A family by its name, or by one of its faces' names in another language.
bool FamilyHasName(const Family& f, const std::wstring& name) {
    if (SameName(f.name, name)) return true;
    for (const Face* face : f.faces)
        for (const std::wstring& alt : face->familyAlts) if (SameName(alt, name)) return true;
    return false;
}

Family* FindFamily(const std::wstring& name) {
    for (auto& f : g_families) if (SameName(f.name, name)) return &f;
    for (auto& f : g_families) if (FamilyHasName(f, name)) return &f;
    return nullptr;
}

// ------------------------------------------------------------------ matching

bool CanSelect(const Face* f, uint32_t csb0, bool canUseBitmap) {
    if (!f->scalable && !canUseBitmap) return false;
    if (!csb0) return true;
    return (csb0 & f->csb0) != 0;
}

const Face* BestInFamily(const Family& fam, const LogFontW& lf, uint32_t csb0, bool canUseBitmap) {
    const Face *best = nullptr, *bestBitmap = nullptr;
    unsigned bestScore = 4;
    int bestDiff = 0;
    const int it = lf.italic ? 1 : 0, bd = lf.weight > 550 ? 1 : 0;
    for (const Face* f : fam.faces) {
        const unsigned score = (unsigned)((f->italic ? 1 : 0) ^ it) + (unsigned)((f->bold ? 1 : 0) ^ bd); // NTM_ITALIC / NTM_BOLD
        if (!CanSelect(f, csb0, canUseBitmap)) continue;
        if (score > bestScore) continue;
        bestScore = score;
        best = f;
        if (best->scalable && bestScore == 0) break;
        if (!best->scalable) {
            const int diff = lf.height > 0 ? lf.height - best->rasterHeight
                                           : -lf.height - (best->rasterHeight - best->rasterIL);
            if (!bestBitmap || (bestDiff > 0 && diff >= 0 && diff < bestDiff) || (bestDiff < 0 && diff > bestDiff)) {
                bestDiff = diff;
                bestBitmap = best;
                if (bestScore == 0 && bestDiff == 0) break;
            }
        }
    }
    if (!best) return nullptr;
    return best->scalable ? best : bestBitmap;
}

// For a face name we don't have: which default family it most resembles
// (FF_ROMAN / FF_MODERN / 0), so e.g. "Times New Roman" with no pitch/family
// hint still gets a serif face. Only picks the fallback; nothing reports it.
int FallbackHint(const std::wstring& name) {
    const std::wstring n = Lower(name);
    static const wchar_t* kSerifish[] = {L"times", L"roman", L"georgia", L"garamond", L"palatino", L"book antiqua",
                                         L"century", L"bookman", L"serif"};
    static const wchar_t* kFixedish[] = {L"courier", L"lucida console", L"consolas", L"mono", L"terminal", L"fixedsys"};
    if (n.find(L"sans") != std::wstring::npos) return 0;
    for (const wchar_t* k : kFixedish) if (n.find(k) != std::wstring::npos) return 0x30;
    for (const wchar_t* k : kSerifish) if (n.find(k) != std::wstring::npos) return 0x10;
    return 0;
}

const Face* FindAnyFace(const LogFontW& lf, uint32_t csb0, bool canUseBitmap) {
    static const wchar_t* kFixed[] = {L"Courier New", L"Liberation Mono"};
    static const wchar_t* kSerif[] = {L"Times New Roman", L"Liberation Serif"};
    static const wchar_t* kSans[] = {L"Arial", L"Liberation Sans"};
    const wchar_t* const* list = kSans;
    int family = lf.pitchAndFamily & 0xF0;
    if (!family && !(lf.pitchAndFamily & 1) && !lf.faceName.empty()) family = FallbackHint(lf.faceName);
    if ((lf.pitchAndFamily & 1) || family == 0x30) list = kFixed;        // FIXED_PITCH / FF_MODERN
    else if (family == 0x10) list = kSerif;                              // FF_ROMAN
    for (int i = 0; i < 2; ++i)
        if (Family* fam = FindFamily(list[i]))
            if (const Face* f = BestInFamily(*fam, lf, csb0, false)) return f;
    for (auto& fam : g_families)
        if (const Face* f = BestInFamily(fam, lf, csb0, false)) return f;
    if (!canUseBitmap) return nullptr;
    for (auto& fam : g_families)
        if (const Face* f = BestInFamily(fam, lf, csb0, true)) return f;
    return nullptr;
}

struct Match {
    const Face* face = nullptr;
    bool useLfName = false;  // GetTextFace reports the requested (substituted) name
    uint8_t charset = 0;
};

Match MatchFace(LogFontW lf, bool canUseBitmap) {
    Match m;
    if (SameName(lf.faceName, L"Symbol")) lf.charSet = 2; // Windows forces SYMBOL_CHARSET for "Symbol"
    const Tci* req = TciFromCharset(lf.charSet);
    uint32_t csb0 = req ? req->csb0 : 0;
    if (const CharsetSubst* cs = lf.faceName.empty() ? nullptr : CharsetSubstitute(lf.faceName)) {
        if (lf.charSet == cs->charset)
            if (Family* fam = FindFamily(cs->to))
                if ((m.face = BestInFamily(*fam, lf, csb0, canUseBitmap))) { m.useLfName = true; goto found; }
        // Another charset: the name is unknown, and only the weight, pitch
        // and family choose the fallback (no guess from the name).
        if (lf.weight == 0) m.useLfName = true;
        lf.faceName.clear();
    }
    if (!lf.faceName.empty()) {
        const wchar_t* subst = Substitute(lf.faceName);
        if (Family* fam = FindFamily(lf.faceName))
            if ((m.face = BestInFamily(*fam, lf, csb0, canUseBitmap))) goto found;
        if (subst)
            if (Family* fam = FindFamily(subst))
                if ((m.face = BestInFamily(*fam, lf, csb0, canUseBitmap))) { m.useLfName = true; goto found; }
        for (auto& fam : g_families)
            for (const Face* f : fam.faces)
                if (SameName(f->full, lf.faceName) && CanSelect(f, csb0, canUseBitmap)) { m.face = f; goto found; }
    }
    // A name no family, face or substitute answers to: with FW_DONTCARE, XP
    // reports the requested name from GetTextFace for the fallback it picks.
    // A known name whose family lacks the charset reports the face picked.
    if (!lf.faceName.empty() && lf.weight == 0) {
        bool known = FindFamily(lf.faceName) || Substitute(lf.faceName);
        for (auto& fam : g_families)
            for (const Face* f : fam.faces)
                if (!known && SameName(f->full, lf.faceName)) known = true;
        if (!known) m.useLfName = true;
    }
    if (!csb0) csb0 = 0x00000001u; // DEFAULT_CHARSET: the ANSI code page's charset (1252 -> ANSI)
    if (!(m.face = FindAnyFace(lf, csb0, canUseBitmap)))
        m.face = FindAnyFace(lf, 0, canUseBitmap);
    if (!m.face) return m;
found:
    // Charset: the requested one if the face has it, else the ANSI code
    // page's, else the face's first.
    if (req && (req->csb0 & m.face->csb0)) m.charset = req->charset;
    else if (m.face->csb0 & 1u) m.charset = 0;
    else {
        m.charset = 1; // DEFAULT_CHARSET
        for (int i = 0; i < 32; ++i)
            if (m.face->csb0 & (1u << i))
                if (const Tci* t = TciFromBit(1u << i)) { m.charset = t->charset; break; }
        if (m.face->csb0 == 0x40000000u) m.charset = 255;
    }
    return m;
}

// -------------------------------------------------------------- realized font




std::map<std::wstring, std::unique_ptr<Font>> g_cache;

std::wstring CacheKey(const LogFontW& lf, bool canUseBitmap) {
    wchar_t buf[160];
    // Quality is part of the key: two fonts differing only in lfQuality must
    // not share a realization, or one's anti-aliasing choice leaks into the other.
    swprintf(buf, 160, L"%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|", lf.height, lf.width, lf.weight, lf.italic, lf.underline,
             lf.strikeOut, lf.charSet, lf.outPrecision, lf.pitchAndFamily, lf.escapement, lf.quality, canUseBitmap ? 1 : 0);
    return std::wstring(buf) + Lower(lf.faceName);
}

void Activate(Font& f) { if (f.size) FT_Activate_Size(f.size); }

// VDMX lookup (Wine load_VDMX): ppem and yMax/yMin for a height, or 0.
int LoadVDMX(Font& font, int height) {
    FT_Face ft = font.face->ft;
    FT_ULong len = 0;
    if (FT_Load_Sfnt_Table(ft, FT_MAKE_TAG('V', 'D', 'M', 'X'), 0, nullptr, &len) || len < 6) return 0;
    std::vector<uint8_t> t(len);
    if (FT_Load_Sfnt_Table(ft, FT_MAKE_TAG('V', 'D', 'M', 'X'), 0, t.data(), &len)) return 0;
    auto be16 = [&](size_t o) -> int { return o + 2 <= t.size() ? (t[o] << 8) | t[o + 1] : 0; };
    const int numRatios = be16(4);
    size_t groupOff = (size_t)-1;
    for (int i = 0; i < numRatios; ++i) {
        size_t o = 6 + (size_t)i * 4;
        if (o + 4 > t.size()) break;
        const uint8_t cs = t[o], xr = t[o + 1], ys = t[o + 2], ye = t[o + 3];
        if (!cs) continue;
        if ((xr == 0 && ys == 0 && ye == 0) || (xr == 1 && ys <= 1 && ye >= 1)) {
            groupOff = (size_t)be16(6 + (size_t)numRatios * 4 + (size_t)i * 2);
            break;
        }
    }
    if (groupOff == (size_t)-1 || groupOff + 4 > t.size()) return 0;
    const int recs = be16(groupOff);
    const int startsz = t[groupOff + 2], endsz = t[groupOff + 3];
    auto rec = [&](int i, int& pel, int& ymax, int& ymin) {
        size_t o = groupOff + 4 + (size_t)i * 6;
        pel = be16(o); ymax = (int16_t)be16(o + 2); ymin = (int16_t)be16(o + 4);
    };
    int ppem = 0;
    if (height > 0) {
        for (int i = 0; i < recs; ++i) {
            int pel, ymax, ymin;
            rec(i, pel, ymax, ymin);
            ppem = pel;
            if (ymax - ymin == height) { font.yMax = ymax; font.yMin = ymin; return ppem; }
            if (ymax - ymin > height) {
                if (--i < 0) return 0;
                rec(i, pel, ymax, ymin);
                font.yMax = ymax; font.yMin = ymin;
                return pel;
            }
        }
        return 0;
    }
    ppem = -height;
    if (ppem < startsz || ppem > endsz) return 0;
    for (int i = 0; i < recs; ++i) {
        int pel, ymax, ymin;
        rec(i, pel, ymax, ymin);
        if (pel > ppem) return 0;
        if (pel == ppem) { font.yMax = ymax; font.yMin = ymin; return ppem; }
    }
    return 0;
}

int CalcPpemForHeight(FT_Face ft, int height) {
    TT_OS2* os2 = (TT_OS2*)FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
    TT_HoriHeader* hhea = (TT_HoriHeader*)FT_Get_Sfnt_Table(ft, FT_SFNT_HHEA);
    if (height == 0) height = 16;
    if (height > 0) {
        const int winDescent = os2 ? std::abs((int16_t)os2->usWinDescent) : 0;
        int units = os2 ? os2->usWinAscent + winDescent : 0;
        if (!units && hhea) units = hhea->Ascender - hhea->Descender;
        if (!units) units = ft->units_per_EM;
        int ppem = (int)FT_MulDiv(ft->units_per_EM, height, units);
        if (ppem > 1 && FT_MulDiv(units, ppem, ft->units_per_EM) > height) --ppem;
        return ppem > 0xFFFF ? 1 : ppem;
    }
    return height >= -0xFFFF ? -height : 1;
}

bool HasSymbolCmap(FT_Face ft) {
    for (int i = 0; i < ft->num_charmaps; ++i)
        if (ft->charmaps[i]->encoding == FT_ENCODING_MS_SYMBOL) return true;
    return false;
}

void ComputeOutlineTM(Font& font) {
    FT_Face ft = font.face->ft;
    TT_OS2* os2 = (TT_OS2*)FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
    TT_HoriHeader* hhea = (TT_HoriHeader*)FT_Get_Sfnt_Table(ft, FT_SFNT_HHEA);
    TT_Postscript* post = (TT_Postscript*)FT_Get_Sfnt_Table(ft, FT_SFNT_POST);
    (void)post;
    const FT_Fixed emScale = FT_MulDiv(font.ppem, 1 << 16, ft->units_per_EM);
    auto S = [&](FT_Long v) { return (int)FT_MulFix(v, emScale); };
    int ascent, descent;
    const int winDescent = os2 ? std::abs((int16_t)os2->usWinDescent) : 0;
    if (!os2 || os2->usWinAscent + winDescent == 0) { ascent = hhea ? hhea->Ascender : 0; descent = hhea ? -hhea->Descender : 0; }
    else { ascent = os2->usWinAscent; descent = winDescent; }
    font.ntmAvgWidth = os2 ? os2->xAvgCharWidth : 0;
    TextMetric& tm = font.tm;
    if (font.yMax) {
        tm.ascent = font.yMax;
        tm.descent = -font.yMin;
        tm.intLeading = (tm.ascent + tm.descent) - (int)(font.size ? font.size->metrics.y_ppem : font.ppem);
    } else {
        tm.ascent = S(ascent);
        tm.descent = S(descent);
        tm.intLeading = S(ascent + descent - ft->units_per_EM);
    }
    tm.height = tm.ascent + tm.descent;
    const int lineGap = hhea ? hhea->Line_Gap : 0;
    const int hAsc = hhea ? hhea->Ascender : 0, hDesc = hhea ? hhea->Descender : 0;
    tm.extLeading = std::max(0, S(lineGap - ((ascent + descent) - (hAsc - hDesc))));
    tm.aveWidth = os2 ? S(os2->xAvgCharWidth) : 0;
    if (!tm.aveWidth) tm.aveWidth = 1;
    tm.maxWidth = S(ft->bbox.xMax - ft->bbox.xMin);
    tm.weight = font.fakeBold ? 700 : (os2 ? os2->usWeightClass : 400);
    tm.overhang = 0;
    tm.aspectX = tm.aspectY = 96;
    if (os2) { tm.os2First = os2->usFirstCharIndex; tm.os2Last = os2->usLastCharIndex; }
    if (HasSymbolCmap(ft) || (os2 && os2->usFirstCharIndex >= 0xF000 && os2->usFirstCharIndex < 0xF100)) {
        tm.firstChar = 0; tm.lastChar = 0xF0FF; tm.breakChar = 0x20; tm.defaultChar = 0x1F;
    } else {
        const uint32_t first = os2 ? os2->usFirstCharIndex : 0x20, last = os2 ? os2->usLastCharIndex : 0xFFFF;
        tm.firstChar = first; tm.lastChar = last;
        if (first <= 1) tm.breakChar = first + 2;
        else if (first > 0xFF) tm.breakChar = 0x20;
        else tm.breakChar = first;
        tm.defaultChar = tm.breakChar - 1;
    }
    tm.italic = (font.fakeItalic || font.face->italic) ? 255 : 0;
    tm.underlined = font.lf.underline ? 255 : 0;
    tm.struckOut = font.lf.strikeOut ? 255 : 0;
    // TMPF_FIXED_PITCH set means *variable* pitch.
    const bool monoPanose = os2 && os2->version != 0xFFFF && os2->panose[3] == 9; // PAN_PROP_MONOSPACED
    uint8_t pf = (!FT_IS_FIXED_WIDTH(ft) && (!os2 || os2->version == 0xFFFF || !monoPanose)) ? 1 : 0;
    const int famType = os2 ? os2->panose[0] : 0, serif = os2 ? os2->panose[1] : 0;
    if (famType == 3) pf |= 0x40;          // PAN_FAMILY_SCRIPT -> FF_SCRIPT
    else if (famType == 4) pf |= 0x50;     // PAN_FAMILY_DECORATIVE -> FF_DECORATIVE
    else if (pf == 0 || monoPanose) pf = 0x30; // FF_MODERN
    else if (serif >= 2 && serif <= 10) pf |= 0x10;  // FF_ROMAN
    else if (serif >= 11 && serif <= 15) pf |= 0x20; // FF_SWISS
    pf |= 0x02 | 0x04;                     // TMPF_VECTOR | TMPF_TRUETYPE
    tm.pitchAndFamily = pf;
    tm.charSet = font.charset;
}

void ComputeBitmapTM(Font& font) {
    FT_WinFNT_HeaderRec h;
    TextMetric& tm = font.tm;
    if (FT_Get_WinFNT_Header(font.face->ft, &h)) return;
    tm.height = h.pixel_height;
    tm.ascent = h.ascent;
    tm.descent = tm.height - tm.ascent;
    tm.intLeading = h.internal_leading;
    tm.extLeading = h.external_leading;
    tm.aveWidth = h.avg_width;
    tm.maxWidth = h.max_width;
    tm.weight = font.fakeBold ? 700 : h.weight;
    tm.overhang = 0;
    tm.aspectX = h.horizontal_resolution;
    tm.aspectY = h.vertical_resolution;
    tm.firstChar = h.first_char;
    tm.lastChar = h.last_char;
    tm.defaultChar = h.default_char + h.first_char;
    tm.breakChar = h.break_char + h.first_char;
    tm.italic = h.italic;
    tm.underlined = font.lf.underline ? 255 : 0;
    tm.struckOut = font.lf.strikeOut ? 255 : 0;
    tm.pitchAndFamily = h.pitch_and_family;
    tm.charSet = h.charset;
}

Font* Realize(const LogFontW& lfIn, bool canUseBitmap) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Init();
    if (!g_ft) return nullptr;
    LogFontW lf = lfIn;
    if (lf.outPrecision == 7) canUseBitmap = false; // OUT_TT_ONLY_PRECIS
    const std::wstring key = CacheKey(lf, canUseBitmap);
    auto it = g_cache.find(key);
    if (it != g_cache.end()) return it->second.get();

    Match m = MatchFace(lf, canUseBitmap);
    if (!m.face) return nullptr;
    auto font = std::make_unique<Font>();
    Font& f = *font;
    f.face = m.face;
    f.lf = lf;
    f.charset = m.charset;
    f.reportedName = m.useLfName ? lf.faceName : m.face->family;
    f.fakeBold = lf.weight > 550 && !m.face->bold && m.face->weight < 550; // Wine create_gdi_font
    f.fakeItalic = lf.italic && !m.face->italic;
    f.aveWidth = lf.height ? std::abs(lf.width) : 0;

    if (m.face->scalable) {
        if (FT_New_Size(m.face->ft, &f.size)) return nullptr;
        FT_Activate_Size(f.size);
        f.ppem = LoadVDMX(f, lf.height);
        if (!f.ppem) { f.yMax = f.yMin = 0; f.ppem = CalcPpemForHeight(m.face->ft, lf.height); }
        FT_Set_Pixel_Sizes(m.face->ft, 0, (FT_UInt)f.ppem);
        FT_Select_Charmap(m.face->ft, HasSymbolCmap(m.face->ft) ? FT_ENCODING_MS_SYMBOL : FT_ENCODING_UNICODE);
        ComputeOutlineTM(f);
    } else {
        // Windows scales raster fonts by integer factors (Wine select_font).
        const int fh = m.face->rasterHeight;
        int height = lf.height;
        if (height != 0) {
            const int diff = height > 0 ? height - fh : -height - (fh - m.face->rasterIL);
            height = diff;
        }
        height += fh;
        int scale = fh ? (height + fh - 1) / fh : 1;
        const int scaled = scale * fh;
        if (scale > 2 && scaled - height > fh / 4) scale--;
        else if (scale == 2 && scaled - height > (fh / 4 - 1)) scale--;
        f.scaleY = std::max(1, scale);
        if (FT_New_Size(m.face->ft, &f.size)) return nullptr;
        FT_Activate_Size(f.size);
        if (m.face->ft->num_fixed_sizes > 0) FT_Select_Size(m.face->ft, 0);
        f.ppem = fh;
        ComputeBitmapTM(f);
    }
    if (f.aveWidth && f.tm.aveWidth && (f.aveWidth + f.tm.height - 1) / std::max(1, f.tm.height) > 100) f.aveWidth = 0;
    f.scaleX = f.aveWidth ? (double)f.aveWidth / f.tm.aveWidth : (double)f.scaleY;
    Font* raw = font.get();
    g_cache[key] = std::move(font);
    return raw;
}

int Round(double v) { return (int)std::floor(v + 0.5); }

// TEXTMETRIC after raster scaling and lfWidth scaling (Wine scale_font_metrics).
TextMetric ScaledTM(const Font& f) {
    TextMetric tm = f.tm;
    const double sx = f.scaleX, sy = f.scaleY;
    tm.height = Round(tm.height * sy); tm.ascent = Round(tm.ascent * sy); tm.descent = Round(tm.descent * sy);
    tm.intLeading = Round(tm.intLeading * sy); tm.extLeading = Round(tm.extLeading * sy);
    tm.overhang = Round(tm.overhang * sx);
    if (f.fakeBold) {
        if (!f.face->scalable) tm.overhang++;
        tm.aveWidth++;
        tm.maxWidth++;
    }
    tm.aveWidth = Round(tm.aveWidth * sx);
    tm.maxWidth = Round(tm.maxWidth * sx);
    return tm;
}

// Character -> glyph index; 0 when the font has no glyph for it.
uint32_t GlyphIndex(Font& f, uint32_t ch) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    FT_Face ft = f.face->ft;
    Activate(f);
    if (!f.face->scalable) {
        // FNT fonts are indexed by their 8-bit code page.
        if (ch > 0xFF) return 0;
        return FT_Get_Char_Index(ft, ch);
    }
    if (ft->charmap && ft->charmap->encoding == FT_ENCODING_MS_SYMBOL) {
        uint32_t g = FT_Get_Char_Index(ft, ch < 0x100 ? ch + 0xF000 : ch);
        if (!g && ch < 0x100) g = FT_Get_Char_Index(ft, ch);
        return g;
    }
    return FT_Get_Char_Index(ft, ch);
}

// The glyph used for missing characters (TrueType: .notdef = 0; raster:
// the default char).
uint32_t DefaultGlyph(Font& f) {
    if (f.face->scalable) return 0;
    return FT_Get_Char_Index(f.face->ft, f.tm.defaultChar);
}

const Glyph& GetGlyph(Font& f, uint32_t gid, bool wantMono, bool wantAlpha) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Glyph& g = f.glyphs[gid];
    if (g.loaded && (!wantMono || g.haveMono) && (!wantAlpha || g.haveAlpha)) return g;
    FT_Face ft = f.face->ft;
    Activate(f);

    auto load = [&](FT_Int32 flags) -> bool {
        FT_Error err = FT_Load_Glyph(ft, gid, flags | FT_LOAD_IGNORE_GLOBAL_ADVANCE_WIDTH);
        if (err && !(flags & FT_LOAD_NO_HINTING))
            err = FT_Load_Glyph(ft, gid, flags | FT_LOAD_NO_HINTING | FT_LOAD_IGNORE_GLOBAL_ADVANCE_WIDTH);
        return !err;
    };

    if (!g.loaded) {
        if (!load(f.face->scalable ? FT_LOAD_NO_BITMAP : FT_LOAD_DEFAULT)) { g.loaded = true; return g; }
        FT_Glyph_Metrics m = ft->glyph->metrics;
        if (f.fakeBold && f.face->scalable && ft->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
            FT_Outline_Embolden(&ft->glyph->outline, FT_MulDiv(f.ppem, 1 << 6, 24));
            FT_BBox cb;
            FT_Outline_Get_CBox(&ft->glyph->outline, &cb);
            m.width = cb.xMax - cb.xMin; m.height = cb.yMax - cb.yMin;
            m.horiBearingX = cb.xMin; m.horiBearingY = cb.yMax;
        } else if (f.fakeBold && m.width) {
            m.width += 1 << 6;
        }
        // Clip to the font's ascent/descent (Wine get_glyph_outline).
        {
            const int top = std::min<long>(m.horiBearingY, (long)f.tm.ascent << 6);
            const int bottom = std::max<long>(m.horiBearingY - m.height, -((long)f.tm.descent << 6));
            m.horiBearingY = std::max(top, bottom);
            m.height = std::abs(top - bottom);
        }
        const long xMin = m.horiBearingX & -64, xMax = (m.horiBearingX + m.width + 63) & -64;
        const long yMax = (m.horiBearingY + 63) & -64, yMin = (m.horiBearingY - m.height) & -64;
        // Advance (Wine get_advance_metric): full-width characters in a
        // fixed-pitch font get twice the half-width advance.
        long adv = m.horiAdvance;
        if (f.face->scalable && !(f.tm.pitchAndFamily & 1) && f.ntmAvgWidth > 0) {
            const FT_Fixed emScale = FT_MulDiv(f.ppem, 1 << 16, ft->units_per_EM);
            const long avg = FT_MulFix(f.ntmAvgWidth, emScale);
            if (avg > 0 && ((m.horiAdvance + 63) >> 6) == FT_MulFix(f.ntmAvgWidth * 2, emScale)) adv = (avg * 2) << 6;
        }
        if (f.fakeBold) adv += 1 << 6;
        adv = (adv + 63) & -64;
        const double sx = f.scaleX, sy = f.scaleY;
        g.incX = Round((adv >> 6) * sx);
        g.originX = Round((xMin >> 6) * sx);
        g.originY = Round((yMax >> 6) * sy);
        g.blackX = std::max(1, Round(((xMax - xMin) >> 6) * sx));
        g.blackY = std::max(1, Round(((yMax - yMin) >> 6) * sy));
        g.abcA = Round((xMin >> 6) * sx);
        g.abcB = Round(((m.width + 63) >> 6) * sx);
        if (!g.abcB) g.abcB = 1;
        g.abcC = g.incX - g.abcA - g.abcB;
        g.loaded = true;
    }

    // Coverage bitmaps over the black box: mono (hinted for mono) and/or
    // 8-bit anti-aliased.
    auto rasterize = [&](bool mono, std::vector<uint8_t>& out) {
        out.assign((size_t)g.blackX * g.blackY, 0);
        FT_Int32 flags = f.face->scalable ? (FT_LOAD_NO_BITMAP | (mono ? FT_LOAD_TARGET_MONO : FT_LOAD_TARGET_NORMAL))
                                          : FT_LOAD_DEFAULT;
        if (!load(flags)) return;
        FT_GlyphSlot slot = ft->glyph;
        if (f.fakeBold && slot->format == FT_GLYPH_FORMAT_OUTLINE)
            FT_Outline_Embolden(&slot->outline, FT_MulDiv(f.ppem, 1 << 6, 24));
        if (f.fakeItalic && slot->format == FT_GLYPH_FORMAT_OUTLINE) {
            FT_Matrix shear = {0x10000, 0x0366A, 0, 0x10000}; // ~0.21 slant, as Windows' synthetic italic
            FT_Outline_Transform(&slot->outline, &shear);
        }
        if (slot->format == FT_GLYPH_FORMAT_OUTLINE &&
            FT_Render_Glyph(slot, mono ? FT_RENDER_MODE_MONO : FT_RENDER_MODE_NORMAL))
            return;
        const FT_Bitmap& bm = slot->bitmap;
        const int offX = slot->bitmap_left - g.originX;
        const int offY = g.originY - slot->bitmap_top;
        for (int sy = 0; sy < g.blackY; ++sy) {
            const int by = f.scaleY > 1 ? sy / f.scaleY : sy;
            const int ry = by - offY;
            if (ry < 0 || ry >= (int)bm.rows) continue;
            const uint8_t* row = bm.buffer + (ptrdiff_t)ry * bm.pitch;
            for (int sx = 0; sx < g.blackX; ++sx) {
                const int bx = f.scaleX > 1.0 ? (int)(sx / f.scaleX) : sx;
                const int rx = bx - offX;
                if (rx < 0 || rx >= (int)bm.width) continue;
                uint8_t v;
                if (bm.pixel_mode == FT_PIXEL_MODE_MONO) v = (row[rx >> 3] & (0x80 >> (rx & 7))) ? 255 : 0;
                else if (bm.pixel_mode == FT_PIXEL_MODE_GRAY) v = bm.num_grays == 256 ? row[rx] : (uint8_t)(row[rx] * 255 / (bm.num_grays - 1));
                else v = 0;
                out[(size_t)sy * g.blackX + sx] = mono ? (v ? 1 : 0) : v;
            }
        }
        // Raster fake bold: OR each pixel with its left neighbour.
        if (f.fakeBold && !f.face->scalable)
            for (int y = 0; y < g.blackY; ++y)
                for (int x = g.blackX - 1; x > 0; --x)
                    out[(size_t)y * g.blackX + x] = std::max(out[(size_t)y * g.blackX + x], out[(size_t)y * g.blackX + x - 1]);
    };
    if (wantMono && !g.haveMono) { rasterize(true, g.mono); g.haveMono = true; }
    if (wantAlpha && !g.haveAlpha) { rasterize(false, g.alpha); g.haveAlpha = true; }
    return g;
}

// Raw sfnt table data (GetFontData). Returns bytes copied/needed, or -1.
long FontData(Font& f, uint32_t tableTag, uint32_t offset, uint8_t* buf, uint32_t size) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    FT_Face ft = f.face->ft;
    if (!FT_IS_SFNT(ft)) return -1;
    FT_ULong tag = tableTag ? (((tableTag & 0xFF) << 24) | ((tableTag & 0xFF00) << 8) | ((tableTag >> 8) & 0xFF00) | (tableTag >> 24)) : 0;
    FT_ULong len = 0;
    if (FT_Load_Sfnt_Table(ft, tag, 0, nullptr, &len)) return -1;
    if (!buf) return offset < len ? (long)(len - offset) : (offset == len ? 0 : -1);
    if (offset > len) return -1;
    FT_ULong n = std::min<FT_ULong>(size, len - offset);
    if (FT_Load_Sfnt_Table(ft, tag, (FT_Long)offset, buf, &n)) return -1;
    return (long)n;
}

// ------------------------------------------------- runtime font resources

// AddFontResource(Ex) / AddFontMemResourceEx. A file is refcounted per
// (path, FR_PRIVATE|FR_NOT_ENUM flags); adding it again adds no faces.
struct Resource {
    std::string key;          // lower-cased host path, or "mem:<n>"
    uint32_t flags = 0;
    int refs = 0;
    std::vector<Face*> faces;
    std::vector<uint8_t> data; // memory fonts keep their bytes alive
};
std::vector<std::unique_ptr<Resource>> g_resources;
uint32_t g_nextMemHandle = 1;

void DropFaces(const std::vector<Face*>& faces) {
    for (auto it = g_cache.begin(); it != g_cache.end();) {
        bool hit = std::find(faces.begin(), faces.end(), it->second->face) != faces.end();
        it = hit ? g_cache.erase(it) : std::next(it);
    }
    for (Face* f : faces) {
        for (auto fam = g_families.begin(); fam != g_families.end();) {
            fam->faces.erase(std::remove(fam->faces.begin(), fam->faces.end(), f), fam->faces.end());
            fam = fam->faces.empty() ? g_families.erase(fam) : std::next(fam);
        }
        if (f->ft) { FT_Done_Face(f->ft); f->ft = nullptr; }
        g_faces.erase(std::remove_if(g_faces.begin(), g_faces.end(), [&](const std::unique_ptr<Face>& p) { return p.get() == f; }),
                      g_faces.end());
    }
}

std::string ResourceKey(const std::string& hostPath) {
    std::string k = hostPath;
    for (auto& c : k) c = (char)tolower((unsigned char)c);
    return k;
}

// Returns the number of faces the file provides (0 = not a font / not found).
int AddResource(const std::string& hostPath, uint32_t flags) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Init();
    if (!g_ft) return 0;
    const std::string key = ResourceKey(hostPath);
    flags &= 0x30; // FR_PRIVATE | FR_NOT_ENUM
    for (auto& r : g_resources)
        if (r->key == key && r->flags == flags) { ++r->refs; return (int)r->faces.size(); }
    auto r = std::make_unique<Resource>();
    r->key = key;
    r->flags = flags;
    if (!LoadFile(hostPath, nullptr, 0, &r->faces) || r->faces.empty()) return 0;
    for (Face* f : r->faces) f->notEnum = (flags & 0x20) != 0;
    r->refs = 1;
    const int n = (int)r->faces.size();
    g_resources.push_back(std::move(r));
    return n;
}

bool RemoveResource(const std::string& hostPath, uint32_t flags) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    const std::string key = ResourceKey(hostPath);
    flags &= 0x30;
    for (auto it = g_resources.begin(); it != g_resources.end(); ++it) {
        Resource& r = **it;
        if (r.key != key || r.flags != flags) continue;
        if (--r.refs > 0) return true;
        DropFaces(r.faces);
        g_resources.erase(it);
        return true;
    }
    return false;
}

// Memory fonts are private and never enumerated. Returns a handle (0 = failure).
uint32_t AddMemResource(const uint8_t* data, size_t size, uint32_t* count) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Init();
    if (!g_ft || !data || !size) return 0;
    auto r = std::make_unique<Resource>();
    r->data.assign(data, data + size);
    r->key = "mem:" + std::to_string(g_nextMemHandle);
    if (!LoadFile(r->key, r->data.data(), r->data.size(), &r->faces) || r->faces.empty()) return 0;
    for (Face* f : r->faces) f->notEnum = true;
    r->refs = 1;
    r->flags = 0x30;
    if (count) *count = (uint32_t)r->faces.size();
    g_resources.push_back(std::move(r));
    return g_nextMemHandle++;
}

bool RemoveMemResource(uint32_t handle) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    const std::string key = "mem:" + std::to_string(handle);
    for (auto it = g_resources.begin(); it != g_resources.end(); ++it) {
        if ((*it)->key != key) continue;
        DropFaces((*it)->faces);
        g_resources.erase(it);
        return true;
    }
    return false;
}

} // namespace fe

} // namespace Gdi32
