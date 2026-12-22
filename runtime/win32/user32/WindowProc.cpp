// Description: Default window procedure and window long/word accessors
#include "user32_internal.hpp"
#include "Common/ClassicNonClient.h"
#include "DialogSubclass.h"
#include "wm/Desktop/TreeView.h"
#include "wm/Desktop/ListView.h"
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
#include <cstdlib>

// ============================================================

namespace User32 {
static constexpr uintptr_t kDialogWndProcSentinel = 0xFFFFFFFDu;

// The window whose guest WM_PAINT handler is running (DispatchMessage), and
// whether that WM_PAINT has reached the built-in procedure.
uint32_t g_paintProbeHwnd = 0;
bool g_paintProbeForwarded = false;

void NotePaintForwarded(uint32_t hwnd) {
    if (hwnd && hwnd == g_paintProbeHwnd) g_paintProbeForwarded = true;
}

// The built-in static procedure's WM_PAINT asks its parent for colors with
// WM_CTLCOLORSTATIC and draws the caption in the DC's text color, over a
// transparent background when the parent set TRANSPARENT. The host draws the
// caption, so it keeps the answer for the renderer.
static void QueryStaticCtlColor(uint32_t hwnd) {
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || !win->parentHandle) return;
    std::string name = win->className;
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (name != "static" && name != "atom:32772") return;
    const uint32_t parent = win->parentHandle;
    void* dc = GetDC((HWND)(uintptr_t)hwnd);
    if (!dc) return;
    SendMessageA((void*)(uintptr_t)parent, 0x0138 /* WM_CTLCOLORSTATIC */, (uint32_t)(uintptr_t)dc,
                              (int32_t)hwnd);
    const uint32_t color = Gdi32::GetTextColor(dc);
    const int bkMode = Gdi32::GetBkMode(dc);
    ReleaseDC((HWND)(uintptr_t)hwnd, dc);
    if (VirtualWindow* after = desktop->GetWindow(hwnd)) {
        if (!after->ctlColorSet || after->ctlTextColor != color || after->ctlTransparent != (bkMode == 1))
            after->needsRepaint = true;
        after->ctlColorSet = true;
        after->ctlTextColor = color;
        after->ctlTransparent = (bkMode == 1);
    }
}

static bool HasHostRenderedControlContent(uint32_t hwnd) {
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || !win->parentHandle) return false;
    std::string name = win->className;
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return name == "static" || name == "atom:32772" ||
           name == "button" || name == "atom:32768" ||
           name == "edit" || name == "atom:32769" ||
           name == "listbox" || name == "atom:32771" ||
           name == "combobox" || name == "atom:32773" ||
           name.rfind("richedit", 0) == 0;
}

// A window the host runs as an edit control: the built-in EDIT/RICHEDIT classes and
// classes superclassing them (Delphi's TEdit). Their guest window procedure hands
// keystrokes to the saved built-in procedure, the default-proc sentinel; the
// typing itself lives in EditWndProc, which DefWindowProc does not reach.
static bool IsHostEditWindow(uint32_t hwnd) {
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || (win->style & 0x0800)) return false; // ES_READONLY: no typing (license/readme views)
    std::string name = win->className;
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return name == "edit" || name == "atom:32769" || name.rfind("richedit", 0) == 0;
}

static bool IsDialogWindowHandle(uint32_t hwnd) {
    return s_dialogFuncs.count(hwnd) != 0 ||
           (s_windowToClass.count(hwnd) &&
            s_windowClasses[s_windowToClass[hwnd]].isDialog);
}

// Dialogs carry DLGWINDOWEXTRA (30) bytes: DWL_MSGRESULT at 0, DWL_DLGPROC at 4,
// DWL_USER at 8. Dialogs built from templates never got them, so a page proc's
// SetWindowLong(DWL_MSGRESULT, FALSE) was dropped (Doom95's sheet OK did nothing).
static void EnsureDialogExtraBytes(VirtualWindow* win, uint32_t hwnd) {
    if (!win || win->extraBytesAddr || !IsDialogWindowHandle(hwnd)) return;
    // Allocate 64 bytes to cover DLGWINDOWEXTRA (30) plus superclass extra bytes (e.g. cguiDialogClass).
    constexpr uint32_t kDialogExtraSize = 64;
    win->extraBytesAddr = guest::alloc(kDialogExtraSize);
    if (!win->extraBytesAddr) return;
    win->extraBytesSize = kDialogExtraSize;
    if (uint8_t* p = guest::ptr(win->extraBytesAddr))
        memset(p, 0, kDialogExtraSize);
}

// Built-in control WndProc: returns a real guest-callable DefWindowProcA stub
// so callers that invoke the returned WNDPROC directly (instead of CallWindowProc)
// don't jump to a non-executable sentinel. CallWindowProc and GetWindowProc
// recognize it (plus legacy 0xFFFFFFFF/0xFFFFFFFE sentinels) for host handling.
static constexpr uint32_t kControlWndProcSentinel = 0xFFFFFFFFu;

uint32_t GetSystemControlWndProc() {
    uint32_t addr = win32_host_addr_of("user32.dll", "DefWindowProcA");
    return addr ? addr : kControlWndProcSentinel;
}

// Built-in control window (dialog item or CreateWindow("BUTTON")) whose window
// procedure lives in the host. Unreal subclasses every dialog control and
// forwards unhandled messages to the proc GWL_WNDPROC returned; a NULL there
// dropped STM_SETIMAGE and WM_PAINT.
static bool IsSystemControlWindow(uint32_t hwnd) {
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || win->parentHandle == 0) return false;
    const std::string& name = win->className;
    if (name == "atom:32768" || name == "atom:32769" || name == "atom:32771" ||
        name == "atom:32772" || name == "atom:32773") return true;
    return IsSystemControlClass(std::wstring(name.begin(), name.end()));
}

static bool PaintPushButtonForDirectDraw(uint32_t hwnd) {
    if (!DDraw::VulkanDirectDrawPresenting()) return false;
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || win->parentHandle == 0 || !win->visible) return false;

    std::string cls = win->className;
    for (char& c : cls) c = (char)std::tolower((unsigned char)c);
    if (cls != "button" && cls != "atom:32768") return false;

    const uint32_t btnType = win->style & 0xFu;
    if (btnType != 0x0u && btnType != 0x1u) return false; // BS_PUSHBUTTON / BS_DEFPUSHBUTTON

    static uint32_t s_scratch = 0;
    if (!s_scratch) s_scratch = guest::alloc(256);
    if (!s_scratch) return false;

    const int32_t w = std::max(0, win->rect.w);
    const int32_t h = std::max(0, win->rect.h);
    if (w <= 0 || h <= 0) return false;

    uint32_t psAddr = s_scratch;
    uint32_t rcAddr = s_scratch + 64;
    uint32_t textAddr = s_scratch + 80;

    guest::wr32(rcAddr + 0, 0);
    guest::wr32(rcAddr + 4, 0);
    guest::wr32(rcAddr + 8, (uint32_t)w);
    guest::wr32(rcAddr + 12, (uint32_t)h);

    if (uint8_t* tptr = guest::ptr(textAddr)) {
        size_t len = std::min<size_t>(win->title.size(), 175);
        memcpy(tptr, win->title.data(), len);
        tptr[len] = 0;
    }

    void* hdc = BeginPaint((HWND)(uintptr_t)hwnd, (void*)(uintptr_t)psAddr);
    if (hdc) {
        FillRect(hdc, (const void*)(uintptr_t)rcAddr, (void*)(uintptr_t)16 /* COLOR_BTNFACE + 1 */);
        Gdi32::SetBkMode(hdc, 1 /* TRANSPARENT */);
        Gdi32::SetTextColor(hdc, win->enabled ? 0x000000u : 0x808080u);
        if (win->fontHandle) Gdi32::SelectObject(hdc, (void*)(uintptr_t)win->fontHandle);
        Gdi32::DrawTextA(hdc, (const char*)(uintptr_t)textAddr, -1, (void*)(uintptr_t)rcAddr, 0x25 /* DT_CENTER | DT_VCENTER | DT_SINGLELINE */);
    }
    EndPaint((HWND)(uintptr_t)hwnd, (const void*)(uintptr_t)psAddr);
    return true;
}

bool PaintEditForDirectDraw(uint32_t hwnd) {
    if (!DDraw::VulkanDirectDrawPresenting()) return false;
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || win->parentHandle == 0 || !win->visible) return false;

    std::string cls = win->className;
    for (char& c : cls) c = (char)std::tolower((unsigned char)c);
    if (cls != "edit" && cls != "atom:32769") return false;

    const int32_t w = std::max(0, win->rect.w);
    const int32_t h = std::max(0, win->rect.h);
    if (w <= 0 || h <= 0) return false;

    // Walk ancestors to find offset within DDraw::CooperativeWindow()'s client area.
    int32_t offX = 0;
    int32_t offY = 0;
    bool underDdraw = false;
    uint32_t curHandle = hwnd;
    for (int depth = 0; depth < 16 && curHandle != 0; ++depth) {
        VirtualWindow* cur = desktop->GetWindow(curHandle);
        if (!cur) break;
        if (curHandle == DDraw::CooperativeWindow()) {
            underDdraw = true;
            break;
        }
        if (cur->parentHandle == 0) break;
        offX += cur->rect.x;
        offY += cur->rect.y;
        curHandle = cur->parentHandle;
    }
    if (!underDdraw || DDraw::CooperativeWindow() == 0) return false;

    static uint32_t s_editScratch = 0;
    if (!s_editScratch) s_editScratch = guest::alloc(512);
    if (!s_editScratch) return false;

    const uint32_t psAddr = s_editScratch;
    const uint32_t rcAddr = s_editScratch + 64;
    const uint32_t textAddr = s_editScratch + 80;

    // Validate the edit control's paint state.
    BeginPaint((HWND)(uintptr_t)hwnd, (void*)(uintptr_t)psAddr);
    EndPaint((HWND)(uintptr_t)hwnd, (const void*)(uintptr_t)psAddr);

    void* hdc = GetDC((HWND)(uintptr_t)DDraw::CooperativeWindow());
    if (!hdc) return false;

    void* oldFont = win->fontHandle ? Gdi32::SelectObject(hdc, (void*)(uintptr_t)win->fontHandle) : nullptr;
    Gdi32::SetTextColor(hdc, 0x000000u);
    Gdi32::SetBkColor(hdc, 0xFFFFFFu);
    Gdi32::SetBkMode(hdc, 2 /* OPAQUE */);

    uint32_t hBrush = (uint32_t)SendMessageA(
        (void*)(uintptr_t)win->parentHandle, 0x0133 /* WM_CTLCOLOREDIT */,
        (uint32_t)(uintptr_t)hdc, (int32_t)hwnd);

    guest::wr32(rcAddr + 0, (uint32_t)offX);
    guest::wr32(rcAddr + 4, (uint32_t)offY);
    guest::wr32(rcAddr + 8, (uint32_t)(offX + w));
    guest::wr32(rcAddr + 12, (uint32_t)(offY + h));
    FillRect(hdc, (const void*)(uintptr_t)rcAddr,
                          hBrush ? (void*)(uintptr_t)hBrush : (void*)(uintptr_t)6 /* COLOR_WINDOW + 1 */);

    std::string displayText = (win->style & 0x0020u /* ES_PASSWORD */)
                                  ? std::string(win->title.size(), '*')
                                  : win->title;
    if (!displayText.empty()) {
        if (uint8_t* tptr = guest::ptr(textAddr)) {
            const size_t len = std::min<size_t>(displayText.size(), 430);
            memcpy(tptr, displayText.data(), len);
            tptr[len] = 0;
        }
        guest::wr32(rcAddr + 0, (uint32_t)(offX + 2));
        guest::wr32(rcAddr + 4, (uint32_t)offY);
        guest::wr32(rcAddr + 8, (uint32_t)std::max(offX + 2, offX + w - 2));
        guest::wr32(rcAddr + 12, (uint32_t)(offY + h));
        Gdi32::SetBkMode(hdc, 1 /* TRANSPARENT */);
        Gdi32::DrawTextA(hdc, (const char*)(uintptr_t)textAddr, -1, (void*)(uintptr_t)rcAddr,
                               0x0824 /* DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX */);
    }

    if (oldFont) Gdi32::SelectObject(hdc, oldFont);
    ReleaseDC((HWND)(uintptr_t)DDraw::CooperativeWindow(), hdc);
    if (DDraw::ShouldPresentDirectDrawNow(false)) {
        DDraw::RenderDirectDrawFrame();
    }
    return true;
}

// BS_OWNERDRAW button WM_PAINT, as the button class does it: ask the parent to
// draw into the button's DC with WM_DRAWITEM. The paint batch makes each
// WM_DRAWITEM replace the previous frame (hover/press redraws) instead of
// stacking on top of it.
static bool PaintOwnerDrawButton(uint32_t hwnd, bool subclassed = false) {
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    // A guest class that superclasses Button (GetClassInfo + CallWindowProc) has
    // its own class name; its default WM_PAINT is still the button class'.
    const bool ownerDraw = subclassed ? (win && win->parentHandle != 0 && (win->style & 0xF) == 0xB)
                                      : IsOwnerDrawButton(win);
    if (!ownerDraw) return false;

    // The guest heap is a bump allocator; reuse one DRAWITEMSTRUCT per nesting level.
    static uint32_t s_drawItemPool[4] = {};
    static int s_drawItemDepth = 0;
    desktop->ValidateWindow(hwnd);
    if (s_drawItemDepth >= 4) return true;
    uint32_t& disAddr = s_drawItemPool[s_drawItemDepth];
    if (!disAddr) disAddr = guest::alloc(48);
    if (!disAddr) return true;

    const uint32_t parent = win->parentHandle;
    const uint32_t ctlId = win->controlId;
    uint32_t state = 0;
    if (win->buttonPressed) state |= 0x0001;                     // ODS_SELECTED
    if (!win->enabled) state |= 0x0004;                          // ODS_DISABLED
    if (GetFocusedWindow() == hwnd) state |= 0x0010;  // ODS_FOCUS
    const uint32_t width = (uint32_t)std::max(0, win->rect.w);
    const uint32_t height = (uint32_t)std::max(0, win->rect.h);
    const uint32_t font = win->fontHandle;

    desktop->BeginPaintBatch(hwnd);
    void* hdc = GetDC((HWND)(uintptr_t)hwnd);
    if (font) Gdi32::SelectObject(hdc, (void*)(uintptr_t)font);
    Gdi32::SetBkColor(hdc, GetSysColor(15)); // COLOR_BTNFACE

    // DRAWITEMSTRUCT: CtlType, CtlID, itemID, itemAction, itemState, hwndItem,
    // hDC, rcItem{l,t,r,b}, itemData.
    uint32_t lParam = disAddr;
    {
        const uint32_t dis[12] = {4 /*ODT_BUTTON*/, ctlId, 0, 1 /*ODA_DRAWENTIRE*/, state, hwnd,
                                  (uint32_t)(uintptr_t)hdc, 0, 0, width, height, 0};
        guest::write(disAddr, dis, sizeof(dis));
    }

    // Direct call like the real button proc: the SendMessage re-entrancy guard
    // would post this, and the DC and struct are gone by the time it's read.
    ++s_drawItemDepth;
    if (IsDialogWindow(parent)) {
        CallDialogMessage(parent, 0x002B, ctlId, lParam); // WM_DRAWITEM
    } else if (uint32_t proc = GetWindowProc(parent)) {
        guest::call(proc, {parent, 0x002B, ctlId, lParam});
    }
    --s_drawItemDepth;

    ReleaseDC((HWND)(uintptr_t)hwnd, hdc);
    desktop->EndPaintBatch(hwnd);
    // Drawing marks the window dirty; clear it so WM_PAINT isn't re-synthesized.
    desktop->ValidateWindow(hwnd);
    return true;
}

// LBS_OWNERDRAWFIXED / LBS_OWNERDRAWVARIABLE list box WM_PAINT, as the list box
// class does it: the parent sizes the items once (WM_MEASUREITEM, unless the
// program set LB_SETITEMHEIGHT) and draws each visible one with WM_DRAWITEM.
// Variable heights are treated as fixed.
static uint32_t SendOwnerDrawToParent(uint32_t parent, uint32_t msg, uint32_t ctlId, uint32_t lParam) {
    // Direct call like the real control: the SendMessage re-entrancy guard would
    // post this, and the struct (and DC) are gone by the time it's read.
    if (IsDialogWindow(parent)) return CallDialogMessage(parent, msg, ctlId, lParam);
    if (uint32_t proc = GetWindowProc(parent))
        return guest::call(proc, {parent, msg, ctlId, lParam});
    return 0;
}

static bool IsOwnerDrawListBox(const VirtualWindow* win) {
    if (!win || win->parentHandle == 0 || !(win->style & 0x0030)) return false; // LBS_OWNERDRAW*
    std::string cls = win->className;
    for (char& c : cls) c = (char)std::tolower((unsigned char)c);
    return cls == "listbox" || cls == "atom:32771";
}

bool PaintOwnerDrawListBox(uint32_t hwnd) {
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!IsOwnerDrawListBox(win) || kWin16Vm) return false;

    static uint32_t s_structPool[4] = {};
    static int s_depth = 0;
    desktop->ValidateWindow(hwnd);
    if (s_depth >= 4) return true;
    uint32_t& structAddr = s_structPool[s_depth];
    if (!structAddr) structAddr = guest::alloc(48);
    if (!structAddr) return true;
    ++s_depth;

    const uint32_t parent = win->parentHandle;
    const uint32_t ctlId = win->controlId;
    const int border = ClassicNc::ControlBorder(win->style, win->extStyle);
    const int innerW = std::max(0, win->rect.w - 2 * border);
    if (!win->ownerDrawMeasured) {
        // MEASUREITEMSTRUCT: CtlType, CtlID, itemID, itemWidth, itemHeight, itemData.
        const uint32_t mis[6] = {2 /*ODT_LISTBOX*/, ctlId, 0, (uint32_t)innerW, (uint32_t)win->listItemHeight,
                                 win->listItemData.empty() ? 0u : win->listItemData[0]};
        guest::write(structAddr, mis, sizeof(mis));
        SendOwnerDrawToParent(parent, 0x002C /* WM_MEASUREITEM */, ctlId, structAddr);
        win = desktop->GetWindow(hwnd);
        if (!win) { --s_depth; return true; }
        const int h = (int)guest::rd32(structAddr + 16);
        if (h > 0 && h <= 255) win->listItemHeight = h;
        win->ownerDrawMeasured = true;
        LOG_INFO << "[ListBox] owner-draw hwnd=" << hwnd << " itemHeight=" << win->listItemHeight << std::endl;
    }

    const int itemH = std::max(1, win->listItemHeight);
    const int count = (int)win->listItems.size();
    const int visible = std::max(1, (win->rect.h - 2 * border) / itemH);
    const bool hasScroll = (win->style & 0x00200000) && count * itemH > win->rect.h - 2 * border; // WS_VSCROLL
    const int itemW = std::max(0, innerW - (hasScroll ? 16 : 0));
    const int top = std::clamp(win->listTopIndex, 0, std::max(0, count - 1));
    const bool focused = GetFocusedWindow() == hwnd;
    const bool enabled = win->enabled;
    const int selection = win->listSelection;
    std::vector<uint32_t> itemData;
    for (int i = top; i < count && i < top + visible; ++i)
        itemData.push_back(i < (int)win->listItemData.size() ? win->listItemData[i] : 0);
    const uint32_t font = win->fontHandle;

    desktop->BeginPaintBatch(hwnd);
    void* hdc = GetDC((HWND)(uintptr_t)hwnd);
    if (font) Gdi32::SelectObject(hdc, (void*)(uintptr_t)font);
    for (int i = top, row = 0; i < count && row < visible; ++i, ++row) {
        uint32_t state = 0;
        if (i == selection) state |= 0x0001 | (focused ? 0x0010u : 0u); // ODS_SELECTED | ODS_FOCUS
        if (!enabled) state |= 0x0004;                                    // ODS_DISABLED
        // DRAWITEMSTRUCT: CtlType, CtlID, itemID, itemAction, itemState, hwndItem,
        // hDC, rcItem{l,t,r,b}, itemData.
        const int y = border + row * itemH;
        const uint32_t dis[12] = {2 /*ODT_LISTBOX*/, ctlId, (uint32_t)i, 1 /*ODA_DRAWENTIRE*/, state, hwnd,
                                  (uint32_t)(uintptr_t)hdc, (uint32_t)border, (uint32_t)y, (uint32_t)(border + itemW),
                                  (uint32_t)(y + itemH), itemData[(size_t)row]};
        guest::write(structAddr, dis, sizeof(dis));
        SendOwnerDrawToParent(parent, 0x002B /* WM_DRAWITEM */, ctlId, structAddr);
        if (!desktop->GetWindow(hwnd)) break;
    }
    ReleaseDC((HWND)(uintptr_t)hwnd, hdc);
    desktop->EndPaintBatch(hwnd);
    desktop->ValidateWindow(hwnd);
    --s_depth;
    return true;
}

// One owner-drawn list box item, repainted in place the way the list box class
// shows a selection or caret change: ODA_SELECT after WM_CTLCOLORLISTBOX, and
// ODA_FOCUS on its own. Items scrolled out of view and hidden lists draw nothing.
void DrawOwnerDrawListItem(uint32_t hwnd, int index, uint32_t action, uint32_t extraState) {
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!IsOwnerDrawListBox(win) || kWin16Vm) return;
    if (!IsWindowVisible((void*)(uintptr_t)hwnd)) return;
    const int count = (int)win->listItems.size();
    if (index < 0 || index >= count) return;
    const int border = ClassicNc::ControlBorder(win->style, win->extStyle);
    const int innerW = std::max(0, win->rect.w - 2 * border);
    const int itemH = std::max(1, win->listItemHeight);
    const int visible = std::max(1, (win->rect.h - 2 * border) / itemH);
    const int top = std::clamp(win->listTopIndex, 0, std::max(0, count - 1));
    if (index < top || index >= top + visible) return;
    const bool hasScroll = (win->style & 0x00200000) && count * itemH > win->rect.h - 2 * border; // WS_VSCROLL
    const int itemW = std::max(0, innerW - (hasScroll ? 16 : 0));

    uint32_t state = extraState;
    if (index == win->listSelection) state |= 0x0001; // ODS_SELECTED
    if (!win->enabled) state |= 0x0004;                // ODS_DISABLED
    const uint32_t parent = win->parentHandle;
    const uint32_t ctlId = win->controlId;
    const uint32_t font = win->fontHandle;
    const uint32_t itemData = index < (int)win->listItemData.size() ? win->listItemData[(size_t)index] : 0;
    const int y = border + (index - top) * itemH;

    static uint32_t s_structPool[4] = {};
    static int s_depth = 0;
    if (s_depth >= 4) return;
    uint32_t& structAddr = s_structPool[s_depth];
    if (!structAddr) structAddr = guest::alloc(48);
    if (!structAddr) return;
    ++s_depth;

    void* hdc = GetDC((HWND)(uintptr_t)hwnd);
    if (action == 2 /* ODA_SELECT */)
        SendMessageA((void*)(uintptr_t)parent, 0x0134 /* WM_CTLCOLORLISTBOX */,
                                  (uint32_t)(uintptr_t)hdc, (int32_t)hwnd);
    if (desktop->GetWindow(hwnd)) {
        desktop->BeginPaintBatch(hwnd);
        if (font) Gdi32::SelectObject(hdc, (void*)(uintptr_t)font);
        const uint32_t dis[12] = {2 /*ODT_LISTBOX*/, ctlId, (uint32_t)index, action, state, hwnd,
                                  (uint32_t)(uintptr_t)hdc, (uint32_t)border, (uint32_t)y, (uint32_t)(border + itemW),
                                  (uint32_t)(y + itemH), itemData};
        guest::write(structAddr, dis, sizeof(dis));
        SendOwnerDrawToParent(parent, 0x002B /* WM_DRAWITEM */, ctlId, structAddr);
        desktop->EndPaintBatch(hwnd);
    }
    ReleaseDC((HWND)(uintptr_t)hwnd, hdc);
    --s_depth;
}

