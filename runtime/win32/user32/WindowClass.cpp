// Description: Window class registration and class info APIs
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

// Superclassing (Delphi's TButton/TEdit/TRichEdit, MFC, OWL): the program asks
// GetClassInfo for a built-in control class, then registers its own class with its
// own window procedure that forwards to the saved built-in one. Remember the
// built-in class looked up last so RegisterClass can record it as the new class's
// base; the host then draws and handles those windows as that control. A later
// lookup of a registered class (no registration follows) clears it.
namespace User32 {
static std::wstring s_pendingSuperclassBase;

static std::wstring TakePendingSuperclassBase() {
    std::wstring base;
    base.swap(s_pendingSuperclassBase);
    return base;
}

uint16_t RegisterClassA(const void* lpWndClass) {
    LOG_INFO << "[API] RegisterClassA" << std::endl;
    
    uint8_t* base = guest::ptr((uintptr_t)lpWndClass);
    if (!base) return 0;
    
    // WNDCLASSA layout:
    // 0: style (4)
    // 4: lpfnWndProc (4)
    // 8: cbClsExtra (4)
    // 12: cbWndExtra (4)
    // ...
    // 36: lpszClassName (4)
    
    uint32_t style = *(uint32_t*)(base + 0);
    uint32_t wndProc = *(uint32_t*)(base + 4);
    int cbClsExtra = *(int*)(base + 8);
    int cbWndExtra = *(int*)(base + 12);
    uint32_t hInstance = *(uint32_t*)(base + 16);
    uint32_t hIcon = *(uint32_t*)(base + 20);
    uint32_t hCursor = *(uint32_t*)(base + 24);
    uint32_t hbrBackground = *(uint32_t*)(base + 28);
    uint32_t menuNamePtr = *(uint32_t*)(base + 32);
    uint32_t classNamePtr = *(uint32_t*)(base + 36);
    
    std::string className;
    if (classNamePtr < 0x10000) {
        className = "atom:" + std::to_string(classNamePtr);
    } else {
        className = guest::read_string((const char*)(uintptr_t)classNamePtr);
    }
    
    uint16_t atom = s_nextClassAtom++;
    
    WindowClassInfo info;
    info.style = style;
    info.lpfnWndProc = wndProc;
    info.cbClsExtra = cbClsExtra;
    info.cbWndExtra = cbWndExtra;
    info.hInstance = hInstance;
    info.hIcon = hIcon;
    info.hCursor = hCursor;
    info.hbrBackground = hbrBackground;
    if (menuNamePtr >= 0x10000) {
        std::string menuName = guest::read_string((const char*)(uintptr_t)menuNamePtr);
        info.menuName = guest::widen_ansi(menuName);
    } else if (menuNamePtr != 0) {
        info.menuName = L"#" + std::to_wstring(menuNamePtr);
    }
    
    info.className = guest::widen_ansi(className);
    
    info.baseClassName = TakePendingSuperclassBase();
    s_windowClasses[atom] = info;
    // s_namedClasses[className] = atom; 
    
    LOG_INFO << "  Registered Class '" << className << "' hCursor=0x" << std::hex << hCursor << " Atom=" << atom << " WndProc=" << wndProc << std::dec << std::endl;
    return atom;
}

uint16_t RegisterClassExA(const void* lpwcx) {
    LOG_INFO << "[User32] RegisterClassExA" << std::endl;
    // Same as RegisterClassA really
    
    uint8_t* base = guest::ptr((uintptr_t)lpwcx);
    if (!base) return 0;
    
    // WNDCLASSEXA structure
    // cbSize(0), style(4), lpfnWndProc(8), cbClsExtra(12), cbWndExtra(16), 
    // hInstance(20), hIcon(24), hCursor(28), hbrBackground(32), 
    // lpszMenuName(36), lpszClassName(40), hIconSm(44)
    uint32_t style = *(uint32_t*)(base + 4);
    uint32_t wndProc = *(uint32_t*)(base + 8);
    int cbClsExtra = *(int*)(base + 12);
    int cbWndExtra = *(int*)(base + 16);
    uint32_t hInstance = *(uint32_t*)(base + 20);
    uint32_t hIcon = *(uint32_t*)(base + 24);
    uint32_t hCursor = *(uint32_t*)(base + 28);
    uint32_t hbrBackground = *(uint32_t*)(base + 32);
    LOG_INFO << "[User32] RegisterClassExA hCursor=0x" << std::hex << hCursor << std::dec << std::endl;
    uint32_t menuNamePtr = *(uint32_t*)(base + 36);
    uint32_t classNamePtr = *(uint32_t*)(base + 40);
    uint32_t hIconSm = *(uint32_t*)(base + 44);
    
    std::string className;
    if (classNamePtr < 0x10000) {
        className = "atom:" + std::to_string(classNamePtr);
    } else {
        className = guest::read_string((const char*)(uintptr_t)classNamePtr);
    }
    
    uint16_t atom = s_nextClassAtom++;
    
    WindowClassInfo info;
    info.style = style;
    info.lpfnWndProc = wndProc;
    info.cbClsExtra = cbClsExtra;
    info.cbWndExtra = cbWndExtra;
    info.hInstance = hInstance;
    info.hIcon = hIcon;
    info.hIconSm = hIconSm;
    info.hCursor = hCursor;
    info.hbrBackground = hbrBackground;
    if (menuNamePtr >= 0x10000) {
        std::string menuName = guest::read_string((const char*)(uintptr_t)menuNamePtr);
        info.menuName = guest::widen_ansi(menuName);
    } else if (menuNamePtr != 0) {
        info.menuName = L"#" + std::to_wstring(menuNamePtr);
    }
    
    info.className = guest::widen_ansi(className);
    
    info.baseClassName = TakePendingSuperclassBase();
    s_windowClasses[atom] = info;
    LOG_INFO << "  Registered ClassEx '" << className << "' Atom=" << std::hex << atom << std::dec << " WndProc=0x" << std::hex << wndProc << std::dec << std::endl;
    
    return atom;
}

uint16_t RegisterClassW(const void* lpWndClass) {
    if (!lpWndClass) return 0;
    
    uint8_t* base = guest::ptr((uintptr_t)lpWndClass);
    if (!base) return 0;
    
    // WNDCLASSW layout:
    uint32_t style = *(uint32_t*)(base + 0);
    uint32_t classNamePtr = *(uint32_t*)(base + 36);
    
    std::wstring className;
    if (classNamePtr > 0x10000) {
        className = guest::read_wstring((const wchar_t*)(uintptr_t)classNamePtr);
    } else {
        className = L"#" + std::to_wstring(classNamePtr);
    }

    uint32_t wndProc = *(uint32_t*)(base + 4);
    int cbClsExtra = *(int*)(base + 8);
    int cbWndExtra = *(int*)(base + 12);
    uint32_t hInstance = *(uint32_t*)(base + 16);
    uint32_t hIcon = *(uint32_t*)(base + 20);
    uint32_t hCursor = *(uint32_t*)(base + 24);
    uint32_t hbrBackground = *(uint32_t*)(base + 28);
    uint32_t menuNamePtr = *(uint32_t*)(base + 32);

    uint16_t atom = s_nextClassAtom++;
    
    WindowClassInfo info;
    info.style = style;
    info.lpfnWndProc = wndProc;
    info.cbClsExtra = cbClsExtra;
    info.cbWndExtra = cbWndExtra;
    info.hInstance = hInstance;
    info.hIcon = hIcon;
    info.hCursor = hCursor;
    info.hbrBackground = hbrBackground;
    if (menuNamePtr >= 0x10000) {
        info.menuName = guest::read_wstring((const wchar_t*)(uintptr_t)menuNamePtr);
    } else if (menuNamePtr != 0) {
        info.menuName = L"#" + std::to_wstring(menuNamePtr);
    }
    info.className = className;
    
    info.baseClassName = TakePendingSuperclassBase();
    s_windowClasses[atom] = info;

    std::string classNameA(className.begin(), className.end());
    LOG_INFO << "[User32] Registered ClassW '" << classNameA << "' hCursor=0x" << std::hex << hCursor << " Atom=" << atom << " WndProc=" << wndProc << std::dec << std::endl;
    return atom;
}

uint16_t RegisterClassExW(const void* lpwcx) {
    if (!lpwcx) return 0;
    
    uint8_t* base = guest::ptr((uintptr_t)lpwcx);
    if (!base) return 0;
    
    // WNDCLASSEXW structure
    uint32_t style = *(uint32_t*)(base + 4);
    uint32_t wndProc = *(uint32_t*)(base + 8);
    int cbClsExtra = *(int*)(base + 12);
    int cbWndExtra = *(int*)(base + 16);
    uint32_t hInstance = *(uint32_t*)(base + 20);
    uint32_t hIcon = *(uint32_t*)(base + 24);
    uint32_t hCursor = *(uint32_t*)(base + 28);
    uint32_t hbrBackground = *(uint32_t*)(base + 32);
    LOG_INFO << "[User32] RegisterClassExW hCursor=0x" << std::hex << hCursor << std::dec << std::endl;
    uint32_t menuNamePtr = *(uint32_t*)(base + 36);
    uint32_t classNamePtr = *(uint32_t*)(base + 40);
    uint32_t hIconSm = *(uint32_t*)(base + 44);
    
    std::wstring className;
    if (classNamePtr < 0x10000) {
        className = L"atom:" + std::to_wstring(classNamePtr);
    } else {
        className = guest::read_wstring((const wchar_t*)(uintptr_t)classNamePtr);
    }
    
    uint16_t atom = s_nextClassAtom++;
    
    WindowClassInfo info;
    info.style = style;
    info.lpfnWndProc = wndProc;
    info.cbClsExtra = cbClsExtra;
    info.cbWndExtra = cbWndExtra;
    info.hInstance = hInstance;
    info.hIcon = hIcon;
    info.hCursor = hCursor;
    info.hbrBackground = hbrBackground;
    info.hIconSm = hIconSm;
    if (menuNamePtr >= 0x10000) {
        info.menuName = guest::read_wstring((const wchar_t*)(uintptr_t)menuNamePtr);
    } else if (menuNamePtr != 0) {
        info.menuName = L"#" + std::to_wstring(menuNamePtr);
    }
    info.className = className;
    
    info.baseClassName = TakePendingSuperclassBase();
    s_windowClasses[atom] = info;
    std::string classNameA(className.begin(), className.end());
    LOG_INFO << "[User32] Registered ClassExW '" << classNameA << "' Atom=" << std::hex << atom << std::dec << " WndProc=0x" << std::hex << wndProc << std::dec << std::endl;
    
    return atom;
}


// UnregisterClass (XP): the class by atom, or by name among the classes this
// module registered; it fails while windows of the class exist, and takes its
// CS_CLASSDC DC with it.
static int UnregisterClassImpl(bool byAtom, uint16_t atom, const std::wstring& name, uint32_t hInstance) {
    auto found = s_windowClasses.end();
    if (byAtom) {
        found = s_windowClasses.find(atom);
    } else {
        for (auto it = s_windowClasses.begin(); it != s_windowClasses.end(); ++it) {
            if (_wcsicmp(it->second.className.c_str(), name.c_str()) != 0) continue;
            if (hInstance && it->second.hInstance && it->second.hInstance != hInstance) continue;
            found = it;
            break;
        }
    }
    if (found == s_windowClasses.end()) {
        guest::set_last_error(1411); // ERROR_CLASS_DOES_NOT_EXIST
        return 0;
    }
    for (const auto& w : s_windowToClass)
        if (w.second == found->first) {
            guest::set_last_error(1412); // ERROR_CLASS_HAS_WINDOWS
            return 0;
        }
    FreeClassDC(found->first);
    s_windowClasses.erase(found);
    return 1;
}

int UnregisterClassA(const char* lpClassName, void* hInstance) {
    const uint32_t inst = (uint32_t)(uintptr_t)hInstance;
    if ((uintptr_t)lpClassName < 0x10000)
        return UnregisterClassImpl(true, (uint16_t)(uintptr_t)lpClassName, std::wstring(), inst);
    std::string className = guest::read_string(lpClassName);
    LOG_INFO << "[User32] UnregisterClassA '" << className << "'" << std::endl;
    return UnregisterClassImpl(false, 0, guest::widen_ansi(className), inst);
}

int UnregisterClassW(const wchar_t* lpClassName, void* hInstance) {
    const uint32_t inst = (uint32_t)(uintptr_t)hInstance;
    if ((uintptr_t)lpClassName < 0x10000)
        return UnregisterClassImpl(true, (uint16_t)(uintptr_t)lpClassName, std::wstring(), inst);
    return UnregisterClassImpl(false, 0, guest::read_wstring(lpClassName), inst);
}

// Windows created outside RegisterClass/CreateWindow bookkeeping (dialog templates,
// mirrored controls) still carry their class on the desktop window. InstallShield
// walks dialog children with GetClassName to find the statics it customises.
static bool ResolveDesktopClassName(uint32_t hwnd, std::string& out) {
    Desktop* desktop = GetDesktop();
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || win->className.empty()) return false;
    std::string lower = win->className;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (lower == "dialog" || lower == "atom:32770") out = "#32770";
    else if (lower == "atom:32768") out = "Button";
    else if (lower == "atom:32769") out = "Edit";
    else if (lower == "atom:32771") out = "ListBox";
    else if (lower == "atom:32772") out = "Static";
    else if (lower == "atom:32773") out = "ComboBox";
    else if (lower.rfind("atom:", 0) == 0) return false;
    else out = win->className;
    return true;
}

