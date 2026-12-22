// Description: Device context creation, deletion, and state management
#include "gdi32.hpp"
#include "internal.hpp"
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>

// Per-DC save stack for SaveDC/RestoreDC
static std::unordered_map<uint32_t, std::vector<Gdi32::GdiContext>> s_dcSaveStack;
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>

namespace Gdi32 {

// ============================================================

void* CreateCompatibleDC(void* hdc) {
    LOG_INFO << "[GDI32] CreateCompatibleDC(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    // A DC that no longer exists (deleted, or never was) can't be the reference.
    if (hdc && s_deviceContexts.find((uint32_t)(uintptr_t)hdc) == s_deviceContexts.end()) {
        guest::set_last_error(ERROR_INVALID_HANDLE);
        return nullptr;
    }
    // Create a Memory DC
    uint32_t handle = AllocDCHandle();
    
    GdiContext ctx;
    ctx.handle = handle;
    ctx.targetWindow = 0; // No window associated implies Memory DC
    ctx.isMemDC = true;
    ctx.textColor = 0x00000000;
    ctx.bkColor = 0x00FFFFFF;
    ctx.bkMode = 2; // OPAQUE
    ctx.selectedBitmap = 0;
    ctx.selectedBrush = 0xF000; // WHITE_BRUSH
    ctx.selectedPen = 0xF007; // BLACK_PEN
    ctx.selectedFont = 0xF00D; // SYSTEM_FONT
    ctx.selectedPalette = 0;

    s_deviceContexts[handle] = ctx;
    LOG_INFO << "[GDI32] CreateCompatibleDC -> dc=0x" << std::hex << handle << std::dec << std::endl;
    return (void*)(uintptr_t)handle;
}

int DeleteDC(void* hdc) {
    LOG_INFO << "[GDI32] DeleteDC(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t handle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(handle);
    if (it != s_deviceContexts.end()) {
        // A CS_OWNDC / CS_CLASSDC window's own DC: DeleteDC reports success
        // and the DC lives on until its window (or class) goes (XP).
        if (it->second.privateDisplayDC) return 1;
        // A common window DC (GetDC / GetWindowDC / BeginPaint) is really
        // deleted, as ReleaseDC would: user32 frees what it attached to it.
        if (it->second.targetWindow != 0 || it->second.isDisplayDC) {
            const uint32_t window = it->second.targetWindow;
            s_dcSaveStack.erase(handle);
            if (User32::ReleaseDC((HWND)(uintptr_t)window, hdc)) return 1;
            it = s_deviceContexts.find(handle);
            if (it == s_deviceContexts.end()) return 1;
        }
        s_dcSaveStack.erase(handle);
        s_deviceContexts.erase(it);
        return 1;
    }
    return 0; // Failed
}

// CreateDC's driver/device names, as XP takes them: with a driver, anything
// but a monitor's name ("\\.\DISPLAY1\Monitor0"); without one, the device
// must name an adapter ("\\.\DISPLAYn").
namespace {
bool IsDisplayAdapterName(const std::string& s) {
    static const char kPrefix[] = "\\\\.\\DISPLAY";
    const size_t n = sizeof(kPrefix) - 1;
    if (s.size() <= n) return false;
    for (size_t i = 0; i < n; ++i) if (std::toupper((unsigned char)s[i]) != kPrefix[i]) return false;
    for (size_t i = n; i < s.size(); ++i) if (!std::isdigit((unsigned char)s[i])) return false;
    return true;
}
bool IsDisplayMonitorName(const std::string& s) {
    static const char kPrefix[] = "\\\\.\\DISPLAY";
    const size_t n = sizeof(kPrefix) - 1;
    if (s.size() <= n) return false;
    for (size_t i = 0; i < n; ++i) if (std::toupper((unsigned char)s[i]) != kPrefix[i]) return false;
    return s.find('\\', n) != std::string::npos;
}
bool CreateDCNamesValid(bool haveDriver, const std::string& driver, bool haveDevice, const std::string& device) {
    if (haveDriver) return !IsDisplayMonitorName(driver);
    return haveDevice && IsDisplayAdapterName(device);
}
} // namespace

void* CreateDCA(const char* lpszDriver, const char* lpszDevice, const char* lpszOutput, const void* lpInitData) {
    LOG_INFO << "[GDI32] CreateDCA: Driver=" << (lpszDriver ? guest::read_string(lpszDriver) : "NULL") << " Device=" << (lpszDevice ? guest::read_string(lpszDevice) : "NULL") << std::endl;
    if (!CreateDCNamesValid(lpszDriver != nullptr, lpszDriver ? guest::read_string(lpszDriver) : std::string(),
                            lpszDevice != nullptr, lpszDevice ? guest::read_string(lpszDevice) : std::string()))
        return nullptr;
    return CreateDisplayDC();
}

void* CreateDisplayDC() {
    uint32_t handle = AllocDCHandle();
    
    GdiContext ctx;
    ctx.handle = handle;
    ctx.targetWindow = 0; // DISPLAY
    ctx.isDisplayDC = true;
    ctx.textColor = 0x00000000;
    ctx.bkColor = 0x00FFFFFF;
    ctx.bkMode = 2; // OPAQUE
    ctx.selectedFont = 0xF00D;
    ctx.selectedBrush = 0xF000;
    ctx.selectedPen = 0xF007;
    ctx.selectedPalette = 0;
    
    s_deviceContexts[handle] = ctx;
    return (void*)(uintptr_t)handle;
}

void* CreateICW(const wchar_t* lpszDriver, const wchar_t* lpszDevice, const wchar_t* lpszOutput, const void* lpdvmInit) {
    LOG_INFO << "[GDI32] CreateICW" << std::endl;
    return CreateDCW(lpszDriver, lpszDevice, lpszOutput, lpdvmInit);
}

void* CreateICA(const char* lpszDriver, const char* lpszDevice, const char* lpszOutput, const void* lpdvmInit) {
    LOG_INFO << "[GDI32] CreateICA: Driver=" << (lpszDriver ? guest::read_string(lpszDriver) : "NULL") << " Device=" << (lpszDevice ? guest::read_string(lpszDevice) : "NULL") << std::endl;
    return CreateDCA(lpszDriver, lpszDevice, lpszOutput, lpdvmInit);
}

void* CreateDCW(const wchar_t* lpszDriver, const wchar_t* lpszDevice, const wchar_t* lpszOutput, const void* lpInitData) {
    LOG_INFO << "[GDI32] CreateDCW(driver=0x" << std::hex << (uint32_t)(uintptr_t)lpszDriver << std::dec << ")" << std::endl;
    auto narrow = [](const wchar_t* w) {
        std::string out;
        const uint8_t* p = w ? guest::ptr((uintptr_t)w) : nullptr;
        for (size_t i = 0; p && i < 260; ++i) {
            const uint16_t c = (uint16_t)(p[i * 2] | (p[i * 2 + 1] << 8));
            if (!c) break;
            out += c < 0x80 ? (char)c : '?';
        }
        return out;
    };
    if (!CreateDCNamesValid(lpszDriver != nullptr, narrow(lpszDriver), lpszDevice != nullptr, narrow(lpszDevice)))
        return nullptr;
    return CreateDisplayDC();
}

int SaveDC(void* hdc) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        guest::set_last_error(ERROR_INVALID_HANDLE);
        return 0;
    }
    s_dcSaveStack[dcHandle].push_back(it->second);
    LOG_INFO << "[GDI32] SaveDC(hdc=0x" << std::hex << dcHandle << std::dec
             << ") -> depth=" << s_dcSaveStack[dcHandle].size() << std::endl;
    return (int)s_dcSaveStack[dcHandle].size();
}

