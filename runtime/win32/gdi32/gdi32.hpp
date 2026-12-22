/* GDI32 host DLL: object records, shared state and entry points.
 * Handles are host-side; pixel bits of DIB sections stay in guest memory. */
#pragma once
#include "../guest.hpp"
extern "C" {
#include "../../ntdll/ntdll.h"
}
#include "../log.hpp"
#include "../windefs.hpp"
#include "../user32/display_mode.hpp"
#include "../user32/surface.hpp"
#include "../user32/user32.hpp"
#include "../ddraw/present.hpp"
#include "../ddraw/surface_main.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Gdi32 {
void GdiIndexLayerInvalidate(uint32_t hwnd, int x, int y, int width, int height);
/* Nearest entry of a guest palette (0: the last realized one); USER32 uses it too. */
uint8_t ResolveToNearestIndex(uint32_t color, uint32_t paletteAddr);

struct GdiBitmap {
    uint32_t handle;
    int width;
    int height;
    int bpp;
    bool monochrome = false; // 1bpp DDB exposed to callers, expanded to BGRA internally
    bool topDown = false;
    int hotspotX = 0;
    int hotspotY = 0;
    uint32_t cursorResourceBytes = 0;
    std::vector<uint8_t> pixels; // For 32-bit internal storage (RGBA)
    std::vector<uint32_t> colorTable; // For 8bpp DIB sections (RGBQUAD)
    std::vector<uint16_t> palIndices; // For 8bpp DIB_PAL_COLORS DIB sections
    uint32_t guestBitsAddr = 0; // If non-zero, points to DIBSection bits in guest memory
    bool guestBitsVirtualAlloc = false; // True when CreateDIBSection allocated via VirtualAlloc
    bool isDDrawDIB = false;
    uint32_t biCompression = 0;
    uint32_t rMask = 0, gMask = 0, bMask = 0;
    // Row pitch of guest DIB bits when it differs from the DWORD-aligned
    // stride (D3DKMTCreateDCFromMemory takes the caller's Pitch).
    uint32_t guestPitch = 0;
    bool fromD3DKMT = false; // D3DKMTCreateDCFromMemory surface
    // Colour depth CreateBitmap was asked for (rounded). 0 = follows the
    // display (CreateCompatibleBitmap) or not a DDB. SelectObject only
    // accepts such a bitmap into a DC of the same depth (16 takes 15).
    int ddbDepth = 0;
    uint32_t DibPitch() const {
        return guestPitch ? guestPitch : (uint32_t)((((uint64_t)width * bpp + 31) / 32) * 4);
    }
};

struct GdiBrush {
    uint32_t handle;
    uint32_t color;
    int type = 0;           // Brush type (solid, pattern, etc)
    int style = 0;          // Brush style
    uint32_t dibHandle = 0; // DIB handle for pattern brushes
    uint32_t hatch = 0;     // LOGBRUSH.lbHatch (hatch index or pattern HBITMAP)
    int patternW = 0;
    int patternH = 0;
    std::vector<uint8_t> patternPixels; // B,G,R,A snapshot of the DDB for BS_PATTERN
    bool patternMono = false;           // pattern came from a monochrome DDB
};

struct GdiPen {
    uint32_t handle;
    int style;
    int width;
    uint32_t color;
    bool isExt = false;
    uint32_t brushStyle = 0;
    uint32_t hatch = 0;
    std::vector<uint32_t> styleEntries;
};

struct GdiPalette {
    uint32_t handle;
    std::vector<uint32_t> entries; // 0x00BBGGRR format
};

// LOGFONTW as the caller gave it (host-side copy; 92 bytes in the guest).
struct LogFontW {
    int32_t height = 0, width = 0, escapement = 0, orientation = 0, weight = 0;
    uint8_t italic = 0, underline = 0, strikeOut = 0, charSet = 0;
    uint8_t outPrecision = 0, clipPrecision = 0, quality = 0, pitchAndFamily = 0;
    std::wstring faceName; // at most 31 characters
};

struct GdiFont {
    uint32_t handle = 0;
    std::wstring faceName;
    int height = 0;
    int width = 0;
    int escapement = 0;
    int orientation = 0;
    int weight = 0;
    bool italic = false;
    bool underline = false;
    bool strikeOut = false;
    uint32_t charSet = 0;
    uint32_t quality = 0;
    uint32_t pitchAndFamily = 0;
    LogFontW lf; // exact LOGFONT (GetObject returns it unchanged)
};

struct GdiPathPoint {
    int32_t x, y;
    uint8_t type;  // PT_MOVETO(6), PT_LINETO(2), PT_BEZIERTO(4), PT_CLOSEFIGURE(1)
};

