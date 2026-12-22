// Description: Shared non-static helpers used across multiple subsystem files. Include first.
#include "user32_internal.hpp"
#include "../../presentation/VulkanPresenter.h"
#include <cmath>
#include <SDL3/SDL.h>
#include "sdl/relative_mouse.h"
#include "wm/HostCanvas.h"
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <unordered_set>

// ============================================================

// A menu holds capture for its owner while callbacks run. Public capture
// APIs on that input thread cannot replace or release the menu's capture.
namespace User32 {
uint32_t s_menuCaptureOwner = 0;
uint32_t s_menuCaptureThread = 0;

// WM_SETFONT / the dialog font: keep the handle for WM_GETFONT and its LOGFONT
// for the Desktop, which draws the HLE controls' text with that font.
void SetWindowFontHandle(VirtualWindow* win, uint32_t hfont) {
    if (!win) return;
    win->fontHandle = hfont;
    ControlFont font;
    Gdi32::LogFontW lf;
    if (hfont && GetFontLogFont(hfont, lf) && !lf.faceName.empty()) {
        font.height = lf.height;
        font.weight = lf.weight;
        font.italic = lf.italic;
        font.charSet = lf.charSet;
        font.quality = lf.quality;
        font.pitchAndFamily = lf.pitchAndFamily;
        for (size_t i = 0; i < lf.faceName.size() && i < sizeof(font.face) - 1; ++i)
            font.face[i] = lf.faceName[i] < 0x100 ? (char)lf.faceName[i] : '?';
    }
    if (font != win->font) {
        win->font = font;
        win->needsRepaint = true;
    }
}

void SyncHostCursorToDesktopPos(int x, int y) {
    if (IsHostInputSuppressed()) return;
    if (fl_sdl_relative_mouse()) return;
    SDL_Window* win = SDL_GetMouseFocus();
    if (!win) win = SDL_GetKeyboardFocus();
    if (!win) return;
    extern std::atomic<bool> s_externalVulkanActive;
    if (!s_externalVulkanActive && s_desktop && g_vulkanPresenter.IsInitialized()) {
        VulkanPresenter::ContentMapping mapping;
        int ww, wh; SDL_GetWindowSize(win, &ww, &wh);
        float wx, wy;
        if (g_vulkanPresenter.GetContentMapping(mapping) &&
            mapping.CanvasToWindow(ww, wh, s_desktop->GetScreenWidth(), s_desktop->GetScreenHeight(), x, y, wx, wy)) {
            SDL_WarpMouseInWindow(win, (int)std::lround(wx), (int)std::lround(wy));
            return;
        }
    }
    if (Desktop* desktop = GetDesktop()) {
        SDL_Rect crop;
        if (desktop->GetEffectiveCrop(desktop->GetScreenWidth(), desktop->GetScreenHeight(), crop)) {
            x -= crop.x;
            y -= crop.y;
            if (desktop->GetRenderer()) {
                float windowX, windowY;
                GetHostCanvas().RenderToWindow((float)x, (float)y, windowX, windowY);
                x = (int)windowX;
                y = (int)windowY;
            }
        }
    }
    SDL_WarpMouseInWindow(win, x, y);
}

void LogHostInputState(const char* tag) {
    SDL_Window* keyWin = SDL_GetKeyboardFocus();
    SDL_Window* mouseWin = SDL_GetMouseFocus();
    uint32_t keyFlags = keyWin ? SDL_GetWindowFlags(keyWin) : 0;
    uint32_t mouseFlags = mouseWin ? SDL_GetWindowFlags(mouseWin) : 0;
    LOG_INFO << "[HostInput] " << tag
             << " rel=" << (fl_sdl_relative_mouse() ? 1 : 0)
             << " keyWin=" << keyWin
             << " keyFlags=0x" << std::hex << keyFlags
             << " mouseWin=" << mouseWin
             << " mouseFlags=0x" << mouseFlags
             << std::dec
             << " keyGrab=" << (keyWin && SDL_GetWindowMouseGrab(keyWin) ? 1 : 0)
             << " mouseGrab=" << (mouseWin && SDL_GetWindowMouseGrab(mouseWin) ? 1 : 0)
             << " guestCapture=0x" << std::hex << GetCaptureWindow()
             << " guestFocus=0x" << GetFocusedWindow()
             << std::dec << std::endl;
}

void SyncHostAbsoluteMouseCapture(bool enable) {
    if (IsHostInputSuppressed()) return;
    if (fl_sdl_relative_mouse()) return;
    SDL_Window* win = SDL_GetMouseFocus();
    if (!win) win = SDL_GetKeyboardFocus();
    if (win) {
        SDL_SetWindowMouseGrab(win, enable ? true : false);
    }
    LogHostInputState(enable ? "SyncHostAbsoluteMouseCapture ON" : "SyncHostAbsoluteMouseCapture OFF");
}

// Copies narrow text into a guest UTF-16 buffer of maxChars (including the NUL),
// truncating like GetWindowTextW. Host wchar_t is 4 bytes on Linux, so guest
// wide strings must never be written through wchar_t*. Returns chars copied.
int WriteGuestUtf16(uint32_t addr, const std::string& text, size_t maxChars) {
    if (!addr || maxChars == 0) return 0;
    uint16_t* dst = (uint16_t*)guest::ptr(addr);
    if (!dst) return 0;
    size_t len = std::min(text.size(), maxChars - 1);
    for (size_t i = 0; i < len; ++i) dst[i] = (uint8_t)text[i];
    dst[len] = 0;
    return (int)len;
}

// BS_OWNERDRAW button: its parent draws it on WM_DRAWITEM (Unreal's WCoolButton).
bool IsOwnerDrawButton(const VirtualWindow* win) {
    if (!win || win->parentHandle == 0 || (win->style & 0xF) != 0xB) return false; // BS_OWNERDRAW
    std::string name = win->className;
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return name == "button" || name == "atom:32768";
}

// ============================================================
// USER32 stubs
// ============================================================

int TranslateMDISysAccel(void* hWndClient, void* lpMsg) {
    LOG_INFO << "[USER32] TranslateMDISysAccel hWndClient=0x" << std::hex << (uint32_t)(uintptr_t)hWndClient << std::dec << std::endl;
    return 0; // FALSE - not processed
}

uint32_t GetTabbedTextExtentA(void* hdc, const char* lpString, int wCount, int nTabPositions, const int* lpnTabs) {
    if (uint32_t r = 0; Gdi32::TtTabbedText(hdc, 0, 0, lpString, wCount, nTabPositions, lpnTabs, 0, false, false, r)) return r;
    std::string str;
    if (lpString) {
        uint8_t* ptr = guest::ptr((uintptr_t)lpString);
        if (ptr) {
            int len = (wCount > 0) ? wCount : (int)strlen((const char*)ptr);
            str.assign((const char*)ptr, len);
        }
    }
    LOG_INFO << "[USER32] GetTabbedTextExtentA hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
              << " \"" << str << "\" wCount=" << wCount << " nTabPositions=" << nTabPositions << std::endl;
    // Approximate: width = char count * 8, height = 16
    uint32_t extent = ((uint32_t)str.length() * 8) | (16 << 16);
    return extent;
}

int CharToOemBuffA(const char* lpszSrc, char* lpszDst, uint32_t cchDstLength) {
    if (!lpszSrc || !lpszDst) return 0;
    if (!cchDstLength) return 1;
    uint8_t* src = guest::ptr((uintptr_t)lpszSrc);
    uint8_t* dst = guest::ptr((uintptr_t)lpszDst);
    if (!src || !dst) return 0;
    // Preserve the existing ANSI/OEM mapping; bounded calls copy embedded NULs.
    std::memmove(dst, src, cchDstLength);
    return 1;
}

int IsCharLowerA(char ch) {
    int result = (ch >= 'a' && ch <= 'z') ? 1 : 0;
    LOG_INFO << "[USER32] IsCharLowerA ch='" << (isprint((unsigned char)ch) ? ch : '?') << "' (0x" << std::hex << (int)(unsigned char)ch << std::dec << ") = " << result << std::endl;
    return result;
}

// The ANSI code page's letters: ASCII plus the accented Latin-1 range (not the
// multiplication and division signs).
static bool IsAnsiAlpha(unsigned char c) {
    return isalpha(c) || (c >= 0xC0 && c != 0xD7 && c != 0xF7) || c == 0x8A || c == 0x8C || c == 0x8E ||
           c == 0x9A || c == 0x9C || c == 0x9E || c == 0x9F || c == 0x83 || c == 0xAA || c == 0xB5 || c == 0xBA;
}

int IsCharAlphaA(char ch) {
    return IsAnsiAlpha((unsigned char)ch) ? 1 : 0;
}

int IsCharUpperA(char ch) {
    const unsigned char c = (unsigned char)ch;
    return ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)) ? 1 : 0;
}