int RestoreDC(void* hdc, int nSavedDC) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        guest::set_last_error(ERROR_INVALID_HANDLE);
        return 0;
    }
    auto& stack = s_dcSaveStack[dcHandle];
    if (stack.empty()) return 0;

    if (nSavedDC == 0) return 0;

    int targetIdx;
    if (nSavedDC > 0) {
        // Positive: absolute saved state index (1-based)
        if (nSavedDC > (int)stack.size()) return 0;
        targetIdx = nSavedDC - 1;
    } else {
        // Negative: relative (-1 = most recent, -2 = one before, etc.)
        int offset = -nSavedDC;
        if (offset > (int)stack.size()) return 0;
        targetIdx = (int)stack.size() - offset;
    }

    bool savedBoundsEnabled = it->second.boundsEnabled;
    bool savedBoundsSet = it->second.boundsSet;
    int savedBoundsL = it->second.boundsLeft, savedBoundsT = it->second.boundsTop;
    int savedBoundsR = it->second.boundsRight, savedBoundsB = it->second.boundsBottom;

    it->second = stack[targetIdx];
    it->second.boundsEnabled = savedBoundsEnabled;
    it->second.boundsSet = savedBoundsSet;
    it->second.boundsLeft = savedBoundsL;
    it->second.boundsTop = savedBoundsT;
    it->second.boundsRight = savedBoundsR;
    it->second.boundsBottom = savedBoundsB;
    // Remove all saved states at and above the restored one
    stack.resize(targetIdx);
    LOG_INFO << "[GDI32] RestoreDC(hdc=0x" << std::hex << dcHandle << std::dec
             << ", nSavedDC=" << nSavedDC << ") -> remaining=" << stack.size() << std::endl;
    return 1;
}

