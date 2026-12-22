// Description: Window creation, destruction, sizing, and positioning
#include "user32_internal.hpp"
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <unordered_map>

namespace User32 {
std::unordered_map<uint16_t, uint32_t> s_classDCs;
std::unordered_map<uint32_t, uint32_t> s_dcOwnedRgns;

// A CS_CLASSDC class's DC goes with the class (UnregisterClass).
void FreeClassDC(uint16_t atom) {
    auto it = s_classDCs.find(atom);
    if (it == s_classDCs.end()) return;
    const uint32_t dc = it->second;
    s_classDCs.erase(it);
    auto rgnIt = s_dcOwnedRgns.find(dc);
    if (rgnIt != s_dcOwnedRgns.end()) {
        Gdi32::DeleteObject((void*)(uintptr_t)rgnIt->second);
        s_dcOwnedRgns.erase(rgnIt);
    }
    Gdi32::s_deviceContexts.erase(dc);
}
} // namespace User32
#include <vector>
#include <algorithm>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>
#include <set>
#include "Common/ClassicNonClient.h"

// ============================================================

// Dispatch a message synchronously to the guest WndProc (like SendMessage)
// instead of pushing to the queue. Used for system-initiated messages that
// real Windows sends synchronously (WM_SIZE, WM_ACTIVATE, WM_SETFOCUS, etc.).
namespace User32 {
static int MinMaxShowNow(uint32_t handle, int nCmdShow, int wasVisible, bool creation = false);

// WM_PARENTNOTIFY: a child window's creation or destruction is reported to its
// immediate parent unless WS_EX_NOPARENTNOTIFY is set. wParam carries the
// event and the child's ID. Creation/destruction do not notify every ancestor.
static void SendParentNotify(uint32_t hwnd, uint32_t event) {
    if (kWin16Vm || !s_desktop || !CanDeliverActivationNow(hwnd)) return;
    VirtualWindow* child = s_desktop->GetWindow(hwnd);
    if (!child || (child->style & 0xC0000000u) != 0x40000000u /* WS_CHILD, not WS_POPUP */ ||
        (child->extStyle & 0x00000004u /* WS_EX_NOPARENTNOTIFY */)) return;
    const uint32_t wParam = (event & 0xFFFF) | ((child->controlId & 0xFFFF) << 16);
    const uint32_t parent = child->parentHandle;
    if (parent && parent != 0x10001u)
        // A nested synchronous cross-thread send must not defer/replay the
        // enclosing CreateWindow/DestroyWindow trap as though it were that send.
        SendNotifyMessageA((void*)(uintptr_t)parent, 0x0210 /* WM_PARENTNOTIFY */, wParam, hwnd);
}

void SendMessageToWndProc(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    uint32_t wndProc = GetWindowProc(hwnd);
    if (wndProc) {
        guest::call(wndProc, {hwnd, msg, wParam, lParam});
    }
}

void SendGuestNcPaint(uint32_t hwnd) {
    static std::vector<uint32_t> s_active;
    if (kWin16Vm || !s_desktop) return;
    if (std::find(s_active.begin(), s_active.end(), hwnd) != s_active.end()) return;
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win || win->parentHandle != 0 || !win->visible) return;
    const uint32_t proc = GetWindowProc(hwnd);
    if (proc == 0 || proc >= 0xFFFF0000u) return;
    win->ncNeedsPaint = false;
    s_active.push_back(hwnd);
    guest::call(proc, {hwnd, 0x0085, 1, 0}); // WM_NCPAINT
    s_active.pop_back();
}

void SendGuestNcActivate(uint32_t hwnd, bool active) {
    if (kWin16Vm || !s_desktop) return;
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win || win->parentHandle != 0) return;
    const uint32_t proc = GetWindowProc(hwnd);
    if (proc == 0 || proc >= 0xFFFF0000u) return;
    guest::call(proc, {hwnd, 0x0086, active ? 1u : 0u, 0}); // WM_NCACTIVATE
}

// Sends WM_WINDOWPOSCHANGING or WM_WINDOWPOSCHANGED with a guest WINDOWPOS
// {hwnd, hwndInsertAfter, x, y, cx, cy, flags}. Buffers are reused per nesting
// depth (a parent's handler moves its children) so repeated SetWindowPos calls
// don't grow the bump heap. For WM_WINDOWPOSCHANGING the window may change the
// structure; 'out' (when given) receives what it left there.
struct WindowPosValues { int32_t x, y, cx, cy; uint32_t flags; };

static bool SendWindowPosMessage(uint32_t msg, uint32_t hwnd, uint32_t insertAfter,
                                 const WindowPosValues& in, WindowPosValues* out) {
    constexpr int kMaxDepth = 32;
    static uint32_t s_buffers[kMaxDepth] = {};
    static int s_depth = 0;
    static std::vector<std::pair<uint32_t, uint32_t>> s_active;
    if (s_depth >= kMaxDepth) return false;
    // A handler that resizes its own window again gets no nested notification,
    // matching the MoveWindow guard against self-feeding resize loops.
    if (std::find(s_active.begin(), s_active.end(), std::make_pair(hwnd, msg)) != s_active.end()) return false;
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    const uint32_t wndProc = win ? GetWindowProc(hwnd) : 0;
    if (!wndProc) return false;

    uint32_t& buf = s_buffers[s_depth];
    if (!buf) buf = guest::alloc(28);
    if (!buf) return false;
    const int32_t wp[7] = {(int32_t)hwnd, (int32_t)insertAfter, in.x, in.y, in.cx, in.cy, (int32_t)in.flags};
    guest::write(buf, wp, sizeof(wp));

    ++s_depth;
    s_active.push_back({hwnd, msg});
    guest::call(wndProc, {hwnd, msg, 0, buf});
    s_active.pop_back();
    --s_depth;
    if (out) {
        out->x = (int32_t)guest::rd32(buf + 8);
        out->y = (int32_t)guest::rd32(buf + 12);
        out->cx = (int32_t)guest::rd32(buf + 16);
        out->cy = (int32_t)guest::rd32(buf + 20);
        out->flags = guest::rd32(buf + 24);
    }
    return true;
}

static void SendWindowPosChanged(uint32_t hwnd, uint32_t insertAfter, uint32_t flags) {
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win) return;
    SendWindowPosMessage(0x0047 /* WM_WINDOWPOSCHANGED */, hwnd, insertAfter,
                         {win->rect.x, win->rect.y, win->rect.w, win->rect.h, flags}, nullptr);
}

// ShowWindow's show or hide, as Windows does it through SetWindowPos:
// WM_WINDOWPOSCHANGING, EVENT_OBJECT_SHOW/HIDE, the paint of a newly shown
// window, then WM_WINDOWPOSCHANGED. The client neither moves nor resizes, so
// DefWindowProc sends no WM_SIZE/WM_MOVE for it.
static void EraseOnShow(uint32_t handle);
// Returns the SWP flags to finish with, or 0 when not sent (Win16, no engine).
static uint32_t BeginShowWindowPos(uint32_t hwnd, bool show, bool activate, bool notifyEvent = true) {
    if (kWin16Vm) return 0;
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win) return 0;
    const uint32_t flags = (show ? 0x0040u /* SWP_SHOWWINDOW */ : 0x0080u /* SWP_HIDEWINDOW */) |
                           0x0001u /* SWP_NOSIZE */ | 0x0002u /* SWP_NOMOVE */ |
                           (activate ? 0u : 0x0010u /* SWP_NOACTIVATE */);
    SendWindowPosMessage(0x0046 /* WM_WINDOWPOSCHANGING */, hwnd, 0,
                         {win->rect.x, win->rect.y, win->rect.w, win->rect.h, flags}, nullptr);
    if (notifyEvent) {
        NotifyWinEvent(show ? 0x8002u /* EVENT_OBJECT_SHOW */ : 0x8003u /* EVENT_OBJECT_HIDE */,
                                    (HWND)(uintptr_t)hwnd, 0, 0);
    }
    return flags;
}

// The newly shown window paints its frame and background after any
// activation, just before WM_WINDOWPOSCHANGED.
static void EndShowWindowPos(uint32_t hwnd, uint32_t flags) {
    if (!flags) return;
    if ((flags & 0x0040u /* SWP_SHOWWINDOW */) && s_desktop && s_desktop->GetWindow(hwnd)) {
        SendGuestNcPaint(hwnd);
        EraseOnShow(hwnd);
    }
    SendWindowPosChanged(hwnd, 0, flags | 0x0800u /* SWP_NOCLIENTSIZE */ | 0x1000u /* SWP_NOCLIENTMOVE */);
}

void SendGuestWindowPosChanged(uint32_t hwnd, uint32_t insertAfter, uint32_t flags) {
    SendWindowPosChanged(hwnd, insertAfter, flags);
}

// A window of a class that superclasses a built-in control (Delphi's TButton over
// BUTTON) is drawn and handled by the host as that control, so the desktop gets
// the base class name; it must be known at creation, since a child process sends
// it to the parent's desktop only then. GetClassName still reports the registered
// name via s_windowToClass.
// CBS_DROPDOWN / CBS_DROPDOWNLIST pass the combined dropdown height to CreateWindowEx
// and MoveWindow, while the ComboBox control itself stays at its closed header height.
static int ComboFontHeight(uint32_t font) {
    static uint32_t metrics = 0;
    if (!metrics) metrics = guest::alloc(56);
    if (!metrics) return 16;
    void* dc = Gdi32::CreateCompatibleDC(nullptr);
    Gdi32::SelectObject(dc, font ? (void*)(uintptr_t)font : Gdi32::GetStockObject(13 /* SYSTEM_FONT */));
    const bool measured = Gdi32::GetTextMetricsA(dc, (void*)(uintptr_t)metrics) != 0;
    const int height = measured ? (int)guest::rd32(metrics) : 16;
    Gdi32::DeleteDC(dc);
    return std::max(1, height);
}

static int ClampDropdownComboBoxHeight(const std::string& cls, uint32_t style, int h) {
    if ((style & 0x0003u) < 2) return h;
    std::string lower = cls;
    for (char& c : lower) c = (char)std::tolower((unsigned char)c);
    if (lower == "combobox" || lower == "atom:32773") return ComboFontHeight(0) + 8;
    return h;
}

bool IsComboWindow(const VirtualWindow* win) {
    if (!win) return false;
    std::string cls = win->className;
    for (char& c : cls) c = (char)std::tolower((unsigned char)c);
    return cls == "combobox" || cls == "atom:32773";
}

// Built-in combo parts have real HWNDs for edit/list messages and subclassing.
static void CreateComboParts(uint32_t hwnd, int requestedHeight) {
    auto* desktop = s_desktop;
    auto* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!IsComboWindow(win) || win->comboListWindow) return;
    const uint32_t type = win->style & 3;
    const bool simple = type == 1;
    const int width = win->rect.w;
    win->comboSelectionHeight = ComboFontHeight(win->fontHandle) + 2;
    win->listItemHeight = ComboFontHeight(win->fontHandle);
    const int header = win->comboSelectionHeight + 6;
    const uint32_t font = win->fontHandle;
    const bool enabled = win->enabled;
    win->comboDroppedHeight = requestedHeight;
    if (type != 3) {
        const uint32_t edit = desktop->CreateVirtualWindow("", 2, 2,
            std::max(0, width - (simple ? 4 : 20)), std::max(0, header - 4),
            hwnd, 1001, 0x50000080u /* WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL */, 0, "Edit");
        win = desktop->GetWindow(hwnd);
        win->comboEditWindow = edit;
        s_windowToClass[edit] = kEditClassAtom;
        if (auto* child = desktop->GetWindow(edit)) {
            child->fontHandle = font;
            child->enabled = enabled;
        }
    }
    const uint32_t style = 0x44008041u /* WS_CHILD | WS_CLIPSIBLINGS | LBS_COMBOBOX | LBS_HASSTRINGS | LBS_NOTIFY */ |
        (simple ? 0x10000000u /* WS_VISIBLE */ : 0x00800000u /* WS_BORDER */);
    const uint32_t list = desktop->CreateVirtualWindow("", 0, header, width,
        std::max(0, requestedHeight - header), hwnd, 1000, style,
        simple ? 0x0200u /* WS_EX_CLIENTEDGE */ : 0x0080u /* WS_EX_TOOLWINDOW */, "ListBox");
    win = desktop->GetWindow(hwnd);
    win->comboListWindow = list;
    if (auto* child = desktop->GetWindow(list)) {
        child->visible = simple;
        child->enabled = enabled;
        child->fontHandle = font;
        child->listItemHeight = std::max(1, win->listItemHeight);
    }
}

static void LayoutComboParts(uint32_t hwnd) {
    auto* desktop = s_desktop;
    auto* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!IsComboWindow(win)) return;
    const bool simple = (win->style & 3) == 1;
    const int header = win->comboSelectionHeight + 6;
    if (auto* edit = desktop->GetWindow(win->comboEditWindow)) {
        desktop->SetWindowRect(edit->handle, 2, 2,
            std::max(0, win->rect.w - (simple ? 4 : 20)), std::max(0, header - 4));
    }
    if (auto* list = desktop->GetWindow(win->comboListWindow)) {
        const int border = ClassicNc::ControlBorder(list->style, list->extStyle);
        int height = std::max(0, win->rect.h - header);
        if (!simple) {
            const int available = std::max(0, win->comboDroppedHeight - header - 2 * border - 1);
            const int count = std::min((int)win->listItems.size(), available / std::max(1, win->listItemHeight));
            height = count * std::max(1, win->listItemHeight) + 2 * border;
        }
        desktop->SetWindowRect(list->handle, 0, header,
            std::max(win->rect.w, win->comboDroppedWidth), height);
        list->listItemHeight = std::max(1, win->listItemHeight);
    }
}

static void SetComboSelectionHeight(uint32_t hwnd, int height) {
    auto* desktop = s_desktop;
    auto* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!IsComboWindow(win)) return;
    win->comboDroppedHeight += height - win->comboSelectionHeight;
    win->comboSelectionHeight = height;
    if ((win->style & 3) >= 2)
        desktop->SetWindowRect(hwnd, win->rect.x, win->rect.y, win->rect.w, height + 6);
    LayoutComboParts(hwnd);
    desktop->InvalidateWindow(hwnd);
}

void SetComboFont(uint32_t hwnd, uint32_t font) {
    auto* desktop = s_desktop;
    auto* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!IsComboWindow(win)) return;
    for (uint32_t child : {win->comboEditWindow, win->comboListWindow})
        if (auto* part = desktop->GetWindow(child)) SetWindowFontHandle(part, font);
    if (!(win->style & 0x0030u /* CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE */)) {
        win->listItemHeight = ComboFontHeight(font);
        SetComboSelectionHeight(hwnd, win->listItemHeight + 2);
    }
}

void SetComboDropdownState(uint32_t hwnd, bool open) {
    auto* desktop = s_desktop;
    auto* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!IsComboWindow(win)) return;
    const bool simple = (win->style & 3) == 1;
    win->comboBoxOpen = !simple && open;
    win->comboBoxJustOpened = false;
    if (auto* list = desktop->GetWindow(win->comboListWindow)) {
        list->listItems = win->listItems;
        list->listItemData = win->listItemData;
        list->listSelection = win->listSelection;
        list->listItemHeight = std::max(1, win->listItemHeight);
        list->visible = simple || open;
        if (list->visible) list->style |= 0x10000000u;
        else list->style &= ~0x10000000u;
        if (!simple && open) list->extStyle |= 0x0008u; // WS_EX_TOPMOST
    }
    LayoutComboParts(hwnd);
    desktop->InvalidateWindow(hwnd);
}

int GetComboBoxInfo(void* hWnd, void* info) {
    auto* win = s_desktop ? s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd) : nullptr;
    if (!win) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    auto* out = info ? guest::ptr((uintptr_t)info) : nullptr;
    if (!out || *(uint32_t*)out != 52) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    if (!IsComboWindow(win) || !win->comboListWindow) return 0;
    const uint32_t type = win->style & 3;
    const int height = win->comboSelectionHeight + 6;
    const int right = std::max(2, win->rect.w - (type == 1 ? 2 : 18));
    const int32_t values[13] = {52, 2, 2, right, std::max(2, height - 2),
        type == 1 ? 0 : right, type == 1 ? 0 : 2,
        type == 1 ? 0 : std::max(right, win->rect.w - 2), type == 1 ? 0 : std::max(2, height - 2),
        type == 1 ? 0x8000 /* STATE_SYSTEM_INVISIBLE */ : 0,
        (int32_t)win->handle, (int32_t)(type == 3 ? win->handle : win->comboEditWindow),
        (int32_t)win->comboListWindow};
    guest::write((uintptr_t)info, values, sizeof(values));
    return 1;
}

bool HandleComboSizingMessage(HWND hWnd, uint32_t msg, uint32_t wp, uint32_t lp, long& result) {
    if (msg != 0x014F && msg != 0x0152 && msg != 0x0153 && msg != 0x0154 && msg != 0x015F && msg != 0x0160) return false;
    auto* desktop = s_desktop;
    auto* win = desktop ? desktop->GetWindow((uint32_t)(uintptr_t)hWnd) : nullptr;
    if (!IsComboWindow(win)) return false;
    result = 0;
    if (msg == 0x014F /* CB_SHOWDROPDOWN */) {
        SetComboDropdownState(win->handle, wp != 0);
        result = 1;
    } else if (msg == 0x0154 /* CB_GETITEMHEIGHT */) {
        result = wp == 0xFFFFFFFFu ? win->comboSelectionHeight : win->listItemHeight;
    } else if (msg == 0x0153 /* CB_SETITEMHEIGHT */) {
        const int height = (int32_t)lp;
        if (height < 0 || height > 255 || (!height && wp != 0xFFFFFFFFu)) result = -1;
        else if (wp == 0xFFFFFFFFu) SetComboSelectionHeight(win->handle, height);
        else {
            win->listItemHeight = height;
            LayoutComboParts(win->handle);
        }
    } else if (msg == 0x0152 /* CB_GETDROPPEDCONTROLRECT */) {
        if (!lp || !guest::ptr(lp)) result = 0;
        else {
            const int32_t rect[4] = {0, 0, std::max(win->rect.w, win->comboDroppedWidth), win->comboDroppedHeight};
            guest::write(lp, rect, sizeof(rect));
            MapWindowPoints(hWnd, nullptr, (void*)(uintptr_t)lp, 2);
            result = 1;
        }
    } else { // CB_GETDROPPEDWIDTH / CB_SETDROPPEDWIDTH
        if (msg == 0x0160 && (int32_t)wp > 0) {
            win->comboDroppedWidth = std::max(win->rect.w, (int32_t)wp);
            LayoutComboParts(win->handle);
        }
        result = std::max(win->rect.w, win->comboDroppedWidth);
    }
    return true;
}

static int ComboResizeHeight(VirtualWindow* win, int requestedHeight) {
    if (!IsComboWindow(win) || (win->style & 3) < 2) return requestedHeight;
    if (!win->comboListWindow) return std::min(requestedHeight, 22); // legacy host-only combo
    win->comboSelectionHeight = std::max(win->comboSelectionHeight, ComboFontHeight(win->fontHandle) + 2);
    const int header = win->comboSelectionHeight + 6;
    if (requestedHeight > header) win->comboDroppedHeight = requestedHeight;
    return header;
}

