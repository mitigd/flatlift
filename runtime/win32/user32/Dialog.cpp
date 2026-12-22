// Description: Dialog box creation, management, and control APIs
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

namespace User32 {
static std::unordered_map<uint32_t, int> s_dialogResults;


static std::wstring ReadDlgTemplateString(uint8_t*& ptr) {
    uint16_t first = *(uint16_t*)ptr;
    if (first == 0xFFFF) {
        ptr += 2;
        uint16_t id = *(uint16_t*)ptr;
        ptr += 2;
        
        // Handle both 0x008x (DLGTEMPLATE) and 0x808x (DLGTEMPLATEEX) style ordinals
        uint16_t baseId = id & 0x7FFF;
        if (baseId == 0x0080) return L"Button";
        if (baseId == 0x0081) return L"Edit";
        if (baseId == 0x0082) return L"Static";
        if (baseId == 0x0083) return L"ListBox";
        if (baseId == 0x0084) return L"ScrollBar";
        if (baseId == 0x0085) return L"ComboBox";
        
        return L"atom:" + std::to_wstring(id);
    }
    if (first == 0x0000) {
        ptr += 2;
        return L"";
    }
    // Templates are UTF-16; wchar_t is 4 bytes on Linux, so widen per unit.
    const uint16_t* wp = (const uint16_t*)ptr;
    size_t len = 0;
    while (wp[len] != 0) len++;
    ptr += (len + 1) * 2;
    return std::wstring(wp, wp + len);
}

static bool TryResolveOrdinalString(void* hInstance, const std::wstring& in, std::wstring& out) {
    if (in.rfind(L"Ordinal_", 0) != 0) return false;
    uint16_t id = (uint16_t)std::stoi(in.substr(8));
    std::string modulePath = guest::image_path(hInstance);
    std::string s;
    if (ResourceManager::LoadStringResource(modulePath, id, s)) {
        out = std::wstring(s.begin(), s.end());
        return true;
    }
    return false;
}

// DS_SETFONT: real Windows creates an HFONT from the template, sends it to every
// control, and DefDlgProc answers WM_GETFONT with it. InstallShield's Setup.exe
// aborts its WM_INITDIALOG work (product-name substitution, bitmap) on NULL.
static uint32_t CreateDialogTemplateFont(uint16_t pointSize, uint16_t weight, bool italic,
                                         uint8_t charSet, const std::wstring& faceName) {
    if (pointSize == 0x7FFF) return 0; // DS_SHELLFONT sentinel without a size; use system font

    Gdi32::LogFontW lf;
    lf.faceName = faceName;
    // Some Win16 apps (e.g. Tetris Classic) patch DLGTEMPLATE.pointSize with a
    // negative int16_t pixel height (like LOGFONT.lfHeight) at runtime.
    const int16_t signedSize = (int16_t)pointSize;
    lf.height = (signedSize < 0) ? (int32_t)signedSize : -((pointSize * 96 + 36) / 72); // points -> pixels at 96 DPI
    lf.weight = weight ? weight : 400;
    lf.italic = italic ? 1 : 0;
    lf.charSet = charSet;
    uint32_t handle = CreateFontObject(lf);
    return handle;
}

// A dialog's base units: the System font's 8x16 without DS_SETFONT, otherwise
// the template font's average character width over the alphabet (rounded) and
// its tmHeight. MS Sans Serif 8 gives 6x13, so a template with it is smaller
// than one in the System font.
static void ComputeDialogBaseUnits(uint32_t dlgFont, int& baseX, int& baseY) {
    baseX = 8;
    baseY = 16;
    Gdi32::LogFontW lf;
    if (dlgFont && GetFontLogFont(dlgFont, lf)) {
        int w = 0, h = 0;
        if (EngineTextSize(lf, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", w, h) &&
            w > 0 && h > 0) {
            baseX = std::max(1, (w / 26 + 1) / 2);
            baseY = h;
        }
    }
}

// Dialog units to pixels, rounded as MulDiv rounds (half away from zero).
static int DluToPixels(int v, int base, int div) {
    const int64_t n = (int64_t)v * base;
    return (int)((n >= 0 ? n + div / 2 : n - div / 2) / div);
}

// Each dialog's base units, for MapDialogRect.
static std::unordered_map<uint32_t, std::pair<int, int>> s_dialogBaseUnits;

// The window size for a template's client size: XP sizes the dialog with
// AdjustWindowRectEx on its final styles, so a child dialog without a border
// or caption is exactly the template's size.
static void DialogWindowSize(uint32_t style, uint32_t extStyle, int cw, int ch, int& w, int& h) {
    const ClassicNc::Insets in = ClassicNc::AdjustInsets(style, extStyle, false);
    w = cw + in.left + in.right;
    h = ch + in.top + in.bottom;
}

static void ApplyDialogTemplateFont(uint32_t hDlg, uint32_t hFont) {
    if (!hFont || !s_desktop) return;
    VirtualWindow* dlg = s_desktop->GetWindow(hDlg);
    if (!dlg) return;
    SetWindowFontHandle(dlg, hFont);
    if (GetDialogProc(hDlg)) {
        const uint32_t wndProc = GetWindowProc(hDlg);
        if (wndProc && wndProc < 0xF0000000u) {
            guest::call(wndProc, {hDlg, 0x0030 /* WM_SETFONT */, hFont, 0});
        } else {
            SendMessageA((void*)(uintptr_t)hDlg, 0x0030 /* WM_SETFONT */, hFont, 0);
        }
    }
    if (!s_desktop || !s_desktop->IsWindowOpen(hDlg)) return;
    dlg = s_desktop->GetWindow(hDlg);
    const std::vector<uint32_t> children = dlg ? dlg->children : std::vector<uint32_t>{};
    for (uint32_t child : children) {
        VirtualWindow* ctl = s_desktop->GetWindow(child);
        if (!ctl) continue;
        SetWindowFontHandle(ctl, hFont);
        // A control with a guest window procedure keeps its own font (WM_SETFONT).
        if (ctl->guestClassProc)
            SendMessageA((void*)(uintptr_t)child, 0x0030 /* WM_SETFONT */, hFont, 0);
    }
}

// ============================================================
// Dialog manager: keyboard navigation and the default push button.
//
// Tab and group order run over the dialog's controls in Z order. A child with
// WS_EX_CONTROLPARENT (visible and enabled) is not a control itself: its own
// children take its place in the order, recursively. WS_GROUP starts a group,
// and the order wraps from the last control to the first without ending one.
// ============================================================
namespace {

constexpr uint32_t kWsVisible = 0x10000000u, kWsDisabled = 0x08000000u;
constexpr uint32_t kWsGroup = 0x00020000u, kWsTabStop = 0x00010000u;
constexpr uint32_t kWsExControlParent = 0x00010000u;
constexpr uint32_t kDlgcWantArrows = 0x0001u, kDlgcWantTab = 0x0002u, kDlgcWantMessage = 0x0004u;
constexpr uint32_t kDlgcHasSetSel = 0x0008u, kDlgcDefPushButton = 0x0010u, kDlgcUndefPushButton = 0x0020u;
constexpr uint32_t kDcHasDefId = 0x534Bu;

uint32_t DlgStyle(uint32_t h) { return (uint32_t)GetWindowLongA((void*)(uintptr_t)h, -16); }
uint32_t DlgExStyle(uint32_t h) { return (uint32_t)GetWindowLongA((void*)(uintptr_t)h, -20); }
uint32_t DlgFirstChild(uint32_t h) { return (uint32_t)(uintptr_t)GetWindow((void*)(uintptr_t)h, 5); }
uint32_t DlgNextSibling(uint32_t h) { return (uint32_t)(uintptr_t)GetWindow((void*)(uintptr_t)h, 2); }
uint32_t DlgParentOf(uint32_t h) {
    VirtualWindow* w = s_desktop ? s_desktop->GetWindow(h) : nullptr;
    return w ? w->parentHandle : 0;
}
bool DlgVisibleEnabled(uint32_t h) { return (DlgStyle(h) & (kWsVisible | kWsDisabled)) == kWsVisible; }

bool DlgIsDescendant(uint32_t ancestor, uint32_t h) {
    for (uint32_t p = h ? DlgParentOf(h) : 0, guard = 0; p && guard < 256; p = DlgParentOf(p), ++guard)
        if (p == ancestor) return true;
    return false;
}

uint32_t DlgCode(uint32_t h, uint32_t wParam = 0, uint32_t msgAddr = 0) {
    return (uint32_t)SendMessageA((void*)(uintptr_t)h, 0x0087 /* WM_GETDLGCODE */, wParam, (int32_t)msgAddr);
}

// The controls of `container` in tab order. `keep` (a control the caller starts
// from) is listed itself, and the containers holding it are always entered.
void DlgCollectControls(uint32_t container, uint32_t keep, std::vector<uint32_t>& out, int depth = 0) {
    if (depth > 32) return;
    for (uint32_t c = DlgFirstChild(container), guard = 0; c && guard < 4096; c = DlgNextSibling(c), ++guard) {
        const bool enter = c != keep && (DlgExStyle(c) & kWsExControlParent) && DlgFirstChild(c) &&
                           (DlgVisibleEnabled(c) || DlgIsDescendant(c, keep));
        if (enter) DlgCollectControls(c, keep, out, depth + 1);
        else out.push_back(c);
    }
}

// Where a search from `ctl` runs: the dialog, or for a control inside nested
// WS_EX_CONTROLPARENT windows below a child dialog without that style, the
// outermost of those containers' parent.
uint32_t DlgSearchRoot(uint32_t hDlg, uint32_t ctl) {
    uint32_t p = DlgParentOf(ctl);
    while (p && p != hDlg && (DlgExStyle(p) & kWsExControlParent)) p = DlgParentOf(p);
    return p ? p : hDlg;
}

uint32_t DlgNextItem(uint32_t hDlg, uint32_t ctl, bool previous, bool tab) {
    if (!s_desktop || !s_desktop->GetWindow(hDlg)) return 0;
    if (ctl == hDlg || (ctl && !DlgIsDescendant(hDlg, ctl))) ctl = 0;
    if (!ctl && previous) return 0;

    std::vector<uint32_t> items;
    DlgCollectControls(ctl ? DlgSearchRoot(hDlg, ctl) : hDlg, ctl, items);
    const int n = (int)items.size();
    if (n == 0) return 0;
    std::vector<uint32_t> styles(items.size());
    for (int k = 0; k < n; ++k) styles[k] = DlgStyle(items[k]);
    auto usable = [&](int k) {
        return (styles[k] & (kWsVisible | kWsDisabled)) == kWsVisible && (!tab || (styles[k] & kWsTabStop));
    };

    int i = -1;
    if (ctl) i = (int)(std::find(items.begin(), items.end(), ctl) - items.begin());
    if (i < 0 || i >= n) {
        if (previous) return 0;
        for (int k = 0; k < n; ++k)
            if (usable(k)) return items[k];
        return 0;
    }

    if (tab) {
        for (int k = 1; k < n; ++k) {
            const int j = previous ? (i - k + n) % n : (i + k) % n;
            if (usable(j)) return items[j];
        }
        return items[i];
    }

    // Groups: the first control of a group carries WS_GROUP; the order wraps
    // within the group.
    auto groupStart = [&](int from) {
        for (int k = 0; k < n; ++k) {
            const int j = (from - k + n) % n;
            if (styles[j] & kWsGroup) return j;
        }
        return (from + 1) % n;
    };
    auto groupEnd = [&](int start) {
        for (int k = 1; k < n; ++k) {
            const int j = (start + k) % n;
            if (styles[j] & kWsGroup) return (j - 1 + n) % n;
        }
        return (start - 1 + n) % n;
    };
    int j = i;
    for (int steps = 0; steps < 2 * n + 2; ++steps) {
        if (previous) {
            j = (styles[j] & kWsGroup) ? groupEnd(j) : (j - 1 + n) % n;
        } else {
            j = (j + 1) % n;
            if (styles[j] & kWsGroup) j = groupStart(i);
        }
        if (j == i) break;
        if (usable(j)) return items[j];
    }
    return items[i];
}

uint32_t DlgDirectChildById(uint32_t hDlg, uint32_t id) {
    for (uint32_t c = DlgFirstChild(hDlg), guard = 0; c && guard < 4096; c = DlgNextSibling(c), ++guard) {
        VirtualWindow* w = s_desktop->GetWindow(c);
        if (w && w->controlId == id) return c;
    }
    return 0;
}

void DlgSetButtonStyle(uint32_t h, uint32_t style) {
    SendMessageA((void*)(uintptr_t)h, 0x00F4 /* BM_SETSTYLE */, style, 1);
}

// Give the default-button look to `newDefault` and take it from every other
// push button of the dialog.
void DlgShowDefaultButton(uint32_t hDlg, uint32_t newDefault) {
    for (uint32_t c = DlgFirstChild(hDlg), guard = 0; c && guard < 4096; c = DlgNextSibling(c), ++guard)
        if (c != newDefault && (DlgCode(c) & kDlgcDefPushButton)) DlgSetButtonStyle(c, 0 /* BS_PUSHBUTTON */);
    if (newDefault && (DlgCode(newDefault) & kDlgcUndefPushButton)) DlgSetButtonStyle(newDefault, 1 /* BS_DEFPUSHBUTTON */);
}

uint32_t DlgGetDefId(uint32_t hDlg) {
    if (s_dialogResults.count(hDlg)) return 0;
    VirtualWindow* dlg = s_desktop ? s_desktop->GetWindow(hDlg) : nullptr;
    if (!dlg) return 0;
    if (dlg->dlgDefId) return (dlg->dlgDefId & 0xFFFFu) | (kDcHasDefId << 16);
    std::vector<uint32_t> items;
    DlgCollectControls(hDlg, 0, items);
    for (uint32_t c : items)
        if (DlgCode(c) & kDlgcDefPushButton) return (GetDlgCtrlID((void*)(uintptr_t)c) & 0xFFFFu) | (kDcHasDefId << 16);
    return 0;
}

void DlgSetDefId(uint32_t hDlg, uint32_t id) {
    VirtualWindow* dlg = s_desktop ? s_desktop->GetWindow(hDlg) : nullptr;
    if (!dlg) return;
    dlg->dlgDefId = id;
    // While a push button has the focus it shows as the default; the new
    // default takes the look when the focus moves elsewhere.
    const uint32_t focus = (uint32_t)(uintptr_t)GetFocus();
    if (focus && DlgIsDescendant(hDlg, focus) && (DlgCode(focus) & (kDlgcDefPushButton | kDlgcUndefPushButton))) return;
    DlgShowDefaultButton(hDlg, DlgDirectChildById(hDlg, id));
}

// Move the focus to a control as the dialog manager does: an edit control's
// text is selected, and a push button that gets the focus shows as the
// default; leaving the push buttons gives the look back to the default ID.
void DlgSetFocus(uint32_t hDlg, uint32_t ctl) {
    const uint32_t code = DlgCode(ctl);
    if (code & kDlgcHasSetSel) SendMessageA((void*)(uintptr_t)ctl, 0x00B1 /* EM_SETSEL */, 0, -1);
    VirtualWindow* dlg = s_desktop->GetWindow(hDlg);
    if (code & (kDlgcDefPushButton | kDlgcUndefPushButton)) DlgShowDefaultButton(hDlg, ctl);
    else if (dlg && dlg->dlgDefId) DlgShowDefaultButton(hDlg, DlgDirectChildById(hDlg, dlg->dlgDefId));
    SetFocusFromGuest((void*)(uintptr_t)ctl);
}

bool DlgIsDialog(uint32_t h) {
    VirtualWindow* w = s_desktop ? s_desktop->GetWindow(h) : nullptr;
    return w && (w->dlgInfo || IsDialogWindow(h));
}

// The control a dialog gives the focus to by default: its first tab stop, or
// for a radio button the checked one of its group; with no tab stops, its
// first visible enabled control.
uint32_t DlgDefaultFocusControl(uint32_t hDlg) {
    const uint32_t first = DlgNextItem(hDlg, 0, false, true);
    if (!first) return DlgNextItem(hDlg, 0, false, false);
    VirtualWindow* fw = s_desktop ? s_desktop->GetWindow(first) : nullptr;
    const uint32_t btnType = fw ? (fw->style & 0xFu) : 0u;
    const bool isButton = fw && (_stricmp(fw->className.c_str(), "button") == 0 || fw->className == "atom:32768");
    if (isButton && (btnType == 4u /* BS_RADIOBUTTON */ || btnType == 9u /* BS_AUTORADIOBUTTON */) &&
        !SendMessageA((void*)(uintptr_t)first, 0x00F0 /* BM_GETCHECK */, 0, 0)) {
        uint32_t c = first;
        for (int guard = 0; guard < 256; ++guard) {
            c = DlgNextItem(hDlg, c, false, false);
            if (!c || c == first) break;
            if ((DlgCode(c) & 0x0040u) && SendMessageA((void*)(uintptr_t)c, 0x00F0, 0, 0)) return c;
        }
    }
    return first;
}

} // namespace

// DefDlgProc's own processing of the dialog-manager messages.
bool DialogDefaultMessage(uint32_t hDlg, uint32_t msg, uint32_t wParam, uint32_t lParam, uint32_t& result) {
    if (!s_desktop) return false;
    VirtualWindow* dlg = s_desktop->GetWindow(hDlg);
    if (!dlg) return false;
    dlg->dlgInfo = true;
    if (dlg->msgBox) {
        const uint32_t type = dlg->msgBoxType & 0xFu; // MB_TYPEMASK
        switch (msg) {
        case 0x0110: // WM_INITDIALOG: the default button has the focus
            if (uint32_t def = DlgDirectChildById(hDlg, dlg->dlgDefId)) DlgSetFocus(hDlg, def);
            result = 0;
            return true;
        case 0x0111: { // WM_COMMAND: a button ends the box with its ID; Esc ends an MB_OK box with IDOK
            const uint32_t id = wParam & 0xFFFFu;
            if (id != 9 /* IDHELP */ && DlgDirectChildById(hDlg, id)) EndDialog((void*)(uintptr_t)hDlg, (int)id);
            else if (id == 2 && type == 0) EndDialog((void*)(uintptr_t)hDlg, 1);
            result = 0;
            return true;
        }
        case 0x0010: // WM_CLOSE: only a box that can be cancelled closes
            if (DlgDirectChildById(hDlg, 2)) EndDialog((void*)(uintptr_t)hDlg, 2);
            else if (type == 0) EndDialog((void*)(uintptr_t)hDlg, 1);
            result = 0;
            return true;
        default:
            break;
        }
    }
    switch (msg) {
    case 0x0007: { // WM_SETFOCUS: back to the remembered control, else the default one
        uint32_t target = dlg->dlgFocus;
        if (!target || !DlgIsDescendant(hDlg, target) || !IsWindowEnabled((void*)(uintptr_t)target))
            target = DlgDefaultFocusControl(hDlg);
        dlg = s_desktop->GetWindow(hDlg);
        if (dlg) dlg->dlgFocus = 0;
        if (target) DlgSetFocus(hDlg, target);
        result = 0;
        return true;
    }
    case 0x0006: // WM_ACTIVATE: remember the focused control on deactivation, restore it on activation
        if ((wParam & 0xFFFFu) == 0 /* WA_INACTIVE */) {
            const uint32_t focus = (uint32_t)(uintptr_t)GetFocus();
            dlg->dlgFocus = DlgIsDescendant(hDlg, focus) ? focus : 0;
        } else if (dlg->dlgFocus) {
            const uint32_t target = dlg->dlgFocus;
            dlg->dlgFocus = 0;
            if (DlgIsDescendant(hDlg, target)) SetFocusFromGuest((void*)(uintptr_t)target);
        }
        result = 0;
        return true;
    case 0x0400: // DM_GETDEFID
        result = DlgGetDefId(hDlg);
        return true;
    case 0x0401: // DM_SETDEFID
        DlgSetDefId(hDlg, wParam);
        result = 1;
        return true;
    case 0x0028: { // WM_NEXTDLGCTL
        uint32_t target = 0;
        if (lParam & 0xFFFFu) {
            target = wParam;
        } else {
            uint32_t focus = (uint32_t)(uintptr_t)GetFocus();
            if (!DlgIsDescendant(hDlg, focus)) focus = 0;
            target = DlgNextItem(hDlg, focus, wParam != 0, true);
        }
        if (target) DlgSetFocus(hDlg, target);
        result = 0;
        return true;
    }
    default:
        return false;
    }
}

// The template's DEFPUSHBUTTON becomes the dialog's default ID, as the dialog
// manager records it while creating the controls.
static void RecordTemplateDefaultButton(uint32_t hDlg) {
    VirtualWindow* dlg = s_desktop ? s_desktop->GetWindow(hDlg) : nullptr;
    if (!dlg) return;
    dlg->dlgInfo = true;
    if (dlg->dlgDefId) return;
    for (uint32_t c = DlgFirstChild(hDlg), guard = 0; c && guard < 4096; c = DlgNextSibling(c), ++guard) {
        if (DlgCode(c) & kDlgcDefPushButton) {
            dlg->dlgDefId = GetDlgCtrlID((void*)(uintptr_t)c);
            return;
        }
    }
}

// After WM_INITDIALOG: a TRUE answer gives the default control the focus,
// except in an invisible DS_CONTROL child dialog.
static void SetDialogInitialFocus(uint32_t hDlg, uint32_t initResult) {
    if (!initResult || !s_desktop || !s_desktop->IsWindowOpen(hDlg)) return;
    const uint32_t style = DlgStyle(hDlg);
    if ((style & 0x0400u /* DS_CONTROL */) && !(style & kWsVisible)) return;
    if (uint32_t ctl = DlgDefaultFocusControl(hDlg)) DlgSetFocus(hDlg, ctl);
    else SetFocusFromGuest((void*)(uintptr_t)hDlg);
}

// WH_SYSMSGFILTER, then WH_MSGFILTER: the newest hook of each; CallNextHookEx
// walks the rest. Nonzero means a hook processed the message.
static int CallMsgFilterHooks(uint32_t msgAddr, int code) {
    if (guest::on_other_thread()) return 0;
    const uint32_t tid = GetCurrentThreadId();
    for (int type : {6 /* WH_SYSMSGFILTER */, -1 /* WH_MSGFILTER */}) {
        WindowHook hook{};
        {
            std::lock_guard<std::mutex> lock(s_hooksMutex);
            for (const auto& pair : s_hooks) {
                const auto& h = pair.second;
                if (h.hookType == type && h.hookFunc && (h.threadId == 0 || h.threadId == tid) && h.handle > hook.handle)
                    hook = h;
            }
        }
        if (hook.hookFunc && guest::call(hook.hookFunc, {(uint32_t)code, 0u, msgAddr}) != 0) return 1;
    }
    return 0;
}

int CallMsgFilterA(void* lpMsg, int nCode) {
    return CallMsgFilterHooks((uint32_t)(uintptr_t)lpMsg, nCode);
}

int CallMsgFilterW(void* lpMsg, int nCode) {
    return CallMsgFilterHooks((uint32_t)(uintptr_t)lpMsg, nCode);
}

// IsDialogMessage: keyboard input aimed at the dialog or one of its controls
// is handled by the dialog manager (Tab, arrows, Enter, Esc) or translated and
// dispatched here; it returns FALSE only for messages that are not for the dialog.
static int IsDialogMessageImpl(uint32_t hDlg, uint32_t msgAddr, bool wide) {
    if (!s_desktop || !msgAddr) return 0;
    if (!hDlg || !s_desktop->GetWindow(hDlg)) return 0;
    if (CallMsgFilterHooks(msgAddr, 0 /* MSGF_DIALOGBOX */)) return 1;

    const uint32_t hwnd = guest::rd32(msgAddr + 0);
    const uint32_t message = guest::rd32(msgAddr + 4);
    const uint32_t wParam = guest::rd32(msgAddr + 8);
    if (!hwnd || !s_desktop->GetWindow(hwnd)) return 0;
    if (hwnd != hDlg && !IsChild((void*)(uintptr_t)hDlg, (void*)(uintptr_t)hwnd)) return 0;

    if (message == 0x0100 /* WM_KEYDOWN */) {
        const uint32_t code = DlgCode(hwnd, wParam, msgAddr);
        if (!(code & kDlgcWantMessage)) {
            switch (wParam) {
            case 0x09: // VK_TAB
                if (code & kDlgcWantTab) break;
                {
                    const bool back = (GetKeyState(0x10 /* VK_SHIFT */) & 0x8000) != 0;
                    if (DlgIsDialog(hDlg)) {
                        SendMessageA((void*)(uintptr_t)hDlg, 0x0028 /* WM_NEXTDLGCTL */, back ? 1 : 0, 0);
                    } else {
                        uint32_t focus = (uint32_t)(uintptr_t)GetFocus();
                        if (!DlgIsDescendant(hDlg, focus)) focus = 0;
                        if (uint32_t next = DlgNextItem(hDlg, focus, back, true)) {
                            if (DlgCode(next) & kDlgcHasSetSel)
                                SendMessageA((void*)(uintptr_t)next, 0x00B1 /* EM_SETSEL */, 0, -1);
                            SetFocusFromGuest((void*)(uintptr_t)next);
                        }
                    }
                }
                return 1;
            case 0x25: case 0x26: case 0x27: case 0x28: // VK_LEFT/UP/RIGHT/DOWN
                if (code & kDlgcWantArrows) break;
                {
                    const bool prev = (wParam == 0x25 || wParam == 0x26);
                    uint32_t next = DlgNextItem(hDlg, hwnd, prev, false);
                    for (int guard = 0; next && next != hwnd && guard < 256; ++guard) {
                        if (!(DlgCode(next) & 0x0100u /* DLGC_STATIC */)) break;
                        next = DlgNextItem(hDlg, next, prev, false);
                    }
                    if (next) {
                        const uint32_t nextCode = DlgCode(next, wParam, msgAddr);
                        if ((nextCode & 0x2040u /* DLGC_BUTTON | DLGC_RADIOBUTTON */) == 0x2040u) {
                            SetFocusFromGuest((void*)(uintptr_t)next);
                            VirtualWindow* nw = s_desktop->GetWindow(next);
                            if (nw && (nw->style & 0xFu) == 0x9u /* BS_AUTORADIOBUTTON */ &&
                                SendMessageA((void*)(uintptr_t)next, 0x00F0 /* BM_GETCHECK */, 0, 0) != 1) {
                                SendMessageA((void*)(uintptr_t)next, 0x00F5 /* BM_CLICK */, 0, 0);
                            }
                        } else {
                            SendMessageA((void*)(uintptr_t)hDlg, 0x0028 /* WM_NEXTDLGCTL */, next, 1);
                        }
                    }
                }
                return 1;
            case 0x1B: // VK_ESCAPE
            case 0x03: // VK_CANCEL
                SendMessageA((void*)(uintptr_t)hDlg, 0x0111 /* WM_COMMAND */, 2 /* IDCANCEL */,
                                          (int32_t)DlgDirectChildById(hDlg, 2));
                return 1;
            case 0x0D: // VK_RETURN
            case 0x2B: { // VK_EXECUTE
                // The focused push button, else the default ID (not while its
                // button is disabled), else IDOK.
                const uint32_t focus = (uint32_t)(uintptr_t)GetFocus();
                if (focus && DlgIsDescendant(hDlg, focus) &&
                    (DlgCode(focus) & (kDlgcDefPushButton | kDlgcUndefPushButton))) {
                    const uint32_t id = GetDlgCtrlID((void*)(uintptr_t)focus) & 0xFFFFu;
                    SendMessageA((void*)(uintptr_t)hDlg, 0x0111, id, (int32_t)focus);
                    return 1;
                }
                const uint32_t def = (uint32_t)SendMessageA((void*)(uintptr_t)hDlg, 0x0400 /* DM_GETDEFID */, 0, 0);
                if ((def >> 16) == kDcHasDefId) {
                    const uint32_t id = def & 0xFFFFu;
                    const uint32_t button = DlgDirectChildById(hDlg, id);
                    if (!button || IsWindowEnabled((void*)(uintptr_t)button))
                        SendMessageA((void*)(uintptr_t)hDlg, 0x0111, id, (int32_t)button);
                } else {
                    SendMessageA((void*)(uintptr_t)hDlg, 0x0111, 1 /* IDOK */,
                                              (int32_t)DlgDirectChildById(hDlg, 1));
                }
                return 1;
            }
            default:
                break;
            }
        }
    }

    TranslateMessage((void*)(uintptr_t)msgAddr);
    if (wide) DispatchMessageW((void*)(uintptr_t)msgAddr);
    else DispatchMessageA((void*)(uintptr_t)msgAddr);
    return 1;
}

static uint32_t AllocGuestWideString(const std::wstring& text) {
    const uint32_t addr = guest::alloc((uint32_t)(text.size() + 1) * 2);
    uint8_t* p = addr ? guest::ptr(addr) : nullptr;
    if (!p) return 0;
    for (size_t i = 0; i < text.size(); ++i) { p[i * 2] = (uint8_t)text[i]; p[i * 2 + 1] = (uint8_t)(text[i] >> 8); }
    p[text.size() * 2] = p[text.size() * 2 + 1] = 0;
    return addr;
}

// A template control whose class guest code registered (Wine's lazily registered
// comctl32 controls, application custom controls) is created through CreateWindowEx
// like the real dialog manager does, so its window procedure receives
// WM_NCCREATE/WM_CREATE and paints it. Returns 0 for host-implemented classes.
static uint32_t CreateGuestClassDialogControl(const std::wstring& cls, const std::wstring& title,
                                              uint32_t style, uint32_t exStyle, int x, int y, int w, int h,
                                              uint32_t hDlg, uint32_t id, void* hInstance) {
    if (cls.empty() || cls.rfind(L"atom:", 0) == 0) return 0;
    uint16_t atom = EnsureLazyControlClass(cls);
    if (!atom) atom = FindGuestWindowClass(cls);
    if (!atom) return 0;
    const uint32_t clsAddr = AllocGuestWideString(s_windowClasses[atom].className);
    const uint32_t titleAddr = AllocGuestWideString(title);
    if (!clsAddr || !titleAddr) return 0;
    const uint32_t hwnd = (uint32_t)(uintptr_t)CreateWindowExW(
        exStyle, (const wchar_t*)(uintptr_t)clsAddr, (const wchar_t*)(uintptr_t)titleAddr,
        style | 0x40000000u /* WS_CHILD */, x, y, w, h, (void*)(uintptr_t)hDlg,
        (void*)(uintptr_t)id, hInstance, nullptr);
    LOG_INFO << "[DialogControl] guest class '" << std::string(cls.begin(), cls.end()) << "' id=" << id
             << " -> hwnd=" << hwnd << std::endl;
    return hwnd;
}

// SS_ICON statics: the template title names an icon resource in the dialog's
// module ("atom:<id>"/"#<id>" ordinal or a string name); the dialog manager
// loads it and sets it on the control.
static void LoadDialogStaticIcon(uint32_t hwnd, void* hInstance, const std::string& title) {
    if (title.empty()) return;
    uintptr_t name = 0;
    if (_strnicmp(title.c_str(), "atom:", 5) == 0) {
        name = (uintptr_t)std::atoi(title.c_str() + 5);
    } else if (title[0] == '#') {
        name = (uintptr_t)std::atoi(title.c_str() + 1);
    } else {
        const uint32_t addr = guest::alloc((uint32_t)title.size() + 1);
        uint8_t* buf = addr ? guest::ptr(addr) : nullptr;
        if (!buf) return;
        memcpy(buf, title.c_str(), title.size() + 1);
        name = addr;
    }
    if (!name) return;
    const uint32_t hIcon = (uint32_t)LoadIconA(hInstance, (const char*)name);
    LOG_INFO << "[DialogControl] SS_ICON auto-load: hwnd=" << hwnd << " resource='" << title
             << "' hIcon=0x" << std::hex << hIcon << std::dec << std::endl;
    if (hIcon) SendMessageA((void*)(uintptr_t)hwnd, 0x0170 /* STM_SETICON */, hIcon, 0);
}

// Deliver WM_NCCREATE/WM_CREATE to a subclass installed by the WH_CBT hook.
static std::string ResolveDialogClassNameA(const std::wstring& dlgClass) {
    if (!dlgClass.empty() && FindGuestWindowClass(dlgClass)) {
        return std::string(dlgClass.begin(), dlgClass.end());
    }
    return "#32770";
}

static void AttachDialogWindowClass(uint32_t hwnd, const std::wstring& dlgClass, uint16_t& atomGen) {
    if (!dlgClass.empty()) {
        if (uint16_t classAtom = FindGuestWindowClass(dlgClass)) {
            s_windowToClass[hwnd] = classAtom;
            return;
        }
    }
    uint16_t atom = atomGen++;
    WindowClassInfo wc;
    wc.lpfnWndProc = 0;
    wc.className = L"#32770";
    wc.isDialog = true; // Mark as dialog
    wc.cbWndExtra = 30; // DLGWINDOWEXTRA
    // The dialog class (#32770) has the arrow cursor. Without it WM_SETCURSOR set
    // no cursor and none was drawn over Half-Life's fullscreen launcher menu.
    wc.hCursor = (uint32_t)LoadCursorA(nullptr, (const char*)(uintptr_t)32512 /* IDC_ARROW */);
    s_windowClasses[atom] = wc;
    s_windowToClass[hwnd] = atom;
}

static void SendDialogCreateMessages(uint32_t hwnd, uint32_t csAddr) {
    uint32_t proc = GetWindowProc(hwnd);
    if (!proc || proc >= 0xF0000000u) {
        NotifyWinEvent(0x8000u /* EVENT_OBJECT_CREATE */, (HWND)(uintptr_t)hwnd, 0, 0);
        return; // no guest subclass
    }
    guest::call(proc, {hwnd, 0x0081, 0, csAddr}); // WM_NCCREATE
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (win) {
        uint32_t rectAddr = guest::alloc(16);
        if (rectAddr) {
            guest::wr32(rectAddr + 0, (uint32_t)win->rect.x);
            guest::wr32(rectAddr + 4, (uint32_t)win->rect.y);
            guest::wr32(rectAddr + 8, (uint32_t)(win->rect.x + win->rect.w));
            guest::wr32(rectAddr + 12, (uint32_t)(win->rect.y + win->rect.h));
            guest::call(proc, {hwnd, 0x0083, 0, rectAddr}); // WM_NCCALCSIZE
        }
    }
    guest::call(proc, {hwnd, 0x0001, 0, csAddr}); // WM_CREATE
    NotifyWinEvent(0x8000u /* EVENT_OBJECT_CREATE */, (HWND)(uintptr_t)hwnd, 0, 0);
    if (win) {
        uint32_t sizeLp = ((uint32_t)(uint16_t)win->rect.w) | (((uint32_t)(uint16_t)win->rect.h) << 16);
        uint32_t moveLp = ((uint32_t)(uint16_t)win->rect.x) | (((uint32_t)(uint16_t)win->rect.y) << 16);
        guest::call(proc, {hwnd, 0x0005, 0, sizeLp}); // WM_SIZE (SIZE_RESTORED)
        guest::call(proc, {hwnd, 0x0003, 0, moveLp}); // WM_MOVE
    }
}

int DialogBoxParamA(void* hInstance, const char* lpTemplateName, void* hWndParent, void* lpDialogFunc, uint32_t dwInitParam) {
    
    // If hInstance is NULL, try to infer the module from the caller's return address
    if (hInstance == nullptr) {
        uint32_t returnAddr = guest::return_address();
        LOG_INFO << "[API] DialogBoxParamA: hInstance is NULL, caller return address=0x" << std::hex << returnAddr << std::dec << std::endl;
        
        uint32_t modBase = guest::image_base(returnAddr);
        if (modBase != 0) {
            LOG_INFO << "[API] DialogBoxParamA: Inferred module from return address: 0x" << std::hex << modBase << std::dec << std::endl;
            hInstance = (void*)(uintptr_t)modBase;
        } else {
            LOG_INFO << "[API] DialogBoxParamA: Could not infer module from return address, using main EXE" << std::endl;
            hInstance = (void*)(uintptr_t)(g_image_base);
        }
    }
    
    // lpTemplateName can be either a string or an integer resource ID
    std::string templateName;
    if (IS_INTRESOURCE(lpTemplateName)) {
        templateName = "ID:" + std::to_string((uint32_t)(uintptr_t)lpTemplateName);
    } else {
        templateName = guest::read_string(lpTemplateName);
    }
    LOG_INFO << "[API] DialogBoxParamA: template=" << templateName << " hInstance=0x" << std::hex << (uint32_t)(uintptr_t)hInstance << std::dec << std::endl;
    
    // RT_DIALOG = 5
    void* hResInfo = FindResourceA(hInstance, lpTemplateName, (const char*)(uintptr_t)5);
    if (!hResInfo) {
        LOG_INFO << "[API] DialogBoxParamA: Cannot find dialog resource '" << templateName << "'" << std::endl;
        return -1;
    }
    
    void* hResData = LoadResource(hInstance, hResInfo);
    if (!hResData) {
        LOG_INFO << "[API] DialogBoxParamA: Cannot load dialog resource" << std::endl;
        return -1;
    }
    
    // Call DialogBoxIndirectParamA with the loaded template
    return DialogBoxIndirectParamA(hInstance, hResData, hWndParent, lpDialogFunc, (int)dwInitParam);
}

int DialogBoxParamW(void* hInstance, const wchar_t* lpTemplateName, void* hWndParent, void* lpDialogFunc, uint32_t dwInitParam) {
    
    // If hInstance is NULL, try to infer the module from the caller's return address
    if (hInstance == nullptr) {
        uint32_t returnAddr = guest::return_address();
        LOG_INFO << "[API] DialogBoxParamW: hInstance is NULL, caller return address=0x" << std::hex << returnAddr << std::dec << std::endl;
        
        uint32_t modBase = guest::image_base(returnAddr);
        if (modBase != 0) {
            LOG_INFO << "[API] DialogBoxParamW: Inferred module from return address: 0x" << std::hex << modBase << std::dec << std::endl;
            hInstance = (void*)(uintptr_t)modBase;
        } else {
            LOG_INFO << "[API] DialogBoxParamW: Could not infer module from return address, using main EXE" << std::endl;
            hInstance = (void*)(uintptr_t)(g_image_base);
        }
    }
    
    // lpTemplateName can be either a string or an integer resource ID
    std::string templateName;
    if (IS_INTRESOURCE(lpTemplateName)) {
        templateName = "ID:" + std::to_string((uint32_t)(uintptr_t)lpTemplateName);
    } else {
        std::wstring templateNameW = guest::read_wstring(lpTemplateName);
        templateName = std::string(templateNameW.begin(), templateNameW.end());
    }
    LOG_INFO << "[API] DialogBoxParamW: template=" << templateName << " hInstance=0x" << std::hex << (uint32_t)(uintptr_t)hInstance << std::dec << std::endl;
    
    // RT_DIALOG = 5
    void* hResInfo = nullptr;
    if (IS_INTRESOURCE(lpTemplateName)) {
        hResInfo = FindResourceA(hInstance, (const char*)lpTemplateName, (const char*)(uintptr_t)5);
    } else {
        std::wstring templateNameW = guest::read_wstring(lpTemplateName);
        std::string templateNameA(templateNameW.begin(), templateNameW.end());
        hResInfo = FindResourceA(hInstance, templateNameA.c_str(), (const char*)(uintptr_t)5);
    }
    
    if (!hResInfo) {
        LOG_INFO << "[API] DialogBoxParamW: Cannot find dialog resource '" << templateName << "'" << std::endl;
        return -1;
    }
    
    void* hResData = LoadResource(hInstance, hResInfo);
    if (!hResData) {
        LOG_INFO << "[API] DialogBoxParamW: Cannot load dialog resource" << std::endl;
        return -1;
    }
    
    // Call DialogBoxIndirectParamA with the loaded template (assuming template binary is same)
    // Note: This forces ANSI message dispatch for now, which is a limitation but better than a stub.
    return DialogBoxIndirectParamA(hInstance, hResData, hWndParent, lpDialogFunc, (int)dwInitParam);
}

void* CreateDialogParamA(void* hInstance, const char* lpTemplateName, void* hWndParent, void* lpDialogFunc, uint32_t dwInitParam) {
    if (!lpTemplateName) {
        LOG_INFO << "[API] CreateDialogParamA: Invalid parameters" << std::endl;
        return nullptr;
    }
    
    // If hInstance is NULL, try to infer the module from the caller's return address
    if (hInstance == nullptr) {
        uint32_t returnAddr = guest::return_address();
        LOG_INFO << "[API] CreateDialogParamA: hInstance is NULL, caller return address=0x" << std::hex << returnAddr << std::dec << std::endl;
        
        uint32_t modBase = guest::image_base(returnAddr);
        if (modBase != 0) {
            LOG_INFO << "[API] CreateDialogParamA: Inferred module from return address: 0x" << std::hex << modBase << std::dec << std::endl;
            hInstance = (void*)(uintptr_t)modBase;
        } else {
            LOG_INFO << "[API] CreateDialogParamA: Could not infer module from return address, using main EXE" << std::endl;
            hInstance = (void*)(uintptr_t)(g_image_base);
        }
    }
    
    // lpTemplateName can be either a string or an integer resource ID
    std::string templateName;
    if (IS_INTRESOURCE(lpTemplateName)) {
        templateName = "ID:" + std::to_string((uint32_t)(uintptr_t)lpTemplateName);
    } else {
        templateName = guest::read_string(lpTemplateName);
    }
    LOG_INFO << "[API] CreateDialogParamA: template=" << templateName << " hInstance=0x" << std::hex << (uint32_t)(uintptr_t)hInstance << std::dec << std::endl;
    
    // RT_DIALOG = 5
    void* hResInfo = FindResourceA(hInstance, lpTemplateName, (const char*)(uintptr_t)5);
    if (!hResInfo) {
        LOG_INFO << "[API] CreateDialogParamA: Cannot find dialog resource '" << templateName << "'" << std::endl;
        return nullptr;
    }
    
    void* hResData = LoadResource(hInstance, hResInfo);
    if (!hResData) {
        LOG_INFO << "[API] CreateDialogParamA: Cannot load dialog resource" << std::endl;
        return nullptr;
    }
    
    // Call CreateDialogIndirectParamA with the loaded template
    return CreateDialogIndirectParamA(hInstance, hResData, hWndParent, lpDialogFunc, (int)dwInitParam);
}

void* CreateDialogParamW(void* hInstance, const wchar_t* lpTemplateName, void* hWndParent, void* lpDialogFunc, uint32_t dwInitParam) {
    if (!lpTemplateName) {
        LOG_INFO << "[API] CreateDialogParamW: Invalid parameters" << std::endl;
        return nullptr;
    }
    
    // If hInstance is NULL, try to infer the module from the caller's return address
    if (hInstance == nullptr) {
        uint32_t returnAddr = guest::return_address();
        LOG_INFO << "[API] CreateDialogParamW: hInstance is NULL, caller return address=0x" << std::hex << returnAddr << std::dec << std::endl;
        
        uint32_t modBase = guest::image_base(returnAddr);
        if (modBase != 0) {
            LOG_INFO << "[API] CreateDialogParamW: Inferred module from return address: 0x" << std::hex << modBase << std::dec << std::endl;
            hInstance = (void*)(uintptr_t)modBase;
        } else {
            LOG_INFO << "[API] CreateDialogParamW: Could not infer module from return address, using main EXE" << std::endl;
            hInstance = (void*)(uintptr_t)(g_image_base);
        }
    }
    
    // lpTemplateName can be either a string or an integer resource ID
    std::string templateName;
    if (IS_INTRESOURCE(lpTemplateName)) {
        templateName = "ID:" + std::to_string((uint32_t)(uintptr_t)lpTemplateName);
    } else {
        std::wstring templateNameW = guest::read_wstring(lpTemplateName);
        templateName = std::string(templateNameW.begin(), templateNameW.end());
    }
    LOG_INFO << "[API] CreateDialogParamW: template=" << templateName << " hInstance=0x" << std::hex << (uint32_t)(uintptr_t)hInstance << std::dec << std::endl;
    
    // RT_DIALOG = 5
    // Convert wide string to narrow for FindResourceA
    void* hResInfo = nullptr;
    if (IS_INTRESOURCE(lpTemplateName)) {
        hResInfo = FindResourceA(hInstance, (const char*)lpTemplateName, (const char*)(uintptr_t)5);
    } else {
        std::wstring templateNameW = guest::read_wstring(lpTemplateName);
        std::string templateNameA(templateNameW.begin(), templateNameW.end());
        hResInfo = FindResourceA(hInstance, templateNameA.c_str(), (const char*)(uintptr_t)5);
    }
    
    if (!hResInfo) {
        LOG_INFO << "[API] CreateDialogParamW: Cannot find dialog resource '" << templateName << "'" << std::endl;
        return nullptr;
    }
    
    void* hResData = LoadResource(hInstance, hResInfo);
    if (!hResData) {
        LOG_INFO << "[API] CreateDialogParamW: Cannot load dialog resource" << std::endl;
        return nullptr;
    }
    
    // Call CreateDialogIndirectParamA with the loaded template
    return CreateDialogIndirectParamA(hInstance, hResData, hWndParent, lpDialogFunc, (int)dwInitParam);
}

// Tracks the modal owner disabled by DialogBoxIndirectParam so EndDialog
// re-enables it even when the dialog has parentHandle == 0 (ownerHandle set).
static std::unordered_map<uint32_t, uint32_t> s_modalOwners;

static uint32_t ResolveModalOwner(uint32_t hWndParent) {
    uint32_t modalOwner = hWndParent;
    for (int depth = 0; modalOwner && depth < 64; ++depth) {
        VirtualWindow* ow = s_desktop ? s_desktop->GetWindow(modalOwner) : nullptr;
        if (!ow || (ow->style & (0x80000000u | 0x40000000u)) != 0x40000000u) break; // WS_POPUP / WS_CHILD
        if (ow->parentHandle == 0 || ow->parentHandle == 0x10001) break;
        modalOwner = ow->parentHandle;
    }
    return modalOwner;
}

// A 4.0 application's dialog has DS_3DLOOK, and its controls' WS_BORDER becomes
// the sunken WS_EX_CLIENTEDGE. A 16-bit (3.x) task keeps the flat 1 px border:
// its layout code sizes controls for it.
static void Apply3DLookControlBorder(uint32_t& style, uint32_t& extStyle) {
    if (kWin16Vm || !(style & ClassicNc::kWsBorder)) return;
    style &= ~ClassicNc::kWsBorder;
    extStyle |= ClassicNc::kWsExClientEdge;
}

static void NormalizeDialogStyles(uint32_t& style, uint32_t& extStyle) {
    style |= 0x0004u; // DS_3DLOOK
    if (style & 0x0080u) extStyle |= 0x00000001u; // DS_MODALFRAME -> WS_EX_DLGMODALFRAME
    if (style & 0x0400u) { // DS_CONTROL
        extStyle |= 0x00010000u; // WS_EX_CONTROLPARENT
        style &= ~ClassicNc::kWsSysMenu;
        if (style & ClassicNc::kWsChild) style &= ~ClassicNc::kWsCaption;
    }
    if (!(style & ClassicNc::kWsChild)) {
        extStyle |= 0x00010000u; // WS_EX_CONTROLPARENT
    }
    style = ClassicNc::CreationStyle(style);
    extStyle = ClassicNc::CreationWindowEdge(style, extStyle);
}

// Set by MessageBox for the DialogBoxIndirectParam call it makes (MB_* type,
// with the top bit so MB_OK's 0 still counts).
static uint32_t s_pendingMessageBoxType = 0;

static void ShowModalDialog(uint32_t hwnd) {
    if (GetWindowLongA((void*)(uintptr_t)hwnd, -16) & 0x10000000u) return; // WS_VISIBLE
    ShowWindow((HWND)(uintptr_t)hwnd, 1 /* SW_SHOWNORMAL */);
    if (s_desktop->IsWindowOpen(hwnd) && s_activeWindow != hwnd)
        SetActiveWindow((void*)(uintptr_t)hwnd);
}

int DialogBoxIndirectParamA(void* hInstance, const void* hDialogTemplate, void* hWndParent, void* lpDialogFunc, int dwInitParam) {
    (void)hInstance;
    if (!hDialogTemplate) return -1;
    // An owner that is not a window fails before anything is created.
    if (hWndParent && !IsWindow(hWndParent)) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    
    uint8_t* startPtr = guest::ptr((uintptr_t)hDialogTemplate);
    if (!startPtr) return -1;
    uint8_t* ptr = startPtr;
    
    uint32_t style, extStyle;
    uint16_t cdit;
    int16_t dx, dy, dcx, dcy;
    
    bool isEx = (*(uint16_t*)ptr == 1 && *(uint16_t*)(ptr + 2) == 0xFFFF);
    if (isEx) {
        ptr += 4; // version, signature
        ptr += 4; // helpid
        extStyle = *(uint32_t*)ptr; ptr += 4;
        style = *(uint32_t*)ptr; ptr += 4;
        cdit = *(uint16_t*)ptr; ptr += 2;
        dx = *(int16_t*)ptr; ptr += 2;
        dy = *(int16_t*)ptr; ptr += 2;
        dcx = *(int16_t*)ptr; ptr += 2;
        dcy = *(int16_t*)ptr; ptr += 2;
    } else {
        style = *(uint32_t*)ptr; ptr += 4;
        extStyle = *(uint32_t*)ptr; ptr += 4;
        cdit = *(uint16_t*)ptr; ptr += 2;
        dx = *(short*)ptr; ptr += 2;
        dy = *(short*)ptr; ptr += 2;
        dcx = *(short*)ptr; ptr += 2;
        dcy = *(short*)ptr; ptr += 2;
    }
    (void)style; (void)extStyle;
    
    // Menu, Class, Title
    ReadDlgTemplateString(ptr); // Menu
    std::wstring dlgClass = ReadDlgTemplateString(ptr); // Class
    std::wstring title = ReadDlgTemplateString(ptr);
    {
        std::wstring resolved;
        if (TryResolveOrdinalString(hInstance, title, resolved)) {
            title = resolved;
        }
    }
    
    // Font info
    uint32_t dlgFont = 0;
    if (isEx || (style & 0x40)) { // DS_SETFONT
        uint16_t pointSize = *(uint16_t*)ptr; ptr += 2;
        uint16_t weight = 400;
        uint8_t italic = 0;
        uint8_t charSet = 1; // DEFAULT_CHARSET
        if (isEx) {
            weight = *(uint16_t*)ptr; ptr += 2;
            italic = *ptr; ptr += 1;
            charSet = *ptr; ptr += 1;
        }
        std::wstring faceName = ReadDlgTemplateString(ptr);
        dlgFont = CreateDialogTemplateFont(pointSize, weight, italic != 0, charSet, faceName);
    }
    
    // Align to DWORD for first item
    ptr = startPtr + ((ptr - startPtr + 3) & ~3);
    
        std::string titleA(title.begin(), title.end());
        
        // Scale DLUs to pixels using the dialog font's base units
        int baseX = 8, baseY = 16;
        ComputeDialogBaseUnits(dlgFont, baseX, baseY);
        int x = DluToPixels(dx, baseX, 4);
        int y = DluToPixels(dy, baseY, 8);
        int cw = DluToPixels(dcx, baseX, 4);
        int ch = DluToPixels(dcy, baseY, 8);

        // The window is the client size plus the frame for the dialog's final
        // styles (caption only with both WS_CAPTION bits).
        NormalizeDialogStyles(style, extStyle);
        int w = 0, h = 0;
        DialogWindowSize(style, extStyle, cw, ch, w, h);

        if (!s_desktop) return -1;

        // Dialogs are floating popup windows, not embedded children.
        // Compute centered position over owner (or screen).
        uint32_t ownerHwnd = (uint32_t)(uintptr_t)hWndParent;
        int dlgX = x, dlgY = y;
        {
            int screenW = s_desktop->GetScreenWidth();
            int screenH = s_desktop->GetScreenHeight();
            // Default: center on screen
            dlgX = (screenW - w) / 2;
            dlgY = (screenH - h) / 2;
            // If there is an owner, center over it instead
            VirtualWindow* owner = ownerHwnd ? s_desktop->GetWindow(ownerHwnd) : nullptr;
            if (owner) {
                dlgX = owner->rect.x + (owner->rect.w - w) / 2;
                dlgY = owner->rect.y + (owner->rect.h - h) / 2;
            }
            // Clamp to screen
            if (dlgX < 0) dlgX = 0;
            if (dlgY < 0) dlgY = 0;
            if (dlgX + w > screenW) dlgX = screenW - w;
            if (dlgY + h > screenH) dlgY = screenH - h;
        }

        // Pass parentHandle=0 so the dialog renders as a floating top-level window.
        std::string dlgClassA = ResolveDialogClassNameA(dlgClass);
        uint32_t hwnd = s_desktop->CreateVirtualWindow(titleA, dlgX, dlgY, w, h, 0, 0, style, extStyle, dlgClassA);
        s_dialogBaseUnits[hwnd] = {baseX, baseY};
        // Record the actual owner so GetParent() can return it.
        if (VirtualWindow* dlgWin = s_desktop->GetWindow(hwnd)) {
            dlgWin->ownerHandle = ownerHwnd;
        }
        s_dialogFuncs[hwnd] = (uint32_t)(uintptr_t)lpDialogFunc;
        if (s_pendingMessageBoxType) {
            if (VirtualWindow* dlgWin = s_desktop->GetWindow(hwnd)) {
                dlgWin->msgBox = true;
                dlgWin->msgBoxType = s_pendingMessageBoxType & 0x7FFFFFFFu;
            }
            s_pendingMessageBoxType = 0;
        }
        LOG_INFO << "[User32] Dialog Created HWND=" << hwnd << " Items=" << cdit << std::endl;
    
    // Windows creates the dialog window, runs HCBT_CREATEWND and WM_NCCREATE/WM_CREATE
    // for it, and only then creates the controls. MFC attaches its pending CDialog to the
    // first HCBT_CREATEWND it sees, so a control created through CreateWindowEx (a
    // guest-class control) must not come first.
    // Associate WndProc
    static uint16_t s_dlgAtomGen = 0xD000;
    AttachDialogWindowClass(hwnd, dlgClass, s_dlgAtomGen);

    // Fire CBT hook and send creation messages so MFC can attach CWnd*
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

        uint32_t csAddr = guest::alloc(sizeof(GuestCreateStruct));
        uint8_t* csVal = guest::ptr(csAddr);
        if (csVal) {
            GuestCreateStruct* cs = (GuestCreateStruct*)csVal;
            cs->lpCreateParams = (uint32_t)dwInitParam;
            cs->hInstance = (uint32_t)(uintptr_t)hInstance;
            cs->hMenu = 0;
            cs->hwndParent = (uint32_t)(uintptr_t)hWndParent;
            cs->cy = h;
            cs->cx = w;
            cs->y = dy;
            cs->x = dx;
            cs->style = (int32_t)style;
            cs->lpszName = 0;
            cs->lpszClass = 0;
            cs->dwExStyle = (int32_t)extStyle;

            // Fire WH_CBT hook - MFC needs this to attach CWnd* to the HWND
            FireCBTCreateHook(hwnd, csAddr);

            // WM_NCCREATE/WM_CREATE go to the window proc, never the DlgProc (DWLP_DLGPROC
            // is set after creation). Plain dialogs handle them in DefDlgProc, but a CBT-time
            // subclass sees them: MFC's CFormView::OnCreate is where the view AddView()s
            // itself to its document (Monster Truck Madness 2 GetNextView NULL crash).
            SendDialogCreateMessages(hwnd, csAddr);
        }
    }

    uint32_t firstChild = 0;
        for (uint16_t i = 0; i < cdit; i++) {
            uint32_t iStyle, iExtStyle;
            int16_t ix, iy, icx, icy;
            uint32_t iId;
            
            if (isEx) {
                ptr += 4; // helpid
                iExtStyle = *(uint32_t*)ptr; ptr += 4;
                iStyle = *(uint32_t*)ptr; ptr += 4;
                ix = *(int16_t*)ptr; ptr += 2;
                iy = *(int16_t*)ptr; ptr += 2;
                icx = *(int16_t*)ptr; ptr += 2;
                icy = *(int16_t*)ptr; ptr += 2;
                iId = *(uint32_t*)ptr; ptr += 4; // DIALOGEX: a full 32-bit ID
            } else {
                iStyle = *(uint32_t*)ptr; ptr += 4;
                iExtStyle = *(uint32_t*)ptr; ptr += 4;
                ix = *(int16_t*)ptr; ptr += 2;
                iy = *(int16_t*)ptr; ptr += 2;
                icx = *(int16_t*)ptr; ptr += 2;
                icy = *(int16_t*)ptr; ptr += 2;
                iId = *(uint16_t*)ptr; ptr += 2;
            }
            (void)iStyle; (void)iExtStyle;
    
            std::wstring iClass = ReadDlgTemplateString(ptr);
        std::wstring iTitle = ReadDlgTemplateString(ptr);
        {
            std::wstring resolved;
            if (TryResolveOrdinalString(hInstance, iTitle, resolved)) {
                iTitle = resolved;
            }
        }
        uint16_t extra = *(uint16_t*)ptr; ptr += 2;
            ptr += extra;
            
            // Align to DWORD for next item
            ptr = startPtr + ((ptr - startPtr + 3) & ~3);
            
            std::string classA(iClass.begin(), iClass.end());
            std::string titleA_raw(iTitle.begin(), iTitle.end());
            std::string cleanTitle = StripAmpersands(titleA_raw);
            
            LOG_INFO << "[DialogControl] ClassA='" << classA << "' Title='" << titleA_raw << "' CleanTitle='" << cleanTitle << "' iId=" << iId << std::endl;
            
            int px = DluToPixels(ix, baseX, 4);
            int py = DluToPixels(iy, baseY, 8);
            int pw = DluToPixels(icx, baseX, 4);
            int ph = DluToPixels(icy, baseY, 8);

            // Offscreen or zero-sized controls are valid in Windows dialog templates
            // (e.g. hidden data-store listboxes); create them so GetDlgItem finds them.
            if (pw < 0) pw = 0;
            if (ph < 0) ph = 0;
            
            Apply3DLookControlBorder(iStyle, iExtStyle);
            uint32_t chwd = CreateGuestClassDialogControl(iClass, iTitle, iStyle, iExtStyle, px, py, pw, ph, hwnd, iId, hInstance);
            if (!chwd) chwd = s_desktop->CreateVirtualWindow(cleanTitle, px, py, pw, ph, hwnd, iId, iStyle, iExtStyle, classA);
            if (firstChild == 0) firstChild = chwd;
            // Dialog controls follow WS_VISIBLE strictly (the top-level heuristic doesn't apply).
            if (VirtualWindow* ctl = s_desktop->GetWindow(chwd)) ctl->visible = (iStyle & 0x10000000) != 0;

            // SS_BITMAP (0xE): dialog manager should auto-load the bitmap resource into static controls.
            bool isStaticClass = (classA == "Static" || classA == "STATIC" || classA == "atom:32772");
            if (isStaticClass && (iStyle & 0xF) == 0x3 && chwd != 0) LoadDialogStaticIcon(chwd, hInstance, titleA_raw);
            bool isSsBitmap = isStaticClass && ((iStyle & 0xF) == 0xE);
            if (isSsBitmap && chwd != 0) {
                void* bitmapName = nullptr;

                // ReadDlgTemplateString maps ordinal to "atom:<id>" for non-predefined ordinals.
                if (_strnicmp(titleA_raw.c_str(), "atom:", 5) == 0) {
                    uint32_t ordinalId = (uint32_t)std::atoi(titleA_raw.c_str() + 5);
                    if (ordinalId != 0) {
                        bitmapName = (void*)(uintptr_t)ordinalId;
                    }
                } else if (!titleA_raw.empty()) {
                    if (titleA_raw[0] == '#') {
                        uint32_t ordinalId = (uint32_t)std::atoi(titleA_raw.c_str() + 1);
                        if (ordinalId != 0) {
                            bitmapName = (void*)(uintptr_t)ordinalId;
                        }
                    } else {
                        uint32_t nameAddr = guest::alloc((uint32_t)titleA_raw.size() + 1);
                        if (nameAddr) {
                            uint8_t* buf = guest::ptr(nameAddr);
                            if (buf) {
                                memcpy(buf, titleA_raw.c_str(), titleA_raw.size() + 1);
                                bitmapName = (void*)(uintptr_t)nameAddr;
                            }
                        }
                    }
                }

                if (bitmapName) {
                    void* hBitmap = LoadBitmapA(hInstance, (const char*)bitmapName);
                    LOG_INFO << "[DialogControl] SS_BITMAP auto-load (modal): hwnd=" << chwd
                             << " resource='" << titleA_raw << "' hBitmap=" << (uint32_t)(uintptr_t)hBitmap << std::endl;
                    if (hBitmap) {
                        // IMAGE_BITMAP = 0
                        SendMessageA((void*)(uintptr_t)chwd, 0x0172, 0, (int32_t)(uintptr_t)hBitmap);
                    }
                }
            }
    }
    

    ApplyDialogTemplateFont(hwnd, dlgFont);
    RecordTemplateDefaultButton(hwnd);
    // The modal owner, as Windows picks it: the passed parent, or its first
    // ancestor that isn't a child window. Windows disables it before
    // WM_INITDIALOG and re-enables it in EndDialog; it also gets WM_ENTERIDLE
    // each time the dialog's queue runs dry (unless DS_NOIDLEMSG).
    const uint32_t modalOwner = ResolveModalOwner((uint32_t)(uintptr_t)hWndParent);
    if (modalOwner && modalOwner != 0x10001u) {
        s_modalOwners[hwnd] = modalOwner;
        EnableWindow((void*)(uintptr_t)modalOwner, 0);
    }
    // Direct call: the SendMessage re-entrancy guard would post this when the
    // dialog is opened from inside a guest WndProc.
    if (GetDialogProc(hwnd))
        SetDialogInitialFocus(hwnd, CallDialogMessage(hwnd, 0x0110, firstChild, (uint32_t)dwInitParam)); // WM_INITDIALOG

    // A dialog its procedure destroyed during WM_INITDIALOG returns -1.
    if (!s_desktop->IsWindowOpen(hwnd) && !s_dialogResults.count(hwnd)) return -1;

    uint32_t guestMsgAddr = guest::alloc(sizeof(GuestMsg));
    int clickCount = 0;
    bool idleSent = false;
    while (s_desktop->IsWindowOpen(hwnd)) {
        // Windows shows the dialog the first time its queue runs dry (timers
        // already due count as queued).
        ProcessTimers();
        if (ComputeThreadWakeMask(GetCurrentThreadId()) == 0) {
            ShowModalDialog(hwnd);
            if (!s_desktop->IsWindowOpen(hwnd)) break;
        }
        if (!idleSent && modalOwner && !(style & 0x0100u) /* DS_NOIDLEMSG */ &&
            ComputeThreadWakeMask(GetCurrentThreadId()) == 0) {
            idleSent = true;
            // Direct call, like WM_INITDIALOG: the SendMessage re-entrancy guard
            // would post it when the dialog runs inside a guest WndProc.
            if (IsDialogWindow(modalOwner)) CallDialogMessage(modalOwner, 0x0121, 0 /* MSGF_DIALOGBOX */, hwnd);
            else SendMessageToWndProc(modalOwner, 0x0121 /* WM_ENTERIDLE */, 0 /* MSGF_DIALOGBOX */, hwnd);
            if (!s_desktop->IsWindowOpen(hwnd)) break;
        }
        bool quit = false;
        const bool gotMessage = HostModalGetMessage(guestMsgAddr, &quit);
        if (!gotMessage && quit) {
            // WM_QUIT ends the dialog and stays in the queue for the caller's loop.
            PostQuitMessage((int)guest::rd32(guestMsgAddr + 8));
            if (!s_dialogResults.count(hwnd)) s_dialogResults[hwnd] = 1; // ended by WM_QUIT: IDOK
            if (s_desktop->IsWindowOpen(hwnd)) DestroyWindow((void*)(uintptr_t)hwnd);
            break;
        }
        if (gotMessage) {
            idleSent = false;
            GuestMsg* m = (GuestMsg*)guest::ptr(guestMsgAddr);
            if (m) {
                // Workaround for IDCANCEL (2) or IDOK (1) close
                if (m->message == 0x0111 && (m->wParam & 0xFFFF) == 2) {
                   clickCount++;
                   // If guest hasn't called EndDialog after 2 clicks, force it
                   if (clickCount >= 2) {
                       LOG_INFO << "[User32] Forced EndDialog(IDCANCEL) for HWND " << hwnd << std::endl;
                       EndDialog((HWND)(uintptr_t)hwnd, 2);
                   }
                }
                // The real DialogBox loop gives the dialog manager first pick
                // (Enter -> default button, Esc -> IDCANCEL, Tab navigation).
                const uint32_t dispatched = m->message;
                if (!IsDialogMessageA((void*)(uintptr_t)hwnd, (void*)(uintptr_t)guestMsgAddr)) {
                    TranslateMessage((void*)(uintptr_t)guestMsgAddr);
                    DispatchMessageA((void*)(uintptr_t)guestMsgAddr);
                }
                // ...or as soon as it has handled a timer message.
                if ((dispatched == 0x0113 /* WM_TIMER */ || dispatched == 0x0118 /* WM_SYSTIMER */) &&
                    s_desktop->IsWindowOpen(hwnd))
                    ShowModalDialog(hwnd);
            }
        }
    }

    // EndDialog's result; a dialog destroyed without it returns 0.
    return s_dialogResults.count(hwnd) ? s_dialogResults[hwnd] : 0;
}

int DialogBoxIndirectParamW(void* hInstance, void* hDialogTemplate, void* hWndParent, void* lpDialogFunc, uint32_t dwInitParam) { return 0; }

void* CreateDialogIndirectParamA(void* hInstance, const void* hDialogTemplate, void* hWndParent, void* lpDialogFunc, int dwInitParam) {
    if (!hDialogTemplate) return nullptr;
    
    uint8_t* startPtr = guest::ptr((uintptr_t)hDialogTemplate);
    if (!startPtr) return nullptr;
    uint8_t* ptr = startPtr;
    
    uint32_t style, extStyle;
    uint16_t cdit;
    int16_t dx, dy, dcx, dcy;
    
    bool isEx = (*(uint16_t*)ptr == 1 && *(uint16_t*)(ptr + 2) == 0xFFFF);
    if (isEx) {
        ptr += 4; // version, signature
        ptr += 4; // helpid
        extStyle = *(uint32_t*)ptr; ptr += 4;
        style = *(uint32_t*)ptr; ptr += 4;
        cdit = *(uint16_t*)ptr; ptr += 2;
        dx = *(int16_t*)ptr; ptr += 2;
        dy = *(int16_t*)ptr; ptr += 2;
        dcx = *(int16_t*)ptr; ptr += 2;
        dcy = *(int16_t*)ptr; ptr += 2;
    } else {
        style = *(uint32_t*)ptr; ptr += 4;
        extStyle = *(uint32_t*)ptr; ptr += 4;
        cdit = *(uint16_t*)ptr; ptr += 2;
        dx = *(short*)ptr; ptr += 2;
        dy = *(short*)ptr; ptr += 2;
        dcx = *(short*)ptr; ptr += 2;
        dcy = *(short*)ptr; ptr += 2;
    }
    
    // Menu, Class, Title
    ReadDlgTemplateString(ptr); // Menu
    std::wstring dlgClass = ReadDlgTemplateString(ptr); // Class
    std::wstring title = ReadDlgTemplateString(ptr);
    {
        std::wstring resolved;
        if (TryResolveOrdinalString(hInstance, title, resolved)) {
            title = resolved;
        }
    }
    
    // Font info
    uint32_t dlgFont = 0;
    if (isEx || (style & 0x40)) { // DS_SETFONT
        uint16_t pointSize = *(uint16_t*)ptr; ptr += 2;
        uint16_t weight = 400;
        uint8_t italic = 0;
        uint8_t charSet = 1; // DEFAULT_CHARSET
        if (isEx) {
            weight = *(uint16_t*)ptr; ptr += 2;
            italic = *ptr; ptr += 1;
            charSet = *ptr; ptr += 1;
        }
        std::wstring faceName = ReadDlgTemplateString(ptr);
        dlgFont = CreateDialogTemplateFont(pointSize, weight, italic != 0, charSet, faceName);
    }
    
    // Align to DWORD for first item
    ptr = startPtr + ((ptr - startPtr + 3) & ~3);
    
    std::string titleA(title.begin(), title.end());
    
    // Scale DLUs to pixels using the dialog font's base units
    int baseX = 8, baseY = 16;
    ComputeDialogBaseUnits(dlgFont, baseX, baseY);
    int x = DluToPixels(dx, baseX, 4);
    int y = DluToPixels(dy, baseY, 8);
    int cw = DluToPixels(dcx, baseX, 4);
    int ch = DluToPixels(dcy, baseY, 8);

    if (!s_desktop) return nullptr;
    NormalizeDialogStyles(style, extStyle);
    int w = 0, h = 0;
    DialogWindowSize(style, extStyle, cw, ch, w, h);
    std::string dlgClassA = ResolveDialogClassNameA(dlgClass);
    uint32_t hwnd = 0;
    uint32_t ownerHwnd = (uint32_t)(uintptr_t)hWndParent;
    if (style & 0x40000000) { // WS_CHILD: embedded in hWndParent's client area
        hwnd = s_desktop->CreateVirtualWindow(titleA, x, y, w, h, ownerHwnd, 0, style, extStyle, dlgClassA);
        // A modeless page is commonly a sibling of its tab control. Keep the
        // tab behind the page: a guest-drawn tab paints its entire client area
        // and would otherwise cover the page and all of its controls.
        if (VirtualWindow* owner = s_desktop->GetWindow(ownerHwnd)) {
            const auto siblings = owner->children;
            for (uint32_t sibling : siblings) {
                VirtualWindow* tab = s_desktop->GetWindow(sibling);
                if (!tab) continue;
                if (_stricmp(tab->className.c_str(), "SysTabControl32") == 0)
                    s_desktop->SetWindowZOrder(sibling, 1 /* HWND_BOTTOM */);
            }
        }
    } else {
        // WS_POPUP/overlapped: honor explicit template coordinates unless DS_CENTER
        // is set or the template left (x,y) at (0,0) (e.g. InstallShield wizard pages).
        int dlgX = 0;
        int dlgY = 0;
        if (!(style & 0x0800u /* DS_CENTER */) && (dx != 0 || dy != 0)) {
            dlgX = x;
            dlgY = y;
            if (!(style & 0x0001u /* DS_ABSALIGN */) && ownerHwnd) {
                if (VirtualWindow* owner = s_desktop->GetWindow(ownerHwnd)) {
                    const SDL_Point off = s_desktop->TopLevelClientOffsets(*owner);
                    dlgX += owner->rect.x + off.x;
                    dlgY += owner->rect.y + off.y;
                }
            }
        } else {
            dlgX = (s_desktop->GetScreenWidth() - w) / 2;
            dlgY = (s_desktop->GetScreenHeight() - h) / 2;
            if (VirtualWindow* owner = ownerHwnd ? s_desktop->GetWindow(ownerHwnd) : nullptr) {
                dlgX = owner->rect.x + (owner->rect.w - w) / 2;
                dlgY = owner->rect.y + (owner->rect.h - h) / 2;
            }
        }
        if (dlgX + w > s_desktop->GetScreenWidth()) dlgX = s_desktop->GetScreenWidth() - w;
        if (dlgY + h > s_desktop->GetScreenHeight()) dlgY = s_desktop->GetScreenHeight() - h;
        if (dlgX < 0) dlgX = 0;
        if (dlgY < 0) dlgY = 0;
        hwnd = s_desktop->CreateVirtualWindow(titleA, dlgX, dlgY, w, h, 0, 0, style, extStyle, dlgClassA);
        if (VirtualWindow* dlgWin = s_desktop->GetWindow(hwnd)) {
            dlgWin->ownerHandle = ownerHwnd;
        }
    }
    // CreateDialog shows the dialog only when the template has WS_VISIBLE; hidden
    // pages (InstallShield's spare progress dialogs) wait for ShowWindow.
    if (VirtualWindow* dlgWin = s_desktop->GetWindow(hwnd)) {
        dlgWin->visible = (style & 0x10000000) != 0;
        dlgWin->modelessDialog = true;
    }
    s_dialogFuncs[hwnd] = (uint32_t)(uintptr_t)lpDialogFunc;
    s_dialogBaseUnits[hwnd] = {baseX, baseY};
    LOG_INFO << "[User32] Modeless Dialog Created HWND=" << hwnd << " Items=" << cdit << std::endl;

    // Windows creates the dialog window, runs HCBT_CREATEWND and WM_NCCREATE/WM_CREATE
    // for it, and only then creates the controls. MFC attaches its pending CDialog to the
    // first HCBT_CREATEWND it sees, so a control created through CreateWindowEx (a
    // guest-class control) must not come first.
    // Associate WndProc
    static uint16_t s_dlgAtomGen = 0xE000;
    AttachDialogWindowClass(hwnd, dlgClass, s_dlgAtomGen);

    // Fire CBT hook and send creation messages so MFC can attach CWnd*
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

        uint32_t csAddr = guest::alloc(sizeof(GuestCreateStruct));
        uint8_t* csVal = guest::ptr(csAddr);
        if (csVal) {
            GuestCreateStruct* cs = (GuestCreateStruct*)csVal;
            cs->lpCreateParams = (uint32_t)dwInitParam;
            cs->hInstance = (uint32_t)(uintptr_t)hInstance;
            cs->hMenu = 0;
            cs->hwndParent = (uint32_t)(uintptr_t)hWndParent;
            cs->cy = h;
            cs->cx = w;
            cs->y = dy;
            cs->x = dx;
            cs->style = (int32_t)style;
            cs->lpszName = 0;
            cs->lpszClass = 0;
            cs->dwExStyle = (int32_t)extStyle;

            // Fire WH_CBT hook - MFC needs this to attach CWnd* to the HWND
            FireCBTCreateHook(hwnd, csAddr);

            // WM_NCCREATE/WM_CREATE go to the window proc, never the DlgProc (DWLP_DLGPROC
            // is set after creation). Plain dialogs handle them in DefDlgProc, but a CBT-time
            // subclass sees them: MFC's CFormView::OnCreate is where the view AddView()s
            // itself to its document (Monster Truck Madness 2 GetNextView NULL crash).
            SendDialogCreateMessages(hwnd, csAddr);
        }
    }