int GetDeviceCaps(void* hdc, int index) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.find(dcHandle) == s_deviceContexts.end()) {
        guest::set_last_error(ERROR_INVALID_HANDLE);
        return 0;
    }
    int ret = 0;
    
    // Get pixel dimensions from screen or forced settings
    int horzRes = User32::display_mode().width;
    int vertRes = User32::display_mode().height;
    // Follow the active DirectDraw display mode. A game in exclusive mode that
    // calls SetDisplayMode(w, h, 16) really does change the display on Windows,
    // so GDI reports that depth afterwards — and games size their framebuffer
    // writes from it (Mega Man X4 picks its blitter from
    // GetDeviceCaps(CreateIC("Display"), BITSPIXEL)). User32::display_mode().bpp is the same
    // value InitializeDirectDrawRendering stored, and stays 32 until a mode is
    // set, so this matches the desktop for games that never change modes.
    int bitsPixel = User32::display_mode().bpp > 0 ? User32::display_mode().bpp : 32;
    // Report real display driver capabilities: RC_BITBLT | RC_DI_BITMAP | RC_PALETTE |
    // RC_STRETCHBLT | RC_STRETCHDIB | RC_FLOODFILL | RC_SAVEBITMAP | RC_BITMAP64 |
    // RC_DIBTODEV | RC_BIGFONT. Half-Life refuses to start without RC_DIBTODEV.
    int rastCaps = 0x1 | 0x80 | 0x100 | 0x800 | 0x2000 | 0x1000 | 0x40 | 0x8 | 0x200 | 0x400;
    int sizePalette = 0;
    int numReserved = 0;
    

    // A guest-selected (not forced) palettised mode needs the palette caps too.
    if (bitsPixel <= 8 && sizePalette == 0) {
        sizePalette = 1 << bitsPixel;
        numReserved = 20;
    }
    
    // 640x480 fallback if screen dims not set
    if (horzRes <= 0) horzRes = 640;
    if (vertRes <= 0) vertRes = 480;
    
    // Physical size in mm: (pixels * 25.4) / DPI
    // 640px @ 96 DPI = 640 * 25.4 / 96 ≈ 169mm
    int logPixelsX = 96, logPixelsY = 96;
    int horzSize = (horzRes * 254) / (logPixelsX * 10);
    int vertSize = (vertRes * 254) / (logPixelsY * 10);
    
    // Indexes as in wingdi.h; values as XP's display driver reports them.
    switch (index) {
        case 0:   ret = 0x4000; break;         // DRIVERVERSION
        case 2:   ret = 1; break;              // TECHNOLOGY: DT_RASDISPLAY
        case 4:   ret = horzSize; break;       // HORZSIZE (mm)
        case 6:   ret = vertSize; break;       // VERTSIZE (mm)
        case 8:   ret = horzRes; break;        // HORZRES
        case 10:  ret = vertRes; break;        // VERTRES
        case 12:  ret = bitsPixel; break;      // BITSPIXEL
        case 14:  ret = 1; break;              // PLANES
        case 16:  ret = -1; break;             // NUMBRUSHES
        case 18:  ret = -1; break;             // NUMPENS
        case 20:  ret = 0; break;              // NUMMARKERS
        case 22:  ret = 0; break;              // NUMFONTS
        case 24:  ret = bitsPixel <= 8 ? 20 : -1; break; // NUMCOLORS: the static colours on a palette display
        case 26:  ret = 0; break;              // PDEVICESIZE
        case 28:  ret = 0x1FF; break;          // CURVECAPS: circles, pie, chord, ellipses, wide, styled, wide styled, interiors, round rect
        case 30:  ret = 0xFE; break;           // LINECAPS: polyline, marker, polymarker, wide, styled, wide styled, interiors
        case 32:  ret = 0xFF; break;           // POLYGONALCAPS: polygon, rectangle, winding, scanline, wide, styled, wide styled, interiors
        case 34:  ret = 0x7E07; break;         // TEXTCAPS
        case 36:  ret = 1; break;              // CLIPCAPS: CP_RECTANGLE
        case 38:  ret = rastCaps; break;       // RASTERCAPS
        case 40:  ret = 36; break;             // ASPECTX
        case 42:  ret = 36; break;             // ASPECTY
        case 44:  ret = 51; break;             // ASPECTXY
        case 88:  ret = logPixelsX; break;     // LOGPIXELSX
        case 90:  ret = logPixelsY; break;     // LOGPIXELSY
        case 104: ret = sizePalette; break;    // SIZEPALETTE
        case 106: ret = numReserved; break;    // NUMRESERVED
        case 108: ret = bitsPixel <= 8 ? 18 : 24; break; // COLORRES
        case 110: case 111: case 112: case 113: // PHYSICALWIDTH/HEIGHT, PHYSICALOFFSETX/Y: printers only
        case 114: case 115: ret = 0; break;    // SCALINGFACTORX/Y: printers only
        case 116: ret = 60; break;             // VREFRESH (Hz)
        case 117: ret = vertRes; break;        // DESKTOPVERTRES
        case 118: ret = horzRes; break;        // DESKTOPHORZRES
        case 119: ret = 0; break;              // BLTALIGNMENT
        case 120: ret = bitsPixel > 8 ? 0x37 : 0; break; // SHADEBLENDCAPS: const/pixel/premult alpha, gradient rect/triangle
        case 121: ret = 2; break;              // COLORMGMTCAPS: CM_GAMMA_RAMP
        default: ret = 0; break;
    }
    
    if (ret != 0 || index <= 108) {
        LOG_INFO << "[GDI32] GetDeviceCaps(" << index << ") -> " << ret << std::endl;
    }
    return ret;
}

int GetDCOrgEx(void* hdc, void* lpPoint) {
    
    uint32_t hdcVal = (uint32_t)(uintptr_t)hdc;
    LOG_INFO << "[GDI32] GetDCOrgEx(hdc=0x" << std::hex << hdcVal << std::dec << ")" << std::endl;
    
    // A window DC's origin is its window's client area in screen coordinates;
    // memory and screen DCs sit at (0,0). QuickTime subtracts this from window
    // positions to aim its viewport; a constant (0,0) sent frames off-screen.
    int32_t x = 0, y = 0;
    auto it = s_deviceContexts.find(hdcVal);
    if (it != s_deviceContexts.end() && it->second.targetWindow) {
        static uint32_t s_scratch = guest::alloc(8);
        if (s_scratch) {
            guest::wr32(s_scratch, 0);
            guest::wr32(s_scratch + 4, 0);
            if (User32::ClientToScreen((void*)(uintptr_t)it->second.targetWindow, (void*)(uintptr_t)s_scratch)) {
                x = (int32_t)guest::rd32(s_scratch);
                y = (int32_t)guest::rd32(s_scratch + 4);
            }
        }
    }
    if (lpPoint) {
        uint8_t* ptr = guest::ptr((uintptr_t)lpPoint);
        if (ptr) {
            *(int32_t*)(ptr + 0) = x;
            *(int32_t*)(ptr + 4) = y;
        }
    }
    return 1; // TRUE - success
}