static std::string DesktopClassName(uintptr_t classArg, const std::wstring& name, const std::string& fallback) {
    const WindowClassInfo* info = nullptr;
    if (classArg < 0x10000) {
        auto it = s_windowClasses.find((uint16_t)classArg);
        if (it != s_windowClasses.end()) info = &it->second;
    } else {
        for (const auto& pair : s_windowClasses) {
            if (_wcsicmp(pair.second.className.c_str(), name.c_str()) == 0) { info = &pair.second; break; }
        }
    }
    if (!info || info->baseClassName.empty()) return fallback;
    std::string base(info->baseClassName.begin(), info->baseClassName.end());
    LOG_INFO << "[User32] Class '" << fallback << "' superclasses '" << base << "'" << std::endl;
    return base;
}

// Guest-visible window geometry (Classic theme frame, Desktop::NonClientLayout):
// where a window's client area starts in its window rect, and where its window
// and client origins are on screen. A child's rect is relative to its parent's
// client area.
static void InvalidateChildMove(uint32_t child, const SDL_Rect& oldRect, bool restacked);

SDL_Point GuestClientOffset(const VirtualWindow& w) {
    const Desktop::NcLayout nc = s_desktop->NonClientLayout(w);
    return SDL_Point{nc.client.left, nc.client.top};
}

static bool WindowOriginOnScreen(uint32_t hwnd, int& x, int& y) {
    Desktop* desktop = s_desktop;
    VirtualWindow* w = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!w) return false;
    x = w->rect.x;
    y = w->rect.y;
    for (int depth = 0; w->parentHandle != 0 && depth < 256; ++depth) {
        VirtualWindow* p = desktop->GetWindow(w->parentHandle);
        if (!p) break;
        const SDL_Point off = GuestClientOffset(*p);
        x += p->rect.x + off.x;
        y += p->rect.y + off.y;
        w = p;
    }
    return true;
}

bool ClientOriginOnScreen(uint32_t hwnd, int& x, int& y) {
    if (!WindowOriginOnScreen(hwnd, x, y)) return false;
    const SDL_Point off = GuestClientOffset(*s_desktop->GetWindow(hwnd));
    x += off.x;
    y += off.y;
    return true;
}

// Windows sends HCBT_CREATEWND before it links the new window among its
// siblings and with WS_VISIBLE cleared: the hook sees GW_HWNDPREV/GW_HWNDNEXT
// as 0 and the style without WS_VISIBLE. WS_VISIBLE stays off through
// WM_NCCREATE and WM_CREATE; CreateWindow sets it afterwards when it shows the
// window.
std::set<uint32_t> s_windowsBeforeZOrderLink;

bool IsWindowBeforeZOrderLink(uint32_t hwnd) { return s_windowsBeforeZOrderLink.count(hwnd) != 0; }

//
// After the hook, before WM_NCCREATE, XP fixes the styles: a top-level window
// gets WS_CLIPSIBLINGS, an overlapped one WS_CAPTION, and WS_EX_WINDOWEDGE
// follows the frame. The CREATESTRUCT keeps the requested style; its
// dwExStyle gets the window-edge rule for the requested style.
static void FireCBTCreateHookAsWindows(uint32_t hwnd, uint32_t csAddr, uint32_t dwStyle, uint32_t dwExStyle,
                                       bool win32CreateStruct) {
    uint32_t createExStyle = ClassicNc::WindowEdge(dwStyle, dwExStyle);
    if (win32CreateStruct && csAddr)
        guest::wr32(csAddr + 44, createExStyle);
    if (VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr) {
        // Desktop's fallback caption is a later creation state. The hook sees
        // the requested style, and layered is absent from the window for now.
        win->style = (win32CreateStruct ? dwStyle : win->style) & ~0x10000000u;
        if (win32CreateStruct) win->extStyle = createExStyle & ~0x00080000u /* WS_EX_LAYERED */;
    }
    s_windowsBeforeZOrderLink.insert(hwnd);
    FireCBTCreateHook(hwnd, csAddr);
    s_windowsBeforeZOrderLink.erase(hwnd);
    if (!win32CreateStruct) return;
    if (csAddr)
        createExStyle = guest::rd32(csAddr + 44);
    if (VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr) {
        const uint32_t fixed = ClassicNc::CreationStyle(win->style) & ~0x10000000u; // WS_VISIBLE comes after WM_CREATE
        win->style = fixed;
        win->extStyle = ClassicNc::CreationWindowEdge(fixed, createExStyle);
        if ((win->className == "ListBox" || win->className == "atom:32771") &&
            !(win->style & 0x1000u /* LBS_DISABLENOSCROLL */)) {
            win->style &= ~(0x00200000u /* WS_VSCROLL */ | 0x00100000u /* WS_HSCROLL */);
        }
    }
}

static void SendInitialSizeAndMove(uint32_t hwnd);

// Child and popup windows get WM_SIZE and WM_MOVE before CreateWindowEx
// returns. An overlapped window gets them on its first ShowWindow, which for a
// WS_VISIBLE one is CreateWindowEx's own (RestoreCreationVisibility); the host's
// own creations, which show without that path, still get them here.
static void SendOrDeferInitialSizeAndMove(uint32_t hwnd, uint32_t dwStyle) {
    const bool showsThroughShowWindow = (dwStyle & 0x10000000u) && CanDeliverActivationNow(hwnd);
    if ((dwStyle & (0x40000000u /* WS_CHILD */ | 0x80000000u /* WS_POPUP */)) ||
        ((dwStyle & 0x10000000u /* WS_VISIBLE */) && !showsThroughShowWindow)) {
        SendInitialSizeAndMove(hwnd);
    } else if (VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr) {
        win->needsSizeMove = true;
    }
}

static void SendInitialSizeAndMove(uint32_t hwnd) {
    if (!s_desktop) return;
    auto pack = [](int lo, int hi) {
        return (uint32_t)(uint16_t)lo | ((uint32_t)(uint16_t)hi << 16);
    };
    if (VirtualWindow* win = s_desktop->GetWindow(hwnd)) {
        int clientW = 0, clientH = 0;
        s_desktop->GetGuestClientSize(*win, clientW, clientH);
        SendMessageToWndProc(hwnd, 0x0005 /* WM_SIZE */, 0 /* SIZE_RESTORED */,
                             pack(std::max(0, clientW), std::max(0, clientH)));
    }
    if (VirtualWindow* win = s_desktop->GetWindow(hwnd)) {
        const SDL_Point off = GuestClientOffset(*win);
        SendMessageToWndProc(hwnd, 0x0003 /* WM_MOVE */, 0,
                             pack(win->rect.x + off.x, win->rect.y + off.y));
    }
}

// CreateWindowEx with WS_MAXIMIZE creates the window maximized, after WM_CREATE
// and before it is shown (Wine: WINPOS_MinMaximize in WIN_CreateWindowEx). A
// borderless top-level window then covers the whole screen. Keeping the nominal
// size clips a WS_POPUP|WS_MAXIMIZE window that lays itself out for the full
// screen to its top-left corner.
static void ApplyCreationMaximize(uint32_t hwnd, uint32_t dwStyle) {
    if (!(dwStyle & 0x01000000u) || (dwStyle & 0x20000000u)) return; // MAXIMIZE, not MINIMIZE
    Desktop* desktop = s_desktop;
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (dwStyle & 0x40000000u /* WS_CHILD */) {
        if (win && !kWin16Vm && CanDeliverActivationNow(hwnd)) {
            // Creation applies the requested state before parent notification
            // and before showing the child, preserving its normal rectangle.
            win->style &= ~0x01000000u;
            win->isMaximized = false;
            MinMaxShowNow(hwnd, 3 /* SW_MAXIMIZE */, 0, true);
        }
        return;
    }
    if (!win || win->isMaximized) return;
    if (!kWin16Vm && CanDeliverActivationNow(hwnd)) {
        win->style &= ~0x01000000u;
        win->isMaximized = false;
        MinMaxShowNow(hwnd, 3 /* SW_MAXIMIZE */, 0, true);
        return;
    }
    win->restoreRect = win->rect;
    const int screenW = desktop->GetGuestScreenWidth();
    const int screenH = desktop->GetGuestScreenHeight();
    const bool hasCaption = (dwStyle & 0x00C00000u) == 0x00C00000u;  // WS_CAPTION
    const bool hasFrame = (dwStyle & 0x00040000u) != 0;               // WS_THICKFRAME
    if (hasCaption || hasFrame) {
        // Same geometry as ShowWindow(SW_SHOWMAXIMIZED): work area, frame outside.
        const int workH = std::max(0, screenH - desktop->TaskbarHeight());
        desktop->SetWindowRect(hwnd, -ClassicNc::kCxFrame, -ClassicNc::kCxFrame,
                               screenW + 2 * ClassicNc::kCxFrame, workH + 2 * ClassicNc::kCxFrame);
    } else {
        desktop->SetWindowRect(hwnd, 0, 0, screenW, screenH);
    }
    win = desktop->GetWindow(hwnd);
    if (!win) return;
    win->style |= 0x01000000u;
    win->isMaximized = true;
    int clientW = 0, clientH = 0;
    desktop->GetGuestClientSize(*win, clientW, clientH);
    clientW = std::max(0, clientW);
    clientH = std::max(0, clientH);
    LOG_INFO << "[User32] HWND=" << hwnd << " created maximized: client " << clientW << "x" << clientH << std::endl;
    SendMessageToWndProc(hwnd, 0x0005, 2 /* SIZE_MAXIMIZED */, (clientH << 16) | (clientW & 0xFFFF));
}

static void RestoreCreationVisibility(uint32_t hwnd, uint32_t dwStyle) {
    if (!(dwStyle & 0x10000000u)) return;
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win) return;
    // A window the program creates is shown the way Windows does it, through
    // ShowWindow: WM_SHOWWINDOW, WM_WINDOWPOSCHANGING, activation of a top-level
    // window (SW_SHOWNA for a disabled or WS_EX_NOACTIVATE one), then
    // WM_WINDOWPOSCHANGED and an overlapped window's first WM_SIZE/WM_MOVE.
    if (CanDeliverActivationNow(hwnd)) {
        win->style &= ~0x10000000u;
        win->visible = false;
        const bool noActivate = (win->style & 0x08000000u) || (win->extStyle & 0x08000000u);
        ShowWindow((HWND)(uintptr_t)hwnd, noActivate ? 8 /* SW_SHOWNA */ : 5 /* SW_SHOW */);
        win = s_desktop->GetWindow(hwnd);
        if (win && (win->extStyle & 0x00000040u /* WS_EX_MDICHILD */)) {
            SendMessageA((void*)(uintptr_t)win->parentHandle, 0x0234 /* WM_MDIREFRESHMENU */, 0, 0);
            // ShowWindow does not activate child windows. MDI creation follows
            // it with SetWindowPos, which sends WM_CHILDACTIVATE.
            if (s_desktop->GetWindow(hwnd))
                SetWindowPos((void*)(uintptr_t)hwnd, nullptr, 0, 0, 0, 0,
                    0x0043 /* SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE */);
        }
        return;
    }
    win->style |= 0x10000000u;
    win->visible = true;
    win->guestShown = true;
    // CreateWindowEx shows a WS_VISIBLE window with ShowWindow(SW_SHOW), which
    // activates a top-level one before CreateWindowEx returns: it becomes the
    // foreground window (ddraw tests' create_foreground_window). Not for
    // children, disabled windows or WS_EX_NOACTIVATE.
    if ((win->style & 0x40000000u) || (win->style & 0x08000000u) || (win->extStyle & 0x08000000u)) {
        SendGuestNcPaint(hwnd);
        return;
    }
    const uint32_t oldActive = (uint32_t)(uintptr_t)GetActiveWindow();
    if (oldActive == hwnd) {
        SendGuestNcPaint(hwnd);
        return;
    }
    s_desktop->BringWindowToFront(hwnd);
    s_activeWindow = hwnd;
    s_focusedWindow = hwnd;
    SetThreadActiveWindow(win->ownerThreadId ? win->ownerThreadId : GetCurrentThreadId(), hwnd);
    SetThreadFocusWindow(win->ownerThreadId ? win->ownerThreadId : GetCurrentThreadId(), hwnd);
    DDraw::NotifyActivationChanged(hwnd);
    if (oldActive && s_desktop->IsWindowOpen(oldActive)) {
        PushMessage(oldActive, 0x0086, 0, 0); // WM_NCACTIVATE (FALSE)
        PushMessage(oldActive, 0x0006, 0, hwnd); // WM_ACTIVATE (WA_INACTIVE)
    }
    // Delivered here, so EnsureActivationMessages must not queue a second round.
    s_activationMessagesSent = true;
    SendMessageToWndProc(hwnd, 0x001C, 1, 0); // WM_ACTIVATEAPP (TRUE)
    SendGuestNcActivate(hwnd, true);
    SendMessageToWndProc(hwnd, 0x0006, 1, oldActive); // WM_ACTIVATE (WA_ACTIVE)
    SendMessageToWndProc(hwnd, 0x0007, oldActive, 0); // WM_SETFOCUS
    SendGuestNcPaint(hwnd);
}

bool s_inMdiCreate = false;

// Windows normalizes WS_EX_MDICHILD in CreateWindowEx: if the parent is not an
// MDICLIENT, WS_EX_MDICHILD is stripped; if it is, CreateWindowEx wraps lpParam
// in an MDICREATESTRUCT (when not already called from WM_MDICREATE) and fixes
// CW_USEDEFAULT and child styles.
static void PrepareMdiChildCreate(uint32_t parentHandle, uint32_t& dwExStyle, uint32_t& dwStyle,
                                  int& X, int& Y, int& nWidth, int& nHeight,
                                  const void* lpClassName, const void* lpWindowName,
                                  void* hInstance, void*& lpParam) {
    if (!(dwExStyle & 0x00000040u)) return; // WS_EX_MDICHILD
    VirtualWindow* parentWin = s_desktop ? s_desktop->GetWindow(parentHandle) : nullptr;
    if (!parentWin || _stricmp(parentWin->className.c_str(), "MDICLIENT") != 0) {
        dwExStyle &= ~0x00000040u;
        return;
    }
    if (!s_inMdiCreate) {
        uint32_t mdiCsAddr = guest::alloc(36);
        if (mdiCsAddr) {
            guest::wr32(mdiCsAddr + 0, (uint32_t)(uintptr_t)lpClassName);
            guest::wr32(mdiCsAddr + 4, (uint32_t)(uintptr_t)lpWindowName);
            guest::wr32(mdiCsAddr + 8, (uint32_t)(uintptr_t)hInstance);
            guest::wr32(mdiCsAddr + 12, (uint32_t)X);
            guest::wr32(mdiCsAddr + 16, (uint32_t)Y);
            guest::wr32(mdiCsAddr + 20, (uint32_t)nWidth);
            guest::wr32(mdiCsAddr + 24, (uint32_t)nHeight);
            guest::wr32(mdiCsAddr + 28, dwStyle);
            guest::wr32(mdiCsAddr + 32, (uint32_t)(uintptr_t)lpParam);
            lpParam = (void*)(uintptr_t)mdiCsAddr;
        }
    }
    if (parentWin->style & 0x0001u) { // MDIS_ALLCHILDSTYLES
        dwStyle |= 0x40000000u | 0x04000000u; // WS_CHILD | WS_CLIPSIBLINGS
    } else {
        dwStyle = (dwStyle & ~0x80000000u) | 0x40000000u | 0x10000000u | 0x04000000u |
                  0x00C00000u | 0x00080000u | 0x00040000u | 0x00020000u | 0x00010000u;
    }
    int clientW = 0, clientH = 0;
    s_desktop->GetGuestClientSize(*parentWin, clientW, clientH);
    const auto* host = GetInstance();
    const bool fillClient = host && host->GetGameSettings().fillMdiClient;
    if ((uint32_t)X == 0x80000000u) X = 0;
    if ((uint32_t)Y == 0x80000000u) Y = 0;
    if ((uint32_t)nWidth == 0x80000000u) nWidth = std::max(1, fillClient ? clientW : clientW * 3 / 4);
    if ((uint32_t)nHeight == 0x80000000u) nHeight = std::max(1, fillClient ? clientH : clientH * 3 / 4);
    // A newly visible document replaces the currently maximized document.
    // Restore it before creating the new child (before HCBT_CREATEWND).
    if ((dwStyle & 0x10000000u) && !parentWin->children.empty()) {
        const uint32_t previous = parentWin->children.back();
        if (IsZoomed((void*)(uintptr_t)previous)) {
            const bool suppressRedraw = (dwStyle & 0x01000000u) != 0;
            if (suppressRedraw) SendMessageA((void*)(uintptr_t)previous, 0x000B /* WM_SETREDRAW */, 0, 0);
            ShowWindow((HWND)(uintptr_t)previous, 1 /* SW_SHOWNORMAL */);
            if (suppressRedraw) SendMessageA((void*)(uintptr_t)previous, 0x000B /* WM_SETREDRAW */, 1, 0);
        }
    }
}

static void NormalizeCwUseDefault(uint32_t dwStyle, int& X, int& Y, int& nWidth, int& nHeight) {
    constexpr uint32_t kCwUseDefault = 0x80000000u;
    const bool childOrPopup = (dwStyle & (ClassicNc::kWsChild | ClassicNc::kWsPopup)) != 0;
    if ((uint32_t)X == kCwUseDefault || (uint32_t)Y == kCwUseDefault) {
        X = 0;
        Y = 0;
    }
    if ((uint32_t)nWidth == kCwUseDefault || (uint32_t)nHeight == kCwUseDefault) {
        nWidth = childOrPopup ? 0 : 640;
        nHeight = childOrPopup ? 0 : 480;
    }
}

void FillMdiChildMinMaxInfo(VirtualWindow* win, int32_t* outMaxSizeX, int32_t* outMaxSizeY,
                                   int32_t* outMaxPosX, int32_t* outMaxPosY) {
    if (!win || !(win->extStyle & 0x00000040u) || !s_desktop) return;
    VirtualWindow* client = win->parentHandle ? s_desktop->GetWindow(win->parentHandle) : nullptr;
    if (!client || _stricmp(client->className.c_str(), "MDICLIENT") != 0) return;
    int cw = 0, ch = 0;
    s_desktop->GetGuestClientSize(*client, cw, ch);
    const ClassicNc::Insets in = ClassicNc::AdjustInsets(win->style, win->extStyle, false);
    *outMaxPosX = -in.left;
    *outMaxPosY = -in.top;
    *outMaxSizeX = cw + in.left + in.right;
    *outMaxSizeY = ch + in.top + in.bottom;
}