static int ToolbarButtonWidth(const VirtualWindow& win, const ToolbarButton& button) {
    return (button.style & 0x01) ? (button.bitmap > 0 ? button.bitmap : 8)
                                 : win.toolbarButtonWidth;
}

static int ToolbarButtonAt(const VirtualWindow& win, int x, int y) {
    if (y < 0 || y >= win.toolbarButtonHeight + 4) return -1;
    int left = 2;
    for (size_t i = 0; i < win.toolbarButtons.size(); ++i) {
        const ToolbarButton& button = win.toolbarButtons[i];
        if (button.state & 0x08) continue; // TBSTATE_HIDDEN
        int width = ToolbarButtonWidth(win, button);
        if (x >= left && x < left + width) return (int)i;
        left += width;
    }
    return -1;
}


// ---- SysTreeView32 -----------------------------------------------------------
// Items, selection and expansion live in the VirtualWindow; Desktop/TreeView.h lays
// them out and draws them. Notifications reach the parent as WM_NOTIFY like comctl32.

namespace {
using namespace TreeViewUI;
constexpr uint32_t kTviRoot = 0xFFFF0000u, kTviFirst = 0xFFFF0001u, kTviLast = 0xFFFF0002u, kTviSort = 0xFFFF0003u;
constexpr uint32_t TVIF_TEXT = 0x1, TVIF_IMAGE = 0x2, TVIF_PARAM = 0x4, TVIF_STATE = 0x8, TVIF_HANDLE = 0x10,
                   TVIF_SELECTEDIMAGE = 0x20, TVIF_CHILDREN = 0x40;
constexpr uint32_t NM_CLICK = 0xFFFFFFFEu, NM_DBLCLK = 0xFFFFFFFDu, NM_RCLICK = 0xFFFFFFFBu,
                   TVN_SELCHANGINGA = 0xFFFFFE6Fu, TVN_SELCHANGEDA = 0xFFFFFE6Eu,
                   TVN_ITEMEXPANDINGA = 0xFFFFFE6Bu, TVN_ITEMEXPANDEDA = 0xFFFFFE6Au,
                   TVN_KEYDOWN = 0xFFFFFE64u;
constexpr uint32_t TVE_COLLAPSE = 1, TVE_EXPAND = 2, TVE_TOGGLE = 3, TVE_COLLAPSERESET = 0x8000;
constexpr uint32_t TVC_UNKNOWN = 0, TVC_BYMOUSE = 1, TVC_BYKEYBOARD = 2;

std::string LowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

// Scratch guest memory for notification structs (a few, since handlers can nest).
uint32_t NotifyScratch() {
    static uint32_t bufs[4] = {};
    static int next = 0;
    int i = next++ & 3;
    if (!bufs[i]) bufs[i] = guest::alloc(128);
    return bufs[i];
}

void FillTvItem(uint32_t addr, const TreeViewItem* it) {
    for (uint32_t o = 0; o < 40; o += 4) guest::wr32(addr + o, 0);
    if (!it) return;
    guest::wr32(addr + 0, TVIF_HANDLE | TVIF_STATE | TVIF_PARAM);
    guest::wr32(addr + 4, it->id);
    guest::wr32(addr + 8, it->state);
    guest::wr32(addr + 12, 0xFFFFFFFFu);
    guest::wr32(addr + 36, it->lParam);
}

// WM_NOTIFY to the control's parent: a bare NMHDR, or an NMTREEVIEW with old/new items.
long TvNotify(VirtualWindow& tree, uint32_t code, bool nmtv, const TreeViewItem* oldIt, const TreeViewItem* newIt,
              uint32_t action = 0) {
    if (!tree.parentHandle) return 0;
    const uint32_t a = NotifyScratch();
    if (!a) return 0;
    for (uint32_t o = 0; o < 104; o += 4) guest::wr32(a + o, 0);
    guest::wr32(a + 0, tree.handle);
    guest::wr32(a + 4, tree.controlId);
    guest::wr32(a + 8, code);
    if (nmtv) {
        guest::wr32(a + 12, action);
        FillTvItem(a + 16, oldIt);
        FillTvItem(a + 56, newIt);
    }
    return SendMessageA((void*)(uintptr_t)tree.parentHandle, 0x004E /* WM_NOTIFY */, tree.controlId, (int32_t)a);
}

void Repaint(VirtualWindow& w) {
    w.needsRepaint = true;
    if (Desktop* d = GetDesktop()) d->InvalidateWindow(w.handle);
}

void RemoveItem(VirtualWindow& w, uint32_t id) {
    TreeViewItem* it = Find(w, id);
    if (!it) return;
    for (uint32_t c : std::vector<uint32_t>(it->children)) RemoveItem(w, c);
    it = Find(w, id);
    if (!it) return;
    std::vector<uint32_t>& sib = it->parent ? Find(w, it->parent)->children : w.treeRoots;
    sib.erase(std::remove(sib.begin(), sib.end(), id), sib.end());
    if (w.treeSelected == id) w.treeSelected = 0;
    w.treeItems.erase(id);
}

std::string ReadItemText(uint32_t addr) {
    if (!addr || addr == 0xFFFFFFFFu) return {};
    return guest::read_string((const char*)(uintptr_t)addr);
}

// Applies a TVITEMA at `addr` (mask at +0) to an item; `setState` honours stateMask.
void ApplyTvItem(VirtualWindow& w, TreeViewItem& it, uint32_t addr, bool inserting) {
    const uint32_t mask = guest::rd32(addr);
    if (mask & TVIF_TEXT) it.text = ReadItemText(guest::rd32(addr + 16)), it.textW = 0;
    if (mask & TVIF_IMAGE) it.image = (int)guest::rd32(addr + 24);
    if (mask & TVIF_SELECTEDIMAGE) it.selectedImage = (int)guest::rd32(addr + 28);
    if (mask & TVIF_CHILDREN) it.cChildren = (int)guest::rd32(addr + 32);
    if (mask & TVIF_PARAM) it.lParam = guest::rd32(addr + 36);
    if (mask & TVIF_STATE) {
        const uint32_t st = guest::rd32(addr + 8), sm = guest::rd32(addr + 12);
        it.state = (it.state & ~sm) | (st & sm);
        if ((st & sm & TVIS_SELECTED) && !inserting) w.treeSelected = it.id;
        else if ((sm & TVIS_SELECTED) && !(st & TVIS_SELECTED) && w.treeSelected == it.id) w.treeSelected = 0;
        if ((it.state & TVIS_SELECTED) && inserting) w.treeSelected = it.id;
    }
    if (it.selectedImage == 0 && !(mask & TVIF_SELECTEDIMAGE)) it.selectedImage = it.image;
}

uint32_t NextSibling(const VirtualWindow& w, const TreeViewItem& it, int dir) {
    const std::vector<uint32_t>& sib = it.parent ? Find(w, it.parent)->children : w.treeRoots;
    auto f = std::find(sib.begin(), sib.end(), it.id);
    if (f == sib.end()) return 0;
    if (dir > 0) return (f + 1 != sib.end()) ? *(f + 1) : 0;
    return f != sib.begin() ? *(f - 1) : 0;
}

void SortChildren(VirtualWindow& w, std::vector<uint32_t>& ids, bool recurse) {
    std::stable_sort(ids.begin(), ids.end(), [&](uint32_t a, uint32_t b) {
        return LowerCopy(Find(w, a)->text) < LowerCopy(Find(w, b)->text);
    });
    if (recurse) for (uint32_t id : ids) if (TreeViewItem* it = Find(w, id)) SortChildren(w, it->children, true);
}

void ScrollIntoView(VirtualWindow& w, uint32_t id) {
    std::vector<Row> rows;
    VisibleRows(w, rows);
    const int idx = RowIndexOf(rows, id);
    if (idx < 0) return;
    const Layout L = MakeLayout(w, rows.size());
    if (idx < L.firstRow) w.treeScrollRow = idx;
    else if (idx >= L.firstRow + L.visibleRows) w.treeScrollRow = idx - L.visibleRows + 1;
}

bool Select(VirtualWindow& w, uint32_t id, uint32_t how) {
    if (id && !Find(w, id)) return false;
    if (id == w.treeSelected) return true;
    TreeViewItem* cur = Find(w, w.treeSelected);
    TreeViewItem* next = Find(w, id);
    if (TvNotify(w, TVN_SELCHANGINGA, true, cur, next, how)) return false; // parent vetoed
    if ((cur = Find(w, w.treeSelected))) cur->state &= ~TVIS_SELECTED;
    TreeViewItem* old = Find(w, w.treeSelected);
    const TreeViewItem oldCopy = old ? *old : TreeViewItem{};
    w.treeSelected = id;
    if ((next = Find(w, id))) next->state |= TVIS_SELECTED;
    if (id) ScrollIntoView(w, id);
    Repaint(w);
    TvNotify(w, TVN_SELCHANGEDA, true, old ? &oldCopy : nullptr, Find(w, id), how);
    return true;
}

bool Expand(VirtualWindow& w, uint32_t id, uint32_t action) {
    TreeViewItem* it = Find(w, id);
    if (!it || it->children.empty()) return false;
    const bool expanded = (it->state & TVIS_EXPANDED) != 0;
    uint32_t act = action & 0xF;
    if (act == TVE_TOGGLE) act = expanded ? TVE_COLLAPSE : TVE_EXPAND;
    if ((act == TVE_EXPAND && expanded) || (act == TVE_COLLAPSE && !expanded)) {
        if ((action & TVE_COLLAPSERESET) && act == TVE_COLLAPSE) it->state &= ~TVIS_EXPANDEDONCE;
        return act == TVE_EXPAND; // already in that state
    }
    if (TvNotify(w, TVN_ITEMEXPANDINGA, true, nullptr, it, act)) return false; // parent vetoed
    it = Find(w, id);
    if (!it) return false;
    if (act == TVE_EXPAND) it->state |= TVIS_EXPANDED | TVIS_EXPANDEDONCE;
    else {
        it->state &= ~TVIS_EXPANDED;
        if (action & TVE_COLLAPSERESET) it->state &= ~TVIS_EXPANDEDONCE;
        // a selected descendant moves to the collapsed item, as in comctl32
        for (uint32_t a = w.treeSelected; a;) {
            const TreeViewItem* s = Find(w, a);
            if (!s) break;
            if (s->parent == id) { Select(w, id, TVC_UNKNOWN); break; }
            a = s->parent;
        }
    }
    Repaint(w);
    TvNotify(w, TVN_ITEMEXPANDEDA, true, nullptr, Find(w, id), act);
    return true;
}

uint32_t NextVisible(const VirtualWindow& w, uint32_t id, int dir) {
    std::vector<Row> rows;
    VisibleRows(w, rows);
    const int idx = RowIndexOf(rows, id);
    if (idx < 0) return 0;
    const int n = idx + dir;
    return (n >= 0 && n < (int)rows.size()) ? rows[n].id : 0;
}

bool HandleTreeView(VirtualWindow& w, uint32_t Msg, uint32_t wParam, uint32_t lParam, long& result) {
    switch (Msg) {
    case 0x1100: { // TVM_INSERTITEMA
        if (!lParam || !guest::ptr(lParam) || !guest::ptr((uint64_t)lParam + 47)) { result = 0; return true; }
        uint32_t parent = guest::rd32(lParam), after = guest::rd32(lParam + 4);
        if (parent == kTviRoot) parent = 0;
        if (parent && !Find(w, parent)) { result = 0; return true; }
        TreeViewItem it;
        it.id = w.treeNextId++;
        it.parent = parent;
        ApplyTvItem(w, it, lParam + 8, true);
        std::vector<uint32_t>& sib = parent ? Find(w, parent)->children : w.treeRoots;
        w.treeItems[it.id] = it;
        TreeViewItem& ref = w.treeItems[it.id];
        if (after == kTviFirst) sib.insert(sib.begin(), ref.id);
        else if (after == kTviSort) {
            auto pos = std::upper_bound(sib.begin(), sib.end(), ref.id, [&](uint32_t a, uint32_t b) {
                return LowerCopy(Find(w, a)->text) < LowerCopy(Find(w, b)->text);
            });
            sib.insert(pos, ref.id);
        } else {
            auto f = (after != kTviLast && after) ? std::find(sib.begin(), sib.end(), after) : sib.end();
            if (f != sib.end()) sib.insert(f + 1, ref.id); else sib.push_back(ref.id);
        }
        Repaint(w);
        result = (long)ref.id;
        return true;
    }
    case 0x1101: { // TVM_DELETEITEM
        if (lParam == kTviRoot) { w.treeItems.clear(); w.treeRoots.clear(); w.treeSelected = 0; w.treeScrollRow = 0; }
        else RemoveItem(w, lParam);
        Repaint(w);
        result = 1;
        return true;
    }
    case 0x1102: // TVM_EXPAND
        result = Expand(w, lParam, wParam) ? 1 : 0;
        return true;
    case 0x1104: { // TVM_GETITEMRECT
        if (!lParam || !guest::ptr(lParam) || !guest::ptr((uint64_t)lParam + 15)) { result = 0; return true; }
        SDL_Rect r{};
        if (!ItemRect(w, guest::rd32(lParam), wParam != 0, r)) { result = 0; return true; }
        guest::wr32(lParam, (uint32_t)r.x);
        guest::wr32(lParam + 4, (uint32_t)r.y);
        guest::wr32(lParam + 8, (uint32_t)(r.x + r.w));
        guest::wr32(lParam + 12, (uint32_t)(r.y + r.h));
        result = 1;
        return true;
    }
    case 0x1105: result = (long)w.treeItems.size(); return true;           // TVM_GETCOUNT
    case 0x1106: result = w.treeIndent; return true;                       // TVM_GETINDENT
    case 0x1107: w.treeIndent = std::max(5, (int)wParam); Repaint(w); result = 0; return true; // TVM_SETINDENT
    case 0x1108: // TVM_GETIMAGELIST
        result = (long)(wParam == 2 ? w.treeStateImageList : w.treeNormalImageList);
        return true;
    case 0x1109: { // TVM_SETIMAGELIST
        uint32_t& slot = (wParam == 2) ? w.treeStateImageList : w.treeNormalImageList;
        result = (long)slot;
        slot = lParam;
        for (auto& kv : w.treeItems) kv.second.textW = 0;
        Repaint(w);
        return true;
    }
    case 0x110A: { // TVM_GETNEXTITEM
        const TreeViewItem* it = Find(w, lParam);
        std::vector<Row> rows;
        uint32_t r = 0;
        switch (wParam) {
        case 0: r = w.treeRoots.empty() ? 0 : w.treeRoots.front(); break;                  // TVGN_ROOT
        case 1: r = it ? NextSibling(w, *it, +1) : 0; break;                               // NEXT
        case 2: r = it ? NextSibling(w, *it, -1) : 0; break;                               // PREVIOUS
        case 3: r = it ? it->parent : 0; break;                                            // PARENT
        case 4: r = it ? (it->children.empty() ? 0 : it->children.front()) : (w.treeRoots.empty() ? 0 : w.treeRoots.front()); break; // CHILD
        case 5: VisibleRows(w, rows); { const Layout L = MakeLayout(w, rows.size()); r = L.firstRow < (int)rows.size() ? rows[L.firstRow].id : 0; } break; // FIRSTVISIBLE
        case 6: r = it ? NextVisible(w, it->id, +1) : 0; break;                            // NEXTVISIBLE
        case 7: r = it ? NextVisible(w, it->id, -1) : 0; break;                            // PREVIOUSVISIBLE
        case 9: r = w.treeSelected; break;                                                 // CARET
        default: r = 0; break;
        }
        result = (long)r;
        return true;
    }
    case 0x110B: { // TVM_SELECTITEM
        switch (wParam) {
        case 9: result = Select(w, lParam, TVC_UNKNOWN) ? 1 : 0; break;                    // TVGN_CARET
        case 5: {                                                                          // TVGN_FIRSTVISIBLE
            std::vector<Row> rows;
            VisibleRows(w, rows);
            const int idx = RowIndexOf(rows, lParam);
            if (idx >= 0) { w.treeScrollRow = idx; Repaint(w); }
            result = idx >= 0;
            break;
        }
        default: result = 1; break;                                                        // DROPHILITE: not drawn
        }
        return true;
    }
    case 0x110C: { // TVM_GETITEMA
        if (!lParam || !guest::ptr(lParam) || !guest::ptr((uint64_t)lParam + 39)) { result = 0; return true; }
        const TreeViewItem* it = Find(w, guest::rd32(lParam + 4));
        if (!it) { result = 0; return true; }
        const uint32_t mask = guest::rd32(lParam);
        if (mask & TVIF_TEXT) {
            const uint32_t buf = guest::rd32(lParam + 16), cap = guest::rd32(lParam + 20);
            if (buf && cap) {
                const uint32_t n = std::min<uint32_t>((uint32_t)it->text.size(), cap - 1);
                guest::write(buf, it->text.data(), n);
                guest::wr8(buf + n, 0);
            }
        }
        if (mask & TVIF_IMAGE) guest::wr32(lParam + 24, (uint32_t)it->image);
        if (mask & TVIF_SELECTEDIMAGE) guest::wr32(lParam + 28, (uint32_t)it->selectedImage);
        if (mask & TVIF_CHILDREN) guest::wr32(lParam + 32, it->children.empty() ? (uint32_t)it->cChildren : 1u);
        if (mask & TVIF_PARAM) guest::wr32(lParam + 36, it->lParam);
        if (mask & TVIF_STATE) guest::wr32(lParam + 8, it->state & guest::rd32(lParam + 12));
        result = 1;
        return true;
    }
    case 0x110D: { // TVM_SETITEMA
        if (!lParam || !guest::ptr(lParam) || !guest::ptr((uint64_t)lParam + 39)) { result = 0; return true; }
        TreeViewItem* it = Find(w, guest::rd32(lParam + 4));
        if (!it) { result = 0; return true; }
        ApplyTvItem(w, *it, lParam, false);
        Repaint(w);
        result = 1;
        return true;
    }
    case 0x110E: case 0x110F: case 0x1116: result = 0; return true;        // label editing: not supported
    case 0x1110: { // TVM_GETVISIBLECOUNT
        std::vector<Row> rows;
        VisibleRows(w, rows);
        result = MakeLayout(w, rows.size()).visibleRows;
        return true;
    }
    case 0x1111: { // TVM_HITTEST
        if (!lParam || !guest::ptr(lParam) || !guest::ptr((uint64_t)lParam + 15)) { result = 0; return true; }
        uint32_t flags = 0;
        const uint32_t id = HitTest(w, (int32_t)guest::rd32(lParam), (int32_t)guest::rd32(lParam + 4), flags);
        guest::wr32(lParam + 8, flags);
        guest::wr32(lParam + 12, id);
        result = (long)id;
        return true;
    }
    case 0x1113: { // TVM_SORTCHILDREN
        if (lParam && Find(w, lParam)) SortChildren(w, Find(w, lParam)->children, wParam != 0);
        else SortChildren(w, w.treeRoots, wParam != 0);
        Repaint(w);
        result = 1;
        return true;
    }
    case 0x1114: { // TVM_ENSUREVISIBLE
        for (uint32_t p = Find(w, lParam) ? Find(w, lParam)->parent : 0; p;) {
            TreeViewItem* pi = Find(w, p);
            if (!pi) break;
            pi->state |= TVIS_EXPANDED | TVIS_EXPANDEDONCE;
            p = pi->parent;
        }
        ScrollIntoView(w, lParam);
        Repaint(w);
        result = 0;
        return true;
    }
    case 0x111B: { // TVM_SETITEMHEIGHT
        result = w.treeItemHeight;
        w.treeItemHeight = wParam == 0xFFFFFFFFu ? 18 : std::max(1, (int)wParam);
        Repaint(w);
        return true;
    }
    case 0x111C: result = w.treeItemHeight; return true;                   // TVM_GETITEMHEIGHT
    case 0x111D: result = (long)w.treeBkColor; w.treeBkColor = lParam; Repaint(w); return true;    // TVM_SETBKCOLOR
    case 0x111E: result = (long)w.treeTextColor; w.treeTextColor = lParam; Repaint(w); return true; // TVM_SETTEXTCOLOR
    case 0x111F: result = (long)w.treeBkColor; return true;                // TVM_GETBKCOLOR
    case 0x1120: result = (long)w.treeTextColor; return true;              // TVM_GETTEXTCOLOR
    case 0x1127: { // TVM_GETITEMSTATE
        const TreeViewItem* it = Find(w, wParam);
        result = it ? (long)(it->state & lParam) : 0;
        return true;
    }
    case 0x0201: case 0x0203: { // WM_LBUTTONDOWN / DBLCLK
        const int x = (int16_t)(lParam & 0xFFFF), y = (int16_t)(lParam >> 16);
        std::vector<Row> rows;
        VisibleRows(w, rows);
        const Layout L = MakeLayout(w, rows.size());
        if (L.scrollbar && x >= L.clientW - kScrollbarW - 1) { // scrollbar: arrows and track
            const ScrollGeom sg = ScrollbarGeometry(L, rows.size());
            const int maxFirst = std::max(0, (int)rows.size() - L.visibleRows);
            if (y < kScrollbarW) w.treeScrollRow = std::max(0, L.firstRow - 1);
            else if (y >= L.clientH - kScrollbarW) w.treeScrollRow = std::min(maxFirst, L.firstRow + 1);
            else if (y < sg.thumbY) w.treeScrollRow = std::max(0, L.firstRow - L.visibleRows);
            else if (y >= sg.thumbY + sg.thumbH) w.treeScrollRow = std::min(maxFirst, L.firstRow + L.visibleRows);
            Repaint(w);
            result = 0;
            return true;
        }
        uint32_t flags = 0;
        const uint32_t id = HitTest(w, x, y, flags);
        const uint32_t now = SDL_GetTicks();
        const bool dbl = Msg == 0x0203 || (id && id == w.treeLastClickItem && now - w.treeLastClickTick < 450);
        w.treeLastClickTick = dbl ? 0 : now;
        w.treeLastClickItem = dbl ? 0 : id;
        if (id) {
            if (flags & TVHT_ONITEMBUTTON) Expand(w, id, TVE_TOGGLE);
            else if (flags & (TVHT_ONITEMICON | TVHT_ONITEMLABEL | TVHT_ONITEMRIGHT)) {
                Select(w, id, TVC_BYMOUSE);
                if (dbl && (flags & (TVHT_ONITEMICON | TVHT_ONITEMLABEL))) {
                    if (!TvNotify(w, NM_DBLCLK, false, nullptr, nullptr)) Expand(w, id, TVE_TOGGLE);
                }
            }
        }
        result = 0;
        return true;
    }
    case 0x0202: // WM_LBUTTONUP: NM_CLICK once the click completes
        TvNotify(w, NM_CLICK, false, nullptr, nullptr);
        result = 0;
        return true;
    case 0x0205: // WM_RBUTTONUP
        TvNotify(w, NM_RCLICK, false, nullptr, nullptr);
        result = 0;
        return true;
    case 0x0100: { // WM_KEYDOWN
        // NMTVKEYDOWN: NMHDR, WORD wVKey, UINT flags
        if (w.parentHandle) {
            const uint32_t a = NotifyScratch();
            for (uint32_t o = 0; o < 24; o += 4) guest::wr32(a + o, 0);
            guest::wr32(a, w.handle);
            guest::wr32(a + 4, w.controlId);
            guest::wr32(a + 8, TVN_KEYDOWN);
            guest::wr32(a + 12, wParam & 0xFFFF);
            guest::wr32(a + 16, lParam);
            if (SendMessageA((void*)(uintptr_t)w.parentHandle, 0x004E, w.controlId, (int32_t)a)) { result = 0; return true; }
        }
        std::vector<Row> rows;
        VisibleRows(w, rows);
        const int idx = RowIndexOf(rows, w.treeSelected);
        const Layout L = MakeLayout(w, rows.size());
        auto goRow = [&](int r) {
            if (!rows.empty()) Select(w, rows[std::clamp(r, 0, (int)rows.size() - 1)].id, TVC_BYKEYBOARD);
        };
        const TreeViewItem* sel = Find(w, w.treeSelected);
        switch (wParam) {
        case 0x26: goRow(idx < 0 ? 0 : idx - 1); break;                               // VK_UP
        case 0x28: goRow(idx < 0 ? 0 : idx + 1); break;                               // VK_DOWN
        case 0x24: goRow(0); break;                                                   // VK_HOME
        case 0x23: goRow((int)rows.size() - 1); break;                                // VK_END
        case 0x21: goRow(idx - L.visibleRows); break;                                 // VK_PRIOR
        case 0x22: goRow(idx + L.visibleRows); break;                                 // VK_NEXT
        case 0x27:                                                                    // VK_RIGHT
            if (sel && !sel->children.empty()) {
                if (!(sel->state & TVIS_EXPANDED)) Expand(w, sel->id, TVE_EXPAND);
                else Select(w, sel->children.front(), TVC_BYKEYBOARD);
            }
            break;
        case 0x25:                                                                    // VK_LEFT
            if (sel) {
                if ((sel->state & TVIS_EXPANDED) && !sel->children.empty()) Expand(w, sel->id, TVE_COLLAPSE);
                else if (sel->parent) Select(w, sel->parent, TVC_BYKEYBOARD);
            }
            break;
        case 0x6B: if (sel) Expand(w, sel->id, TVE_EXPAND); break;                    // VK_ADD
        case 0x6D: if (sel) Expand(w, sel->id, TVE_COLLAPSE); break;                  // VK_SUBTRACT
        default: break;
        }
        result = 0;
        return true;
    }
    case 0x0087: result = 0x0001 | 0x0004;                                            // WM_GETDLGCODE: DLGC_WANTARROWS | DLGC_WANTCHARS
        return true;
    default:
        return false;
    }
}
} // namespace