uint32_t GetObjectType(void* h) {
    uint32_t handle = (uint32_t)(uintptr_t)h;
    if (auto it = s_deviceContexts.find(handle); it != s_deviceContexts.end())
        return it->second.isMemDC ? 10 : 3; // OBJ_MEMDC : OBJ_DC
    if (auto penIt = s_pens.find(handle); penIt != s_pens.end())
        return penIt->second.isExt ? 11u : 1u;    // OBJ_EXTPEN : OBJ_PEN
    if (s_brushes.count(handle)) return 2;        // OBJ_BRUSH
    if (s_fonts.count(handle)) return 6;          // OBJ_FONT
    if (s_bitmaps.count(handle) || handle == 0x2FFF) return 7; // OBJ_BITMAP (0x2FFF: stock 1x1 mono)
    if (s_palettes.count(handle)) return 5;       // OBJ_PAL
    if (IsGdiRegion(handle)) return 8;            // OBJ_REGION
    if (handle >= 0xF000 && handle <= 0xF015) {
        uint32_t idx = handle - 0xF000;
        if (idx <= 5 || idx == 18) return 2;      // stock brushes / DC_BRUSH
        if ((idx >= 6 && idx <= 8) || idx == 19) return 1; // stock pens / DC_PEN
        if ((idx >= 10 && idx <= 14) || idx == 16 || idx == 17) return 6; // stock fonts
        if (idx == 15) return 5;                  // DEFAULT_PALETTE
        if (idx == 21) return 7;                  // DEFAULT_BITMAP
    }
    return 0;
}

uint32_t GetLayout(void* hdc) {
    LOG_INFO << "[GDI32] GetLayout(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle)) {
        return s_deviceContexts[dcHandle].layout;
    }
    return 0; // LAYOUT_LTR
}

uint32_t SetLayout(void* hdc, uint32_t l) {
    LOG_INFO << "[GDI32] SetLayout(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", layout=0x" << l << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0xFFFFFFFF; // GDI_ERROR
    uint32_t old = it->second.layout;
    it->second.layout = l;
    if (l & 1) { // LAYOUT_RTL switches map mode to MM_ANISOTROPIC
        it->second.mapMode = 8;
    }
    return old;
}

uint32_t GdiSetBatchLimit(uint32_t limit) {
    // GdiSetBatchLimit sets the limit for the number of GDI commands batched before sending to the driver.
    // For compatibility, we'll just return a success value. The batch limit doesn't really matter in our emulation.
    LOG_INFO << "[GDI32] GdiSetBatchLimit(0x" << std::hex << limit << std::dec << ")" << std::endl;
    return limit > 0 ? limit : 1; // Return the limit we "set" (or a minimum of 1)
}

uint32_t GdiFlush() {
    // GdiFlush flushes the current batch of GDI drawing commands.
    // In our emulation there is no real batch queue, so we immediately return TRUE.
    LOG_INFO << "[GDI32] GdiFlush()" << std::endl;
    return 1; // TRUE - batch queue is empty / flush succeeded
}

void* GetCurrentObject(void* hdc, uint32_t uObjectType) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return nullptr;

    // OBJ_* values from WinGDI.h
    switch (uObjectType) {
        case 1: return (void*)(uintptr_t)it->second.selectedPen;     // OBJ_PEN
        case 2: return (void*)(uintptr_t)it->second.selectedBrush;   // OBJ_BRUSH
        case 5: return (void*)(uintptr_t)(it->second.selectedPalette ? it->second.selectedPalette : 0xF00F); // OBJ_PAL
        case 6: return (void*)(uintptr_t)it->second.selectedFont;    // OBJ_FONT
        case 7: // OBJ_BITMAP
            if (it->second.selectedBitmap) return (void*)(uintptr_t)it->second.selectedBitmap;
            // A display DC's surface is not the stock 1x1 bitmap; XP hands out a
            // handle that GetObject rejects.
            return (void*)(uintptr_t)((it->second.isDisplayDC && !it->second.isMemDC) ? 0x2FFE : 0x2FFF);
        default: return nullptr;
    }
}

int SetBkMode(void* hdc, int mode) {
    LOG_INFO << "[GDI32] SetBkMode(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", mode=" << mode << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        guest::set_last_error(ERROR_INVALID_HANDLE);
        return 0;
    }
    
    int oldMode = it->second.bkMode;
    it->second.bkMode = mode;
    return oldMode;
}

int GetBkMode(void* hdc) {
    LOG_INFO << "[GDI32] GetBkMode(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle)) {
        return s_deviceContexts[dcHandle].bkMode;
    }
    return 1; // TRANSPARENT default often 1 or 2
}

uint32_t SetTextColor(void* hdc, uint32_t color) {
    LOG_INFO << "[GDI32] SetTextColor(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", color=0x" << color << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        guest::set_last_error(ERROR_INVALID_HANDLE);
        return 0;
    }
    
    uint32_t oldColor = it->second.textColor;
    it->second.textColor = color;
    return oldColor;
}

uint32_t GetTextColor(void* hdc) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    return (it != s_deviceContexts.end()) ? it->second.textColor : 0;
}

uint32_t SetTextAlign(void* hdc, uint32_t align) {
    LOG_INFO << "[GDI32] SetTextAlign(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", align=0x" << align << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        guest::set_last_error(ERROR_INVALID_HANDLE);
        return 0;
    }
    
    uint32_t oldAlign = it->second.textAlign;
    it->second.textAlign = align;
    return oldAlign;
}

