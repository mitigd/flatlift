// Description: System metrics, timers, hooks, DDE, clipboard, display, misc stubs
#include "user32_internal.hpp"
#include "ResourceLang.h"
#include "Common/ClassicNonClient.h"
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <cwctype>
#include <deque>
#include <unordered_set>
#include <algorithm>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>

// ============================================================

namespace User32 {
static uint32_t s_ddeNextInst     = 1;
static uint32_t s_ddeNextStrHandle = 0xDD010000;

struct ScrollState {
    int minPos = 0;
    int maxPos = 100;
    int pos = 0;
    int page = 0;
    bool visible = true;
};

static std::map<uint32_t, std::map<int, ScrollState>> s_scrollStates;
static std::unordered_map<std::wstring, uint32_t> s_registeredWindowMessagesW;
static std::unordered_map<uint32_t, std::wstring> s_registeredWindowMessageNames;

// RegisterWindowMessage IDs are system-wide on Windows: two processes that
// register the same name (case-insensitively) get the same ID and talk with it.
// Each guest process here runs its own host, so the ID comes from the name
// itself; a collision inside one process moves on to the next free ID.
static uint32_t RegisterWindowMessageName(const std::wstring& rawName) {
    std::wstring name = rawName;
    for (wchar_t& c : name) c = (wchar_t)towupper(c);
    auto it = s_registeredWindowMessagesW.find(name);
    if (it != s_registeredWindowMessagesW.end()) return it->second;
    uint32_t hash = 2166136261u;
    for (wchar_t c : name) { hash ^= (uint16_t)c; hash *= 16777619u; }
    uint32_t id = 0xC000 + hash % 0x4000;
    while (s_registeredWindowMessageNames.count(id)) id = 0xC000 + (id - 0xC000 + 1) % 0x4000;
    s_registeredWindowMessagesW[name] = id;
    s_registeredWindowMessageNames[id] = name;
    LOG_INFO << "[User32] RegisterWindowMessage '" << std::string(name.begin(), name.end())
             << "' -> 0x" << std::hex << id << std::dec << std::endl;
    return id;
}


int SetTimer(void* hWnd, uint32_t nIDEvent, uint32_t uElapse, uint32_t lpTimerFunc) {
    std::lock_guard<std::recursive_mutex> lock(s_timerMutex);
    // Windows clamps SetTimer intervals to [USER_TIMER_MINIMUM (10ms), USER_TIMER_MAXIMUM].
    // A 1ms timer otherwise fires on every PeekMessage pass and starves OnIdle loops.
    constexpr uint32_t kUserTimerMinimum = 10;
    constexpr uint32_t kUserTimerMaximum = 0x7FFFFFFF;
    if (uElapse < kUserTimerMinimum) uElapse = kUserTimerMinimum;
    else if (uElapse > kUserTimerMaximum) uElapse = kUserTimerMaximum;

    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    uint32_t timerId = nIDEvent;
    
    // If nIDEvent is 0, generate a new timer ID
    if (timerId == 0) {
        timerId = s_nextTimerId++;
    }
    
    // Check if timer already exists to update it
    for (auto& timer : s_timers) {
        if (timer.windowHandle == hwnd && timer.id == timerId) {
            timer.interval = uElapse;
            timer.timerFunc = lpTimerFunc;
            timer.lastTick = GetGuestTickCount();
            return timerId;
        }
    }
    
    // Create new timer
    Timer t;
    t.id = timerId;
    t.windowHandle = hwnd;
    t.interval = uElapse;
    t.timerFunc = lpTimerFunc;
    t.lastTick = GetGuestTickCount();
    s_timers.push_back(t);

    return timerId;
}

int KillTimer(void* hWnd, uint32_t uIDEvent) {
    std::lock_guard<std::recursive_mutex> lock(s_timerMutex);
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    
    for (auto it = s_timers.begin(); it != s_timers.end(); ++it) {
        if (it->windowHandle == hwnd && it->id == uIDEvent) {
            s_timers.erase(it);
            return 1;
        }
    }
    return 0; // Timer not found
}

// NONCLIENTMETRICSA/W as XP fills it with the Windows Classic theme. cbSize
// must be XP's structure size (340 / 500 bytes; Vista's iPaddedBorderWidth
// member is not part of it). Fonts: Tahoma 8 pt, bold for the captions.
static bool FillClassicNonClientMetrics(uint8_t* ncm, bool wide) {
    using namespace ClassicNc;
    const uint32_t size = wide ? 500u : 340u;
    const uint32_t lf = wide ? 92u : 60u; // sizeof(LOGFONTW/A)
    if (*(uint32_t*)ncm != size) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return false;
    }
    memset(ncm + 4, 0, size - 4);
    auto putInt = [&](uint32_t off, int32_t v) { memcpy(ncm + off, &v, 4); };
    auto putFont = [&](uint32_t off, int weight) {
        putInt(off + 0, -11);        // lfHeight: 8 pt at 96 DPI
        putInt(off + 16, weight);    // lfWeight
        ncm[off + 23] = 0;           // lfCharSet: ANSI_CHARSET
        const char* face = "Tahoma";
        for (size_t i = 0; face[i]; i++) {
            if (wide) { ncm[off + 28 + 2 * i] = (uint8_t)face[i]; ncm[off + 29 + 2 * i] = 0; }
            else ncm[off + 28 + i] = (uint8_t)face[i];
        }
    };
    putInt(4, kBorderWidth);
    putInt(8, kScrollWidth);
    putInt(12, kScrollHeight);
    putInt(16, kCaptionWidth);
    putInt(20, kCaptionHeight);
    uint32_t off = 24;
    putFont(off, 700); off += lf;            // lfCaptionFont
    putInt(off, kSmCaptionWidth); off += 4;
    putInt(off, kSmCaptionHeight); off += 4;
    putFont(off, 700); off += lf;            // lfSmCaptionFont
    putInt(off, kMenuWidth); off += 4;
    putInt(off, kMenuHeight); off += 4;
    putFont(off, 400); off += lf;            // lfMenuFont
    putFont(off, 400); off += lf;            // lfStatusFont
    putFont(off, 400);                       // lfMessageFont
    return true;
}

// The work area (SPI_GETWORKAREA): the screen above Destiny's taskbar.
// Windows are laid out on the host desktop, which is clamped up to the SDL
// window (1280x960) even when the guest mode is 640x480. MFC CenterWindow
// clamps into this rect; reporting the smaller guest mode pinned tall dialogs
// to y=0.  With the taskbar hidden there is no reserved strip: the work area
// is the whole screen.
static int ReservedTaskbarHeight() {
    return s_desktop ? s_desktop->TaskbarHeight()
                                : Desktop::kTaskbarHeight;
}

static void GetWorkArea(int& w, int& h) {
    w = User32::display_mode().width;
    h = User32::display_mode().height;
    if (s_desktop) {
        w = std::max(w, s_desktop->GetGuestScreenWidth());
        h = std::max(h, s_desktop->GetGuestScreenHeight());
    }
    h -= ReservedTaskbarHeight();
}

// GetSystemMetrics as XP reports it with the Windows Classic theme at 96 DPI
// (frame metrics from Common/ClassicNonClient.h).
uint32_t GetSystemMetrics(int nIndex) {
    using namespace ClassicNc;
    const int sw = User32::display_mode().width, sh = User32::display_mode().height;
    int workW = 0, workH = 0;
    GetWorkArea(workW, workH);
    switch (nIndex) {
        case 0:  return sw;                       // SM_CXSCREEN
        case 1:  return sh;                       // SM_CYSCREEN
        case 2:  return kScrollWidth;             // SM_CXVSCROLL
        case 3:  return kScrollHeight;            // SM_CYHSCROLL
        case 4:  return kCyCaption;               // SM_CYCAPTION
        case 5:  return kCxBorder;                // SM_CXBORDER
        case 6:  return kCxBorder;                // SM_CYBORDER
        case 7:  return kCxDlgFrame;              // SM_CXDLGFRAME
        case 8:  return kCxDlgFrame;              // SM_CYDLGFRAME
        case 9:  return kScrollHeight;            // SM_CYVTHUMB
        case 10: return kScrollWidth;             // SM_CXHTHUMB
        case 11: return 32;                       // SM_CXICON
        case 12: return 32;                       // SM_CYICON
        case 13: return 32;                       // SM_CXCURSOR
        case 14: return 32;                       // SM_CYCURSOR
        case 15: return kCyMenu;                  // SM_CYMENU
        case 16: return workW;                    // SM_CXFULLSCREEN (work area)
        case 17: return workH - kCyCaption;       // SM_CYFULLSCREEN (work area below a caption)
        case 18: return 0;                        // SM_CYKANJIWINDOW
        case 19: return 1;                        // SM_MOUSEPRESENT
        case 20: return kScrollHeight;            // SM_CYVSCROLL
        case 21: return kScrollWidth;             // SM_CXHSCROLL
        case 22: return 0;                        // SM_DEBUG
        case 23: return 0;                        // SM_SWAPBUTTON
        case 28: return 112;                      // SM_CXMIN
        case 29: return 27;                       // SM_CYMIN
        case 30: return kCaptionWidth;            // SM_CXSIZE
        case 31: return kCaptionHeight;           // SM_CYSIZE
        case 32: return kCxFrame;                 // SM_CXFRAME
        case 33: return kCxFrame;                 // SM_CYFRAME
        case 34: return 112;                      // SM_CXMINTRACK
        case 35: return 27;                       // SM_CYMINTRACK
        case 36: return 4;                        // SM_CXDOUBLECLK
        case 37: return 4;                        // SM_CYDOUBLECLK
        case 38: return 75;                       // SM_CXICONSPACING
        case 39: return 75;                       // SM_CYICONSPACING
        case 40: return 0;                        // SM_MENUDROPALIGNMENT
        case 41: return 0;                        // SM_PENWINDOWS
        case 42: return 0;                        // SM_DBCSENABLED
        case 43: return 3;                        // SM_CMOUSEBUTTONS
        case 44: return 0;                        // SM_SECURE
        case 45: return kCxEdge;                  // SM_CXEDGE
        case 46: return kCxEdge;                  // SM_CYEDGE
        case 47: return 160;                      // SM_CXMINSPACING
        case 48: return 24;                       // SM_CYMINSPACING
        case 49: return 16;                       // SM_CXSMICON
        case 50: return 16;                       // SM_CYSMICON
        case 51: return kCySmCaption;             // SM_CYSMCAPTION
        case 52: return kSmCaptionWidth;          // SM_CXSMSIZE
        case 53: return kSmCaptionHeight;         // SM_CYSMSIZE
        case 54: return kMenuWidth;               // SM_CXMENUSIZE
        case 55: return kMenuHeight;              // SM_CYMENUSIZE
        case 56: return 8;                        // SM_ARRANGE (ARW_HIDE)
        case 57: return 160;                      // SM_CXMINIMIZED
        case 58: return 24;                       // SM_CYMINIMIZED
        case 59: return sw + 2 * kCxFrame + 4;    // SM_CXMAXTRACK (virtual screen + frame)
        case 60: return sh + 2 * kCxFrame + 4;    // SM_CYMAXTRACK
        case 61: return workW + 2 * kCxFrame;     // SM_CXMAXIMIZED (work area + frame)
        case 62: return workH + 2 * kCxFrame;     // SM_CYMAXIMIZED
        case 63: return 0x3;                      // SM_NETWORK
        case 67: return 0;                        // SM_CLEANBOOT
        case 68: return 4;                        // SM_CXDRAG
        case 69: return 4;                        // SM_CYDRAG
        case 70: return 0;                        // SM_SHOWSOUNDS
        case 71: return 13;                       // SM_CXMENUCHECK
        case 72: return 13;                       // SM_CYMENUCHECK
        case 73: return 0;                        // SM_SLOWMACHINE
        case 74: return 0;                        // SM_MIDEASTENABLED
        case 75: return 1;                        // SM_MOUSEWHEELPRESENT
        // One monitor: the virtual screen is the primary display at the origin.
        // scrnsave.lib sizes its window from these four.
        case 76: return 0;                        // SM_XVIRTUALSCREEN
        case 77: return 0;                        // SM_YVIRTUALSCREEN
        case 78: return sw;                       // SM_CXVIRTUALSCREEN
        case 79: return sh;                       // SM_CYVIRTUALSCREEN
        case 80: return 1;                        // SM_CMONITORS
        case 81: return 1;                        // SM_SAMEDISPLAYFORMAT
        case 82: return 0;                        // SM_IMMENABLED
        case 83: return 1;                        // SM_CXFOCUSBORDER
        case 84: return 1;                        // SM_CYFOCUSBORDER
        case 86: return 0;                        // SM_TABLETPC
        case 87: return 0;                        // SM_MEDIACENTER
        case 0x1000: return 0;                    // SM_REMOTESESSION
    }
    return 0;
}

int SetSysColors(int cElements, const int32_t* lpaElements, const uint32_t* lpaRgbValues) {
    // Accepted but not applied: the guest must not change the host desktop palette.
    LOG_INFO << "[User32] SetSysColors(n=" << cElements << ") ignored" << std::endl;
    return 1;
}


uint32_t GetSysColor(int nIndex) {
    // Return standard system colors (BGR format usually for COLORREF)
    uint32_t color = 0xC0C0C0;
    switch (nIndex) {
        case 0: color = 0xC0C0C0; break; // SCROLLBAR (Grey)
        case 1: color = 0x008080; break; // BACKGROUND (Teal?)
        case 2: color = 0x800000; break; // ACTIVECAPTION (Dark Blue)
        case 3: color = 0x808080; break; // INACTIVECAPTION
        case 4: color = 0xC0C0C0; break; // MENU
        case 5: color = 0xFFFFFF; break; // WINDOW (White)
        case 6: color = 0x000000; break; // WINDOWFRAME
        case 7: color = 0x000000; break; // MENUTEXT
        case 8: color = 0x000000; break; // WINDOWTEXT
        case 9: color = 0xFFFFFF; break; // CAPTIONTEXT
        case 10: color = 0xC0C0C0; break; // ACTIVEBORDER
        case 11: color = 0xC0C0C0; break; // INACTIVEBORDER
        case 12: color = 0x808080; break; // APPWORKSPACE
        case 13: color = 0x800000; break; // HIGHLIGHT (Dark Blue)
        case 14: color = 0xFFFFFF; break; // HIGHLIGHTTEXT (White)
        case 15: color = 0xC0C0C0; break; // BTNFACE
        case 16: color = 0x808080; break; // BTNSHADOW
        case 17: color = 0x808080; break; // GRAYTEXT
        case 18: color = 0x000000; break; // BTNTEXT
        case 19: color = 0x000000; break; // INACTIVECAPTIONTEXT
        case 20: color = 0xFFFFFF; break; // BTNHIGHLIGHT
        case 21: color = 0x000000; break; // 3DDKSHADOW
        case 22: color = 0xDFDFDF; break; // 3DLIGHT
        case 23: color = 0x000000; break; // INFOTEXT
        case 24: color = 0xE1FFFF; break; // INFOBK
        default: break;
    }
    LOG_INFO << "[User32] GetSysColor index=" << nIndex << " -> 0x" << std::hex << color << std::dec << std::endl;
    return color;
}