int GetClassNameA(HWND hWnd, char* lpClassName, int nMaxCount) {
    if (!lpClassName || nMaxCount <= 0) return 0;
    
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    
    std::string className;
    // Check if window exists in our class map
    if (s_windowToClass.find(hwnd) == s_windowToClass.end()) {
        if (!ResolveDesktopClassName(hwnd, className)) {
            LOG_INFO << "[User32] GetClassNameA: HWND " << hwnd << " not found in class map" << std::endl;
            return 0;
        }
    } else if (s_windowClasses.count(s_windowToClass[hwnd]) &&
               !s_windowClasses[s_windowToClass[hwnd]].className.empty()) {
        uint16_t atom = s_windowToClass[hwnd];
        std::wstring wClass = s_windowClasses[atom].className;
        className = std::string(wClass.begin(), wClass.end());
    } else {
        uint16_t atom = s_windowToClass[hwnd];
        // Check for fake atoms for standard controls
        if (atom == kEditClassAtom) className = "Edit";
        else if (atom == kButtonClassAtom) className = "Button";
        else if (atom == kStaticClassAtom) className = "Static";
        else if (!ResolveDesktopClassName(hwnd, className)) {
             LOG_INFO << "[User32] GetClassNameA: Atom " << std::hex << atom << std::dec << " not found" << std::endl;
             return 0;
        }
    }
    
    LOG_INFO << "[User32] GetClassNameA(" << hwnd << ") -> " << className << std::endl;
    
    // Copy to guest memory
    uint8_t* dest = guest::ptr((uintptr_t)lpClassName);
    if (dest) {
        int copyLen = std::min((int)className.length(), nMaxCount - 1);
        memcpy(dest, className.c_str(), copyLen);
        dest[copyLen] = 0; // Null terminate
        return copyLen;
    }
    
    return 0;
}