struct GdiContext {
    uint32_t handle = 0;          // DC handle
    uint32_t targetWindow = 0;    // Associated window handle
    bool isMemDC = false;         // Memory DC (CreateCompatibleDC / DirectDraw GetDC)
    bool privateDisplayDC = false; // CS_OWNDC: retain state until window destruction
    bool isDisplayDC = false;     // GetDC/GetDCEx (incl. the screen DC) or CreateDC/CreateIC
    bool isWindowDC = false;      // GetWindowDC: origin is window top-left, draws to non-client surface
    int breakExtra = 0, breakRem = 0; // SetTextJustification: extra per break char, remainder
    uint32_t textColor = 0;       // Current text color (COLORREF)
    uint32_t bkColor = 0x00FFFFFF;// Background color
    int bkMode = 2;               // TRANSPARENT=1, OPAQUE=2
    int rop2 = 13;            // R2_COPYPEN = 13
    uint32_t layout = 0;      // GDI layout (LAYOUT_LTR=0)
    uint32_t selectedFont = 0;    // Current font handle
    uint32_t selectedBrush = 0;   // Current brush handle
    uint32_t selectedPen = 0;     // Current pen handle
    uint32_t selectedBitmap = 0;  // Current bitmap handle (for Memory DCs)
    uint32_t selectedPalette = 0; // Current palette handle
    int currentX = 0;
    int currentY = 0;
    uint32_t textAlign = 0;   // TA_TOP | TA_LEFT = 0
    int polyFillMode = 1;     // ALTERNATE=1, WINDING=2
    int arcDirection = 1;     // AD_COUNTERCLOCKWISE=1, AD_CLOCKWISE=2
    int stretchBltMode = 1;   // BLACKONWHITE=1, WHITEONBLACK=2, COLORONCOLOR=3, HALFTONE=4
    int mapMode = 1;          // MM_TEXT=1
    int graphicsMode = 1;     // GM_COMPATIBLE=1, GM_ADVANCED=2
    float worldTransform[6] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}; // XFORM: eM11, eM12, eM21, eM22, eDx, eDy
    float miterLimit = 10.0f;
    int icmMode = 1;          // ICM_OFF=1, ICM_ON=2
    std::string icmProfile = "C:\\WINDOWS\\system32\\spool\\drivers\\color\\sRGB Color Space Profile.icm";
    bool boundsEnabled = false;
    bool boundsSet = false;
    int boundsLeft = 0, boundsTop = 0, boundsRight = 0, boundsBottom = 0;
    int windowOrgX = 0;
    int windowOrgY = 0;
    int viewportOrgX = 0;
    int viewportOrgY = 0;
    int viewportExtX = 1;     // Viewport extent (width)
    int viewportExtY = 1;     // Viewport extent (height)
    int windowExtX = 1;       // Window extent (width)
    int windowExtY = 1;       // Window extent (height)
    int brushOrgX = 0;        // Brush origin X
    int brushOrgY = 0;        // Brush origin Y
    bool hasAppClipRegion = false;
    int clipLeft = 0;
    int clipTop = 0;
    int clipRight = 0;
    int clipBottom = 0;
    struct ClipRect { int left, top, right, bottom; };
    std::vector<ClipRect> clipRects;
    bool hasMetaRegion = false;
    int metaLeft = 0;
    int metaTop = 0;
    int metaRight = 0;
    int metaBottom = 0;
    // Win16 visible region (SelectVisRgn/SaveVisRgn/RestoreVisRgn). When
    // set, it bounds drawing together with the surface and app clip.
    struct VisRegion { bool active = false; int left = 0, top = 0, right = 0, bottom = 0; };
    VisRegion parentVisRegion; // CS_PARENTDC: ancestor clipping, in the child's device coordinates
    VisRegion visRegion;
    std::vector<VisRegion> savedVisRegions;
    uint32_t visRgnHandle = 0; // region returned by InquireVisRgn
    uint32_t ddrawSurfaceAddr = 0; // Associated DirectDraw surface (if any)
    uint32_t dcBrushColor = 0xFFFFFFFF; // DC_BRUSH default white
    uint32_t dcPenColor   = 0x00000000; // DC_PEN default black
    int textCharExtra = 0;     // Inter-character spacing
    uint32_t mapperFlags = 0; // Font mapper flags
    bool pathRecording = false;
    bool hasPath = false;
    std::vector<GdiPathPoint> pathData;
    std::unordered_map<uint64_t, uint32_t> pixelCache; // desktop DC: SetPixel writes here, GetPixel reads back
};

/* Object tables (State.cpp). */
extern std::unordered_map<uint32_t, GdiContext> s_deviceContexts;
extern std::unordered_map<uint32_t, GdiBrush> s_brushes;
extern std::unordered_map<uint32_t, GdiPen> s_pens;
extern std::unordered_map<uint32_t, GdiBitmap> s_bitmaps;
extern std::unordered_map<uint32_t, GdiPalette> s_palettes;
extern std::unordered_map<uint32_t, GdiFont> s_fonts;
extern uint32_t s_nextDCHandle, s_nextBrushHandle, s_nextFontHandle, s_nextPenHandle;
extern uint32_t s_nextBitmapHandle, s_nextPaletteHandle;
extern uint32_t s_lastRealizedPalette, s_lastCreatedGdiPalette;
extern bool s_trueTypeGdiText;