void* GetSysColorBrush(int nIndex) {
    if (s_sysColorBrushCache.count(nIndex)) {
        return (void*)(uintptr_t)s_sysColorBrushCache[nIndex];
    }
    
    // Create new brush with system color
    uint32_t color = GetSysColor(nIndex);
    void* hBrush = Gdi32::CreateSolidBrush(color);
    uint32_t handle = (uint32_t)(uintptr_t)hBrush;
    
    s_sysColorBrushCache[nIndex] = handle;
    LOG_INFO << "[User32] GetSysColorBrush(" << nIndex << ") created handle " << std::hex << handle << std::dec << std::endl;
    
    return hBrush;
}

int SystemParametersInfoA(uint32_t uiAction, uint32_t uiParam, void* pvParam, uint32_t fWinIni) {
    LOG_INFO << "[User32] SystemParametersInfoA(action=0x" << std::hex << uiAction << std::dec << ")" << std::endl;
    if (pvParam) {
        if (uiAction == 0x0062 || uiAction == 0x0064 || uiAction == 0x0066) {
            guest::wr32((uintptr_t)pvParam, uiAction == 0x0066 ? 400 : 4);
            return 1;
        }
        if (uiAction == 0x001F) { // SPI_GETICONTITLELOGFONT
            uint8_t* ptr = guest::ptr((uintptr_t)pvParam);
            if (ptr) {
                memset(ptr, 0, 60); // LOGFONTA size
                *(int32_t*)ptr = -12; // lfHeight
                ptr[23] = 1; // lfCharSet (DEFAULT_CHARSET)
                strcpy((char*)(ptr + 28), "MS Sans Serif");
                return 1;
            }
        }
        if (uiAction == 0x0029) { // SPI_GETNONCLIENTMETRICS
            uint8_t* ptr = guest::ptr((uintptr_t)pvParam);
            return ptr && FillClassicNonClientMetrics(ptr, false) ? 1 : 0;
        }
        if (uiAction == 0x0030) { // SPI_GETWORKAREA
            uint8_t* ptr = guest::ptr((uintptr_t)pvParam);
            if (ptr) {
                int areaW = 0, areaH = 0;
                GetWorkArea(areaW, areaH);
                *(int32_t*)(ptr + 0) = 0; // left
                *(int32_t*)(ptr + 4) = 0; // top
                *(int32_t*)(ptr + 8) = areaW; // right
                *(int32_t*)(ptr + 12) = areaH; // bottom
                LOG_INFO << "[User32] SPI_GETWORKAREA -> " << areaW << "x" << areaH << " (screen "
                         << User32::display_mode().width << "x" << User32::display_mode().height << ", taskbar " << ReservedTaskbarHeight()
                         << ")" << std::endl;
                return 1;
            }
        }
    }
    return 1; // Success
}

int SystemParametersInfoW(uint32_t uiAction, uint32_t uiParam, void* pvParam, uint32_t fWinIni) {
    LOG_INFO << "[User32] SystemParametersInfoW(action=0x" << std::hex << uiAction << std::dec << ")" << std::endl;
    if (pvParam) {
        if (uiAction == 0x0062 || uiAction == 0x0064 || uiAction == 0x0066) {
            guest::wr32((uintptr_t)pvParam, uiAction == 0x0066 ? 400 : 4);
            return 1;
        }
        if (uiAction == 0x001F) { // SPI_GETICONTITLELOGFONT
            uint8_t* ptr = guest::ptr((uintptr_t)pvParam);
            if (ptr) {
                memset(ptr, 0, 92); // LOGFONTW size
                *(int32_t*)ptr = -12; // lfHeight
                ptr[23] = 1; // lfCharSet (DEFAULT_CHARSET)
                const wchar_t* faceName = L"MS Sans Serif";
                uint16_t* lfFaceName = (uint16_t*)(ptr + 28);
                for (size_t i = 0; i <= wcslen(faceName); ++i) lfFaceName[i] = (uint16_t)faceName[i];
                return 1;
            }
        }
        if (uiAction == 0x0029) { // SPI_GETNONCLIENTMETRICS
            uint8_t* ptr = guest::ptr((uintptr_t)pvParam);
            return ptr && FillClassicNonClientMetrics(ptr, true) ? 1 : 0;
        }
        if (uiAction == 0x0030) { // SPI_GETWORKAREA
            uint8_t* ptr = guest::ptr((uintptr_t)pvParam);
            if (ptr) {
                int areaW = 0, areaH = 0;
                GetWorkArea(areaW, areaH);
                *(int32_t*)(ptr + 0) = 0; // left
                *(int32_t*)(ptr + 4) = 0; // top
                *(int32_t*)(ptr + 8) = areaW; // right
                *(int32_t*)(ptr + 12) = areaH; // bottom
                LOG_INFO << "[User32] SPI_GETWORKAREA -> " << areaW << "x" << areaH << " (screen "
                         << User32::display_mode().width << "x" << User32::display_mode().height << ", taskbar " << ReservedTaskbarHeight()
                         << ")" << std::endl;
                return 1;
            }
        }
    }
    return 1; // Success
}

uint32_t GetDoubleClickTime() { return 500; }

int MessageBeep(uint32_t uType) {
    return 1;
}


int ExitWindowsEx(uint32_t uFlags, uint32_t dwReserved) { return 1; }

void* SetWindowsHookExA(int idHook, void* lpfn, void* hmod, uint32_t dwThreadId) {
    LOG_INFO << "[User32] SetWindowsHookExA: type=" << idHook << " func=0x" << std::hex << (uintptr_t)lpfn << " hmod=0x" << (uintptr_t)hmod << " threadId=" << std::dec << dwThreadId << std::endl;
    if (idHook < -1 || idHook > 14) {
        guest::set_last_error(1426); // ERROR_INVALID_HOOK_FILTER
        return nullptr;
    }
    if (dwThreadId != 0 && (idHook == 0 || idHook == 1 || idHook == 6 || idHook == 13 || idHook == 14)) {
        guest::set_last_error(1429); // ERROR_GLOBAL_ONLY_HOOK
        return nullptr;
    }
    if (idHook == 0 || idHook == 1) { // WH_JOURNALRECORD / WH_JOURNALPLAYBACK
        guest::set_last_error(5); // ERROR_ACCESS_DENIED
        return nullptr;
    }
    if (!lpfn) {
        guest::set_last_error(1427); // ERROR_INVALID_FILTER_PROC
        return nullptr;
    }
    if (!dwThreadId && !hmod && idHook != 13 && idHook != 14) {
        guest::set_last_error(1428); // ERROR_HOOK_NEEDS_HMOD
        return nullptr;
    }

    WindowHook hook;
    hook.hookType = idHook;
    hook.hookFunc = (uint32_t)(uintptr_t)lpfn;
    hook.moduleHandle = (uint32_t)(uintptr_t)hmod;
    hook.threadId = dwThreadId;

    uint32_t hookHandle;
    {
        std::lock_guard<std::mutex> lock(s_hooksMutex);
        hookHandle = s_nextHookHandle++;
        if (s_nextHookHandle >= 0xB000) {
            s_nextHookHandle = 0x9000;  // Wrap around
        }
        hook.handle = hookHandle;
        s_hooks[hookHandle] = hook;
    }
    guest::set_last_error(0);
    return (void*)(uintptr_t)hookHandle;
}

void* SetWindowsHookExW(int idHook, void* lpfn, void* hmod, uint32_t dwThreadId) {
    return SetWindowsHookExA(idHook, lpfn, hmod, dwThreadId);
}

int UnhookWindowsHookEx(void* hhk) {
    uint32_t hookHandle = (uint32_t)(uintptr_t)hhk;
    std::lock_guard<std::mutex> lock(s_hooksMutex);
    auto it = s_hooks.find(hookHandle);
    if (it != s_hooks.end()) {
        s_hooks.erase(it);
        return 1;  // Success
    }
    guest::set_last_error(1404); // ERROR_INVALID_HOOK_HANDLE
    return 0;  // Hook not found
}

int CallNextHookEx(void* hhk, int nCode, uint32_t wParam, uint32_t lParam) {
    if (!hhk) return 0;
    uint32_t handle = (uint32_t)(uintptr_t)hhk;
    WindowHook nextHook{};
    bool foundNextHook = false;
    {
        std::lock_guard<std::mutex> lock(s_hooksMutex);
        auto it = s_hooks.find(handle);
        if (it == s_hooks.end()) return 0;

        const int hookType = it->second.hookType;
        // Find the next hook in the chain of the same type (installed before this one).
        for (const auto& pair : s_hooks) {
            if (pair.second.hookType == hookType && pair.first < handle &&
                (pair.second.threadId == 0 || pair.second.threadId == GetCurrentThreadId()) &&
                (!foundNextHook || pair.first > nextHook.handle)) {
                nextHook = pair.second;
                foundNextHook = true;
            }
        }
    }

    if (foundNextHook && nextHook.hookFunc != 0) {
        LOG_INFO << "[User32] CallNextHookEx: Calling next hook in chain: handle=0x"
                 << std::hex << nextHook.handle << " func=0x" << nextHook.hookFunc << std::dec << std::endl;
        return (int)guest::call(nextHook.hookFunc, {(uint32_t)nCode, wParam, lParam});
    }
    
    return 0;
}

struct WinEventHookEntry {
    uint32_t handle;
    uint32_t eventMin;
    uint32_t eventMax;
    uint32_t hmod;
    uint32_t pfn;
    uint32_t idProcess;
    uint32_t idThread;
    uint32_t dwFlags;
};

static std::mutex s_winEventHooksMutex;
static std::unordered_map<uint32_t, WinEventHookEntry> s_winEventHooks;
static uint32_t s_nextWinEventHookHandle = 0x20001;

void* SetWinEventHook(uint32_t eventMin, uint32_t eventMax, void* hmodWinEventProc, void* pfnWinEventProc, uint32_t idProcess, uint32_t idThread, uint32_t dwFlags) {
    if (!pfnWinEventProc) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return nullptr;
    }
    if (eventMin > eventMax) {
        guest::set_last_error(1426); // ERROR_INVALID_HOOK_FILTER
        return nullptr;
    }
    if ((dwFlags & 0x0004u /* WINEVENT_INCONTEXT */) && !hmodWinEventProc) {
        guest::set_last_error(1428); // ERROR_HOOK_NEEDS_HMOD
        return nullptr;
    }
    if (idThread != 0 && idThread != GetCurrentThreadId() && !GuestThreadAlive(idThread)) {
        guest::set_last_error(1444); // ERROR_INVALID_THREAD_ID
        return nullptr;
    }
    WinEventHookEntry entry{};
    entry.eventMin = eventMin;
    entry.eventMax = eventMax;
    entry.hmod = (uint32_t)(uintptr_t)hmodWinEventProc;
    entry.pfn = (uint32_t)(uintptr_t)pfnWinEventProc;
    entry.idProcess = idProcess;
    entry.idThread = idThread;
    entry.dwFlags = dwFlags;

    std::lock_guard<std::mutex> lock(s_winEventHooksMutex);
    entry.handle = s_nextWinEventHookHandle++;
    s_winEventHooks[entry.handle] = entry;
    return (void*)(uintptr_t)entry.handle;
}

int UnhookWinEvent(void* hWinEventHook) {
    const uint32_t handle = (uint32_t)(uintptr_t)hWinEventHook;
    std::lock_guard<std::mutex> lock(s_winEventHooksMutex);
    if (s_winEventHooks.erase(handle) != 0) return 1;
    guest::set_last_error(6); // ERROR_INVALID_HANDLE
    return 0;
}


// GetDpiForWindow (Windows 10): the HLE has one fixed 96 DPI (GetDeviceCaps LOGPIXELSX).
uint32_t GetDpiForWindow(HWND hwnd) {
    (void)hwnd;
    return 96;
}

// Wine's user32 internals that shcore's DPI API sits on. Every monitor is 96 DPI,
// and the process stays DPI-unaware: setting an awareness is accepted but changes
// nothing that is drawn.
int GetDpiForMonitorInternal(void* monitor, uint32_t type, uint32_t* x, uint32_t* y) {
    (void)monitor; (void)type;
    if (!x || !y) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    guest::wr32((uintptr_t)x, 96);
    guest::wr32((uintptr_t)y, 96);
    return 1;
}

int GetProcessDpiAwarenessInternal(void* process, int32_t* awareness) {
    (void)process;
    if (!awareness) {
        guest::set_last_error(87);
        return 0;
    }
    guest::wr32((uintptr_t)awareness, 0); // DPI_AWARENESS_UNAWARE
    return 1;
}

int SetProcessDpiAwarenessInternal(int32_t awareness) {
    (void)awareness;
    return 1;
}

void NotifyWinEvent(uint32_t event, HWND hwnd, int32_t idObject, int32_t idChild) {
    if (guest::on_other_thread()) return;
    const uint32_t curPid = GetCurrentProcessId();
    const uint32_t curTid = GetCurrentThreadId();
    std::vector<WinEventHookEntry> hooks;
    {
        std::lock_guard<std::mutex> lock(s_winEventHooksMutex);
        for (const auto& pair : s_winEventHooks) {
            const WinEventHookEntry& e = pair.second;
            if (event < e.eventMin || event > e.eventMax) continue;
            if (e.idProcess != 0 && e.idProcess != curPid) continue;
            if (e.idThread != 0 && e.idThread != curTid) continue;
            if (e.dwFlags & 0x0002 /* WINEVENT_SKIPOWNPROCESS */) continue;
            if ((e.dwFlags & 0x0001 /* WINEVENT_SKIPOWNTHREAD */) && e.idThread == 0) continue;
            hooks.push_back(e);
        }
    }
    const uint32_t tick = GetTickCount();
    for (const WinEventHookEntry& e : hooks) {
        guest::call(e.pfn, {
            e.handle,
            event,
            (uint32_t)(uintptr_t)hwnd,
            (uint32_t)idObject,
            (uint32_t)idChild,
            curTid,
            tick
        });
    }
}