// ---- SysListView32 -----------------------------------------------------------
// Items, columns and selection live in the VirtualWindow; Desktop/ListView.h lays
// them out and draws them. Notifications reach the parent as WM_NOTIFY like comctl32.

namespace {
namespace LV = ListViewUI;
using ListViewUI::LVIS_SELECTED;
using ListViewUI::LVIS_FOCUSED;
using ListViewUI::LVS_SINGLESEL;
constexpr uint32_t LVIF_TEXT = 0x1, LVIF_IMAGE = 0x2, LVIF_PARAM = 0x4, LVIF_STATE = 0x8;
constexpr uint32_t LVCF_FMT = 0x1, LVCF_WIDTH = 0x2, LVCF_TEXT = 0x4;
constexpr uint32_t LVNI_FOCUSED = 0x1, LVNI_SELECTED = 0x2, LVNI_ABOVE = 0x100, LVNI_BELOW = 0x200;
constexpr uint32_t LVN_ITEMCHANGING = 0xFFFFFF9Cu, LVN_ITEMCHANGED = 0xFFFFFF9Bu, LVN_INSERTITEM = 0xFFFFFF9Au,
                   LVN_DELETEITEM = 0xFFFFFF99u, LVN_DELETEALLITEMS = 0xFFFFFF98u, LVN_ITEMACTIVATE = 0xFFFFFF8Eu,
                   LVN_KEYDOWN = 0xFFFFFF65u;
constexpr uint32_t LV_NM_CLICK = 0xFFFFFFFEu, LV_NM_DBLCLK = 0xFFFFFFFDu, LV_NM_RCLICK = 0xFFFFFFFBu;
constexpr uint32_t LV_CLR_NONE = 0xFFFFFFFFu;

void LvRepaint(VirtualWindow& w) {
    w.needsRepaint = true;
    if (Desktop* d = GetDesktop()) {
        d->InvalidateWindow(w.handle);
        if (d->IsRemote()) d->ForwardListViewState(w); // a child's controls are drawn by the parent
    }
}

// WM_NOTIFY to the parent with an NMLISTVIEW / NMITEMACTIVATE body.
long LvNotify(VirtualWindow& w, uint32_t code, int item, uint32_t newState = 0, uint32_t oldState = 0,
              uint32_t changed = 0, uint32_t lParam = 0) {
    if (!w.parentHandle) return 0;
    const uint32_t a = NotifyScratch();
    if (!a) return 0;
    for (uint32_t o = 0; o < 48; o += 4) guest::wr32(a + o, 0);
    guest::wr32(a + 0, w.handle);
    guest::wr32(a + 4, w.controlId);
    guest::wr32(a + 8, code);
    guest::wr32(a + 12, (uint32_t)item);
    guest::wr32(a + 20, newState);
    guest::wr32(a + 24, oldState);
    guest::wr32(a + 28, changed);
    guest::wr32(a + 40, lParam);
    return SendMessageA((void*)(uintptr_t)w.parentHandle, 0x004E /* WM_NOTIFY */, w.controlId, (int32_t)a);
}

std::string LvReadText(uint32_t addr, bool wide) {
    if (!addr || addr == 0xFFFFFFFFu) return {};                   // LPSTR_TEXTCALLBACK: not supported
    if (!wide) return guest::read_string((const char*)(uintptr_t)addr);
    const std::wstring ws = guest::read_wstring((const wchar_t*)(uintptr_t)addr);
    std::string s;
    for (wchar_t c : ws) s += (c < 0x80) ? (char)c : '?';
    return s;
}

// Copies text into a guest buffer of `cap` characters; returns characters written.
uint32_t LvWriteText(uint32_t buf, uint32_t cap, const std::string& s, bool wide) {
    if (!buf || !cap) return 0;
    const uint32_t n = std::min<uint32_t>((uint32_t)s.size(), cap - 1);
    if (wide) {
        for (uint32_t i = 0; i < n; i++) guest::wr16(buf + i * 2, (uint8_t)s[i]);
        guest::wr16(buf + n * 2, 0);
    } else {
        guest::write(buf, s.data(), n);
        guest::wr8(buf + n, 0);
    }
    return n;
}

bool LvValid(int idx, const VirtualWindow& w) { return idx >= 0 && idx < (int)w.lvItems.size(); }

void LvScrollIntoView(VirtualWindow& w, int idx) {
    const LV::Layout L = LV::MakeLayout(w);
    if (idx < L.firstRow) w.lvScrollRow = idx;
    else if (idx >= L.firstRow + L.visibleRows) w.lvScrollRow = idx - L.visibleRows + 1;
}

// Changes the state bits in `mask` of one item, with ITEMCHANGING (vetoable) and
// ITEMCHANGED notifications. `notify` is false for an item being inserted.
bool LvSetState(VirtualWindow& w, int idx, uint32_t state, uint32_t mask, bool notify = true) {
    if (!LvValid(idx, w)) return false;
    const uint32_t old = w.lvItems[idx].state;
    const uint32_t next = (old & ~mask) | (state & mask);
    if (next == old) return true;
    const uint32_t lp = w.lvItems[idx].lParam;
    if (notify && LvNotify(w, LVN_ITEMCHANGING, idx, next, old, LVIF_STATE, lp)) return false;
    if (!LvValid(idx, w)) return false;
    // Single selection and the focus are exclusive.
    if ((next & LVIS_SELECTED) && !(old & LVIS_SELECTED) && (w.style & LVS_SINGLESEL))
        for (int j = 0; j < (int)w.lvItems.size(); j++)
            if (j != idx && (w.lvItems[j].state & LVIS_SELECTED)) LvSetState(w, j, 0, LVIS_SELECTED, notify);
    if ((next & LVIS_FOCUSED) && !(old & LVIS_FOCUSED))
        for (int j = 0; j < (int)w.lvItems.size(); j++)
            if (j != idx && (w.lvItems[j].state & LVIS_FOCUSED)) LvSetState(w, j, 0, LVIS_FOCUSED, notify);
    if (!LvValid(idx, w)) return false;
    w.lvItems[idx].state = (w.lvItems[idx].state & ~mask) | (state & mask);
    if (next & LVIS_SELECTED) w.lvSelectionMark = idx;
    LvRepaint(w);
    if (notify) LvNotify(w, LVN_ITEMCHANGED, idx, w.lvItems[idx].state, old, LVIF_STATE, lp);
    return true;
}

// Mouse/keyboard selection: select and focus `idx`, deselect the rest.
void LvSelectOnly(VirtualWindow& w, int idx) {
    for (int j = 0; j < (int)w.lvItems.size(); j++)
        if (j != idx && (w.lvItems[j].state & LVIS_SELECTED)) LvSetState(w, j, 0, LVIS_SELECTED);
    if (LvValid(idx, w)) {
        LvSetState(w, idx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        LvScrollIntoView(w, idx);
        LvRepaint(w);
    }
}

// Applies an LVITEM at `a` to item idx (iSubItem > 0 sets that column's text only).
void LvApplyItem(VirtualWindow& w, int idx, uint32_t a, bool wide, bool inserting) {
    const uint32_t mask = guest::rd32(a);
    const int sub = (int)guest::rd32(a + 8);
    ListViewItem& it = w.lvItems[idx];
    if (sub > 0) {
        if (mask & LVIF_TEXT) {
            if ((int)it.subItems.size() < sub) it.subItems.resize(sub);
            it.subItems[sub - 1] = LvReadText(guest::rd32(a + 20), wide);
        }
        return;
    }
    if (mask & LVIF_TEXT) it.text = LvReadText(guest::rd32(a + 20), wide);
    if (mask & LVIF_IMAGE) it.image = (int)guest::rd32(a + 28);
    if (mask & LVIF_PARAM) it.lParam = guest::rd32(a + 32);
    if ((mask & LVIF_STATE) && inserting) it.state = guest::rd32(a + 12) & guest::rd32(a + 16);
}

// Fills an LVITEM at `a` from item idx per its mask.
void LvFillItem(VirtualWindow& w, int idx, uint32_t a, bool wide) {
    const uint32_t mask = guest::rd32(a);
    const int sub = (int)guest::rd32(a + 8);
    const ListViewItem& it = w.lvItems[idx];
    if (mask & LVIF_TEXT) {
        const std::string& s = sub <= 0 ? it.text : (sub - 1 < (int)it.subItems.size() ? it.subItems[sub - 1] : std::string());
        LvWriteText(guest::rd32(a + 20), guest::rd32(a + 24), s, wide);
    }
    if (sub > 0) return;
    if (mask & LVIF_IMAGE) guest::wr32(a + 28, (uint32_t)it.image);
    if (mask & LVIF_PARAM) guest::wr32(a + 32, it.lParam);
    if (mask & LVIF_STATE) guest::wr32(a + 12, it.state & guest::rd32(a + 16));
}

void LvApplyColumn(ListViewColumn& c, uint32_t a, bool wide) {
    const uint32_t mask = guest::rd32(a);
    if (mask & LVCF_FMT) c.fmt = (int)guest::rd32(a + 4);
    if (mask & LVCF_WIDTH) c.width = std::max(0, (int)guest::rd32(a + 8));
    if (mask & LVCF_TEXT) c.text = LvReadText(guest::rd32(a + 12), wide);
}

int LvNextItem(const VirtualWindow& w, int start, uint32_t flags) {
    const int n = (int)w.lvItems.size();
    const uint32_t need = (flags & LVNI_FOCUSED ? LVIS_FOCUSED : 0) | (flags & LVNI_SELECTED ? LVIS_SELECTED : 0);
    const int dir = (flags & LVNI_ABOVE) ? -1 : 1;
    if (flags & (LVNI_ABOVE | LVNI_BELOW)) {
        const int i = start + dir;
        return (i >= 0 && i < n && (w.lvItems[i].state & need) == need) ? i : -1;
    }
    for (int i = std::max(0, start + 1); i < n; i++)
        if ((w.lvItems[i].state & need) == need) return i;
    return -1;
}

bool HandleListView(VirtualWindow& w, uint32_t Msg, uint32_t wParam, uint32_t lParam, long& result) {
    auto ptrOk = [&](uint32_t a, uint32_t size) { return a && guest::ptr(a) && guest::ptr((uint64_t)a + size - 1); };
    const int n = (int)w.lvItems.size();
    switch (Msg) {
    case 0x1000: result = (long)w.lvBkColor; return true;                                   // LVM_GETBKCOLOR
    case 0x1001: w.lvBkColor = lParam; LvRepaint(w); result = 1; return true;               // LVM_SETBKCOLOR
    case 0x1002:                                                                             // LVM_GETIMAGELIST
        result = (long)(wParam == 0 ? w.lvImageNormal : wParam == 1 ? w.lvImageSmall : w.lvImageState);
        return true;
    case 0x1003: {                                                                           // LVM_SETIMAGELIST
        uint32_t& slot = wParam == 0 ? w.lvImageNormal : wParam == 1 ? w.lvImageSmall : w.lvImageState;
        result = (long)slot;
        slot = lParam;
        LvRepaint(w);
        return true;
    }
    case 0x1004: result = n; return true;                                                    // LVM_GETITEMCOUNT
    case 0x1005: case 0x104B: {                                                              // LVM_GETITEMA/W
        if (!ptrOk(lParam, 40)) { result = 0; return true; }
        const int idx = (int)guest::rd32(lParam + 4);
        if (!LvValid(idx, w)) { result = 0; return true; }
        LvFillItem(w, idx, lParam, Msg == 0x104B);
        result = 1;
        return true;
    }
    case 0x1006: case 0x104C: {                                                              // LVM_SETITEMA/W
        if (!ptrOk(lParam, 40)) { result = 0; return true; }
        const int idx = (int)guest::rd32(lParam + 4);
        if (!LvValid(idx, w)) { result = 0; return true; }
        LvApplyItem(w, idx, lParam, Msg == 0x104C, false);
        if ((guest::rd32(lParam) & LVIF_STATE) && (int)guest::rd32(lParam + 8) == 0)
            LvSetState(w, idx, guest::rd32(lParam + 12), guest::rd32(lParam + 16));
        LvRepaint(w);
        result = 1;
        return true;
    }
    case 0x1007: case 0x104D: {                                                              // LVM_INSERTITEMA/W
        if (!ptrOk(lParam, 40) || (int)guest::rd32(lParam + 8) != 0) { result = -1; return true; }
        int idx = std::clamp((int)guest::rd32(lParam + 4), 0, n);
        w.lvItems.insert(w.lvItems.begin() + idx, ListViewItem{});
        LvApplyItem(w, idx, lParam, Msg == 0x104D, true);
        // Indexes at or after the insertion point move down.
        if (w.lvSelectionMark >= idx) w.lvSelectionMark++;
        const uint32_t state = w.lvItems[idx].state;
        if (state & LVIS_SELECTED) {
            w.lvSelectionMark = idx;
            if (w.style & LVS_SINGLESEL)
                for (int j = 0; j < (int)w.lvItems.size(); j++)
                    if (j != idx) w.lvItems[j].state &= ~LVIS_SELECTED;
        }
        if (state & LVIS_FOCUSED)
            for (int j = 0; j < (int)w.lvItems.size(); j++)
                if (j != idx) w.lvItems[j].state &= ~LVIS_FOCUSED;
        LvRepaint(w);
        const uint32_t lp = w.lvItems[idx].lParam;
        LvNotify(w, LVN_INSERTITEM, idx, 0, 0, 0, lp);
        if (state) LvNotify(w, LVN_ITEMCHANGED, idx, state, 0, LVIF_STATE, lp);
        result = idx;
        return true;
    }
    case 0x1008: {                                                                           // LVM_DELETEITEM
        const int idx = (int)wParam;
        if (!LvValid(idx, w)) { result = 0; return true; }
        LvNotify(w, LVN_DELETEITEM, idx, 0, 0, 0, w.lvItems[idx].lParam);
        if (!LvValid(idx, w)) { result = 0; return true; }
        w.lvItems.erase(w.lvItems.begin() + idx);
        if (w.lvSelectionMark == idx) w.lvSelectionMark = -1;
        else if (w.lvSelectionMark > idx) w.lvSelectionMark--;
        LvRepaint(w);
        result = 1;
        return true;
    }
    case 0x1009: {                                                                           // LVM_DELETEALLITEMS
        // A nonzero LVN_DELETEALLITEMS reply suppresses the per-item notifications.
        if (!LvNotify(w, LVN_DELETEALLITEMS, -1))
            for (int i = 0; i < (int)w.lvItems.size(); i++) LvNotify(w, LVN_DELETEITEM, i, 0, 0, 0, w.lvItems[i].lParam);
        w.lvItems.clear();
        w.lvScrollRow = 0;
        w.lvSelectionMark = -1;
        LvRepaint(w);
        result = 1;
        return true;
    }
    case 0x100C: result = LvNextItem(w, (int)wParam, lParam); return true;                  // LVM_GETNEXTITEM
    case 0x100E: {                                                                           // LVM_GETITEMRECT
        if (!ptrOk(lParam, 16)) { result = 0; return true; }
        SDL_Rect r{};
        if (!LV::ItemRect(w, (int)wParam, r)) { result = 0; return true; }
        guest::wr32(lParam, (uint32_t)r.x);
        guest::wr32(lParam + 4, (uint32_t)r.y);
        guest::wr32(lParam + 8, (uint32_t)(r.x + r.w));
        guest::wr32(lParam + 12, (uint32_t)(r.y + r.h));
        result = 1;
        return true;
    }
    case 0x1012: {                                                                           // LVM_HITTEST
        if (!ptrOk(lParam, 16)) { result = -1; return true; }
        const int idx = LV::HitTest(w, (int32_t)guest::rd32(lParam), (int32_t)guest::rd32(lParam + 4));
        guest::wr32(lParam + 8, idx >= 0 ? 0x000E /* LVHT_ONITEM */ : 0x0001 /* LVHT_NOWHERE */);
        guest::wr32(lParam + 12, (uint32_t)idx);
        result = idx;
        return true;
    }
    case 0x1013:                                                                             // LVM_ENSUREVISIBLE
        if (LvValid((int)wParam, w)) { LvScrollIntoView(w, (int)wParam); LvRepaint(w); }
        result = 1;
        return true;
    case 0x1014: {                                                                           // LVM_SCROLL (dy in pixels)
        const LV::Layout L = LV::MakeLayout(w);
        const int maxFirst = std::max(0, n - L.visibleRows);
        w.lvScrollRow = std::clamp(L.firstRow + (int32_t)lParam / std::max(1, L.rowH), 0, maxFirst);
        LvRepaint(w);
        result = 1;
        return true;
    }
    case 0x1015: case 0x1016: case 0x102A: LvRepaint(w); result = 1; return true;           // REDRAWITEMS, ARRANGE, UPDATE
    case 0x1019: case 0x105F: {                                                              // LVM_GETCOLUMNA/W
        if (!ptrOk(lParam, 24) || wParam >= w.lvColumns.size()) { result = 0; return true; }
        const ListViewColumn& c = w.lvColumns[wParam];
        const uint32_t mask = guest::rd32(lParam);
        if (mask & LVCF_FMT) guest::wr32(lParam + 4, (uint32_t)c.fmt);
        if (mask & LVCF_WIDTH) guest::wr32(lParam + 8, (uint32_t)c.width);
        if (mask & LVCF_TEXT) LvWriteText(guest::rd32(lParam + 12), guest::rd32(lParam + 16), c.text, Msg == 0x105F);
        result = 1;
        return true;
    }
    case 0x101A: case 0x1060:                                                                // LVM_SETCOLUMNA/W
        if (!ptrOk(lParam, 24) || wParam >= w.lvColumns.size()) { result = 0; return true; }
        LvApplyColumn(w.lvColumns[wParam], lParam, Msg == 0x1060);
        LvRepaint(w);
        result = 1;
        return true;
    case 0x101B: case 0x1061: {                                                              // LVM_INSERTCOLUMNA/W
        if (!ptrOk(lParam, 24)) { result = -1; return true; }
        const int idx = std::clamp((int)wParam, 0, (int)w.lvColumns.size());
        ListViewColumn c;
        LvApplyColumn(c, lParam, Msg == 0x1061);
        w.lvColumns.insert(w.lvColumns.begin() + idx, c);
        LvRepaint(w);
        result = idx;
        return true;
    }
    case 0x101C:                                                                             // LVM_DELETECOLUMN
        if (wParam >= w.lvColumns.size()) { result = 0; return true; }
        w.lvColumns.erase(w.lvColumns.begin() + wParam);
        LvRepaint(w);
        result = 1;
        return true;
    case 0x101D: result = wParam < w.lvColumns.size() ? w.lvColumns[wParam].width : 0; return true; // LVM_GETCOLUMNWIDTH
    case 0x101E: {                                                                           // LVM_SETCOLUMNWIDTH
        int width = (int16_t)(lParam & 0xFFFF);
        if (width < 0) width = std::max(40, LV::MakeLayout(w).clientW - 4);                     // LVSCW_AUTOSIZE*: fill
        if (w.lvColumns.empty() && wParam == 0) w.lvColumns.push_back({});
        if (wParam >= w.lvColumns.size()) { result = 0; return true; }
        w.lvColumns[wParam].width = width;
        LvRepaint(w);
        result = 1;
        return true;
    }
    case 0x1023: result = (long)w.lvTextColor; return true;                                  // LVM_GETTEXTCOLOR
    case 0x1024: w.lvTextColor = lParam; LvRepaint(w); result = 1; return true;             // LVM_SETTEXTCOLOR
    case 0x1025: result = (long)LV_CLR_NONE; return true;                                    // LVM_GETTEXTBKCOLOR
    case 0x1026: result = 1; return true;                                                    // LVM_SETTEXTBKCOLOR: bk colour used
    case 0x1027: result = LV::MakeLayout(w).firstRow; return true;                              // LVM_GETTOPINDEX
    case 0x1028: result = LV::MakeLayout(w).visibleRows; return true;                           // LVM_GETCOUNTPERPAGE
    case 0x102B: {                                                                           // LVM_SETITEMSTATE
        if (!ptrOk(lParam, 20)) { result = 0; return true; }
        const uint32_t st = guest::rd32(lParam + 12), sm = guest::rd32(lParam + 16);
        if ((int32_t)wParam == -1) for (int i = 0; i < n; i++) LvSetState(w, i, st, sm);
        else if (!LvSetState(w, (int)wParam, st, sm)) { result = 0; return true; }
        result = 1;
        return true;
    }
    case 0x102C: result = LvValid((int)wParam, w) ? (long)(w.lvItems[wParam].state & lParam) : 0; return true; // LVM_GETITEMSTATE
    case 0x102D: case 0x1073: {                                                              // LVM_GETITEMTEXTA/W
        if (!ptrOk(lParam, 28) || !LvValid((int)wParam, w)) { result = 0; return true; }
        const int sub = (int)guest::rd32(lParam + 8);
        const ListViewItem& it = w.lvItems[wParam];
        const std::string& s = sub <= 0 ? it.text : (sub - 1 < (int)it.subItems.size() ? it.subItems[sub - 1] : std::string());
        result = (long)LvWriteText(guest::rd32(lParam + 20), guest::rd32(lParam + 24), s, Msg == 0x1073);
        return true;
    }
    case 0x102E: case 0x1074: {                                                              // LVM_SETITEMTEXTA/W
        if (!ptrOk(lParam, 28) || !LvValid((int)wParam, w)) { result = 0; return true; }
        const int sub = (int)guest::rd32(lParam + 8);
        const std::string s = LvReadText(guest::rd32(lParam + 20), Msg == 0x1074);
        ListViewItem& it = w.lvItems[wParam];
        if (sub <= 0) it.text = s;
        else { if ((int)it.subItems.size() < sub) it.subItems.resize(sub); it.subItems[sub - 1] = s; }
        LvRepaint(w);
        result = 1;
        return true;
    }
    case 0x102F: result = 1; return true;                                                    // LVM_SETITEMCOUNT: preallocation hint
    case 0x1032: {                                                                           // LVM_GETSELECTEDCOUNT
        long c = 0;
        for (const auto& it : w.lvItems) if (it.state & LVIS_SELECTED) c++;
        result = c;
        return true;
    }
    case 0x1036: {                                                                           // LVM_SETEXTENDEDLISTVIEWSTYLE
        const uint32_t mask = wParam ? wParam : 0xFFFFFFFFu;
        result = (long)w.lvExStyle;
        w.lvExStyle = (w.lvExStyle & ~mask) | (lParam & mask);
        LvRepaint(w);
        return true;
    }
    case 0x1037: result = (long)w.lvExStyle; return true;                                    // LVM_GETEXTENDEDLISTVIEWSTYLE
    case 0x1042: result = w.lvSelectionMark; return true;                                    // LVM_GETSELECTIONMARK
    case 0x1043: result = w.lvSelectionMark; w.lvSelectionMark = (int)lParam; return true;  // LVM_SETSELECTIONMARK
    case 0x0201: case 0x0203: {                                                              // WM_LBUTTONDOWN / DBLCLK
        const int x = (int16_t)(lParam & 0xFFFF), y = (int16_t)(lParam >> 16);
        const LV::Layout L = LV::MakeLayout(w);
        if (L.scrollbar && x >= L.clientW - LV::kScrollbarW - 1) {
            const int maxFirst = std::max(0, n - L.visibleRows);
            if (y < LV::kScrollbarW) w.lvScrollRow = std::max(0, L.firstRow - 1);
            else if (y >= L.clientH - LV::kScrollbarW) w.lvScrollRow = std::min(maxFirst, L.firstRow + 1);
            else if (y < L.clientH / 2) w.lvScrollRow = std::max(0, L.firstRow - L.visibleRows);
            else w.lvScrollRow = std::min(maxFirst, L.firstRow + L.visibleRows);
            LvRepaint(w);
            result = 0;
            return true;
        }
        const int idx = LV::HitTest(w, x, y);
        const uint32_t now = SDL_GetTicks();
        const bool dbl = idx >= 0 && (Msg == 0x0203 || (idx == w.lvLastClickItem && now - w.lvLastClickTick < 450));
        w.lvLastClickTick = dbl ? 0 : now;
        w.lvLastClickItem = dbl ? -1 : idx;
        if (idx >= 0) LvSelectOnly(w, idx);
        else for (int j = 0; j < n; j++) if (w.lvItems[j].state & LVIS_SELECTED) LvSetState(w, j, 0, LVIS_SELECTED);
        if (dbl) {
            LvNotify(w, LV_NM_DBLCLK, idx, 0, 0, 0, 0);
            if (LvValid(idx, w)) LvNotify(w, LVN_ITEMACTIVATE, idx, w.lvItems[idx].state, 0, 0, 0);
        }
        result = 0;
        return true;
    }
    case 0x0202:                                                                             // WM_LBUTTONUP: NM_CLICK
        LvNotify(w, LV_NM_CLICK, LV::HitTest(w, (int16_t)(lParam & 0xFFFF), (int16_t)(lParam >> 16)));
        result = 0;
        return true;
    case 0x0205:                                                                             // WM_RBUTTONUP
        LvNotify(w, LV_NM_RCLICK, LV::HitTest(w, (int16_t)(lParam & 0xFFFF), (int16_t)(lParam >> 16)));
        result = 0;
        return true;
    case 0x0100: {                                                                           // WM_KEYDOWN
        // NMLVKEYDOWN: NMHDR, WORD wVKey, UINT flags
        if (w.parentHandle) {
            const uint32_t a = NotifyScratch();
            for (uint32_t o = 0; o < 24; o += 4) guest::wr32(a + o, 0);
            guest::wr32(a, w.handle);
            guest::wr32(a + 4, w.controlId);
            guest::wr32(a + 8, LVN_KEYDOWN);
            guest::wr32(a + 12, wParam & 0xFFFF);
            guest::wr32(a + 16, lParam);
            SendMessageA((void*)(uintptr_t)w.parentHandle, 0x004E, w.controlId, (int32_t)a);
        }
        if (!n) { result = 0; return true; }
        const int cur = LvNextItem(w, -1, LVNI_FOCUSED);
        const int page = LV::MakeLayout(w).visibleRows;
        int to = 0;
        bool move = true;
        switch (wParam) {
        case 0x26: to = cur < 0 ? 0 : cur - 1; break;    // VK_UP
        case 0x28: to = cur < 0 ? 0 : cur + 1; break;    // VK_DOWN
        case 0x24: to = 0; break;                        // VK_HOME
        case 0x23: to = n - 1; break;                    // VK_END
        case 0x21: to = cur - page; break;               // VK_PRIOR
        case 0x22: to = cur + page; break;               // VK_NEXT
        case 0x0D:                                       // VK_RETURN
            move = false;
            if (cur >= 0) LvNotify(w, LVN_ITEMACTIVATE, cur, w.lvItems[cur].state, 0, 0, 0);
            break;
        default: move = false; break;
        }
        if (move) LvSelectOnly(w, std::clamp(to, 0, n - 1));
        result = 0;
        return true;
    }
    case 0x0087: result = 0x0001 | 0x0004; return true;                                      // WM_GETDLGCODE: arrows, chars
    default:
        return false;
    }
}
} // namespace

namespace {
constexpr uint32_t UDS_SETBUDDYINT = 0x0002;
constexpr uint32_t UDS_AUTOBUDDY = 0x0010;
constexpr uint32_t UDS_NOTHOUSANDS = 0x0080;

// UDS_AUTOBUDDY: the buddy is the sibling created just before the up-down.
uint32_t UpDownBuddy(VirtualWindow& w) {
    if (!w.updownBuddyResolved) {
        w.updownBuddyResolved = true;
        Desktop* desktop = GetDesktop();
        VirtualWindow* parent = (desktop && w.parentHandle) ? desktop->GetWindow(w.parentHandle) : nullptr;
        if ((w.style & UDS_AUTOBUDDY) && parent) {
            auto it = std::find(parent->children.begin(), parent->children.end(), w.handle);
            if (it != parent->children.end() && it != parent->children.begin()) w.updownBuddy = *(it - 1);
        }
    }
    return w.updownBuddy;
}

int32_t UpDownClamp(const VirtualWindow& w, int32_t pos) {
    return std::clamp(pos, std::min(w.updownMin, w.updownMax), std::max(w.updownMin, w.updownMax));
}

// UDS_SETBUDDYINT: the position is shown as the buddy's text.
void UpDownUpdateBuddy(VirtualWindow& w) {
    const uint32_t buddy = UpDownBuddy(w);
    if (!(w.style & UDS_SETBUDDYINT) || !buddy) return;
    std::string text = std::to_string(std::abs((int64_t)w.updownPos));
    if (!(w.style & UDS_NOTHOUSANDS))
        for (int i = (int)text.size() - 3; i > 0; i -= 3) text.insert((size_t)i, ",");
    if (w.updownPos < 0) text.insert(0, "-");
    GetDesktop()->SetWindowTitle(buddy, text);
}

// UDM_GETPOS re-reads the buddy's text, as the user may have typed into it. Returns
// false when the text is not a number.
bool UpDownReadBuddy(VirtualWindow& w) {
    const uint32_t buddy = UpDownBuddy(w);
    if (!(w.style & UDS_SETBUDDYINT) || !buddy) return true;
    VirtualWindow* b = GetDesktop()->GetWindow(buddy);
    if (!b) return true;
    std::string digits;
    for (char c : b->title) if (c != ',') digits += c;
    char* end = nullptr;
    const long v = std::strtol(digits.c_str(), &end, 10);
    if (digits.empty() || *end != '\0') return false;
    w.updownPos = UpDownClamp(w, (int32_t)v);
    return true;
}

bool HandleUpDown(VirtualWindow& w, uint32_t Msg, uint32_t wParam, uint32_t lParam, long& result) {
    switch (Msg) {
    case 0x0465: // UDM_SETRANGE: LOWORD max, HIWORD min
        w.updownMax = (int16_t)(lParam & 0xFFFF);
        w.updownMin = (int16_t)(lParam >> 16);
        result = 0;
        return true;
    case 0x046F: // UDM_SETRANGE32
        w.updownMin = (int32_t)wParam;
        w.updownMax = (int32_t)lParam;
        result = 0;
        return true;
    case 0x0466: // UDM_GETRANGE
        result = (long)(((uint32_t)(uint16_t)w.updownMin << 16) | (uint16_t)w.updownMax);
        return true;
    case 0x0470: // UDM_GETRANGE32
        if (wParam) guest::wr32(wParam, (uint32_t)w.updownMin);
        if (lParam) guest::wr32(lParam, (uint32_t)w.updownMax);
        result = 0;
        return true;
    case 0x0467:   // UDM_SETPOS
    case 0x0471: { // UDM_SETPOS32
        const int32_t old = w.updownPos;
        w.updownPos = UpDownClamp(w, Msg == 0x0467 ? (int16_t)(lParam & 0xFFFF) : (int32_t)lParam);
        UpDownUpdateBuddy(w);
        result = Msg == 0x0467 ? (long)(uint16_t)old : (long)old;
        return true;
    }
    case 0x0468: { // UDM_GETPOS: HIWORD non-zero on error
        const bool ok = UpDownReadBuddy(w);
        result = (long)(((ok ? 0u : 1u) << 16) | (uint16_t)w.updownPos);
        return true;
    }
    case 0x0472: { // UDM_GETPOS32: lParam -> BOOL error flag
        const bool ok = UpDownReadBuddy(w);
        if (lParam) guest::wr32(lParam, ok ? 0 : 1);
        result = (long)w.updownPos;
        return true;
    }
    case 0x0469: // UDM_SETBUDDY
        result = (long)UpDownBuddy(w);
        w.updownBuddy = wParam;
        w.updownBuddyResolved = true;
        return true;
    case 0x046A: // UDM_GETBUDDY
        result = (long)UpDownBuddy(w);
        return true;
    default:
        return false;
    }
}
} // namespace

// Built-in control behavior reached through DefWindowProc, e.g. a subclass
// forwarding to the kControlWndProcSentinel it saved.
// The Button class's own handling of its state and focus messages. A button
// repaints itself on each change, which asks the parent for its colours first:
// WM_CTLCOLORBTN for push-like buttons, WM_CTLCOLORSTATIC for check boxes,
// radio buttons and group boxes. Changes are reported as EVENT_OBJECT_STATECHANGE.
static bool IsButtonClassWindow(const VirtualWindow* win) {
    return win && (LowerCopy(win->className) == "button" || win->className == "atom:32768");
}

static bool IsPushLikeButtonType(uint32_t type) {
    return type == 0x0 || type == 0x1 || type == 0x8 || type == 0xB; // PUSH, DEFPUSH, USER, OWNERDRAW
}

static void ButtonQueryParentColor(uint32_t hwnd, const VirtualWindow* win, void* suppliedDC = nullptr) {
    if (!win) return;
    // A top-level button asks its own procedure for control colours.
    const uint32_t parent = win->parentHandle ? win->parentHandle : hwnd;
    const uint32_t msg = IsPushLikeButtonType(win->style & 0xF) ? 0x0135u /* WM_CTLCOLORBTN */
                                                                 : 0x0138u /* WM_CTLCOLORSTATIC */;
    void* hdc = suppliedDC ? suppliedDC : GetDC((HWND)(uintptr_t)hwnd);
    // Button painting deliberately leaves its font selected in a supplied DC.
    // Select it before the colour callback, which may replace that font.
    if (win->fontHandle) Gdi32::SelectObject(hdc, (void*)(uintptr_t)win->fontHandle);
    SendMessageA((void*)(uintptr_t)parent, msg, (uint32_t)(uintptr_t)hdc, (int32_t)hwnd);
    if (hdc && !suppliedDC) ReleaseDC((HWND)(uintptr_t)hwnd, hdc);
}

static void ButtonNotifyParent(uint32_t hwnd, const VirtualWindow* win, uint32_t code) {
    if (!win || !win->parentHandle) return;
    SendMessageA((void*)(uintptr_t)win->parentHandle, 0x0111 /* WM_COMMAND */,
                              (code << 16) | (win->controlId & 0xFFFF), (int32_t)hwnd);
}

bool HandleButtonMessage(uint32_t hwnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, long& result) {
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!IsButtonClassWindow(win)) return false;
    const uint32_t type = win->style & 0xF;
    if (Msg == 0x0318 /* WM_PRINTCLIENT */ || (Msg == 0x000F /* WM_PAINT */ && wParam)) {
        ButtonQueryParentColor(hwnd, win, (void*)(uintptr_t)wParam);
        result = 0;
        return true;
    }
    switch (Msg) {
    case 0x0087: // WM_GETDLGCODE
        switch (type) {
        case 0x8: case 0x0: result = 0x2020; break; // DLGC_BUTTON | DLGC_UNDEFPUSHBUTTON
        case 0x1: result = 0x2010; break;           // DLGC_BUTTON | DLGC_DEFPUSHBUTTON
        case 0x4: case 0x9: result = 0x2040; break; // DLGC_BUTTON | DLGC_RADIOBUTTON
        case 0x7: result = 0x0100; break;           // DLGC_STATIC
        default: result = 0x2000; break;            // DLGC_BUTTON
        }
        return true;
    case 0x00F5: // BM_CLICK
        SendMessageA((HWND)(uintptr_t)hwnd, 0x0201 /* WM_LBUTTONDOWN */, 0, 0);
        SendMessageA((HWND)(uintptr_t)hwnd, 0x0202 /* WM_LBUTTONUP */, 0, 0);
        result = 0;
        return true;
    case 0x00F0: // BM_GETCHECK
        result = IsPushLikeButtonType(type) || type == 0x7 ? 0 : win->checkState;
        return true;
    case 0x00F2: { // BM_GETSTATE: BST_CHECKED/INDETERMINATE, BST_PUSHED, BST_FOCUS
        long state = IsPushLikeButtonType(type) || type == 0x7 ? 0 : (win->checkState & 0x3);
        if (win->buttonPressed) state |= 0x4;
        if (GetFocusedWindow() == hwnd) state |= 0x8;
        result = state;
        return true;
    }
    case 0x00F1: // BM_SETCHECK: push buttons, user buttons and group boxes ignore it
        result = 0;
        if (IsPushLikeButtonType(type) || type == 0x7) return true;
        if (type == 0x4 /* BS_RADIOBUTTON */ || type == 0x9 /* BS_AUTORADIOBUTTON */) {
            if ((wParam & 0x3) == 1) win->style |= 0x00010000u; // WS_TABSTOP
            else win->style &= ~0x00010000u;
        }
        if (win->checkState == (int)(wParam & 0x3)) return true; // no change, no repaint
        win->checkState = (int)(wParam & 0x3);
        // The button repaints itself through GetDC, with no WM_PAINT queued.
        desktop->RequestRepaint();
        ButtonQueryParentColor(hwnd, desktop->GetWindow(hwnd));
        NotifyWinEvent(0x800A /* EVENT_OBJECT_STATECHANGE */, (HWND)(uintptr_t)hwnd, -4 /* OBJID_CLIENT */, 0);
        return true;
    case 0x00F6: // BM_GETIMAGE
        if (wParam == 0 /* IMAGE_BITMAP */ && (win->style & 0x0080 /* BS_BITMAP */))
            result = (long)win->buttonBitmap;
        else if (wParam == 1 /* IMAGE_ICON */ && (win->style & 0x0040 /* BS_ICON */))
            result = (long)win->buttonIcon;
        else
            result = 0;
        return true;
    case 0x00F7: // BM_SETIMAGE
        if (wParam == 0 /* IMAGE_BITMAP */ && (win->style & 0x0080 /* BS_BITMAP */)) {
            result = (long)win->buttonBitmap;
            win->buttonBitmap = lParam;
            desktop->RequestRepaint();
        } else if (wParam == 1 /* IMAGE_ICON */ && (win->style & 0x0040 /* BS_ICON */)) {
            result = (long)win->buttonIcon;
            win->buttonIcon = lParam;
            desktop->RequestRepaint();
        } else {
            result = 0;
        }
        return true;
    case 0x00F3: { // BM_SETSTATE
        result = 0;
        const bool pushed = wParam != 0;
        win->buttonPressed = pushed;
        desktop->RequestRepaint();
        ButtonQueryParentColor(hwnd, win);
        win = desktop->GetWindow(hwnd);
        if (win && type == 0x8 /* BS_USERBUTTON */)
            ButtonNotifyParent(hwnd, win, pushed ? 2u /* BN_HILITE */ : 3u /* BN_UNHILITE */);
        NotifyWinEvent(0x800A /* EVENT_OBJECT_STATECHANGE */, (HWND)(uintptr_t)hwnd, -4 /* OBJID_CLIENT */, 0);
        return true;
    }
    case 0x0007: // WM_SETFOCUS
        result = 0;
        ButtonQueryParentColor(hwnd, win);
        win = desktop->GetWindow(hwnd);
        if (!win || !win->parentHandle) return true;
        if (win->style & 0x4000 /* BS_NOTIFY */) ButtonNotifyParent(hwnd, win, 6u /* BN_SETFOCUS */);
        win = desktop->GetWindow(hwnd);
        if (win && (type == 0x4 /* BS_RADIOBUTTON */ || type == 0x9 /* BS_AUTORADIOBUTTON */) && win->checkState == 0)
            ButtonNotifyParent(hwnd, win, 0u /* BN_CLICKED */);
        return true;
    case 0x0008: // WM_KILLFOCUS
        result = 0;
        ButtonQueryParentColor(hwnd, win);
        win = desktop->GetWindow(hwnd);
        if (win && (win->style & 0x4000 /* BS_NOTIFY */)) ButtonNotifyParent(hwnd, win, 7u /* BN_KILLFOCUS */);
        desktop->InvalidateWindow(hwnd);
        return true;
    case 0x0201: // WM_LBUTTONDOWN
        result = 0;
        SetCapture((HWND)(uintptr_t)hwnd);
        if (win->enabled) {
            SetFocusFromGuest((HWND)(uintptr_t)hwnd);
        }
        SendMessageA((HWND)(uintptr_t)hwnd, 0x00F3 /* BM_SETSTATE */, 1, 0);
        return true;
    case 0x0202: { // WM_LBUTTONUP
        result = 0;
        if (GetCaptureWindow() == hwnd) {
            SendMessageA((HWND)(uintptr_t)hwnd, 0x00F3 /* BM_SETSTATE */, 0, 0);
            win = desktop->GetWindow(hwnd);
            if (win) {
                if (type == 0x3 /* BS_AUTOCHECKBOX */) {
                    SendMessageA((HWND)(uintptr_t)hwnd, 0x00F1 /* BM_SETCHECK */, win->checkState ? 0 : 1, 0);
                } else if (type == 0x6 /* BS_AUTO3STATE */) {
                    SendMessageA((HWND)(uintptr_t)hwnd, 0x00F1 /* BM_SETCHECK */, (win->checkState + 1) % 3, 0);
                } else if (type == 0x9 /* BS_AUTORADIOBUTTON */) {
                    void* parent = (void*)(uintptr_t)win->parentHandle;
                    uint32_t sibling = hwnd;
                    for (int guard = 0; sibling && guard < 256; ++guard) {
                        const long dlgCode = SendMessageA((HWND)(uintptr_t)sibling, 0x0087 /* WM_GETDLGCODE */, 0, 0);
                        if ((dlgCode & 0x2040) == 0x2040) {
                            SendMessageA((HWND)(uintptr_t)sibling, 0x00F1 /* BM_SETCHECK */,
                                                      sibling == hwnd ? 1 : 0, 0);
                        }
                        if (!parent) break;
                        sibling = (uint32_t)(uintptr_t)GetNextDlgGroupItem(parent, (void*)(uintptr_t)sibling, 0);
                        if (sibling == hwnd) break;
                    }
                }
            }
            ReleaseCapture();
            win = desktop->GetWindow(hwnd);
            if (win && win->parentHandle != 0 && type != 0x7 /* BS_GROUPBOX */) {
                ButtonNotifyParent(hwnd, win, 0u /* BN_CLICKED */);
            }
        }
        return true;
    }
    default:
        return false;
    }
}