// Windows sends WM_GETMINMAXINFO before WM_NCCREATE when the window has
// WS_THICKFRAME or is an overlapped window (neither WS_POPUP nor WS_CHILD).
uint32_t SendInitialGetMinMaxInfo(uint32_t hwnd, uint32_t dwStyle, bool wide, bool forceSend) {
    constexpr int kMaxDepth = 16;
    static uint32_t s_buffers[kMaxDepth] = {};
    static int s_depth = 0;
    if (!forceSend && !((dwStyle & ClassicNc::kWsThickFrame) || !(dwStyle & (ClassicNc::kWsPopup | ClassicNc::kWsChild))))
        return 0;
    if (s_depth >= kMaxDepth) return 0;
    struct MinMaxInfo32 {
        int32_t reservedX, reservedY;
        int32_t maxSizeX, maxSizeY;
        int32_t maxPosX, maxPosY;
        int32_t minTrackX, minTrackY;
        int32_t maxTrackX, maxTrackY;
    };
    const int screenW = s_desktop ? s_desktop->GetScreenWidth() : 1280;
    const int screenH = s_desktop ? s_desktop->GetScreenHeight() : 960;
    const int workH = std::max(0, screenH - (s_desktop ? s_desktop->TaskbarHeight()
                                                                : Desktop::kTaskbarHeight));
    MinMaxInfo32 mmi{};
    const bool hasMaxFrame = (dwStyle & ClassicNc::kWsCaption) == ClassicNc::kWsCaption || (dwStyle & ClassicNc::kWsThickFrame) != 0;
    if (hasMaxFrame) {
        mmi.maxSizeX = screenW + 2 * ClassicNc::kCxFrame;
        mmi.maxSizeY = workH + 2 * ClassicNc::kCxFrame;
        mmi.maxPosX = -ClassicNc::kCxFrame;
        mmi.maxPosY = -ClassicNc::kCxFrame;
    } else {
        mmi.maxSizeX = screenW;
        mmi.maxSizeY = screenH;
        mmi.maxPosX = 0;
        mmi.maxPosY = 0;
    }
    const bool isChild = (dwStyle & ClassicNc::kWsChild) != 0;
    mmi.minTrackX = 112;
    mmi.minTrackY = 27;
    mmi.maxTrackX = screenW + 12;
    mmi.maxTrackY = screenH + 12;
    if (VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr) {
        // USER's initial limits exclude the caption. DefMDIChildProc later
        // expands the maximum to fit the MDI client with the full child frame.
        uint32_t adjustedStyle = win->style;
        if ((adjustedStyle & ClassicNc::kWsCaption) == ClassicNc::kWsCaption)
            adjustedStyle &= ~ClassicNc::kWsBorder;
        const ClassicNc::Insets in = ClassicNc::AdjustInsets(adjustedStyle, win->extStyle, false);
        if (!(win->style & (ClassicNc::kWsDlgFrame | ClassicNc::kWsBorder)) ||
            (win->extStyle & ClassicNc::kWsExToolWindow)) {
            mmi.minTrackX = in.left + in.right;
            mmi.minTrackY = in.top + in.bottom;
        }
        VirtualWindow* parent = isChild && win->parentHandle ? s_desktop->GetWindow(win->parentHandle) : nullptr;
        if (parent) {
            int cw = 0, ch = 0;
            s_desktop->GetGuestClientSize(*parent, cw, ch);
            mmi.maxPosX = -in.left;
            mmi.maxPosY = -in.top;
            mmi.maxSizeX = std::max(0, cw) + in.left + in.right;
            mmi.maxSizeY = std::max(0, ch) + in.top + in.bottom;
        }
    }
    uint32_t& mmiAddr = s_buffers[s_depth];
    if (!mmiAddr) mmiAddr = guest::alloc(sizeof(MinMaxInfo32));
    if (!mmiAddr) return 0;
    guest::write(mmiAddr, &mmi, sizeof(MinMaxInfo32));
    ++s_depth;
    if (wide) SendMessageW((void*)(uintptr_t)hwnd, 0x0024, 0, (int32_t)mmiAddr);
    else SendMessageA((void*)(uintptr_t)hwnd, 0x0024, 0, (int32_t)mmiAddr);
    --s_depth;
    return mmiAddr;
}

// WM_NCCALCSIZE decides the client area. When the window procedure answers it
// itself instead of leaving it to DefWindowProc, Destiny keeps the client area
// it chose (`out`: rgrc[0], or the RECT) against the window rect it was given;
// Winamp makes its whole skinned window client area this way. Otherwise the
// window follows its Classic frame. Children have no non-client area yet
// (Desktop::NonClientLayout), and a minimized window keeps its old choice.
static void BeginNcCalcSize(uint32_t hwnd) {
    if (VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr)
        win->ncDefaultSeen = false;
}

static void RecordNcCalcSize(uint32_t hwnd, int x, int y, int w, int h, uint32_t out) {
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win || !guest::ptr(out)) return;
    if (win->parentHandle != 0 || (win->style & ClassicNc::kWsMinimize)) return;
    // Only a window procedure of the program's own can answer for itself; the
    // host's built-in classes and dialogs use the Classic frame.
    const uint32_t proc = GetWindowProc(hwnd);
    if (proc == 0 || proc >= 0xFFFF0000u) {
        win->ncCustom = false;
        return;
    }
    const int64_t r[4] = {(int32_t)guest::rd32(out), (int32_t)guest::rd32(out + 4),
                          (int32_t)guest::rd32(out + 8), (int32_t)guest::rd32(out + 12)};
    const Desktop::NcLayout def = s_desktop->DefaultNonClientLayout(*win);
    const int64_t expL = (int64_t)x + def.client.left;
    const int64_t expT = (int64_t)y + def.client.top;
    const int64_t expR = std::max<int64_t>(expL, (int64_t)x + w - def.client.right);
    const int64_t expB = std::max<int64_t>(expT, (int64_t)y + h - def.client.bottom);
    if (r[0] == expL && r[1] == expT && r[2] == expR && r[3] == expB) {
        win->ncCustom = false;
        return;
    }
    auto inset = [](int64_t v) { return (int)std::clamp<int64_t>(v, 0, 0x7FFF); };
    win->ncInsets.left = inset(r[0] - x);
    win->ncInsets.top = inset(r[1] - y);
    win->ncInsets.right = inset((int64_t)x + w - r[2]);
    win->ncInsets.bottom = inset((int64_t)y + h - r[3]);
    win->ncCustom = true;
    LOG_INFO << "[User32] WM_NCCALCSIZE hwnd=" << hwnd << " handled by the window: client insets "
             << win->ncInsets.left << "," << win->ncInsets.top << "," << win->ncInsets.right << ","
             << win->ncInsets.bottom << std::endl;
}

static void SendInitialNcCalcSize(uint32_t hwnd, int x, int y, int width, int height, bool wide) {
    const uint32_t rectAddr = guest::alloc(16);
    if (!rectAddr) return;
    const uint32_t rect[4] = {(uint32_t)x, (uint32_t)y,
                              (uint32_t)x + (uint32_t)width, (uint32_t)y + (uint32_t)height};
    guest::write(rectAddr, rect, sizeof(rect));
    BeginNcCalcSize(hwnd);
    if (wide) SendMessageW((void*)(uintptr_t)hwnd, 0x0083, 0, rectAddr);
    else SendMessageA((void*)(uintptr_t)hwnd, 0x0083, 0, rectAddr);
    RecordNcCalcSize(hwnd, x, y, width, height, rectAddr);
}

// SetWindowPos/MoveWindow: WM_NCCALCSIZE(TRUE) with NCCALCSIZE_PARAMS (the new
// window rect, the old window rect, the old client rect, then the WINDOWPOS),
// in screen coordinates for a top-level window or parent-client coordinates
// for a child. `old`/`oldClient` are the window and client rects before the change.
static void SendResizeNcCalcSize(uint32_t hwnd, uint32_t insertAfter, uint32_t flags,
                                 const SDL_Rect& old, const ClassicNc::Insets& oldClient) {
    constexpr int kMaxDepth = 16;
    static uint32_t s_buffers[kMaxDepth] = {};
    static int s_depth = 0;
    if (kWin16Vm || s_depth >= kMaxDepth) return;
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win || (win->fullscreen && !win->hostFullscreenOverride)) return;
    uint32_t& buf = s_buffers[s_depth];
    if (!buf) buf = guest::alloc(52 + 28);
    if (!buf) return;
    const SDL_Rect r = win->rect;
    const int32_t params[13] = {
        r.x, r.y, r.x + r.w, r.y + r.h,
        old.x, old.y, old.x + old.w, old.y + old.h,
        old.x + oldClient.left, old.y + oldClient.top,
        old.x + old.w - oldClient.right, old.y + old.h - oldClient.bottom,
        (int32_t)(buf + 52)};
    const int32_t wp[7] = {(int32_t)hwnd, (int32_t)insertAfter, r.x, r.y, r.w, r.h, (int32_t)flags};
    guest::write(buf, params, sizeof(params));
    guest::write(buf + 52, wp, sizeof(wp));
    ++s_depth;
    BeginNcCalcSize(hwnd);
    SendMessageA((void*)(uintptr_t)hwnd, 0x0083, 1, buf);
    RecordNcCalcSize(hwnd, r.x, r.y, r.w, r.h, buf);
    --s_depth;
}

std::string StripAmpersands(const std::string& s) {
    std::string res;
    for (size_t i = 0; i < s.length(); ++i) {
        if (s[i] == '&') {
            if (i + 1 < s.length() && s[i+1] == '&') {
                res += '&';
                i++;
            }
            continue;
        }
        res += s[i];
    }
    return res;
}

static bool ShouldHideGameWindow(const std::string& title) {
    Host* host = GetInstance();
    if (!host) return false;
    const auto& hiddenTitles = host->GetGameSettings().hiddenWindowTitles;
    return std::find(hiddenTitles.begin(), hiddenTitles.end(), title) != hiddenTitles.end();
}

static uint32_t s_nextDeferHandle = 0xDD000000;


void* CreateWindowExA(
    uint32_t dwExStyle, const char* lpClassName, const char* lpWindowName,
    uint32_t dwStyle, int X, int Y, int nWidth, int nHeight,
    void* hWndParent, void* hMenu, void* hInstance, void* lpParam) {
    
    std::string className = guest::read_string(lpClassName);
    std::string winName = guest::read_string(lpWindowName);
    std::string cleanWinName = StripAmpersands(winName);
    if ((uintptr_t)lpClassName >= 0x10000)
        EnsureLazyControlClass(std::wstring(className.begin(), className.end()));

    if (GetInstance() &&
        GetInstance()->GetGameSettings().stripSysAnimateTransparent &&
        (dwStyle & 0x0002u /* ACS_TRANSPARENT */)) {
        std::string lowerCls = className;
        for (char& c : lowerCls) c = (char)std::tolower((unsigned char)c);
        if (lowerCls == "sysanimate32") {
            dwStyle &= ~0x0002u;
        }
    }
    
    LOG_INFO << "[User32] CreateWindowExA '" << className << "' title='" << winName 
              << "' style=0x" << std::hex << dwStyle << std::dec
              << " pos=(" << X << "," << Y << ") size " << nWidth << "x" << nHeight 
              << " (hex: pos=0x" << std::hex << X << ",0x" << Y << " size 0x" << nWidth << "x0x" << nHeight << std::dec << ")" << std::endl;
    
    // Create actual desktop window
    // Map guest HWND to host window ID
    
    if (s_desktop) {
        // Track last top-level window for automatic parent assignment (ANSI path)
        static uint32_t s_lastTopLevelWindowA = 0;

        uint32_t parentHandle = (uint32_t)(uintptr_t)hWndParent;
        PrepareMdiChildCreate(parentHandle, dwExStyle, dwStyle, X, Y, nWidth, nHeight,
                              lpClassName, lpWindowName, hInstance, lpParam);
        if (!kWin16Vm) {
            NormalizeCwUseDefault(dwStyle, X, Y, nWidth, nHeight);
        }
        // If WS_CHILD is set but parent isn't provided, follow the same fallback as W path.
        if (parentHandle == 0 && (dwStyle & 0x40000000) != 0 && s_lastTopLevelWindowA != 0) {
            parentHandle = s_lastTopLevelWindowA;
            LOG_INFO << "[User32] Auto-assigning parent " << parentHandle
                     << " to ANSI child window '" << winName << "'" << std::endl;
        }

        // We use the guest hwnd index as the handle, but Desktop generates its own handles.
        // We need to map them or synchronise them.
        // For simplicity, let's treat the Desktop handle as the HWND?
        // But we have our own 'nextHwnd' logic below.
        
        // Actually, let's just use the Desktop to create it and use that handle.
        // But we need to maintain consistency if guest expects specific values (unlikely for handles).
        
        // static int nextHwnd = 1; // Unused
        // We'll stick to our simple counter for consistency with other stubs for now,
        // but we MUST tell the desktop.
        
        // Note: Desktop::CreateVirtualWindow returns a handle. 
        // We can ignore it if we just want it to render, but we need the handle for SetFramebuffer.
        // Let's rely on the Desktop's handle generation if possible?
        // Or better: Pass our generated HWND to Desktop? 
        // Desktop::CreateVirtualWindow returns a new uint32_t.
        
        // Hack: We need the HWND returned to guest to match what we use in Paint/SetFramebuffer.
        
        // Win32: WS_POPUP takes precedence over WS_CHILD, and a non-child window
        // with hWndParent is owned, not a child. Only pass parentHandle to
        // Desktop for true WS_CHILD windows so popups are not hidden with their owner.
        const bool isChild = (dwStyle & 0xC0000000u) == 0x40000000u;
        uint32_t controlId = 0;
        if (isChild && parentHandle != 0) {
            controlId = (uint32_t)(uintptr_t)hMenu;
        }
        LOG_INFO << "[User32] BEFORE CreateVirtualWindow: '" << className << "' size:" << nWidth << "x" << nHeight << std::endl;
        uint32_t effectiveParent = isChild ? parentHandle : 0;
        const std::string desktopClass = DesktopClassName((uintptr_t)lpClassName,
                                                          std::wstring(className.begin(), className.end()), className);
        const int createH = ClampDropdownComboBoxHeight(desktopClass, dwStyle, nHeight);
        uint32_t hwnd = s_desktop->CreateVirtualWindow(cleanWinName, X, Y, nWidth, createH, effectiveParent, controlId, dwStyle, dwExStyle, desktopClass);
        CreateComboParts(hwnd, nHeight);
        if (className == "MDICLIENT" || className == "mdiclient") {
            if (auto* win = s_desktop->GetWindow(hwnd); win && lpParam &&
                guest::ptr((uintptr_t)lpParam) &&
                guest::ptr((uintptr_t)lpParam + 7)) {
                win->mdiFirstChildId = guest::rd32((uintptr_t)lpParam + 4);
            }
        }
        if (isChild) {
            // Child windows start hidden without WS_VISIBLE and wait for ShowWindow
            // (InstallShield's hidden ISTWinCls/ISBarCls panes). The desktop's
            // show-by-default heuristic is only meant for top-level game windows.
            if (auto* win = s_desktop->GetWindow(hwnd)) win->visible = (dwStyle & 0x10000000) != 0;
        } else if (auto* win = s_desktop->GetWindow(hwnd)) {
            win->guestShown = (dwStyle & 0x10000000) != 0; // WS_VISIBLE
            // A window without WS_VISIBLE stays hidden until ShowWindow,
            // SetWindowPos(SWP_SHOWWINDOW) or a fullscreen mode shows it, as on
            // Windows. Showing it anyway drew QuickTime's never-shown MCFader
            // popup as a white box at (0,0) and Winamp's unused tooltip window
            // as a 640x480 captioned box.
            if (!(dwStyle & 0x10000000))
                win->visible = false;
        }
        if (!isChild && ShouldHideGameWindow(cleanWinName)) {
            if (auto* win = s_desktop->GetWindow(hwnd)) {
                win->visible = false;
                LOG_INFO << "[User32] Suppressing game-specific developer window '" << cleanWinName << "'" << std::endl;
            }
        }
        // For non-child windows with a parent, store as owner (top-level with ownership link)
        if (!isChild && parentHandle != 0) {
            if (auto* win = s_desktop->GetWindow(hwnd)) {
                // The owner is the top-level window the given parent belongs to.
                uint32_t owner = parentHandle;
                for (int depth = 0; depth < 256; ++depth) {
                    VirtualWindow* ow = s_desktop->GetWindow(owner);
                    if (!ow || ow->parentHandle == 0) break;
                    owner = ow->parentHandle;
                }
                win->ownerHandle = owner;
                LOG_INFO << "[User32] Set ownerHandle=" << owner << " for popup HWND=" << hwnd << std::endl;
            }
        }
        LOG_INFO << "[User32] AFTER CreateVirtualWindow: hwnd=" << hwnd << std::endl;
        
        
        // Try to find class atom logic (restored)
        uint16_t atom = 0;
        if ((uintptr_t)lpClassName < 0x10000) {
            atom = (uint16_t)(uintptr_t)lpClassName;
        } else {
            const std::wstring wClassName = guest::widen_ansi(className);
            
            for (auto& pair : s_windowClasses) {
                if (_wcsicmp(pair.second.className.c_str(), wClassName.c_str()) == 0) {
                    atom = pair.first;
                    break;
                }
            }
        }
        
        // Special handling for predefined system classes
        if (className == "BUTTON" || className == "Button") atom = kButtonClassAtom; 
        else if (className == "STATIC" || className == "Static") atom = kStaticClassAtom;
        else if (className == "EDIT" || className == "Edit" || className == "RICHEDIT" || className == "RichEdit20A" || className == "RichEdit20W" || className == "RichEdit50W") atom = kEditClassAtom;
        else if (className == "#32770" || className == "Dialog") atom = kDialogClassAtom;
        
        if (atom != 0) {
            s_windowToClass[hwnd] = atom;
            if (auto it = s_windowClasses.find(atom); it != s_windowClasses.end() && it->second.lpfnWndProc)
                if (auto* w = s_desktop->GetWindow(hwnd)) w->guestClassProc = true;
            // Check if this class has extra bytes
            if (s_windowClasses.count(atom)) {
                int extra = s_windowClasses[atom].cbWndExtra;
                if (extra > 0) {
                     LOG_INFO << "[User32] Allocating " << extra << " extra bytes for window " << hwnd << std::endl;
                     VirtualWindow* win = s_desktop->GetWindow(hwnd);
                     if (win) {
                          win->extraBytesAddr = guest::alloc(extra);
                          win->extraBytesSize = extra;
                          // Zero-initialize the extra bytes
                          if (win->extraBytesAddr) {
                              uint8_t* ptr = guest::ptr(win->extraBytesAddr);
                              if (ptr) {
                                  memset(ptr, 0, extra);
                              }
                          }
                     }
                }
            }
        }

        // Track top-level windows for subsequent WS_CHILD auto-parenting.
        if (parentHandle == 0) {
            s_lastTopLevelWindowA = hwnd;
        }
        
        // Attach menu for top-level windows.
        // Win32 semantics:
        // - For non-child windows, CreateWindowEx's hMenu is an HMENU handle.
        // - If hMenu is NULL, class lpszMenuName may specify a menu resource.
        if ((dwStyle & 0x40000000) == 0 && parentHandle == 0) {
            uint32_t menuToAttach = (uint32_t)(uintptr_t)hMenu;

            if (menuToAttach == 0 && atom != 0 && s_windowClasses.count(atom)) {
                const std::wstring& classMenu = s_windowClasses[atom].menuName;
                if (!classMenu.empty()) {
                    void* loadedMenu = nullptr;
                    if (classMenu[0] == L'#') {
                        uint32_t menuId = 0;
                        try {
                            menuId = (uint32_t)std::stoul(std::string(classMenu.begin() + 1, classMenu.end()));
                        } catch (...) {
                            menuId = 0;
                        }
                        if (menuId != 0) {
                            if (FindResourceInternal(hInstance, (const char*)(uintptr_t)menuId, (const char*)(uintptr_t)4, 0))
                                loadedMenu = LoadMenuA(hInstance, (const char*)(uintptr_t)menuId);
                        }
                    } else {
                        std::string classMenuA(classMenu.begin(), classMenu.end());
                        uint32_t guestStr = AllocateGuestString(classMenuA);
                        if (guestStr != 0) {
                            // A class menu that names no resource means no menu, not an empty bar.
                            if (FindResourceInternal(hInstance, (const char*)(uintptr_t)guestStr, (const char*)(uintptr_t)4, 0))
                                loadedMenu = LoadMenuA(hInstance, (const char*)(uintptr_t)guestStr);
                        }
                    }
                    menuToAttach = (uint32_t)(uintptr_t)loadedMenu;
                }
            }

            if (menuToAttach != 0) {
                SetMenu((void*)(uintptr_t)hwnd, (void*)(uintptr_t)menuToAttach);
                LOG_INFO << "[User32] CreateWindowExA attached menu 0x" << std::hex << menuToAttach
                         << " to HWND=" << hwnd << std::dec << std::endl;
            }
        }

        LOG_INFO << "[User32] Created Window HWND=" << hwnd << " Atom=" << std::hex << atom << std::dec << std::endl;

        // Set focus to the most recently created window by default
        // Windows gives a new window no focus; a window the program creates gets it
        // through activation or SetFocus. The host's own windows keep the seed.
        if (s_focusedWindow == 0 && !CanDeliverActivationNow(hwnd)) {
            LOG_INFO << "[User32] Setting initial focus to HWND=" << hwnd << std::endl;
            s_focusedWindow = hwnd;
        }
        EnsureThreadKeyState(GetCurrentThreadId());

        // Creation callbacks can query or replace GWL_HINSTANCE. Initialize it
        // before invoking them and preserve any value they install.
        if (auto* win = s_desktop->GetWindow(hwnd))
            win->windowLongValues[-6] = (long)(uintptr_t)(hInstance ? hInstance : GetModuleHandleA(nullptr));

        // Send WM_NCCREATE and WM_CREATE synchronously
        {
            // Win16 CREATESTRUCT layout (packed, little-endian):
            //   +0: lpCreateParams (DWORD, 4 bytes)
            //   +4: hInstance     (WORD, 2 bytes)
            //   +6: hMenu         (WORD, 2 bytes)
            //   +8: hwndParent    (WORD, 2 bytes)
            //  +10: cy            (SHORT, 2 bytes)
            //  +12: cx            (SHORT, 2 bytes)
            //  +14: y             (SHORT, 2 bytes)
            //  +16: x             (SHORT, 2 bytes)
            //  +18: style         (DWORD, 4 bytes)
            //  +22: lpszName      (DWORD FAR PTR, 4 bytes)
            //  +26: lpszClass     (DWORD FAR PTR, 4 bytes)
            //  +30: dwExStyle     (DWORD, 4 bytes; Windows 3.1)
            //
            // Win16 callbacks dereference these pointers with LES/LDS. Both the
            // structure and its strings must therefore have selector:offset
            // addresses, even though the host works with linear addresses.
            #pragma pack(push, 1)
            struct GuestCreateStructWin16 {
                uint32_t lpCreateParams;
                uint16_t hInstance;
                uint16_t hMenu;
                uint16_t hwndParent;
                int16_t  cy;
                int16_t  cx;
                int16_t  y;
                int16_t  x;
                uint32_t style;
                uint32_t lpszName;
                uint32_t lpszClass;
                uint32_t dwExStyle;
            };
            struct GuestCreateStructWin32 {
                uint32_t lpCreateParams;
                uint32_t hInstance;
                uint32_t hMenu;
                uint32_t hwndParent;
                int32_t cy;
                int32_t cx;
                int32_t y;
                int32_t x;
                uint32_t style;
                uint32_t lpszName;
                uint32_t lpszClass;
                uint32_t dwExStyle;
            };
            #pragma pack(pop)

            const bool win16 = kWin16Vm != nullptr;
            const size_t csSize = win16 ? sizeof(GuestCreateStructWin16) : sizeof(GuestCreateStructWin32);
            const size_t nameSize = winName.size() + 1;
            const size_t classSize = className.size() + 1;
            uint32_t csAddr = guest::alloc(csSize + (win16 ? nameSize + classSize : 0));
            uint32_t csParam = csAddr;
            uint8_t* val = guest::ptr(csAddr);
            if (val) {
                {
                    auto* cs = (GuestCreateStructWin32*)val;
                    cs->lpCreateParams = (uint32_t)(uintptr_t)lpParam;
                    cs->hInstance = (uint32_t)(uintptr_t)hInstance;
                    cs->hMenu = (uint32_t)(uintptr_t)hMenu;
                    cs->hwndParent = parentHandle;
                    cs->cy = nHeight;
                    cs->cx = nWidth;
                    cs->y = Y;
                    cs->x = X;
                    cs->style = dwStyle;
                    cs->lpszName = (uint32_t)(uintptr_t)lpWindowName;
                    cs->lpszClass = (uint32_t)(uintptr_t)lpClassName;
                    cs->dwExStyle = dwExStyle;
                }

                // Fire WH_CBT hooks BEFORE WM_NCCREATE (MFC needs this to attach CWnd*)
                FireCBTCreateHookAsWindows(hwnd, csAddr, dwStyle, dwExStyle, !win16);
                if (!win16) SendInitialGetMinMaxInfo(hwnd, dwStyle, false);

                LOG_INFO << "[User32] Dispatching WM_NCCREATE to HWND=" << hwnd << std::endl;
                int ncResult = SendMessageA((void*)(uintptr_t)hwnd, 0x0081, 0, csParam);
                if (ncResult == 0) {
                    LOG_ERROR << "[User32] WM_NCCREATE returned FALSE, failing CreateWindowExA" << std::endl;
                    s_desktop->CloseWindow(hwnd);
                    return nullptr;
                }

                if (!win16) SendInitialNcCalcSize(hwnd, X, Y, nWidth, nHeight, false);

                LOG_INFO << "[User32] Dispatching WM_CREATE to HWND=" << hwnd << std::endl;
                int createResult = SendMessageA((void*)(uintptr_t)hwnd, 0x0001, 0, csParam);
                if (createResult == -1) {
                    LOG_ERROR << "[User32] WM_CREATE returned -1, destroying window" << std::endl;
                    s_desktop->CloseWindow(hwnd);
                    return nullptr;
                }
                NotifyWinEvent(0x8000 /* EVENT_OBJECT_CREATE */, (HWND)(uintptr_t)hwnd, 0, 0);
                // Win16 apps also need the initial WM_SIZE/WM_MOVE after WM_CREATE
                // (fixed SkiFree rendering and status bar layout).
                if (win16) SendInitialSizeAndMove(hwnd);
                else SendOrDeferInitialSizeAndMove(hwnd, dwStyle);
                ApplyCreationMaximize(hwnd, dwStyle);
                SendParentNotify(hwnd, 0x0001 /* WM_CREATE */);
                RestoreCreationVisibility(hwnd, dwStyle);

                // Many Win16 apps create their main window before their first explicit
                // ShowWindow/UpdateWindow sequence. Mark it dirty now so the message loop
                // can synthesize an initial WM_PAINT instead of leaving a host-created
                // client area permanently blank.
                if (s_desktop) {
                    s_desktop->InvalidateWindow(hwnd);
                }
            }
        }



        return (void*)(uintptr_t)hwnd;
    }

    return (void*)0;
}