void FireCBTCreateHook(uint32_t hwnd, uint32_t csAddr) {

    struct BeforeZOrderGuard {
        uint32_t hwnd;
        bool added = false;
        explicit BeforeZOrderGuard(uint32_t h) : hwnd(h) {
            if (s_windowsBeforeZOrderLink.count(hwnd) == 0) {
                s_windowsBeforeZOrderLink.insert(hwnd);
                added = true;
            }
        }
        ~BeforeZOrderGuard() {
            if (added) s_windowsBeforeZOrderLink.erase(hwnd);
        }
    } zOrderGuard(hwnd);

    // Guest callbacks may install or remove hooks. Snapshot under the mutex and
    // invoke outside it so neither reentrancy nor concurrent mutation invalidates
    // an unordered_map iterator.
    const uint32_t currentTid = GetCurrentThreadId();
    std::vector<WindowHook> hooks;
    {
        std::lock_guard<std::mutex> lock(s_hooksMutex);
        for (const auto& pair : s_hooks) {
            if (pair.second.hookType == 5 && pair.second.hookFunc != 0 &&
                (pair.second.threadId == 0 || pair.second.threadId == currentTid)) {
                hooks.push_back(pair.second);
            }
        }
    }

    for (const WindowHook& hook : hooks) {
        
        // Allocate guest memory for CBT_CREATEWND struct (8 bytes)
        // struct CBT_CREATEWND { LPCREATESTRUCT lpcs; HWND hwndInsertAfter; };
        uint32_t cbtAddr = guest::alloc(8);
        uint8_t* cbtPtr = guest::ptr(cbtAddr);
        if (!cbtPtr) continue;
        
        // lpcs = pointer to the CREATESTRUCT we already allocated
        *(uint32_t*)(cbtPtr + 0) = csAddr;
        // hwndInsertAfter = HWND_TOP (0)
        *(uint32_t*)(cbtPtr + 4) = 0;
        
        LOG_INFO << "[User32] Firing WH_CBT HCBT_CREATEWND hook at 0x" << std::hex 
                  << hook.hookFunc << " for HWND=" << hwnd << std::dec << std::endl;
        
        // CBT hook signature: LRESULT CALLBACK CBTProc(int nCode, WPARAM wParam, LPARAM lParam)
        // nCode = HCBT_CREATEWND (3), wParam = HWND, lParam = &CBT_CREATEWND
        uint32_t result = guest::call(
            hook.hookFunc,
            {(uint32_t)3, hwnd, cbtAddr});  // 3 = HCBT_CREATEWND
        
        LOG_INFO << "[User32] WH_CBT hook returned " << result << std::endl;
        
        // If hook returns nonzero, window creation should be denied.
        // We don't handle denial here since the window is already created,
        // but we log it for debugging.
        if (result != 0) {
            LOG_ERROR << "[User32] WH_CBT hook returned non-zero (" << result 
                      << "), window creation would be denied" << std::endl;
        }
    }
}

bool FireCBTHook(int nCode, uint32_t wParam, uint32_t lParam) {
    if (guest::on_other_thread()) return true;
    const uint32_t currentTid = GetCurrentThreadId();
    std::vector<WindowHook> hooks;
    {
        std::lock_guard<std::mutex> lock(s_hooksMutex);
        for (const auto& pair : s_hooks) {
            if (pair.second.hookType == 5 && pair.second.hookFunc != 0 &&
                (pair.second.threadId == 0 || pair.second.threadId == currentTid)) {
                hooks.push_back(pair.second);
            }
        }
    }
    if (hooks.empty()) return true;
    return guest::call(hooks.back().hookFunc, {(uint32_t)nCode, wParam, lParam}) == 0;
}

// WH_CALLWNDPROC: Windows calls the hook in the receiving thread before a sent
// message reaches the window procedure: HookProc(HC_ACTION, sentByThisThread,
// CWPSTRUCT*) with CWPSTRUCT { LPARAM lParam; WPARAM wParam; UINT message; HWND hwnd; }.
// The newest hook runs; CallNextHookEx walks the rest of the chain. Media
// libraries watch WM_PALETTECHANGED here to re-read the system palette.
void FireCallWndProcHook(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    if (guest::on_other_thread()) return;
    const uint32_t tid = GetCurrentThreadId();
    WindowHook hook{};
    {
        std::lock_guard<std::mutex> lock(s_hooksMutex);
        for (const auto& pair : s_hooks) {
            const auto& candidate = pair.second;
            if (candidate.hookType == 4 && candidate.hookFunc &&
                (candidate.threadId == 0 || candidate.threadId == tid) &&
                candidate.handle > hook.handle) hook = candidate;
        }
    }
    if (!hook.hookFunc) return;

    // One CWPSTRUCT per nesting level: the hook may send messages of its own.
    static thread_local int s_depth = 0;
    static thread_local std::vector<uint32_t> s_structs;
    if (s_depth >= 16) return;
    if ((int)s_structs.size() <= s_depth) {
        const uint32_t addr = guest::alloc(16);
        if (!addr) return;
        s_structs.push_back(addr);
    }
    const uint32_t cwp = s_structs[s_depth];
    guest::wr32(cwp + 0, lParam);
    guest::wr32(cwp + 4, wParam);
    guest::wr32(cwp + 8, msg);
    guest::wr32(cwp + 12, hwnd);
    ++s_depth;
    guest::call(hook.hookFunc, {0u /* HC_ACTION */, 1u, cwp});
    --s_depth;
}

int FireKeyboardHook(int nCode, uint32_t wParam, uint32_t lParam) {
    
    static thread_local bool s_inHook = false;
    if (s_inHook) return 0;
    
    struct HookGuard {
        bool* flag;
        HookGuard(bool* f) : flag(f) { *flag = true; }
        ~HookGuard() { *flag = false; }
    } guard(&s_inHook);

    std::vector<WindowHook> hooks;
    {
        std::lock_guard<std::mutex> lock(s_hooksMutex);
        for (const auto& pair : s_hooks) {
            if (pair.second.hookType == 2 && pair.second.hookFunc != 0) {
                hooks.push_back(pair.second);
            }
        }
    }

    int hookReturn = 0;
    for (const WindowHook& hook : hooks) {
        
        uint32_t result = guest::call(hook.hookFunc, {(uint32_t)nCode, wParam, lParam});
        if (result != 0) {
            hookReturn = (int)result;
        }
    }
    return hookReturn;
}

// WH_MOUSE: Windows calls these from GetMessage/PeekMessage as a client-area
// mouse message is checked/removed from the queue: HookProc(nCode, message,
// MOUSEHOOKSTRUCT*) where nCode is HC_ACTION (0) or HC_NOREMOVE (3).
// A nonzero return discards the message. King's Quest 8 and 3D Bowling
// take all of their mouse input from a WH_MOUSE hook; their window procedure
// passes clicks straight to DefWindowProc or discards them.
int FireMouseHook(int nCode, uint32_t message, uint32_t hwnd, int32_t screenX, int32_t screenY) {

    static thread_local bool s_inHook = false;
    if (s_inHook) return 0;

    std::vector<WindowHook> hooks;
    {
        std::lock_guard<std::mutex> lock(s_hooksMutex);
        for (const auto& pair : s_hooks) {
            if (pair.second.hookType == 7 && pair.second.hookFunc != 0) {
                hooks.push_back(pair.second);
            }
        }
    }
    if (hooks.empty()) return 0;

    struct HookGuard {
        bool* flag;
        HookGuard(bool* f) : flag(f) { *flag = true; }
        ~HookGuard() { *flag = false; }
    } guard(&s_inHook);

    // MOUSEHOOKSTRUCT { POINT pt; HWND hwnd; UINT wHitTestCode; ULONG_PTR dwExtraInfo; }
    static uint32_t s_hookStruct = 0;
    if (!s_hookStruct) s_hookStruct = guest::alloc(20);
    if (!s_hookStruct) return 0;
    guest::wr32(s_hookStruct + 0, (uint32_t)screenX);
    guest::wr32(s_hookStruct + 4, (uint32_t)screenY);
    guest::wr32(s_hookStruct + 8, hwnd);
    guest::wr32(s_hookStruct + 12, 1); // HTCLIENT: only client-area messages are queued
    guest::wr32(s_hookStruct + 16, 0);

    int hookReturn = 0;
    for (const WindowHook& hook : hooks) {
        uint32_t result = guest::call(hook.hookFunc, {(uint32_t)nCode, message, s_hookStruct});
        if (result != 0) {
            hookReturn = (int)result;
        }
    }
    return hookReturn;
}

int WinHelpA(void* hWndMain, const char* lpszHelp, uint32_t uCommand, uint32_t dwData) {
    LOG_INFO << "[User32] WinHelpA: " << (lpszHelp ? guest::read_string(lpszHelp) : "NULL") << std::endl;
    return 1;
}


int WinHelpW(void* hWndMain, const wchar_t* lpszHelp, uint32_t uCommand, uint32_t dwData) {
    // [VM] UNIMPLEMENTED: USER32.dll!WinHelpW
    std::wcout << L"[User32] WinHelpW (UNIMPLEMENTED): " << (lpszHelp ? guest::read_wstring(lpszHelp) : L"NULL") << std::endl;
    return 1;
}


uint32_t DdeClientTransaction(void* pData, uint32_t cbData, uint32_t hConv, uint32_t hszItem, uint32_t wFmt, uint32_t wType, uint32_t dwTimeout, uint32_t* pdwResult) {
    LOG_INFO << "[User32] DdeClientTransaction type=0x" << std::hex << wType << " hConv=0x" << hConv << std::dec << std::endl;
    if (pdwResult) {
        guest::wr32((uintptr_t)pdwResult, 0);
    }
    return 0; // Failure (no server)
}

uint32_t DdeFreeDataHandle(uint32_t hData) {
    LOG_INFO << "[User32] DdeFreeDataHandle" << std::endl;
    return 1;
}


uint32_t DdeFreeStringHandle(uint32_t idInst, uint32_t hsz) {
    LOG_INFO << "[User32] DdeFreeStringHandle" << std::endl;
    return 1;
}


uint32_t DdeAccessData(uint32_t hData, uint32_t* pcbDataSize) {
    LOG_INFO << "[User32] DdeAccessData" << std::endl;
    if (pcbDataSize) guest::wr32((uintptr_t)pcbDataSize, 0);
    return 0; // Pointer to data (0 = fail or empty)
}

uint32_t DdeAddData(uint32_t hData, void* pSrc, uint32_t cb, uint32_t cbOff) {
    LOG_INFO << "[User32] DdeAddData" << std::endl;
    return hData;
}

uint32_t DdeCmpStringHandles(uint32_t hsz1, uint32_t hsz2) {
    LOG_INFO << "[User32] DdeCmpStringHandles" << std::endl;
    return (hsz1 == hsz2) ? 0 : 1;
}

uint32_t DdeConnect(uint32_t idInst, uint32_t hszService, uint32_t hszTopic, void* pCC) {
    LOG_INFO << "[User32] DdeConnect idInst=" << idInst
             << " hszService=0x" << std::hex << hszService
             << " hszTopic=0x" << hszTopic << std::dec << std::endl;

    // No DDE server is available in the emulator – return NULL (HCONV) to indicate failure.
    // The caller (typically the DDE-based ShellExecute path in older Win32 apps) should
    // fall back to another launch mechanism when DdeConnect returns NULL.
    return 0;
}

uint32_t DdeCreateDataHandle(uint32_t idInst, void* pSrc, uint32_t cb, uint32_t cbOff, uint32_t hszItem, uint32_t wFmt, uint32_t afCmd) {
    LOG_INFO << "[User32] DdeCreateDataHandle" << std::endl;
    return 0xDD020000; // Fake handle
}

uint32_t DdeCreateStringHandleA(uint32_t idInst, const char* psz, int iCodePage) {
    std::string str;
    if (psz && (uintptr_t)psz >= 0x10000) {
        str = guest::read_string(psz);
    } else {
        str = "(null)";
    }
    LOG_INFO << "[User32] DdeCreateStringHandleA idInst=" << idInst
             << " str='" << str << "' codePage=" << iCodePage << std::endl;

    // Return a unique non-zero opaque handle (HSZ)
    return s_ddeNextStrHandle++;
}

uint32_t DdeDisconnect(uint32_t hConv) {
    LOG_INFO << "[User32] DdeDisconnect hConv=0x" << std::hex << hConv << std::dec << std::endl;
    return 1; // TRUE – always succeed
}

uint32_t DdeGetData(uint32_t hData, void* pDst, uint32_t cbMax, uint32_t cbOff) {
    LOG_INFO << "[User32] DdeGetData" << std::endl;
    return 0; // Bytes copied
}

uint32_t DdeGetLastError(uint32_t idInst) {
    LOG_INFO << "[User32] DdeGetLastError" << std::endl;
    return 0;
}

uint32_t DdeInitializeA(uint32_t* pidInst, void* pfnCallback, uint32_t afCmd, uint32_t ulRes) {
    LOG_INFO << "[User32] DdeInitializeA pfnCallback=0x" << std::hex << (uintptr_t)pfnCallback
             << " afCmd=0x" << afCmd << std::dec << std::endl;

    // Write new instance identifier into guest memory
    if (pidInst) {
        uint8_t* ptr = guest::ptr((uintptr_t)pidInst);
        if (ptr) {
            *(uint32_t*)ptr = s_ddeNextInst++;
        }
    }

    return 0; // DMLERR_NO_ERROR
}

uint32_t DdeKeepStringHandle(uint32_t idInst, uint32_t hsz) {
    LOG_INFO << "[User32] DdeKeepStringHandle" << std::endl;
    return 1;
}


uint32_t DdeNameService(uint32_t idInst, uint32_t hsz1, uint32_t hsz2, uint32_t afCmd) {
    LOG_INFO << "[User32] DdeNameService idInst=" << idInst << " afCmd=" << afCmd << std::endl;
    return 1; // Success
}

uint32_t DdePostAdvise(uint32_t idInst, uint32_t hszTopic, uint32_t hszItem) {
    LOG_INFO << "[User32] DdePostAdvise" << std::endl;
    return 1; // TRUE
}

uint32_t DdeQueryStringA(uint32_t idInst, uint32_t hsz, char* psz, uint32_t cchMax, int iCodePage) {
    LOG_INFO << "[User32] DdeQueryStringA" << std::endl;
    if (psz && cchMax > 0) {
        guest::wr8((uintptr_t)psz, 0);
    }
    return 0;
}

uint32_t DdeUnaccessData(uint32_t hData) {
    LOG_INFO << "[User32] DdeUnaccessData" << std::endl;
    return 1;
}


uint32_t DdeUninitialize(uint32_t idInst) {
    LOG_INFO << "[User32] DdeUninitialize idInst=" << idInst << std::endl;
    return 1; // TRUE
}