static bool HandleControlDefault(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, long& result) {
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (Msg == 0x00B0 || Msg == 0x00B1 || Msg == 0x00B7 || Msg == 0x00C5) { // EM_GETSEL / EM_SETSEL / EM_SCROLLCARET / EM_LIMITTEXT
        result = EditWndProc(hwnd, Msg, wParam, lParam);
        return true;
    }
    if (win && (LowerCopy(win->className) == "listbox" || LowerCopy(win->className) == "atom:32771") &&
        IsSystemControlWindow(hwnd)) {
        if (Msg == 0x0007 /* WM_SETFOCUS */ || Msg == 0x0008 /* WM_KILLFOCUS */) {
            ListBoxFocusChanged(hwnd, Msg == 0x0007);
            return false; // the rest of DefWindowProc still runs
        }
        if (Msg == 0x0014 /* WM_ERASEBKGND */ && (win->style & 0x0030u /* LBS_OWNERDRAW* */) && win->parentHandle) {
            // An owner-drawn list erases with the brush its parent picks.
            SendMessageA((void*)(uintptr_t)win->parentHandle, 0x0134 /* WM_CTLCOLORLISTBOX */,
                                      wParam, (int32_t)hwnd);
            return false; // the class brush still fills it
        }
        int lbResult = 0;
        if (HandleListBoxMessageA(hwnd, Msg, wParam, lParam, lbResult) ||
            HandleListComboMouseA(hwnd, Msg, wParam, lParam, lbResult)) {
            result = lbResult;
            return true;
        }
    }
    if (win && (LowerCopy(win->className) == "combobox" || LowerCopy(win->className) == "atom:32773") &&
        IsSystemControlWindow(hwnd)) {
        int cbResult = 0;
        if (HandleComboBoxMessageA(hwnd, Msg, wParam, lParam, cbResult) ||
            HandleListComboMouseA(hwnd, Msg, wParam, lParam, cbResult)) {
            result = cbResult;
            return true;
        }
    }
    if (Msg == 0x0087 /* WM_GETDLGCODE */ && win &&
        (LowerCopy(win->className) == "combobox" || LowerCopy(win->className) == "atom:32773")) {
        result = 0x0080 | 0x0001; // DLGC_WANTCHARS | DLGC_WANTARROWS
        return true;
    }
    if (Msg == 0x0087 /* WM_GETDLGCODE */ && win &&
        (LowerCopy(win->className) == "edit" || LowerCopy(win->className) == "atom:32769")) {
        result = 0x0080 | 0x0008 | 0x0001; // DLGC_WANTCHARS | DLGC_HASSETSEL | DLGC_WANTARROWS
        if (win->style & 0x0004 /* ES_MULTILINE */) result |= 0x0004; // DLGC_WANTALLKEYS
        if (lParam && (win->style & 0x0004 /* ES_MULTILINE */)) win->editDialogMode = true;
        return true;
    }
    if (Msg == 0x0100 /* WM_KEYDOWN */ && win && win->editDialogMode &&
        (LowerCopy(win->className) == "edit" || LowerCopy(win->className) == "atom:32769")) {
        const uint32_t parent = win->parentHandle;
        if (wParam == 0x1B /* VK_ESCAPE */) {
            if (parent) PostMessageA((void*)(uintptr_t)parent, 0x0010 /* WM_CLOSE */, 0, 0);
        } else if (wParam == 0x09 /* VK_TAB */) {
            const bool back = (GetKeyState(0x10 /* VK_SHIFT */) & 0x8000) != 0;
            if (parent) SendMessageA((void*)(uintptr_t)parent, 0x0028 /* WM_NEXTDLGCTL */, back, 0);
        } else if (wParam == 0x0D /* VK_RETURN */ && !(win->style & 0x1000 /* ES_WANTRETURN */)) {
            if (parent) {
                const uint32_t def = (uint32_t)SendMessageA((void*)(uintptr_t)parent, 0x0400 /* DM_GETDEFID */, 0, 0);
                const uint32_t id = (def >> 16) == 0x534B /* DC_HASDEFID */ ? def & 0xFFFF : 1 /* IDOK */;
                void* button = GetDlgItem((void*)(uintptr_t)parent, id);
                if (button && IsWindowEnabled(button)) {
                    SendMessageA((void*)(uintptr_t)parent, 0x0028 /* WM_NEXTDLGCTL */, (uint32_t)(uintptr_t)button, 1);
                    PostMessageA((void*)(uintptr_t)parent, 0x0111 /* WM_COMMAND, BN_CLICKED */, id, (int32_t)(uintptr_t)button);
                }
            }
        } else {
            return false;
        }
        result = 1;
        return true;
    }
    if (win && LowerCopy(win->className) == "systreeview32" && HandleTreeView(*win, Msg, wParam, lParam, result))
        return true;
    if (win && LowerCopy(win->className) == "syslistview32" && HandleListView(*win, Msg, wParam, lParam, result))
        return true;
    if (win && LowerCopy(win->className) == "msctls_updown32" && HandleUpDown(*win, Msg, wParam, lParam, result))
        return true;
    if (win && LowerCopy(win->className) == "systabcontrol32") {
        if (Msg == 0x1307 && lParam) { // TCM_INSERTITEMA
            const uint32_t mask = guest::rd32(lParam);
            const uint32_t text = guest::rd32(lParam + 12);
            const size_t index = std::min<size_t>(wParam, win->tabItems.size());
            win->tabItemParams.resize(win->tabItems.size());
            win->tabItems.insert(win->tabItems.begin() + index,
                (mask & 1) && text ? guest::read_string((const char*)(uintptr_t)text) : "");
            win->tabItemParams.insert(win->tabItemParams.begin() + index,
                (mask & 8) ? guest::rd32(lParam + 24) : 0);
            win->needsRepaint = true;
            result = (long)index;
            return true;
        }
        if (Msg == 0x1306 && lParam) { // TCM_GETITEMA
            if (wParam >= win->tabItems.size()) { result = 0; return true; }
            const uint32_t mask = guest::rd32(lParam);
            if ((mask & 8) && wParam < win->tabItemParams.size())
                guest::wr32(lParam + 24, win->tabItemParams[wParam]);
            if (mask & 1) {
                const uint32_t text = guest::rd32(lParam + 12);
                const int32_t capacity = (int32_t)guest::rd32(lParam + 16);
                if (text && capacity > 0) {
                    const auto& label = win->tabItems[wParam];
                    const size_t length = std::min(label.size(), (size_t)capacity - 1);
                    guest::write(text, label.c_str(), length);
                    guest::wr8(text + length, 0);
                }
            }
            result = 1;
            return true;
        }
    }
    // A guest superclass receives the raw mouse messages itself. When it
    // forwards them to the system button procedure, complete the click here;
    // Desktop's built-in button click path is bypassed for guest procedures.
    if (win && win->guestClassProc && LowerCopy(win->className) == "button" &&
        win->parentHandle && (win->style & 0xF) <= 1 && win->enabled) {
        if (Msg == 0x0201) { // WM_LBUTTONDOWN
            win->buttonPressed = true;
            win->needsRepaint = true;
            result = 0;
            return true;
        }
        if (Msg == 0x0202) { // WM_LBUTTONUP
            const bool pressed = win->buttonPressed;
            win->buttonPressed = false;
            win->needsRepaint = true;
            const int x = (int16_t)(lParam & 0xFFFF);
            const int y = (int16_t)(lParam >> 16);
            if (pressed && x >= 0 && x < win->rect.w && y >= 0 && y < win->rect.h)
                PushMessage(win->parentHandle, 0x0111, win->controlId & 0xFFFF, hwnd);
            result = 0;
            return true;
        }
    }
    // A built-in push button the program presses itself with WM_LBUTTONDOWN and
    // WM_LBUTTONUP clicks when released over it. A press the desktop's input
    // tracks is completed there, so its posted copies of these messages don't
    // click a second time.
    if (win && !win->guestClassProc && IsButtonClassWindow(win) && win->parentHandle &&
        (win->style & 0xF) <= 1 && win->enabled) {
        if (Msg == 0x0201) { // WM_LBUTTONDOWN
            win->msgClickArmed = !win->desktopClick;
        } else if (Msg == 0x0202) { // WM_LBUTTONUP
            const bool armed = win->msgClickArmed && !win->desktopClick;
            win->msgClickArmed = false;
            win->desktopClick = false;
            const int x = (int16_t)(lParam & 0xFFFF), y = (int16_t)(lParam >> 16);
            if (armed && x >= 0 && x < win->rect.w && y >= 0 && y < win->rect.h)
                ButtonNotifyParent(hwnd, win, 0u /* BN_CLICKED */);
            win = desktop ? desktop->GetWindow(hwnd) : nullptr;
        }
    }
    if (Msg == 0x00f4 /* BM_SETSTYLE */ && win &&
        (LowerCopy(win->className) == "button" || win->className == "atom:32768")) {
        win->style = (win->style & ~0x0fu) | (wParam & 0x0fu);
        NotifyWinEvent(0x800A /* EVENT_OBJECT_STATECHANGE */, hWnd, -4 /* OBJID_CLIENT */, 0);
        if (lParam) InvalidateRect(hWnd, nullptr, 1);
        result = 0;
        return true;
    }
    if (win && (LowerCopy(win->className) == "button" || win->className == "atom:32768") &&
        wParam == 0x20 /* VK_SPACE */) {
        if (Msg == 0x0100 /* WM_KEYDOWN */) {
            SetCapture(hWnd);
            result = 0;
            return true;
        }
        if (Msg == 0x0101 /* WM_KEYUP */ && GetCapture() == hWnd) {
            ReleaseCapture();
            result = 0;
            return true;
        }
    }
    // WM_GETDLGCODE for buttons: MFC's CPropertySheet::OnCommand records the clicked
    // button as the modal result only when it answers DLGC_BUTTON.
    if (Msg == 0x0087 && win && (LowerCopy(win->className) == "button" || win->className == "atom:32768")) {
        const uint32_t type = win->style & 0xF;
        if (type == 0x1) result = 0x2000 | 0x0010;                    // DLGC_BUTTON | DLGC_DEFPUSHBUTTON
        else if (type == 0x0) result = 0x2000 | 0x0020;               // DLGC_BUTTON | DLGC_UNDEFPUSHBUTTON
        else if (type == 0x4 || type == 0x9) result = 0x2000 | 0x0040; // DLGC_BUTTON | DLGC_RADIOBUTTON
        else if (type == 0x7) result = 0x0100;                        // DLGC_STATIC (group box)
        else result = 0x2000;
        return true;
    }
    if (HandleButtonMessage(hwnd, Msg, wParam, lParam, result)) return true;
    if (win && win->className == "ToolbarWindow32") {
        switch (Msg) {
            case 0x041e: // TB_BUTTONSTRUCTSIZE
                result = (wParam >= 20) ? 0 : -1;
                return true;
            case 0x041f: // TB_SETBUTTONSIZE
            case 0x0420: { // TB_SETBITMAPSIZE
                int width = (int)(uint16_t)lParam;
                int height = (int)(uint16_t)(lParam >> 16);
                if (width > 0 && height > 0) {
                    if (Msg == 0x041f) {
                        win->toolbarButtonWidth = width;
                        win->toolbarButtonHeight = height;
                    } else {
                        win->toolbarBitmapCellWidth = width;
                        win->toolbarBitmapCellHeight = height;
                    }
                    desktop->InvalidateWindow(hwnd);
                }
                result = 1;
                return true;
            }
            case 0x0413: { // TB_ADDBITMAP
                if (wParam > 4096 || !lParam || !guest::ptr(lParam) ||
                    !guest::ptr((uint64_t)lParam + 7)) {
                    result = -1;
                    return true;
                }
                uint32_t instance = guest::rd32(lParam);
                uint32_t resource = guest::rd32(lParam + 4);
                int first = win->toolbarBitmapCount;
                if (instance != 0xffffffffu) {
                    // With a null instance, nID is already an HBITMAP. MFC builds
                    // a color-mapped strip in a compatible DC before sending it.
                    uint32_t bitmapHandle = instance == 0 ? resource :
                        (uint32_t)(uintptr_t)LoadBitmapA((void*)(uintptr_t)instance,
                                                                        (const char*)(uintptr_t)resource);
                    auto it = Gdi32::s_bitmaps.find(bitmapHandle);
                    if (it == Gdi32::s_bitmaps.end()) {
                        result = -1;
                        return true;
                    }
                    const auto& bitmap = it->second;
                    ToolbarBitmapStrip strip;
                    strip.first = first;
                    strip.count = (int)wParam;
                    strip.width = bitmap.width;
                    strip.height = bitmap.height;
                    strip.pixels = bitmap.pixels;
                    if (strip.pixels.size() >= 4) {
                        const uint8_t blue = strip.pixels[0];
                        const uint8_t green = strip.pixels[1];
                        const uint8_t red = strip.pixels[2];
                        for (size_t p = 0; p + 3 < strip.pixels.size(); p += 4) {
                            if (strip.pixels[p] == blue && strip.pixels[p + 1] == green &&
                                strip.pixels[p + 2] == red) strip.pixels[p + 3] = 0;
                        }
                    }
                    win->toolbarBitmapStrips.push_back(std::move(strip));
                }
                win->toolbarBitmapCount += (int)wParam;
                desktop->InvalidateWindow(hwnd);
                result = first;
                return true;
            }
            case 0x0414: // TB_ADDBUTTONSA
            case 0x0444: { // TB_ADDBUTTONSW
                if (wParam > 4096 || (wParam && (!lParam))) {
                    result = 0;
                    return true;
                }
                std::vector<ToolbarButton> added;
                added.reserve(wParam);
                for (uint32_t i = 0; i < wParam; ++i) {
                    uint64_t addr = (uint64_t)lParam + (uint64_t)i * 20;
                    if (addr > 0xffffffffu || !guest::ptr(addr) || !guest::ptr(addr + 19)) {
                        result = 0;
                        return true;
                    }
                    ToolbarButton button;
                    button.bitmap = (int32_t)guest::rd32(addr);
                    button.command = (int32_t)guest::rd32(addr + 4);
                    button.state = *guest::ptr(addr + 8);
                    button.style = *guest::ptr(addr + 9);
                    button.data = guest::rd32(addr + 12);
                    button.string = (int32_t)guest::rd32(addr + 16);
                    added.push_back(button);
                }
                win->toolbarButtons.insert(win->toolbarButtons.end(), added.begin(), added.end());
                desktop->InvalidateWindow(hwnd);
                result = 1;
                return true;
            }
            case 0x0418: // TB_BUTTONCOUNT
                result = (long)win->toolbarButtons.size();
                return true;
            case 0x043a: // TB_GETBUTTONSIZE
                result = (long)(((uint32_t)win->toolbarButtonHeight << 16) |
                                (uint16_t)win->toolbarButtonWidth);
                return true;
            case 0x0416: // TB_DELETEBUTTON
                if (wParam >= win->toolbarButtons.size()) {
                    result = 0;
                } else {
                    win->toolbarButtons.erase(win->toolbarButtons.begin() + wParam);
                    desktop->InvalidateWindow(hwnd);
                    result = 1;
                }
                return true;
            case 0x0417: { // TB_GETBUTTON
                if (wParam >= win->toolbarButtons.size() || !lParam ||
                    !guest::ptr(lParam) || !guest::ptr((uint64_t)lParam + 19)) {
                    result = 0;
                    return true;
                }
                const ToolbarButton& button = win->toolbarButtons[wParam];
                guest::wr32(lParam, (uint32_t)button.bitmap);
                guest::wr32(lParam + 4, (uint32_t)button.command);
                guest::wr8(lParam + 8, button.state);
                guest::wr8(lParam + 9, button.style);
                guest::wr16(lParam + 10, 0);
                guest::wr32(lParam + 12, button.data);
                guest::wr32(lParam + 16, (uint32_t)button.string);
                result = 1;
                return true;
            }
            case 0x0419: // TB_COMMANDTOINDEX
                result = -1;
                for (size_t i = 0; i < win->toolbarButtons.size(); ++i) {
                    if (win->toolbarButtons[i].command == (int32_t)wParam) {
                        result = (long)i;
                        break;
                    }
                }
                return true;
            case 0x042c: // TB_GETBITMAP
                result = -1;
                for (const auto& button : win->toolbarButtons) {
                    if (button.command == (int32_t)wParam) {
                        result = button.bitmap;
                        break;
                    }
                }
                return true;
            case 0x0401: // TB_ENABLEBUTTON
            case 0x0402: // TB_CHECKBUTTON
            case 0x0403: // TB_PRESSBUTTON
            case 0x0404: // TB_HIDEBUTTON
            case 0x0409: // TB_ISBUTTONENABLED
            case 0x040a: // TB_ISBUTTONCHECKED
            case 0x040b: // TB_ISBUTTONPRESSED
            case 0x040c: // TB_ISBUTTONHIDDEN
            case 0x0411: // TB_SETSTATE
            case 0x0412: { // TB_GETSTATE
                ToolbarButton* button = nullptr;
                for (auto& candidate : win->toolbarButtons) {
                    if (candidate.command == (int32_t)wParam) {
                        button = &candidate;
                        break;
                    }
                }
                if (!button) {
                    result = (Msg == 0x0412) ? -1 : 0;
                    return true;
                }
                if (Msg == 0x0412) result = button->state;
                else if (Msg >= 0x0409 && Msg <= 0x040c) {
                    uint8_t bit = (Msg == 0x0409) ? 0x04 : (Msg == 0x040a) ? 0x01 :
                                  (Msg == 0x040b) ? 0x02 : 0x08;
                    result = (button->state & bit) ? 1 : 0;
                }
                else {
                    if (Msg == 0x0411) button->state = (uint8_t)lParam;
                    else {
                        uint8_t bit = (Msg == 0x0401) ? 0x04 : (Msg == 0x0402) ? 0x01 :
                                      (Msg == 0x0403) ? 0x02 : 0x08;
                        if (lParam) button->state |= bit;
                        else button->state &= (uint8_t)~bit;
                    }
                    desktop->InvalidateWindow(hwnd);
                    result = 1;
                }
                return true;
            }
            case 0x041d: { // TB_GETITEMRECT
                if (wParam >= win->toolbarButtons.size() || !lParam ||
                    !guest::ptr(lParam) || !guest::ptr((uint64_t)lParam + 15)) {
                    result = 0;
                    return true;
                }
                int left = 2;
                for (uint32_t i = 0; i < wParam; ++i) {
                    if (!(win->toolbarButtons[i].state & 0x08))
                        left += ToolbarButtonWidth(*win, win->toolbarButtons[i]);
                }
                guest::wr32(lParam, (uint32_t)left);
                guest::wr32(lParam + 4, 2);
                guest::wr32(lParam + 8, (uint32_t)(left + ToolbarButtonWidth(*win, win->toolbarButtons[wParam])));
                guest::wr32(lParam + 12, (uint32_t)(2 + win->toolbarButtonHeight));
                result = 1;
                return true;
            }
            case 0x0445: { // TB_HITTEST
                if (!lParam || !guest::ptr(lParam) ||
                    !guest::ptr((uint64_t)lParam + 7)) {
                    result = -1;
                    return true;
                }
                result = ToolbarButtonAt(*win, (int32_t)guest::rd32(lParam),
                                         (int32_t)guest::rd32(lParam + 4));
                return true;
            }
            case 0x0421: // TB_AUTOSIZE
                win->rect.h = win->toolbarButtonHeight + 4;
                desktop->InvalidateWindow(hwnd);
                result = 0;
                return true;
            case 0x0201: { // WM_LBUTTONDOWN
                int x = (int16_t)(lParam & 0xffff);
                int y = (int16_t)(lParam >> 16);
                int index = ToolbarButtonAt(*win, x, y);
                if (index >= 0 && !(win->toolbarButtons[index].style & 0x01) &&
                    (win->toolbarButtons[index].state & 0x04)) {
                    win->toolbarPressedIndex = index;
                    desktop->InvalidateWindow(hwnd);
                }
                result = 0;
                return true;
            }
            case 0x0202: { // WM_LBUTTONUP
                int x = (int16_t)(lParam & 0xffff);
                int y = (int16_t)(lParam >> 16);
                int index = ToolbarButtonAt(*win, x, y);
                int pressed = win->toolbarPressedIndex;
                win->toolbarPressedIndex = -1;
                desktop->InvalidateWindow(hwnd);
                if (pressed >= 0 && pressed == index && win->parentHandle) {
                    ToolbarButton& button = win->toolbarButtons[index];
                    if (button.style & 0x02) button.state ^= 0x01; // TBSTYLE_CHECK
                    PushMessage(win->parentHandle, 0x0111,
                                           (uint32_t)(uint16_t)button.command, 0); // WM_COMMAND
                }
                result = 0;
                return true;
            }
            default:
                break;
        }
    }
    // SB_GETBORDERS fills {horizontal border, vertical border, spacing between
    // parts}. MFC's CStatusBar::CalcFixedLayout sizes the bar from them: left
    // unwritten they were stack garbage and the bar came out a whole client tall,
    // leaving 3DMark's MDI client 6 pixels high so no child window ever showed.
    if (Msg == 0x0407 && win && win->className == "msctls_statusbar32") {
        if (lParam && guest::ptr(lParam) && guest::ptr((uint64_t)lParam + 11)) {
            guest::wr32(lParam, 0);
            guest::wr32(lParam + 4, 2);
            guest::wr32(lParam + 8, 2);
            result = 1;
        } else {
            result = 0;
        }
        return true;
    }
    if (Msg == 0x000F && (PaintOwnerDrawButton(hwnd) || PaintOwnerDrawListBox(hwnd) ||
                          PaintPushButtonForDirectDraw(hwnd) ||
                          PaintEditForDirectDraw(hwnd))) { // WM_PAINT
        result = 0;
        return true;
    }
    // STM_SETICON / STM_SETIMAGE: the static-control handling lives in SendMessageA.
    if ((Msg == 0x0170 || Msg == 0x0172) && IsSystemControlWindow(hwnd)) {
        result = SendMessageA((void*)hWnd, Msg, wParam, (int32_t)lParam);
        return true;
    }
    return false;
}