/* Entry points and internal operations (one definition per source file). */
void* CreateDIBSectionAt(const void* pbmi, uint32_t iUsage, uint32_t bitsAddr, void** ppvBits, uint32_t hdc = 0);
void* CreateDirectDrawSurfaceDC(uint32_t surfaceAddr, uint32_t preferredHandle = 0);
void* CreateDisplayDC();
uint32_t CreateFontObject(const LogFontW& lf);
bool DeleteGdiRegion(uint32_t handle);
void DestroyDirectDrawSurfaceDC(void* hdc);
bool DibColorToIndex(uint32_t hbmp, uint32_t hdc, uint32_t colorRef, uint32_t& idx, uint32_t& rgb);
bool DrawSymbolFontText(void* hdc, int x, int y, const char* lpString, int c);
bool DrawWidePenLines(uint32_t dcHandle, const std::vector<std::vector<std::pair<int32_t, int32_t>>>& lines, bool closed);
bool EngineRasterize(const LogFontW& lf, const std::string& ansi, std::vector<uint8_t>& coverage, int& w, int& h);
bool EngineTextSize(const LogFontW& lf, const std::string& ansi, int& w, int& lineHeight);
std::string FindWingdingsFontFile();
int GetClipBoxRect(void* hdc, int32_t& left, int32_t& top, int32_t& right, int32_t& bottom);
bool GetFontLogFont(uint32_t hfont, LogFontW& out);
bool GetGdiPaletteEntries(uint32_t handle, uint32_t* entries, int maxEntries);
int GetGdiRegionBox(void* hrgn, int32_t& left, int32_t& top, int32_t& right, int32_t& bottom);
bool GetGdiRegionRects(void* hrgn, std::vector<int32_t>& ltrb);
bool IsGdiRegion(uint32_t handle);
bool IsMonoDC(uint32_t hdc);
int LineToInternal(void* hdc, int x, int y, int dashStart);
void LogicalPointToDevice(uint32_t hdc, int32_t& x, int32_t& y);
uint32_t MonoPenBrushColor(uint32_t hdc, uint32_t rgb);
int AbortDoc(void* hdc);
int AbortPath(void* hdc);
void* AddFontMemResourceEx(void* data, uint32_t size, void* dv, uint32_t* count);
int AddFontResourceA(const char* lpszFilename);
int AddFontResourceExA(const char* f, uint32_t flags, void* dv);
int AddFontResourceExW(const wchar_t* f, uint32_t flags, void* dv);
int AddFontResourceW(const wchar_t* f);
int AngleArc(void* hdc, int x, int y, uint32_t r, float startAngle, float sweepAngle);
uint32_t AnimatePalette(void* hPal, uint32_t iStartIndex, uint32_t nEntries, const void* pppe);
int Arc(void* hdc, int left, int top, int right, int bottom, int xr1, int yr1, int xr2, int yr2);
int ArcTo(void* hdc, int left, int top, int right, int bottom, int xRadial1, int yRadial1, int xRadial2, int yRadial2);
int BeginPath(void* hdc);
int BitBlt(void* hdc, int x, int y, int cx, int cy, void* hdcSrc, int x1, int y1, uint32_t rop);
int Chord(void* hdc, int left, int top, int right, int bottom, int xr1, int yr1, int xr2, int yr2);
int CloseFigure(void* hdc);
void* CloseMetaFile(void* hdc);
int CombineRgn(void* hrgnDest, void* hrgnSrc1, void* hrgnSrc2, int fnCombineMode);
void* CopyEnhMetaFileW(void* hemfSrc, const wchar_t* lpszFile);
void* CopyMetaFileA(void* hSrc, const char* lpszFile);
void* CopyMetaFileW(void* hSrc, const wchar_t* lpszFile);
void* CreateBitmap(int nWidth, int nHeight, uint32_t nPlanes, uint32_t nBitCount, const void* lpBits);
void* CreateBitmapIndirect(const void* lpbm);
void* CreateBrushIndirect(const void* lpbm);
void* CreateCompatibleBitmap(void* hdc, int cx, int cy);
void* CreateCompatibleDC(void* hdc);
void* CreateDCA(const char* lpszDriver, const char* lpszDevice, const char* lpszOutput, const void* lpInitData);
void* CreateDCW(const wchar_t* lpszDriver, const wchar_t* lpszDevice, const wchar_t* lpszOutput, const void* lpInitData);
void* CreateDIBPatternBrush(void* hDIB, uint32_t iUsage);
void* CreateDIBPatternBrushPt(const void* lpPackedDIB, uint32_t iUsage);
void* CreateDIBSection(void* hdc, const void* pbmi, uint32_t iUsage, void** ppvBits, void* hSection, uint32_t dwOffset);
void* CreateDIBitmap(void* hdc, const void* pbmih, uint32_t flInit, const void* pjBits, const void* pbmi, uint32_t iUsage);
void* CreateDiscardableBitmap(void* hdc, int cx, int cy);
void* CreateEllipticRgn(int left, int top, int right, int bottom);
void* CreateFontA(int cHeight, int cWidth, int cEscapement, int cOrientation, int cWeight, uint32_t bItalic, uint32_t bUnderline, uint32_t bStrikeOut, uint32_t iCharSet, uint32_t iOutPrecision, uint32_t iClipPrecision, uint32_t iQuality, uint32_t iPitchAndFamily, const char* pszFaceName);
void* CreateFontIndirectA(const void* lplf);
void* CreateFontIndirectW(const void* lplf);
void* CreateFontW(int nHeight, int nWidth, int nEscapement, int nOrientation, int fnWeight, uint32_t fdwItalic, uint32_t fdwUnderline, uint32_t fdwStrikeOut, uint32_t fdwCharSet, uint32_t fdwOutputPrecision, uint32_t fdwClipPrecision, uint32_t fdwQuality, uint32_t fdwPitchAndFamily, const wchar_t* lpszFace);
void* CreateHalftonePalette(void* hdc);
void* CreateHatchBrush(int iHatch, uint32_t color);
void* CreateICA(const char* lpszDriver, const char* lpszDevice, const char* lpszOutput, const void* lpdvmInit);
void* CreateICW(const wchar_t* lpszDriver, const wchar_t* lpszDevice, const wchar_t* lpszOutput, const void* lpdvmInit);
void* CreateMetaFileA(const char* lpszFile);
void* CreateMetaFileW(const wchar_t* lpszFile);
void* CreatePalette(const void* plpal);
void* CreatePatternBrush(void* hbmp);
void* CreatePen(int iStyle, int cWidth, uint32_t color);
void* CreatePenIndirect(const void* lplp);
void* CreatePolyPolygonRgn(const void* lppt, const int* lpPolyCounts, int nCount, int fnPolyFillMode);
void* CreatePolygonRgn(const void* lppt, int cPoints, int fnPolyFillMode);
void* CreateRectRgn(int x1, int y1, int x2, int y2);
void* CreateRectRgnIndirect(const void* lprc);
void* CreateRoundRectRgn(int left, int top, int right, int bottom, int widthEllipse, int heightEllipse);
int CreateScalableFontResourceA(uint32_t hidden, const char* fot, const char* file, const char* path);
int CreateScalableFontResourceW(uint32_t hidden, const wchar_t* fot, const wchar_t* file, const wchar_t* path);
void* CreateSolidBrush(uint32_t color);
int D3DKMTCloseAdapter(const void* pData);
int D3DKMTCreateDCFromMemory(void* pData);
int D3DKMTCreateDevice(void* pData);
int D3DKMTCreateKeyedMutex2(void* pData);
int D3DKMTDestroyAllocation(const void* pData);
int D3DKMTDestroyDCFromMemory(const void* pData);
int D3DKMTDestroyDevice(const void* pData);
int D3DKMTDestroyKeyedMutex(const void* pData);
int D3DKMTDestroySynchronizationObject(const void* pData);
int D3DKMTEscape(const void* pData);
int D3DKMTOpenAdapterFromHdc(void* pData);
int D3DKMTOpenAdapterFromLuid(void* pData);
int D3DKMTOpenResource2(void* pData);
int D3DKMTOpenResourceFromNtHandle(void* pData);
int D3DKMTOpenSyncObjectFromNtHandle(void* pData);
int D3DKMTOpenSynchronizationObject(void* pData);
int D3DKMTQueryAdapterInfo(void* pData);
int D3DKMTQueryResourceInfo(void* pData);
int D3DKMTReleaseProcessVidPnSourceOwners(void* pData);
int D3DKMTSetGammaRamp(void* pData);
int D3DKMTWaitForVerticalBlankEvent(void* pData);
int DPtoLP(void* hdc, void* lppt, int c);
int DeleteDC(void* hdc);
int DeleteEnhMetaFile(void* hemf);
int DeleteMetaFile(void* hmf);
int DeleteObject(void* hgdiobj);
int DrawEscape(void* hdc, int iEscape, int cjIn, const char* lpIn, void* lpOut);
int DrawTextA(void* hdc, const char* lpchText, int cchText, void* lprc, uint32_t format);
int DrawTextW(void* hdc, const wchar_t* lpchText, int cchText, void* lprc, uint32_t format);
int Ellipse(void* hdc, int left, int top, int right, int bottom);
int EndDoc(void* hdc);
int EndPage(void* hdc);
int EndPath(void* hdc);
int EnumFontFamiliesA(void* hdc, const char* lpszFamily, void* lpEnumFontFamProc, uint32_t lParam);
int EnumFontFamiliesExA(void* hdc, void* lpLogfont, void* lpProc, int32_t lParam, uint32_t dwFlags);
int EnumFontFamiliesExW(void* hdc, void* lpLogfont, void* lpProc, int32_t lParam, uint32_t dwFlags);
int EnumFontFamiliesW(void* hdc, const wchar_t* lpszFamily, void* lpEnumFontFamProc, uint32_t lParam);
int EnumFontsA(void* hdc, const char* lpFaceName, void* lpProc, int32_t lParam);
int EnumFontsW(void* hdc, const wchar_t* lpLogfont, void* lpProc, int32_t lParam);
int EnumICMProfilesA(void* hdc, void* lpProc, int32_t lParam);
int EnumICMProfilesW(void* hdc, void* lpProc, int32_t lParam);
int EnumMetaFile(void* hdc, void* hmf, void* lpMetaFunc, int32_t lParam);
int EqualRgn(void* hSrcRgn, void* hDstRgn);
int Escape(void* hdc, int nEscape, int cbInput, const char* lpszInData, void* lpvOutData);
int ExcludeClipRect(void* hdc, int left, int top, int right, int bottom);
void* ExtCreatePen(uint32_t dwPenStyle, uint32_t dwWidth, const void* lplb, uint32_t dwStyleCount, const uint32_t* lpStyle);
void* ExtCreateRegion(const void* lpXform, uint32_t nCount, const void* lpRgnData);
int ExtEscape(void* hdc, int iEscape, int cjInput, const char* lpInData, int cjOutput, char* lpOutData);
int ExtFloodFill(void* hdc, int x, int y, uint32_t crColor, uint32_t fuFillType);
int ExtSelectClipRgn(void* hdc, void* hrgn, int fnMode);
int ExtTextOutA(void* hdc, int x, int y, uint32_t options, const void* lprect, const char* lpString, uint32_t c, const void* lpDx);
int ExtTextOutW(void* hdc, int x, int y, uint32_t fuOptions, const void* lprc, const wchar_t* lpString, uint32_t cbCount, const int* lpDx);
int FillPath(void* hdc);
int FillRgn(void* hdc, void* hrgn, void* hbr);
int FlattenPath(void* hdc);
int FloodFill(void* hdc, int x, int y, uint32_t crColor);
int FrameRgn(void* hdc, void* hrgn, void* hbr, int w, int h);
int GdiAlphaBlend(void* hdc, int x, int y, int cx, int cy, void* hdcSrc, int x1, int y1, int cx1, int cy1, const void* blendFunction);
uint32_t GdiFlush();
int32_t GdiGetCharDimensions(void* hdc, void* lptm, int32_t* height);
int GdiGradientFill(void* hdc, void* pVertex, uint32_t nVertex, void* pMesh, uint32_t nMesh, uint32_t ulMode);
uint32_t GdiSetBatchLimit(uint32_t limit);
int GdiTransparentBlt(void* hdc, int x, int y, int cx, int cy, void* hdcSrc, int x1, int y1, int cx1, int cy1, uint32_t crTransparent);
int GetArcDirection(void* hdc);
int32_t GetBitmapBits(void* hbmp, int32_t cb, void* lpvBits);
uint32_t GetBkColor(void* hdc);
int GetBkMode(void* hdc);
uint32_t GetBoundsRect(void* hdc, void* lprect, uint32_t flags);
int GetBrushOrgEx(void* hdc, void* lppt);
int GetCharABCWidthsA(void* hdc, uint32_t uFirstChar, uint32_t uLastChar, void* lpabc);
int GetCharABCWidthsFloatA(void* hdc, uint32_t first, uint32_t last, void* abcf);
int GetCharABCWidthsFloatW(void* hdc, uint32_t first, uint32_t last, void* abcf);
int GetCharABCWidthsI(void* hdc, uint32_t first, uint32_t count, const void* glyphs, void* abc);
int GetCharABCWidthsW(void* hdc, uint32_t first, uint32_t last, void* abc);
int GetCharWidth32A(void* hdc, uint32_t first, uint32_t last, void* widths);
int GetCharWidth32W(void* hdc, uint32_t first, uint32_t last, void* widths);
int GetCharWidthA(void* hdc, uint32_t iFirstChar, uint32_t iLastChar, void* lpBuffer);
int GetCharWidthFloatA(void* hdc, uint32_t first, uint32_t last, void* w);
int GetCharWidthFloatW(void* hdc, uint32_t first, uint32_t last, void* w);
int GetCharWidthI(void* hdc, uint32_t first, uint32_t count, const void* glyphs, void* widths);
int GetCharWidthW(void* hdc, uint32_t first, uint32_t last, void* widths);
uint32_t GetCharacterPlacementA(void* hdc, const char* str, int count, int maxExtent, void* results, uint32_t flags);
uint32_t GetCharacterPlacementW(void* hdc, const wchar_t* str, int count, int maxExtent, void* results, uint32_t flags);
int GetClipBox(void* hdc, void* lprect);
int GetClipRgn(void* hdc, void* hrgn);
void* GetCurrentObject(void* hdc, uint32_t uObjectType);
int GetCurrentPositionEx(void* hdc, void* lpPoint);
uint32_t GetDCBrushColor(void* hdc);
int GetDCOrgEx(void* hdc, void* lpPoint);
uint32_t GetDCPenColor(void* hdc);
uint32_t GetDIBColorTable(void* hdc, uint32_t iStart, uint32_t cEntries, void* prgbq);
int GetDIBits(void* hdc, void* hbmp, uint32_t uStartScan, uint32_t cScanLines, void* lpvBits, void* lpbi, uint32_t uUsage);
int GetDeviceCaps(void* hdc, int index);
int GetDeviceGammaRamp(void* hdc, void* lpRamp);
uint32_t GetEnhMetaFileBits(void* hemf, uint32_t cbBuffer, uint8_t* lpbBuffer);
uint32_t GetEnhMetaFileHeader(void* hemf, uint32_t cbBuffer, void* lpemh);
uint32_t GetFontData(void* hdc, uint32_t table, uint32_t offset, void* buffer, uint32_t cb);
uint32_t GetFontLanguageInfo(void* hdc);
uint32_t GetFontUnicodeRanges(void* hdc, void* lpgs);
uint32_t GetGlyphIndicesA(void* hdc, const char* str, int c, void* pgi, uint32_t fl);
uint32_t GetGlyphIndicesW(void* hdc, const wchar_t* str, int c, void* pgi, uint32_t fl);
uint32_t GetGlyphOutlineA(void* hdc, uint32_t ch, uint32_t format, void* lpgm, uint32_t cb, void* buffer, const void* mat2);
uint32_t GetGlyphOutlineW(void* hdc, uint32_t ch, uint32_t format, void* lpgm, uint32_t cb, void* buffer, const void* mat2);
int GetGraphicsMode(void* hdc);
int GetICMProfileA(void* hdc, uint32_t* pBufSize, char* pszFilename);
int GetICMProfileW(void* hdc, uint32_t* pBufSize, wchar_t* pszFilename);
uint32_t GetKerningPairsA(void* hdc, uint32_t nPairs, void* buffer);
uint32_t GetKerningPairsW(void* hdc, uint32_t nPairs, void* buffer);
uint32_t GetLayout(void* hdc);
int GetMapMode(void* hdc);
uint32_t GetMetaFileBitsEx(void* hmf, uint32_t cbBuffer, void* lpvData);
int GetMiterLimit(void* hdc, void* peLimit);
uint32_t GetNearestColor(void* hdc, uint32_t color);
uint32_t GetNearestPaletteIndex(void* hpal, uint32_t crColor);
int GetObjectA(void* h, int c, void* pv);
uint32_t GetObjectType(void* h);
int GetObjectW(void* h, int c, void* pv);
uint32_t GetOutlineTextMetricsA(void* hdc, uint32_t cb, void* lpotm);
uint32_t GetOutlineTextMetricsW(void* hdc, uint32_t cb, void* lpotm);
uint32_t GetPaletteEntries(void* hPal, uint32_t iStartIndex, uint32_t nEntries, void* pppe);
int GetPath(void* hdc, void* lpPoints, void* lpTypes, int nSize);
uint32_t GetPixel(void* hdc, int x, int y);
int GetPolyFillMode(void* hdc);
int GetROP2(void* hdc);
int GetRandomRgn(void* hdc, void* hrgn, int i);
int GetRasterizerCaps(void* lprs, uint32_t cb);
uint32_t GetRegionData(void* hrgn, uint32_t nCount, void* lpRgnData);
int GetRgnBox(void* hrgn, void* lprc);
void* GetStockObject(int i);
int GetStretchBltMode(void* hdc);
uint32_t GetSystemPaletteEntries(void* hdc, uint32_t iStartIndex, uint32_t nEntries, void* pppe);
uint32_t GetSystemPaletteUse(void* hdc);
uint32_t GetTextAlign(void* hdc);
int GetTextCharacterExtra(void* hdc);
int GetTextCharset(void* hdc);
int GetTextCharsetInfo(void* hdc, void* lpSig, uint32_t flags);
uint32_t GetTextColor(void* hdc);
int GetTextExtentExPointA(void* hdc, const char* lpszStr, int cchString, int nMaxExtent, int* lpnFit, int* alpDx, void* lpSize);
int GetTextExtentExPointI(void* hdc, const uint16_t* indices, int count, int maxExt, int* lpnFit, int* alpDx, void* lpSize);
int GetTextExtentExPointW(void* hdc, const wchar_t* str, int count, int maxExt, int* lpnFit, int* alpDx, void* lpSize);
int GetTextExtentPoint32A(void* hdc, const char* lpString, int c, void* lpSize);
int GetTextExtentPoint32W(void* hdc, const wchar_t* lpString, int c, void* lpSize);
int GetTextExtentPointA(void* hdc, const char* lpString, int cbString, void* lpSize);
int GetTextExtentPointI(void* hdc, const uint16_t* indices, int count, void* lpSize);
int GetTextExtentPointW(void* hdc, const wchar_t* lpString, int cbString, void* lpSize);
int GetTextFaceA(void* hdc, int nCount, char* lpFaceName);
int GetTextFaceW(void* hdc, int nCount, wchar_t* lpFaceName);
int GetTextMetricsA(void* hdc, void* lptm);
int GetTextMetricsW(void* hdc, void* lptm);
int GetViewportExtEx(void* hdc, void* lpSize);
int GetViewportOrgEx(void* hdc, void* lpPoint);
uint32_t GetWinMetaFileBits(void* hemf, uint32_t cbBuffer, uint8_t* lpbBuffer, int fnMapMode, void* hdcRef);
int GetWindowExtEx(void* hdc, void* lpSize);
int GetWindowOrgEx(void* hdc, void* lpPoint);
int GetWorldTransform(void* hdc, void* lpxf);
int IntersectClipRect(void* hdc, int left, int top, int right, int bottom);
int InvertRgn(void* hdc, void* hrgn);
int LPtoDP(void* hdc, void* lpPoints, int nCount);
int LineDDA(int nXStart, int nYStart, int nXEnd, int nYEnd, void* lpLineFunc, void* lpData);
int LineTo(void* hdc, int x, int y);
int MaskBlt(void* hdc, int x, int y, int cx, int cy, void* hdcSrc, int xSrc, int ySrc, void* hbmMask, int xMask, int yMask, uint32_t rop);
int ModifyWorldTransform(void* hdc, const void* lpxf, uint32_t mode);
int MoveToEx(void* hdc, int x, int y, void* lppt);
int OffsetClipRgn(void* hdc, int x, int y);
int OffsetRgn(void* hrgn, int x, int y);
int OffsetViewportOrgEx(void* hdc, int x, int y, void* lppt);
int OffsetWindowOrgEx(void* hdc, int x, int y, void* lppt);
int PaintRgn(void* hdc, void* hrgn);
int PatBlt(void* hdc, int x, int y, int w, int h, uint32_t rop);
void* PathToRegion(void* hdc);
int Pie(void* hdc, int left, int top, int right, int bottom, int xr1, int yr1, int xr2, int yr2);
int PlayEnhMetaFile(void* hdc, void* hemf, const void* lprect);
int PlayMetaFile(void* hdc, void* hmf);
int PlayMetaFileRecord(void* hdc, void* lpHandletable, void* lpMetaRecord, uint32_t nHandles);
int PlgBlt(void* hdc, const void* lpPoint, void* hdcSrc, int x, int y, int cx, int cy, void* hbmMask, int xMask, int yMask);
int PolyBezier(void* hdc, const void* lppt, uint32_t cPoints);
int PolyBezierTo(void* hdc, const void* lppt, uint32_t cCount);
int PolyDraw(void* hdc, const void* lppt, const uint8_t* lpbTypes, int cCount);
int PolyPolygon(void* hdc, const void* lpPoints, const int* lpPolyCounts, int nCount);
int PolyPolyline(void* hdc, const void* lpPoints, const int* lpPolyCounts, int nCount);
int PolyTextOutA(void* hdc, const void* pptxt, int cStrings);
int PolyTextOutW(void* hdc, const void* pptxt, int cStrings);
int Polygon(void* hdc, const void* lpPoints, int nCount);
int Polyline(void* hdc, const void* lppt, int cPoints);
int PolylineTo(void* hdc, const void* lppt, uint32_t cCount);
int PtInRegion(void* hrgn, int x, int y);
int PtVisible(void* hdc, int x, int y);
uint32_t RealizePalette(void* hdc);
int RectInRegion(void* hrgn, const void* lprect);
int RectVisible(void* hdc, const void* lprect);
int Rectangle(void* hdc, int left, int top, int right, int bottom);
int RemoveFontMemResourceEx(void* handle);
int RemoveFontResourceA(const char* lpszFilename);
int RemoveFontResourceExA(const char* f, uint32_t flags, void* dv);
int RemoveFontResourceExW(const wchar_t* f, uint32_t flags, void* dv);
int RemoveFontResourceW(const wchar_t* f);
void* ResetDCA(void* hdc, const void* lpdm);
int ResizePalette(void* hpal, uint32_t n);
int RestoreDC(void* hdc, int nSavedDC);
int RoundRect(void* hdc, int left, int top, int right, int bottom, int width, int height);
int SaveDC(void* hdc);
int ScaleViewportExtEx(void* hdc, int xNum, int xDenom, int yNum, int yDenom, void* lpSize);
int ScaleWindowExtEx(void* hdc, int xNum, int xDenom, int yNum, int yDenom, void* lpSize);
int SelectClipPath(void* hdc, int iMode);
void* SelectClipRgn(void* hdc, void* hrgn);
void* SelectObject(void* hdc, void* hgdiobj);
void* SelectPalette(void* hdc, void* hPal, int bForceBkgd);
void* SetAbortProc(void* hdc, void* lpfn);
int SetArcDirection(void* hdc, int iArcDirection);
int32_t SetBitmapBits(void* hbmp, int32_t cb, const void* lpvBits);
uint32_t SetBkColor(void* hdc, uint32_t color);
int SetBkMode(void* hdc, int mode);
uint32_t SetBoundsRect(void* hdc, const void* lprect, uint32_t flags);
int SetBrushOrgEx(void* hdc, int nXOrg, int nYOrg, void* lppt);
int SetColorAdjustment(void* hdc, const void* lpca);
uint32_t SetDCBrushColor(void* hdc, uint32_t crColor);
uint32_t SetDCPenColor(void* hdc, uint32_t crColor);
int SetDIBColorTable(void* hdc, uint32_t iStart, uint32_t cEntries, const void* prgbq);
int SetDIBits(void* hdc, void* hbm, uint32_t start, uint32_t cLines, const void* lpBits, const void* lpbmi, uint32_t colorUse);
int SetDIBitsToDevice(void* hdc, int xDest, int yDest, int w, int h, int xSrc, int ySrc, uint32_t StartScan, uint32_t cLines, const void* lpvBits, const void* lpbmi, uint32_t ColorUse);
int SetDeviceGammaRamp(void* hdc, void* lpRamp);
void* SetEnhMetaFileBits(uint32_t cbBuffer, const uint8_t* lpData);
int SetGraphicsMode(void* hdc, int iMode);
int SetICMMode(void* hdc, int mode);
int SetICMProfileA(void* hdc, const char* lpFileName);
int SetICMProfileW(void* hdc, const wchar_t* lpFileName);
uint32_t SetLayout(void* hdc, uint32_t l);
int SetMapMode(void* hdc, int iMode);
uint32_t SetMapperFlags(void* hdc, uint32_t dwFlag);
void* SetMetaFileBitsEx(uint32_t cbBuffer, const uint8_t* lpData);
int SetMetaRgn(void* hdc);
int SetMiterLimit(void* hdc, uint32_t eNewLimitBits, void* peOldLimit);
uint32_t SetPaletteEntries(void* hpal, uint32_t iStart, uint32_t cEntries, const void* pPalEntries);
uint32_t SetPixel(void* hdc, int x, int y, uint32_t color);
int SetPixelV(void* hdc, int x, int y, uint32_t crColor);
int SetPolyFillMode(void* hdc, int iPolyFillMode);
int SetROP2(void* hdc, int rop2);
int SetRectRgn(void* hrgn, int x1, int y1, int x2, int y2);
int SetStretchBltMode(void* hdc, int mode);
uint32_t SetSystemPaletteUse(void* hdc, uint32_t uUsage);
uint32_t SetTextAlign(void* hdc, uint32_t align);
int SetTextCharacterExtra(void* hdc, int nCharExtra);
uint32_t SetTextColor(void* hdc, uint32_t color);
int SetTextJustification(void* hdc, int nBreakExtra, int nBreakCount);
int SetViewportExtEx(void* hdc, int nXExtent, int nYExtent, void* lpSize);
int SetViewportOrgEx(void* hdc, int x, int y, void* lppt);
void* SetWinMetaFileBits(uint32_t cbBuffer, const uint8_t* lpbBuffer, void* hdcRef, const void* lpmfp);
int SetWindowExtEx(void* hdc, int nXExtent, int nYExtent, void* lpSize);
int SetWindowOrgEx(void* hdc, int x, int y, void* lppt);
int SetWorldTransform(void* hdc, const void* lpxf);
int StartDocA(void* hdc, const void* lpdi);
int StartPage(void* hdc);
int StretchBlt(void* hdcDest, int xDest, int yDest, int wDest, int hDest, void* hdcSrc, int xSrc, int ySrc, int wSrc, int hSrc, uint32_t rop);
int StretchDIBits(void* hdc, int xDest, int yDest, int DestWidth, int DestHeight, int xSrc, int ySrc, int SrcWidth, int SrcHeight, const void* lpBits, const void* lpbmi, uint32_t iUsage, uint32_t rop);
int StrokeAndFillPath(void* hdc);
int StrokePath(void* hdc);
int TextOutA(void* hdc, int x, int y, const char* lpString, int c);
int TextOutW(void* hdc, int x, int y, const wchar_t* lpString, int c);
int TranslateCharsetInfo(uint32_t* src, void* lpCs, uint32_t flags);
int UnrealizeObject(void* h);
int UpdateColors(void* hdc);
int WidenPath(void* hdc);
uint32_t NearestMonoColor(uint32_t rgb);
int PatBltInternal(void* hdc, int x, int y, int w, int h, uint32_t rop, bool rtlCorrection);
uint32_t ResolveColor(uint32_t colorRef, uint32_t hPalette);
int StretchDIBitsInternal(void* hdc, int xDest, int yDest, int DestWidth, int DestHeight, int xSrc, int ySrc, int SrcWidth, int SrcHeight, const void* lpBits, const void* lpbmi, uint32_t iUsage, uint32_t rop, bool isSetDIBits, uint32_t startScan, uint32_t cLines);
bool TtDrawText(void* hdc, const void* str, int count, void* lprc, uint32_t format, bool wide, int& result, void* params = nullptr);
bool TtExtTextOut(void* hdc, int x, int y, uint32_t options, const void* lprc, const void* str, uint32_t count, const int* lpDx, bool wide);
int TtGetCharABCWidths(void* hdc, uint32_t first, uint32_t last, const void* glyphList, void* abc);
int TtGetCharWidths(void* hdc, uint32_t first, uint32_t last, const void* glyphList, void* widths);
bool TtGetTextExtent(void* hdc, const void* str, int count, void* lpSize, bool wide);
bool TtGetTextMetrics(void* hdc, void* lptm, bool wide);
bool TtTabbedText(void* hdc, int x, int y, const void* str, int count, int nTabs, const int* tabs, int origin, bool wide, bool draw, uint32_t& result);
void* Win16InquireVisRgn(void* hdc);
int Win16RestoreVisRgn(void* hdc);
void* Win16SaveVisRgn(void* hdc);
int Win16SelectVisRgn(void* hdc, void* hrgn);