void* CreateWindowExW(
    uint32_t dwExStyle, const wchar_t* lpClassName, const wchar_t* lpWindowName,
    uint32_t dwStyle, int X, int Y, int nWidth, int nHeight,
    void* hWndParent, void* hMenu, void* hInstance, void* lpParam) {
    
    std::wstring className;
    if ((uintptr_t)lpClassName < 0x10000) {
        className = L"atom:" + std::to_wstring((uintptr_t)lpClassName);
    } else {
        className = guest::read_wstring(lpClassName);
        EnsureLazyControlClass(className);
    }
    
    std::wstring winName = guest::read_wstring(lpWindowName);
    
    std::string classNameA(className.begin(), className.end());
    std::string winNameA(winName.begin(), winName.end());
    std::string cleanWinNameA = StripAmpersands(winNameA);

    if (GetInstance() &&
        GetInstance()->GetGameSettings().stripSysAnimateTransparent &&
        (dwStyle & 0x0002u /* ACS_TRANSPARENT */)) {
        std::string lowerCls = classNameA;
        for (char& c : lowerCls) c = (char)std::tolower((unsigned char)c);
        if (lowerCls == "sysanimate32") {
            dwStyle &= ~0x0002u;
        }
    }
    
    LOG_INFO << "[User32] CreateWindowExW '" << classNameA << "' title='" << winNameA << "'" << std::endl;
    
    if (s_desktop) {
        // Track last top-level window for automatic parent assignment
        static uint32_t s_lastTopLevelWindow = 0;
        
        // Auto-parent detection: If this is a WS_CHILD window with no parent specified,
        // assign it to the most recently created top-level window
        uint32_t parentHandle = (uint32_t)(uintptr_t)hWndParent;
        PrepareMdiChildCreate(parentHandle, dwExStyle, dwStyle, X, Y, nWidth, nHeight,
                              lpClassName, lpWindowName, hInstance, lpParam);
        if (!kWin16Vm) {
            NormalizeCwUseDefault(dwStyle, X, Y, nWidth, nHeight);
        }
        
        // WS_CHILD = 0x40000000L (already defined in windows.h)
        if (parentHandle == 0 && (dwStyle & 0x40000000) != 0 && s_lastTopLevelWindow != 0) {
            parentHandle = s_lastTopLevelWindow;
            LOG_INFO << "[User32] Auto-assigning parent " << parentHandle 
                      << " to child window '" << winNameA << "'" << std::endl;
        }
        
        // Win32: WS_POPUP takes precedence over WS_CHILD, and a non-child window
        // with hWndParent is owned, not a child.
        const bool isChild = (dwStyle & 0xC0000000u) == 0x40000000u;
        // For child windows, hMenu is actually the control ID; for top-level it's an HMENU
        uint32_t controlId = 0;
        if (isChild && parentHandle != 0) {
            controlId = (uint32_t)(uintptr_t)hMenu;
        }
        uint32_t effectiveParent = isChild ? parentHandle : 0;
        const std::string desktopClass = DesktopClassName((uintptr_t)lpClassName, className, classNameA);
        const int createH = ClampDropdownComboBoxHeight(desktopClass, dwStyle, nHeight);
        uint32_t hwnd = s_desktop->CreateVirtualWindow(cleanWinNameA, X, Y, nWidth, createH, effectiveParent, controlId, dwStyle, dwExStyle, desktopClass);
        CreateComboParts(hwnd, nHeight);
        if (classNameA == "MDICLIENT" || classNameA == "mdiclient") {
            if (auto* win = s_desktop->GetWindow(hwnd); win && lpParam &&
                guest::ptr((uintptr_t)lpParam) &&
                guest::ptr((uintptr_t)lpParam + 7)) {
                win->mdiFirstChildId = guest::rd32((uintptr_t)lpParam + 4);
            }
        }
        if (isChild) {
            // Child windows start hidden without WS_VISIBLE and wait for ShowWindow
            // (InstallShield's hidden ISTWinCls/ISBarCls panes). The desktop's
            // show-by-default heuristic is only meant for top-level game windows.
            if (auto* win = s_desktop->GetWindow(hwnd)) win->visible = (dwStyle & 0x10000000) != 0;
        } else if (auto* win = s_desktop->GetWindow(hwnd)) {
            win->guestShown = (dwStyle & 0x10000000) != 0; // WS_VISIBLE
            // A window without WS_VISIBLE stays hidden until ShowWindow,
            // SetWindowPos(SWP_SHOWWINDOW) or a fullscreen mode shows it, as on
            // Windows. Showing it anyway drew QuickTime's never-shown MCFader
            // popup as a white box at (0,0) and Winamp's unused tooltip window
            // as a 640x480 captioned box.
            if (!(dwStyle & 0x10000000))
                win->visible = false;
        }
        if (!isChild && ShouldHideGameWindow(cleanWinNameA)) {
            if (auto* win = s_desktop->GetWindow(hwnd)) {
                win->visible = false;
                LOG_INFO << "[User32] Suppressing game-specific developer window '" << cleanWinNameA << "'" << std::endl;
            }
        }
        // For non-child windows with a parent, store as owner (top-level with ownership link)
        if (!isChild && parentHandle != 0) {
            if (auto* win = s_desktop->GetWindow(hwnd)) {
                // The owner is the top-level window the given parent belongs to.
                uint32_t owner = parentHandle;
                for (int depth = 0; depth < 256; ++depth) {
                    VirtualWindow* ow = s_desktop->GetWindow(owner);
                    if (!ow || ow->parentHandle == 0) break;
                    owner = ow->parentHandle;
                }
                win->ownerHandle = owner;
                LOG_INFO << "[User32] Set ownerHandle=" << owner << " for popup HWND=" << hwnd << std::endl;
            }
        }
        
        // Find class atom for this window
        uint16_t atom = 0;
        if ((uintptr_t)lpClassName < 0x10000) {
            atom = (uint16_t)(uintptr_t)lpClassName;
        } else {
            for (auto const& [a, info] : s_windowClasses) {
                if (_wcsicmp(info.className.c_str(), className.c_str()) == 0) {
                    atom = a;
                    // Check if class has a menu!
                    // Note: We don't store lpszMenuName directly, we might need to improve WindowClassInfo
                    // For now, if class is "Notepad", assume menu?
                    // Actually, let's just hack it for Notepad specifically or fix WindowClassInfo later.
                    // But looking at log: [User32] Registered ClassExW 'Notepad' ...
                    // If the class has a menu, we should enable it.
                    // Let's assume top-level windows with "Notepad" class have menu for now.
                    // Auto-create and attach menu for Notepad
                    if (className == L"Notepad") {
                        // Try loading Notepad's actual menu resource
                        // Common resource IDs for main menus: 1, 100, 128
                        void* hMenu = LoadMenuW(nullptr, (const wchar_t*)1); // MAKEINTRESOURCE(1)
                        if (!hMenu) {
                            hMenu = LoadMenuW(nullptr, (const wchar_t*)100);
                        }
                        if (!hMenu) {
                            hMenu = LoadMenuW(nullptr, (const wchar_t*)128);
                        }
                        if (hMenu) {
                            SetMenu((void*)(uintptr_t)hwnd, hMenu);
                        }
                    }
                    break;
                }
            }
        }
        
        // Handling for system classes if not found in registered classes
        if (atom == 0) {
             if (className == L"Edit") {
                 atom = kEditClassAtom; // Fake atom for Edit
             } else if (className == L"Button") {
                 atom = kButtonClassAtom; // Fake atom for Button
             } else if (className == L"Static") {
                 atom = kStaticClassAtom; // Fake atom for Static
             }
        }
        
        if (atom) {
            s_windowToClass[hwnd] = atom;
            auto classIt = s_windowClasses.find(atom);
            if (classIt != s_windowClasses.end() && classIt->second.lpfnWndProc)
                if (auto* w = s_desktop->GetWindow(hwnd)) w->guestClassProc = true;
            if (classIt != s_windowClasses.end() && classIt->second.cbWndExtra > 0) {
                int extra = classIt->second.cbWndExtra;
                if (auto* win = s_desktop->GetWindow(hwnd)) {
                    win->extraBytesAddr = guest::alloc(extra);
                    win->extraBytesSize = extra;
                    if (win->extraBytesAddr) {
                        if (uint8_t* ptr = guest::ptr(win->extraBytesAddr))
                            memset(ptr, 0, extra);
                    }
                }
            }
        }
        
        // Track top-level windows for auto-parent assignment
        if (parentHandle == 0) {
            s_lastTopLevelWindow = hwnd;
        }
        
        // Attach menu for top-level windows.
        // Win32 semantics:
        // - For non-child windows, CreateWindowEx's hMenu is an HMENU handle.
        // - If hMenu is NULL, class lpszMenuName may specify a menu resource.
        if ((dwStyle & 0x40000000) == 0 && parentHandle == 0) {
            uint32_t menuToAttach = (uint32_t)(uintptr_t)hMenu;

            if (menuToAttach == 0 && atom != 0 && s_windowClasses.count(atom)) {
                const std::wstring& classMenu = s_windowClasses[atom].menuName;
                if (!classMenu.empty()) {
                    void* loadedMenu = nullptr;
                    if (classMenu[0] == L'#') {
                        uint32_t menuId = 0;
                        try {
                            menuId = (uint32_t)std::stoul(std::string(classMenu.begin() + 1, classMenu.end()));
                        } catch (...) {
                            menuId = 0;
                        }
                        if (menuId != 0) {
                            loadedMenu = LoadMenuW(hInstance, (const wchar_t*)(uintptr_t)menuId);
                        }
                    } else {
                        loadedMenu = LoadMenuW(hInstance, classMenu.c_str());
                    }
                    menuToAttach = (uint32_t)(uintptr_t)loadedMenu;
                }
            }

            if (menuToAttach != 0) {
                SetMenu((void*)(uintptr_t)hwnd, (void*)(uintptr_t)menuToAttach);
                LOG_INFO << "[User32] CreateWindowExW attached menu 0x" << std::hex << menuToAttach
                         << " to HWND=" << hwnd << std::dec << std::endl;
            }
        }
        
        // Windows gives a new window no focus; a window the program creates gets it
        // through activation or SetFocus. The host's own windows keep the seed.
        if (s_focusedWindow == 0 && !CanDeliverActivationNow(hwnd)) {
            LOG_INFO << "[User32] Setting initial focus to HWND=" << hwnd << std::endl;
            s_focusedWindow = hwnd;
        }
        EnsureThreadKeyState(GetCurrentThreadId());

        // Send WM_NCCREATE (0x0081) first! 
        // We need to synthesize a CREATESTRUCT in guest memory for this.
        {
            struct GuestCreateStruct {
                uint32_t lpCreateParams;
                uint32_t hInstance;
                uint32_t hMenu;
                uint32_t hwndParent;
                int32_t cy;
                int32_t cx;
                int32_t y;
                int32_t x;
                int32_t style;
                uint32_t lpszName;
                uint32_t lpszClass;
                uint32_t dwExStyle;
            };
            
            // Allocate guest memory for CREATESTRUCT
            uint32_t csAddr = guest::alloc(sizeof(GuestCreateStruct));
            uint8_t* val = guest::ptr(csAddr);
            if (val) {
                GuestCreateStruct* cs = (GuestCreateStruct*)val;
                cs->lpCreateParams = (uint32_t)(uintptr_t)lpParam;
                cs->hInstance = (uint32_t)(uintptr_t)hInstance;
                cs->hMenu = (uint32_t)(uintptr_t)hMenu;
                cs->hwndParent = (uint32_t)(uintptr_t)parentHandle;
                cs->cy = nHeight;
                cs->cx = nWidth;
                cs->y = Y;
                cs->x = X;
                cs->style = dwStyle;
                cs->lpszName = (uint32_t)(uintptr_t)lpWindowName; // Using original pointer
                cs->lpszClass = (uint32_t)(uintptr_t)lpClassName; // Using original pointer
                cs->dwExStyle = dwExStyle;

                // Fire WH_CBT hooks BEFORE WM_NCCREATE (MFC needs this to attach CWnd*)
                FireCBTCreateHookAsWindows(hwnd, csAddr, dwStyle, dwExStyle, true);
                SendInitialGetMinMaxInfo(hwnd, dwStyle, true);
                
                LOG_INFO << "[User32] Dispatching WM_NCCREATE to HWND=" << hwnd
                          << " lpParam=" << std::hex << (uintptr_t)lpParam << std::dec << std::endl;

                // Send synchronously to allow proper initialization
                int ncResult = SendMessageW((void*)(uintptr_t)hwnd, 0x0081, 0, csAddr);
                if (ncResult == 0) {
                    LOG_ERROR << "[User32] WM_NCCREATE returned FALSE, failing CreateWindow" << std::endl;
                    s_desktop->CloseWindow(hwnd);
                    return nullptr;
                }

                SendInitialNcCalcSize(hwnd, X, Y, nWidth, nHeight, true);

                // Send WM_CREATE synchronously with CREATESTRUCT pointer
                // WM_CREATE must return 0 for success, -1 for failure
                LOG_INFO << "[User32] Dispatching WM_CREATE to HWND=" << hwnd << std::endl;
                int createResult = SendMessageW((void*)(uintptr_t)hwnd, 0x0001, 0, csAddr);
                if (createResult == -1) {
                    LOG_ERROR << "[User32] WM_CREATE returned -1, destroying window" << std::endl;
                    s_desktop->CloseWindow(hwnd);
                    return nullptr;
                }
                NotifyWinEvent(0x8000 /* EVENT_OBJECT_CREATE */, (HWND)(uintptr_t)hwnd, 0, 0);
                SendOrDeferInitialSizeAndMove(hwnd, dwStyle);
                ApplyCreationMaximize(hwnd, dwStyle);
                SendParentNotify(hwnd, 0x0001 /* WM_CREATE */);
                RestoreCreationVisibility(hwnd, dwStyle);
            }
        }

        // Trigger initial paint via invalidation (BeginPaint sends WM_ERASEBKGND internally)
        if (s_desktop) {
            s_desktop->InvalidateWindow(hwnd);
        }

        return (void*)(uintptr_t)hwnd;
    }

    return (void*)1;
}