    uint32_t firstChild = 0;
    for (uint16_t i = 0; i < cdit; i++) {
        uint32_t iStyle, iExtStyle;
        int16_t ix, iy, icx, icy;
        uint32_t iId;
        
        if (isEx) {
            ptr += 4; // helpid
            iExtStyle = *(uint32_t*)ptr; ptr += 4;
            iStyle = *(uint32_t*)ptr; ptr += 4;
            ix = *(int16_t*)ptr; ptr += 2;
            iy = *(int16_t*)ptr; ptr += 2;
            icx = *(int16_t*)ptr; ptr += 2;
            icy = *(int16_t*)ptr; ptr += 2;
            iId = *(uint32_t*)ptr; ptr += 4; // DIALOGEX: a full 32-bit ID
        } else {
            iStyle = *(uint32_t*)ptr; ptr += 4;
            iExtStyle = *(uint32_t*)ptr; ptr += 4;
            ix = *(int16_t*)ptr; ptr += 2;
            iy = *(int16_t*)ptr; ptr += 2;
            icx = *(int16_t*)ptr; ptr += 2;
            icy = *(int16_t*)ptr; ptr += 2;
            iId = *(uint16_t*)ptr; ptr += 2;
        }
        
    std::wstring iClass = ReadDlgTemplateString(ptr);
    std::wstring iTitle = ReadDlgTemplateString(ptr);
    {
        std::wstring resolved;
        if (TryResolveOrdinalString(hInstance, iTitle, resolved)) {
            iTitle = resolved;
        }
    }
    uint16_t extra = *(uint16_t*)ptr; ptr += 2;
        ptr += extra;
        
        // Align to DWORD for next item
        ptr = startPtr + ((ptr - startPtr + 3) & ~3);
        
        std::string classA(iClass.begin(), iClass.end());
        std::string titleA_raw(iTitle.begin(), iTitle.end());
        std::string cleanTitle = StripAmpersands(titleA_raw);
        
        LOG_INFO << "[DialogControl-W] ClassA='" << classA << "' Title='" << titleA_raw << "' CleanTitle='" << cleanTitle << "' iId=" << iId << std::endl;
        
        int px = DluToPixels(ix, baseX, 4);
        int py = DluToPixels(iy, baseY, 8);
        int pw = DluToPixels(icx, baseX, 4);
        int ph = DluToPixels(icy, baseY, 8);

        // Offscreen or zero-sized controls are valid in Windows dialog templates
        // (e.g. hidden data-store listboxes); create them so GetDlgItem finds them.
        if (pw < 0) pw = 0;
        if (ph < 0) ph = 0;
        
        Apply3DLookControlBorder(iStyle, iExtStyle);
        uint32_t chwd = CreateGuestClassDialogControl(iClass, iTitle, iStyle, iExtStyle, px, py, pw, ph, hwnd, iId, hInstance);
        if (!chwd) chwd = s_desktop->CreateVirtualWindow(cleanTitle, px, py, pw, ph, hwnd, iId, iStyle, iExtStyle, classA);
        if (firstChild == 0) firstChild = chwd;
        // Dialog controls follow WS_VISIBLE strictly (the top-level heuristic doesn't apply).
        if (VirtualWindow* ctl = s_desktop->GetWindow(chwd)) ctl->visible = (iStyle & 0x10000000) != 0;

        // SS_BITMAP (0xE): the title field is the bitmap resource ID/name — auto-load it like the real dialog manager does
        bool isStaticClass = (classA == "Static" || classA == "STATIC" || classA == "atom:32772");
        if (isStaticClass && (iStyle & 0xF) == 0x3 && chwd != 0) LoadDialogStaticIcon(chwd, hInstance, titleA_raw);
        bool isSsBitmap    = isStaticClass && ((iStyle & 0xF) == 0xE);
        if (isSsBitmap && chwd != 0) {
            void* bitmapName = nullptr;

            // ReadDlgTemplateString maps ordinal to "atom:<id>" for non-predefined ordinals.
            if (_strnicmp(titleA_raw.c_str(), "atom:", 5) == 0) {
                uint32_t ordinalId = (uint32_t)std::atoi(titleA_raw.c_str() + 5);
                if (ordinalId != 0) {
                    bitmapName = (void*)(uintptr_t)ordinalId;
                }
            } else if (!titleA_raw.empty()) {
                if (titleA_raw[0] == '#') {
                    uint32_t ordinalId = (uint32_t)std::atoi(titleA_raw.c_str() + 1);
                    if (ordinalId != 0) {
                        bitmapName = (void*)(uintptr_t)ordinalId;
                    }
                } else {
                    // String resource name, allocate guest memory for it
                    uint32_t nameAddr = guest::alloc((uint32_t)titleA_raw.size() + 1);
                    if (nameAddr) {
                        uint8_t* buf = guest::ptr(nameAddr);
                        if (buf) {
                            memcpy(buf, titleA_raw.c_str(), titleA_raw.size() + 1);
                            bitmapName = (void*)(uintptr_t)nameAddr;
                        }
                    }
                }
            }

            if (bitmapName) {
                void* hBitmap = LoadBitmapA(hInstance, (const char*)bitmapName);
                LOG_INFO << "[DialogControl] SS_BITMAP auto-load: hwnd=" << chwd
                         << " resource='" << titleA_raw << "' hBitmap=" << (uint32_t)(uintptr_t)hBitmap << std::endl;
                if (hBitmap) {
                    // Apply via STM_SETIMAGE (IMAGE_BITMAP=0)
                    SendMessageA((void*)(uintptr_t)chwd, 0x0172, 0, (int32_t)(uintptr_t)hBitmap);
                }
            }
        }

    
    }