int IsCharAlphaNumericA(char ch) {
    int result = (isalnum((unsigned char)ch)) ? 1 : 0;
    LOG_INFO << "[USER32] IsCharAlphaNumericA ch='" << (isprint((unsigned char)ch) ? ch : '?') << "' (0x" << std::hex << (int)(unsigned char)ch << std::dec << ") = " << result << std::endl;
    return result;
}

int IsCharAlphaW(uint32_t ch) {
    return iswalpha((wint_t)(uint16_t)ch) ? 1 : 0;
}

// Single-byte code pages only, as CharNextA.
char* CharNextExA(uint32_t codePage, const char* lpCurrentChar, uint32_t dwFlags) {
    (void)codePage; (void)dwFlags;
    return CharNextA(lpCurrentChar);
}

uint32_t GetDialogBaseUnits() {
    LOG_INFO << "[USER32] GetDialogBaseUnits" << std::endl;
    // Return default dialog base units: 8 horizontal, 16 vertical
    return (8u | (16u << 16));
}



std::unordered_map<uint32_t, ThreadKeyState> s_threadKeyStates;
std::mutex s_threadKeyStatesMutex;

ThreadKeyState& EnsureThreadKeyStateLocked(uint32_t tid) {
    auto it = s_threadKeyStates.find(tid);
    if (it == s_threadKeyStates.end()) {
        ThreadKeyState init;
        for (int vk = 0; vk < 256; ++vk) {
            init.seenSeq[vk] = s_asyncKeySeq[vk].load(std::memory_order_acquire);
        }
        it = s_threadKeyStates.emplace(tid, init).first;
    }
    return it->second;
}