int GetClassNameW(HWND hWnd, wchar_t* lpClassName, int nMaxCount) {
    if (!lpClassName || nMaxCount <= 0) return 0;
    
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    
    std::wstring className;
    std::string desktopClass;
    if (s_windowToClass.find(hwnd) == s_windowToClass.end()) {
        if (!ResolveDesktopClassName(hwnd, desktopClass)) return 0;
        className.assign(desktopClass.begin(), desktopClass.end());
    } else if (s_windowClasses.count(s_windowToClass[hwnd]) &&
               !s_windowClasses[s_windowToClass[hwnd]].className.empty()) {
        className = s_windowClasses[s_windowToClass[hwnd]].className;
    } else {
        uint16_t atom = s_windowToClass[hwnd];
        if (atom == kEditClassAtom) className = L"Edit";
        else if (atom == kButtonClassAtom) className = L"Button";
        else if (atom == kStaticClassAtom) className = L"Static";
        else if (ResolveDesktopClassName(hwnd, desktopClass)) {
            className.assign(desktopClass.begin(), desktopClass.end());
        } else return 0;
    }
    
    uint8_t* dest = guest::ptr((uintptr_t)lpClassName);
    if (dest) {
        int copyLen = std::min((int)className.length(), nMaxCount - 1);
        uint16_t* wideDest = (uint16_t*)dest;
        for (int i = 0; i < copyLen; ++i) wideDest[i] = (uint16_t)className[i];
        wideDest[copyLen] = 0;
        return copyLen;
    }
    
    return 0;
}