uint32_t GetTextAlign(void* hdc) {
    LOG_INFO << "[GDI32] GetTextAlign(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle)) {
        return s_deviceContexts[dcHandle].textAlign;
    }
    return 0;
}

uint32_t SetBkColor(void* hdc, uint32_t crColor) {
    LOG_INFO << "[GDI32] SetBkColor(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", color=0x" << crColor << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    uint32_t old = 0xFFFFFF;
    if (s_deviceContexts.count(dcHandle)) {
        old = s_deviceContexts[dcHandle].bkColor;
        s_deviceContexts[dcHandle].bkColor = crColor;
    }
    return old;
}

uint32_t GetBkColor(void* hdc) {
    LOG_INFO << "[GDI32] GetBkColor(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle)) {
        return s_deviceContexts[dcHandle].bkColor;
    }
    return 0xFFFFFFFF; // CLR_INVALID
}

int SetTextCharacterExtra(void* hdc, int nCharExtra) {
    LOG_INFO << "[GDI32] SetTextCharacterExtra(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", nCharExtra=" << nCharExtra << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0x8000000;
    int prev = it->second.textCharExtra;
    it->second.textCharExtra = nCharExtra;
    return prev;
}

int GetTextCharacterExtra(void* hdc) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0x8000000; // ReactOS: no SetLastError, sentinel INT_MIN
    return it->second.textCharExtra;
}

int SetROP2(void* hdc, int rop2) {
    LOG_INFO << "[GDI32] SetROP2(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", rop2=" << rop2 << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it != s_deviceContexts.end()) {
        int old = it->second.rop2;
        it->second.rop2 = rop2;
        return old;
    }
    return 0; // Failure
}

int GetROP2(void* hdc) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    return (it != s_deviceContexts.end()) ? it->second.rop2 : 0;
}

int SetMapMode(void* hdc, int iMode) {
    LOG_INFO << "[GDI32] SetMapMode(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", mode=" << std::dec << iMode << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;

    auto& ctx = it->second;
    int prev = ctx.mapMode;
    if (iMode < 1 || iMode > 8) return 0;

    // MM_ISOTROPIC and MM_ANISOTROPIC keep current extents if already in that mode?
    // Windows: switching to MM_ISOTROPIC sets extents like MM_LOMETRIC; MM_ANISOTROPIC keeps current extents.
    int horzRes = 0, vertRes = 0, horzSize = 0, vertSize = 0;
    GetDCDisplayMetrics(horzRes, vertRes, horzSize, vertSize);

    switch (iMode) {
        case 1: // MM_TEXT
            ctx.windowExtX = 1;
            ctx.windowExtY = 1;
            ctx.viewportExtX = 1;
            ctx.viewportExtY = 1;
            break;
        case 2: // MM_LOMETRIC (0.1 mm)
        case 7: // MM_ISOTROPIC (initialized like MM_LOMETRIC)
            ctx.windowExtX = horzSize * 10;
            ctx.windowExtY = vertSize * 10;
            ctx.viewportExtX = horzRes;
            ctx.viewportExtY = -vertRes;
            break;
        case 3: // MM_HIMETRIC (0.01 mm)
            ctx.windowExtX = horzSize * 100;
            ctx.windowExtY = vertSize * 100;
            ctx.viewportExtX = horzRes;
            ctx.viewportExtY = -vertRes;
            break;
        case 4: // MM_LOENGLISH (0.01 inch)
            ctx.windowExtX = (horzSize * 1000) / 254;
            ctx.windowExtY = (vertSize * 1000) / 254;
            ctx.viewportExtX = horzRes;
            ctx.viewportExtY = -vertRes;
            break;
        case 5: // MM_HIENGLISH (0.001 inch)
            ctx.windowExtX = (horzSize * 10000) / 254;
            ctx.windowExtY = (vertSize * 10000) / 254;
            ctx.viewportExtX = horzRes;
            ctx.viewportExtY = -vertRes;
            break;
        case 6: // MM_TWIPS (1/1440 inch)
            ctx.windowExtX = (horzSize * 14400) / 254;
            ctx.windowExtY = (vertSize * 14400) / 254;
            ctx.viewportExtX = horzRes;
            ctx.viewportExtY = -vertRes;
            break;
        case 8: // MM_ANISOTROPIC
            break;
    }
    ctx.mapMode = (ctx.layout & 1) ? 8 : iMode;
    return prev;
}

int GetMapMode(void* hdc) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    return (it != s_deviceContexts.end()) ? it->second.mapMode : 1; // MM_TEXT
}

int SetPolyFillMode(void* hdc, int iPolyFillMode) {
    LOG_INFO << "[GDI32] SetPolyFillMode(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", mode=" << iPolyFillMode << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle)) {
         s_deviceContexts[dcHandle].polyFillMode = iPolyFillMode;
    }
    return 1;
}

int GetPolyFillMode(void* hdc) {
    LOG_INFO << "[GDI32] GetPolyFillMode(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.count(dcHandle)) {
        return s_deviceContexts[dcHandle].polyFillMode;
    }
    return 1;
}

int SetStretchBltMode(void* hdc, int mode) {
    LOG_INFO << "[GDI32] SetStretchBltMode(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", mode=" << mode << ")" << std::endl;
    auto it = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (it == s_deviceContexts.end()) return 0;
    if (mode < 1 || mode > 4) return 0;
    int prev = it->second.stretchBltMode;
    it->second.stretchBltMode = mode;
    return prev;
}

