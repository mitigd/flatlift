// === Desktops.cpp ===
// Description: desktop objects (CreateDesktop & co.) and the shell window.
//
// Destiny has one screen: every window is drawn on it, whatever desktop its
// thread is on. Desktops are kept as objects with the per-desktop state the
// API exposes: each thread's desktop (GetThreadDesktop/SetThreadDesktop) and
// each desktop's shell window (GetShellWindow/SetShellWindow). The default
// desktop's shell window is Explorer's "Progman" ("Program Manager"), created
// on first use; it stays hidden since Destiny draws no desktop behind it.
#include "user32_internal.hpp"
#include <map>
#include <vector>
#include <string>

namespace User32 {
namespace {

struct DesktopObject {
    std::string name;
    uint32_t shellWindow = 0;
    int refs = 1;
};

constexpr uint32_t kDefaultDesktopHandle = 0x30; // what XP hands a process for "Default"
std::map<uint32_t, DesktopObject> s_desktopObjects = {{kDefaultDesktopHandle, {"Default", 0, 1}}};
std::map<uint32_t, uint32_t> s_threadDesktops; // guest thread id -> desktop handle
uint32_t s_nextDesktopHandle = 0x34;
uint32_t s_inputDesktop = kDefaultDesktopHandle;

uint32_t CurrentThreadDesktop() {
    auto it = s_threadDesktops.find(GetCurrentThreadId());
    return it != s_threadDesktops.end() ? it->second : kDefaultDesktopHandle;
}

DesktopObject* FindDesktop(uint32_t handle) {
    auto it = s_desktopObjects.find(handle);
    return it != s_desktopObjects.end() ? &it->second : nullptr;
}

uint32_t FindDesktopByName(const std::string& name) {
    for (auto& kv : s_desktopObjects)
        if (_stricmp(kv.second.name.c_str(), name.c_str()) == 0) return kv.first;
    return 0;
}

uint32_t CreateOrOpenDesktop(const std::string& name, bool create) {
    if (name.empty()) {
        guest::set_last_error(123); // ERROR_INVALID_NAME
        return 0;
    }
    if (uint32_t h = FindDesktopByName(name)) {
        s_desktopObjects[h].refs++;
        return h;
    }
    if (!create) {
        guest::set_last_error(2); // ERROR_FILE_NOT_FOUND
        return 0;
    }
    const uint32_t h = s_nextDesktopHandle;
    s_nextDesktopHandle += 4;
    s_desktopObjects[h] = {name, 0, 1};
    return h;
}

} // namespace

void* CreateDesktopA(const char* lpszDesktop, const char* lpszDevice, void* pDevmode,
                                            uint32_t dwFlags, uint32_t dwDesiredAccess, void* lpsa) {
    const std::string name = lpszDesktop ? guest::read_string(lpszDesktop) : std::string();
    const uint32_t h = CreateOrOpenDesktop(name, true);
    LOG_INFO << "[User32] CreateDesktopA '" << name << "' -> 0x" << std::hex << h << std::dec << std::endl;
    return (void*)(uintptr_t)h;
}

void* CreateDesktopW(const wchar_t* lpszDesktop, const wchar_t* lpszDevice, void* pDevmode,
                                            uint32_t dwFlags, uint32_t dwDesiredAccess, void* lpsa) {
    std::wstring w = lpszDesktop ? guest::read_wstring(lpszDesktop) : std::wstring();
    return (void*)(uintptr_t)CreateOrOpenDesktop(std::string(w.begin(), w.end()), true);
}

void* OpenDesktopA(const char* lpszDesktop, uint32_t dwFlags, int fInherit, uint32_t dwDesiredAccess) {
    const std::string name = lpszDesktop ? guest::read_string(lpszDesktop) : std::string();
    return (void*)(uintptr_t)CreateOrOpenDesktop(name, false);
}

void* OpenDesktopW(const wchar_t* lpszDesktop, uint32_t dwFlags, int fInherit, uint32_t dwDesiredAccess) {
    std::wstring w = lpszDesktop ? guest::read_wstring(lpszDesktop) : std::wstring();
    return (void*)(uintptr_t)CreateOrOpenDesktop(std::string(w.begin(), w.end()), false);
}

void* OpenInputDesktop(uint32_t dwFlags, int fInherit, uint32_t dwDesiredAccess) {
    s_desktopObjects[s_inputDesktop].refs++;
    return (void*)(uintptr_t)s_inputDesktop;
}

// The process window station. Destiny draws one interactive screen, so this is
// a single visible "WinSta0" with the default desktop attached.
constexpr uint32_t kProcessWindowStationHandle = 0x28;

void* GetProcessWindowStation() {
    return (void*)(uintptr_t)kProcessWindowStationHandle;
}

// GetUserObjectInformation for a desktop or the process window station:
// UOI_FLAGS (USEROBJECTFLAGS), UOI_NAME and UOI_TYPE. The needed size, in bytes
// with the terminator, always goes to lpnLengthNeeded; a short buffer fails with
// ERROR_INSUFFICIENT_BUFFER.
static int GetDesktopObjectInformation(void* hObj, int nIndex, void* pvInfo, uint32_t nLength,
                                       uint32_t* lpnLengthNeeded, bool wide) {
    const uint32_t handle = (uint32_t)(uintptr_t)hObj;
    DesktopObject* desk = FindDesktop(handle);
    const bool station = handle == kProcessWindowStationHandle;
    if (!desk && !station) {
        guest::set_last_error(6); // ERROR_INVALID_HANDLE
        return 0;
    }
    std::vector<uint8_t> data;
    auto putString = [&](const std::string& text) {
        for (char c : text) {
            data.push_back((uint8_t)c);
            if (wide) data.push_back(0);
        }
        data.push_back(0);
        if (wide) data.push_back(0);
    };
    switch (nIndex) {
    case 1: { // UOI_FLAGS: { BOOL fInherit; BOOL fReserved; DWORD dwFlags; }
        data.assign(12, 0);
        if (station) data[8] = 1; // WSF_VISIBLE
        break;
    }
    case 2: putString(station ? "WinSta0" : desk->name); break; // UOI_NAME
    case 3: putString(station ? "WindowStation" : "Desktop"); break; // UOI_TYPE
    default:
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    if (lpnLengthNeeded) guest::wr32((uintptr_t)lpnLengthNeeded, (uint32_t)data.size());
    if (!pvInfo || nLength < data.size()) {
        guest::set_last_error(122); // ERROR_INSUFFICIENT_BUFFER
        return 0;
    }
    guest::write((uintptr_t)pvInfo, data.data(), data.size());
    return 1;
}

int GetUserObjectInformationA(void* hObj, int nIndex, void* pvInfo, uint32_t nLength,
                                                      uint32_t* lpnLengthNeeded) {
    return GetDesktopObjectInformation(hObj, nIndex, pvInfo, nLength, lpnLengthNeeded, false);
}

int GetUserObjectInformationW(void* hObj, int nIndex, void* pvInfo, uint32_t nLength,
                                                      uint32_t* lpnLengthNeeded) {
    return GetDesktopObjectInformation(hObj, nIndex, pvInfo, nLength, lpnLengthNeeded, true);
}

int CloseDesktop(void* hDesktop) {
    const uint32_t h = (uint32_t)(uintptr_t)hDesktop;
    DesktopObject* d = FindDesktop(h);
    if (!d) {
        guest::set_last_error(6); // ERROR_INVALID_HANDLE
        return 0;
    }
    if (h != kDefaultDesktopHandle && --d->refs <= 0) {
        bool inUse = h == s_inputDesktop;
        for (auto& kv : s_threadDesktops) inUse |= kv.second == h;
        if (!inUse) s_desktopObjects.erase(h);
    }
    return 1;
}

int SwitchDesktop(void* hDesktop) {
    const uint32_t h = (uint32_t)(uintptr_t)hDesktop;
    if (!FindDesktop(h)) {
        guest::set_last_error(6); // ERROR_INVALID_HANDLE
        return 0;
    }
    s_inputDesktop = h;
    return 1;
}

void* GetThreadDesktop(uint32_t dwThreadId) {
    auto it = s_threadDesktops.find(dwThreadId);
    return (void*)(uintptr_t)(it != s_threadDesktops.end() ? it->second : kDefaultDesktopHandle);
}

int SetThreadDesktop(void* hDesktop) {
    const uint32_t h = (uint32_t)(uintptr_t)hDesktop;
    if (!FindDesktop(h)) {
        guest::set_last_error(6); // ERROR_INVALID_HANDLE
        return 0;
    }
    s_threadDesktops[GetCurrentThreadId()] = h;
    return 1;
}

// Explorer's desktop window on the default desktop, as XP has it.
static void EnsureDefaultShellWindow() {
    static bool s_created = false;
    if (s_created || !s_desktop) return;
    s_created = true;
    const uint32_t style = 0x86000000u;   // WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN (shown on XP; hidden here)
    const uint32_t exStyle = 0x00000080u; // WS_EX_TOOLWINDOW
    const uint32_t hwnd = s_desktop->CreateVirtualWindow(
        "Program Manager", 0, 0, User32::display_mode().width, User32::display_mode().height, 0, 0, style, exStyle, "Progman");
    if (VirtualWindow* w = s_desktop->GetWindow(hwnd)) {
        w->visible = false;
        w->guestShown = false;
    }
    s_desktopObjects[kDefaultDesktopHandle].shellWindow = hwnd;
}

void* GetShellWindow() {
    if (CurrentThreadDesktop() == kDefaultDesktopHandle) EnsureDefaultShellWindow();
    DesktopObject* d = FindDesktop(CurrentThreadDesktop());
    if (d && d->shellWindow && !(s_desktop && s_desktop->GetWindow(d->shellWindow))) d->shellWindow = 0; // destroyed
    return (void*)(uintptr_t)(d ? d->shellWindow : 0);
}

// SetShellWindowEx as XP has it: one shell window per desktop, never a topmost
// window; the shell (and its list view) go to the bottom of the Z order.
int SetShellWindowEx(void* hwndShell, void* hwndListView) {
    if (CurrentThreadDesktop() == kDefaultDesktopHandle) EnsureDefaultShellWindow();
    DesktopObject* d = FindDesktop(CurrentThreadDesktop());
    if (!d || GetShellWindow()) return 0;
    const uint32_t shell = (uint32_t)(uintptr_t)hwndShell;
    const uint32_t list = (uint32_t)(uintptr_t)hwndListView;
    VirtualWindow* sw = s_desktop ? s_desktop->GetWindow(shell) : nullptr;
    if (!sw) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    if (sw->extStyle & 0x8u) return 0; // WS_EX_TOPMOST
    if (list && list != shell) {
        VirtualWindow* lw = s_desktop->GetWindow(list);
        if (lw && (lw->extStyle & 0x8u)) return 0;
        SetWindowPos(hwndListView, (void*)1 /* HWND_BOTTOM */, 0, 0, 0, 0, 0x0013 /* NOSIZE|NOMOVE|NOACTIVATE */);
    }
    SetWindowPos(hwndShell, (void*)1 /* HWND_BOTTOM */, 0, 0, 0, 0, 0x0013);
    d->shellWindow = shell;
    return 1;
}

int SetShellWindow(void* hwndShell) {
    return SetShellWindowEx(hwndShell, hwndShell);
}

// The shell window keeps WS_EX_TOPMOST off (SetWindowLong can't make it topmost).
bool IsShellWindowHandle(uint32_t hwnd) {
    for (auto& kv : s_desktopObjects)
        if (hwnd && kv.second.shellWindow == hwnd) return true;
    return false;
}
} // namespace User32