uint32_t ReuseDDElParam(uint32_t lParam, uint32_t msgIn, uint32_t msgOut, uint32_t uLo, uint32_t uHi) {
    LOG_INFO << "[User32] ReuseDDElParam msgIn=0x" << std::hex << msgIn << " msgOut=0x" << msgOut << std::dec << std::endl;
    return lParam;
}

// The inverse of UnpackDDElParam here: both halves travel in the lParam itself.
uint32_t PackDDElParam(uint32_t msg, uint32_t uiLo, uint32_t uiHi) {
    (void)msg;
    return ((uiHi & 0xFFFF) << 16) | (uiLo & 0xFFFF);
}

int UnpackDDElParam(uint32_t msg, uint32_t lParam, uint32_t* puiLo, uint32_t* puiHi) {
    if (puiLo) guest::wr32((uintptr_t)puiLo, (uint16_t)(lParam & 0xFFFF));
    if (puiHi) guest::wr32((uintptr_t)puiHi, (uint16_t)((lParam >> 16) & 0xFFFF));
    LOG_INFO << "[User32] UnpackDDElParam msg=0x" << std::hex << msg << " lParam=0x" << lParam << std::dec << std::endl;
    return 1;
}


static uint32_t s_clipboardOpenHwnd = 0;
static uint32_t s_clipboardOwnerHwnd = 0;
static uint32_t s_clipboardViewerHwnd = 0;
static bool s_clipboardChanged = false;
static bool s_inDrawClipboard = false;

int OpenClipboard(void* hWnd) {
    if (s_clipboardOpenHwnd != 0) return 0;
    uint32_t hw = (uint32_t)(uintptr_t)hWnd;
    if (hw != 0 && (!s_desktop || !s_desktop->GetWindow(hw))) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    s_clipboardOpenHwnd = hw ? hw : 0xFFFFFFFFu;
    s_clipboardChanged = false;
    return 1;
}

int CloseClipboard() {
    if (s_clipboardOpenHwnd == 0) {
        guest::set_last_error(1418); // ERROR_CLIPBOARD_NOT_OPEN
        return 0;
    }
    s_clipboardOpenHwnd = 0;
    if (s_clipboardChanged) {
        s_clipboardChanged = false;
        if (s_clipboardViewerHwnd && !s_inDrawClipboard && s_desktop && s_desktop->GetWindow(s_clipboardViewerHwnd)) {
            s_inDrawClipboard = true;
            SendMessageA((void*)(uintptr_t)s_clipboardViewerHwnd, 0x0308 /* WM_DRAWCLIPBOARD */, s_clipboardOwnerHwnd, 0);
            s_inDrawClipboard = false;
        }
    }
    return 1;
}

void* GetClipboardData(uint32_t uFormat) { return nullptr; }

void* SetClipboardData(uint32_t uFormat, void* hMem) {
    s_clipboardChanged = true;
    return hMem;  // Return handle to indicate success
}

uint32_t RegisterClipboardFormatW(const wchar_t* lpszFormat) { return 1; }

uint32_t RegisterClipboardFormatA(const char* lpszFormat) { return 1; }

uint32_t EnumClipboardFormats(uint32_t format) { return 0; }

int IsClipboardFormatAvailable(uint32_t format) { return 0; }

uint32_t GetClipboardSequenceNumber() { return 0; }

int GetClipboardFormatNameA(uint32_t format, char* lpszFormatName, int cchMaxCount) { return 0; }

int GetClipboardFormatNameW(uint32_t format, wchar_t* lpszFormatName, int cchMaxCount) {
    (void)format; (void)lpszFormatName; (void)cchMaxCount;
    return 0;
}

int CopyAcceleratorTableW(void* hAccelSrc, void* lpAccelDst, int cAccelEntries) {
    (void)hAccelSrc; (void)lpAccelDst; (void)cAccelEntries;
    return 0;
}

int CountClipboardFormats() {
    return 0;
}

int EmptyClipboard() {
    if (s_clipboardOpenHwnd == 0) {
        guest::set_last_error(1418); // ERROR_CLIPBOARD_NOT_OPEN
        return 0;
    }
    uint32_t prevOwner = s_clipboardOwnerHwnd;
    uint32_t newOwner = (s_clipboardOpenHwnd == 0xFFFFFFFFu) ? 0 : s_clipboardOpenHwnd;
    if (prevOwner && prevOwner != newOwner && s_desktop && s_desktop->GetWindow(prevOwner)) {
        SendMessageA((void*)(uintptr_t)prevOwner, 0x0307 /* WM_DESTROYCLIPBOARD */, 0, 0);
    }
    s_clipboardOwnerHwnd = newOwner;
    s_clipboardChanged = true;
    return 1;
}

void* GetClipboardOwner() {
    return (void*)(uintptr_t)s_clipboardOwnerHwnd;
}

void* GetOpenClipboardWindow() {
    return (void*)(uintptr_t)(s_clipboardOpenHwnd == 0xFFFFFFFFu ? 0 : s_clipboardOpenHwnd);
}

void* GetClipboardViewer() {
    return (void*)(uintptr_t)s_clipboardViewerHwnd;
}

void* SetClipboardViewer(void* hWndNewViewer) {
    uint32_t newViewer = (uint32_t)(uintptr_t)hWndNewViewer;
    uint32_t prevViewer = s_clipboardViewerHwnd;
    s_clipboardViewerHwnd = newViewer;
    if (newViewer && s_desktop && s_desktop->GetWindow(newViewer)) {
        SendMessageA((void*)(uintptr_t)newViewer, 0x0308 /* WM_DRAWCLIPBOARD */, s_clipboardOwnerHwnd, 0);
    }
    return (void*)(uintptr_t)prevViewer;
}

int ChangeClipboardChain(void* hWndRemove, void* hWndNewNext) {
    uint32_t removeHwnd = (uint32_t)(uintptr_t)hWndRemove;
    uint32_t nextHwnd = (uint32_t)(uintptr_t)hWndNewNext;
    if (!removeHwnd || s_clipboardViewerHwnd == 0) return 0;
    if (s_clipboardViewerHwnd == removeHwnd) {
        s_clipboardViewerHwnd = nextHwnd;
        return 1;
    }
    if (s_desktop && s_desktop->GetWindow(s_clipboardViewerHwnd)) {
        return SendMessageA((void*)(uintptr_t)s_clipboardViewerHwnd, 0x030D /* WM_CHANGECBCHAIN */, removeHwnd, (int32_t)nextHwnd);
    }
    return 0;
}

void* LoadAcceleratorsA(void* hInstance, const char* lpTableName) {
    if ((uintptr_t)lpTableName < 0x10000) {
        // Ordinal resource ID (MAKEINTRESOURCE)
        return LoadAcceleratorsW(hInstance, (const wchar_t*)lpTableName);
    }

    // Named ANSI accelerator tables are uncommon for these titles.
    // Returning NULL matches Win32 failure semantics better than a fake opaque handle.
    if (lpTableName) {
        LOG_INFO << "[User32] LoadAcceleratorsA Name='" << guest::read_string(lpTableName) << "' -> NULL" << std::endl;
    }
    return nullptr;
}

void* LoadAcceleratorsW(void* hInstance, const wchar_t* lpTableName) {

    uint32_t id = 0;
    std::wstring name;
    if ((uintptr_t)lpTableName < 0x10000) {
        id = (uint32_t)(uintptr_t)lpTableName;
        LOG_INFO << "[User32] LoadAcceleratorsW ID=" << id << std::endl;
    } else {
        name = guest::read_wstring(lpTableName);
        // Trim nulls if present (sometimes ReadGuestWString might include extra?)
        if (!name.empty() && name.back() == 0) name.pop_back();
        LOG_INFO << "[User32] LoadAcceleratorsW Name=" << std::string(name.begin(), name.end()) << std::endl;
    }

    void* resDir = GetResourceDirectory(hInstance);
    if (!resDir) return nullptr;

    // Find Type 9 (ACCELERATOR)
    void* typeEntry = FindResourceEntry(hInstance, resDir, 9, true);
    if (!typeEntry) return nullptr;
    
    PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* tEntry = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)typeEntry;
    void* nameDir = (uint8_t*)resDir + (tEntry->OffsetToData & 0x7FFFFFFF);

    // Find Name/ID
    // Find Name/ID
    void* nameEntry = nullptr;
    if (id != 0) {
        nameEntry = FindResourceEntry(hInstance, nameDir, id, true);
    } else {
        PE_IMAGE_RESOURCE_DIRECTORY* dir = (PE_IMAGE_RESOURCE_DIRECTORY*)nameDir;
        PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* entries = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)((uint8_t*)dir + sizeof(PE_IMAGE_RESOURCE_DIRECTORY));
        
        for (int i = 0; i < dir->NumberOfNamedEntries; i++) {
            if (entries[i].Name & 0x80000000) {
                uint32_t offset = entries[i].Name & 0x7FFFFFFF;
                uint8_t* strPtr = (uint8_t*)resDir + offset;
                uint16_t len = *(uint16_t*)strPtr;
                std::wstring entryName;
                // UTF-16LE units; wchar_t is 32-bit on Linux so read 16-bit explicitly.
                for (uint16_t k = 0; k < len; k++) {
                    uint16_t ch;
                    std::memcpy(&ch, strPtr + 2 + k * 2, sizeof(ch));
                    entryName.push_back((wchar_t)ch);
                }
                
                // Case-insensitive comparison
                bool match = false;
                if (entryName.size() == name.size()) {
                    match = true;
                    for (size_t k = 0; k < name.size(); k++) {
                        if (towlower(entryName[k]) != towlower(name[k])) {
                            match = false;
                            break;
                        }
                    }
                }
                
                if (match) {
                    nameEntry = &entries[i];
                    break;
                }
            }
        }

        if (!nameEntry) {
            LOG_ERROR << "[User32] LoadAcceleratorsW failed to find named resource '" << std::string(name.begin(), name.end()) << "'" << std::endl;
            // Debug dump available names
            LOG_INFO << "[User32] Available named accelerators:" << std::endl;
            for (int i = 0; i < dir->NumberOfNamedEntries; i++) {
                 if (entries[i].Name & 0x80000000) {
                    uint32_t offset = entries[i].Name & 0x7FFFFFFF;
                    uint8_t* strPtr = (uint8_t*)resDir + offset;
                    uint16_t len = *(uint16_t*)strPtr;
                    std::wstring availName;
                    for (uint16_t k = 0; k < len; k++) {
                        uint16_t ch;
                        std::memcpy(&ch, strPtr + 2 + k * 2, sizeof(ch));
                        availName.push_back((wchar_t)ch);
                    }
                    LOG_INFO << "  '" << std::string(availName.begin(), availName.end()) << "'" << std::endl;
                 }
            }
            return nullptr;
        }
    }

    if (!nameEntry) {
         LOG_ERROR << "[User32] LoadAcceleratorsW failed to find resource ID " << id << std::endl;
         return nullptr;
    }

    PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* nEntry = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)nameEntry;
    void* langDir = (uint8_t*)resDir + (nEntry->OffsetToData & 0x7FFFFFFF);
    
    // Find Language (First one)
    PE_IMAGE_RESOURCE_DIRECTORY* lDir = (PE_IMAGE_RESOURCE_DIRECTORY*)langDir;
    if (lDir->NumberOfIdEntries + lDir->NumberOfNamedEntries == 0) return nullptr;
    
    const uint8_t* langEntries = (uint8_t*)lDir + sizeof(PE_IMAGE_RESOURCE_DIRECTORY);
    PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* langEntry = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)langEntries +
        PreferredResourceLangIndex(langEntries, lDir->NumberOfIdEntries + lDir->NumberOfNamedEntries);
    
    PE_IMAGE_RESOURCE_DATA_ENTRY* dataEntry = (PE_IMAGE_RESOURCE_DATA_ENTRY*)((uint8_t*)resDir + langEntry->OffsetToData);
    
    uintptr_t base = (uintptr_t)hInstance;
    if (base == 0) base = g_image_base;
    
    // Return pointer to accelerator table info as handle
    return (void*)(uintptr_t)(base + dataEntry->OffsetToData);
}

namespace {
struct AccelEntry {
    uint8_t fVirt;
    uint8_t pad;
    uint16_t key;
    uint16_t cmd;
};
static_assert(sizeof(AccelEntry) == 6, "ACCEL must be 6 bytes");
std::unordered_map<uint32_t, std::vector<AccelEntry>> s_accelTables;
uint32_t s_nextAccel = 0xA100;

int TranslateAcceleratorImpl(void* hWnd, void* hAccTable, void* lpMsg, bool isWide) {
    if (!hWnd || !hAccTable || !lpMsg) return 0;
    const uint32_t msgAddr = (uint32_t)(uintptr_t)lpMsg;
    const uint32_t msg = guest::rd32(msgAddr + 4);
    if (msg != 0x0100 /* WM_KEYDOWN */ && msg != 0x0104 /* WM_SYSKEYDOWN */ &&
        msg != 0x0102 /* WM_CHAR */ && msg != 0x0106 /* WM_SYSCHAR */) {
        return 0;
    }
    const uint32_t wParam = guest::rd32(msgAddr + 8);
    const int32_t lParam = (int32_t)guest::rd32(msgAddr + 12);

    const bool shift = (GetKeyState(0x10 /* VK_SHIFT */) & 0x8000) != 0;
    const bool ctrl = (GetKeyState(0x11 /* VK_CONTROL */) & 0x8000) != 0;
    const bool alt = (msg == 0x0104 || msg == 0x0106)
        ? ((lParam & (1 << 29)) != 0)
        : ((GetKeyState(0x12 /* VK_MENU */) & 0x8000) != 0);

    auto tryMatch = [&](uint8_t fVirt, uint16_t key, uint16_t cmd) -> bool {
        const bool isVirt = (fVirt & 0x01 /* FVIRTKEY */) != 0;
        const bool wantAlt = (fVirt & 0x10 /* FALT */) != 0;
        if (isVirt) {
            if (msg != 0x0100 && msg != 0x0104) return false;
            const bool wantShift = (fVirt & 0x04 /* FSHIFT */) != 0;
            const bool wantCtrl = (fVirt & 0x08 /* FCONTROL */) != 0;
            if ((uint16_t)(wParam & 0xFFFF) != key) return false;
            if (wantShift != shift || wantCtrl != ctrl || wantAlt != alt) return false;
        } else {
            if (msg != 0x0102 && msg != 0x0106) return false;
            if ((uint16_t)(wParam & 0xFFFF) != key || wantAlt != alt) return false;
        }
        const uint32_t cmdWParam = (1u << 16) | (uint32_t)cmd;
        if (isWide) {
            SendMessageW(hWnd, 0x0111 /* WM_COMMAND */, cmdWParam, 0);
        } else {
            SendMessageA(hWnd, 0x0111 /* WM_COMMAND */, cmdWParam, 0);
        }
        return true;
    };

    const uint32_t hAcc = (uint32_t)(uintptr_t)hAccTable;
    if (auto it = s_accelTables.find(hAcc); it != s_accelTables.end()) {
        for (const auto& e : it->second) {
            if (tryMatch(e.fVirt, e.key, e.cmd)) return 1;
        }
        return 0;
    }

    // LoadAcceleratorsA/W returns the guest address of an RT_ACCELERATOR resource
    // (8-byte entries, terminated by bit 0x80 in fFlags).
    if (!guest::ptr(hAcc)) return 0;
    for (uint32_t i = 0; i < 4096; ++i) {
        const uint32_t entryAddr = hAcc + i * 8;
        if (!guest::ptr(entryAddr + 7)) break;
        const uint32_t word0 = guest::rd32(entryAddr + 0);
        const uint32_t word1 = guest::rd32(entryAddr + 4);
        const uint16_t fFlags = (uint16_t)(word0 & 0xFFFF);
        const uint16_t wAnsi = (uint16_t)((word0 >> 16) & 0xFFFF);
        const uint16_t wId = (uint16_t)(word1 & 0xFFFF);
        if (tryMatch((uint8_t)(fFlags & 0x7F), wAnsi, wId)) return 1;
        if (fFlags & 0x80) break;
    }
    return 0;
}
} // namespace