void* CreateWindowA(const char* lpClassName, const char* lpWindowName,
    uint32_t dwStyle, int X, int Y, int nWidth, int nHeight,
    void* hWndParent, void* hMenu, void* hInstance, void* lpParam) {
    // CreateWindowA is CreateWindowExA with dwExStyle=0
    return CreateWindowExA(0, lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight,
        hWndParent, hMenu, hInstance, lpParam);
}

void* CreateWindowW(const wchar_t* lpClassName, const wchar_t* lpWindowName,
    uint32_t dwStyle, int X, int Y, int nWidth, int nHeight,
    void* hWndParent, void* hMenu, void* hInstance, void* lpParam) {
    // CreateWindowW is CreateWindowExW with dwExStyle=0
    return CreateWindowExW(0, lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight,
        hWndParent, hMenu, hInstance, lpParam);
}

// Destroying a window discards what was posted to it, as on Windows: a message
// dispatched to it later reaches a window procedure whose object is gone.
void DiscardQueuedMessages(uint32_t handle) {
    std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
    auto& q = s_msgQueue;
    q.erase(std::remove_if(q.begin(), q.end(),
                           [handle](const GuestMsg& m) { return m.hwnd == handle; }),
            q.end());
}

void RemoveWindowTimers(uint32_t hwnd) {
    std::lock_guard<std::recursive_mutex> lock(s_timerMutex);
    auto& timers = s_timers;
    timers.erase(std::remove_if(timers.begin(), timers.end(), [hwnd](const auto& timer) {
        return timer.windowHandle == hwnd;
    }), timers.end());
}

static void DeactivateAndClearFocusAfterHide(uint32_t handle) {
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(handle) : nullptr;
    if (!win) return;
    const bool hideChild = (win->style & 0x40000000u) != 0;
    // Hiding the active top-level window deactivates it.
    if (!hideChild && s_activeWindow == handle && CanDeliverActivationNow(handle)) {
        s_activeWindow = 0;
        SendGuestNcActivate(handle, false);
        SendMessageToWndProc(handle, 0x0006 /* WM_ACTIVATE */, 0 /* WA_INACTIVE */, 0);
        SendMessageToWndProc(handle, 0x001C /* WM_ACTIVATEAPP */, 0, 0);
        win = s_desktop->GetWindow(handle);
        if (!win) return;
    }
    // Hiding the focused window (or its ancestor) moves focus to its
    // parent (or clears it for a top-level window), matching Windows.
    uint32_t cur = GetFocusedWindow();
    bool hidesFocus = false;
    for (int depth = 0; cur != 0 && depth < 64; ++depth) {
        if (cur == handle) { hidesFocus = true; break; }
        VirtualWindow* cw = s_desktop->GetWindow(cur);
        if (!cw || cw->parentHandle == 0 || !(cw->style & 0x40000000u /* WS_CHILD */)) break;
        cur = cw->parentHandle;
    }
    if (hidesFocus) {
        const bool fromGuest = CanDeliverActivationNow(handle);
        void* next = (win->parentHandle != 0 && (win->style & 0x40000000u /* WS_CHILD */))
                         ? (void*)(uintptr_t)win->parentHandle : nullptr;
        if (fromGuest) SetFocusAsGuest(next);
        else SetFocus(next);
    }
}

int DestroyWindow(void* hWnd) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (!s_desktop) return 1;
    
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) {
        DiscardQueuedMessages(handle);
        return 1;
    }
    
    LOG_INFO << "[User32] DestroyWindow hwnd=" << handle << std::endl;
    
    // Send WM_DESTROY to parent before children (Windows order), and only
    // invoke the window procedure when the window belongs to the current thread
    // (DestroyWindow must not synchronously run another thread's WndProc).
    const uint32_t ownerTid = kWin16Vm ? 0 : GetWindowThreadProcessId((void*)(uintptr_t)handle, nullptr);
    const bool sameThread = kWin16Vm || ownerTid == 0 || ownerTid == GetCurrentThreadId();
    static thread_local unsigned destroyDepth = 0;
    if (!sameThread && destroyDepth == 0) {
        guest::set_last_error(5); // ERROR_ACCESS_DENIED
        return 0;
    }
    if (!sameThread && QueueOwnerThreadDestroy(handle)) return 1;
    struct DestroyDepthGuard {
        unsigned& depth;
        explicit DestroyDepthGuard(unsigned& value) : depth(value) { ++depth; }
        ~DestroyDepthGuard() { --depth; }
    } depthGuard(destroyDepth);
    auto sendDestroyMsg = [&](uint32_t msg) {
        if (!sameThread) return;
        if (uint32_t wndProc = GetWindowProc(handle)) {
            try {
                guest::call(wndProc, {handle, msg, 0, 0});
            } catch (...) {
                LOG_ERROR << "[User32] DestroyWindow: exception in handler for msg=0x"
                          << std::hex << msg << std::dec << std::endl;
            }
        }
    };

    // The window the program destroys (not its children, destroyed along
    // with it): HCBT_DESTROYWND (a hook can refuse), WM_PARENTNOTIFY, then it
    // is hidden as ShowWindow(SW_HIDE) does, which moves the focus out of it.
    const bool topOfDestroy = destroyDepth == 1 && sameThread && !kWin16Vm;
    if (topOfDestroy && CanDeliverActivationNow(handle)) {
        if (!FireCBTHook(4 /* HCBT_DESTROYWND */, handle, 0)) return 0;
        SendParentNotify(handle, 0x0002 /* WM_DESTROY */);
        win = s_desktop->GetWindow(handle);
        if (!win) return 1;
        if (win->style & 0x10000000u) {
            if (win->style & 0x40000000u /* WS_CHILD */) {
                ShowWindow((HWND)(uintptr_t)handle, 0 /* SW_HIDE */);
            } else {
                SetWindowPos((HWND)(uintptr_t)handle, nullptr, 0, 0, 0, 0,
                               0x0080u /* SWP_HIDEWINDOW */ | 0x0010u /* SWP_NOACTIVATE */ |
                               0x0002u /* SWP_NOMOVE */ | 0x0001u /* SWP_NOSIZE */);
                DeactivateAndClearFocusAfterHide(handle);
            }
            win = s_desktop->GetWindow(handle);
            if (!win) return 1;
        }
        // Windows it owns go first, each destroyed as DestroyWindow would.
        if (!(win->style & 0x40000000u /* WS_CHILD */)) {
            std::vector<uint32_t> owned;
            for (uint32_t top : s_desktop->GetTopLevelWindows())
                if (top != handle) {
                    VirtualWindow* tw = s_desktop->GetWindow(top);
                    if (tw && WindowOwnerOf(tw) == handle) owned.push_back(top);
                }
            for (uint32_t o : owned) {
                const unsigned saved = destroyDepth;
                destroyDepth = 0;
                DestroyWindow((void*)(uintptr_t)o);
                destroyDepth = saved;
            }
            win = s_desktop->GetWindow(handle);
            if (!win) return 1;
        }
    }
    // Only the window DestroyWindow was called on reports EVENT_OBJECT_DESTROY,
    // not the children destroyed with it.
    if (topOfDestroy)
        NotifyWinEvent(0x8001 /* EVENT_OBJECT_DESTROY */, (HWND)(uintptr_t)handle, 0, 0);

    sendDestroyMsg(0x0002); // WM_DESTROY
    // Destroying the capture window releases the capture (WM_CAPTURECHANGED
    // after its WM_DESTROY); left set, it sent the next dialog's clicks to a
    // window that no longer exists.
    if (s_captureWindow == handle) ReleaseCapture();
    win = s_desktop->GetWindow(handle);
    if (!win) return 1;

    // Recursively destroy all child windows (copy list since CloseWindow mutates it).
    std::vector<uint32_t> children = win->children;
    for (uint32_t child : children) {
        DestroyWindow((void*)(uintptr_t)child);
    }

    sendDestroyMsg(0x0082); // WM_NCDESTROY

    RemoveWindowTimers(handle);
    
    // Clean up DCs belonging to this window: keep CS_CLASSDC alive (detached),
    // erase cache DCs and CS_OWNDC DCs.
    for (auto dc = Gdi32::s_deviceContexts.begin(); dc != Gdi32::s_deviceContexts.end();) {
        if (dc->second.targetWindow == handle) {
            bool isClassDC = false;
            for (const auto& cls : s_classDCs) {
                if (cls.second == dc->first) { isClassDC = true; break; }
            }
            if (isClassDC) {
                dc->second.targetWindow = 0;
                ++dc;
            } else {
                auto rgnIt = s_dcOwnedRgns.find(dc->first);
                if (rgnIt != s_dcOwnedRgns.end()) {
                    Gdi32::DeleteObject((void*)(uintptr_t)rgnIt->second);
                    s_dcOwnedRgns.erase(rgnIt);
                }
                dc = Gdi32::s_deviceContexts.erase(dc);
            }
        } else {
            ++dc;
        }
    }
    // Clean up tracking
    GetSystemMenu((void*)(uintptr_t)handle, 1);
    s_windowToClass.erase(handle);
    s_windowMenus.erase(handle);
    s_dialogFuncs.erase(handle);
    s_windowLongs.erase(handle);
    
    // Update focus/active if destroying the focused window
    ClearDestroyedWindowFromThreadStates(handle);
    if (s_focusedWindow == handle) s_focusedWindow = 0;
    if (s_activeWindow == handle) s_activeWindow = 0;
    if (s_captureWindow == handle) ReleaseCapture();
    
    // Close via Desktop (removes from windows list, handles parent children)
    s_desktop->CloseWindow(handle);
    DiscardQueuedMessages(handle);
    
    LOG_INFO << "[User32] DestroyWindow done hwnd=" << handle << std::endl;
    return 1;
}

// Windows destroys a thread's windows when the thread exits, without calling
// back into its window procedures. Unreal's splash thread just returns on
// WM_QUIT and leaves its dialog to this (it stayed on screen forever).
static void DestroyWindowTreeSilently(uint32_t handle) {
    Desktop* desktop = s_desktop;
    VirtualWindow* win = desktop ? desktop->GetWindow(handle) : nullptr;
    if (!win) return;
    std::vector<uint32_t> children = win->children;
    for (uint32_t child : children) DestroyWindowTreeSilently(child);
    // Private display DCs belong to the window, including all retained GDI state.
    for (auto dc = Gdi32::s_deviceContexts.begin(); dc != Gdi32::s_deviceContexts.end();) {
        if (dc->second.privateDisplayDC && dc->second.targetWindow == handle)
            dc = Gdi32::s_deviceContexts.erase(dc);
        else
            ++dc;
    }
    s_windowToClass.erase(handle);
    GetSystemMenu((void*)(uintptr_t)handle, 1);
    s_windowMenus.erase(handle);
    s_dialogFuncs.erase(handle);
    s_windowLongs.erase(handle);
    ClearDestroyedWindowFromThreadStates(handle);
    if (s_focusedWindow == handle) s_focusedWindow = 0;
    if (s_activeWindow == handle) s_activeWindow = 0;
    if (s_captureWindow == handle) ReleaseCapture();
    desktop->CloseWindow(handle);
}

// Thread `tid` exited: destroy its windows now, while the id still names it.
// Once the id returns to the pool the sweep below cannot attribute them, and a
// later thread given the same id would appear to own them.
void DestroyWindowsOfExitedThread(uint32_t tid) {
    Desktop* desktop = s_desktop;
    if (!desktop || tid == 0) return;
    std::vector<uint32_t> owned;
    for (uint32_t hwnd : desktop->GetTopLevelWindows()) {
        VirtualWindow* win = desktop->GetWindow(hwnd);
        if (win && win->ownerThreadId == tid) owned.push_back(hwnd);
    }
    for (uint32_t hwnd : owned) {
        LOG_INFO << "[User32] Destroying hwnd=" << hwnd << " of exited thread tid=" << tid << std::endl;
        DestroyWindowTreeSilently(hwnd);
    }
}

void DestroyWindowsOfExitedThreads() {
    Desktop* desktop = s_desktop;
    if (!desktop) return;
    std::vector<uint32_t> orphans;
    for (uint32_t hwnd : desktop->GetTopLevelWindows()) {
        VirtualWindow* win = desktop->GetWindow(hwnd);
        if (!win || win->ownerThreadId == 0) continue;
        // MyGetCurrentThreadId maps s_engine thread handle h to FlGuestThreadId(h).
        uint32_t threadHandle = FlGuestThreadHandle(win->ownerThreadId);
        if (!threadHandle) continue;
        if (threadHandle <= 1 || guest::thread_active(threadHandle)) continue;
        orphans.push_back(hwnd);
    }
    for (uint32_t hwnd : orphans) {
        LOG_INFO << "[User32] Destroying hwnd=" << hwnd << " of exited thread" << std::endl;
        DestroyWindowTreeSilently(hwnd);
    }
}

// Showing a top-level window sends WM_ERASEBKGND before returning (after the
// activation messages, as WM_NCPAINT/WM_ERASEBKGND do on Windows), so the first
// WM_PAINT finds nothing left to erase. Mr. Putts draws its display-card prompt
// with GetDC in WM_PAINT and then calls DefWindowProc; erasing there blacked it out.
static void EraseOnShow(uint32_t handle) {
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(handle) : nullptr;
    if (!win || (win->style & 0x40000000) || !win->erasePending) return; // WS_CHILD
    win->erasePending = false;
    const uint32_t dc = (uint32_t)(uintptr_t)GetDC((HWND)(uintptr_t)handle);
    SendMessageToWndProc(handle, 0x0014, dc, 0); // WM_ERASEBKGND
    ReleaseDC((HWND)(uintptr_t)handle, (void*)(uintptr_t)dc);
}