// Default LB_*/CB_* handling lives in SendMessageA with narrow strings. Unicode
// callers reach it through DefWindowProcW (Unreal's subclassed WListBox does
// CallWindowProcW to the control sentinel), so convert string arguments here.
// Only messages SendMessageA answers itself are forwarded; anything else would
// go back through the subclass and loop.
static bool HandleListControlDefaultW(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, long& result) {
    switch (Msg) {
        case 0x0143: case 0x0146: case 0x0147: case 0x0148: case 0x0149: case 0x014B:
        case 0x014C: case 0x014E: case 0x0150: case 0x0151:
        case 0x0180: case 0x0182: case 0x0184: case 0x0186: case 0x0188: case 0x0189:
        case 0x018A: case 0x018B: case 0x018C: case 0x018F: case 0x0199: case 0x019A: case 0x01A0: case 0x01A1:
            break;
        default:
            return false;
    }
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win) return false;
    std::string cls = win->className;
    std::transform(cls.begin(), cls.end(), cls.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    bool isListBox = cls == "listbox" || cls == "atom:32771";
    bool isComboBox = cls == "combobox";
    if (!isListBox && !isComboBox) return false;

    // Owner-draw lists without LBS_/CBS_HASSTRINGS pass item data, not text.
    bool ownerDraw = (win->style & 0x30) != 0;
    bool hasStrings = (win->style & (isListBox ? 0x40u : 0x200u)) != 0;
    bool textItems = !ownerDraw || hasStrings;

    if (textItems && (Msg == 0x0189 || Msg == 0x0148)) { // LB_GETTEXT / CB_GETLBTEXT
        int index = (int)(int32_t)wParam;
        if (index < 0 || index >= (int)win->listItems.size()) {
            result = -1; // LB_ERR / CB_ERR
            return true;
        }
        const std::string& item = win->listItems[index];
        WriteGuestUtf16(lParam, item, item.size() + 1);
        result = (long)item.size();
        return true;
    }

    uint32_t narrowParam = lParam;
    bool stringIn = Msg == 0x0180 || Msg == 0x018C || Msg == 0x018F || Msg == 0x0143 || Msg == 0x014C;
    if (textItems && stringIn && lParam) {
        std::wstring textW = guest::read_wstring((const wchar_t*)(uintptr_t)lParam);
        std::string text(textW.begin(), textW.end());
        // The guest heap is a bump allocator; reuse one scratch buffer.
        static uint32_t s_textBuf = 0;
        static uint32_t s_textCap = 0;
        if (text.size() + 1 > s_textCap) {
            s_textCap = std::max<uint32_t>(256, (uint32_t)text.size() + 1);
            s_textBuf = guest::alloc(s_textCap);
        }
        if (!s_textBuf) return false;
        guest::write(s_textBuf, text.c_str(), text.size() + 1);
        narrowParam = s_textBuf;
    }
    result = SendMessageA(hWnd, Msg, wParam, (int32_t)narrowParam);
    return true;
}

static bool HandleFontMessage(HWND hWnd, uint32_t Msg, uint32_t wParam, long& result) {
    if (Msg != 0x0030 && Msg != 0x0031) return false; // WM_SETFONT / WM_GETFONT
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow((uint32_t)(uintptr_t)hWnd) : nullptr;
    if (Msg == 0x0030) {
        SetWindowFontHandle(win, wParam);
        if (IsComboWindow(win)) SetComboFont(win->handle, wParam);
        result = 0;
    } else {
        result = win ? (long)win->fontHandle : 0;
    }
    return true;
}

static void ActivateMdiChildNow(uint32_t clientHandle, uint32_t childHandle) {
    Desktop* desktop = GetDesktop();
    VirtualWindow* client = desktop ? desktop->GetWindow(clientHandle) : nullptr;
    VirtualWindow* child = desktop ? desktop->GetWindow(childHandle) : nullptr;
    if (!client || !child || LowerCopy(client->className) != "mdiclient" ||
        child->parentHandle != clientHandle || !(child->extStyle & 0x40u) || !child->enabled ||
        client->mdiActiveChild == childHandle) return;
    const uint32_t previous = client->mdiActiveChild;
    const uint32_t frame = client->parentHandle;
    if (previous && desktop->GetWindow(previous)) {
        SendMessageA((void*)(uintptr_t)previous, 0x0086 /* WM_NCACTIVATE */, 0, 0);
        SendMessageA((void*)(uintptr_t)previous, 0x0222 /* WM_MDIACTIVATE */, previous, (int32_t)childHandle);
    }
    // Keep the frame active while bringing its document to the top. The
    // NOACTIVATE flag prevents this nested position change from recursing.
    if (!desktop->GetWindow(clientHandle) || !desktop->GetWindow(childHandle)) return;
    SetWindowPos((void*)(uintptr_t)childHandle, nullptr, 0, 0, 0, 0,
                              0x0013 /* SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE */);
    client = desktop->GetWindow(clientHandle);
    child = desktop->GetWindow(childHandle);
    if (!client || !child || child->parentHandle != clientHandle) return;
    client->mdiActiveChild = childHandle;
    if (s_activeWindow == frame) {
        SendMessageA((void*)(uintptr_t)childHandle, 0x0086 /* WM_NCACTIVATE */, 1, 0);
        // The client owns focus forwarding. If it already has focus there is
        // no SetFocus notification, so send WM_SETFOCUS explicitly in that case.
        if ((uint32_t)(uintptr_t)SetFocusAsGuest((void*)(uintptr_t)clientHandle) == clientHandle)
            SendMessageA((void*)(uintptr_t)clientHandle, 0x0007 /* WM_SETFOCUS */, clientHandle, 0);
    }
    if (desktop->GetWindow(childHandle))
        SendMessageA((void*)(uintptr_t)childHandle, 0x0222 /* WM_MDIACTIVATE */, previous, (int32_t)childHandle);
}

static bool HandleMdiChildActivation(HWND hWnd, uint32_t msg) {
    if (msg != 0x0022 /* WM_CHILDACTIVATE */ && msg != 0x0007 /* WM_SETFOCUS */) return false;
    Desktop* desktop = GetDesktop();
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* child = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!child || !(child->extStyle & 0x40u)) return false;
    ActivateMdiChildNow(child->parentHandle, hwnd);
    return msg == 0x0022;
}