int TranslateAcceleratorA(void* hWnd, void* hAccTable, void* lpMsg) {
    return TranslateAcceleratorImpl(hWnd, hAccTable, lpMsg, false);
}

int TranslateAcceleratorW(void* hWnd, void* hAccTable, void* lpMsg) {
    return TranslateAcceleratorImpl(hWnd, hAccTable, lpMsg, true);
}

uint32_t RegisterWindowMessageA(const char* lpString) {
    std::string ansiName = lpString ? guest::read_string(lpString) : std::string();
    std::wstring name(ansiName.begin(), ansiName.end());
    return RegisterWindowMessageName(name);
}

uint32_t RegisterWindowMessageW(const wchar_t* lpString) {
    std::wstring name = lpString ? guest::read_wstring(lpString) : std::wstring();
    return RegisterWindowMessageName(name);
}

int EnableScrollBar(void* hWnd, uint32_t wSBflags, uint32_t wArrows) {
    LOG_INFO << "[User32] EnableScrollBar(hwnd=0x" << std::hex << (uint32_t)(uintptr_t)hWnd << std::dec
              << ", flags=" << wSBflags << ", arrows=" << wArrows << ")" << std::endl;
    return 1; // TRUE — scroll bar enabled/disabled
}

// A window's own scroll bars (SB_HORZ, SB_VERT) are part of its frame. One is
// shown while its range covers more than a page; showing or hiding it adds or
// removes WS_HSCROLL/WS_VSCROLL and recomputes the frame with
// SetWindowPos(SWP_FRAMECHANGED), which the window sees as WM_NCCALCSIZE and
// the WINDOWPOS messages.
static bool ScrollRangeShowsBar(const ScrollState& st) {
    return st.maxPos > st.minPos && st.page <= st.maxPos - st.minPos;
}

static void SetWindowScrollBarShown(uint32_t hwnd, int bar, bool show) {
    if (bar != 0 /* SB_HORZ */ && bar != 1 /* SB_VERT */) return;
    s_scrollStates[hwnd][bar].visible = show;
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win) return;
    const uint32_t bit = bar == 0 ? 0x00100000u /* WS_HSCROLL */ : 0x00200000u /* WS_VSCROLL */;
    SetFrameStyleBits(hwnd, show ? bit : 0u, show ? 0u : bit);
}

int ShowScrollBar(void* hWnd, int wBar, int bShow) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (wBar == 3 /* SB_BOTH */) {
        SetWindowScrollBarShown(handle, 0, bShow != 0);
        SetWindowScrollBarShown(handle, 1, bShow != 0);
        return 1;
    }
    if (wBar == 0 || wBar == 1) SetWindowScrollBarShown(handle, wBar, bShow != 0);
    s_scrollStates[handle][wBar].visible = (bShow != 0);
    LOG_INFO << "[User32] ShowScrollBar hwnd=0x" << std::hex << handle << std::dec << " bar=" << wBar << " show=" << bShow << std::endl;
    return 1;
}


int SetScrollRange(void* hWnd, int nBar, int nMinPos, int nMaxPos, int bRedraw) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (nBar != 0 && nBar != 1 && nBar != 2 /* SB_HORZ, SB_VERT, SB_CTL */) return 0;
    ScrollState& st = s_scrollStates[handle][nBar];
    st.minPos = nMinPos;
    st.maxPos = nMaxPos;
    if (st.pos < nMinPos) st.pos = nMinPos;
    if (st.pos > nMaxPos) st.pos = nMaxPos;
    if (nBar != 2) SetWindowScrollBarShown(handle, nBar, ScrollRangeShowsBar(s_scrollStates[handle][nBar]));
    LOG_INFO << "[User32] SetScrollRange hwnd=0x" << std::hex << handle << std::dec << " bar=" << nBar << " min=" << nMinPos << " max=" << nMaxPos << std::endl;
    return 1;
}

int GetScrollRange(void* hWnd, int nBar, int* lpMinPos, int* lpMaxPos) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (nBar != 0 && nBar != 1 && nBar != 2) return 0;
    const ScrollState& st = s_scrollStates[handle][nBar];
    if (lpMinPos) guest::wr32((uintptr_t)lpMinPos, (uint32_t)st.minPos);
    if (lpMaxPos) guest::wr32((uintptr_t)lpMaxPos, (uint32_t)st.maxPos);
    return 1;
}


int SetScrollPos(void* hWnd, int nBar, int nPos, int bRedraw) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    auto winIt = s_scrollStates.find(handle);
    if (nBar != 2 /* SB_CTL */ && (winIt == s_scrollStates.end() || winIt->second.find(nBar) == winIt->second.end())) {
        return 0;
    }
    ScrollState& st = s_scrollStates[handle][nBar];
    int prev = st.pos;
    st.pos = nPos;
    LOG_INFO << "[User32] SetScrollPos hwnd=0x" << std::hex << handle << std::dec << " bar=" << nBar << " pos=" << nPos << std::endl;
    return prev;
}

int GetScrollPos(void* hWnd, int nBar) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    LOG_INFO << "[User32] GetScrollPos hwnd=0x" << std::hex << handle << std::dec << " bar=" << nBar << " pos=" << s_scrollStates[handle][nBar].pos << std::endl;
    return s_scrollStates[handle][nBar].pos;
}

int SetScrollInfo(void* hWnd, int nBar, const void* lpsi, int bRedraw) {
    if (!lpsi) return 0;
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    ScrollState& st = s_scrollStates[handle][nBar];

    uint32_t cbSize = guest::rd32((uintptr_t)lpsi + 0);
    uint32_t fMask = guest::rd32((uintptr_t)lpsi + 4);
    if (cbSize >= 28) {
        // SIF_RANGE 1 (nMin, nMax), SIF_PAGE 2, SIF_POS 4.
        if (fMask & 0x01) {
            st.minPos = (int)guest::rd32((uintptr_t)lpsi + 8);
            st.maxPos = (int)guest::rd32((uintptr_t)lpsi + 12);
        }
        if (fMask & 0x02) st.page = (int)guest::rd32((uintptr_t)lpsi + 16);
        if (fMask & 0x04) st.pos = (int)guest::rd32((uintptr_t)lpsi + 20);
        // The page fits the range, and the thumb stays where a whole page fits.
        const int range = std::max(0, st.maxPos - st.minPos + 1);
        st.page = std::clamp(st.page, 0, range);
        const int maxThumb = st.maxPos - std::max(st.page - 1, 0);
        st.pos = std::max(st.minPos, std::min(st.pos, maxThumb));
    }
    if ((nBar == 0 || nBar == 1) && (fMask & 0x03)) {
        const bool show = ScrollRangeShowsBar(st) || ((fMask & 0x08 /* SIF_DISABLENOSCROLL */) && st.visible);
        const int pos = st.pos;
        SetWindowScrollBarShown(handle, nBar, show);
        if (bRedraw && show) {
            NotifyWinEvent(0x800Eu /* EVENT_OBJECT_VALUECHANGE */, hWnd, nBar == 0 ? -6 : -5, 0);
        }
        return pos;
    }
    if (bRedraw && st.visible) {
        NotifyWinEvent(0x800Eu /* EVENT_OBJECT_VALUECHANGE */, hWnd,
                         nBar == 0 ? -6 : (nBar == 1 ? -5 : -4), 0);
    }

    LOG_INFO << "[User32] SetScrollInfo hwnd=0x" << std::hex << handle << std::dec << " bar=" << nBar << " pos=" << st.pos << " min=" << st.minPos << " max=" << st.maxPos << std::endl;
    return st.pos;
}

int GetScrollBarInfo(void* hwnd, uint32_t idObject, void* psbi) {
    if (!psbi || !s_desktop) return 0;
    uint32_t h = (uint32_t)(uintptr_t)hwnd;
    if (!s_desktop->GetWindow(h)) return 0;
    uint8_t* ptr = guest::ptr((uintptr_t)psbi);
    if (!ptr) return 0;
    uint32_t cbSize = *(uint32_t*)ptr;
    if (cbSize != 60) return 0;
    memset(ptr + 4, 0, 56);
    GetWindowRect(hwnd, (void*)((uintptr_t)psbi + 4));
    *(int32_t*)(ptr + 20) = 16; // dxyLineButton
    return 1;
}

// Raw input registrations and pending WM_INPUT payloads.  Wine's dinput8
// reads the system mouse/keyboard through WM_INPUT + GetRawInputData; the
// payload is kept host-side and addressed by the opaque HRAWINPUT value we
// put in lParam.
namespace {
struct RawInputDevice {
    bool registered = false;
    uint32_t flags = 0;
    uint32_t target = 0;
};
struct RawInputState {
    std::mutex mutex;
    RawInputDevice mouse;
    RawInputDevice keyboard;
    uint32_t nextHandle = 0x40000001u;
    std::map<uint32_t, std::vector<uint8_t>> pending;
};
RawInputState& rawInputState() {
    static RawInputState state;
    return state;
}

uint32_t rawInputTarget(bool mouse) {
    RawInputState& st = rawInputState();
    std::lock_guard<std::mutex> lock(st.mutex);
    const RawInputDevice& dev = mouse ? st.mouse : st.keyboard;
    if (!dev.registered || !dev.target) return 0;
    return dev.target;
}

void queueRawInput(bool mouse, const uint8_t* data, size_t size) {
    uint32_t target = rawInputTarget(mouse);
    if (!target) return;
    uint32_t handle = 0;
    {
        RawInputState& st = rawInputState();
        std::lock_guard<std::mutex> lock(st.mutex);
        handle = st.nextHandle++;
        if (!handle) handle = st.nextHandle++;
        st.pending[handle] = std::vector<uint8_t>(data, data + size);
        if (st.pending.size() > 512) st.pending.erase(st.pending.begin());
    }
    uint32_t tid = s_desktop ? s_desktop->WindowOwnerThreadId(target) : 0;
    PushMessage(target, 0x00FFu /* WM_INPUT */, 0u /* RIM_INPUT */, handle, tid);
}

void put16(std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off] = (uint8_t)v;
    b[off + 1] = (uint8_t)(v >> 8);
}
void put32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    b[off] = (uint8_t)v;
    b[off + 1] = (uint8_t)(v >> 8);
    b[off + 2] = (uint8_t)(v >> 16);
    b[off + 3] = (uint8_t)(v >> 24);
}
} // namespace

void ClearRawInputEvents() {
    auto& st = rawInputState();
    std::lock_guard<std::mutex> lock(st.mutex);
    st.pending.clear();
}

bool RawInputMouseExclusive() {
    RawInputState& st = rawInputState();
    std::lock_guard<std::mutex> lock(st.mutex);
    // Wine's acquired exclusive DirectInput mouse registers both flags.
    return st.mouse.registered && (st.mouse.flags & 0x230u) == 0x230u;
}

void RawInputDeliverMouse(int32_t dx, int32_t dy, uint16_t buttonFlags, uint16_t buttonData) {
    // RAWINPUT (32-bit): RAWINPUTHEADER 16 + RAWMOUSE 24 = 40 bytes.
    std::vector<uint8_t> buf(40, 0);
    put32(buf, 0, 0);       // RIM_TYPEMOUSE
    put32(buf, 4, 40);      // header.dwSize
    put32(buf, 8, 1);       // hDevice (opaque)
    put32(buf, 12, 0);      // wParam: RIM_INPUT
    put16(buf, 16, 0);      // usFlags: relative
    put16(buf, 20, buttonFlags);
    put16(buf, 22, buttonData);
    put32(buf, 28, (uint32_t)dx);
    put32(buf, 32, (uint32_t)dy);
    queueRawInput(true, buf.data(), buf.size());
}

void RawInputDeliverKeyboard(uint16_t vKey, uint16_t scanCode, bool pressed, bool extended) {
    // RAWINPUT (32-bit) with RAWKEYBOARD data.
    std::vector<uint8_t> buf(40, 0);
    put32(buf, 0, 1);       // RIM_TYPEKEYBOARD
    put32(buf, 4, 40);      // header.dwSize
    put32(buf, 8, 2);       // hDevice (opaque)
    put32(buf, 12, 0);      // wParam: RIM_INPUT
    put16(buf, 16, (uint16_t)(scanCode & 0xff));
    put16(buf, 18, (uint16_t)((pressed ? 0u : 1u) | (extended ? 2u : 0u)));
    put16(buf, 20, 0);
    put16(buf, 22, vKey);
    put32(buf, 24, pressed ? 0x0100u : 0x0101u);
    queueRawInput(false, buf.data(), buf.size());
}

int RegisterRawInputDevices(void* pRawInputDevices, uint32_t uiNumDevices, uint32_t cbSize) {
    if (cbSize != 12 || (!pRawInputDevices && uiNumDevices)) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    const uint32_t base = (uint32_t)(uintptr_t)pRawInputDevices;
    RawInputState& st = rawInputState();
    for (uint32_t i = 0; i < uiNumDevices; ++i) {
        const uint32_t addr = base + i * 12;
        const uint16_t usagePage = guest::rd16(addr + 0);
        const uint16_t usage = guest::rd16(addr + 2);
        const uint32_t flags = guest::rd32(addr + 4);
        const uint32_t target = guest::rd32(addr + 8);
        if (usagePage != 1) continue;
        RawInputDevice* dev = nullptr;
        if (usage == 2) dev = &st.mouse;
        else if (usage == 6) dev = &st.keyboard;
        if (!dev) continue;
        std::lock_guard<std::mutex> lock(st.mutex);
        if (flags & 1u /* RIDEV_REMOVE */) {
            *dev = RawInputDevice{};
        } else {
            dev->registered = target != 0;
            dev->flags = flags;
            dev->target = target;
        }
    }
    guest::set_last_error(0);
    return 1;
}