    // Real CreateDialog* delivers WM_INITDIALOG before returning, even when called
    // from inside a guest WndProc (Unreal asserts hWndCreated==hWnd right after), so
    // bypass the SendMessage re-entrancy guard. Common dialog dispatch keeps subclass
    // proc, DWLP_DLGPROC, and DefDlgProc split.
    ApplyDialogTemplateFont(hwnd, dlgFont);
    RecordTemplateDefaultButton(hwnd);
    if (GetDialogProc(hwnd))
        SetDialogInitialFocus(hwnd, CallDialogMessage(hwnd, 0x0110, firstChild, (uint32_t)dwInitParam)); // WM_INITDIALOG

    return (void*)(uintptr_t)hwnd;

}

int EndDialog(void* hDlg, int nResult) { 
    uint32_t handle = (uint32_t)(uintptr_t)hDlg;
    s_dialogResults[handle] = nResult;
    RemoveWindowTimers(handle);
    
    // Re-enable owner window before closing
    if (s_desktop) {
        uint32_t ownerToEnable = 0;
        if (auto it = s_modalOwners.find(handle); it != s_modalOwners.end()) {
            ownerToEnable = it->second;
            s_modalOwners.erase(it);
        }
        VirtualWindow* dlg = s_desktop->GetWindow(handle);
        if (!ownerToEnable && dlg) {
            ownerToEnable = dlg->ownerHandle ? dlg->ownerHandle : dlg->parentHandle;
        }
        if (ownerToEnable && ownerToEnable != 0x10001u && CanDeliverActivationNow(handle) &&
            CanDeliverActivationNow(ownerToEnable)) {
            // As Windows ends a dialog the program ends: the owner is enabled,
            // the dialog hidden, then the owner activated, which moves the focus.
            EnableWindow((void*)(uintptr_t)ownerToEnable, 1);
            SetWindowPos((void*)(uintptr_t)handle, nullptr, 0, 0, 0, 0,
                           0x0080u /* SWP_HIDEWINDOW */ | 0x0001u /* SWP_NOSIZE */ | 0x0002u /* SWP_NOMOVE */ |
                           0x0004u /* SWP_NOZORDER */ | 0x0010u /* SWP_NOACTIVATE */);
            if (s_activeWindow != ownerToEnable) ActivateWindowNow(ownerToEnable);
            else FocusActivatedWindow(ownerToEnable);
            dlg = s_desktop->GetWindow(handle);
        } else if (ownerToEnable && ownerToEnable != 0x10001u) {
            EnableWindow((void*)(uintptr_t)ownerToEnable, 1);
            SetActiveWindow((void*)(uintptr_t)ownerToEnable);
            SetFocus((void*)(uintptr_t)ownerToEnable);
        }
        // Destroy window to break the modal loop. What was posted to the dialog
        // and its controls goes with it, as DestroyWindow does: the activation
        // change above queued WM_ACTIVATE(WA_INACTIVE) for the dialog, and a
        // message loop that dispatched it after DialogBox returned reached a
        // dialog procedure whose stack-allocated object was gone.
        std::vector<uint32_t> doomed{handle};
        if (dlg) doomed.insert(doomed.end(), dlg->children.begin(), dlg->children.end());
        // Destroyed through DestroyWindow, so the dialog gets WM_DESTROY: an MFC
        // dialog's OnDestroy undoes what its OnInitDialog set up (a game's intro
        // restored its own cursor there, and the menu after it had none). The
        // later DestroyWindow from CDialog::DoModal finds the window gone.
        if (!DestroyWindow((void*)(uintptr_t)handle)) {
            if (std::find(doomed.begin(), doomed.end(), s_captureWindow) != doomed.end()) ReleaseCapture();
            s_desktop->CloseWindow(handle);
        }
        for (uint32_t h : doomed) DiscardQueuedMessages(h);
    }
    return 1;
}