int GetStretchBltMode(void* hdc) {
    LOG_INFO << "[GDI32] GetStretchBltMode(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    auto it = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    return (it != s_deviceContexts.end()) ? it->second.stretchBltMode : 0;
}

int SetGraphicsMode(void* hdc, int iMode) {
    LOG_INFO << "[GDI32] SetGraphicsMode(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", mode=" << iMode << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (iMode != 1 && iMode != 2) return 0; // GM_COMPATIBLE=1, GM_ADVANCED=2
    int prev = it->second.graphicsMode;
    it->second.graphicsMode = iMode;
    return prev;
}

int GetGraphicsMode(void* hdc) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    return it->second.graphicsMode;
}

static bool ReadGuestXForm(const void* lpxf, float out[6]) {
    if (!lpxf) return false;
    uintptr_t addr = (uintptr_t)lpxf;
    for (int i = 0; i < 6; ++i) {
        uint32_t bits = guest::rd32(addr + i * 4);
        std::memcpy(&out[i], &bits, 4);
    }
    return true;
}

static void WriteGuestXForm(void* lpxf, const float in[6]) {
    if (!lpxf) return;
    uintptr_t addr = (uintptr_t)lpxf;
    for (int i = 0; i < 6; ++i) {
        uint32_t bits = 0;
        std::memcpy(&bits, &in[i], 4);
        guest::wr32(addr + i * 4, bits);
    }
}

int ModifyWorldTransform(void* hdc, const void* lpxf, uint32_t mode) {
    LOG_INFO << "[GDI32] ModifyWorldTransform(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", mode=0x" << mode << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    auto& ctx = it->second;

    if (mode == 1) { // MWT_IDENTITY
        ctx.worldTransform[0] = 1.0f; ctx.worldTransform[1] = 0.0f;
        ctx.worldTransform[2] = 0.0f; ctx.worldTransform[3] = 1.0f;
        ctx.worldTransform[4] = 0.0f; ctx.worldTransform[5] = 0.0f;
        return 1;
    }

    if (ctx.graphicsMode != 2) return 0; // GM_ADVANCED required
    float xf[6];
    if (!ReadGuestXForm(lpxf, xf)) return 0;
    float det = xf[0] * xf[3] - xf[1] * xf[2];
    if (det == 0.0f) return 0;

    if (mode == 4) { // MWT_SET
        std::memcpy(ctx.worldTransform, xf, sizeof(xf));
        return 1;
    }

    float cur[6];
    std::memcpy(cur, ctx.worldTransform, sizeof(cur));
    const float* a = (mode == 2) ? xf : cur;  // MWT_LEFTMULTIPLY: xf * cur
    const float* b = (mode == 2) ? cur : xf;  // MWT_RIGHTMULTIPLY: cur * xf
    if (mode != 2 && mode != 3) return 0;

    ctx.worldTransform[0] = a[0] * b[0] + a[1] * b[2];
    ctx.worldTransform[1] = a[0] * b[1] + a[1] * b[3];
    ctx.worldTransform[2] = a[2] * b[0] + a[3] * b[2];
    ctx.worldTransform[3] = a[2] * b[1] + a[3] * b[3];
    ctx.worldTransform[4] = a[4] * b[0] + a[5] * b[2] + b[4];
    ctx.worldTransform[5] = a[4] * b[1] + a[5] * b[3] + b[5];
    return 1;
}

int SetWorldTransform(void* hdc, const void* lpxf) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (it->second.graphicsMode != 2) return 0; // GM_ADVANCED
    float xf[6];
    if (!ReadGuestXForm(lpxf, xf)) return 0;
    float det = xf[0] * xf[3] - xf[1] * xf[2];
    if (det == 0.0f) return 0;
    std::memcpy(it->second.worldTransform, xf, sizeof(xf));
    return 1;
}

int GetWorldTransform(void* hdc, void* lpxf) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end() || !lpxf) return 0;
    WriteGuestXForm(lpxf, it->second.worldTransform);
    return 1;
}

int GetMiterLimit(void* hdc, void* peLimit) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        guest::set_last_error(ERROR_INVALID_HANDLE);
        return 0;
    }
    if (!peLimit) return 0;
    uint32_t bits = 0;
    std::memcpy(&bits, &it->second.miterLimit, 4);
    guest::wr32((uintptr_t)peLimit, bits);
    return 1;
}

int SetMiterLimit(void* hdc, uint32_t eNewLimitBits, void* peOldLimit) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        guest::set_last_error(ERROR_INVALID_HANDLE);
        return 0;
    }
    float eNewLimit = 0.0f;
    std::memcpy(&eNewLimit, &eNewLimitBits, 4);
    if (eNewLimit < 1.0f) return 0;
    if (peOldLimit) {
        uint32_t oldBits = 0;
        std::memcpy(&oldBits, &it->second.miterLimit, 4);
        guest::wr32((uintptr_t)peOldLimit, oldBits);
    }
    it->second.miterLimit = eNewLimit;
    return 1;
}