std::unordered_map<uint32_t, TrackMouseState> s_trackMouseStates;
std::mutex s_trackMouseMutex;



std::unordered_map<uint32_t, std::shared_ptr<ThreadWindowState>> s_threadWindowStates;
std::map<std::pair<uint32_t, uint32_t>, int> s_attachRefCounts;
std::mutex s_threadWindowStatesMutex;

std::shared_ptr<ThreadWindowState> EnsureThreadWindowStateLocked(uint32_t tid) {
    auto it = s_threadWindowStates.find(tid);
    if (it == s_threadWindowStates.end()) {
        auto st = std::make_shared<ThreadWindowState>();
        it = s_threadWindowStates.emplace(tid, std::move(st)).first;
    }
    return it->second;
}

uint32_t GetThreadActiveWindow(uint32_t tid) {
    std::lock_guard<std::mutex> lock(s_threadWindowStatesMutex);
    auto it = s_threadWindowStates.find(tid);
    return it != s_threadWindowStates.end() ? it->second->activeWindow : 0;
}

uint32_t GetThreadFocusWindow(uint32_t tid) {
    std::lock_guard<std::mutex> lock(s_threadWindowStatesMutex);
    auto it = s_threadWindowStates.find(tid);
    return it != s_threadWindowStates.end() ? it->second->focusedWindow : 0;
}

bool AreThreadsAttached(uint32_t tid1, uint32_t tid2) {
    if (tid1 == tid2) return true;
    if (tid1 == 0 || tid2 == 0) return false;
    std::lock_guard<std::mutex> lock(s_threadWindowStatesMutex);
    auto it1 = s_threadWindowStates.find(tid1);
    auto it2 = s_threadWindowStates.find(tid2);
    return it1 != s_threadWindowStates.end() && it2 != s_threadWindowStates.end() && it1->second == it2->second;
}