uint32_t GetRawInputData(void* hRawInput, uint32_t uiCommand, void* pData, uint32_t* pcbSize, uint32_t cbSizeHeader) {
    if (!pcbSize || cbSizeHeader != 16) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return ~0u;
    }
    const uint32_t handle = (uint32_t)(uintptr_t)hRawInput;
    RawInputState& st = rawInputState();
    std::lock_guard<std::mutex> lock(st.mutex);
    auto it = st.pending.find(handle);
    if (it == st.pending.end()) {
        guest::set_last_error(87);
        return ~0u;
    }
    const auto& data = it->second;
    const uint32_t headerOffset = 0;
    const uint32_t size = (uiCommand == 0x10000005u /* RID_HEADER */) ? 16u : (uint32_t)data.size();
    const uint32_t cap = guest::rd32((uintptr_t)pcbSize);
    guest::wr32((uintptr_t)pcbSize, size);
    if (!pData) {
        if (uiCommand == 0x10000005u) st.pending.erase(it);
        return 0;
    }
    if (cap < size) {
        guest::set_last_error(122); // ERROR_INSUFFICIENT_BUFFER
        return 0;
    }
    guest::write((uint32_t)(uintptr_t)pData, data.data() + headerOffset, size);
    st.pending.erase(it);
    return size;
}

uint32_t GetRawInputDeviceList(void* pRawInputDeviceList, uint32_t* puiNumDevices, uint32_t cbSize) {
    (void)pRawInputDeviceList;
    if (cbSize != 8) { // sizeof(RAWINPUTDEVICELIST) on 32-bit
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return ~0u;
    }
    if (!puiNumDevices) {
        guest::set_last_error(998); // ERROR_NOACCESS
        return ~0u;
    }
    guest::wr32((uintptr_t)puiNumDevices, 0);
    return 0;
}

int32_t DefRawInputProc(void* paRawInput, int32_t nInput, uint32_t cbSizeHeader) {
    (void)paRawInput;
    (void)nInput;
    if (cbSizeHeader != 16) return -1; // sizeof(RAWINPUTHEADER) on 32-bit
    return 0;
}

uint32_t GetRawInputBuffer(void* pData, uint32_t* pcbSize, uint32_t cbSizeHeader) {
    if (pcbSize) guest::wr32((uintptr_t)pcbSize, 0);
    return 0;
}

uint32_t GetRawInputDeviceInfoA(void* hDevice, uint32_t uiCommand, void* pData, uint32_t* pcbSize) {
    if (pcbSize) guest::wr32((uintptr_t)pcbSize, 0);
    return 0;
}

// One virtual monitor covering the virtual screen. Every monitor API must hand
// out the same HMONITOR: SDL2 matches MonitorFromWindow against the handles it
// collected from EnumDisplayMonitors.
static const uint32_t kPrimaryMonitor = 0xCAFE;
static const char kPrimaryDisplayName[] = "\\\\.\\DISPLAY1";

void* MonitorFromWindow(void* hwnd, uint32_t dwFlags) { return (void*)(uintptr_t)kPrimaryMonitor; }

void* MonitorFromPoint(int x, int y, uint32_t dwFlags) {
    return (void*)(uintptr_t)kPrimaryMonitor;
}

void* MonitorFromRect(void* lprc, uint32_t dwFlags) {
    return (void*)(uintptr_t)kPrimaryMonitor;
}

// MONITORINFO(EX): cbSize, rcMonitor, rcWork, dwFlags, then szDevice[32] at 40.
static int FillMonitorInfo(void* lpmi, bool wide, int w, int h) {
    uint8_t* p = (lpmi) ? guest::ptr((uintptr_t)lpmi) : nullptr;
    if (!p) return 0;
    uint32_t size = *(uint32_t*)p;
    if (size < 40) return 0;
    uint32_t* d = (uint32_t*)p;
    d[1] = 0; d[2] = 0; d[3] = (uint32_t)w; d[4] = (uint32_t)h; // rcMonitor
    d[5] = 0; d[6] = 0; d[7] = (uint32_t)w; d[8] = (uint32_t)std::max(0, h - ReservedTaskbarHeight()); // rcWork: above the taskbar
    d[9] = 1; // MONITORINFOF_PRIMARY
    if (wide && size >= 104) {
        memset(p + 40, 0, 64);
        for (size_t i = 0; kPrimaryDisplayName[i]; i++) *(uint16_t*)(p + 40 + i * 2) = (uint16_t)kPrimaryDisplayName[i];
    } else if (!wide && size >= 72) {
        memset(p + 40, 0, 32);
        memcpy(p + 40, kPrimaryDisplayName, sizeof(kPrimaryDisplayName));
    }
    return 1;
}


int GetMonitorInfoA(void* hMonitor, void* lpmi) {
    return FillMonitorInfo(lpmi, false, User32::display_mode().width, User32::display_mode().height);
}

int GetMonitorInfoW(void* hMonitor, void* lpmi) {
    return FillMonitorInfo(lpmi, true, User32::display_mode().width, User32::display_mode().height);
}

int EnumDisplayMonitors(void* hdc, void* lprcClip, void* lpfnEnum, uint32_t dwData) {
    if (!lpfnEnum) return 0;

    int32_t l = 0, t = 0, r = User32::display_mode().width, b = User32::display_mode().height;
    if (lprcClip) {
        int32_t cl = (int32_t)guest::rd32((uintptr_t)lprcClip);
        int32_t ct = (int32_t)guest::rd32((uintptr_t)lprcClip + 4);
        int32_t cr = (int32_t)guest::rd32((uintptr_t)lprcClip + 8);
        int32_t cb = (int32_t)guest::rd32((uintptr_t)lprcClip + 12);
        l = std::max(l, cl); t = std::max(t, ct); r = std::min(r, cr); b = std::min(b, cb);
        if (l >= r || t >= b) return 1; // clip misses the monitor
    }

    static uint32_t rectAddr = 0;
    if (!rectAddr) rectAddr = guest::alloc(16);
    if (!rectAddr) return 0;
    guest::wr32(rectAddr, (uint32_t)l);
    guest::wr32(rectAddr + 4, (uint32_t)t);
    guest::wr32(rectAddr + 8, (uint32_t)r);
    guest::wr32(rectAddr + 12, (uint32_t)b);

    // BOOL CALLBACK MonitorEnumProc(HMONITOR, HDC, LPRECT, LPARAM)
    guest::call((uint32_t)(uintptr_t)lpfnEnum,
                          {kPrimaryMonitor, (uint32_t)(uintptr_t)hdc, rectAddr, dwData});
    return 1;
}


void* GetCursor() {
    LOG_INFO << "[User32] GetCursor" << std::endl;
    return (void*)(uintptr_t)s_currentCursorHandle;
}

int GetScrollInfo(void* hWnd, int nBar, void* lpsi) {
    if (!lpsi) return 0;
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    auto winIt = s_scrollStates.find(handle);
    if (nBar != 2 /* SB_CTL */ && (winIt == s_scrollStates.end() || winIt->second.find(nBar) == winIt->second.end())) {
        return 0;
    }
    ScrollState& st = s_scrollStates[handle][nBar];
    uint32_t cbSize = guest::rd32((uintptr_t)lpsi + 0);
    if (cbSize != 28) return 0;
    uint32_t fMask = guest::rd32((uintptr_t)lpsi + 4);
    if (fMask & 0x01) { // SIF_RANGE
        guest::wr32((uintptr_t)lpsi + 8, st.minPos);
        guest::wr32((uintptr_t)lpsi + 12, st.maxPos);
    }
    if (fMask & 0x02) guest::wr32((uintptr_t)lpsi + 16, st.page); // SIF_PAGE
    if (fMask & 0x04) guest::wr32((uintptr_t)lpsi + 20, st.pos);  // SIF_POS
    if (fMask & 0x10) guest::wr32((uintptr_t)lpsi + 24, st.pos);  // SIF_TRACKPOS
    return 1;
}

// Accelerator table storage (AccelEntry / s_accelTables) is defined above MyTranslateAcceleratorA.

int DestroyAcceleratorTable(void* hAccel) {
    LOG_INFO << "[User32] DestroyAcceleratorTable hAcc=0x" << std::hex << (uintptr_t)hAccel << std::dec << std::endl;
    const uint32_t h = (uint32_t)(uintptr_t)hAccel;
    if (s_accelTables.erase(h)) return 1;
    // Resource-loaded tables from LoadAcceleratorsA/W are guest pointers; Windows returns TRUE.
    return (h != 0 && guest::ptr(h)) ? 1 : 0;
}

int CopyAcceleratorTableA(void* hAccelSrc, void* lpAccelDst, int cAccelEntries) {
    auto it = s_accelTables.find((uint32_t)(uintptr_t)hAccelSrc);
    if (it == s_accelTables.end()) return 0;
    const auto& entries = it->second;
    if (!lpAccelDst) return (int)entries.size();
    if (cAccelEntries <= 0) return 0;
    int n = std::min((int)entries.size(), cAccelEntries);
    uint8_t* dst = guest::ptr((uint32_t)(uintptr_t)lpAccelDst);
    if (!dst) return 0;
    std::memcpy(dst, entries.data(), (size_t)n * sizeof(AccelEntry));
    return n;
}

void* CreateAcceleratorTableA(void* lpaccl, int cEntries) {
    LOG_INFO << "[User32] CreateAcceleratorTableA entries=" << cEntries << std::endl;
    if (!lpaccl || cEntries <= 0) return nullptr;
    const uint8_t* src = guest::ptr((uint32_t)(uintptr_t)lpaccl);
    if (!src) return nullptr;
    std::vector<AccelEntry> entries((size_t)cEntries);
    std::memcpy(entries.data(), src, (size_t)cEntries * sizeof(AccelEntry));
    for (auto& e : entries) e.fVirt &= 0x7F;
    uint32_t h = s_nextAccel++;
    s_accelTables[h] = std::move(entries);
    return (void*)(uintptr_t)h;
}

static bool IsDbcsLeadByteForCp(uint16_t cp, uint8_t ch) {
    switch (cp) {
        case 932: return (ch >= 0x81 && ch <= 0x9F) || (ch >= 0xE0 && ch <= 0xFC);
        case 936: case 949: case 950: return ch >= 0x81 && ch <= 0xFE;
        default: return false;
    }
}

char* CharPrevExA(uint16_t codePage, const char* start, const char* ptr, uint32_t flags) {
    (void)flags;
    if (!ptr) return nullptr;
    const uint32_t startAddr = (uint32_t)(uintptr_t)start;
    const uint32_t curAddr = (uint32_t)(uintptr_t)ptr;
    if (start && curAddr <= startAddr) return (char*)(uintptr_t)curAddr;
    if (!start || curAddr - startAddr == 1) return (char*)(uintptr_t)(curAddr - 1);
    const uint8_t* s = guest::ptr(startAddr);
    if (!s) return (char*)(uintptr_t)(curAddr - 1);
    uint32_t total = curAddr - startAddr;
    uint32_t offset = 0;
    uint32_t lastOffset = 0;
    while (offset < total) {
        lastOffset = offset;
        uint8_t ch = s[offset];
        if (ch != 0 && IsDbcsLeadByteForCp(codePage, ch) && offset + 1 < total) {
            offset += 2;
        } else {
            offset += 1;
        }
    }
    return (char*)(uintptr_t)(startAddr + lastOffset);
}

char* CharPrevA(const char* start, const char* ptr) {
    return CharPrevExA(0, start, ptr, 0);
}

int EnumWindows(void* lpEnumFunc, int32_t lParam) {
    if (!s_desktop || !lpEnumFunc) return 1;

    // GetTopLevelWindows lists bottom to top; EnumWindows goes top to bottom, in
    // Z-order. Callers rely on it: a video library clipping its output takes
    // away every visible window enumerated before its own, so a backdrop below
    // the window enumerated first hid the whole picture.
    std::vector<uint32_t> windows = s_desktop->GetTopLevelWindows();
    std::reverse(windows.begin(), windows.end());

    for (uint32_t hwnd : windows) {
         // BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lParam);
         std::vector<uint32_t> args = { hwnd, (uint32_t)lParam };
         uint32_t res = guest::call((uint32_t)(uintptr_t)lpEnumFunc, args);
         if (res == 0) return 0; // Stop enumeration
    }
    return 1;
}


int EnumChildWindows(void* hWndParent, void* lpEnumFunc, uint32_t lParam) {
    // Every descendant, a child's own children right after it. Snapshot first so
    // windows created or destroyed by the callback don't disturb the walk.
    // Unreal localizes dialog controls (IDC_* placeholders -> .int strings) here.
    if (!s_desktop || !lpEnumFunc || !hWndParent) return 0;

    std::vector<uint32_t> handles;
    std::function<void(uint32_t)> collect = [&](uint32_t parent) {
        VirtualWindow* win = s_desktop->GetWindow(parent);
        if (!win) return;
        std::vector<uint32_t> children = win->children;
        for (uint32_t child : children) {
            // children keeps destroyed/reparented handles; trust only live links.
            VirtualWindow* cw = s_desktop->GetWindow(child);
            if (!cw || cw->parentHandle != parent) continue;
            handles.push_back(child);
            collect(child);
        }
    };
    collect((uint32_t)(uintptr_t)hWndParent);

    for (uint32_t hwnd : handles) {
        if (!s_desktop->GetWindow(hwnd)) continue;
        if (guest::call((uint32_t)(uintptr_t)lpEnumFunc, {hwnd, lParam}) == 0) break;
    }
    return 1;
}


// Every top-level window the thread created (WS_CHILD windows are not listed).
// Snapshot first so the callback may create or destroy windows. VCL's modal
// loop disables the thread's other windows through this; as a no-op, the
// window under a modal dialog stayed clickable, and a click there could open
// a second modal dialog on top of the first.
int EnumThreadWindows(uint32_t dwThreadId, void* lpfn, uint32_t lParam) {
    if (!s_desktop || !lpfn) return 0;
    // The thread's top-level windows, top to bottom in Z-order like EnumWindows.
    std::vector<uint32_t> handles;
    const std::vector<uint32_t> tops = s_desktop->GetTopLevelWindows();
    for (auto it = tops.rbegin(); it != tops.rend(); ++it) {
        const VirtualWindow* win = s_desktop->GetWindow(*it);
        if (!win || win->ownerThreadId != dwThreadId || !s_windowToClass.count(*it)) continue;
        handles.push_back(*it);
    }
    for (uint32_t hwnd : handles) {
        if (!s_desktop->GetWindow(hwnd)) continue;
        if (guest::call((uint32_t)(uintptr_t)lpfn, {hwnd, lParam}) == 0) return 0;
    }
    return 1;
}