uint32_t GetBoundsRect(void* hdc, void* lprect, uint32_t flags) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    auto& ctx = it->second;

    if (!lprect) {
        if (flags & 1u) { // DCB_RESET
            ctx.boundsSet = false;
            ctx.boundsLeft = ctx.boundsTop = ctx.boundsRight = ctx.boundsBottom = 0;
        }
        return 0;
    }

    uint32_t ret = ctx.boundsSet ? 3u : 1u; // DCB_SET (3) or DCB_RESET (1)
    if (ctx.boundsSet) {
        int32_t l = ctx.boundsLeft, t = ctx.boundsTop, r = ctx.boundsRight, b = ctx.boundsBottom;
        int w = 0, h = 0;
        if (GetDCBoundsTargetSize(ctx, w, h) && w > 0 && h > 0) {
            if (l < 0) l = 0;
            if (t < 0) t = 0;
            if (r > w) r = w;
            if (b > h) b = h;
        }
        TransformDPtoLP(ctx, l, t);
        TransformDPtoLP(ctx, r, b);
        guest::wr32((uintptr_t)lprect + 0, (uint32_t)l);
        guest::wr32((uintptr_t)lprect + 4, (uint32_t)t);
        guest::wr32((uintptr_t)lprect + 8, (uint32_t)r);
        guest::wr32((uintptr_t)lprect + 12, (uint32_t)b);
    } else {
        guest::wr32((uintptr_t)lprect + 0, 0);
        guest::wr32((uintptr_t)lprect + 4, 0);
        guest::wr32((uintptr_t)lprect + 8, 0);
        guest::wr32((uintptr_t)lprect + 12, 0);
    }

    if (flags & 1u) { // DCB_RESET
        ctx.boundsSet = false;
        ctx.boundsLeft = ctx.boundsTop = ctx.boundsRight = ctx.boundsBottom = 0;
    }
    return ret;
}

uint32_t SetBoundsRect(void* hdc, const void* lprect, uint32_t flags) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    auto& ctx = it->second;

    uint32_t prev = (ctx.boundsSet ? 3u : 1u) | (ctx.boundsEnabled ? 4u : 8u);

    if (flags & 1u) { // DCB_RESET
        ctx.boundsSet = false;
        ctx.boundsLeft = ctx.boundsTop = ctx.boundsRight = ctx.boundsBottom = 0;
    }

    if ((flags & 2u) && lprect) { // DCB_ACCUMULATE
        int32_t l = (int32_t)guest::rd32((uintptr_t)lprect + 0);
        int32_t t = (int32_t)guest::rd32((uintptr_t)lprect + 4);
        int32_t r = (int32_t)guest::rd32((uintptr_t)lprect + 8);
        int32_t b = (int32_t)guest::rd32((uintptr_t)lprect + 12);
        TransformLPtoDP(ctx, l, t);
        TransformLPtoDP(ctx, r, b);
        if (l < r && t < b) {
            if (!ctx.boundsSet) {
                ctx.boundsLeft = l; ctx.boundsTop = t;
                ctx.boundsRight = r; ctx.boundsBottom = b;
                ctx.boundsSet = true;
            } else {
                if (l < ctx.boundsLeft) ctx.boundsLeft = l;
                if (t < ctx.boundsTop) ctx.boundsTop = t;
                if (r > ctx.boundsRight) ctx.boundsRight = r;
                if (b > ctx.boundsBottom) ctx.boundsBottom = b;
            }
        }
    }

    if (flags & 4u) ctx.boundsEnabled = true;       // DCB_ENABLE
    else if (flags & 8u) ctx.boundsEnabled = false; // DCB_DISABLE

    return prev;
}

int SetColorAdjustment(void* hdc, const void* lpca) {
    LOG_INFO << "[GDI32] SetColorAdjustment(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", lpca=0x" << (uint32_t)(uintptr_t)lpca << std::dec << ")" << std::endl;
    return 1;
}

uint32_t SetMapperFlags(void* hdc, uint32_t dwFlag) {
    LOG_INFO << "[GDI32] SetMapperFlags(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", flags=0x" << dwFlag << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0xFFFFFFFF; // GDI_ERROR
    uint32_t prev = it->second.mapperFlags;
    it->second.mapperFlags = dwFlag;
    return prev;
}

int SetArcDirection(void* hdc, int iArcDirection) {
    LOG_INFO << "[GDI32] SetArcDirection(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << std::dec << ", dir=" << iArcDirection << ")" << std::endl;
    auto it = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (it == s_deviceContexts.end() || (iArcDirection != 1 && iArcDirection != 2)) return 0;
    int prev = it->second.arcDirection;
    it->second.arcDirection = iArcDirection;
    return prev;
}

int GetArcDirection(void* hdc) {
    auto it = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    return it != s_deviceContexts.end() ? it->second.arcDirection : 0;
}

int SetTextJustification(void* hdc, int nBreakExtra, int nBreakCount) {
    LOG_INFO << "[GDI32] SetTextJustification(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << std::dec << ", breakExtra=" << nBreakExtra << ", breakCount=" << nBreakCount << ")" << std::endl;
    auto it = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (it == s_deviceContexts.end()) return 0;
    // Wine NtGdiSetTextJustification: the extra is spread over the break
    // characters, the remainder one pixel at a time from the first.
    if (!nBreakExtra) nBreakCount = 0;
    if (nBreakCount > 0) {
        it->second.breakExtra = nBreakExtra / nBreakCount;
        it->second.breakRem = nBreakExtra - nBreakCount * it->second.breakExtra;
    } else {
        it->second.breakExtra = it->second.breakRem = 0;
    }
    return 1;
}

// Pixel formats and SwapBuffers belong to an OpenGL layer, which flatlift does not have.