bool IsSyncOnlyMessage(uint32_t msg, uint32_t wParam) {
    if (msg == 0x0219 /* WM_DEVICECHANGE */ && (wParam & 0x8000u)) return true;
    switch (msg) {
        case 0x0001: // WM_CREATE
        case 0x000C: // WM_SETTEXT
        case 0x000D: // WM_GETTEXT
        case 0x0024: // WM_GETMINMAXINFO
        case 0x0046: // WM_WINDOWPOSCHANGING
        case 0x0047: // WM_WINDOWPOSCHANGED
        case 0x004A: // WM_COPYDATA
        case 0x007C: // WM_STYLECHANGING
        case 0x007D: // WM_STYLECHANGED
        case 0x0081: // WM_NCCREATE
        case 0x0083: // WM_NCCALCSIZE
        case 0x0143: // CB_ADDSTRING
        case 0x014A: // CB_INSERTSTRING
        case 0x014C: // CB_FINDSTRING
        case 0x014D: // CB_SELECTSTRING
        case 0x0158: // CB_FINDSTRINGEXACT
        case 0x0180: // LB_ADDSTRING
        case 0x0181: // LB_INSERTSTRING
        case 0x018C: // LB_SELECTSTRING
        case 0x018F: // LB_FINDSTRING
        case 0x01A2: // LB_FINDSTRINGEXACT
            return true;
        default:
            return false;
    }
}

void SetThreadActiveWindow(uint32_t tid, uint32_t hwnd) {
    if (tid == 0) return;
    std::lock_guard<std::mutex> lock(s_threadWindowStatesMutex);
    EnsureThreadWindowStateLocked(tid)->activeWindow = hwnd;
}

void SetThreadFocusWindow(uint32_t tid, uint32_t hwnd) {
    if (tid == 0) return;
    std::lock_guard<std::mutex> lock(s_threadWindowStatesMutex);
    EnsureThreadWindowStateLocked(tid)->focusedWindow = hwnd;
}

void ClearDestroyedWindowFromThreadStates(uint32_t hwnd) {
    if (hwnd == 0) return;
    std::lock_guard<std::mutex> lock(s_threadWindowStatesMutex);
    for (auto& kv : s_threadWindowStates) {
        if (kv.second->activeWindow == hwnd) kv.second->activeWindow = 0;
        if (kv.second->focusedWindow == hwnd) kv.second->focusedWindow = 0;
    }
}

std::vector<uint32_t> CollectAttachedComponentLocked(uint32_t startTid) {
    std::vector<uint32_t> comp;
    std::unordered_set<uint32_t> visited;
    std::deque<uint32_t> q;
    visited.insert(startTid);
    q.push_back(startTid);
    while (!q.empty()) {
        uint32_t u = q.front();
        q.pop_front();
        comp.push_back(u);
        for (const auto& kv : s_attachRefCounts) {
            if (kv.second <= 0) continue;
            uint32_t v = 0;
            if (kv.first.first == u) v = kv.first.second;
            else if (kv.first.second == u) v = kv.first.first;
            if (v != 0 && visited.insert(v).second) q.push_back(v);
        }
    }
    return comp;
}

bool IsWindowOwnedByAnyThread(uint32_t hwnd, const std::vector<uint32_t>& tids) {
    if (hwnd == 0 || !s_desktop) return false;
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win) return false;
    for (uint32_t t : tids) {
        if (win->ownerThreadId == t) return true;
    }
    return false;
}

bool HasThreadMessageQueue(uint32_t tid) {
    std::lock_guard<std::mutex> lock(s_threadKeyStatesMutex);
    return s_threadKeyStates.find(tid) != s_threadKeyStates.end();
}

void EnsureThreadKeyState(uint32_t tid) {
    if (tid == 0) return;
    {
        std::lock_guard<std::mutex> lock(s_threadKeyStatesMutex);
        EnsureThreadKeyStateLocked(tid);
    }
    std::lock_guard<std::mutex> lock(s_threadWindowStatesMutex);
    EnsureThreadWindowStateLocked(tid);
}