// ShowWindow's minimize, maximize and restore for a window the program shows,
// as Windows does them: HCBT_MINMAX (a hook can refuse), WM_GETMINMAXINFO for
// a maximize, WM_WINDOWPOSCHANGING with SWP_FRAMECHANGED|SWP_STATECHANGED, the
// new state, WM_NCCALCSIZE(TRUE), EVENT_OBJECT_SHOW for a hidden window, the
// activation, then WM_WINDOWPOSCHANGED, which DefWindowProc turns into WM_MOVE
// and WM_SIZE(SIZE_MINIMIZED/MAXIMIZED/RESTORED).
static int MinMaxShowNow(uint32_t handle, int nCmdShow, int wasVisible, bool creation) {
    Desktop* d = s_desktop;
    VirtualWindow* win = d->GetWindow(handle);
    if (!win) return wasVisible;
    const bool minimize = nCmdShow == 2 || nCmdShow == 6 || nCmdShow == 7;
    const bool maximize = nCmdShow == 3;
    const bool isChild = (win->style & 0x40000000u) != 0;
    // SW_MINIMIZE, SW_SHOWMINNOACTIVE, SW_SHOWNOACTIVATE and SW_NORMALNA don't activate.
    const bool activate = !creation && (nCmdShow == 2 || nCmdShow == 3 || nCmdShow == 9 || nCmdShow == 1);

    if (!FireCBTHook(1 /* HCBT_MINMAX */, handle, (uint32_t)nCmdShow)) return wasVisible;
    win = d->GetWindow(handle);
    if (!win) return wasVisible;
    const bool wasMinimized = (win->style & 0x20000000u) != 0;
    const bool wasMaximized = (win->style & 0x01000000u) != 0;
    // Repeating a visible minimize/maximize still calls HCBT_MINMAX, but
    // does not send another position change or location event.
    if (wasVisible && ((minimize && wasMinimized) || (maximize && wasMaximized)))
        return wasVisible;
    if (wasMinimized && !minimize) {
        if (!SendMessageA((void*)(uintptr_t)handle, 0x0013 /* WM_QUERYOPEN */, 0, 0))
            return wasVisible;
        win = d->GetWindow(handle);
        if (!win) return wasVisible;
    }
    const bool toMaximized = maximize || (!minimize && wasMinimized && win->restoreToMaximized && nCmdShow == 9);
    const bool stateChanged = minimize ? !wasMinimized : (wasMinimized || toMaximized != wasMaximized);

    if (minimize) {
        uint32_t focusRoot = s_focusedWindow;
        for (int depth = 0; focusRoot && depth < 64; ++depth) {
            VirtualWindow* fw = d->GetWindow(focusRoot);
            if (!fw || !(fw->style & 0x40000000u) || !fw->parentHandle) break;
            focusRoot = fw->parentHandle;
        }
        if (focusRoot == handle) SetFocusAsGuest(nullptr);
    }
    // Every maximize asks for the limits (the creation-time style rule doesn't apply).
    const uint32_t limits = toMaximized
        ? SendInitialGetMinMaxInfo(handle, win->style, false, true) : 0;
    win = d->GetWindow(handle);
    if (!win) return wasVisible;

    const SDL_Rect oldRect = win->rect;
    const ClassicNc::Insets oldClient = d->NonClientLayout(*win).client;
    SDL_Rect target = oldRect;
    if (minimize && !isChild) {
        // NT parks minimized top-level windows offscreen. Keep the normal
        // rectangle separately so restoration also produces WM_MOVE.
        target = {-32000, -32000, (int)GetSystemMetrics(57 /* SM_CXMINIMIZED */),
                                  (int)GetSystemMetrics(58 /* SM_CYMINIMIZED */)};
    } else if (toMaximized && limits) {
        // WM_GETMINMAXINFO may replace both the maximized position and size.
        target = {(int32_t)guest::rd32(limits + 16),
                  (int32_t)guest::rd32(limits + 20),
                  (int32_t)guest::rd32(limits + 8),
                  (int32_t)guest::rd32(limits + 12)};
    } else if (toMaximized && isChild && (win->extStyle & 0x40u /* WS_EX_MDICHILD */)) {
        int32_t width = 0, height = 0, x = 0, y = 0;
        FillMdiChildMinMaxInfo(win, &width, &height, &x, &y);
        target = {x, y, width, height};
    } else if (toMaximized && !isChild) {
        const int screenW = d->GetGuestScreenWidth();
        const int screenH = d->GetGuestScreenHeight();
        const bool hasFrame = (win->style & 0x00C00000u) == 0x00C00000u || (win->style & 0x00040000u) != 0;
        if (hasFrame) {
            const int workH = std::max(0, screenH - d->TaskbarHeight());
            target = {-ClassicNc::kCxFrame, -ClassicNc::kCxFrame,
                      screenW + 2 * ClassicNc::kCxFrame, workH + 2 * ClassicNc::kCxFrame};
        } else {
            target = {0, 0, screenW, screenH};
        }
    } else if (!minimize && !toMaximized && (wasMinimized || wasMaximized) &&
               (win->restoreRect.w > 0 || win->restoreRect.h > 0)) {
        target = win->restoreRect;
    }
    const uint32_t flags = 0x0020u /* SWP_FRAMECHANGED */ | (stateChanged ? 0x8000u /* SWP_STATECHANGED */ : 0u) |
                           ((minimize || wasMinimized) ? 0x0100u /* SWP_NOCOPYBITS */ : 0u) |
                           ((!creation && (!wasVisible || minimize)) ? 0x0040u /* SWP_SHOWWINDOW */ : 0u) |
                           (activate ? 0u : 0x0010u /* SWP_NOACTIVATE */);
    SendWindowPosMessage(0x0046 /* WM_WINDOWPOSCHANGING */, handle, 0,
                         {target.x, target.y, target.w, target.h, flags}, nullptr);
    win = d->GetWindow(handle);
    if (!win) return wasVisible;

    if (minimize) {
        if (!wasMinimized && !wasMaximized) win->restoreRect = win->rect;
        if (!wasMinimized) win->restoreToMaximized = wasMaximized;
        win->style = (win->style & ~0x01000000u) | 0x20000000u | 0x10000000u; // WS_MINIMIZE | WS_VISIBLE
        win->isMinimized = true;
        win->hasBeenMinimized = true;
        win->isMaximized = false;
        d->MinimizeWindow(handle);
        win->visible = false;
        if (!isChild) win->rect = target; // SetWindowRect clamps top-level windows to the screen.
    } else {
        if (wasMinimized) d->RestoreWindow(handle);
        win = d->GetWindow(handle);
        if (!win) return wasVisible;
        if (toMaximized && !wasMaximized && !wasMinimized) win->restoreRect = win->rect;
        if (target.x != oldRect.x || target.y != oldRect.y || target.w != oldRect.w || target.h != oldRect.h) {
            d->SetWindowRect(handle, target.x, target.y, target.w, target.h);
            win = d->GetWindow(handle);
            if (!win) return wasVisible;
        }
        if (toMaximized) {
            win->style = (win->style & ~0x20000000u) | 0x01000000u | 0x10000000u; // WS_MAXIMIZE | WS_VISIBLE
            win->isMaximized = true;
            if (wasMinimized) win->restoreToMaximized = true;
        } else {
            win->style = (win->style & ~(0x20000000u | 0x01000000u)) | 0x10000000u;
            win->isMaximized = false;
            win->restoreToMaximized = false;
        }
        win->isMinimized = false;
        win->visible = true;
    }
    if (creation) {
        win->style &= ~0x10000000u;
        win->visible = false;
    } else win->guestShown = true;

    SendResizeNcCalcSize(handle, 0, flags, oldRect, oldClient);
    if (!creation && !wasVisible) NotifyWinEvent(0x8002 /* EVENT_OBJECT_SHOW */, (HWND)(uintptr_t)handle, 0, 0);
    if (activate) {
        if (isChild) SendMessageA((void*)(uintptr_t)handle, 0x0022 /* WM_CHILDACTIVATE */, 0, 0);
        else if (s_activeWindow != handle) ActivateWindowNow(handle);
    }
    if (!creation && !minimize && d->GetWindow(handle)) {
        SendGuestNcPaint(handle);
        EraseOnShow(handle);
        d->InvalidateWindow(handle);
    }
    // Report the actual window/client changes. A state transition still needs
    // WM_SIZE even when the numeric client dimensions happen to be unchanged.
    if (const VirtualWindow* now = d->GetWindow(handle)) {
        const ClassicNc::Insets client = d->NonClientLayout(*now).client;
        uint32_t changedFlags = flags;
        if (now->rect.x == oldRect.x && now->rect.y == oldRect.y) changedFlags |= 0x0002u /* SWP_NOMOVE */;
        if (now->rect.w == oldRect.w && now->rect.h == oldRect.h) changedFlags |= 0x0001u /* SWP_NOSIZE */;
        if (now->rect.x + client.left == oldRect.x + oldClient.left &&
            now->rect.y + client.top == oldRect.y + oldClient.top)
            changedFlags |= 0x1000u /* SWP_NOCLIENTMOVE */;
        if (!stateChanged && now->rect.w - client.left - client.right == oldRect.w - oldClient.left - oldClient.right &&
            now->rect.h - client.top - client.bottom == oldRect.h - oldClient.top - oldClient.bottom)
            changedFlags |= 0x0800u /* SWP_NOCLIENTSIZE */;
        if (!IsWindowVisible((void*)(uintptr_t)handle)) changedFlags |= 0x0008u /* SWP_NOREDRAW */;
        if (wasVisible) changedFlags &= ~0x0040u /* SWP_SHOWWINDOW */;
        SendWindowPosChanged(handle, 0, changedFlags);
        NotifyWinEvent(0x800B /* EVENT_OBJECT_LOCATIONCHANGE */, (HWND)(uintptr_t)handle, 0, 0);
    }
    if (minimize && !wasMinimized)
        NotifyWinEvent(0x0016 /* EVENT_SYSTEM_MINIMIZESTART */, (HWND)(uintptr_t)handle, 0, 0);
    if (!minimize && wasMinimized)
        NotifyWinEvent(0x0017 /* EVENT_SYSTEM_MINIMIZEEND */, (HWND)(uintptr_t)handle, 0, 0);
    return wasVisible;
}

int ShowWindow(HWND hWnd, int nCmdShow) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    // ShowWindow(NULL) fails on Windows. Some engines hide a progress window
    // they never created this way when a load finishes; standing in the main
    // window there hid the game's fullscreen view, which then deactivated and
    // minimized itself.
    if (handle == 0) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    LOG_INFO << "[User32] ShowWindow HWND=" << handle << " Show=" << nCmdShow << std::endl;

    if (!s_desktop) {
        LOG_ERROR << "[User32] ShowWindow: s_desktop is null!" << std::endl;
        return 0;
    }
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) {
        LOG_ERROR << "[User32] ShowWindow: Window " << handle << " not found!" << std::endl;
        return 0;
    }

    // Preserve the guest HWND and its creation state, but never allow a
    // game-database-suppressed developer pane to become visible or take focus.
    if (ShouldHideGameWindow(win->title) && nCmdShow != 0) {
        win->visible = false;
        win->isMinimized = false;
        LOG_INFO << "[User32] Ignoring ShowWindow for suppressed developer window '"
                 << win->title << "'" << std::endl;
        return 0;
    }
    win->guestShown = (nCmdShow != 0);
    const int wasVisible = (win->style & 0x10000000u) ? 1 : 0; // WS_VISIBLE
    // Hiding a hidden window does nothing at all.
    if (nCmdShow == 0 && !wasVisible) return 0;
    const bool pendingSizeMove = nCmdShow != 0 && win->needsSizeMove;
    if (pendingSizeMove) win->needsSizeMove = false;
    {
        const bool minCmd = nCmdShow == 2 || nCmdShow == 6 || nCmdShow == 7;
        const bool restoreCmd = (nCmdShow == 9 || nCmdShow == 1 || nCmdShow == 4 || nCmdShow == 0xCC) &&
            (win->style & (0x20000000u | 0x01000000u));
        if ((minCmd || nCmdShow == 3 || restoreCmd) && !kWin16Vm && CanDeliverActivationNow(handle))
            return MinMaxShowNow(handle, nCmdShow, wasVisible);
    }
    // Restoring a normal window follows the ordinary show path, without a
    // min/max hook or frame change.
    if (nCmdShow == 9 && !(win->style & (0x20000000u | 0x01000000u))) nCmdShow = 1;

    // SW_HIDE=0, SW_SHOWNORMAL=1, SW_SHOWMINIMIZED=2, SW_SHOWMAXIMIZED=3,
    // SW_SHOWNOACTIVATE=4, SW_SHOW=5, SW_MINIMIZE=6, SW_SHOWMINNOACTIVE=7,
    // SW_SHOWNA=8, SW_RESTORE=9, SW_SHOWDEFAULT=10
    
    if (nCmdShow == 0) { // SW_HIDE
        SendMessageToWndProc(handle, 0x0018, 0, 0); // WM_SHOWWINDOW (FALSE)
        win = s_desktop->GetWindow(handle);
        if (!win) return wasVisible;
        win->style &= ~0x10000000u; // Clear WS_VISIBLE
        win->visible = false;
        const bool hideChild = (win->style & 0x40000000u) != 0;
        EndShowWindowPos(handle, BeginShowWindowPos(handle, false, !hideChild));
        DeactivateAndClearFocusAfterHide(handle);
        return wasVisible;
    }
    
    if (nCmdShow == 2 || nCmdShow == 6 || nCmdShow == 7) { // SW_SHOWMINIMIZED, SW_MINIMIZE, SW_SHOWMINNOACTIVE
        const bool wasMinimized = win->isMinimized;
        if (!win->isMinimized && !win->isMaximized) win->restoreRect = win->rect;
        if (!win->isMinimized) win->restoreToMaximized = win->isMaximized;
        win->style = (win->style & ~0x01000000u) | 0x20000000u | 0x10000000u; // WS_MINIMIZE | WS_VISIBLE
        win->isMinimized = true;
        win->hasBeenMinimized = true;
        win->isMaximized = false;
        if (s_desktop) s_desktop->MinimizeWindow(handle);
        if (!wasVisible) SendMessageToWndProc(handle, 0x0018, 1, 0); // WM_SHOWWINDOW (TRUE)
        if (!wasMinimized) SendMessageToWndProc(handle, 0x0005, 1 /* SIZE_MINIMIZED */, 0); // WM_SIZE
        return wasVisible;
    }
    
    if (nCmdShow == 9 || ((nCmdShow == 1 || nCmdShow == 4 || nCmdShow == 0xCC) && (win->isMinimized || win->isMaximized))) { // SW_RESTORE / SW_SHOWNORMAL / SW_SHOWNOACTIVATE / SW_NORMALNA
        const bool wasMinimized = win->isMinimized;
        const bool wasMaximized = win->isMaximized;
        const bool toMaximized = (nCmdShow == 9 && win->isMinimized && win->restoreToMaximized);
        if (s_desktop && win->isMinimized) s_desktop->RestoreWindow(handle);
        if (toMaximized) {
            const bool isChild = (win->style & 0x40000000u) != 0;
            if (!isChild) {
                const int screenW = s_desktop->GetScreenWidth();
                const int screenH = s_desktop->GetScreenHeight();
                const int workH = std::max(0, screenH - s_desktop->TaskbarHeight());
                s_desktop->SetWindowRect(handle, -ClassicNc::kCxFrame, -ClassicNc::kCxFrame,
                                         screenW + 2 * ClassicNc::kCxFrame,
                                         workH + 2 * ClassicNc::kCxFrame);
                win = s_desktop->GetWindow(handle);
                if (!win) return wasVisible;
            }
            win->style = (win->style & ~0x20000000u) | 0x01000000u | 0x10000000u;
            win->isMinimized = false;
            win->isMaximized = true;
            win->visible = true;
            if (!isChild) s_focusedWindow = handle;
            if (!wasVisible) SendMessageToWndProc(handle, 0x0018, 1, 0);
            int clientW = 0, clientH = 0;
            s_desktop->GetGuestClientSize(*win, clientW, clientH);
            SendMessageToWndProc(handle, 0x0005, 2 /* SIZE_MAXIMIZED */,
                                 (std::max(0, clientH) << 16) | (std::max(0, clientW) & 0xFFFF));
            EraseOnShow(handle);
            s_desktop->InvalidateWindow(handle);
            return wasVisible;
        }
        if (win->isMaximized && (win->restoreRect.w > 0 || win->restoreRect.h > 0)) {
            s_desktop->SetWindowRect(handle, win->restoreRect.x, win->restoreRect.y,
                                     win->restoreRect.w, win->restoreRect.h);
            win = s_desktop->GetWindow(handle);
            if (!win) return wasVisible;
        }
        win->style = (win->style & ~(0x20000000u | 0x01000000u)) | 0x10000000u; // clear WS_MINIMIZE/MAXIMIZE, set WS_VISIBLE
        win->isMinimized = false;
        win->isMaximized = false;
        win->restoreToMaximized = false;
        win->visible = true;
        const bool isChild = (win->style & 0x40000000u) != 0;
        const bool activate = !isChild && nCmdShow != 4 && nCmdShow != 0xCC;
        if (activate) s_focusedWindow = handle;
        if (!wasVisible) SendMessageToWndProc(handle, 0x0018, 1, 0); // WM_SHOWWINDOW
        if (!wasVisible || wasMinimized || wasMaximized) {
            int clientW = 0, clientH = 0;
            s_desktop->GetGuestClientSize(*win, clientW, clientH);
            SendMessageToWndProc(handle, 0x0005, 0 /* SIZE_RESTORED */,
                                 (std::max(0, clientH) << 16) | (std::max(0, clientW) & 0xFFFF));
        }
        EraseOnShow(handle);
        s_desktop->InvalidateWindow(handle);
        return wasVisible;
    }
    
    if (nCmdShow == 3) { // SW_SHOWMAXIMIZED
        // A maximized top-level window covers the work area (with the Classic
        // frame pushed outside), and WM_SIZE carries its new client size.
        const bool isChild = (win->style & 0x40000000) != 0; // WS_CHILD
        const bool wasMaximized = win->isMaximized;
        if (!win->isMaximized && !isChild) {
            if (!win->isMinimized) win->restoreRect = win->rect;
            const int screenW = s_desktop->GetGuestScreenWidth();
            const int screenH = s_desktop->GetGuestScreenHeight();
            const int workH = std::max(0, screenH - s_desktop->TaskbarHeight());
            s_desktop->SetWindowRect(handle, -ClassicNc::kCxFrame, -ClassicNc::kCxFrame,
                                     screenW + 2 * ClassicNc::kCxFrame,
                                     workH + 2 * ClassicNc::kCxFrame);
            win = s_desktop->GetWindow(handle);
            if (!win) return 0;
        }
        win->style = (win->style & ~0x20000000u) | 0x01000000u | 0x10000000u; // WS_MAXIMIZE | WS_VISIBLE
        win->isMinimized = false;
        win->isMaximized = true;
        win->visible = true;
        if (!isChild) s_focusedWindow = handle;
        if (!wasVisible) SendMessageToWndProc(handle, 0x0018, 1, 0); // WM_SHOWWINDOW
        if (!wasMaximized) {
            int clientW = 0, clientH = 0;
            s_desktop->GetGuestClientSize(*win, clientW, clientH);
            if (clientW < 0) clientW = 0;
            if (clientH < 0) clientH = 0;
            SendMessageToWndProc(handle, 0x0005, 2, (clientH << 16) | (clientW & 0xFFFF)); // WM_SIZE SIZE_MAXIMIZED
        }
        if (!wasVisible || !wasMaximized) {
            EraseOnShow(handle);
            s_desktop->InvalidateWindow(handle);
        }
        return wasVisible;
    }
    
    // SW_SHOWNORMAL, SW_SHOW, SW_SHOWDEFAULT, SW_SHOWNOACTIVATE, SW_SHOWNA
    // Child windows are never activated or focused by ShowWindow (Wine adds
    // SWP_NOACTIVATE for WS_CHILD); only top-level windows get WM_ACTIVATE*.
    const bool isChild = (win->style & 0x40000000) != 0; // WS_CHILD
    bool activate = !isChild && nCmdShow != 4 && nCmdShow != 8; // No activate for SW_SHOWNOACTIVATE, SW_SHOWNA
    win->style |= 0x10000000u; // WS_VISIBLE
    win->isMinimized = (win->style & 0x20000000u /* WS_MINIMIZE */) != 0;
    win->visible = !win->isMinimized;

    if (activate) {
        // Showing an activating form raises it above its sibling windows.
        // Delphi keeps pre-created dialogs hidden behind the main form until
        // ShowWindow; setting visible alone leaves those dialogs obscured.
        s_desktop->BringWindowToFront(handle);
        win = s_desktop->GetWindow(handle);
        if (!win) return 0;
        if (!CanDeliverActivationNow(handle)) s_focusedWindow = handle;
    }

    bool parentVisible = true;
    if (win->style & 0x40000000u) {
        for (uint32_t p = win->parentHandle; p && p != 0x10001u;) {
            VirtualWindow* pw = s_desktop->GetWindow(p);
            if (!pw) break;
            if (!(pw->style & 0x10000000u)) { parentVisible = false; break; }
            p = pw->parentHandle;
        }
    }

    uint32_t showPosFlags = 0;
    if (!wasVisible || (nCmdShow == 8 /* SW_SHOWNA */ && CanDeliverActivationNow(handle))) {
        SendMessageToWndProc(handle, 0x0018, 1, 0); // WM_SHOWWINDOW (TRUE)
        if (parentVisible) {
            showPosFlags = BeginShowWindowPos(handle, true, activate, !wasVisible);
        }
        win = s_desktop->GetWindow(handle);
        if (!win) return 0;
    }

    // Send activation messages synchronously only when activating
    if (activate && s_activeWindow != handle && CanDeliverActivationNow(handle)) {
        ActivateWindowNow(handle);
        win = s_desktop->GetWindow(handle);
        if (!win) return wasVisible;
    } else if (activate && !wasVisible && !CanDeliverActivationNow(handle)) {
        const uint32_t oldActive = s_activeWindow;
        s_activeWindow = handle;
        if (oldActive && oldActive != handle) {
            PushMessage(oldActive, 0x0086, 0, 0); // WM_NCACTIVATE (FALSE)
            PushMessage(oldActive, 0x0006, 0, handle); // WM_ACTIVATE (WA_INACTIVE)
        }
        // Activation is delivered here, so EnsureActivationMessages must not
        // queue a second WM_ACTIVATEAPP: Nancy Drew's OnActivateApp saves the
        // current game state, and a back-to-back repeat saves its own
        // "resume" state instead, leaving the engine idling forever.
        s_activationMessagesSent = true;
        SendMessageToWndProc(handle, 0x001C, 1, 0); // WM_ACTIVATEAPP (TRUE)
        SendGuestNcActivate(handle, true);
        SendMessageToWndProc(handle, 0x0006, 1, 0); // WM_ACTIVATE (WA_ACTIVE)
        SendMessageToWndProc(handle, 0x0007, 0, 0); // WM_SETFOCUS
    }

    if (!wasVisible) EndShowWindowPos(handle, showPosFlags);
    if (pendingSizeMove) SendInitialSizeAndMove(handle);

    if (!wasVisible) {
        if (!showPosFlags) {
            EraseOnShow(handle);
            SendGuestNcPaint(handle);
        }
        s_desktop->InvalidateWindow(handle);
    }
    
    return wasVisible;
}