static bool HandleMdiClientDefault(HWND hWnd, uint32_t msg, uint32_t wParam,
                                   uint32_t lParam, bool wide, long& result) {
    Desktop* desktop = GetDesktop();
    uint32_t clientHandle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* client = desktop ? desktop->GetWindow(clientHandle) : nullptr;
    if (!client) return false;
    std::string cls = client->className;
    std::transform(cls.begin(), cls.end(), cls.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    if (cls != "mdiclient") return false;

    switch (msg) {
        case 0x0220: { // WM_MDICREATE
            if (!lParam || !guest::ptr(lParam) ||
                !guest::ptr((uint64_t)lParam + 35)) {
                result = 0;
                return true;
            }
            // MDICREATESTRUCTA contains nine 32-bit fields in the guest.
            uint32_t className = guest::rd32(lParam);
            uint32_t title = guest::rd32(lParam + 4);
            uint32_t instance = guest::rd32(lParam + 8);
            int x = (int32_t)guest::rd32(lParam + 12);
            int y = (int32_t)guest::rd32(lParam + 16);
            int width = (int32_t)guest::rd32(lParam + 20);
            int height = (int32_t)guest::rd32(lParam + 24);
            uint32_t requestedStyle = guest::rd32(lParam + 28);
            if (!className || (className >= 0x10000 && !guest::ptr(className)) ||
                (title >= 0x10000 && !guest::ptr(title))) {
                result = 0;
                return true;
            }

            uint32_t childId = client->mdiFirstChildId + (uint32_t)client->children.size();
            struct MdiCreateGuard {
                bool prev = s_inMdiCreate;
                MdiCreateGuard() { s_inMdiCreate = true; }
                ~MdiCreateGuard() { s_inMdiCreate = prev; }
            } mdiGuard;
            void* child = wide
                ? CreateWindowExW(
                    0x00000040u, (const wchar_t*)(uintptr_t)className,
                    (const wchar_t*)(uintptr_t)title, requestedStyle, x, y, width, height,
                    hWnd, (void*)(uintptr_t)childId, (void*)(uintptr_t)instance,
                    (void*)(uintptr_t)lParam)
                : CreateWindowExA(
                    0x00000040u, (const char*)(uintptr_t)className,
                    (const char*)(uintptr_t)title, requestedStyle, x, y, width, height,
                    hWnd, (void*)(uintptr_t)childId, (void*)(uintptr_t)instance,
                    (void*)(uintptr_t)lParam);
            result = (long)(uintptr_t)child;
            return true;
        }
        case 0x0221: { // WM_MDIDESTROY
            VirtualWindow* child = desktop->GetWindow(wParam);
            if (child && child->parentHandle == clientHandle)
                DestroyWindow((void*)(uintptr_t)wParam);
            client = desktop->GetWindow(clientHandle);
            if (client && client->mdiActiveChild == wParam)
                client->mdiActiveChild = client->children.empty() ? 0 : client->children.back();
            result = 0;
            return true;
        }
        case 0x0222: { // WM_MDIACTIVATE
            VirtualWindow* child = desktop->GetWindow(wParam);
            if (child && child->parentHandle == clientHandle && client->mdiActiveChild != wParam) {
                const uint32_t previous = client->mdiActiveChild;
                const bool transferMaximize = (child->style & 0x00010000u /* WS_MAXIMIZEBOX */) &&
                    IsZoomed((void*)(uintptr_t)previous);
                if (transferMaximize) {
                    SendMessageA((void*)(uintptr_t)previous, 0x000B /* WM_SETREDRAW */, 0, 0);
                    ShowWindow((HWND)(uintptr_t)previous, 9 /* SW_RESTORE */);
                    SendMessageA((void*)(uintptr_t)previous, 0x000B /* WM_SETREDRAW */, 1, 0);
                    if (!desktop->GetWindow(wParam)) { result = 0; return true; }
                    SetWindowPos((void*)(uintptr_t)wParam, nullptr, 0, 0, 0, 0,
                                              0x0003 /* SWP_NOMOVE | SWP_NOSIZE */);
                    ShowWindow((HWND)(uintptr_t)wParam, 3 /* SW_MAXIMIZE */);
                }
                SetWindowPos((void*)(uintptr_t)wParam, nullptr, 0, 0, 0, 0,
                                          0x0003 /* SWP_NOMOVE | SWP_NOSIZE */);
            }
            result = 0;
            return true;
        }
        case 0x0223: // WM_MDIRESTORE
        case 0x0225: { // WM_MDIMAXIMIZE
            VirtualWindow* child = desktop->GetWindow(wParam);
            if (child && child->parentHandle == clientHandle && (child->extStyle & 0x40u))
                ShowWindow((HWND)(uintptr_t)wParam, msg == 0x0225 ? 3 /* SW_MAXIMIZE */ : 9 /* SW_RESTORE */);
            result = 0;
            return true;
        }
        case 0x0007: { // WM_SETFOCUS: forward focus to the active document
            VirtualWindow* child = desktop->GetWindow(client->mdiActiveChild);
            if (child && child->parentHandle == clientHandle && !child->isMinimized)
                SetFocusAsGuest((void*)(uintptr_t)child->handle);
            result = 0;
            return true;
        }
        case 0x0229: { // WM_MDIGETACTIVE
            uint32_t active = client->mdiActiveChild;
            VirtualWindow* child = desktop->GetWindow(active);
            if (!child || child->parentHandle != clientHandle) active = 0;
            if (lParam && guest::ptr(lParam) &&
                guest::ptr((uint64_t)lParam + 3))
                guest::wr32(lParam, active && (child->style & 0x01000000u /* WS_MAXIMIZE */) ? 1 : 0);
            result = active;
            return true;
        }
        default:
            return false;
    }
}

// DefWindowProc asks the application for tracking limits before accepting a
// resize of a thick-frame or overlapped window. WINDOWPOS uses guest fields.
static void DefWindowPosChanging(uint32_t hwnd, uint32_t lParam, bool wide) {
    Desktop* desktop = s_desktop;
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || !lParam || (guest::rd32(lParam + 24) & 0x0001u /* SWP_NOSIZE */)) return;
    const uint32_t style = win->style;
    if (!(style & ClassicNc::kWsThickFrame) && (style & (ClassicNc::kWsPopup | ClassicNc::kWsChild))) return;
    const uint32_t limits = SendInitialGetMinMaxInfo(hwnd, style, wide);
    if (!limits || !desktop->GetWindow(hwnd)) return;
    int32_t width = std::min((int32_t)guest::rd32(lParam + 16), (int32_t)guest::rd32(limits + 32));
    int32_t height = std::min((int32_t)guest::rd32(lParam + 20), (int32_t)guest::rd32(limits + 36));
    if (!(style & 0x20000000u /* WS_MINIMIZE */)) {
        width = std::max(width, (int32_t)guest::rd32(limits + 24));
        height = std::max(height, (int32_t)guest::rd32(limits + 28));
    }
    guest::wr32(lParam + 16, (uint32_t)width);
    guest::wr32(lParam + 20, (uint32_t)height);
}

// DefWindowProc's WM_WINDOWPOSCHANGED: send WM_MOVE (client origin) and WM_SIZE
// (client size) unless the WINDOWPOS flags say the client did not move/resize.
static void DefWindowPosChanged(uint32_t hwnd, uint32_t lParam) {
    Desktop* desktop = s_desktop;
    if (!desktop || !lParam) return;
    const uint32_t flags = guest::rd32(lParam + 24);
    auto pack = [](int lo, int hi) {
        return (uint32_t)(uint16_t)lo | ((uint32_t)(uint16_t)hi << 16);
    };
    VirtualWindow* win = desktop->GetWindow(hwnd);
    uint32_t proc = win ? GetWindowProc(hwnd) : 0;
    if (proc && !(flags & 0x1000u /* SWP_NOCLIENTMOVE */)) {
        SDL_Point origin{win->rect.x, win->rect.y};
        if (!win->parentHandle) {
            SDL_Point offset = desktop->TopLevelClientOffsets(*win);
            origin.x += offset.x;
            origin.y += offset.y;
        }
        guest::call(proc, {hwnd, 0x0003 /* WM_MOVE */, 0, pack(origin.x, origin.y)});
    }
    // The WM_MOVE handler can destroy or subclass the window.
    win = desktop->GetWindow(hwnd);
    proc = win ? GetWindowProc(hwnd) : 0;
    if (proc && !(flags & 0x0800u /* SWP_NOCLIENTSIZE */)) {
        int clientW = 0, clientH = 0;
        desktop->GetGuestClientSize(*win, clientW, clientH);
        // SIZE_MINIMIZED (with no size), SIZE_MAXIMIZED or SIZE_RESTORED.
        const uint32_t kind = win->isMinimized ? 1u : (win->isMaximized ? 2u : 0u);
        const uint32_t size = win->isMinimized ? 0u : pack(std::max(clientW, 0), std::max(clientH, 0));
        guest::call(proc, {hwnd, 0x0005 /* WM_SIZE */, kind, size});
    }
}

// DefWindowProc's window-text messages, backed by the desktop's window title.
// Delphi's TControl.Text reads and writes through Perform(WM_GETTEXT/WM_SETTEXT),
// which reaches here for every superclassed control (a TEdit's typed path).
static bool DefWindowText(uint32_t hwnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, bool wide, long& result) {
    if (Msg != 0x000C && Msg != 0x000D && Msg != 0x000E) return false;
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win) { result = 0; return true; }
    if (Msg == 0x000C) { // WM_SETTEXT
        // A low-word value is not a string resource ID for WM_SETTEXT.
        if (lParam && lParam < 0x10000) { result = 0; return true; }
        std::string text;
        if (lParam) {
            if (wide) {
                std::wstring w = guest::read_wstring((const wchar_t*)(uintptr_t)lParam);
                text.assign(w.begin(), w.end());
            } else {
                text = guest::read_string((const char*)(uintptr_t)lParam);
            }
        }
        const bool button = IsButtonClassWindow(win);
        const bool groupBox = button && (win->style & 0xF) == 0x7;
        const bool visibleButton = button && IsWindowVisible((void*)(uintptr_t)hwnd);
        // Group boxes erase their old label before changing the text. Other
        // buttons erase and draw after DefWindowProc reports the new name.
        if (visibleButton && groupBox) ButtonQueryParentColor(hwnd, win);
        if (!desktop->GetWindow(hwnd)) { result = 0; return true; }
        desktop->SetWindowTitle(hwnd, text);
        NotifyWinEvent(0x800C /* EVENT_OBJECT_NAMECHANGE */, (HWND)(uintptr_t)hwnd, 0, 0);
        if (visibleButton) {
            // Erasing the label and drawing the button each ask for colours,
            // without queuing a WM_PAINT for these synchronous draws.
            ButtonQueryParentColor(hwnd, desktop->GetWindow(hwnd));
            ButtonQueryParentColor(hwnd, desktop->GetWindow(hwnd));
        }
        result = 1;
    } else if (Msg == 0x000E) { // WM_GETTEXTLENGTH
        result = (long)win->title.size();
    } else { // WM_GETTEXT: copy up to wParam-1 characters plus NUL, return the count
        if (!lParam || wParam == 0) { result = 0; return true; }
        if (wide) {
            result = WriteGuestUtf16(lParam, win->title, (size_t)wParam);
        } else {
            const size_t n = std::min(win->title.size(), (size_t)wParam - 1);
            guest::write(lParam, win->title.data(), n);
            guest::wr8(lParam + n, 0);
            result = (long)n;
        }
    }
    return true;
}

// DefWindowProc(WM_NCCALCSIZE): the window rect in rgrc[0] (or the RECT itself
// when wParam is FALSE) becomes the client rect, with the frame GetClientRect
// uses (Desktop::NonClientLayout, Classic theme). A minimized window has an
// empty client area.
static bool DefaultNcCalcSize(HWND hWnd, uint32_t Msg, uint32_t lParam) {
    if (Msg != 0x0083 || !lParam || !s_desktop) return false;
    VirtualWindow* win = s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd);
    int32_t* r = (int32_t*)guest::ptr(lParam);
    if (!win || !r) return true;
    win->ncDefaultSeen = true;
    if (win->style & ClassicNc::kWsMinimize) {
        r[2] = r[0];
        r[3] = r[1];
        return true;
    }
    const Desktop::NcLayout nc = s_desktop->DefaultNonClientLayout(*win);
    r[0] += nc.client.left;
    r[1] += nc.client.top;
    r[2] -= nc.client.right;
    r[3] -= nc.client.bottom;
    if (r[2] < r[0]) r[2] = r[0];
    if (r[3] < r[1]) r[3] = r[1];
    return true;
}

// Handles WM_ERASEBKGND for DefWindowProcA/W using the window class brush.
static int DefEraseBackground(uint32_t hwnd, bool wide) {
    // The desktop paints built-in controls each frame. A retained erase
    // rectangle replays after their labels and hides them (including when
    // a Win16 subclass chains to its original host procedure).
    if (HasHostRenderedControlContent(hwnd)) return 1;
    // The DirectDraw window's client is the primary surface, which the game
    // blits every frame. A retained erase rectangle would composite over
    // those blits (Aladdin: black client with only the bottom rows visible).
    if (hwnd == DDraw::CooperativeWindow() && DDraw::CooperativeWindow() != 0 &&
        DDraw::DDrawSurfaceInternal::GetPrimarySurface() != 0) return 1;

    // Find background brush from window class
    uint32_t hbrBackground = 0;
    auto classIt = s_windowToClass.find(hwnd);
    if (classIt != s_windowToClass.end()) {
        auto classInfoIt = s_windowClasses.find(classIt->second);
        if (classInfoIt != s_windowClasses.end()) {
            hbrBackground = classInfoIt->second.hbrBackground;
        }
    }

    // Default to COLOR_BTNFACE stock brush or similar grey brush (COLOR_BTNFACE=15, brush handle is index + 1)
    uint32_t brushHandle = hbrBackground;
    if (brushHandle == 0) {
        brushHandle = 16; // COLOR_BTNFACE + 1
    }

    // Resolve brush color; NULL_BRUSH (0xFFFFFFFF) means "don't fill"
    uint32_t color = 0xD4D0C8; // Windows 98/95 BTNFACE gray
    if (brushHandle >= 0xF000 && brushHandle <= 0xF018) {
        uint32_t stockIndex = brushHandle - 0xF000;
        switch (stockIndex) {
            case 0: color = 0xFFFFFF; break; // WHITE_BRUSH
            case 1: color = 0xC0C0C0; break; // LTGRAY_BRUSH
            case 2: color = 0x808080; break; // GRAY_BRUSH
            case 3: color = 0x404040; break; // DKGRAY_BRUSH
            case 4: color = 0x000000; break; // BLACK_BRUSH
            case 5: return 1;                // NULL_BRUSH: transparent, no fill
            default: color = 0xC0C0C0; break;
        }
    } else if (brushHandle > 0 && brushHandle <= 32) {
        // System color index + 1
        color = GetSysColor(brushHandle - 1);
    } else {
        auto brushIt = Gdi32::s_brushes.find(brushHandle);
        if (brushIt != Gdi32::s_brushes.end()) {
            color = Gdi32::ResolveColor(brushIt->second.color, 0);
        } else {
            color = 0xD4D0C8;
        }
    }

    if (color == 0xFFFFFFFF) return 1;

    if (s_desktop) {
        int clientW = 0;
        int clientH = 0;
        if (VirtualWindow* win = s_desktop->GetWindow(hwnd)) {
            s_desktop->GetGuestClientSize(*win, clientW, clientH);
        }
        DrawCmd cmd;
        cmd.type = DrawCmd::RECT;
        cmd.x = 0;
        cmd.y = 0;
        cmd.w = clientW;
        cmd.h = clientH;
        cmd.color = color;
        s_desktop->AddDrawCmd(hwnd, cmd);
        LOG_INFO << "[User32] WM_ERASEBKGND (" << (wide ? "Wide" : "ANSI") << ") filled hwnd="
                 << hwnd << " color=0x" << std::hex << color << std::dec << std::endl;
    }
    return 1; // Handled
}

// WM_SYSCOMMAND's default: the system menu commands. SC_CLOSE sends WM_CLOSE (a
// window that ends itself by posting SC_CLOSE, as splash screens do on a click
// or timer, never closed without it); minimize, maximize and restore change the
// show state. The rest (menus, moving, sizing) are driven by the host.
static int DefSetRedraw(HWND hWnd, uint32_t wParam) {
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win) return 0;
    if (wParam) {
        if (!(win->style & 0x10000000u /* WS_VISIBLE */)) {
            win->style |= 0x10000000u;
            win->visible = true;
            win->guestShown = true;
        }
    } else if (win->style & 0x10000000u /* WS_VISIBLE */) {
        RedrawWindow((void*)hWnd, nullptr, nullptr, 0x0088u /* RDW_ALLCHILDREN | RDW_VALIDATE */);
        win = s_desktop->GetWindow(hwnd);
        if (win) {
            win->style &= ~0x10000000u;
            win->visible = false;
            win->guestShown = false;
        }
    }
    return 0;
}

static int DefSysCommand(HWND hWnd, uint32_t wParam, uint32_t lParam, bool wide) {
    if (!FireCBTHook(8 /* HCBT_SYSCOMMAND */, wParam, lParam)) return 0;
    switch (wParam & 0xFFF0) {
    case 0xF060: // SC_CLOSE
        if (wide) SendMessageW(hWnd, 0x0010, 0, 0);
        else SendMessageA(hWnd, 0x0010, 0, 0);
        break;
    case 0xF020: ShowWindow(hWnd, 6); break; // SC_MINIMIZE -> SW_MINIMIZE
    case 0xF030: ShowWindow(hWnd, 3); break; // SC_MAXIMIZE -> SW_MAXIMIZE
    case 0xF120: ShowWindow(hWnd, 9); break; // SC_RESTORE  -> SW_RESTORE
    case 0xF100: TrackMenuBarKey(hWnd, (uint32_t)lParam); break; // SC_KEYMENU
    default: break;
    }
    return 0;
}

static int DefNcHitTest(HWND hWnd, int x, int y) {
    if (!s_desktop) return 0;
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win) return 0;

    int ox = win->rect.x;
    int oy = win->rect.y;
    for (uint32_t p = win->parentHandle; p && p != 0x10001u;) {
        VirtualWindow* pw = s_desktop->GetWindow(p);
        if (!pw) break;
        const auto pnc = s_desktop->NonClientLayout(*pw);
        ox += pw->rect.x + pnc.client.left;
        oy += pw->rect.y + pnc.client.top;
        p = pw->parentHandle;
    }
    const int right = ox + win->rect.w;
    const int bottom = oy + win->rect.h;
    if (x < ox || x >= right || y < oy || y >= bottom) return 0; // HTNOWHERE

    const auto nc = s_desktop->NonClientLayout(*win);
    const int clLeft = ox + nc.client.left;
    const int clTop = oy + nc.client.top;
    const int clRight = right - nc.client.right;
    const int clBottom = bottom - nc.client.bottom;
    if (x >= clLeft && x < clRight && y >= clTop && y < clBottom) return 1; // HTCLIENT

    const bool thick = (win->style & 0x00040000u /* WS_THICKFRAME */) != 0;
    const int border = std::max(1, nc.frame);
    if (thick) {
        const bool onLeft = x < ox + border;
        const bool onRight = x >= right - border;
        const bool onTop = y < oy + border;
        const bool onBottom = y >= bottom - border;
        if (onTop && onLeft) return 13;     // HTTOPLEFT
        if (onTop && onRight) return 14;    // HTTOPRIGHT
        if (onBottom && onLeft) return 16;  // HTBOTTOMLEFT
        if (onBottom && onRight) return 17; // HTBOTTOMRIGHT
        if (onLeft) return 10;              // HTLEFT
        if (onRight) return 11;             // HTRIGHT
        if (onTop) return 12;               // HTTOP
        if (onBottom) return 15;            // HTBOTTOM
    }
    if (nc.caption && y >= oy + nc.captionTop && y < oy + nc.captionTop + nc.captionHeight &&
        x >= ox + border && x < right - border) {
        return 2; // HTCAPTION
    }
    if (nc.menuBar && y >= oy + nc.menuTop && y < clTop &&
        x >= ox + border && x < right - border) {
        return 5; // HTMENU
    }
    return 18; // HTBORDER
}

static int DefMouseActivate(HWND hWnd, uint32_t wParam, uint32_t lParam, bool wide) {
    if (s_desktop) {
        if (VirtualWindow* w = s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd);
            w && w->parentHandle && w->parentHandle != 0x10001u) {
            const int res = wide
                ? SendMessageW((void*)(uintptr_t)w->parentHandle, 0x0021, wParam, (int32_t)lParam)
                : SendMessageA((void*)(uintptr_t)w->parentHandle, 0x0021, wParam, (int32_t)lParam);
            if (res != 0) return res;
        }
    }
    const uint16_t hitTest = (uint16_t)(lParam & 0xFFFFu);
    const uint16_t mouseMsg = (uint16_t)((lParam >> 16) & 0xFFFFu);
    if (hitTest == 2 /* HTCAPTION */ && mouseMsg == 0x0201 /* WM_LBUTTONDOWN */) {
        return 3; // MA_NOACTIVATE
    }
    return 1; // MA_ACTIVATE
}

static int DefNcXButtonUp(HWND hWnd, uint32_t wParam, bool wide) {
    const uint16_t xbtn = (uint16_t)((wParam >> 16) & 0xFFFFu);
    if (xbtn == 1 || xbtn == 2) {
        const uint32_t appCmd = (xbtn == 1) ? 1u /* APPCOMMAND_BROWSER_BACKWARD */ : 2u /* APPCOMMAND_BROWSER_FORWARD */;
        const int32_t cmdLParam = (int32_t)((0x8000u /* FAPPCOMMAND_MOUSE */ | appCmd) << 16);
        if (wide) SendMessageW(hWnd, 0x0319 /* WM_APPCOMMAND */, (uint32_t)(uintptr_t)hWnd, cmdLParam);
        else SendMessageA(hWnd, 0x0319 /* WM_APPCOMMAND */, (uint32_t)(uintptr_t)hWnd, cmdLParam);
    }
    return 0;
}

static int DefPaint(HWND hWnd) {
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    uint32_t brush = 0;
    if (auto cls = s_windowToClass.find(hwnd); cls != s_windowToClass.end()) {
        if (auto info = s_windowClasses.find(cls->second); info != s_windowClasses.end())
            brush = info->second.hbrBackground;
    }
    Desktop* desktop = GetDesktop();
    VirtualWindow* paintWin = desktop ? desktop->GetWindow(hwnd) : nullptr;
    const bool erasePending = !paintWin || paintWin->erasePending;
    if (paintWin) paintWin->erasePending = false;
    const uint32_t wndProc = (erasePending && brush && brush != 0xF005 /* NULL_BRUSH */)
                                 ? GetWindowProc(hwnd)
                                 : 0;
    if (wndProc) {
        const uint32_t dc = (uint32_t)(uintptr_t)GetDC(hWnd);
        guest::call(wndProc, {hwnd, 0x0014, dc, 0}); // WM_ERASEBKGND
        ReleaseDC(hWnd, (void*)(uintptr_t)dc);
    }
    ValidateRect((void*)hWnd, nullptr);
    return 0;
}

static int DefPrintWindow(HWND hWnd, uint32_t wParam, uint32_t lParam, bool wide) {
    constexpr uint32_t kPrfCheckVisible = 0x01;
    constexpr uint32_t kPrfNonClient = 0x02;
    constexpr uint32_t kPrfClient = 0x04;
    constexpr uint32_t kPrfEraseBkgnd = 0x08;
    constexpr uint32_t kPrfChildren = 0x10;
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if ((lParam & kPrfCheckVisible) && !IsWindowVisible((void*)hWnd)) return 0;
    auto sendMsg = [wide](uint32_t target, uint32_t m, uint32_t wp, uint32_t lp) {
        return wide ? SendMessageW((void*)(uintptr_t)target, m, wp, (int32_t)lp)
                    : SendMessageA((void*)(uintptr_t)target, m, wp, (int32_t)lp);
    };
    if (lParam & kPrfNonClient) sendMsg(hwnd, 0x0085 /* WM_NCPAINT */, 1, 0);
    if (lParam & kPrfEraseBkgnd) sendMsg(hwnd, 0x0014 /* WM_ERASEBKGND */, wParam, 0);
    if (lParam & kPrfClient) {
        sendMsg(hwnd, 0x0318 /* WM_PRINTCLIENT */, wParam, lParam);
        Desktop* desktop = GetDesktop();
        VirtualWindow* parent = desktop ? desktop->GetWindow(hwnd) : nullptr;
        if ((lParam & kPrfChildren) && parent) {
            const SDL_Point off = desktop->TopLevelClientOffsets(*parent);
            const int originX = parent->rect.x + off.x;
            const int originY = parent->rect.y + off.y;
            const std::vector<uint32_t> children = parent->children;
            for (uint32_t childHwnd : children) {
                VirtualWindow* child = desktop->GetWindow(childHwnd);
                if (!child || !(child->style & 0x10000000u /* WS_VISIBLE */)) continue;
                const int saved = Gdi32::SaveDC((void*)(uintptr_t)wParam);
                Gdi32::OffsetViewportOrgEx((void*)(uintptr_t)wParam,
                                                 child->rect.x - originX, child->rect.y - originY, nullptr);
                sendMsg(childHwnd, 0x0317 /* WM_PRINT */, wParam,
                        kPrfNonClient | kPrfClient | kPrfEraseBkgnd | kPrfChildren);
                Gdi32::RestoreDC((void*)(uintptr_t)wParam, saved);
            }
        }
    }
    return 1;
}