void ClearThreadInputState(uint32_t tid) {
    if (tid == 0) return;
    {
        std::lock_guard<std::mutex> lock(s_trackMouseMutex);
        s_trackMouseStates.erase(tid);
    }
    {
        std::lock_guard<std::mutex> lock(s_threadKeyStatesMutex);
        s_threadKeyStates.erase(tid);
    }
    std::lock_guard<std::mutex> lock(s_threadWindowStatesMutex);
    std::vector<uint32_t> peers;
    for (auto it = s_attachRefCounts.begin(); it != s_attachRefCounts.end();) {
        if (it->first.first == tid || it->first.second == tid) {
            uint32_t peer = (it->first.first == tid) ? it->first.second : it->first.first;
            if (it->second > 0 && peer != 0) peers.push_back(peer);
            it = s_attachRefCounts.erase(it);
        } else {
            ++it;
        }
    }
    auto oldIt = s_threadWindowStates.find(tid);
    auto oldShared = (oldIt != s_threadWindowStates.end()) ? oldIt->second : nullptr;
    s_threadWindowStates.erase(tid);
    if (oldShared && !peers.empty()) {
        const uint32_t oldActive = oldShared->activeWindow;
        const uint32_t oldFocus = oldShared->focusedWindow;
        std::unordered_set<uint32_t> done;
        for (uint32_t p : peers) {
            if (!done.insert(p).second) continue;
            auto comp = CollectAttachedComponentLocked(p);
            auto st = std::make_shared<ThreadWindowState>();
            st->activeWindow = IsWindowOwnedByAnyThread(oldActive, comp) ? oldActive : 0;
            st->focusedWindow = IsWindowOwnedByAnyThread(oldFocus, comp) ? oldFocus : 0;
            for (uint32_t t : comp) {
                done.insert(t);
                s_threadWindowStates[t] = st;
            }
        }
    }
}

void UpdateThreadKeyStateOnDequeue(uint32_t tid, const GuestMsg& msg) {
    if (tid == 0) return;
    auto updateVk = [&](uint32_t vk, bool down, bool isRepeat) {
        if (vk >= 256) return;
        std::lock_guard<std::mutex> lock(s_threadKeyStatesMutex);
        ThreadKeyState& st = EnsureThreadKeyStateLocked(tid);
        if (down) {
            if (!isRepeat) st.keys[vk] ^= 0x01;
            st.keys[vk] |= 0x80;
        } else {
            st.keys[vk] &= ~0x80;
        }
        st.seenSeq[vk] = s_asyncKeySeq[vk].load(std::memory_order_acquire);
        if (vk == 0xA0 || vk == 0xA1) {
            if (down) st.keys[0x10] |= 0x80;
            else if (!((st.keys[0xA0] | st.keys[0xA1]) & 0x80)) st.keys[0x10] &= ~0x80;
            st.seenSeq[0x10] = s_asyncKeySeq[0x10].load(std::memory_order_acquire);
        } else if (vk == 0xA2 || vk == 0xA3) {
            if (down) st.keys[0x11] |= 0x80;
            else if (!((st.keys[0xA2] | st.keys[0xA3]) & 0x80)) st.keys[0x11] &= ~0x80;
            st.seenSeq[0x11] = s_asyncKeySeq[0x11].load(std::memory_order_acquire);
        } else if (vk == 0xA4 || vk == 0xA5) {
            if (down) st.keys[0x12] |= 0x80;
            else if (!((st.keys[0xA4] | st.keys[0xA5]) & 0x80)) st.keys[0x12] &= ~0x80;
            st.seenSeq[0x12] = s_asyncKeySeq[0x12].load(std::memory_order_acquire);
        }
    };
    switch (msg.message) {
        case 0x0100: // WM_KEYDOWN
        case 0x0104: // WM_SYSKEYDOWN
            updateVk(msg.wParam & 0xFF, true, (msg.lParam & (1u << 30)) != 0);
            break;
        case 0x0101: // WM_KEYUP
        case 0x0105: // WM_SYSKEYUP
            updateVk(msg.wParam & 0xFF, false, false);
            break;
        case 0x0201: updateVk(0x01, true, false); break;  // WM_LBUTTONDOWN
        case 0x0202: updateVk(0x01, false, false); break; // WM_LBUTTONUP
        case 0x0204: updateVk(0x02, true, false); break;  // WM_RBUTTONDOWN
        case 0x0205: updateVk(0x02, false, false); break; // WM_RBUTTONUP
        case 0x0207: updateVk(0x04, true, false); break;  // WM_MBUTTONDOWN
        case 0x0208: updateVk(0x04, false, false); break; // WM_MBUTTONUP
        case 0x020B: updateVk(((msg.wParam >> 16) & 0xFFFF) == 2 ? 0x06 : 0x05, true, false); break;  // WM_XBUTTONDOWN
        case 0x020C: updateVk(((msg.wParam >> 16) & 0xFFFF) == 2 ? 0x06 : 0x05, false, false); break; // WM_XBUTTONUP
        default: break;
    }
}
} // namespace User32