// EnumDisplayDevices' lpDevice: NULL lists the adapters; an adapter's name
// lists its monitors (XP); anything else lists nothing.
namespace {
enum class DisplayDeviceQuery { Adapters, Monitors, None };
DisplayDeviceQuery DisplayDeviceQueryFor(const std::string& device, bool given) {
    if (!given) return DisplayDeviceQuery::Adapters;
    std::string upper;
    for (char c : device) upper += (char)std::toupper((unsigned char)c);
    return upper == "\\\\.\\DISPLAY1" ? DisplayDeviceQuery::Monitors : DisplayDeviceQuery::None;
}
// The one monitor on \\.\DISPLAY1, as XP names a monitor without a driver.
const char kMonitorName[] = "\\\\.\\DISPLAY1\\Monitor0";
const char kMonitorString[] = "Default Monitor";
const char kMonitorId[] = "Monitor\\Default_Monitor\\{4D36E96E-E325-11CE-BFC1-08002BE10318}\\0000";
constexpr uint32_t kMonitorState = 0x1 | 0x2; // DISPLAY_DEVICE_ACTIVE | DISPLAY_DEVICE_ATTACHED
} // namespace

int EnumDisplayDevicesA(const char* lpDevice, uint32_t iDevNum, void* lpDisplayDevice, uint32_t dwFlags) {
    if (iDevNum > 0) return 0;
    const DisplayDeviceQuery query = DisplayDeviceQueryFor(lpDevice ? guest::read_string(lpDevice) : std::string(), lpDevice != nullptr);
    if (query == DisplayDeviceQuery::None) return 0;
    if (query == DisplayDeviceQuery::Monitors) {
        uint8_t* ptr = (lpDisplayDevice) ? guest::ptr((uintptr_t)lpDisplayDevice) : nullptr;
        if (!ptr) return 0;
        // DISPLAY_DEVICEA: cb, DeviceName[32] @4, DeviceString[128] @36, StateFlags @164, DeviceID[128] @168, DeviceKey[128] @296
        const uint32_t cb = *(uint32_t*)ptr;
        if (cb < 424) return 0;
        memset(ptr + 4, 0, cb - 4);
        strcpy((char*)(ptr + 4), kMonitorName);
        strcpy((char*)(ptr + 36), kMonitorString);
        *(uint32_t*)(ptr + 164) = kMonitorState;
        strcpy((char*)(ptr + 168), kMonitorId);
        return 1;
    }
    
    if (lpDisplayDevice) {
        uint8_t* ptr = guest::ptr((uintptr_t)lpDisplayDevice);
        if (ptr) {
            // cb is at offset 0 (DWORD)
            uint32_t cb = *(uint32_t*)ptr;
            if (cb >= 424) { // DISPLAY_DEVICEA size
                memset(ptr + 4, 0, cb - 4);
                // DeviceName at offset 4 (32 chars)
                strcpy((char*)(ptr + 4), "\\\\.\\DISPLAY1");
                // DeviceString at offset 36 (128 chars)
                strcpy((char*)(ptr + 36), "Flatlift Virtual Display");
                // StateFlags at offset 164
                *(uint32_t*)(ptr + 164) = 0x01 | 0x04; // DISPLAY_DEVICE_ATTACHED_TO_DESKTOP | DISPLAY_DEVICE_PRIMARY_DEVICE
            }
        }
    }
    return 1;
}


int EnumDisplayDevicesW(void* lpDevice, uint32_t iDevNum, void* lpDisplayDevice, uint32_t dwFlags) {
    if (iDevNum > 0) return 0;
    std::string device;
    if (const uint8_t* dp = lpDevice ? guest::ptr((uintptr_t)lpDevice) : nullptr)
        for (size_t i = 0; i < 260; ++i) {
            const uint16_t c = (uint16_t)(dp[i * 2] | (dp[i * 2 + 1] << 8));
            if (!c) break;
            device += c < 0x80 ? (char)c : '?';
        }
    const DisplayDeviceQuery query = DisplayDeviceQueryFor(device, lpDevice != nullptr);
    if (query == DisplayDeviceQuery::None) return 0;

    uint8_t* ptr = (lpDisplayDevice) ? guest::ptr((uintptr_t)lpDisplayDevice) : nullptr;
    if (!ptr) return 0;
    // DISPLAY_DEVICEW: cb, DeviceName[32] @4, DeviceString[128] @68, StateFlags @324, DeviceID[128] @328, DeviceKey[128] @584
    uint32_t cb = *(uint32_t*)ptr;
    if (cb < 840) return 0;
    memset(ptr + 4, 0, cb - 4);
    auto putW = [ptr](size_t off, const char* s) {
        for (size_t i = 0; s[i]; i++) *(uint16_t*)(ptr + off + i * 2) = (uint16_t)s[i];
    };
    if (query == DisplayDeviceQuery::Monitors) {
        putW(4, kMonitorName);
        putW(68, kMonitorString);
        *(uint32_t*)(ptr + 324) = kMonitorState;
        putW(328, kMonitorId);
        return 1;
    }
    putW(4, "\\\\.\\DISPLAY1");
    putW(68, "Flatlift Virtual Display");
    *(uint32_t*)(ptr + 324) = 0x01 | 0x04; // DISPLAY_DEVICE_ATTACHED_TO_DESKTOP | DISPLAY_DEVICE_PRIMARY_DEVICE
    return 1;
}


// Display modes EnumDisplaySettings reports: the DirectDraw EnumDisplayModes list at the
// depths GDI offers (8/16/32), or its limitmodes subset, plus the current mode.
namespace {
struct DisplaySettingsMode { uint32_t w, h, bpp; };

std::vector<DisplaySettingsMode> DisplaySettingsModes(uint32_t curW, uint32_t curH, uint32_t curBpp) {
    static const uint32_t kSizes[][2] = {
        {320, 200}, {320, 240}, {400, 300}, {512, 384}, {640, 400}, {640, 480}, {800, 600},
        {1024, 600}, {1024, 768}, {1152, 864}, {1280, 720}, {1280, 768}, {1280, 960},
        {1280, 1024}, {1600, 900}, {1600, 1200}, {1920, 1080},
    };
    static const uint32_t kLimitedSizes[][2] = {{320, 240}, {640, 480}, {800, 600}, {1280, 960}};
    const bool limited = GetInstance() && GetInstance()->GetGameSettings().limitDisplayModes;
    std::vector<DisplaySettingsMode> modes;
    for (uint32_t bpp : {8u, 16u, 32u}) {
        if (limited && bpp == 32) continue;
        if (limited) for (const auto& sz : kLimitedSizes) modes.push_back({sz[0], sz[1], bpp});
        else for (const auto& sz : kSizes) modes.push_back({sz[0], sz[1], bpp});
    }
    const bool listed = std::any_of(modes.begin(), modes.end(), [&](const DisplaySettingsMode& m) {
        return m.w == curW && m.h == curH && m.bpp == curBpp;
    });
    if (!listed && curW && curH && curBpp) modes.push_back({curW, curH, curBpp});
    return modes;
}

// DEVMODEA and DEVMODEW differ only by the two 32-character name fields.
void FillDevMode(uint8_t* dm, bool wide, const DisplaySettingsMode& m) {
    const size_t shift = wide ? 64 : 0;
    *(uint16_t*)(dm + (wide ? 68 : 36)) = wide ? 220 : 156; // dmSize
    *(uint32_t*)(dm + (wide ? 72 : 40)) = 0x00040000 | 0x00080000 | 0x00100000 | 0x00200000 | 0x00400000;
    *(uint32_t*)(dm + 104 + shift) = m.bpp;           // dmBitsPerPel
    *(uint32_t*)(dm + 108 + shift) = m.w;             // dmPelsWidth
    *(uint32_t*)(dm + 112 + shift) = m.h;             // dmPelsHeight
    *(uint32_t*)(dm + 116 + shift) = 0;               // dmDisplayFlags
    *(uint32_t*)(dm + 120 + shift) = 60;              // dmDisplayFrequency
}
}

int EnumDisplaySettingsImpl(uint32_t iModeNum, void* lpDevMode, bool wide) {
    const uint32_t curBpp = User32::display_mode().bpp > 0 ? (uint32_t)User32::display_mode().bpp : 32;
    const auto modes = DisplaySettingsModes((uint32_t)User32::display_mode().width, (uint32_t)User32::display_mode().height, curBpp);
    DisplaySettingsMode mode;
    if (iModeNum == 0xFFFFFFFF || iModeNum == 0xFFFFFFFE) { // ENUM_CURRENT_SETTINGS / ENUM_REGISTRY_SETTINGS
        mode = {(uint32_t)User32::display_mode().width, (uint32_t)User32::display_mode().height, curBpp};
    } else if (iModeNum < modes.size()) {
        mode = modes[iModeNum];
    } else {
        return 0; // end of the list
    }
    uint8_t* dm = (lpDevMode) ? guest::ptr((uintptr_t)lpDevMode) : nullptr;
    if (dm) FillDevMode(dm, wide, mode);
    return 1;
}


int EnumDisplaySettingsA(const char* lpszDeviceName, uint32_t iModeNum, void* lpDevMode) {
    return EnumDisplaySettingsImpl(iModeNum, lpDevMode, false);
}

int EnumDisplaySettingsW(const wchar_t* lpszDeviceName, uint32_t iModeNum, void* lpDevMode) {
    return EnumDisplaySettingsImpl(iModeNum, lpDevMode, true);
}

int EnumDisplaySettingsExA(const char* lpszDeviceName, uint32_t iModeNum, void* lpDevMode, uint32_t dwFlags) {
    return EnumDisplaySettingsImpl(iModeNum, lpDevMode, false);
}

int EnumDisplaySettingsExW(const wchar_t* lpszDeviceName, uint32_t iModeNum, void* lpDevMode, uint32_t dwFlags) {
    return EnumDisplaySettingsImpl(iModeNum, lpDevMode, true);
}

int ChangeDisplaySettingsImpl(void* lpDevMode, uint32_t dwFlags, bool wide) {
    const char* api = wide ? "ChangeDisplaySettingsW" : "ChangeDisplaySettingsA";
    LOG_INFO << "[User32] " << api << " flags=0x" << std::hex << dwFlags << std::dec << std::endl;
    uint8_t* ptr = (lpDevMode) ? guest::ptr((uintptr_t)lpDevMode) : nullptr;
    if (!ptr) { // NULL: back to the registry mode, which is the one we run in
        if (s_desktop) s_desktop->SetGuestDisplayMode(0, 0);
        return 0;
    }
    const size_t shift = wide ? 64 : 0;
    const uint32_t dmFields = *(uint32_t*)(ptr + 40 + shift);
    const uint32_t width = (dmFields & 0x00080000) ? *(uint32_t*)(ptr + 108 + shift) : (uint32_t)User32::display_mode().width;
    const uint32_t height = (dmFields & 0x00100000) ? *(uint32_t*)(ptr + 112 + shift) : (uint32_t)User32::display_mode().height;
    const uint32_t bpp = (dmFields & 0x00040000) ? *(uint32_t*)(ptr + 104 + shift) : (uint32_t)User32::display_mode().bpp;

    if (dwFlags & 0x00000002) { // CDS_TEST: only say whether the mode could be set
        const uint32_t curBpp = User32::display_mode().bpp > 0 ? (uint32_t)User32::display_mode().bpp : 32;
        const auto modes = DisplaySettingsModes((uint32_t)User32::display_mode().width, (uint32_t)User32::display_mode().height, curBpp);
        const bool ok = std::any_of(modes.begin(), modes.end(), [&](const DisplaySettingsMode& m) {
            return m.w == width && m.h == height && (bpp == 0 || m.bpp == bpp);
        });
        LOG_INFO << "[User32] " << api << " CDS_TEST " << width << "x" << height << "@" << bpp
                 << (ok ? " ok" : " BADMODE") << std::endl;
        return ok ? 0 : -2; // DISP_CHANGE_SUCCESSFUL : DISP_CHANGE_BADMODE
    }

    User32::display_mode().width = (int)width;
    User32::display_mode().height = (int)height;
    DDraw::s_ddrawWidth = width;
    DDraw::s_ddrawHeight = height;
    if (bpp != 0) User32::display_mode().bpp = (int)bpp;

    if (s_desktop) {
        s_desktop->SetResolution((int)width, (int)height);
        s_desktop->SetGuestDisplayMode((int)width, (int)height);
        if (DDraw::CooperativeWindow() != 0) {
            s_desktop->UpdateFullscreenWindowSize(DDraw::CooperativeWindow(), (int)width, (int)height);
        }
    }
    RequestDisplayModeResize((int)width, (int)height);
    LOG_INFO << "[User32] " << api << " applied " << width << "x" << height << "@" << User32::display_mode().bpp << std::endl;
    return 0; // DISP_CHANGE_SUCCESSFUL
}

int ChangeDisplaySettingsA(void* lpDevMode, uint32_t dwFlags) {
    return ChangeDisplaySettingsImpl(lpDevMode, dwFlags, false);
}

int ChangeDisplaySettingsW(void* lpDevMode, uint32_t dwFlags) {
    return ChangeDisplaySettingsImpl(lpDevMode, dwFlags, true);
}

int ChangeDisplaySettingsExA(const char* lpszDeviceName, void* lpDevMode, void* hWnd, uint32_t dwFlags, void* lParam) {
    std::string device = lpszDeviceName ? guest::read_string(lpszDeviceName) : "";
    LOG_INFO << "[User32] ChangeDisplaySettingsExA device=" << (device.empty() ? "NULL" : device) << " flags=0x" << std::hex << dwFlags << std::dec << std::endl;
    return ChangeDisplaySettingsA(lpDevMode, dwFlags);
}

int ChangeDisplaySettingsExW(const wchar_t* lpszDeviceName, void* lpDevMode, void* hWnd, uint32_t dwFlags, void* lParam) {
    LOG_INFO << "[User32] ChangeDisplaySettingsExW flags=0x" << std::hex << dwFlags << std::dec << std::endl;
    return ChangeDisplaySettingsW(lpDevMode, dwFlags);
}