int PopModalResult(uint32_t hwnd) {
    auto it = s_dialogResults.find(hwnd);
    int result = (it != s_dialogResults.end()) ? it->second : 0;
    s_dialogResults.erase(hwnd);
    return result;
}

void* GetDlgItem(void* hDlg, int nIDDlgItem) {
    if (!s_desktop) return nullptr;
    uint32_t parentHandle = (uint32_t)(uintptr_t)hDlg;
    
    auto findChildById = [&](uint32_t containerHandle, bool directOnly, const char* label) -> void* {
        VirtualWindow* container = s_desktop->GetWindow(containerHandle);
        if (!container) return nullptr;

        for (uint32_t childHandle : container->children) {
            // A fallback search through the queried dialog's parent can find
            // the queried dialog itself when its control ID matches. Returning
            // it makes callers that walk nested controls recurse forever.
            if (childHandle == parentHandle) continue;
            VirtualWindow* child = s_desktop->GetWindow(childHandle);
            if (child && (int)child->controlId == nIDDlgItem) {
                LOG_INFO << "[User32] GetDlgItem -> child hwnd=0x" << std::hex << childHandle
                         << " class='" << child->className << "' via=" << label
                         << " direct=1" << std::dec << std::endl;
                return (void*)(uintptr_t)childHandle;
            }
        }

        if (directOnly) return nullptr;

        for (const auto& pair : s_windowToClass) {
            uint32_t childHandle = pair.first;
            VirtualWindow* child = s_desktop->GetWindow(childHandle);
            if (!child) continue;
            if (childHandle == containerHandle || childHandle == parentHandle) continue;
            if (child->parentHandle != containerHandle && child->ownerHandle != containerHandle) continue;
            if ((int)child->controlId != nIDDlgItem) continue;

            LOG_INFO << "[User32] GetDlgItem -> child hwnd=0x" << std::hex << childHandle
                     << " class='" << child->className << "' via=" << label
                     << " direct=0" << std::dec << std::endl;
            return (void*)(uintptr_t)childHandle;
        }

        return nullptr;
    };

    VirtualWindow* parent = s_desktop->GetWindow(parentHandle);
    if (!parent) return nullptr;

    LOG_INFO << "[User32] GetDlgItem hDlg=0x" << std::hex << parentHandle
             << " id=" << std::dec << nIDDlgItem << std::endl;

    // The dialog's own children, topmost first. A plain DLGTEMPLATE stores
    // 16-bit IDs, so a 16-bit match counts when no exact one exists.
    {
        uint32_t lowMatch = 0;
        for (uint32_t c = DlgFirstChild(parentHandle), guard = 0; c && guard < 4096; c = DlgNextSibling(c), ++guard) {
            VirtualWindow* child = s_desktop->GetWindow(c);
            if (!child) continue;
            if (child->controlId == (uint32_t)nIDDlgItem) return (void*)(uintptr_t)c;
            if (!lowMatch && (child->controlId & 0xFFFFu) == ((uint32_t)nIDDlgItem & 0xFFFFu)) lowMatch = c;
        }
        if (lowMatch) return (void*)(uintptr_t)lowMatch;
    }

    if (void* direct = findChildById(parentHandle, false, "self")) {
        return direct;
    }

    // Property sheet pages often ask for controls hosted on the parent sheet.
    if (parent->parentHandle != 0) {
        if (void* viaParent = findChildById(parent->parentHandle, false, "parent")) {
            return viaParent;
        }
    }
    if (parent->ownerHandle != 0) {
        if (void* viaOwner = findChildById(parent->ownerHandle, false, "owner")) {
            return viaOwner;
        }
    }

    LOG_INFO << "[User32] GetDlgItem -> not found" << std::endl;
    return nullptr;
}