int DefWindowProcA(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    long comboResult = 0;
    if (HandleComboSizingMessage(hWnd, Msg, wParam, lParam, comboResult)) return comboResult;
    if (Msg == 0x0164 /* CB_GETCOMBOBOXINFO */)
        return GetComboBoxInfo(hWnd, (void*)(uintptr_t)lParam);
    if (Msg == 0x0157 /* CB_GETDROPPEDSTATE */) {
        auto* win = s_desktop ? s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd) : nullptr;
        if (IsComboWindow(win)) return win->comboBoxOpen;
    }
    if (Msg == 0x001F /* WM_CANCELMODE */ && s_menuCaptureOwner == (uint32_t)(uintptr_t)hWnd) {
        EndMenu();
        return 0;
    }
    if (DefaultNcCalcSize(hWnd, Msg, lParam)) return 0;
    LOG_INFO << "[DefWindowProcA] hwnd=" << (uint32_t)(uintptr_t)hWnd 
             << " Msg=0x" << std::hex << Msg 
             << " wParam=0x" << wParam 
             << " lParam=0x" << lParam << std::dec << std::endl;
    long fontResult = 0;
    if (HandleFontMessage(hWnd, Msg, wParam, fontResult)) return fontResult;
    long mdiResult = 0;
    if (HandleMdiClientDefault(hWnd, Msg, wParam, lParam, false, mdiResult)) return mdiResult;
    if (Msg == 0x00E9 /* SBM_SETSCROLLINFO */) return SetScrollInfo(hWnd, 2 /* SB_CTL */, (const void*)(uintptr_t)lParam, (int)wParam);
    if (Msg == 0x00EA /* SBM_GETSCROLLINFO */) return GetScrollInfo(hWnd, 2 /* SB_CTL */, (void*)(uintptr_t)lParam);
    long controlResult = 0;
    if (HandleControlDefault(hWnd, Msg, wParam, lParam, controlResult)) return controlResult;
    // WM_NCCREATE must return TRUE to allow window creation to continue
    if (Msg == 0x0081) { // WM_NCCREATE
        return 1; // TRUE - continue creation
    }
    if (Msg == 0x0013) { // WM_QUERYOPEN: allow restoration by default
        return 1;
    }
    if (Msg == 0x0006) { // WM_ACTIVATE: an activated window takes the focus
        const uint32_t ah = (uint32_t)(uintptr_t)hWnd;
        if ((wParam & 0xFFFF) != 0 && s_activeWindow == ah && CanDeliverActivationNow(ah))
            FocusActivatedWindow(ah);
        return 0;
    }
    if (Msg == 0x0088) { // WM_SYNCPAINT: erase/frame work on the window's owning thread
        RedrawWindow((void*)hWnd, nullptr, nullptr, 0x0280u /* RDW_ERASENOW | RDW_ALLCHILDREN */);
        return 0;
    }
    if (Msg == 0x0046) { // WM_WINDOWPOSCHANGING
        DefWindowPosChanging((uint32_t)(uintptr_t)hWnd, lParam, false);
        return 0;
    }
    if (Msg == 0x0047) { // WM_WINDOWPOSCHANGED
        DefWindowPosChanged((uint32_t)(uintptr_t)hWnd, lParam);
        return 0;
    }
    if (long textResult = 0; DefWindowText((uint32_t)(uintptr_t)hWnd, Msg, wParam, lParam, false, textResult))
        return (int)textResult;
    // WM_CREATE returns 0 for success, -1 for failure
    if (Msg == 0x0001) { // WM_CREATE
        return 0; // Success
    }
    if (Msg == 0x000B) { // WM_SETREDRAW
        return DefSetRedraw(hWnd, wParam);
    }
    if (Msg == 0x000F) { // WM_PAINT
        return DefPaint(hWnd);
    }
    if (Msg == 0x0317) { // WM_PRINT
        return DefPrintWindow(hWnd, wParam, lParam, false);
    }
    // WM_PAINT: DefWindowProc does BeginPaint/EndPaint, which validates the
    // window. A queued WM_PAINT stays until the window is validated, so without
    // this a window that leaves painting to DefWindowProc would repaint forever.
    // Its BeginPaint also erases: WM_ERASEBKGND goes to the window procedure, which
    // usually hands it back here to fill with the class brush (a screensaver's
    // BLACK_BRUSH parent, which only ever passes WM_PAINT on). Done only for classes
    // with a brush: a window without one keeps the GDI drawing it retains.
    if (Msg == 0x000F) { // WM_PAINT
        return DefPaint(hWnd);
    }
    if (Msg == 0x0014) { // WM_ERASEBKGND
        return DefEraseBackground((uint32_t)(uintptr_t)hWnd, false);
    }
    if (Msg == 0x0020) { // WM_SETCURSOR
        uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
        uint16_t hitTest = (uint16_t)(lParam & 0xFFFF);
        uint16_t mouseMsg = (uint16_t)((lParam >> 16) & 0xFFFF);
        LOG_INFO << "[User32] DefWindowProcA WM_SETCURSOR hwnd=" << hwnd
                  << " hit=" << hitTest << " mouseMsg=0x" << std::hex << mouseMsg << std::dec << std::endl;
        // Windows offers WM_SETCURSOR to the parent of a child window first;
        // a TRUE return ends processing. Director's stage relies on this: its
        // main window keeps the blank cursor while it draws a hand sprite.
        if (s_desktop) {
            VirtualWindow* self = s_desktop->GetWindow(hwnd);
            if (self && (self->style & 0x40000000u /* WS_CHILD */) && self->parentHandle != 0) {
                if (SendMessageA((void*)(uintptr_t)self->parentHandle, 0x0020, wParam, (int32_t)lParam))
                    return 1;
            }
        }
        if (hitTest == 1) { // HTCLIENT
            uint32_t cursorHandle = 0;
            // The class cursor belongs to the window under the pointer
            // (wParam), not to an ancestor processing the forwarded message.
            const uint32_t cursorWindow = wParam ? wParam : hwnd;
            bool haveClassInfo = false;
            auto classIt = s_windowToClass.find(cursorWindow);
            if (classIt != s_windowToClass.end()) {
                auto classInfoIt = s_windowClasses.find(classIt->second);
                if (classInfoIt != s_windowClasses.end()) {
                    cursorHandle = classInfoIt->second.hCursor;
                    haveClassInfo = true;
                }
            }
            if (!haveClassInfo) {
                // Built-in controls (Button, Static, ...) have no entry here; their
                // Windows classes use the arrow. Half-Life's launcher menu is all
                // buttons, so no cursor was ever set and none was drawn.
                // 0xE000 = LoadCursor(NULL, IDC_ARROW) (LoadSystemCursorHandle);
                // not called here because it logs and this runs per mouse move.
                cursorHandle = 0xE000;
            }
            if (cursorHandle != 0) {
                SetCursor((void*)(uintptr_t)cursorHandle);
            } else {
                // A null class cursor lets the application manage SetCursor.
                // Do not replace its custom cursor on every mouse movement.
                return 0;
            }
            return 1; // TRUE = cursor set
        }
        return 0;
    }
    
    if (Msg == 0x0086) { // WM_NCACTIVATE
        return 1;
    }
    if (Msg == 0x00A1 && wParam == 2 && s_desktop) { // WM_NCLBUTTONDOWN HTCAPTION
        s_desktop->StartWindowDrag((uint32_t)(uintptr_t)hWnd, (int16_t)(lParam & 0xFFFF), (int16_t)((lParam >> 16) & 0xFFFF));
        return 0;
    }
    if (Msg == 0x0106 /* WM_SYSCHAR */ && (lParam & 0x20000000u) && wParam != 0x09 /* VK_TAB */ && wParam != 0x1B /* VK_ESCAPE */) {
        return SendMessageA(hWnd, 0x0112 /* WM_SYSCOMMAND */, 0xF100 /* SC_KEYMENU */, (int32_t)wParam);
    }
    if (Msg == 0x0112) return DefSysCommand(hWnd, wParam, lParam, false);
    if (Msg == 0x0084) return DefNcHitTest(hWnd, (int16_t)(lParam & 0xFFFF), (int16_t)((lParam >> 16) & 0xFFFF)); // WM_NCHITTEST
    if (Msg == 0x0021) return DefMouseActivate(hWnd, wParam, lParam, false); // WM_MOUSEACTIVATE
    if (Msg == 0x00AC) return DefNcXButtonUp(hWnd, wParam, false); // WM_NCXBUTTONUP
    if (Msg == 0x007B /* WM_CONTEXTMENU */ && s_desktop) {
        if (VirtualWindow* w = s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd); w && w->parentHandle && w->parentHandle != 0x10001u) {
            return SendMessageA((void*)(uintptr_t)w->parentHandle, Msg, (uint32_t)(uintptr_t)hWnd, (int32_t)lParam);
        }
    }
    // WM_CLOSE -> DestroyWindow
    if (Msg == 0x0010) {
        DestroyWindow((void*)hWnd);
        return 0;
    }
    
    // WM_DESTROY: real DefWindowProc does nothing. Posting WM_QUIT here ended
    // Typing of the Dead's message loop when D3DX destroyed its dummy window.
    return 0;
}

long DefWindowProcW(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    long comboResult = 0;
    if (HandleComboSizingMessage(hWnd, Msg, wParam, lParam, comboResult)) return comboResult;
    if (Msg == 0x0164 /* CB_GETCOMBOBOXINFO */)
        return GetComboBoxInfo(hWnd, (void*)(uintptr_t)lParam);
    if (Msg == 0x0157 /* CB_GETDROPPEDSTATE */) {
        auto* win = s_desktop ? s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd) : nullptr;
        if (IsComboWindow(win)) return win->comboBoxOpen;
    }
    if (Msg == 0x001F /* WM_CANCELMODE */ && s_menuCaptureOwner == (uint32_t)(uintptr_t)hWnd) {
        EndMenu();
        return 0;
    }
    if (DefaultNcCalcSize(hWnd, Msg, lParam)) return 0;
    long fontResult = 0;
    if (HandleFontMessage(hWnd, Msg, wParam, fontResult)) return fontResult;
    long mdiResult = 0;
    if (HandleMdiClientDefault(hWnd, Msg, wParam, lParam, true, mdiResult)) return mdiResult;
    long controlResult = 0;
    if (HandleControlDefault(hWnd, Msg, wParam, lParam, controlResult)) return controlResult;
    if (HandleListControlDefaultW(hWnd, Msg, wParam, lParam, controlResult)) return controlResult;
    // WM_NCCREATE must return TRUE to allow window creation to continue
    if (Msg == 0x0081) { // WM_NCCREATE
        return 1; // TRUE - continue creation
    }
    if (Msg == 0x0006) { // WM_ACTIVATE: an activated window takes the focus
        const uint32_t ah = (uint32_t)(uintptr_t)hWnd;
        if ((wParam & 0xFFFF) != 0 && s_activeWindow == ah && CanDeliverActivationNow(ah))
            FocusActivatedWindow(ah);
        return 0;
    }
    if (Msg == 0x0088) { // WM_SYNCPAINT
        RedrawWindow((void*)hWnd, nullptr, nullptr, 0x0280u /* RDW_ERASENOW | RDW_ALLCHILDREN */);
        return 0;
    }
    if (Msg == 0x0046) { // WM_WINDOWPOSCHANGING
        DefWindowPosChanging((uint32_t)(uintptr_t)hWnd, lParam, true);
        return 0;
    }
    if (Msg == 0x0047) { // WM_WINDOWPOSCHANGED
        DefWindowPosChanged((uint32_t)(uintptr_t)hWnd, lParam);
        return 0;
    }
    if (long textResult = 0; DefWindowText((uint32_t)(uintptr_t)hWnd, Msg, wParam, lParam, true, textResult))
        return textResult;
    // WM_CREATE returns 0 for success, -1 for failure
    if (Msg == 0x0001) { // WM_CREATE
        return 0; // Success
    }
    if (Msg == 0x000B) { // WM_SETREDRAW
        return DefSetRedraw(hWnd, wParam);
    }
    if (Msg == 0x000F) { // WM_PAINT
        return DefPaint(hWnd);
    }
    if (Msg == 0x0317) { // WM_PRINT
        return DefPrintWindow(hWnd, wParam, lParam, true);
    }
    if (Msg == 0x0014) { // WM_ERASEBKGND
        return DefEraseBackground((uint32_t)(uintptr_t)hWnd, true);
    }
    if (Msg == 0x0086) { // WM_NCACTIVATE
        return 1;
    }
    if (Msg == 0x00A1 && wParam == 2 && s_desktop) { // WM_NCLBUTTONDOWN HTCAPTION
        s_desktop->StartWindowDrag((uint32_t)(uintptr_t)hWnd, (int16_t)(lParam & 0xFFFF), (int16_t)((lParam >> 16) & 0xFFFF));
        return 0;
    }
    if (Msg == 0x0106 /* WM_SYSCHAR */ && (lParam & 0x20000000u) && wParam != 0x09 /* VK_TAB */ && wParam != 0x1B /* VK_ESCAPE */) {
        return SendMessageW(hWnd, 0x0112 /* WM_SYSCOMMAND */, 0xF100 /* SC_KEYMENU */, (int32_t)wParam);
    }
    if (Msg == 0x0112) return DefSysCommand(hWnd, wParam, lParam, true);
    if (Msg == 0x0084) return DefNcHitTest(hWnd, (int16_t)(lParam & 0xFFFF), (int16_t)((lParam >> 16) & 0xFFFF)); // WM_NCHITTEST
    if (Msg == 0x0021) return DefMouseActivate(hWnd, wParam, lParam, true); // WM_MOUSEACTIVATE
    if (Msg == 0x00AC) return DefNcXButtonUp(hWnd, wParam, true); // WM_NCXBUTTONUP
    if (Msg == 0x007B /* WM_CONTEXTMENU */ && s_desktop) {
        if (VirtualWindow* w = s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd); w && w->parentHandle && w->parentHandle != 0x10001u) {
            return SendMessageW((void*)(uintptr_t)w->parentHandle, Msg, (uint32_t)(uintptr_t)hWnd, (int32_t)lParam);
        }
    }
    if (Msg == 0x0010) { // WM_CLOSE
        DestroyWindow((void*)hWnd);
        return 0;
    }
    return 0;
}


int DefDlgProcImpl(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, bool wide) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* dlg = s_desktop ? s_desktop->GetWindow(handle) : nullptr;

    // Custom dialog classes (e.g., Storm's SDlgDialog) store their DLGPROC in
    // DWL_DLGPROC (ExtraBytes+4) and forward messages to DefDlgProcA rather than
    // going through DialogBoxParamA/CreateDialogParamA (s_dialogFuncs).
    if (s_dialogFuncs.count(handle) == 0 &&
        Msg != 0x0081 && Msg != 0x0083 && Msg != 0x0082 && // WM_NCCREATE, WM_NCCALCSIZE, WM_NCDESTROY
        dlg && dlg->extraBytesAddr && dlg->extraBytesSize >= 8) {
        uint32_t dlgProc = guest::rd32(dlg->extraBytesAddr + 4);
        if (dlgProc) {
            uint32_t result = guest::call(dlgProc, {handle, Msg, wParam, lParam});
            if (result != 0) {
                const bool direct = Msg == 0x0110 ||                    // WM_INITDIALOG
                                    (Msg >= 0x0132 && Msg <= 0x0138) || // WM_CTLCOLOR*
                                    Msg == 0x0039 || Msg == 0x002E ||   // WM_COMPAREITEM / WM_VKEYTOITEM
                                    Msg == 0x002F || Msg == 0x0037 ||   // WM_CHARTOITEM / WM_QUERYDRAGICON
                                    Msg == 0x0087;                      // WM_GETDLGCODE
                return direct ? (int)result : (int)GetWindowLongA((void*)(uintptr_t)handle, 0);
            }
        }
    }

    // Kept for reference, disabled on purpose: DefDlgProc does not end a dialog.
    // Modeless wizard pages (InstallShield) return FALSE for Next/Cancel and
    // advance through their own script, so ending the dialog here broke them.
    // Restore if a title needs the shortcut back.
    // if (Msg == 0x0111) { // WM_COMMAND
    //     uint32_t id = wParam & 0xFFFF;
    //     bool modeless = dlg && dlg->modelessDialog;
    //     if ((id == 1 || id == 2) && !modeless) { // IDOK or IDCANCEL
    //         EndDialog(hWnd, (int)id);
    //         return 1;
    //     }
    // }
    if (uint32_t result = 0; DialogDefaultMessage(handle, Msg, wParam, lParam, result)) return (int)result;
    return wide ? (int)DefWindowProcW(hWnd, Msg, wParam, lParam) : DefWindowProcA(hWnd, Msg, wParam, lParam);
}

int DefDlgProcA(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    return DefDlgProcImpl(hWnd, Msg, wParam, lParam, false);
}

uint32_t DefDlgProcW(void* hDlg, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    return (uint32_t)DefDlgProcImpl((HWND)hDlg, Msg, wParam, lParam, true);
}

int DefFrameProcA(HWND hWnd, void* hWndMDIClient, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    LOG_INFO << "[User32] DefFrameProcA hwnd=" << (uintptr_t)hWnd << " mdiClient=" << (uintptr_t)hWndMDIClient
              << " Msg=0x" << std::hex << Msg << std::dec << std::endl;
    return DefWindowProcA(hWnd, Msg, wParam, lParam);
}

int DefFrameProcW(HWND hWnd, void* hWndMDIClient, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    LOG_INFO << "[User32] DefFrameProcW hwnd=" << (uintptr_t)hWnd << " mdiClient=" << (uintptr_t)hWndMDIClient
              << " Msg=0x" << std::hex << Msg << std::dec << std::endl;
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void* CreateMDIWindowCommon(const void* lpClassName, const void* lpWindowName, uint32_t dwStyle,
                                   int X, int Y, int nWidth, int nHeight,
                                   void* hWndParent, void* hInstance, int lParam, bool wide) {
    if (!hWndParent) return nullptr;
    uint32_t mdiCsAddr = guest::alloc(36);
    if (!mdiCsAddr) return nullptr;
    guest::wr32(mdiCsAddr + 0, (uint32_t)(uintptr_t)lpClassName);
    guest::wr32(mdiCsAddr + 4, (uint32_t)(uintptr_t)lpWindowName);
    guest::wr32(mdiCsAddr + 8, (uint32_t)(uintptr_t)hInstance);
    guest::wr32(mdiCsAddr + 12, (uint32_t)X);
    guest::wr32(mdiCsAddr + 16, (uint32_t)Y);
    guest::wr32(mdiCsAddr + 20, (uint32_t)nWidth);
    guest::wr32(mdiCsAddr + 24, (uint32_t)nHeight);
    guest::wr32(mdiCsAddr + 28, dwStyle);
    guest::wr32(mdiCsAddr + 32, (uint32_t)lParam);
    int res = wide ? SendMessageW(hWndParent, 0x0220, 0, (int32_t)mdiCsAddr)
                   : SendMessageA(hWndParent, 0x0220, 0, (int32_t)mdiCsAddr);
    return (void*)(uintptr_t)(uint32_t)res;
}

void* CreateMDIWindowA(const char* lpClassName, const char* lpWindowName, uint32_t dwStyle,
                                              int X, int Y, int nWidth, int nHeight,
                                              void* hWndParent, void* hInstance, int lParam) {
    return CreateMDIWindowCommon(lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight, hWndParent, hInstance, lParam, false);
}

void* CreateMDIWindowW(const wchar_t* lpClassName, const wchar_t* lpWindowName, uint32_t dwStyle,
                                              int X, int Y, int nWidth, int nHeight,
                                              void* hWndParent, void* hInstance, int lParam) {
    return CreateMDIWindowCommon(lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight, hWndParent, hInstance, lParam, true);
}

int DefMDIChildProcA(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    LOG_INFO << "[User32] DefMDIChildProcA hwnd=" << (uintptr_t)hWnd
              << " Msg=0x" << std::hex << Msg << std::dec << std::endl;
    if (HandleMdiChildActivation(hWnd, Msg)) return 0;
    if (Msg == 0x0024 && lParam && s_desktop) { // WM_GETMINMAXINFO
        if (VirtualWindow* win = s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd)) {
            int32_t maxSX = 0, maxSY = 0, maxPX = 0, maxPY = 0;
            FillMdiChildMinMaxInfo(win, &maxSX, &maxSY, &maxPX, &maxPY);
            if (maxSX > 0 && guest::ptr((uintptr_t)lParam + 23)) {
                guest::wr32(lParam + 8, (uint32_t)maxSX);
                guest::wr32(lParam + 12, (uint32_t)maxSY);
                guest::wr32(lParam + 16, (uint32_t)maxPX);
                guest::wr32(lParam + 20, (uint32_t)maxPY);
                return 0;
            }
        }
    }
    return DefWindowProcA(hWnd, Msg, wParam, lParam);
}