// Class fields by GetClassLong index, as XP has them. Index >= 0 reads the
// class extra bytes; anything else fails ERROR_INVALID_INDEX.
uint32_t GetClassLongA(void* hWnd, int nIndex) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    auto it = s_windowToClass.find(handle);
    if (it == s_windowToClass.end() || !s_windowClasses.count(it->second)) {
        // Built-in control classes have no registered record.
        if (!s_desktop || !s_desktop->GetWindow(handle)) guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    const uint16_t atom = it->second;
    WindowClassInfo& info = s_windowClasses[atom];
    if (nIndex >= 0) {
        if ((int64_t)nIndex + 4 > info.cbClsExtra) {
            guest::set_last_error(1413); // ERROR_INVALID_INDEX
            return 0;
        }
        if (info.classExtra.size() < (size_t)info.cbClsExtra) info.classExtra.resize(info.cbClsExtra, 0);
        uint32_t v = 0;
        memcpy(&v, info.classExtra.data() + nIndex, 4);
        return v;
    }
    switch (nIndex) {
        case -10: return info.hbrBackground;          // GCL_HBRBACKGROUND
        case -12: return info.hCursor;                // GCL_HCURSOR
        case -14: return info.hIcon;                  // GCL_HICON
        case -16: return info.hInstance;              // GCL_HMODULE
        case -18: return (uint32_t)info.cbWndExtra;   // GCL_CBWNDEXTRA
        case -20: return (uint32_t)info.cbClsExtra;   // GCL_CBCLSEXTRA
        case -24: return info.lpfnWndProc;            // GCL_WNDPROC
        case -26: return info.style;                  // GCL_STYLE
        case -32: return atom;                        // GCW_ATOM
        case -34: return info.hIconSm;                // GCL_HICONSM
        case -8:  return 0;                           // GCL_MENUNAME: no guest copy of the name is kept
    }
    guest::set_last_error(1413); // ERROR_INVALID_INDEX
    return 0;
}

// Built-in control classes are not in s_windowClasses and have no guest window
// procedure. They report the DefWindowProc sentinel that CallWindowProcA/W accept,
// so programs that superclass them (GetClassInfo, then CallWindowProc on the
// saved proc) fall back to default handling.
static constexpr uint32_t kSystemClassWndProcSentinel = 0xFFFFFFFFu;