uint32_t GetDlgCtrlID(void* hWnd) {
    if (!s_desktop) return 0;
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;
    LOG_INFO << "[User32] GetDlgCtrlID hWnd=0x" << std::hex << handle << std::dec << " id=" << win->controlId << std::endl;
    return win->controlId;
}

int SetDlgItemTextA(void* hDlg, int nIDDlgItem, const char* lpString) {
    LOG_INFO << "[SetDlgItemTextA] hDlg=" << (uint32_t)(uintptr_t)hDlg << " nIDDlgItem=" << nIDDlgItem << " lpString='" << guest::read_string(lpString) << "'" << std::endl;
    void* hItem = GetDlgItem(hDlg, nIDDlgItem);
    if (hItem) {
        return SetWindowTextA(hItem, lpString);
    }
    return 0;
}

int SetDlgItemTextW(void* hDlg, int nIDDlgItem, const wchar_t* lpString) {
    void* hItem = GetDlgItem(hDlg, nIDDlgItem);
    if (hItem) {
        return SetWindowTextW((HWND)hItem, lpString);
    }
    return 0;
}

uint32_t GetDlgItemTextA(void* hDlg, int nIDDlgItem, char* lpString, int nMaxCount) {
    void* hItem = GetDlgItem(hDlg, nIDDlgItem);
    if (hItem) {
        uint32_t result = (uint32_t)GetWindowTextA(hItem, lpString, nMaxCount);
        if (lpString) {
            uint8_t* ptr = guest::ptr((uintptr_t)lpString);
            if (ptr) {
                LOG_INFO << "[GetDlgItemTextA] hDlg=" << (uint32_t)(uintptr_t)hDlg
                         << " ID=" << nIDDlgItem << " -> '" << (char*)ptr << "'" << std::endl;
            }
        }
        return result;
    }
    if (lpString && nMaxCount > 0) {
        uint8_t* ptr = guest::ptr((uintptr_t)lpString);
        if (ptr) *ptr = 0;
    }
    return 0;
}