// COLORREF -> RGB for drawing in a DC. A memory DC drawing into a bitmap
// with no palette selected resolves PALETTEINDEX against DEFAULT_PALETTE
// (out-of-range -> entry 0), as Windows does; window, screen and
// DirectDraw DCs keep ResolveColor's last-realized-palette fallback.
inline uint32_t ResolveDCColor(uint32_t colorRef, const GdiContext& ctx) {
    uint32_t pal = ctx.selectedPalette;
    if (!pal && ctx.isMemDC && ctx.selectedBitmap && !ctx.ddrawSurfaceAddr) pal = 0xF00F;
    return ResolveColor(colorRef, pal);
}

// Next free DC handle in 0x1000-0x2FFD. The counter wraps, so it must skip
// handles still alive: a long-lived CS_OWNDC display DC (Director's stage,
// 0x2009) was handed to QuickTime's per-frame memory DC after a wrap, and
// QuickTime's DeleteDC then erased the stage's DC.
inline uint32_t AllocDCHandle() {
    for (uint32_t tries = 0; tries < 0x2000; ++tries) {
        const uint32_t handle = s_nextDCHandle++;
        if (s_nextDCHandle >= 0x2FFE) s_nextDCHandle = 0x1000; // 0x2FFE/0x2FFF: stock/screen bitmap handles
        if (s_deviceContexts.find(handle) == s_deviceContexts.end()) return handle;
    }
    const uint32_t handle = s_nextDCHandle++; // table full: old behavior
    if (s_nextDCHandle >= 0x2FFE) s_nextDCHandle = 0x1000;
    return handle;
}

inline uint32_t AllocBitmapHandle() {
    for (uint32_t tries = 0; tries < 0x2000; ++tries) {
        const uint32_t handle = s_nextBitmapHandle++;
        if (s_nextBitmapHandle >= 0x5000) s_nextBitmapHandle = 0x3000;
        if (s_bitmaps.find(handle) == s_bitmaps.end()) return handle;
    }
    return 0; // all 0x2000 handles live
}

inline const GdiBitmap* GetGdiBitmap(uint32_t handle) {
    auto it = s_bitmaps.find(handle);
    return it == s_bitmaps.end() ? nullptr : &it->second;
}

} // namespace Gdi32