bool IsSystemControlClass(const std::wstring& name) {
    static const wchar_t* const kNames[] = {
        L"BUTTON", L"EDIT", L"STATIC", L"LISTBOX", L"COMBOBOX", L"COMBOLBOX",
        L"SCROLLBAR", L"MDICLIENT", L"RICHEDIT", L"RICHEDIT20A", L"RICHEDIT20W", L"RICHEDIT50W", L"#32768", L"#32769", L"#32770", L"#32771", L"#32772",
        // comctl32 common controls
        L"MSCTLS_TRACKBAR32", L"MSCTLS_PROGRESS32", L"MSCTLS_UPDOWN32", L"MSCTLS_STATUSBAR32",
        L"MSCTLS_HOTKEY32", L"SYSLISTVIEW32", L"SYSTREEVIEW32", L"SYSTABCONTROL32",
        L"SYSHEADER32", L"SYSANIMATE32", L"SYSDATETIMEPICK32", L"SYSMONTHCAL32",
        L"TOOLBARWINDOW32", L"TOOLTIPS_CLASS32", L"REBARWINDOW32", L"COMBOBOXEX32",
    };
    for (const wchar_t* n : kNames) {
        if (name.size() != wcslen(n)) continue;
        bool eq = true;
        for (size_t i = 0; i < name.size() && eq; i++) eq = towupper(name[i]) == (wint_t)n[i];
        if (eq) return true;
    }
    return false;
}

// XP's built-in class styles, shared by the A/W and Ex class-info queries.
static uint32_t SystemControlClassStyle(const std::wstring& name) {
    if (_wcsicmp(name.c_str(), L"Button") == 0 ||
        _wcsicmp(name.c_str(), L"ComboBox") == 0 ||
        _wcsicmp(name.c_str(), L"ScrollBar") == 0)
        return 0x008B; // CS_PARENTDC | CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW
    if (_wcsicmp(name.c_str(), L"Edit") == 0 ||
        _wcsicmp(name.c_str(), L"ListBox") == 0 ||
        _wcsicmp(name.c_str(), L"Static") == 0)
        return 0x0088; // CS_PARENTDC | CS_DBLCLKS
    if (_wcsicmp(name.c_str(), L"ComboLBox") == 0 || name == L"#32768" || name == L"#32770")
        return 0x0808; // CS_SAVEBITS | CS_DBLCLKS
    if (name == L"#32769") return 0x0008; // desktop: CS_DBLCLKS
    if (name == L"#32771") return 0x0803; // task switch: CS_SAVEBITS | CS_HREDRAW | CS_VREDRAW
    return 0;
}

uint16_t FindGuestWindowClass(const std::wstring& name) {
    for (const auto& pair : s_windowClasses) {
        if (!pair.second.isDialog && pair.second.lpfnWndProc &&
            _wcsicmp(pair.second.className.c_str(), name.c_str()) == 0)
            return pair.first;
    }
    return 0;
}

// comctl32 classes Wine registers lazily (its v5 class table). The HLE draws and
// handles list view, tree view, up-down, toolbar and status bar itself, so those
// stay HLE; the rest have no HLE implementation and use Wine's control.
static bool IsLazyComctl32Class(const std::wstring& name) {
    static const wchar_t* const kNames[] = {
        L"ComboBoxEx32", L"msctls_hotkey32", L"msctls_progress32", L"msctls_trackbar32",
        L"NativeFontCtl", L"ReBarWindow32", L"SysAnimate32", L"SysDateTimePick32",
        L"SysHeader32", L"SysIPAddress32", L"SysMonthCal32", L"SysPager",
        L"SysTabControl32", L"tooltips_class32",
    };
    for (const wchar_t* n : kNames)
        if (_wcsicmp(n, name.c_str()) == 0) return true;
    return false;
}

uint16_t EnsureLazyControlClass(const std::wstring& name) {
    if (uint16_t atom = FindGuestWindowClass(name)) return atom;
    if (!IsLazyComctl32Class(name)) return 0;

    // Windows loads comctl32 for its classes (the activation context names it), so
    // load it if the program has not. With comctl32=hle this is the builtin module,
    // which has no RegisterClassNameW, and the class stays the HLE's.
    uint32_t base = 0;
    for (uint32_t imageIndex = 0; imageIndex < rn_image_count; ++imageIndex) {
        const auto& mod = rn_images[imageIndex];
        if (_stricmp(mod.name, "comctl32.dll") == 0 || _stricmp(mod.name, "comctl32") == 0) {
            base = mod.base;
            break;
        }
    }
    if (!base) {
        static const char kComctl32[] = "comctl32.dll";
        static uint32_t s_nameAddr = 0;
        if (!s_nameAddr && (s_nameAddr = guest::alloc(sizeof(kComctl32))))
            memcpy(guest::ptr(s_nameAddr), kComctl32, sizeof(kComctl32));
        if (s_nameAddr) base = (uint32_t)(uintptr_t)LoadLibraryA((const char*)(uintptr_t)s_nameAddr);
    }
    const uint32_t registerClassName = base ? guest::proc_address(base, "RegisterClassNameW") : 0;
    if (!registerClassName || registerClassName >= 0xF0000000u) return 0;

    const uint32_t bytes = (uint32_t)(name.size() + 1) * 2;
    const uint32_t nameAddr = guest::alloc(bytes);
    uint8_t* p = nameAddr ? guest::ptr(nameAddr) : nullptr;
    if (!p) return 0;
    for (size_t i = 0; i < name.size(); ++i) { p[i * 2] = (uint8_t)name[i]; p[i * 2 + 1] = (uint8_t)(name[i] >> 8); }
    p[name.size() * 2] = p[name.size() * 2 + 1] = 0;
    const uint32_t ok = guest::call(registerClassName, {nameAddr});
    const uint16_t atom = FindGuestWindowClass(name);
    LOG_INFO << "[User32] RegisterClassNameW('" << std::string(name.begin(), name.end()) << "') -> " << (ok & 0xFF)
             << " atom=" << atom << std::endl;
    return atom;
}