uint32_t GetDlgItemTextW(void* hDlg, int nIDDlgItem, wchar_t* lpString, int nMaxCount) {
    void* hItem = GetDlgItem(hDlg, nIDDlgItem);
    if (hItem) {
        // Assume GetWindowTextW is implemented or we can stub it
        if (lpString && nMaxCount > 0) {
            uint16_t* ptr = (uint16_t*)guest::ptr((uintptr_t)lpString);
            if (ptr) {
                ptr[0] = 0;
                return 0;
            }
        }
    }
    return 0;
}

long SendDlgItemMessageA(void* hDlg, int nIDDlgItem, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    LOG_INFO << "[SendDlgItemMessageA] hDlg=" << (uint32_t)(uintptr_t)hDlg
             << " ID=" << nIDDlgItem
             << " Msg=0x" << std::hex << Msg << std::dec
             << " wParam=" << wParam
             << " lParam=" << lParam << std::endl;

    void* hItem = GetDlgItem(hDlg, nIDDlgItem);
    if (!hItem) {
        LOG_INFO << "[SendDlgItemMessageA] Control not found ID=" << nIDDlgItem << std::endl;
        return 0;
    }

    return SendMessageA(hItem, Msg, wParam, (int32_t)lParam);
}

long SendDlgItemMessageW(void* hDlg, int nIDDlgItem, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    LOG_INFO << "[SendDlgItemMessageW] hDlg=" << (uint32_t)(uintptr_t)hDlg
             << " ID=" << nIDDlgItem
             << " Msg=0x" << std::hex << Msg << std::dec
             << " wParam=" << wParam
             << " lParam=" << lParam << std::endl;

    void* hItem = GetDlgItem(hDlg, nIDDlgItem);
    if (!hItem) {
        LOG_INFO << "[SendDlgItemMessageW] Control not found ID=" << nIDDlgItem << std::endl;
        return 0;
    }

    return SendMessageW(hItem, Msg, wParam, lParam);
}