int DefMDIChildProcW(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    LOG_INFO << "[User32] DefMDIChildProcW hwnd=" << (uintptr_t)hWnd
              << " Msg=0x" << std::hex << Msg << std::dec << std::endl;
    if (HandleMdiChildActivation(hWnd, Msg)) return 0;
    if (Msg == 0x0024 && lParam && s_desktop) { // WM_GETMINMAXINFO
        if (VirtualWindow* win = s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd)) {
            int32_t maxSX = 0, maxSY = 0, maxPX = 0, maxPY = 0;
            FillMdiChildMinMaxInfo(win, &maxSX, &maxSY, &maxPX, &maxPY);
            if (maxSX > 0 && guest::ptr((uintptr_t)lParam + 23)) {
                guest::wr32(lParam + 8, (uint32_t)maxSX);
                guest::wr32(lParam + 12, (uint32_t)maxSY);
                guest::wr32(lParam + 16, (uint32_t)maxPX);
                guest::wr32(lParam + 20, (uint32_t)maxPY);
                return 0;
            }
        }
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

uint32_t CallWindowProcA(void* lpPrevWndFunc, void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    if (!lpPrevWndFunc) return 0;

    // Some apps pass internal sentinel values that indicate default processing.
    uintptr_t prev = (uintptr_t)lpPrevWndFunc;
    if (prev == kDialogWndProcSentinel) {
        uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
        for (auto it = g_dialogSubclassCalls.rbegin(); it != g_dialogSubclassCalls.rend(); ++it)
            if (it->hwnd == hwnd && it->msg == Msg) { it->chained = true; break; }
        auto it = s_dialogFuncs.find(hwnd);
        if (it == s_dialogFuncs.end() || !it->second) {
            return (uint32_t)DefDlgProcA((HWND)hWnd, Msg, wParam, lParam);
        }

        uint32_t result = guest::call(it->second, {hwnd, Msg, wParam, lParam});
        if (result == 0) {
            return (uint32_t)DefDlgProcA((HWND)hWnd, Msg, wParam, lParam);
        }
        return result;
    }
    if (prev == 0xFFFFFFFFu || prev == 0xFFFFFFFEu || prev == GetSystemControlWndProc()) {
        if (Msg == 0x000F) {
            NotePaintForwarded((uint32_t)(uintptr_t)hWnd);
            QueryStaticCtlColor((uint32_t)(uintptr_t)hWnd);
            // The Button class's WM_PAINT asks the parent for its colours.
            const uint32_t ph = (uint32_t)(uintptr_t)hWnd;
            Desktop* pd = GetDesktop();
            if (VirtualWindow* pw = pd ? pd->GetWindow(ph) : nullptr; IsButtonClassWindow(pw) && !wParam)
                ButtonQueryParentColor(ph, pw);
        }
        if (Msg == 0x000F && (PaintOwnerDrawButton((uint32_t)(uintptr_t)hWnd, true) ||
                              PaintOwnerDrawListBox((uint32_t)(uintptr_t)hWnd) ||
                              PaintPushButtonForDirectDraw((uint32_t)(uintptr_t)hWnd) ||
                              PaintEditForDirectDraw((uint32_t)(uintptr_t)hWnd))) return 0; // WM_PAINT
        if ((Msg == 0x00B0 || Msg == 0x00B1 || Msg == 0x00B7 || Msg == 0x00C5) ||
            ((Msg == 0x0100 || Msg == 0x0102 || Msg == 0x0087) && IsHostEditWindow((uint32_t)(uintptr_t)hWnd)))
            return (uint32_t)EditWndProc((uint32_t)(uintptr_t)hWnd, Msg, wParam, lParam);
        if (Msg == 0x0201 || Msg == 0x0202) { // WM_LBUTTONDOWN / WM_LBUTTONUP
            // What the Button class does for a BS_OWNERDRAW window that superclasses it:
            // press on down, and on up over the button tell the parent with BN_CLICKED.
            Desktop* desktop = GetDesktop();
            VirtualWindow* win = desktop ? desktop->GetWindow((uint32_t)(uintptr_t)hWnd) : nullptr;
            if (win && win->parentHandle != 0 && (win->style & 0xF) == 0xB && win->enabled) {
                if (Msg == 0x0201) {
                    win->buttonPressed = true;
                    win->needsRepaint = true;
                } else if (win->buttonPressed) {
                    win->buttonPressed = false;
                    win->needsRepaint = true;
                    const int x = (int16_t)(lParam & 0xFFFF);
                    const int y = (int16_t)((lParam >> 16) & 0xFFFF);
                    // The desktop already sends BN_CLICKED for built-in button
                    // classes without a guest class proc, including when
                    // their procedure is subclassed. A superclassed button
                    // (guestClassProc) receives raw mouse clicks instead and
                    // needs BN_CLICKED here.
                    if ((win->guestClassProc || !IsOwnerDrawButton(win)) &&
                        x >= 0 && x < win->rect.w && y >= 0 && y < win->rect.h)
                        PushMessage(win->parentHandle, 0x0111, win->controlId & 0xFFFF,
                                               (uint32_t)(uintptr_t)hWnd); // WM_COMMAND, BN_CLICKED
                }
                return 0;
            }
        }
        return (uint32_t)DefWindowProcA((HWND)hWnd, Msg, wParam, lParam);
    }

    if (Msg == 0x0200 || Msg == 0x0201 || Msg == 0x0202) {
        int mx = (int16_t)(lParam & 0xFFFF);
        int my = (int16_t)((lParam >> 16) & 0xFFFF);
        LOG_INFO << "[User32] CallWindowProcA target=0x" << std::hex << (uintptr_t)lpPrevWndFunc
                  << std::dec << " hwnd=" << std::hex << (uintptr_t)hWnd << std::dec
                  << " msg=0x" << std::hex << Msg << std::dec
                  << " x=" << mx << " y=" << my << std::endl;
    } else {
        // Non-mouse CallWindowProcA calls are logged at lower frequency
        static uint32_t s_lastCallWndProcLog = 0;
        uint32_t now = SDL_GetTicks();
        if (now - s_lastCallWndProcLog >= 1000) {
            LOG_INFO << "[User32] CallWindowProcA target=0x" << std::hex << (uintptr_t)lpPrevWndFunc
                      << std::dec << " hwnd=" << std::hex << (uintptr_t)hWnd << std::dec
                      << " msg=0x" << std::hex << Msg << std::dec << std::endl;
            s_lastCallWndProcLog = now;
        }
    }
    return guest::call((uintptr_t)lpPrevWndFunc, {(uint32_t)(uintptr_t)hWnd, Msg, wParam, lParam});
}

void* CallWindowProcW(void* lpPrevWndFunc, void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    if (!lpPrevWndFunc) return 0;
    if ((uintptr_t)lpPrevWndFunc == kDialogWndProcSentinel) {
        return (void*)(uintptr_t)CallWindowProcA(lpPrevWndFunc, hWnd, Msg, wParam, lParam);
    }
    if ((uintptr_t)lpPrevWndFunc == 0xFFFFFFFFu || (uintptr_t)lpPrevWndFunc == 0xFFFFFFFEu ||
        (uintptr_t)lpPrevWndFunc == GetSystemControlWndProc()) {
        if (Msg == 0x000F) {
            NotePaintForwarded((uint32_t)(uintptr_t)hWnd);
            QueryStaticCtlColor((uint32_t)(uintptr_t)hWnd);
            // The Button class's WM_PAINT asks the parent for its colours.
            const uint32_t ph = (uint32_t)(uintptr_t)hWnd;
            Desktop* pd = GetDesktop();
            if (VirtualWindow* pw = pd ? pd->GetWindow(ph) : nullptr; IsButtonClassWindow(pw))
                ButtonQueryParentColor(ph, pw);
        }
        if (Msg == 0x000F && PaintEditForDirectDraw((uint32_t)(uintptr_t)hWnd)) return 0;
        if ((Msg == 0x00B0 || Msg == 0x00B1 || Msg == 0x00B7 || Msg == 0x00C5) ||
            ((Msg == 0x0100 || Msg == 0x0102 || Msg == 0x0087) && IsHostEditWindow((uint32_t)(uintptr_t)hWnd)))
            return (void*)(uintptr_t)(uint32_t)EditWndProc((uint32_t)(uintptr_t)hWnd, Msg, wParam, lParam);
        return (void*)(uintptr_t)(uint32_t)DefWindowProcW((HWND)hWnd, Msg, wParam, lParam);
    }
    return (void*)(uintptr_t)guest::call((uintptr_t)lpPrevWndFunc, {(uint32_t)(uintptr_t)hWnd, Msg, wParam, lParam});
}

uint32_t GetWindowProc(uint32_t hwnd) {
    if (!s_desktop) return 0;

    // 1. Check for subclassed WndProc in window storage first.
    // Dialogs often install a CBT-time subclass with GWL_WNDPROC and still
    // expect the original dialog proc to remain available via CallWindowProc.
    // A subclass restored to the control sentinel means "host default" again.
    const uint32_t sysCtrlProc = GetSystemControlWndProc();
    auto isGuestProc = [sysCtrlProc](long proc) {
        return proc != 0 && (uint32_t)proc != kControlWndProcSentinel &&
               (uint32_t)proc != (uint32_t)kDialogWndProcSentinel &&
               (uint32_t)proc != 0xFFFFFFFEu && (uint32_t)proc != sysCtrlProc;
    };
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (win) {
        auto it = win->windowLongValues.find(-4); // GWL_WNDPROC
        if (it != win->windowLongValues.end() && isGuestProc(it->second)) {
            return (uint32_t)it->second;
        }
    }

    // 2. Fallback to storage in s_windowLongs map
    if (s_windowLongs.count(hwnd)) {
        auto it = s_windowLongs[hwnd].find(-4);
        if (it != s_windowLongs[hwnd].end() && isGuestProc(it->second)) {
            return (uint32_t)it->second;
        }
    }

    // 3. Default to class WndProc
    if (s_windowToClass.count(hwnd)) {
        uint16_t atom = s_windowToClass[hwnd];
        if (s_windowClasses.count(atom)) {
            // A class that superclasses a built-in control saved the control
            // sentinel from GetClassInfo as its own proc: host default handling.
            const uint32_t proc = s_windowClasses[atom].lpfnWndProc;
            return isGuestProc((long)proc) ? proc : 0;
        }
    }

    return 0;
}
long GetWindowLongA(void* hWnd, int nIndex) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (handle == 0) handle = ResolveTopLevelWindow(false);
    LOG_INFO << "[User32] GetWindowLongA HWND=" << handle << " nIndex=" << nIndex << std::endl;

    // 32-bit guest DWL_DLGPROC is 4 (host DWLP_DLGPROC is 8 on 64-bit, which collides with DWL_USER).
    constexpr int kGuestDwlDlgProc = 4;
    if (nIndex == kGuestDwlDlgProc && s_dialogFuncs.count(handle)) {
        uint32_t dlgProc = s_dialogFuncs[handle];
        LOG_INFO << "  -> Returning DWL_DLGPROC: 0x" << std::hex << dlgProc << std::dec << std::endl;
        return (long)dlgProc;
    }
    
    // Check unified storage first!
    if (s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow(handle);
        if (win) {
            // Check for extra window bytes (positive indices)
            if (nIndex >= 0) {
                 EnsureDialogExtraBytes(win, handle);
                 if (win->extraBytesAddr && (uint32_t)nIndex < win->extraBytesSize) {
                     {
                         // Read 32-bit value from guest memory
                         uint32_t val = guest::rd32(win->extraBytesAddr + nIndex);
                         LOG_INFO << "  -> ExtraBytes[" << nIndex << "] = 0x" << std::hex << val << std::dec << std::endl;
                         return (long)val;
                     }
                 } else {
                     LOG_ERROR << "  -> Invalid extra bytes access: Index=" << nIndex << " Size=" << win->extraBytesSize << std::endl;
                     guest::set_last_error(1413); // ERROR_INVALID_INDEX
                     return 0;
                 }
            }

            // GWL_STYLE / GWL_EXSTYLE / GWL_ID / GWL_USERDATA / GWLP_HWNDPARENT / GWL_WNDPROC
            // live in dedicated VirtualWindow fields (and style/extStyle are normalized by
            // ClassicNc), so resolve them before windowLongValues.
            if (nIndex == -16) return (long)win->style;
            if (nIndex == -20) return (long)win->extStyle;
            if (nIndex == -12) return (long)win->controlId;
            if (nIndex == -21) return (long)win->userData;
            if (nIndex == -8) return (long)(win->parentHandle ? win->parentHandle : win->ownerHandle);
            if (nIndex == -4) {
                uint32_t proc = GetWindowProc(handle);
                if (proc == 0 && IsDialogWindowHandle(handle)) {
                    proc = (uint32_t)kDialogWndProcSentinel;
                } else if (proc == 0 && IsSystemControlWindow(handle)) {
                    proc = GetSystemControlWndProc();
                }
                LOG_INFO << "  -> Returning WndProc: 0x" << std::hex << proc << std::dec << std::endl;
                return (long)proc;
            }

            auto it = win->windowLongValues.find(nIndex);
            if (it != win->windowLongValues.end()) {
                if (nIndex == -6 && it->second == 0) {
                    return (long)(uintptr_t)GetModuleHandleA(nullptr);
                }
                LOG_INFO << "  -> Found in storage: 0x" << std::hex << it->second << std::dec << std::endl;
                return it->second;
            }
            if (nIndex == -6) {
                return (long)(uintptr_t)GetModuleHandleA(nullptr);
            }
        }
    }
    
    if (s_windowLongs.count(handle) && s_windowLongs[handle].count(nIndex)) {
        return s_windowLongs[handle][nIndex];
    }
    
    // GWL_STYLE
    if (nIndex == -16) {
        if (s_desktop) {
            VirtualWindow* win = s_desktop->GetWindow(handle);
            if (win) return win->style;
        }
    }
    // GWL_EXSTYLE
    if (nIndex == -20) {
         if (s_desktop) {
            VirtualWindow* win = s_desktop->GetWindow(handle);
            if (win) return win->extStyle;
        }
    }
    // GWL_ID
    if (nIndex == -12) {
        if (s_desktop) {
            VirtualWindow* win = s_desktop->GetWindow(handle);
            if (win) return (long)win->controlId;
        }
    }
    // GWL_USERDATA
    if (nIndex == -21) {
        if (s_desktop) {
             VirtualWindow* win = s_desktop->GetWindow(handle);
             if (win) return (long)win->userData;
        }
    }
    // GWLP_HWNDPARENT: the parent of a child window, the owner of a top-level one.
    if (nIndex == -8) {
        if (VirtualWindow* win = s_desktop ? s_desktop->GetWindow(handle) : nullptr)
            return (long)(win->parentHandle ? win->parentHandle : win->ownerHandle);
        return 0;
    }
    // GWL_WNDPROC
    if (nIndex == -4) {
        uint32_t proc = GetWindowProc(handle);
        if (proc == 0 && IsDialogWindowHandle(handle)) {
            proc = (uint32_t)kDialogWndProcSentinel;
        } else if (proc == 0 && IsSystemControlWindow(handle)) {
            proc = GetSystemControlWndProc();
        }
        LOG_INFO << "  -> Returning WndProc: 0x" << std::hex << proc << std::dec << std::endl;
        return (long)proc;
    }
    
    LOG_INFO << "  -> Not found, returning 0" << std::endl;
    return 0;
}

long GetWindowLongW(void* hWnd, int nIndex) {
    return GetWindowLongA(hWnd, nIndex);
}

long GetWindowLongPtrW(void* hWnd, int nIndex) {
    return GetWindowLongA(hWnd, nIndex);
}

long SetWindowLongA(void* hWnd, int nIndex, int32_t dwNewLong) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (handle == 0) handle = ResolveTopLevelWindow(false);
    if (!s_desktop) return 0;

    // 32-bit guest DWL_DLGPROC is 4 (host DWLP_DLGPROC is 8 on 64-bit, which collides with DWL_USER).
    constexpr int kGuestDwlDlgProc = 4;
    if (nIndex == kGuestDwlDlgProc && IsDialogWindowHandle(handle)) {
        long oldVal = s_dialogFuncs.count(handle) ? (long)s_dialogFuncs[handle] : 0;
        s_dialogFuncs[handle] = (uint32_t)dwNewLong;
        LOG_INFO << "[User32] SetWindowLongA DWL_DLGPROC: HWND=" << handle
                 << " old=0x" << std::hex << oldVal
                 << " new=0x" << dwNewLong << std::dec << std::endl;
        return oldVal;
    }
    
    VirtualWindow* win = s_desktop->GetWindow(handle);
    long oldVal = 0;
    
    // GWLP_HWNDPARENT changes a structural child's parent; for a window on
    // the desktop it changes the owner, retaining the exact supplied handle.
    if (win && nIndex == -8) {
        if (win->parentHandle && win->parentHandle != 0x10001u)
            return (long)(uintptr_t)SetParent(hWnd, (void*)(uintptr_t)(uint32_t)dwNewLong);
        oldVal = (long)win->ownerHandle;
        const uint32_t owner = (uint32_t)dwNewLong;
        std::set<uint32_t> seen;
        for (uint32_t p = owner; p; ) {
            if (p == handle || !seen.insert(p).second) {
                guest::set_last_error(87); // ERROR_INVALID_PARAMETER: owner cycle
                return 0;
            }
            if (p == 0x10001u || p == 0xFFF1u) break;
            const VirtualWindow* ow = s_desktop->GetWindow(p);
            if (!ow) {
                guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
                return 0;
            }
            p = ow->ownerHandle;
        }
        win->ownerHandle = owner;
        return oldVal;
    }

    // Check win storage first if available
    if (win) {
        // Handle Extra Window Bytes (positive indices)
        if (nIndex >= 0) {
            EnsureDialogExtraBytes(win, handle);
            if (win->extraBytesAddr && (uint32_t)nIndex < win->extraBytesSize) {
                {
                    // Read old value first
                    oldVal = (long)guest::rd32(win->extraBytesAddr + nIndex);
                    // Write new value
                    guest::wr32(win->extraBytesAddr + nIndex, (uint32_t)dwNewLong);
                    
                    LOG_INFO << "[User32] SetWindowLongA (ExtraBytes) HWND=" << handle << " Offset=" << nIndex 
                             << " Val=" << std::hex << dwNewLong << " (was " << oldVal << ")" << std::dec << std::endl;
                    return oldVal;
                }
            } else {
                 LOG_ERROR << "[User32] SetWindowLongA: Invalid extra bytes access HWND=" << handle << " Index=" << nIndex << std::endl;
                 guest::set_last_error(1413); // ERROR_INVALID_INDEX
                 return 0; // Fail
            }
        }

        auto it = win->windowLongValues.find(nIndex);
        if (it != win->windowLongValues.end()) {
            oldVal = it->second;
        } else {
            if (nIndex == -4) {
                if (s_dialogFuncs.count(handle)) {
                    oldVal = (long)kDialogWndProcSentinel;
                } else {
                    oldVal = (long)GetWindowProc(handle);
                    if (oldVal == 0 && IsSystemControlWindow(handle)) {
                        oldVal = (long)GetSystemControlWndProc();
                    } else if (oldVal == 0 && IsDialogWindowHandle(handle)) {
                        // Host-owned dialog (property sheet frame): chain to DefDlgProc.
                        oldVal = (long)kDialogWndProcSentinel;
                    }
                }
            }
        }
        win->windowLongValues[nIndex] = dwNewLong;

        // Handle GWL_USERDATA
        if (nIndex == -21) {
            oldVal = (long)win->userData;
            win->userData = (uint32_t)dwNewLong;
        }
        
        if (nIndex == -16 || nIndex == -20) {
            const uint32_t prevStyle = (nIndex == -16) ? win->style : win->extStyle;
            oldVal = (long)prevStyle;
            uint32_t newStyle = (uint32_t)dwNewLong;
            static thread_local int s_styleDepth = 0;
            static thread_local std::vector<uint32_t> s_styleStructs;
            uint32_t ssAddr = 0;
            if (s_styleDepth < 16) {
                if ((int)s_styleStructs.size() <= s_styleDepth) {
                    if (uint32_t a = guest::alloc(8)) s_styleStructs.push_back(a);
                }
                if (s_styleDepth < (int)s_styleStructs.size()) ssAddr = s_styleStructs[s_styleDepth];
            }
            ++s_styleDepth;
            if (ssAddr) {
                guest::wr32(ssAddr + 0, prevStyle);
                guest::wr32(ssAddr + 4, newStyle);
                SendMessageA(hWnd, 0x007C /* WM_STYLECHANGING */, (uint32_t)nIndex, (int32_t)ssAddr);
                newStyle = guest::rd32(ssAddr + 4);
                win = s_desktop->GetWindow(handle);
            }
            if (win) {
                if (nIndex == -16) {
                    if ((newStyle & (ClassicNc::kWsChild | ClassicNc::kWsPopup)) != ClassicNc::kWsChild)
                        newStyle |= ClassicNc::kWsClipSiblings;
                    win->style = newStyle;
                    win->extStyle = ClassicNc::WindowEdge(newStyle, win->extStyle);
                    if ((prevStyle ^ newStyle) & 0x10000000u) {
                        const bool nowVisible = (newStyle & 0x10000000u) != 0;
                        win->guestShown = nowVisible;
                        win->visible = nowVisible;
                    }
                } else {
                    if (newStyle == 0xffffffdfu && win->className == "MCIWndClass" &&
                        GetInstance() && GetInstance()->GetGameSettings().fixMciWindowRtl)
                        newStyle &= ~0x00400000u; // WS_EX_LAYOUTRTL
                    win->extStyle = ClassicNc::WindowEdge(win->style, newStyle);
                    if (IsShellWindowHandle(handle)) win->extStyle &= ~0x8u;
                }
            }
            if (ssAddr) {
                guest::wr32(ssAddr + 0, prevStyle);
                guest::wr32(ssAddr + 4, newStyle);
                SendMessageA(hWnd, 0x007D /* WM_STYLECHANGED */, (uint32_t)nIndex, (int32_t)ssAddr);
            }
            --s_styleDepth;
        }
        if (nIndex == -12) win->controlId = (uint32_t)dwNewLong;
    } else {
        // Fallback to static map
        if (s_windowLongs.count(handle) && s_windowLongs[handle].count(nIndex)) {
            oldVal = s_windowLongs[handle][nIndex];
        }
        s_windowLongs[handle][nIndex] = dwNewLong;
    }
    
    if (nIndex == -4) { // GWL_WNDPROC
        LOG_INFO << "[User32] SetWindowLongA subclass: HWND=" << handle
                 << " oldWndProc=0x" << std::hex << oldVal
                 << " newWndProc=0x" << dwNewLong << std::dec << std::endl;
    } else {
        LOG_INFO << "[User32] SetWindowLongA HWND=" << handle << " nIndex=" << nIndex 
                 << " value=0x" << std::hex << dwNewLong << " (was 0x" << oldVal << ")" << std::dec << std::endl;
    }
    return oldVal;
}

long SetWindowLongW(void* hWnd, int nIndex, int32_t dwNewLong) {
    // Delegate to SetWindowLongPtrW
    return SetWindowLongPtrW(hWnd, nIndex, dwNewLong);
}

long SetWindowLongPtrW(void* hWnd, int nIndex, int32_t dwNewLong) {
    return SetWindowLongA(hWnd, nIndex, dwNewLong);
}

// The negative indexes GetWindowWord/SetWindowWord take on XP-era Windows: the
// 16-bit GWW_ID/GWW_HINSTANCE/GWW_HWNDPARENT, plus GWLP_USERDATA's low word as
// later Windows allows. Anything else, a pointer-sized field such as
// GWLP_WNDPROC included, fails ERROR_INVALID_INDEX: win.c's
// SetWindowWord(GWLP_WNDPROC, 0xbeef) used to replace the window procedure.
static bool IsWindowWordIndex(int nIndex) {
    return nIndex >= 0 || nIndex == -6 /* GWW_HINSTANCE */ || nIndex == -8 /* GWW_HWNDPARENT */ ||
           nIndex == -12 /* GWW_ID */ || nIndex == -21 /* GWLP_USERDATA */;
}

uint16_t GetWindowWord(void* hWnd, int nIndex) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (handle == 0) handle = ResolveTopLevelWindow(false);
    LOG_INFO << "[User32] GetWindowWord HWND=" << handle << " nIndex=" << nIndex << std::endl;

    if (!IsWindowWordIndex(nIndex)) {
        guest::set_last_error(1413); // ERROR_INVALID_INDEX
        return 0;
    }
    if (s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow(handle);
        if (win && nIndex >= 0) {
            // Read 16-bit value from per-window extra bytes
            if (win->extraBytesAddr && (uint32_t)(nIndex + 2) <= win->extraBytesSize) {
                uint8_t* ptr = guest::ptr(win->extraBytesAddr + nIndex);
                if (ptr) {
                    uint16_t val = 0;
                    memcpy(&val, ptr, sizeof(val));
                    LOG_INFO << "  -> ExtraBytes[" << nIndex << "] = 0x" << std::hex << val << std::dec << std::endl;
                    return val;
                }
            }
            guest::set_last_error(1413); // ERROR_INVALID_INDEX
            return 0;
        }
    }

    // GWW_HINSTANCE/GWW_HWNDPARENT/GWW_ID/GWLP_USERDATA: the long's low word.
    return (uint16_t)(GetWindowLongA(hWnd, nIndex) & 0xFFFF);
}

uint16_t SetWindowWord(void* hWnd, int nIndex, uint16_t wNewWord) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (handle == 0) handle = ResolveTopLevelWindow(false);
    LOG_INFO << "[User32] SetWindowWord HWND=" << handle << " nIndex=" << nIndex
             << " value=0x" << std::hex << wNewWord << std::dec << std::endl;

    if (!IsWindowWordIndex(nIndex)) {
        guest::set_last_error(1413); // ERROR_INVALID_INDEX
        return 0;
    }
    if (s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow(handle);
        if (win && nIndex >= 0) {
            if (win->extraBytesAddr && (uint32_t)(nIndex + 2) <= win->extraBytesSize) {
                uint8_t* ptr = guest::ptr(win->extraBytesAddr + nIndex);
                if (ptr) {
                    uint16_t old = 0;
                    memcpy(&old, ptr, sizeof(old));
                    memcpy(ptr, &wNewWord, sizeof(wNewWord));
                    return old;
                }
            }
            guest::set_last_error(1413); // ERROR_INVALID_INDEX
            return 0;
        }
    }

    // GWLP_USERDATA keeps its high word; the 16-bit GWW_* fields take the word.
    const uint32_t oldLong = (uint32_t)GetWindowLongA(hWnd, nIndex);
    const uint32_t newLong = nIndex == -21 ? ((oldLong & 0xFFFF0000u) | wNewWord) : (uint32_t)wNewWord;
    SetWindowLongA(hWnd, nIndex, (long)newLong);
    return (uint16_t)(oldLong & 0xFFFF);
}
} // namespace User32