int QueryDisplayConfig(uint32_t flags, uint32_t* numPathArrayElements, void* pathArray, uint32_t* numModeInfoArrayElements, void* modeInfoArray, uint32_t* currentTopologyId) {
    return 0x00000057;
}

int DisplayConfigGetDeviceInfo(void* requestPacket) {
    return 0x00000057;
}

int GetDisplayConfigBufferSizes(uint32_t flags, uint32_t* numPathArrayElements, uint32_t* numModeInfoArrayElements) {
    return 0x00000057; 
}

int UpdateLayeredWindow(void* hwnd, void* hdcDst, void* pptDst, void* psize, void* hdcSrc, void* pptSrc, uint32_t crKey, void* pblend, uint32_t dwFlags) {
    uint32_t handle = (uint32_t)(uintptr_t)hwnd;
    VirtualWindow* win = (s_desktop && handle) ? s_desktop->GetWindow(handle) : nullptr;
    if (!win) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    if (!(win->extStyle & 0x00080000u /* WS_EX_LAYERED */)) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    {
        if (pptDst && guest::ptr((uint64_t)(uintptr_t)pptDst)) {
            win->rect.x = (int32_t)guest::rd32((uint64_t)(uintptr_t)pptDst);
            win->rect.y = (int32_t)guest::rd32((uint64_t)(uintptr_t)pptDst + 4);
        }
        if (psize && guest::ptr((uint64_t)(uintptr_t)psize)) {
            win->rect.w = (int32_t)guest::rd32((uint64_t)(uintptr_t)psize);
            win->rect.h = (int32_t)guest::rd32((uint64_t)(uintptr_t)psize + 4);
        }
    }
    return 1;
}

int UpdateLayeredWindowIndirect(void* hwnd, void* pULWInfo) { return 0; }

int SetLayeredWindowAttributes(void* hwnd, uint32_t crKey, uint8_t bAlpha, uint32_t dwFlags) { return 1; }

// MyGetQueueStatus impl lives in MessageQueue.cpp (next to the queue helpers).

// Device notifications (WM_DEVICECHANGE registrations). Wine's checks: flags, a window
// recipient unless DEVICE_NOTIFY_SERVICE_HANDLE, and a NULL, device-interface or handle
// filter. Destiny has no device arrival/removal events to deliver; the registration is
// a real handle that UnregisterDeviceNotification takes back.
namespace {
std::mutex s_devNotifyMutex;
std::unordered_set<uint32_t> s_devNotifyHandles;
uint32_t s_devNotifyNext = 0xDE000001;
}

void* RegisterDeviceNotificationW(void* hRecipient, void* NotificationFilter, uint32_t Flags) {
    constexpr uint32_t DEVICE_NOTIFY_SERVICE_HANDLE = 0x1, DEVICE_NOTIFY_ALL_INTERFACE_CLASSES = 0x4;
    constexpr uint32_t DBT_DEVTYP_DEVICEINTERFACE = 5, DBT_DEVTYP_HANDLE = 6;
    if (Flags & ~(DEVICE_NOTIFY_SERVICE_HANDLE | DEVICE_NOTIFY_ALL_INTERFACE_CLASSES)) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return nullptr;
    }
    if (!(Flags & DEVICE_NOTIFY_SERVICE_HANDLE) && !IsWindow(hRecipient)) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return nullptr;
    }
    if (NotificationFilter) {
        // DEV_BROADCAST_HDR: dbch_size, dbch_devicetype, dbch_reserved
        const uint32_t type = guest::rd32((uintptr_t)NotificationFilter + 4);
        if (type != DBT_DEVTYP_DEVICEINTERFACE && type != DBT_DEVTYP_HANDLE) {
            guest::set_last_error(13); // ERROR_INVALID_DATA
            return nullptr;
        }
    }
    std::lock_guard<std::mutex> lock(s_devNotifyMutex);
    const uint32_t handle = s_devNotifyNext++;
    s_devNotifyHandles.insert(handle);
    return (void*)(uintptr_t)handle;
}

// The A filter differs only in dbcc_name's character type, which isn't read.
void* RegisterDeviceNotificationA(void* hRecipient, void* NotificationFilter, uint32_t Flags) {
    return RegisterDeviceNotificationW(hRecipient, NotificationFilter, Flags);
}

int UnregisterDeviceNotification(void* Handle) {
    std::lock_guard<std::mutex> lock(s_devNotifyMutex);
    if (!s_devNotifyHandles.erase((uint32_t)(uintptr_t)Handle)) {
        // Non-null faulting pointers return ERROR_SERVICE_SPECIFIC_ERROR (1066).
        uint32_t err = (Handle && !guest::ptr((uintptr_t)Handle)) ? 1066u : 6u;
        guest::set_last_error(err);
        return 0;
    }
    return 1;
}

void DisableProcessWindowsGhosting() {}

int SetCaretPos(int x, int y) { return 1; }

int DestroyCaret() { return 1; }

int CreateCaret(void* hWnd, void* hBitmap, int nWidth, int nHeight) { return 1; }

int GetCaretPos(void* lpPoint) {
    if (lpPoint) {
        guest::wr32((uintptr_t)lpPoint, 0);
        guest::wr32((uintptr_t)lpPoint + 4, 0);
    }
    return 0;
}

int HideCaret(void* hWnd) {
    LOG_INFO << "[User32] HideCaret hWnd=0x" << std::hex << (uintptr_t)hWnd << std::dec << std::endl;
    return 1;
}


int ShowCaret(void* hWnd) {
    LOG_INFO << "[User32] ShowCaret hWnd=0x" << std::hex << (uintptr_t)hWnd << std::dec << std::endl;
    return 1;
}


uint32_t GetCaretBlinkTime() { return 530; }

int GetGUIThreadInfo(uint32_t idThread, void* lpGUIFlags) {
    struct GuiThreadInfo32 {
        uint32_t size, flags, active, focus, capture, menuOwner, moveSize, caret;
        int32_t caretRect[4];
    };
    auto* out = lpGUIFlags ? guest::ptr((uintptr_t)lpGUIFlags) : nullptr;
    if (!out || guest::rd32((uintptr_t)lpGUIFlags) != sizeof(GuiThreadInfo32)) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    const uint32_t currentThread = GetCurrentThreadId();
    if (!idThread) idThread = WindowThreadOf(s_activeWindow);
    if (!idThread) idThread = currentThread;
    if (idThread != currentThread) {
        const uint32_t thread = FlGuestThreadHandle(idThread);
        if (!thread || !guest::thread_active(thread)) {
            guest::set_last_error(1444); // ERROR_INVALID_THREAD_ID
            return 0;
        }
    }
    auto threadWindow = [&](uint32_t hwnd) {
        const VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
        return win && (win->ownerThreadId == idThread || (!win->ownerThreadId && idThread == currentThread)) ? hwnd : 0u;
    };
    GuiThreadInfo32 info{};
    info.size = sizeof(info);
    info.active = threadWindow(s_activeWindow);
    info.focus = threadWindow(s_focusedWindow);
    info.capture = threadWindow(s_captureWindow);
    if (s_menuCaptureOwner && s_menuCaptureThread == idThread) {
        info.flags |= 4u; // GUI_INMENUMODE
        info.menuOwner = threadWindow(s_menuCaptureOwner);
    }
    guest::write((uintptr_t)lpGUIFlags, &info, sizeof(info));
    return 1;
}

static std::string WindowPropKeyA(const char* lpString) {
    if ((uintptr_t)lpString < 0x10000) {
        return "atom:" + std::to_string((uint32_t)(uintptr_t)lpString);
    }
    return guest::read_string(lpString);
}

static std::string WindowPropKeyW(const wchar_t* lpString) {
    if ((uintptr_t)lpString < 0x10000) {
        return "atom:" + std::to_string((uint32_t)(uintptr_t)lpString);
    }
    std::wstring w = guest::read_wstring(lpString);
    std::string s;
    s.reserve(w.size());
    for (wchar_t ch : w) s.push_back(static_cast<char>(ch & 0xFF));
    return s;
}

static int SetWindowPropKey(void* hWnd, const std::string& key, void* hData, const char* apiName,
                            std::unordered_map<uint32_t, std::unordered_map<std::string, uint32_t>>& props) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    props[handle][key] = (uint32_t)(uintptr_t)hData;
    LOG_INFO << "[User32] " << apiName << " hWnd=0x" << std::hex << handle << " key=" << key << " value=0x" << (uintptr_t)hData << std::dec << std::endl;
    return 1;
}


static void* GetWindowPropKey(void* hWnd, const std::string& key, const char* apiName,
                              std::unordered_map<uint32_t, std::unordered_map<std::string, uint32_t>>& props) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    auto it = props.find(handle);
    if (it != props.end()) {
        auto it2 = it->second.find(key);
        if (it2 != it->second.end()) {
            LOG_INFO << "[User32] " << apiName << " hWnd=0x" << std::hex << handle << " key=" << key << std::dec << std::endl;
            return (void*)(uintptr_t)it2->second;
        }
    }
    return nullptr;
}

static void* RemoveWindowPropKey(void* hWnd, const std::string& key, const char* apiName,
                                 std::unordered_map<uint32_t, std::unordered_map<std::string, uint32_t>>& props) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    auto it = props.find(handle);
    if (it != props.end()) {
        auto it2 = it->second.find(key);
        if (it2 != it->second.end()) {
            uint32_t val = it2->second;
            it->second.erase(it2);
            LOG_INFO << "[User32] " << apiName << " hWnd=0x" << std::hex << handle << " key=" << key << std::dec << std::endl;
            return (void*)(uintptr_t)val;
        }
    }
    return nullptr;
}

int SetPropA(void* hWnd, const char* lpString, void* hData) {
    if (!lpString) return 0;
    return SetWindowPropKey(hWnd, WindowPropKeyA(lpString), hData, "SetPropA", s_windowProps);
}

int SetPropW(void* hWnd, const wchar_t* lpString, void* hData) {
    if (!lpString) return 0;
    return SetWindowPropKey(hWnd, WindowPropKeyW(lpString), hData, "SetPropW", s_windowProps);
}

void* GetPropA(void* hWnd, const char* lpString) {
    if (!lpString) return nullptr;
    return GetWindowPropKey(hWnd, WindowPropKeyA(lpString), "GetPropA", s_windowProps);
}

void* GetPropW(void* hWnd, const wchar_t* lpString) {
    if (!lpString) return nullptr;
    return GetWindowPropKey(hWnd, WindowPropKeyW(lpString), "GetPropW", s_windowProps);
}

void* RemovePropA(void* hWnd, const char* lpString) {
    if (!lpString) return nullptr;
    return RemoveWindowPropKey(hWnd, WindowPropKeyA(lpString), "RemovePropA", s_windowProps);
}

void* RemovePropW(void* hWnd, const wchar_t* lpString) {
    if (!lpString) return nullptr;
    return RemoveWindowPropKey(hWnd, WindowPropKeyW(lpString), "RemovePropW", s_windowProps);
}

uint32_t SetWindowContextHelpId(void* hWnd, uint32_t dwContextHelpId) {
    return 0;
}

int SetProcessDPIAware() {
    return 1;
}



// MyInvalidateRgn is implemented in WindowState.cpp alongside MyInvalidateRect.


int CharToOemA(const char* pszSrc, char* pszDst) {
    if (!pszSrc || !pszDst) return 0;
    const std::string src = guest::read_string(pszSrc);
    return CharToOemBuffA(pszSrc, pszDst, (uint32_t)src.size() + 1);
}

int CharToOemBuffW(const wchar_t* src, char* dst, uint32_t length) {
    if (!src || !dst) return 0;
    if (!length) return 1;
    return WideCharToMultiByte(1 /* CP_OEMCP */, 0, src, (int)length,
                               dst, (int)length, nullptr, nullptr) != 0;
}

int CharToOemW(const wchar_t* src, char* dst) {
    if (!src || !dst) return 0;
    return CharToOemBuffW(src, dst, (uint32_t)guest::read_wstring(src).size() + 1);
}

int OemToCharBuffW(const char* src, wchar_t* dst, uint32_t length) {
    if (!src || !dst) return 0;
    if (!length) return 1;
    return MultiByteToWideChar(1 /* CP_OEMCP */, 0x0005 /* MB_PRECOMPOSED | MB_USEGLYPHCHARS */,
                               src, (int)length, dst, (int)length) != 0;
}

int OemToCharW(const char* src, wchar_t* dst) {
    if (!src || !dst) return 0;
    return OemToCharBuffW(src, dst, (uint32_t)guest::read_string(src).size() + 1);
}

static int BroadcastSystemMessageImpl(uint32_t flags, void* lpInfo, uint32_t msg, uint32_t wParam, uint32_t lParam, void* pbsmInfo, bool unicode) {
    (void)lpInfo; (void)pbsmInfo;
    if (flags & 0x80000000u) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    if (!s_desktop) return 1;
    std::vector<uint32_t> windows = s_desktop->GetTopLevelWindows();
    if (flags & 0x00000010u) { // BSF_POSTMESSAGE
        for (uint32_t hwnd : windows) {
            if (unicode) PostMessageW((void*)(uintptr_t)hwnd, msg, wParam, lParam);
            else PostMessageA((void*)(uintptr_t)hwnd, msg, wParam, lParam);
        }
        return 1;
    }
    for (uint32_t hwnd : windows) {
        int res = unicode ? SendMessageW((void*)(uintptr_t)hwnd, msg, wParam, lParam)
                          : SendMessageA((void*)(uintptr_t)hwnd, msg, wParam, lParam);
        if ((flags & 0x00000001u) && (uint32_t)res == 0x424D5144u) { // BSF_QUERY & BROADCAST_QUERY_DENY
            return 0;
        }
    }
    return 1;
}

int BroadcastSystemMessageA(uint32_t flags, void* lpInfo, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    return BroadcastSystemMessageImpl(flags, lpInfo, msg, wParam, lParam, nullptr, false);
}

int BroadcastSystemMessageW(uint32_t flags, void* lpInfo, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    return BroadcastSystemMessageImpl(flags, lpInfo, msg, wParam, lParam, nullptr, true);
}

int BroadcastSystemMessageExA(uint32_t flags, void* lpInfo, uint32_t msg, uint32_t wParam, uint32_t lParam, void* pbsmInfo) {
    return BroadcastSystemMessageImpl(flags, lpInfo, msg, wParam, lParam, pbsmInfo, false);
}

int BroadcastSystemMessageExW(uint32_t flags, void* lpInfo, uint32_t msg, uint32_t wParam, uint32_t lParam, void* pbsmInfo) {
    return BroadcastSystemMessageImpl(flags, lpInfo, msg, wParam, lParam, pbsmInfo, true);
}
} // namespace User32