int IsDlgButtonChecked(void* hDlg, int nIDButton) {
    if (!s_desktop) return 0;
    void* hItem = GetDlgItem(hDlg, nIDButton);
    if (!hItem) return 0;
    uint32_t childHandle = (uint32_t)(uintptr_t)hItem;
    VirtualWindow* win = s_desktop->GetWindow(childHandle);
    return win ? win->checkState : 0;
}

int CheckRadioButton(void* hDlg, int nIDFirstButton, int nIDLastButton, int nIDCheckButton) {
    LOG_INFO << "[CheckRadioButton] hDlg=" << (uint32_t)(uintptr_t)hDlg
             << " first=" << nIDFirstButton << " last=" << nIDLastButton
             << " check=" << nIDCheckButton << std::endl;
    if (!s_desktop) return 0;
    uint32_t parentHandle = (uint32_t)(uintptr_t)hDlg;
    VirtualWindow* parent = s_desktop->GetWindow(parentHandle);
    if (!parent) return 0;
    for (uint32_t childHandle : parent->children) {
        VirtualWindow* child = s_desktop->GetWindow(childHandle);
        if (!child) continue;
        int id = (int)child->controlId;
        if (id >= nIDFirstButton && id <= nIDLastButton) {
            child->checkState = (id == nIDCheckButton) ? 1 : 0;
            s_desktop->InvalidateWindow(childHandle);
        }
    }
    return 1;
}

int CheckDlgButton(void* hDlg, int nIDButton, uint32_t uCheck) {
    if (!s_desktop) return 0;
    void* hItem = GetDlgItem(hDlg, nIDButton);
    VirtualWindow* win = hItem ? s_desktop->GetWindow((uint32_t)(uintptr_t)hItem) : nullptr;
    if (!win) return 0;
    win->checkState = (int)(uCheck & 3); // BST_UNCHECKED / BST_CHECKED / BST_INDETERMINATE
    s_desktop->InvalidateWindow(win->handle);
    return 1;
}

int SetDlgItemInt(void* hDlg, int nIDDlgItem, uint32_t uValue, int bSigned) {
    char buf[32];
    if (bSigned) snprintf(buf, sizeof(buf), "%d", (int)uValue);
    else snprintf(buf, sizeof(buf), "%u", uValue);
    
    void* hItem = GetDlgItem(hDlg, nIDDlgItem);
    if (hItem && s_desktop) {
        // buf is a host-side buffer, not a guest pointer — set the title directly
        uint32_t handle = (uint32_t)(uintptr_t)hItem;
        s_desktop->SetWindowTitle(handle, std::string(buf));
        return 1;
    }
    return 0;
}