int UpdateWindow(HWND hWnd) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (!handle || !s_desktop) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }

    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    if (!win->visible) return 1;

    // A window whose top-level ancestor the guest has not shown yet has an empty
    // update region on Windows, so no WM_PAINT. Aladdin calls UpdateWindow before
    // ShowWindow and its paint handler Locks a DDraw surface that doesn't exist yet.
    VirtualWindow* top = win;
    while (top && top->parentHandle != 0 && (top->style & 0x40000000)) // WS_CHILD
        top = s_desktop->GetWindow(top->parentHandle);
    if (top && !top->guestShown) return 1;
    // Covered by a window above it: an empty update region, so no WM_PAINT yet.
    if (s_desktop->IsCoveredFromAbove(handle)) return 1;

    // Force WM_PAINT if window needs repaint
    if (win->needsRepaint || s_desktop->DoesWindowNeedRepaint(handle)) {
        {
            std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
            s_msgQueue.erase(std::remove_if(s_msgQueue.begin(), s_msgQueue.end(),
                [handle](const GuestMsg& queued) {
                    return queued.hwnd == handle && queued.message == 0x000F;
                }), s_msgQueue.end());
        }
        
        // Build a synthetic MSG with WM_PAINT and dispatch directly
        // Find the window procedure to send WM_PAINT
        uint32_t wndProc = GetWindowProc(handle);
        if (wndProc) {
            uint32_t arg0 = handle;
            uint32_t arg1 = 0x000F; // WM_PAINT
            uint32_t arg2 = 0;
            uint32_t arg3 = 0;
            try {
                guest::call(wndProc, {arg0, arg1, arg2, arg3});
            } catch (...) {
                LOG_ERROR << "[User32] UpdateWindow: exception in window proc" << std::endl;
            }
        } else {
            // Host default procedures still consume the update region. Merely
            // clearing needsRepaint leaves stale full/partial invalidation for
            // the next InvalidateRect (notably after scrolling an own-DC window).
            DefWindowProcA(hWnd, 0x000F /* WM_PAINT */, 0, 0);
        }
    }
    return 1;
}

int SetWindowTextA(void* hWnd, const char* lpString) {
    if (!s_desktop) return 0;
    std::string s = guest::read_string(lpString);
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    LOG_INFO << "[SetWindowTextA] HWND=" << handle << " Text='" << s << "'" << std::endl;

    // Notify on title changes for top-level windows (signals menu/loading state)
    if (!s.empty() && handle != 0) {
        auto win = s_desktop->GetWindow(handle);
        if (win && win->parentHandle == 0 && (win->style & 0x40000000) == 0 && win->title != s) {
            bool isInternal = (win->className.find("Afx") == 0 || win->className.find("Button") == 0 || win->className.find("Static") == 0 || win->className.find("Edit") == 0);
            if (!isInternal) {
                LOG_INFO << "[Window title] " << s << std::endl;
            }
        }
    }
    // SetWindowText is WM_SETTEXT sent to the window, so a control drawing its
    // own caption learns of the change.
    return SendMessageA(hWnd, 0x000C, 0, (int32_t)(uintptr_t)lpString) ? 1 : 0;
}

int SetWindowTextW(void* hWnd, const wchar_t* lpString) {
    std::wstring text = guest::read_wstring(lpString);
    std::string narrowText(text.begin(), text.end()); // Simple conversion
    LOG_INFO << "[User32] SetWindowTextW HWND=" << (uint32_t)(uintptr_t)hWnd << " Text='" << narrowText << "'" << std::endl;
    
    if (!s_desktop) return 0;
    return SendMessageW(hWnd, 0x000C, 0, (uint32_t)(uintptr_t)lpString) ? 1 : 0;
}

int MoveWindow(void* hWnd, int X, int Y, int nWidth, int nHeight, int bRepaint) {
    if (!s_desktop) return 0;
    
    LOG_INFO << "[User32] MoveWindow HWND=" << (uintptr_t)hWnd << " (" << X << "," << Y << ") " << nWidth << "x" << nHeight << std::endl;
    
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* targetWin = s_desktop->GetWindow(handle);
    if (targetWin && targetWin->parentHandle != 0 && (nWidth <= 0 || nHeight <= 0)) {
        VirtualWindow* parentWin = s_desktop->GetWindow(targetWin->parentHandle);
        LOG_INFO << "[User32] MoveWindow HWND=" << handle
                 << " class='" << targetWin->className << "'"
                 << " oldRect=(" << targetWin->rect.x << "," << targetWin->rect.y
                 << "," << targetWin->rect.w << "x" << targetWin->rect.h << ")"
                 << " parent=" << targetWin->parentHandle
                 << " child invalid size " << nWidth << "x" << nHeight
                 << " reqPos=(" << X << "," << Y << ")";
        if (parentWin) {
            LOG_INFO << "  [User32] Parent hwnd=" << parentWin->handle
                     << " class='" << parentWin->className << "'"
                     << " rect=(" << parentWin->rect.x << "," << parentWin->rect.y
                     << "," << parentWin->rect.w << "x" << parentWin->rect.h << ")"
                     << " style=0x" << std::hex << parentWin->style << std::dec
                     << " menu=" << (parentWin->hasMenu ? 1 : 0)
                     << std::endl;
        }
        LOG_INFO << "  [User32] -> clamp/no-op" << std::endl;
        targetWin->needsRepaint = true;
        return 1;
    }

    // A host-only fullscreen override leaves the guest window's geometry intact:
    // games still resize it and rely on the resulting WM_SIZE client dimensions.
    VirtualWindow* winChk = s_desktop->GetWindow(handle);
    if (winChk && winChk->fullscreen && !winChk->hostFullscreenOverride) {
        LOG_INFO << "[User32] MoveWindow HWND=" << handle << " ignored (fullscreen)" << std::endl;
        return 1;
    }

    if (CanDeliverActivationNow(handle)) {
        // MoveWindow uses the same position notifications as SetWindowPos.
        // Its active WM_WINDOWPOSCHANGED guard also prevents a WM_SIZE handler
        // from recursively resizing itself (the Lion King resize loop).
        return SetWindowPos(hWnd, nullptr, X, Y, nWidth, nHeight,
            0x0014u /* SWP_NOZORDER | SWP_NOACTIVATE */ | (bRepaint ? 0u : 0x0008u /* SWP_NOREDRAW */));
    }

    // Snapshot effective (post-clamp) size before the move so we can detect real changes.
    // Real Windows only sends WM_SIZE when the client area actually changes; skipping it
    // for no-op moves prevents reentrant resize loops where a game's WM_SIZE handler
    // calls MoveWindow with the already-current dimensions.
    VirtualWindow* winPre = s_desktop->GetWindow(handle);
    int oldW = winPre ? winPre->rect.w : -1;
    int oldH = winPre ? winPre->rect.h : -1;
    const SDL_Rect oldRect = winPre ? winPre->rect : SDL_Rect{0, 0, 0, 0};
    const ClassicNc::Insets oldClient = winPre ? s_desktop->NonClientLayout(*winPre).client : ClassicNc::Insets{};

    nHeight = ComboResizeHeight(winPre, nHeight);
    s_desktop->SetWindowRect(handle, X, Y, nWidth, nHeight);
    if (IsComboWindow(winPre)) LayoutComboParts(handle);
    if (winPre && !kWin16Vm) {
        if (const VirtualWindow* placed = s_desktop->GetWindow(handle)) {
            if (placed->rect.x != oldRect.x || placed->rect.y != oldRect.y ||
                placed->rect.w != oldRect.w || placed->rect.h != oldRect.h) {
                CropUpdateRegionsAfterMove(handle, 0);
                if (bRepaint) InvalidateChildMove(handle, oldRect, false);
            }
        }
    }
    if (winPre) {
        const VirtualWindow* moved = s_desktop->GetWindow(handle);
        if (moved && (moved->rect.w != oldW || moved->rect.h != oldH)) {
            SendResizeNcCalcSize(handle, 0, 0x0014u /* SWP_NOZORDER | SWP_NOACTIVATE */, oldRect, oldClient);
            if (bRepaint) SendGuestNcPaint(handle);
        }
    }
    
    if (bRepaint) {
        s_desktop->InvalidateWindow(handle);
    }
    
    // Re-fetch after clamping and check whether the size really changed.
    VirtualWindow* win = s_desktop->GetWindow(handle);
    int newW = win ? win->rect.w : -1;
    int newH = win ? win->rect.h : -1;
    if (newW == oldW && newH == oldH) {
        return 1; // Size unchanged – skip WM_SIZE to avoid infinite resize loops
    }

    // Calculate Client Dimensions for WM_SIZE
    int clientW = nWidth;
    int clientH = nHeight;
    if (win) {
        s_desktop->GetGuestClientSize(*win, clientW, clientH);
    }
    if (clientW < 0) clientW = 0;
    if (clientH < 0) clientH = 0;
    
    // Reentrancy guard: if we are already inside a MoveWindow -> WM_SIZE -> guest WndProc
    // -> MoveWindow chain, suppress nested WM_SIZE to prevent infinite recursion.
    // Real Windows behaves this way — nested WM_SIZE is not dispatched during an active
    // sizing operation. Without this guard, Lion King's WM_SIZE handler grows the window
    // 6x4 pixels per iteration until stack overflow (0xc00000fd).
    if (clientW > 0 && clientH > 0) {
        static bool s_inMoveWmSize = false;
        if (!s_inMoveWmSize) {
            s_inMoveWmSize = true;
            SendMessageToWndProc(handle, 0x0005, 0, (clientH << 16) | (clientW & 0xFFFF)); // WM_SIZE (SIZE_RESTORED=0)
            s_inMoveWmSize = false;
        } else {
            LOG_INFO << "[User32] MoveWindow reentrant WM_SIZE suppressed for HWND=" << handle << std::endl;
        }
    }
    
    return 1;
}


// Moving, sizing or (in a composited parent) restacking a visible child
// invalidates what it changes in its parent: the area it left (old minus new),
// or with WS_EX_COMPOSITED both its old and new areas, since the parent then
// repaints everything under it. A composited parent's child also repaints
// whatever part of it is visible. Rects are in the parent's client
// coordinates, where a child's rect lives.
static void InvalidateChildMove(uint32_t child, const SDL_Rect& oldRect, bool restacked) {
    Desktop* desktop = s_desktop;
    VirtualWindow* win = desktop ? desktop->GetWindow(child) : nullptr;
    if (!win || !(win->style & 0x40000000u /* WS_CHILD */) || !win->parentHandle) return;
    const uint32_t parent = win->parentHandle;
    VirtualWindow* pw = desktop->GetWindow(parent);
    if (!pw || !IsWindowVisible((void*)(uintptr_t)child) ||
        !IsWindowVisible((void*)(uintptr_t)parent)) return;
    uint32_t classStyle = 0;
    if (auto c = s_windowToClass.find(parent); c != s_windowToClass.end())
        if (auto ci = s_windowClasses.find(c->second); ci != s_windowClasses.end())
            classStyle = ci->second.style;
    // A child parent drawing on its own parent's DC (CS_PARENTDC) is not composited.
    const bool composited = (pw->extStyle & 0x02000000u /* WS_EX_COMPOSITED */) &&
        (!(pw->style & 0x40000000u /* WS_CHILD */) || !(classStyle & 0x0080u /* CS_PARENTDC */));
    const SDL_Rect newRect = win->rect;
    const bool rectChanged = newRect.x != oldRect.x || newRect.y != oldRect.y ||
                             newRect.w != oldRect.w || newRect.h != oldRect.h;
    if (!rectChanged && !(composited && restacked)) return;

    int pcw = 0, pch = 0;
    desktop->GetGuestClientSize(*pw, pcw, pch);
    const SDL_Rect clip{0, 0, std::max(0, pcw), std::max(0, pch)};
    auto meet = [](const SDL_Rect& a, const SDL_Rect& b) {
        const int x1 = std::max(a.x, b.x), y1 = std::max(a.y, b.y);
        const int x2 = std::min(a.x + a.w, b.x + b.w), y2 = std::min(a.y + a.h, b.y + b.h);
        return SDL_Rect{x1, y1, std::max(0, x2 - x1), std::max(0, y2 - y1)};
    };
    const SDL_Rect oldVis = meet(oldRect, clip), newVis = meet(newRect, clip);
    std::vector<SDL_Rect> exposed;
    auto push = [&](const SDL_Rect& r) { if (r.w > 0 && r.h > 0) exposed.push_back(r); };
    if (composited) {
        push(oldVis);
        push(newVis);
    } else {
        // oldVis minus newVis: bands above and below, then beside.
        const SDL_Rect in = meet(oldVis, newVis);
        if (in.w <= 0 || in.h <= 0) {
            push(oldVis);
        } else {
            push({oldVis.x, oldVis.y, oldVis.w, in.y - oldVis.y});
            push({oldVis.x, in.y + in.h, oldVis.w, oldVis.y + oldVis.h - (in.y + in.h)});
            push({oldVis.x, in.y, in.x - oldVis.x, in.h});
            push({in.x + in.w, in.y, oldVis.x + oldVis.w - (in.x + in.w), in.h});
        }
    }
    for (const SDL_Rect& r : exposed) {
        VirtualWindow* target = desktop->GetWindow(parent);
        if (!target) return;
        const RECT rc{r.x, r.y, r.x + r.w, r.y + r.h};
        MarkWindowInvalidRect(target, parent, &rc, 1);
    }
    if (composited) {
        const SDL_Rect vis = VisibleClientRect(child);
        VirtualWindow* target = desktop->GetWindow(child);
        if (target && vis.w > 0 && vis.h > 0) {
            const RECT rc{vis.x, vis.y, vis.x + vis.w, vis.y + vis.h};
            MarkWindowInvalidRect(target, child, &rc, 1);
        }
    }
}

// The client area a window last computed, held while a frame style bit
// (WS_VSCROLL, WS_HSCROLL) is changed by the system ahead of the
// SetWindowPos(SWP_FRAMECHANGED) that recomputes it: the style already
// describes the new frame, but the comparison that decides SWP_NOCLIENTSIZE
// (and so WM_SIZE) must be against the client area as it was.
static std::unordered_map<uint32_t, ClassicNc::Insets> s_clientBeforeFrameStyle;

void SetFrameStyleBits(uint32_t hwnd, uint32_t set, uint32_t clear) {
    Desktop* desktop = s_desktop;
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win) return;
    const uint32_t style = (win->style & ~clear) | set;
    if (style == win->style) return;
    s_clientBeforeFrameStyle.emplace(hwnd, desktop->NonClientLayout(*win).client);
    win->style = style;
    SetWindowPos((void*)(uintptr_t)hwnd, nullptr, 0, 0, 0, 0,
                              0x0020u /* SWP_FRAMECHANGED */ | 0x0010u /* SWP_NOACTIVATE */ |
                              0x0002u /* SWP_NOMOVE */ | 0x0001u /* SWP_NOSIZE */);
    s_clientBeforeFrameStyle.erase(hwnd);
}