// Resolves a UTF-16 class name or atom for GetClassInfoW/ExW. On success `info` is
// the registered class, or a default-filled one for a built-in control class.
static bool LookupClassW(const wchar_t* lpClassName, WindowClassInfo& info, std::string& logName) {
    if (!lpClassName) return false;
    if ((uintptr_t)lpClassName < 0x10000) {
        uint16_t atom = (uint16_t)(uintptr_t)lpClassName;
        logName = "atom:" + std::to_string(atom);
        auto it = s_windowClasses.find(atom);
        if (it == s_windowClasses.end()) return false;
        info = it->second;
        return true;
    }
    std::wstring name = guest::read_wstring(lpClassName);
    logName.assign(name.begin(), name.end());
    for (const auto& pair : s_windowClasses) {
        if (_wcsicmp(pair.second.className.c_str(), name.c_str()) == 0) {
            info = pair.second;
            s_pendingSuperclassBase.clear();
            return true;
        }
    }
    if (uint16_t atom = EnsureLazyControlClass(name)) {
        info = s_windowClasses[atom];
        s_pendingSuperclassBase.clear();
        return true;
    }
    if (IsSystemControlClass(name)) {
        info = WindowClassInfo{};
        info.lpfnWndProc = GetSystemControlWndProc();
        if (name == L"#32770") info.cbWndExtra = 30; // DLGWINDOWEXTRA
        info.className = name;
        info.style = SystemControlClassStyle(name);
        s_pendingSuperclassBase = name;
        return true;
    }
    return false;
}