int GetICMProfileA(void* hdc, uint32_t* pBufSize, char* pszFilename) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end() || !pBufSize) return 0;
    const std::string& prof = it->second.icmProfile;
    uint32_t needed = (uint32_t)prof.size() + 1;
    uint32_t avail = guest::rd32((uintptr_t)pBufSize);
    guest::wr32((uintptr_t)pBufSize, needed);
    if (!pszFilename) return 0;
    if (avail < needed) {
        guest::set_last_error(122); // ERROR_INSUFFICIENT_BUFFER
        return 0;
    }
    char* dst = (char*)guest::ptr((uintptr_t)pszFilename);
    if (!dst) return 0;
    memcpy(dst, prof.c_str(), needed);
    return 1;
}

int GetICMProfileW(void* hdc, uint32_t* pBufSize, wchar_t* pszFilename) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end() || !pBufSize) return 0;
    const std::string& prof = it->second.icmProfile;
    uint32_t needed = (uint32_t)prof.size() + 1;
    uint32_t avail = guest::rd32((uintptr_t)pBufSize);
    guest::wr32((uintptr_t)pBufSize, needed);
    if (!pszFilename) return 0;
    if (avail < needed) {
        guest::set_last_error(122); // ERROR_INSUFFICIENT_BUFFER
        return 0;
    }
    uint16_t* dst = (uint16_t*)guest::ptr((uintptr_t)pszFilename);
    if (!dst) return 0;
    for (uint32_t i = 0; i < needed; ++i) {
        dst[i] = (uint16_t)(uint8_t)prof[i];
    }
    return 1;
}

int SetICMMode(void* hdc, int mode) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    if (mode == 3) return it->second.icmMode; // ICM_QUERY
    if (mode != 1 && mode != 2) return 0;     // ICM_OFF=1, ICM_ON=2
    int prev = it->second.icmMode;
    it->second.icmMode = mode;
    return prev;
}

int SetICMProfileA(void* hdc, const char* lpFileName) {
    if (!lpFileName) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        guest::set_last_error(6); // ERROR_INVALID_HANDLE
        return 0;
    }
    const char* s = (const char*)guest::ptr((uintptr_t)lpFileName);
    if (!s || !s[0]) {
        guest::set_last_error(87);
        return 0;
    }
    it->second.icmProfile = s;
    return 1;
}

int SetICMProfileW(void* hdc, const wchar_t* lpFileName) {
    if (!lpFileName) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) {
        guest::set_last_error(6); // ERROR_INVALID_HANDLE
        return 0;
    }
    std::string prof;
    const uint16_t* w = (const uint16_t*)guest::ptr((uintptr_t)lpFileName);
    if (!w) {
        guest::set_last_error(87);
        return 0;
    }
    for (int i = 0; i < 260; ++i) {
        uint16_t ch = w[i];
        if (ch == 0) break;
        prof.push_back((char)(ch & 0xFF));
    }
    if (prof.empty()) {
        guest::set_last_error(87);
        return 0;
    }
    it->second.icmProfile = prof;
    return 1;
}

int EnumICMProfilesA(void* hdc, void* lpProc, int32_t lParam) {
    (void)lParam;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.find(dcHandle) == s_deviceContexts.end() || !lpProc) return -1;
    return -1;
}

int EnumICMProfilesW(void* hdc, void* lpProc, int32_t lParam) {
    (void)lParam;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    if (s_deviceContexts.find(dcHandle) == s_deviceContexts.end() || !lpProc) return -1;
    return -1;
}

uint32_t GetDCPenColor(void* hdc) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) { guest::set_last_error(ERROR_INVALID_PARAMETER); return CLR_INVALID; }
    return it->second.dcPenColor;
}

uint32_t GetDCBrushColor(void* hdc) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) { guest::set_last_error(ERROR_INVALID_PARAMETER); return CLR_INVALID; }
    return it->second.dcBrushColor;
}

uint32_t SetDCBrushColor(void* hdc, uint32_t crColor) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) { guest::set_last_error(ERROR_INVALID_PARAMETER); return CLR_INVALID; }
    uint32_t prev = it->second.dcBrushColor;
    it->second.dcBrushColor = crColor;
    return prev;
}

uint32_t SetDCPenColor(void* hdc, uint32_t crColor) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) { guest::set_last_error(ERROR_INVALID_PARAMETER); return CLR_INVALID; }
    uint32_t prev = it->second.dcPenColor;
    it->second.dcPenColor = crColor;
    return prev;
}

int SetMetaRgn(void* hdc) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0; // REGION_ERROR
    auto& ctx = it->second;
    if (ctx.hasAppClipRegion) {
        if (!ctx.hasMetaRegion) {
            ctx.hasMetaRegion = true;
            ctx.metaLeft = ctx.clipLeft;
            ctx.metaTop = ctx.clipTop;
            ctx.metaRight = ctx.clipRight;
            ctx.metaBottom = ctx.clipBottom;
        } else {
            ctx.metaLeft = std::max(ctx.metaLeft, ctx.clipLeft);
            ctx.metaTop = std::max(ctx.metaTop, ctx.clipTop);
            ctx.metaRight = std::min(ctx.metaRight, ctx.clipRight);
            ctx.metaBottom = std::min(ctx.metaBottom, ctx.clipBottom);
            if (ctx.metaLeft > ctx.metaRight) ctx.metaLeft = ctx.metaRight;
            if (ctx.metaTop > ctx.metaBottom) ctx.metaTop = ctx.metaBottom;
        }
        ctx.hasAppClipRegion = false;
    }
    if (!ctx.hasMetaRegion) return 2; // SIMPLEREGION
    return (ctx.metaLeft >= ctx.metaRight || ctx.metaTop >= ctx.metaBottom) ? 1 : 2;
}

} // namespace Gdi32