int SetWindowPos(void* hWnd, void* hWndInsertAfter, int X, int Y, int cx, int cy, uint32_t uFlags) {
    if (!s_desktop) return 0;
    if (uFlags & (0x0800u /* SWP_NOCLIENTSIZE */ | 0x1000u /* SWP_NOCLIENTMOVE */)) return 0;
    const uint32_t originalFlags = uFlags;
    
    // SWP flags are defined in windows.h
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (handle == 0) handle = ResolveTopLevelWindow(false);
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;
    // WM_WINDOWPOSCHANGING comes first; the window may change the position,
    // size or flags it is given, and SetWindowPos goes on with those.
    if (!kWin16Vm && !(uFlags & 0x0400u /* SWP_NOSENDCHANGING */)) {
        WindowPosValues req{X, Y, cx, cy, uFlags};
        if (uFlags & SWP_NOMOVE) { req.x = win->rect.x; req.y = win->rect.y; }
        if (uFlags & SWP_NOSIZE) { req.cx = win->rect.w; req.cy = win->rect.h; }
        WindowPosValues got = req;
        if (SendWindowPosMessage(0x0046 /* WM_WINDOWPOSCHANGING */, handle,
                                 (uint32_t)(uintptr_t)hWndInsertAfter, req, &got)) {
            win = s_desktop->GetWindow(handle);
            if (!win) return 0;
            if (got.x != req.x || got.y != req.y) { X = got.x; Y = got.y; uFlags &= ~SWP_NOMOVE; }
            if (got.cx != req.cx || got.cy != req.cy) { cx = got.cx; cy = got.cy; uFlags &= ~SWP_NOSIZE; }
            const uint32_t kGuestFlags = SWP_NOMOVE | SWP_NOSIZE | 0x0004u /* SWP_NOZORDER */ |
                                         0x0008u /* SWP_NOREDRAW */ | 0x0010u /* SWP_NOACTIVATE */ |
                                         0x00C0u /* SHOW/HIDE */;
            uFlags = (uFlags & ~kGuestFlags) | (got.flags & kGuestFlags);
        }
    }
    const int oldX = win->rect.x;
    const int oldY = win->rect.y;
    const int oldW = win->rect.w;
    const int oldH = win->rect.h;
    const bool wasShown = (win->style & 0x10000000u) != 0;
    // WM_WINDOWPOSCHANGING sees the requested SHOW/HIDE flags, but a
    // redundant visibility request does not cause a later change or repaint.
    if (wasShown) uFlags &= ~0x0040u; // SWP_SHOWWINDOW
    else uFlags &= ~0x0080u;          // SWP_HIDEWINDOW
    // SWP_SHOWWINDOW / SWP_HIDEWINDOW change what the desktop draws, not just the
    // guest's view. Director 4 shows its hidden Stage child this way (flags 0x73).
    // They set and clear WS_VISIBLE as ShowWindow does (ddraw test_window_style hides
    // its window with SetWindowPos(SWP_HIDEWINDOW) and checks the style).
    if (uFlags & 0x0040) {
        win->guestShown = true;
        win->style |= 0x10000000u; // WS_VISIBLE
        if (!ShouldHideGameWindow(win->title)) win->visible = true;
    }
    if (uFlags & 0x0080) { win->guestShown = false; win->visible = false; win->style &= ~0x10000000u; }
    if (!kWin16Vm && ((win->style & 0x10000000u) != 0) != wasShown)
        NotifyWinEvent(wasShown ? 0x8003u /* EVENT_OBJECT_HIDE */ : 0x8002u /* EVENT_OBJECT_SHOW */,
                         (HWND)(uintptr_t)handle, 0, 0);

    // Only guest fullscreen owns the guest geometry. Host-only fullscreen
    // retains ordinary guest SetWindowPos behavior.
    if (win->fullscreen && !win->hostFullscreenOverride) {
        LOG_INFO << "[User32] SetWindowPos HWND=" << handle
                 << " ignored size/pos changes (fullscreen)"
                 << " x=" << X << " y=" << Y << " cx=" << cx << " cy=" << cy
                 << " flags=0x" << std::hex << uFlags << std::dec
                 << std::endl;
        // The geometry stays put, but the guest still gets WM_WINDOWPOSCHANGED
        // as real SetWindowPos sends it for any call that is not a pure no-op
        // (Wine's SWP_AGG_STATUSFLAGS test). Some games lay out their child
        // window and compute their blit rectangle only from that message.
        const uint32_t kNoPosChange = SWP_NOMOVE | SWP_NOSIZE | 0x0004u /* SWP_NOZORDER */;
        const bool statusChange = (uFlags & (0x00C0u | 0x0020u)) != 0; // SHOW/HIDE, FRAMECHANGED
        if (!kWin16Vm && ((uFlags & kNoPosChange) != kNoPosChange || statusChange)) {
            SendWindowPosChanged(handle, (uint32_t)(uintptr_t)hWndInsertAfter,
                                 uFlags | SWP_NOMOVE | SWP_NOSIZE |
                                 0x1000u /* SWP_NOCLIENTMOVE */ | 0x0800u /* SWP_NOCLIENTSIZE */);
        }
        return 1;
    }
    
    // Resolve NOMOVE/NOSIZE to the current geometry: -1 is a legal coordinate
    // (Delphi forms set Left/Top to -1 one property at a time).
    int newX = (uFlags & SWP_NOMOVE) ? oldX : X;
    int newY = (uFlags & SWP_NOMOVE) ? oldY : Y;
    int newW = (uFlags & SWP_NOSIZE) ? -1 : cx;
    int newH = (uFlags & SWP_NOSIZE) ? -1 : ComboResizeHeight(win, cy);

    LOG_INFO << "[User32] SetWindowPos HWND=" << handle
             << " after=0x" << std::hex << (uintptr_t)hWndInsertAfter << std::dec
             << " x=" << X << " y=" << Y << " cx=" << cx << " cy=" << cy
             << " flags=0x" << std::hex << uFlags << std::dec
             << " old=(" << oldX << "," << oldY << "," << oldW << "x" << oldH << ")"
             << std::endl;
    
    const SDL_Rect oldRect = win->rect;
    ClassicNc::Insets oldClient = s_desktop->NonClientLayout(*win).client;
    if (auto before = s_clientBeforeFrameStyle.find(handle); before != s_clientBeforeFrameStyle.end()) {
        oldClient = before->second;
        s_clientBeforeFrameStyle.erase(before);
    }
    s_desktop->SetWindowRect(handle, newX, newY, newW, newH);
    if (IsComboWindow(win)) LayoutComboParts(handle);
    // A new size or SWP_FRAMECHANGED recalculates the client area (Wine's
    // calc_ncsize condition).
    const bool frameChanged = (uFlags & 0x0020u) != 0; // SWP_FRAMECHANGED
    const VirtualWindow* resized = s_desktop->GetWindow(handle);
    const bool sizeChanged = resized && (resized->rect.w != oldRect.w || resized->rect.h != oldRect.h);
    if (sizeChanged || frameChanged)
        SendResizeNcCalcSize(handle, (uint32_t)(uintptr_t)hWndInsertAfter, uFlags, oldRect, oldClient);
    if (!(uFlags & SWP_NOSIZE)) {
        for (auto& entry : Gdi32::s_deviceContexts) {
            if (entry.second.targetWindow == handle) {
                entry.second.visRegion.active = false;
            }
        }
    }

    bool zOrderChanged = false;
    uint32_t reorderParent = 0;
    if (!(uFlags & 0x0004u /* SWP_NOZORDER */)) {
        const VirtualWindow* before = s_desktop->GetWindow(handle);
        const uint32_t parent = before ? before->parentHandle : 0;
        auto siblings = [&]() {
            const VirtualWindow* pw = parent ? s_desktop->GetWindow(parent) : nullptr;
            return pw ? pw->children : s_desktop->GetTopLevelWindows();
        };
        const auto oldOrder = siblings();
        s_desktop->SetWindowZOrder(handle, (uint32_t)(uintptr_t)hWndInsertAfter);
        zOrderChanged = oldOrder != siblings();
        reorderParent = parent;
    }
    // A sibling reorder changes the parent's client object, even when the
    // child's rectangle stays put. Report it before activation and the final
    // WM_WINDOWPOSCHANGED.
    if (zOrderChanged && reorderParent && !kWin16Vm)
        NotifyWinEvent(0x8004 /* EVENT_OBJECT_REORDER */, (HWND)(uintptr_t)reorderParent, -4 /* OBJID_CLIENT */, 0);
    if (!kWin16Vm) {
        if (const VirtualWindow* placed = s_desktop->GetWindow(handle)) {
            const bool rectChanged = placed->rect.x != oldRect.x || placed->rect.y != oldRect.y ||
                                     placed->rect.w != oldRect.w || placed->rect.h != oldRect.h;
            if (rectChanged) CropUpdateRegionsAfterMove(handle, 0);
            if (!(uFlags & 0x0008u /* SWP_NOREDRAW */)) InvalidateChildMove(handle, oldRect, zOrderChanged);
        }
    }

    // Real SetWindowPos sends WM_WINDOWPOSCHANGED synchronously; DefWindowProc turns
    // it into WM_MOVE/WM_SIZE. Delphi's VCL updates Left/Top/Width/Height only from
    // that message, so without it a form keeps re-applying its stale design size.
    // Win16 SetWindowPos sends its own WM_MOVE/WM_SIZE after calling us.
    // Without SWP_NOACTIVATE a visible top-level window is activated, before
    // WM_WINDOWPOSCHANGED.
    if (!(uFlags & 0x0010u /* SWP_NOACTIVATE */) && !(uFlags & 0x0080u /* SWP_HIDEWINDOW */)) {
        VirtualWindow* aw = s_desktop->GetWindow(handle);
        if (aw && !(aw->style & 0x08000000u /* WS_DISABLED */) && CanDeliverActivationNow(handle)) {
            if (aw->style & 0x40000000u /* WS_CHILD */) {
                if (aw->style & 0x10000000u)
                    SendMessageA((void*)(uintptr_t)handle, 0x0022 /* WM_CHILDACTIVATE */, 0, 0);
            } else if (s_activeWindow != handle) {
                ActivateWindowNow(handle);
            }
        }
    }
    // Frame/background erasure precedes WM_WINDOWPOSCHANGED. DEFERERASE
    // leaves that work pending for a later paint instead of dispatching it
    // either here or after the changed-position callback.
    if (!kWin16Vm) {
        static std::set<uint32_t> s_erasingPosition;
        VirtualWindow* sw = s_desktop->GetWindow(handle);
        // A child whose frame changed repaints it with its next paint: WM_NCPAINT
        // ahead of WM_ERASEBKGND in BeginPaint.
        if (sw && sw->parentHandle && frameChanged && !(uFlags & 0x0008u /* SWP_NOREDRAW */) &&
            IsWindowVisible((void*)(uintptr_t)handle))
            sw->ncNeedsPaint = true;
        if (sw && !sw->parentHandle && !(uFlags & 0x0008u /* SWP_NOREDRAW */) &&
            (sizeChanged || frameChanged || (uFlags & 0x0040u))) {
            sw->ncNeedsPaint = true;
            if (!(originalFlags & 0x2000u /* SWP_DEFERERASE */) &&
                IsWindowVisible((void*)(uintptr_t)handle) && s_erasingPosition.insert(handle).second) {
                struct EraseGuard {
                    std::set<uint32_t>& active;
                    uint32_t hwnd;
                    ~EraseGuard() { active.erase(hwnd); }
                } guard{s_erasingPosition, handle};
                ErasePendingWindow(handle);
            }
        }
    }
    if (!kWin16Vm) {
        VirtualWindow* now = s_desktop->GetWindow(handle);
        if (now) {
            const ClassicNc::Insets newClient = s_desktop->NonClientLayout(*now).client;
            // The client origin moves with the left/top insets; its size changes
            // with the inset totals. A scroll bar on the right or bottom does only
            // the second.
            const bool clientMoved = newClient.left != oldClient.left || newClient.top != oldClient.top;
            const bool clientSized = newClient.left + newClient.right != oldClient.left + oldClient.right ||
                                     newClient.top + newClient.bottom != oldClient.top + oldClient.bottom;
            const bool moved = now->rect.x != oldX || now->rect.y != oldY || clientMoved;
            const bool sized = now->rect.w != oldW || now->rect.h != oldH || clientSized;
            if (moved || sized || zOrderChanged || (uFlags & 0x00C0u) || frameChanged) {
                SendWindowPosChanged(handle, (uint32_t)(uintptr_t)hWndInsertAfter,
                                     uFlags | (moved ? 0 : 0x1000u /* SWP_NOCLIENTMOVE */)
                                            | (sized ? 0 : 0x0800u /* SWP_NOCLIENTSIZE */));
            }
            if ((moved || sized || frameChanged) && s_desktop->GetWindow(handle))
                NotifyWinEvent(0x800B /* EVENT_OBJECT_LOCATIONCHANGE */, (HWND)(uintptr_t)handle, 0, 0);
        }
    }

    // Keep the document fitted when MFC resizes its MDI client around toolbars.
    win = s_desktop->GetWindow(handle);
    Host* host = GetInstance();
    if (win && host && host->GetGameSettings().fillMdiClient &&
        _stricmp(win->className.c_str(), "MDICLIENT") == 0 &&
        (win->rect.w != oldW || win->rect.h != oldH)) {
        int clientW = 0, clientH = 0;
        s_desktop->GetGuestClientSize(*win, clientW, clientH);
        const auto children = win->children;
        for (uint32_t childHandle : children) {
            VirtualWindow* child = s_desktop->GetWindow(childHandle);
            if (child && (child->extStyle & 0x40u)) {
                SetWindowPos((void*)(uintptr_t)childHandle, nullptr, 0, 0,
                               clientW, clientH, 0x0014u /* SWP_NOZORDER | SWP_NOACTIVATE */);
            }
        }
    }
    return 1;
}

void* BeginDeferWindowPos(int nNumWindows) {
    uint32_t handle = s_nextDeferHandle++;
    LOG_INFO << "[User32] BeginDeferWindowPos count=" << nNumWindows << " -> 0x" << std::hex << handle << std::dec << std::endl;
    return (void*)(uintptr_t)handle;
}

void* DeferWindowPos(void* hWinPosInfo, void* hWnd, void* hWndInsertAfter, int X, int Y, int cx, int cy, uint32_t uFlags) {
    LOG_INFO << "[User32] DeferWindowPos hwnd=0x" << std::hex << (uintptr_t)hWnd << std::dec << " x=" << X << " y=" << Y << " cx=" << cx << " cy=" << cy << std::endl;
    SetWindowPos(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
    return hWinPosInfo ? hWinPosInfo : (void*)(uintptr_t)s_nextDeferHandle;
}

int EndDeferWindowPos(void* hWinPosInfo) {
    LOG_INFO << "[User32] EndDeferWindowPos handle=0x" << std::hex << (uintptr_t)hWinPosInfo << std::dec << std::endl;
    return 1;
}

int AdjustWindowRect(void* lpRect, uint32_t dwStyle, int bMenu) {
    return AdjustWindowRectEx(lpRect, dwStyle, bMenu, 0);
}

// AdjustWindowRectEx with the Classic theme's frame (Common/ClassicNonClient.h).
// Like Windows it doesn't account for scroll bars.
int AdjustWindowRectEx(void* lpRect, uint32_t dwStyle, int bMenu, uint32_t dwExStyle) {
    if (!lpRect) return 0;
    RECT* r = (RECT*)guest::ptr((uintptr_t)lpRect);
    if (!r) return 0;
    const ClassicNc::Insets in = ClassicNc::AdjustInsets(dwStyle, dwExStyle, bMenu != 0);
    r->left -= in.left;
    r->top -= in.top;
    r->right += in.right;
    r->bottom += in.bottom;
    return 1;
}

int GetWindowRect(void* hWnd, void* lpRect) {
    if (!lpRect || !s_desktop) return 0;
    
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (handle == 0x10001 || handle == 0xFFF1) { // GetDesktopWindow() (0xFFF1: Win16 16-bit form): the whole screen
        RECT* r = (RECT*)guest::ptr((uintptr_t)lpRect);
        if (!r) return 0;
        r->left = 0;
        r->top = 0;
        r->right = User32::display_mode().width;
        r->bottom = User32::display_mode().height;
        return 1;
    }
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;

    // Use RECT* for correct member access
    RECT* r = (RECT*)guest::ptr((uintptr_t)lpRect);
    if (!r) return 0;

    // For the DDraw fullscreen hwnd return the DDraw surface dimensions, not the
    // physical screen size. On real Windows with DDSCL_FULLSCREEN the window IS the
    // display at SetDisplayMode resolution (e.g. 640x480). Games that compute outer
    // window size from GetWindowRect + AdjustWindowRect must see the DDraw client size
    // so their math produces a stable result instead of growing each WM_SIZE.
    if (win->fullscreen && !win->hostFullscreenOverride && handle == DDraw::CooperativeWindow() && DDraw::s_ddrawWidth > 0 && DDraw::s_ddrawHeight > 0) {
        r->left   = 0;
        r->top    = 0;
        r->right  = (int)DDraw::s_ddrawWidth;
        r->bottom = (int)DDraw::s_ddrawHeight;
        LOG_INFO << "[User32] GetWindowRect HWND=" << handle << " (DDraw fullscreen) -> (0,0)-("
                 << DDraw::s_ddrawWidth << "," << DDraw::s_ddrawHeight << ")" << std::endl;
        return 1;
    }

    int absX = 0, absY = 0;
    WindowOriginOnScreen(handle, absX, absY);

    r->left = absX;
    r->top = absY;
    r->right = absX + win->rect.w;
    r->bottom = absY + win->rect.h;

    LOG_INFO << "[User32] GetWindowRect HWND=" << handle << " -> (" << r->left << "," << r->top << ")-(" << r->right << "," << r->bottom << ")" << std::endl;
    
    return 1;
}

int EditWndProc(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    if (!s_desktop) return 0;
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win) return 0;

    if (msg == 0x0087 /* WM_GETDLGCODE */ ||
        (msg == 0x0100 /* WM_KEYDOWN */ && win->editDialogMode &&
         (wParam == 0x1B || wParam == 0x09 || (wParam == 0x0D && !(win->style & 0x1000)))))
        return (int)DefWindowProcW((HWND)(uintptr_t)hwnd, msg, wParam, lParam);

    if ((msg >= 0x00B0 && msg <= 0x00B8) || msg == 0x000C || msg == 0x000D || msg == 0x000E) {
        LOG_INFO << "[EditWndProc] hwnd=" << hwnd
                 << " msg=0x" << std::hex << msg
                 << " wParam=0x" << wParam
                 << " lParam=0x" << lParam
                 << std::dec << std::endl;
    }

    if (msg == 0x0007 || msg == 0x0008 || msg == 0x000F || msg == 0x0014) { // WM_SETFOCUS / WM_KILLFOCUS / WM_PAINT / WM_ERASEBKGND
        LOG_INFO << "[EditWndProc] hwnd=" << hwnd
                 << " msg=0x" << std::hex << msg << std::dec
                 << " wParam=0x" << std::hex << wParam
                 << " lParam=0x" << lParam << std::dec << std::endl;
    }

    if (msg == 0x00B0) { // EM_GETSEL
        if (wParam != 0) {
            guest::wr32((uintptr_t)wParam, (uint32_t)win->editSelStart);
        }
        if (lParam != 0) {
            guest::wr32((uintptr_t)lParam, (uint32_t)win->editSelEnd);
        }
        uint32_t packed = ((uint32_t)(win->editSelEnd & 0xFFFF) << 16) | (uint32_t)(win->editSelStart & 0xFFFF);
        LOG_INFO << "[EditWndProc] EM_GETSEL hwnd=" << hwnd
                 << " start=" << win->editSelStart
                 << " end=" << win->editSelEnd << std::endl;
        return (int)packed;
    } else if (msg == 0x00B1) { // EM_SETSEL
        int textLen = (int)win->title.size();
        int start = (int32_t)wParam;
        int end = (int32_t)lParam;

        if (start == -1) start = textLen;
        if (end == -1) end = textLen;
        if (start < 0) start = 0;
        if (end < 0) end = 0;
        if (start > textLen) start = textLen;
        if (end > textLen) end = textLen;
        if (end < start) end = start;

        win->editSelStart = start;
        win->editSelEnd = end;
        win->needsRepaint = true;
        InvalidateRect((void*)(uintptr_t)hwnd, nullptr, 1);
        LOG_INFO << "[EditWndProc] EM_SETSEL hwnd=" << hwnd
                 << " start=" << start
                 << " end=" << end << std::endl;
        return 1;
    } else if (msg == 0x00C5) { // EM_LIMITTEXT
        LOG_INFO << "[EditWndProc] EM_LIMITTEXT hwnd=" << hwnd
                 << " limit=" << wParam << std::endl;
        return 0;
    } else if (msg == 0x00B7) { // EM_SCROLLCARET
        win->needsRepaint = true;
        LOG_INFO << "[EditWndProc] EM_SCROLLCARET hwnd=" << hwnd << std::endl;
        return 1;
    } else if (msg == 0x00D8) { // EM_SETIMESTATUS
        if (wParam == 1 /* EMSIS_COMPOSITIONSTRING */) {
            win->editImeStatus = (uint16_t)(lParam & 0xFFFF);
        }
        return 1;
    } else if (msg == 0x00D9) { // EM_GETIMESTATUS
        return (wParam == 1 /* EMSIS_COMPOSITIONSTRING */) ? (int)(win->editImeStatus & 0xFFFF) : 1;
    } else if (msg == 0x000C) { // WM_SETTEXT
        std::wstring textW = guest::read_wstring((const wchar_t*)(uintptr_t)lParam);
        std::string text(textW.begin(), textW.end());
        win->title = text;
        win->editSelStart = 0;
        win->editSelEnd = 0;
        win->needsRepaint = true;
        InvalidateRect((void*)(uintptr_t)hwnd, nullptr, 1);
        LOG_INFO << "[EditWndProc] WM_SETTEXT hwnd=" << hwnd
                 << " text='" << text << "'" << std::endl;
        return 1;
    } else if (msg == 0x000D) { // WM_GETTEXT
        if (lParam == 0 || wParam == 0) return 0;
        return WriteGuestUtf16(lParam, win->title, (size_t)wParam);
    } else if (msg == 0x000E) { // WM_GETTEXTLENGTH
        return (int)win->title.size();
    }

    if (msg == 0x0007) { // WM_SETFOCUS
        win->needsRepaint = true;
        InvalidateRect((void*)(uintptr_t)hwnd, nullptr, 1);
        return 0;
    } else if (msg == 0x0008) { // WM_KILLFOCUS
        win->needsRepaint = true;
        InvalidateRect((void*)(uintptr_t)hwnd, nullptr, 1);
        return 0;
    } else if (msg == 0x0014) { // WM_ERASEBKGND
        return 1;
    } else if (msg == 0x000F) { // WM_PAINT
        if (PaintEditForDirectDraw(hwnd)) return 0;
        win->needsRepaint = false;
        s_desktop->ValidateWindow(hwnd);
        return 0;
    }
    
    if (msg == 0x0102) { // WM_CHAR
        char c = (char)wParam;
        // Basic printable ascii check
        if (c >= 32 && c <= 126) {
            win->title.push_back(c);
            win->editSelStart = (int)win->title.size();
            win->editSelEnd = win->editSelStart;
            win->needsRepaint = true;
            InvalidateRect((void*)(uintptr_t)hwnd, nullptr, 1);
        }
        return 0;
    } else if (msg == 0x0100) { // WM_KEYDOWN
        if (wParam == 0x08) { // VK_BACK
            if (!win->title.empty()) {
                win->title.pop_back();
                win->editSelStart = (int)win->title.size();
                win->editSelEnd = win->editSelStart;
                win->needsRepaint = true;
                InvalidateRect((void*)(uintptr_t)hwnd, nullptr, 1);
            }
        }
        return 0;
    }
    
    return DefWindowProcA((HWND)(uintptr_t)hwnd, msg, wParam, lParam);
}

int ButtonWndProc(HWND hWnd, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    return 0;
}
} // namespace User32