int GetClassInfoExW(void* hInstance, const wchar_t* lpClassName, void* lpwcx) {
    // WNDCLASSEXW has the same layout as WNDCLASSEXA (48 bytes).
    uint8_t* out = (lpwcx) ? guest::ptr((uintptr_t)lpwcx) : nullptr;
    if (!out) {
        guest::set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WindowClassInfo info;
    std::string logName;
    if (!LookupClassW(lpClassName, info, logName)) {
        LOG_INFO << "[User32] GetClassInfoExW: Class '" << logName << "' not found" << std::endl;
        guest::set_last_error(ERROR_CLASS_DOES_NOT_EXIST);
        return 0;
    }
    LOG_INFO << "[User32] GetClassInfoExW: Found '" << logName << "' proc=0x" << std::hex << info.lpfnWndProc << std::dec << std::endl;
    memset(out, 0, 48);
    *(uint32_t*)(out + 0) = 48;
    *(uint32_t*)(out + 4) = info.style;
    *(uint32_t*)(out + 8) = info.lpfnWndProc;
    *(uint32_t*)(out + 12) = (uint32_t)info.cbClsExtra;
    *(uint32_t*)(out + 16) = (uint32_t)info.cbWndExtra;
    *(uint32_t*)(out + 20) = info.hInstance;
    *(uint32_t*)(out + 24) = info.hIcon;
    *(uint32_t*)(out + 28) = info.hCursor;
    *(uint32_t*)(out + 32) = info.hbrBackground;
    *(uint32_t*)(out + 44) = info.hIconSm;
    // The menu and class name string fields stay NULL, as in GetClassInfoExA.
    guest::set_last_error(0);
    return 1;
}

int GetClassInfoW(void* hInstance, const wchar_t* lpClassName, void* lpWndClass) {
    // WNDCLASSW has the same layout as WNDCLASSA (40 bytes).
    uint8_t* wc = (lpWndClass) ? guest::ptr((uintptr_t)lpWndClass) : nullptr;
    WindowClassInfo info;
    std::string logName;
    if (!LookupClassW(lpClassName, info, logName)) {
        LOG_INFO << "[User32] GetClassInfoW: Class '" << logName << "' not found" << std::endl;
        guest::set_last_error(ERROR_CLASS_DOES_NOT_EXIST);
        return 0;
    }
    if (!wc) {
        guest::set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }
    memset(wc, 0, 40);
    *(uint32_t*)(wc + 0) = info.style;
    *(uint32_t*)(wc + 4) = info.lpfnWndProc;
    *(uint32_t*)(wc + 8) = (uint32_t)info.cbClsExtra;
    *(uint32_t*)(wc + 12) = (uint32_t)info.cbWndExtra;
    *(uint32_t*)(wc + 16) = info.hInstance;
    *(uint32_t*)(wc + 20) = info.hIcon;
    *(uint32_t*)(wc + 24) = info.hCursor;
    *(uint32_t*)(wc + 28) = info.hbrBackground;
    guest::set_last_error(0);
    return 1;
}

int GetClassInfoA(void* hInstance, const char* lpClassName, void* lpWndClass) {
    // WNDCLASSA layout: style(0), lpfnWndProc(4), cbClsExtra(8), cbWndExtra(12),
    //                   hInstance(16), hIcon(20), hCursor(24), hbrBackground(28),
    //                   lpszMenuName(32), lpszClassName(36)
    auto fillWndClass = [](uint8_t* wc, const WindowClassInfo& info) {
        memset(wc, 0, 40); // sizeof(WNDCLASSA)
        *(uint32_t*)(wc + 0) = info.style;
        *(uint32_t*)(wc + 4) = info.lpfnWndProc;
        *(uint32_t*)(wc + 8) = (uint32_t)info.cbClsExtra;
        *(uint32_t*)(wc + 12) = (uint32_t)info.cbWndExtra;
        *(uint32_t*)(wc + 16) = info.hInstance;
        *(uint32_t*)(wc + 20) = info.hIcon;
        *(uint32_t*)(wc + 24) = info.hCursor;
        *(uint32_t*)(wc + 28) = info.hbrBackground;
    };

    uint16_t atom = 0;
    const WindowClassInfo* info = nullptr;
    WindowClassInfo systemInfo;
    std::string className;
    bool found = false;
    if (lpClassName) {
        if ((uintptr_t)lpClassName < 0x10000) {
            atom = (uint16_t)(uintptr_t)lpClassName;
            auto it = s_windowClasses.find(atom);
            if (it != s_windowClasses.end()) {
                info = &it->second;
                className = "atom:" + std::to_string(atom);
                found = true;
            }
        } else {
            className = guest::read_string(lpClassName);
            const std::wstring wClassName = guest::widen_ansi(className);
            for (const auto& pair : s_windowClasses) {
                if (_wcsicmp(pair.second.className.c_str(), wClassName.c_str()) == 0) {
                    atom = pair.first;
                    info = &pair.second;
                    found = true;
                    s_pendingSuperclassBase.clear();
                    break;
                }
            }
            // A comctl32 class Wine registers on first use, as GetClassInfoW does.
            // VCL superclasses SysTabControl32 through GetClassInfoA; given the
            // HLE stub instead, its TCM_GETITEM failed ("Tab control access error").
            if (!found) {
                if (uint16_t lazyAtom = EnsureLazyControlClass(wClassName)) {
                    atom = lazyAtom;
                    info = &s_windowClasses[lazyAtom];
                    found = true;
                    s_pendingSuperclassBase.clear();
                }
            }
            // Built-in controls have no registered class; report the default-proc
            // sentinel so superclassing (GetClassInfo + CallWindowProc) works.
            if (!found && IsSystemControlClass(wClassName)) {
                systemInfo.lpfnWndProc = GetSystemControlWndProc();
                if (wClassName == L"#32770") systemInfo.cbWndExtra = 30; // DLGWINDOWEXTRA
                systemInfo.className = wClassName;
                systemInfo.style = SystemControlClassStyle(wClassName);
                info = &systemInfo;
                found = true;
                s_pendingSuperclassBase = wClassName;
            }
        }
    }
    if (!found || !info) {
        if (!className.empty()) {
            LOG_INFO << "[User32] GetClassInfoA: Class '" << className << "' not found" << std::endl;
        }
        guest::set_last_error(ERROR_CLASS_DOES_NOT_EXIST);
        return 0;
    }

    LOG_INFO << "[User32] GetClassInfoA: Found '" << className << "' atom=0x" << std::hex << atom << std::dec << std::endl;
    if (lpWndClass) {
        uint8_t* wc = guest::ptr((uintptr_t)lpWndClass);
        if (!wc) {
            guest::set_last_error(ERROR_INVALID_PARAMETER);
            return 0;
        }
        fillWndClass(wc, *info);
    }
    guest::set_last_error(0);
    return 1;
}

int GetClassInfoExA(void* hInstance, const char* lpClassName, void* lpwcx) {
    // WNDCLASSEXA layout:
    // cbSize(0), style(4), lpfnWndProc(8), cbClsExtra(12), cbWndExtra(16),
    // hInstance(20), hIcon(24), hCursor(28), hbrBackground(32),
    // lpszMenuName(36), lpszClassName(40), hIconSm(44)
    if (!lpwcx) {
        guest::set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }

    uint8_t* out = guest::ptr((uintptr_t)lpwcx);
    if (!out) {
        guest::set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }

    uint16_t atom = 0;
    const WindowClassInfo* info = nullptr;
    WindowClassInfo systemInfo;
    std::string className;
    bool found = false;
    if (lpClassName) {
        if ((uintptr_t)lpClassName < 0x10000) {
            atom = (uint16_t)(uintptr_t)lpClassName;
            auto it = s_windowClasses.find(atom);
            if (it != s_windowClasses.end()) {
                info = &it->second;
                className = "atom:" + std::to_string(atom);
                found = true;
            }
        } else {
            className = guest::read_string(lpClassName);
            const std::wstring wClassName = guest::widen_ansi(className);
            for (const auto& pair : s_windowClasses) {
                if (_wcsicmp(pair.second.className.c_str(), wClassName.c_str()) == 0) {
                    atom = pair.first;
                    info = &pair.second;
                    found = true;
                    s_pendingSuperclassBase.clear();
                    break;
                }
            }
            // A comctl32 class Wine registers on first use, as GetClassInfoW does.
            // VCL superclasses SysTabControl32 through GetClassInfoA; given the
            // HLE stub instead, its TCM_GETITEM failed ("Tab control access error").
            if (!found) {
                if (uint16_t lazyAtom = EnsureLazyControlClass(wClassName)) {
                    atom = lazyAtom;
                    info = &s_windowClasses[lazyAtom];
                    found = true;
                    s_pendingSuperclassBase.clear();
                }
            }
            // Built-in controls have no registered class; report the default-proc
            // sentinel so superclassing (GetClassInfo + CallWindowProc) works.
            if (!found && IsSystemControlClass(wClassName)) {
                systemInfo.lpfnWndProc = GetSystemControlWndProc();
                if (wClassName == L"#32770") systemInfo.cbWndExtra = 30; // DLGWINDOWEXTRA
                systemInfo.className = wClassName;
                systemInfo.style = SystemControlClassStyle(wClassName);
                info = &systemInfo;
                found = true;
                s_pendingSuperclassBase = wClassName;
            }
        }
    }
    if (!found || !info) {
        if (!className.empty()) {
            LOG_INFO << "[User32] GetClassInfoExA: Class '" << className << "' not found" << std::endl;
        }
        guest::set_last_error(ERROR_CLASS_DOES_NOT_EXIST);
        return 0;
    }

    uint32_t cbSize = *(uint32_t*)(out + 0);
    if (cbSize == 0) cbSize = 48;
    if (cbSize < 40) {
        guest::set_last_error(ERROR_INVALID_PARAMETER);
        return 0;
    }

    uint32_t clearSize = (cbSize < 48) ? cbSize : 48;
    memset(out, 0, clearSize);

    *(uint32_t*)(out + 0) = cbSize;
    *(uint32_t*)(out + 4) = info->style;
    *(uint32_t*)(out + 8) = info->lpfnWndProc;
    *(uint32_t*)(out + 12) = (uint32_t)info->cbClsExtra;
    *(uint32_t*)(out + 16) = (uint32_t)info->cbWndExtra;
    *(uint32_t*)(out + 20) = info->hInstance;
    *(uint32_t*)(out + 24) = info->hIcon;
    *(uint32_t*)(out + 28) = info->hCursor;
    *(uint32_t*)(out + 32) = info->hbrBackground;
    // We intentionally return 0 pointers for menu/class-name string fields.
    if (cbSize >= 48) {
        *(uint32_t*)(out + 44) = info->hIconSm;
    }

    LOG_INFO << "[User32] GetClassInfoExA: Found '" << className << "' atom=0x" << std::hex << atom << std::dec << std::endl;
    guest::set_last_error(0);
    return 1;
}

uint32_t SetClassLongA(void* hWnd, int nIndex, int dwNewLong) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    auto it = s_windowToClass.find(handle);
    if (it == s_windowToClass.end() || !s_windowClasses.count(it->second)) {
        if (!s_desktop || !s_desktop->GetWindow(handle)) guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    WindowClassInfo& info = s_windowClasses[it->second];
    const uint32_t v = (uint32_t)dwNewLong;
    uint32_t old = 0;
    if (nIndex >= 0) {
        if ((int64_t)nIndex + 4 > info.cbClsExtra) {
            guest::set_last_error(1413); // ERROR_INVALID_INDEX
            return 0;
        }
        if (info.classExtra.size() < (size_t)info.cbClsExtra) info.classExtra.resize(info.cbClsExtra, 0);
        memcpy(&old, info.classExtra.data() + nIndex, 4);
        memcpy(info.classExtra.data() + nIndex, &v, 4);
        return old;
    }
    switch (nIndex) {
        case -10: old = info.hbrBackground; info.hbrBackground = v; return old;     // GCL_HBRBACKGROUND
        case -12: old = info.hCursor; info.hCursor = v; return old;                 // GCL_HCURSOR
        case -14: old = info.hIcon; info.hIcon = v; return old;                     // GCL_HICON
        case -16: old = info.hInstance; info.hInstance = v; return old;             // GCL_HMODULE
        case -18: old = (uint32_t)info.cbWndExtra; info.cbWndExtra = (int)v; return old; // GCL_CBWNDEXTRA
        case -24: old = info.lpfnWndProc; info.lpfnWndProc = v; return old;         // GCL_WNDPROC
        case -26: old = info.style; info.style = v; return old;                     // GCL_STYLE
        case -34: old = info.hIconSm; info.hIconSm = v; return old;                 // GCL_HICONSM
        case -8:  return 0;                                                         // GCL_MENUNAME
    }
    guest::set_last_error(1413); // ERROR_INVALID_INDEX (GCW_ATOM and GCL_CBCLSEXTRA are read-only)
    return 0;
}
} // namespace User32