uint32_t GetDlgItemInt(void* hDlg, int nIDDlgItem, int* lpTranslated, int bSigned) {
    // Read the control's text host-side: MyGetDlgItemTextA writes to a guest pointer,
    // and passing it a host buffer left the buffer untouched, so every call read
    // garbage and returned 0 (Doom95's "Minutes to run" check always failed).
    void* hItem = GetDlgItem(hDlg, nIDDlgItem);
    VirtualWindow* win = (hItem && s_desktop) ? s_desktop->GetWindow((uint32_t)(uintptr_t)hItem) : nullptr;
    const std::string text = win ? win->title : std::string();

    // As user32: leading blanks, an optional '-' when signed, then digits only.
    size_t i = text.find_first_not_of(" \t");
    bool neg = false;
    if (i != std::string::npos && bSigned && text[i] == '-') { neg = true; i++; }
    bool success = i != std::string::npos && i < text.size();
    uint64_t mag = 0;
    for (size_t k = i; success && k < text.size(); k++) {
        if (text[k] < '0' || text[k] > '9') { success = false; break; }
        mag = mag * 10 + (uint64_t)(text[k] - '0');
        if (mag > (bSigned ? 0x80000000ull : 0xFFFFFFFFull)) success = false;
    }
    if (success && bSigned && !neg && mag > 0x7FFFFFFFull) success = false;

    const uint32_t val = success ? (neg ? (uint32_t)(-(int64_t)mag) : (uint32_t)mag) : 0;
    if (lpTranslated) guest::wr32((uintptr_t)lpTranslated, success ? 1 : 0);
    return val;
}

int IsDialogMessageA(void* hDlg, void* lpMsg) {
    return IsDialogMessageImpl((uint32_t)(uintptr_t)hDlg, (uint32_t)(uintptr_t)lpMsg, false);
}

int IsDialogMessageW(void* hDlg, void* lpMsg) {
    return IsDialogMessageImpl((uint32_t)(uintptr_t)hDlg, (uint32_t)(uintptr_t)lpMsg, true);
}

void* GetNextDlgTabItem(void* hDlg, void* hCtl, int bPrevious) {
    return (void*)(uintptr_t)DlgNextItem((uint32_t)(uintptr_t)hDlg, (uint32_t)(uintptr_t)hCtl, bPrevious != 0, true);
}

void* GetNextDlgGroupItem(void* hDlg, void* hCtl, int bPrevious) {
    return (void*)(uintptr_t)DlgNextItem((uint32_t)(uintptr_t)hDlg, (uint32_t)(uintptr_t)hCtl, bPrevious != 0, false);
}

// MessageBox: a modal dialog of the #32770 class the dialog manager runs like
// any other, so it gets the owner's message loop, hooks and keyboard handling.
// The text is a static control with ID 0xFFFF; the buttons carry their IDOK..
// IDCONTINUE IDs, and MB_DEFBUTTONn picks the default.
static int RunMessageBoxDialog(uint32_t owner, const std::wstring& text, const std::wstring& caption, uint32_t type) {
    struct Btn { uint16_t id; const wchar_t* label; };
    std::vector<Btn> buttons;
    switch (type & 0xFu) {
    case 1: buttons = {{1, L"OK"}, {2, L"Cancel"}}; break;
    case 2: buttons = {{3, L"&Abort"}, {4, L"&Retry"}, {5, L"&Ignore"}}; break;
    case 3: buttons = {{6, L"&Yes"}, {7, L"&No"}, {2, L"Cancel"}}; break;
    case 4: buttons = {{6, L"&Yes"}, {7, L"&No"}}; break;
    case 5: buttons = {{4, L"&Retry"}, {2, L"Cancel"}}; break;
    case 6: buttons = {{2, L"Cancel"}, {10, L"&Try Again"}, {11, L"&Continue"}}; break;
    default: buttons = {{1, L"OK"}}; break;
    }
    if (type & 0x4000u) buttons.push_back({9, L"Help"}); // MB_HELP
    size_t defIndex = (type >> 8) & 0xFu; // MB_DEFBUTTON1..4
    if (defIndex >= buttons.size()) defIndex = 0;

    // Layout in dialog units: about 4 per average character, 8 per line.
    constexpr int kMargin = 7, kBtnW = 50, kBtnH = 14, kBtnGap = 4, kWrap = 70;
    int lines = 0, widest = 1;
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        const int len = (int)(end - start);
        lines += std::max(1, (len + kWrap - 1) / kWrap);
        widest = std::max(widest, std::min(len, kWrap));
        start = end + 1;
    }
    const int textW = widest * 4 + 4, textH = lines * 8;
    const int btnTotal = (int)buttons.size() * kBtnW + ((int)buttons.size() - 1) * kBtnGap;
    const int cx = std::max(textW, btnTotal) + 2 * kMargin;
    const int btnY = kMargin + textH + 10;
    const int cy = btnY + kBtnH + kMargin;

    std::vector<uint8_t> t;
    auto w16 = [&](uint32_t v) { t.push_back((uint8_t)v); t.push_back((uint8_t)(v >> 8)); };
    auto w32 = [&](uint32_t v) { w16(v & 0xFFFFu); w16(v >> 16); };
    auto str = [&](const std::wstring& v) { for (wchar_t c : v) w16((uint16_t)c); w16(0); };
    auto align = [&] { while (t.size() & 3) t.push_back(0); };
    const bool systemModal = (type & 0x1000u) && !(type & 0x2000u);
    uint32_t exStyle = 0x00010000u /* WS_EX_CONTROLPARENT */ | 0x00000100u /* WS_EX_WINDOWEDGE */;
    if (!systemModal) exStyle |= 0x00000001u; // WS_EX_DLGMODALFRAME
    if ((type & 0x40000u) || systemModal) exStyle |= 0x00000008u; // MB_TOPMOST: WS_EX_TOPMOST
    w32(0x80000000u /* WS_POPUP */ | 0x00C00000u /* WS_CAPTION */ | 0x00080000u /* WS_SYSMENU */ |
        (systemModal ? 0u : 0x80u /* DS_MODALFRAME */) | 0x100u /* DS_NOIDLEMSG */ | 0x40u /* DS_SETFONT */ |
        0x4u /* DS_3DLOOK */);
    w32(exStyle);
    w16((uint32_t)(buttons.size() + 1));
    w16(0); w16(0); w16((uint32_t)cx); w16((uint32_t)cy);
    w16(0); w16(0); // no menu, the dialog class
    str(caption);
    w16(8);
    str(L"MS Shell Dlg");
    auto item = [&](uint32_t style, int x, int y, int w, int h, uint16_t id, uint16_t atom, const std::wstring& title) {
        align();
        w32(style | 0x40000000u /* WS_CHILD */ | 0x10000000u /* WS_VISIBLE */);
        w32(0);
        w16((uint32_t)x); w16((uint32_t)y); w16((uint32_t)w); w16((uint32_t)h);
        w16(id);
        w16(0xFFFF); w16(atom);
        str(title);
        w16(0);
    };
    item(0x00020000u /* WS_GROUP */ | 0x80u /* SS_NOPREFIX */, kMargin, kMargin, textW, textH, 0xFFFF, 0x0082, text);
    int x = (cx - btnTotal) / 2;
    for (size_t i = 0; i < buttons.size(); ++i, x += kBtnW + kBtnGap)
        item(0x00010000u /* WS_TABSTOP */ | (i == 0 ? 0x00020000u : 0u) | (i == defIndex ? 1u : 0u),
             x, btnY, kBtnW, kBtnH, buttons[i].id, 0x0080, buttons[i].label);
    align();

    const uint32_t size = (uint32_t)t.size();
    const uint32_t addr = (uint32_t)(uintptr_t)VirtualAlloc(nullptr, size, 0x3000, 0x04);
    uint8_t* p = addr ? guest::ptr(addr) : nullptr;
    if (!p) return 0;
    memcpy(p, t.data(), size);
    s_pendingMessageBoxType = type | 0x80000000u;
    const int result = DialogBoxIndirectParamA(nullptr, (const void*)(uintptr_t)addr,
                                                           (void*)(uintptr_t)owner, nullptr, 0);
    s_pendingMessageBoxType = 0;
    VirtualFree((void*)(uintptr_t)addr, 0, 0x8000);
    return result;
}

int MessageBoxA(HWND hWnd, const char* text, const char* caption, uint32_t type) {
    if (!s_desktop) return 0;

    if (s_instance && s_instance->GetGameSettings().suppressMessageBox) {
        std::string textStr = guest::read_string(text);
        LOG_DEBUG << "[User32] Virtual MessageBoxA SUPPRESSED: " << textStr << std::endl;
        return IDOK;
    }
    
    std::string textStr = guest::read_string(text);
    std::string captionStr = guest::read_string(caption);
    
    LOG_DEBUG << "[User32] MessageBoxA: " << textStr << " (" << captionStr << ")" << std::endl;
    // Guest ANSI (code page 1252) to the template's UTF-16.
    auto widen = [](const std::string& a) {
        std::wstring w;
        for (unsigned char c : a) w.push_back((wchar_t)c);
        return w;
    };
    return RunMessageBoxDialog((uint32_t)(uintptr_t)hWnd, widen(textStr), caption ? widen(captionStr) : L"Error", type);
}

int MessageBoxW(HWND hWnd, const wchar_t* text, const wchar_t* caption, uint32_t type) {
    if (!s_desktop) return 0;

    if (s_instance && s_instance->GetGameSettings().suppressMessageBox) {
        std::wstring textW = guest::read_wstring(text);
        std::string textStr(textW.begin(), textW.end());
        LOG_DEBUG << "[User32] Virtual MessageBoxW SUPPRESSED: " << textStr << std::endl;
        return IDOK;
    }
    
    std::wstring textW = guest::read_wstring(text);
    std::wstring captionW = guest::read_wstring(caption);
    
    std::string textStr(textW.begin(), textW.end());
    std::string captionStr(captionW.begin(), captionW.end());
    
    LOG_DEBUG << "[User32] MessageBoxW: " << textStr << " (" << captionStr << ")" << std::endl;
    return RunMessageBoxDialog((uint32_t)(uintptr_t)hWnd, textW, caption ? captionW : L"Error", type);
}

int MessageBoxExA(HWND hWnd, const char* text, const char* caption, uint32_t type, uint16_t wLanguageId) {
    // MessageBoxExA is identical to MessageBoxA but with an extra language ID parameter.
    // The wLanguageId is ignored on modern Windows; just forward to MessageBoxA.
    (void)wLanguageId;
    return MessageBoxA(hWnd, text, caption, type);
}

int MessageBoxExW(HWND hWnd, const wchar_t* text, const wchar_t* caption, uint32_t type,
                                         uint16_t wLanguageId) {
    (void)wLanguageId; // as MessageBoxExA: the language is not used
    return MessageBoxW(hWnd, text, caption, type);
}

int FlashWindow(void* hWnd, int bInvert) {
    if (!s_desktop) return 0;
    
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    LOG_INFO << "[User32] FlashWindow(hwnd=" << std::hex << hwnd << std::dec << ", bInvert=" << bInvert << ")" << std::endl;
    
    // Just return success - we don't actually flash the window in our virtual desktop
    // but we acknowledge the call
    return 1; // TRUE
}

int FlashWindowEx(void* pfwi) { return 1; }

// buttonHandle is the clicked control (WM_COMMAND lParam); 0 = look it up by ID.
// Callers that know it must pass it: controls sharing an ID (Delphi gives every
// TButton ID 0) would otherwise report the first sibling, or none.
extern "C" void Desktop_SendButtonClick(uint32_t parentHandle, uint32_t controlId, uint32_t buttonHandle) {
    // Check if this is a message box result
    {
        std::lock_guard<std::mutex> lock(s_msgBoxMutex);
        if (s_messageBoxResults.count(parentHandle)) {
            s_messageBoxResults[parentHandle] = (int)controlId;
            s_msgBoxCv.notify_all();
            return;
        }
    }

    // WM_COMMAND = 0x0111
    // wParam = MAKEWPARAM(controlID, notificationCode) 
    // BN_CLICKED = 0
    uint32_t wParam = (uint32_t)(controlId & 0xFFFF); 
    uint32_t lParam = buttonHandle;

    // Find the child HWND for lParam
    if (!lParam && GetDesktop()) {
        for (uint32_t h = 1; h < 2000; ++h) {
            VirtualWindow* win = GetDesktop()->GetWindow(h);
            if (win && win->parentHandle == parentHandle && win->controlId == controlId) {
                lParam = h;
                break;
            }
        }
    }
    
    LOG_INFO << "[User32] Button clicked! parent=" << parentHandle 
              << " controlId=" << controlId << " buttonHWND=" << std::hex << lParam << std::dec << std::endl;
    PushMessage(parentHandle, 0x0111, wParam, lParam);
}

int DlgDirListA(void* hDlg, char* lpPathSpec, int nIDListBox, int nIDStaticPath, uint32_t uFileType) {
    LOG_INFO << "[USER32] DlgDirListA(hDlg=0x" << std::hex << (uint32_t)(uintptr_t)hDlg
             << ", lpPathSpec=0x" << (uint32_t)(uintptr_t)lpPathSpec
             << ", nIDListBox=" << std::dec << nIDListBox
             << ", nIDStaticPath=" << nIDStaticPath
             << ", uFileType=" << uFileType << ")" << std::endl;
    return 0; // FALSE — no matching files filled into list box
}

int MapDialogRect(void* hDlg, void* lpRect) {
    if (!lpRect) return 0;
    struct RECT32 { int32_t left, top, right, bottom; };
    RECT32* r = (RECT32*)guest::ptr((uintptr_t)lpRect);
    if (!r) return 0;
    // The base units the dialog was built with (the System font's 8x16 otherwise).
    int baseX = 8, baseY = 16;
    auto it = s_dialogBaseUnits.find((uint32_t)(uintptr_t)hDlg);
    if (it != s_dialogBaseUnits.end()) { baseX = it->second.first; baseY = it->second.second; }
    r->left   = DluToPixels(r->left, baseX, 4);
    r->top    = DluToPixels(r->top, baseY, 8);
    r->right  = DluToPixels(r->right, baseX, 4);
    r->bottom = DluToPixels(r->bottom, baseY, 8);
    LOG_INFO << "[USER32] MapDialogRect -> (" << r->left << "," << r->top
             << ")-(" << r->right << "," << r->bottom << ")" << std::endl;
    return 1; // TRUE
}
} // namespace User32
