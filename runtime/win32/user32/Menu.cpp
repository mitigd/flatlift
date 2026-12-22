// Description: Menu creation, manipulation, and query APIs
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
void* CreateMenu() {
    uint32_t hMenu = s_nextMenuHandle++;
    Menu menu;
    menu.handle = hMenu;
    menu.isPopup = false;
    s_menus[hMenu] = menu;
    LOG_INFO << "[User32] CreateMenu Handle=" << hMenu << std::endl;
    return (void*)(uintptr_t)hMenu;
}

void* CreatePopupMenu() {
    uint32_t hMenu = s_nextMenuHandle++;
    Menu menu;
    menu.handle = hMenu;
    menu.isPopup = true;
    s_menus[hMenu] = menu;
    LOG_INFO << "[User32] CreatePopupMenu Handle=" << hMenu << std::endl;
    return (void*)(uintptr_t)hMenu;
}

// The 32-bit guest MENUINFO contains seven DWORD-sized fields.
static uint8_t* ReadMenuInfo(const void* info) {
    auto* mi = info
        ? guest::ptr((uintptr_t)info) : nullptr;
    if (!mi || *(uint32_t*)mi != 28) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return nullptr;
    }
    return mi;
}

int GetMenuInfo(void* hMenu, void* info) {
    auto* mi = ReadMenuInfo(info);
    if (!mi) return 0;
    const auto it = s_menus.find((uint32_t)(uintptr_t)hMenu);
    if (it == s_menus.end()) {
        guest::set_last_error(1401); // ERROR_INVALID_MENU_HANDLE
        return 0;
    }
    const uint32_t mask = *(uint32_t*)(mi + 4);
    const auto& menu = it->second;
    if (mask & 0x0010u /* MIM_STYLE */) *(uint32_t*)(mi + 8) = menu.style;
    if (mask & 0x0001u /* MIM_MAXHEIGHT */) *(uint32_t*)(mi + 12) = menu.maxHeight;
    if (mask & 0x0002u /* MIM_BACKGROUND */) *(uint32_t*)(mi + 16) = menu.background;
    if (mask & 0x0004u /* MIM_HELPID */) *(uint32_t*)(mi + 20) = menu.helpId;
    if (mask & 0x0008u /* MIM_MENUDATA */) *(uint32_t*)(mi + 24) = menu.menuData;
    return 1;
}

int SetMenuInfo(void* hMenu, const void* info) {
    const auto* mi = ReadMenuInfo(info);
    if (!mi) return 0;
    const uint32_t handle = (uint32_t)(uintptr_t)hMenu;
    if (!s_menus.count(handle)) {
        guest::set_last_error(1401);
        return 0;
    }
    const uint32_t mask = *(const uint32_t*)(mi + 4);
    std::vector<uint32_t> pending{handle};
    std::vector<uint32_t> visited;
    while (!pending.empty()) {
        const uint32_t current = pending.back();
        pending.pop_back();
        if (std::find(visited.begin(), visited.end(), current) != visited.end()) continue;
        visited.push_back(current);
        const auto it = s_menus.find(current);
        if (it == s_menus.end()) continue;
        auto& menu = it->second;
        if (mask & 0x0010u) menu.style = *(const uint32_t*)(mi + 8);
        if (mask & 0x0001u) menu.maxHeight = *(const uint32_t*)(mi + 12);
        if (mask & 0x0002u) menu.background = *(const uint32_t*)(mi + 16);
        if (mask & 0x0004u) menu.helpId = *(const uint32_t*)(mi + 20);
        if (mask & 0x0008u) menu.menuData = *(const uint32_t*)(mi + 24);
        if (mask & 0x80000000u /* MIM_APPLYTOSUBMENUS */)
            for (const auto& item : menu.items)
                if (item.subMenuHandle) pending.push_back(item.subMenuHandle);
    }
    return 1;
}

int DestroyMenu(void* hMenu) {
    uint32_t handle = (uint32_t)(uintptr_t)hMenu;
    if (s_menus.count(handle)) {
        s_menus.erase(handle);
        return 1;
    }
    return 0;
}

int SetMenu(void* hWnd, void* hMenu) {
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    uint32_t hmenu = (uint32_t)(uintptr_t)hMenu;
    
    LOG_INFO << "[User32] SetMenu hWnd=" << hwnd << " hMenu=" << hmenu << " (Map size before: " << s_windowMenus.size() << ")" << std::endl;
    
    s_windowMenus[hwnd] = hmenu;
    
    if (s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        if (win) {
            win->hasMenu = (hmenu != 0);
            win->menuHandle = hmenu; 
            LOG_INFO << "[User32] SetMenu updated Desktop VirtualWindow HWND=" << hwnd << " hasMenu=" << win->hasMenu << std::endl;
            if (s_instance && s_instance->GetGameSettings().fullscreenMenuFollowsSetMenu && hmenu != 0)
                s_desktop->SetFullscreenMenuVisibility(hwnd, true);
        } else {
            LOG_ERROR << "[User32] SetMenu: Desktop VirtualWindow NOT FOUND for HWND=" << hwnd << std::endl;
        }
        s_desktop->InvalidateWindow(hwnd);
    }
    return 1;
}

void* GetMenu(void* hWnd) {
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr) {
        if (win->style & 0x40000000u) return (void*)(uintptr_t)win->controlId; // WS_CHILD
    }
    if (s_windowMenus.count(hwnd)) {
        LOG_INFO << "[User32] GetMenu hWnd=" << hwnd << " -> hMenu=" << s_windowMenus[hwnd] << " (Map size: " << s_windowMenus.size() << ")" << std::endl;
        return (void*)(uintptr_t)s_windowMenus[hwnd];
    }
    LOG_INFO << "[User32] GetMenu hWnd=" << hwnd << " -> NOT FOUND (Map size=" << s_windowMenus.size() << ")" << std::endl;
    return nullptr;
}

void* GetSystemMenu(void* hWnd, int bRevert) {
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    auto* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return nullptr;
    }
    if (bRevert) {
        if (win->systemMenuHandle) DestroyMenu((void*)(uintptr_t)win->systemMenuHandle);
        win->systemMenuHandle = 0;
        return nullptr;
    }
    if (!(win->style & 0x00080000u /* WS_SYSMENU */)) return nullptr;
    if (win->systemMenuHandle && s_menus.count(win->systemMenuHandle))
        return (void*)(uintptr_t)win->systemMenuHandle;

    const uint32_t handle = (uint32_t)(uintptr_t)CreatePopupMenu();
    auto& menu = s_menus[handle];
    menu.style = 0x04000000u; // MNS_CHECKORBMP
    static const struct { uint32_t id; const wchar_t* label; uint32_t bitmap; } defaults[] = {
        {0xF120, L"&Restore", 9}, // HBMMENU_POPUP_RESTORE
        {0xF010, L"&Move", 0},
        {0xF000, L"&Size", 0},
        {0xF020, L"Mi&nimize", 11}, // HBMMENU_POPUP_MINIMIZE
        {0xF030, L"Ma&ximize", 10}, // HBMMENU_POPUP_MAXIMIZE
        {0, L"", 0},
        {0xF060, L"&Close\tAlt+F4", 8}, // HBMMENU_POPUP_CLOSE
    };
    for (const auto& entry : defaults) {
        MenuItem item;
        item.id = entry.id;
        item.text = entry.label;
        item.bitmap = entry.bitmap;
        if (!entry.id) item.flags = 0x0803u; // disabled separator
        menu.items.push_back(std::move(item));
    }
    win->systemMenuHandle = handle;
    return (void*)(uintptr_t)handle;
}

void* LoadMenuA(void* hInstance, const char* lpMenuName) {

    // RT_MENU = 4
    void* hResInfo = FindResourceInternal(hInstance, lpMenuName, (const char*)(uintptr_t)4, 0);
    if (hResInfo) {
        void* hResData = LoadResource(hInstance, hResInfo);
        if (hResData) {
            void* pMenuTemplate = LockResource(hResData);
            if (pMenuTemplate) {
                return LoadMenuIndirectA(pMenuTemplate);
            }
        }
    }

    LOG_INFO << "[User32] LoadMenuA: Resource not found, returning empty menu" << std::endl;
    return CreateMenu(); 
}

void* LoadMenuW(void* hInstance, const wchar_t* lpMenuName) {
    std::wcout << L"[User32] LoadMenuW Name=" << ((uintptr_t)lpMenuName < 0x10000 ? L"ID" : lpMenuName) << std::endl;
    
    // Try to load from PE resources first
    Menu menu;
    std::wstring menuNameStr;
    
    if ((uintptr_t)lpMenuName < 0x10000) {
        // It's an ID
        menuNameStr = std::to_wstring((uint16_t)(uintptr_t)lpMenuName);
    } else {
        // It's a name
        menuNameStr = lpMenuName;
    }
    
    if (ResourceManager::LoadMenuResource(s_guestExePath, menuNameStr, menu)) {
        uint32_t handle = s_nextMenuHandle++;
        menu.handle = handle;
        s_menus[handle] = menu;
        LOG_INFO << "[User32] Loaded menu from resources, handle=" << handle << std::endl;
        return (void*)(uintptr_t)handle;
    }
    
    // Fallback to test menu if resource loading fails
    LOG_INFO << "[User32] Resource loading failed, using test menu" << std::endl;
    
    // Create test menu bar
    void* hMenu = CreateMenu();
    
    // File menu (popup)
    void* hFileMenu = CreatePopupMenu();
    AppendMenuW(hFileMenu, 0, 1, L"New\tCtrl+N");
    AppendMenuW(hFileMenu, 0, 2, L"Open...\tCtrl+O");
    AppendMenuW(hFileMenu, 0, 3, L"Save\tCtrl+S");
    AppendMenuW(hFileMenu, 0x0800, 0, nullptr); // MF_SEPARATOR
    AppendMenuW(hFileMenu, 0, 4, L"Exit");
    AppendMenuW(hMenu, 0x0010, (uintptr_t)hFileMenu, L"File"); // MF_POPUP
    
    // Edit menu (popup)
    void* hEditMenu = CreatePopupMenu();
    AppendMenuW(hEditMenu, 0, 10, L"Undo\tCtrl+Z");
    AppendMenuW(hEditMenu, 0x0800, 0, nullptr); // MF_SEPARATOR
    AppendMenuW(hEditMenu, 0, 11, L"Cut\tCtrl+X");
    AppendMenuW(hEditMenu, 0, 12, L"Copy\tCtrl+C");
    AppendMenuW(hEditMenu, 0, 13, L"Paste\tCtrl+V");
    AppendMenuW(hMenu, 0x0010, (uintptr_t)hEditMenu, L"Edit"); // MF_POPUP
    
    // Help menu (popup)
    void* hHelpMenu = CreatePopupMenu();
    AppendMenuW(hHelpMenu, 0, 20, L"About Notepad");
    AppendMenuW(hMenu, 0x0010, (uintptr_t)hHelpMenu, L"Help"); // MF_POPUP
    
    return hMenu;
}

void* LoadMenuIndirectA(const void* lpMenuTemplate) {
    if (!lpMenuTemplate) return nullptr;
    
    uint8_t* data = guest::ptr((uintptr_t)lpMenuTemplate);
    if (!data) return nullptr;

    uint32_t handle = s_nextMenuHandle++;
    Menu menu;
    menu.handle = handle;
    menu.isPopup = false;

    if (ResourceManager::ParseMenuTemplate(data, 65536, menu)) {
        s_menus[handle] = menu;
        LOG_INFO << "[User32] LoadMenuIndirectA handle=0x" << std::hex << handle << std::dec << std::endl;
        return (void*)(uintptr_t)handle;
    }

    return nullptr;
}

static int AppendLegacyMenu(void* menu, uint32_t flags, uintptr_t id, const void* data, bool wide);

int AppendMenuA(void* menu, uint32_t flags, uint32_t id, const char* data) {
    return AppendLegacyMenu(menu, flags, id, data, false);
}

int AppendMenuW(void* menu, uint32_t flags, uint32_t id, const wchar_t* data) {
    return AppendLegacyMenu(menu, flags, id, data, true);
}

// Guest MENUITEMINFO is 44 bytes before hbmpItem, 48 bytes with it.
static constexpr uint32_t kMenuInfoBitmap = 0x0080u; // MIIM_BITMAP
static constexpr uint32_t kMenuInfoCheckmarks = 0x0008u; // MIIM_CHECKMARKS
static constexpr uint32_t kMenuInfoData = 0x0020u; // MIIM_DATA
static constexpr uint32_t kMenuTypeMask = 0x6B64u;
static constexpr uint32_t kMenuStateMask = 0x108Bu;

static uint8_t MenuAnsiByte(wchar_t ch) {
    if (ch < 0x80 || (ch >= 0xA0 && ch <= 0xFF)) return (uint8_t)ch;
    static const std::wstring high = [] {
        std::string bytes;
        for (unsigned i = 0x80; i < 0xA0; ++i) bytes.push_back((char)i);
        return guest::widen_ansi(bytes);
    }();
    const auto index = high.find(ch);
    return index == std::wstring::npos ? (uint8_t)'?' : (uint8_t)(0x80 + index);
}

static uint8_t* ReadMenuItemInfo(const void* info, bool setting) {
    auto* mi = info
        ? guest::ptr((uintptr_t)info) : nullptr;
    if (!mi || (*(uint32_t*)mi != 44 && *(uint32_t*)mi != 48)) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return nullptr;
    }
    const uint32_t mask = *(uint32_t*)(mi + 4);
    if ((mask & ~0x1FFu) ||
        ((mask & MIIM_TYPE) && (mask & (MIIM_STRING | MIIM_FTYPE | kMenuInfoBitmap))) ||
        (setting && (mask & MIIM_FTYPE) && (*(uint32_t*)(mi + 8) & MFT_BITMAP))) {
        guest::set_last_error(87);
        return nullptr;
    }
    return mi;
}

static bool ApplyMenuItemInfo(MenuItem& item, const uint8_t* mi, bool wide, bool inserting = false) {
    uint32_t mask = *(const uint32_t*)(mi + 4);
    if (*(const uint32_t*)mi == 44) mask &= ~kMenuInfoBitmap;
    const uint32_t type = *(const uint32_t*)(mi + 8);
    const uint32_t typeData = *(const uint32_t*)(mi + 36);
    if (mask & MIIM_SUBMENU) {
        const uint32_t sub = *(const uint32_t*)(mi + 20);
        if (sub && !s_menus.count(sub)) {
            guest::set_last_error(1401); // ERROR_INVALID_MENU_HANDLE
            return false;
        }
        item.subMenuHandle = sub;
        item.flags = (item.flags & ~MF_POPUP) | (sub ? MF_POPUP : 0);
    }
    if (mask & MIIM_ID) item.id = *(const uint32_t*)(mi + 16);
    if (mask & MIIM_STATE) {
        uint32_t state = *(const uint32_t*)(mi + 12) & kMenuStateMask;
        if (state & 3) state |= 3; // MFS_DISABLED / MFS_GRAYED
        item.flags = (item.flags & ~kMenuStateMask) | state;
    }
    if (mask & (MIIM_TYPE | MIIM_FTYPE))
        item.flags = (item.flags & ~kMenuTypeMask) | (type & kMenuTypeMask);
    if (mask & kMenuInfoBitmap) item.bitmap = *(const uint32_t*)(mi + 44);
    if ((mask & MIIM_TYPE) && (type & MFT_BITMAP)) item.bitmap = typeData & 0xFFFFu;
    if (mask & kMenuInfoCheckmarks) {
        item.checkedBitmap = *(const uint32_t*)(mi + 24);
        item.uncheckedBitmap = *(const uint32_t*)(mi + 28);
    }
    if (mask & kMenuInfoData) item.itemData = *(const uint32_t*)(mi + 32);
    const bool string = (mask & MIIM_STRING) ||
        ((mask & MIIM_TYPE) && !(type & (MFT_BITMAP | MFT_OWNERDRAW | MFT_SEPARATOR)));
    if (string) {
        if (!typeData) item.text.clear();
        else if (wide) item.text = guest::read_wstring((const wchar_t*)(uintptr_t)typeData);
        else {
            const auto text = guest::read_string((const char*)(uintptr_t)typeData);
            item.text = guest::widen_ansi(text);
        }
    }
    if (!item.bitmap && !(item.flags & MFT_OWNERDRAW) &&
        ((inserting && !(string && typeData)) || (string && !typeData)))
        item.flags |= MFT_SEPARATOR;
    return true;
}

static bool FindMenuItemRecursive(uint32_t currentHandle, uint32_t targetId, uint32_t& outMenuHandle, size_t& outIndex);

namespace {
constexpr uint32_t kMF_BITMAP = 0x0004;
constexpr uint32_t kMF_POPUP = 0x0010;
constexpr uint32_t kMF_OWNERDRAW = 0x0100;
constexpr uint32_t kMF_BYPOSITION = 0x0400;
constexpr uint32_t kMF_SEPARATOR = 0x0800;

// Builds the item the way AppendMenu does. MF_BYPOSITION only selects how
// uPosition is read and is not an item state, so it is not stored.
MenuItem MakeMenuItem(uint32_t uFlags, uint32_t uIDNewItem, const std::wstring& text, uintptr_t typeData = 0) {
    MenuItem item{};
    item.flags = uFlags & ~(kMF_BYPOSITION | 0x1000u /* MF_DEFAULT */);
    item.id = (uint32_t)uIDNewItem;
    if ((uFlags & kMF_POPUP) && s_menus.count((uint32_t)uIDNewItem)) {
        item.subMenuHandle = (uint32_t)uIDNewItem;
    } else {
        if (uFlags & kMF_POPUP) guest::set_last_error(1401);
        item.flags &= ~kMF_POPUP;
    }
    if (uFlags & kMF_BITMAP) item.bitmap = (uint32_t)typeData & 0xFFFFu;
    if (uFlags & kMF_OWNERDRAW) item.itemData = (uint32_t)typeData;
    if (!(uFlags & (kMF_BITMAP | kMF_OWNERDRAW)) && !typeData) item.flags |= kMF_SEPARATOR;
    if (item.flags & kMF_SEPARATOR) item.flags |= 3; // disabled separators
    item.text = text;
    return item;
}

bool ItemHasString(uint32_t uFlags) {
    return (uFlags & (kMF_BITMAP | kMF_OWNERDRAW | kMF_SEPARATOR)) == 0;
}

std::wstring MenuTextA(uint32_t uFlags, const char* lpNewItem) {
    if (!ItemHasString(uFlags) || !lpNewItem) return {};
    std::string str = guest::read_string(lpNewItem);
    return guest::widen_ansi(str);
}

// Resolves (hMenu, uPosition, MF_BYPOSITION|MF_BYCOMMAND) to the menu that
// holds the item and its index. MF_BYCOMMAND also searches submenus, as
// Windows does.
bool ResolveMenuItem(uint32_t hMenu, uint32_t uPosition, uint32_t uFlags,
                     uint32_t& outMenu, size_t& outIndex) {
    auto it = s_menus.find(hMenu);
    if (it == s_menus.end()) return false;
    if (uFlags & kMF_BYPOSITION) {
        if (uPosition >= it->second.items.size()) return false;
        outMenu = hMenu;
        outIndex = uPosition;
        return true;
    }
    return FindMenuItemRecursive(hMenu, uPosition, outMenu, outIndex);
}

int InsertMenuItemCommon(uint32_t hMenu, uint32_t uPosition, uint32_t uFlags, const MenuItem& item) {
    auto it = s_menus.find(hMenu);
    if (it == s_menus.end()) return 0;
    uint32_t targetMenu = hMenu;
    size_t index = it->second.items.size(); // past the end (or -1) appends
    if (uFlags & kMF_BYPOSITION) {
        if (uPosition < it->second.items.size()) index = uPosition;
    } else {
        uint32_t foundMenu = 0;
        size_t foundIndex = 0;
        if (FindMenuItemRecursive(hMenu, uPosition, foundMenu, foundIndex)) {
            targetMenu = foundMenu;
            index = foundIndex;
        }
    }
    auto& items = s_menus[targetMenu].items;
    items.insert(items.begin() + (std::ptrdiff_t)index, item);
    return 1;
}

int RemoveMenuItemCommon(uint32_t hMenu, uint32_t uPosition, uint32_t uFlags, bool destroySubMenu) {
    uint32_t menu = 0;
    size_t index = 0;
    if (!ResolveMenuItem(hMenu, uPosition, uFlags, menu, index)) return 0;
    auto& items = s_menus[menu].items;
    const uint32_t sub = items[index].subMenuHandle;
    items.erase(items.begin() + (std::ptrdiff_t)index);
    if (destroySubMenu && sub != 0) s_menus.erase(sub);
    return 1;
}
} // namespace

static int AppendLegacyMenu(void* menu, uint32_t flags, uintptr_t id, const void* data, bool wide) {
    std::wstring text;
    if (ItemHasString(flags) && data) {
        if (wide) {
            // LoadMenuW's fallback builds its labels from host string literals.
            text = (uintptr_t)data > UINT32_MAX ? std::wstring((const wchar_t*)data)
                : guest::read_wstring((const wchar_t*)data);
        }
        else text = MenuTextA(flags, (const char*)data);
    }
    return InsertMenuItemCommon((uint32_t)(uintptr_t)menu, 0xFFFFFFFFu, kMF_BYPOSITION,
                                MakeMenuItem(flags, id, text, (uintptr_t)data));
}

static int InsertMenuInfoHelper(void* hMenu, uint32_t position, int byPosition, const void* info, bool wide) {
    const auto* mi = ReadMenuItemInfo(info, true);
    if (!mi) return 0;
    MenuItem item;
    if (!ApplyMenuItemInfo(item, mi, wide, true)) return 0;
    return InsertMenuItemCommon((uint32_t)(uintptr_t)hMenu, position,
                                byPosition ? kMF_BYPOSITION : 0, item);
}

int InsertMenuItemA(void* hMenu, uint32_t position, int byPosition, const MENUITEMINFOA* info) {
    return InsertMenuInfoHelper(hMenu, position, byPosition, info, false);
}

int InsertMenuItemW(void* hMenu, uint32_t position, int byPosition, const void* info) {
    return InsertMenuInfoHelper(hMenu, position, byPosition, info, true);
}

int InsertMenuW(void* hMenu, uint32_t uPosition, uint32_t uFlags, uint32_t uIDNewItem, const wchar_t* lpNewItem) {
    std::wstring text;
    if (ItemHasString(uFlags) && lpNewItem) text = guest::read_wstring(lpNewItem);
    return InsertMenuItemCommon((uint32_t)(uintptr_t)hMenu, uPosition, uFlags,
                                MakeMenuItem(uFlags, uIDNewItem, text, (uintptr_t)lpNewItem));
}

int InsertMenuA(void* hMenu, uint32_t uPosition, uint32_t uFlags, uint32_t uIDNewItem, const char* lpNewItem) {
    LOG_INFO << "[User32] InsertMenuA(hMenu=0x" << std::hex << (uint32_t)(uintptr_t)hMenu
             << std::dec << ", pos=" << uPosition << ", flags=0x" << std::hex << uFlags
             << ", id=" << std::dec << uIDNewItem << ")" << std::endl;
    return InsertMenuItemCommon((uint32_t)(uintptr_t)hMenu, uPosition, uFlags,
                                MakeMenuItem(uFlags, uIDNewItem, MenuTextA(uFlags, lpNewItem), (uintptr_t)lpNewItem));
}

int DeleteMenu(void* hMenu, uint32_t uPosition, uint32_t uFlags) {
    return RemoveMenuItemCommon((uint32_t)(uintptr_t)hMenu, uPosition, uFlags, true);
}

int RemoveMenu(void* hMenu, uint32_t uPosition, uint32_t uFlags) {
    return RemoveMenuItemCommon((uint32_t)(uintptr_t)hMenu, uPosition, uFlags, false);
}

static bool MenuContainsMenu(uint32_t menu, uint32_t target, unsigned depth = 0) {
    if (menu == target || depth >= 64) return true;
    auto it = s_menus.find(menu);
    if (it == s_menus.end()) return false;
    for (const auto& item : it->second.items)
        if (item.subMenuHandle && MenuContainsMenu(item.subMenuHandle, target, depth + 1)) return true;
    return false;
}

static int ModifyLegacyMenu(void* hMenu, uint32_t position, uint32_t flags, uint32_t id, const void* data, bool wide) {
    uint32_t menu = 0;
    size_t index = 0;
    if (!ResolveMenuItem((uint32_t)(uintptr_t)hMenu, position, flags, menu, index)) {
        // SC_TASKLIST is an accepted no-op even though it is not a menu item.
        return position == 0xF130u && !(flags & kMF_BYPOSITION) &&
            s_menus.count((uint32_t)(uintptr_t)hMenu) ? 1 : 0;
    }
    std::wstring text;
    if (flags & MF_OWNERDRAW) text = s_menus[menu].items[index].text;
    else if (ItemHasString(flags) && data)
        text = wide ? guest::read_wstring((const wchar_t*)data) : MenuTextA(flags, (const char*)data);
    auto item = MakeMenuItem(flags, id, text, (uintptr_t)data);
    if (item.subMenuHandle && MenuContainsMenu(item.subMenuHandle, menu)) return 0;
    if (flags & MF_OWNERDRAW) item.bitmap = s_menus[menu].items[index].bitmap;
    s_menus[menu].items[index] = std::move(item);
    return 1;
}

int ModifyMenuA(void* menu, uint32_t position, uint32_t flags, uint32_t id, const char* data) {
    return ModifyLegacyMenu(menu, position, flags, id, data, false);
}

int ModifyMenuW(void* menu, uint32_t position, uint32_t flags, uint32_t id, const wchar_t* data) {
    return ModifyLegacyMenu(menu, position, flags, id, data, true);
}

void* GetSubMenu(void* hMenu, int nPos) {
    uint32_t handle = (uint32_t)(uintptr_t)hMenu;
    auto it = s_menus.find(handle);
    if (it == s_menus.end()) return nullptr;

    if (nPos >= 0 && nPos < (int)it->second.items.size()) {
        const auto& item = it->second.items[nPos];
        LOG_INFO << "[User32] GetSubMenu hMenu=" << handle
                 << " pos=" << nPos
                 << " -> subMenuHandle=" << item.subMenuHandle << std::endl;
        return (void*)(uintptr_t)item.subMenuHandle;
    }

    LOG_INFO << "[User32] GetSubMenu hMenu=" << handle << " pos=" << nPos << " -> not found" << std::endl;
    return nullptr;
}

int DrawMenuBar(void* hWnd) {
    // Force repaint of menu bar
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (s_desktop) {
        s_desktop->InvalidateWindow(hwnd);
    }
    return 1;
}

static bool FindMenuItemByCommand(uint32_t handle, uint32_t id, uint32_t& outMenu, size_t& outIndex, unsigned depth) {
    const auto it = s_menus.find(handle);
    if (it == s_menus.end() || depth >= 64) return false;
    size_t popupMatch = it->second.items.size();
    for (size_t i = 0; i < it->second.items.size(); ++i) {
        const auto& item = it->second.items[i];
        if (item.subMenuHandle) {
            if (FindMenuItemByCommand(item.subMenuHandle, id, outMenu, outIndex, depth + 1)) return true;
            if (item.id == id) popupMatch = i;
        } else if (item.id == id) {
            outMenu = handle;
            outIndex = i;
            return true;
        }
    }
    if (popupMatch == it->second.items.size()) return false;
    outMenu = handle;
    outIndex = popupMatch;
    return true;
}

static bool FindMenuItemRecursive(uint32_t handle, uint32_t id, uint32_t& outMenu, size_t& outIndex) {
    return FindMenuItemByCommand(handle, id, outMenu, outIndex, 0);
}

int CheckMenuItem(void* hMenu, uint32_t uIDCheckItem, uint32_t uCheck) {
    uint32_t handle = (uint32_t)(uintptr_t)hMenu;
    if (!s_menus.count(handle)) return -1;
    
    bool byPosition = (uCheck & 0x0400) != 0; // MF_BYPOSITION
    uint32_t targetMenuHandle = handle;
    size_t itemIndex = 0;
    bool found = false;
    
    if (byPosition) {
        if (uIDCheckItem < s_menus[handle].items.size()) {
            targetMenuHandle = handle;
            itemIndex = uIDCheckItem;
            found = true;
        }
    } else {
        found = FindMenuItemRecursive(handle, uIDCheckItem, targetMenuHandle, itemIndex);
    }
    
    if (found) {
        Menu& targetMenu = s_menus[targetMenuHandle];
        uint32_t oldFlags = targetMenu.items[itemIndex].flags;
        uint32_t oldChecked = oldFlags & 0x0008; // MF_CHECKED
        
        if (uCheck & 0x0008) // MF_CHECKED
            targetMenu.items[itemIndex].flags |= 0x0008;
        else
            targetMenu.items[itemIndex].flags &= ~0x0008;
        
        if (s_desktop) s_desktop->InvalidateWindow(targetMenuHandle);
        return oldChecked;
    }
    return -1;
}

int CheckMenuRadioItem(void* hMenu, uint32_t first, uint32_t last, uint32_t checked, uint32_t flags) {
    uint32_t menu = 0;
    size_t firstIndex = 0;
    if (first > last || !ResolveMenuItem((uint32_t)(uintptr_t)hMenu, first, flags, menu, firstIndex)) return 0;
    auto& items = s_menus[menu].items;
    bool found = false;
    for (size_t i = 0; i < items.size(); ++i) {
        auto& item = items[i];
        const uint32_t id = (flags & kMF_BYPOSITION) ? (uint32_t)i : item.id;
        if (id < first || id > last || (item.flags & kMF_SEPARATOR)) continue;
        item.flags &= ~0x0008u; // MF_CHECKED; MFT_RADIOCHECK remains set
        if (id == checked) {
            item.flags |= 0x0208u; // MFT_RADIOCHECK | MFS_CHECKED
            found = true;
        }
    }
    return found ? 1 : 0;
}

int HiliteMenuItem(void* hWnd, void* hMenu, uint32_t item, uint32_t flags) {
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (!s_desktop || !s_desktop->GetWindow(hwnd)) {
        guest::set_last_error(1400);
        return 0;
    }
    if (!s_menus.count((uint32_t)(uintptr_t)hMenu)) {
        guest::set_last_error(1401);
        return 0;
    }
    uint32_t menu = 0;
    size_t index = 0;
    if (ResolveMenuItem((uint32_t)(uintptr_t)hMenu, item, flags, menu, index)) {
        auto& items = s_menus[menu].items;
        if (flags & 0x0080u /* MF_HILITE */) {
            for (auto& entry : items) entry.flags &= ~0x0080u;
            items[index].flags |= 0x0080u;
        } else items[index].flags &= ~0x0080u;
        s_desktop->InvalidateWindow(hwnd);
    }
    // A missing command leaves the menu unchanged and still succeeds.
    return 1;
}

int EnableMenuItem(void* hMenu, uint32_t uIDEnableItem, uint32_t uEnable) {
    uint32_t handle = (uint32_t)(uintptr_t)hMenu;
    if (!s_menus.count(handle)) return -1;
    
    bool byPosition = (uEnable & 0x0400) != 0; // MF_BYPOSITION
    uint32_t targetMenuHandle = handle;
    size_t itemIndex = 0;
    bool found = false;
    
    if (byPosition) {
        if (uIDEnableItem < s_menus[handle].items.size()) {
            targetMenuHandle = handle;
            itemIndex = uIDEnableItem;
            found = true;
        }
    } else {
        found = FindMenuItemRecursive(handle, uIDEnableItem, targetMenuHandle, itemIndex);
    }
    
    if (found) {
        Menu& targetMenu = s_menus[targetMenuHandle];
        uint32_t oldFlags = targetMenu.items[itemIndex].flags;
        uint32_t oldEnabled = oldFlags & 0x0003; // MF_GRAYED|MF_DISABLED
        
        uint32_t enableMask = uEnable & 0x0003;
        targetMenu.items[itemIndex].flags = (targetMenu.items[itemIndex].flags & ~0x0003) | enableMask;
        
        if (s_desktop) s_desktop->InvalidateWindow(targetMenuHandle);
        return oldEnabled;
    }
    return -1;
}

int GetMenuItemCount(void* hMenu) {
    uint32_t handle = (uint32_t)(uintptr_t)hMenu;
    if (s_menus.count(handle)) {
        LOG_INFO << "[User32] GetMenuItemCount hMenu=0x" << std::hex << handle << std::dec << " count=" << s_menus[handle].items.size() << std::endl;
        return (int)s_menus[handle].items.size();
    }
    return -1;
}

uint32_t GetMenuItemID(void* hMenu, int nPos) {
    uint32_t handle = (uint32_t)(uintptr_t)hMenu;
    if (!s_menus.count(handle)) return 0xFFFFFFFF;
    auto& items = s_menus[handle].items;
    if (nPos < 0 || nPos >= (int)items.size()) return 0xFFFFFFFF;
    uint32_t id = items[nPos].subMenuHandle ? 0xFFFFFFFFu : items[nPos].id;
    LOG_INFO << "[User32] GetMenuItemID hMenu=0x" << std::hex << handle << std::dec << " pos=" << nPos << " id=" << id << std::endl;
    return id;
}

uint32_t GetMenuState(void* hMenu, uint32_t uId, uint32_t uFlags) {
    uint32_t handle = (uint32_t)(uintptr_t)hMenu;
    if (!s_menus.count(handle)) return 0xFFFFFFFF;

    bool byPosition = (uFlags & 0x0400) != 0; // MF_BYPOSITION
    uint32_t targetMenuHandle = handle;
    size_t itemIndex = 0;
    bool found = false;

    if (byPosition) {
        if (uId < s_menus[handle].items.size()) {
            targetMenuHandle = handle;
            itemIndex = uId;
            found = true;
        }
    } else {
        found = FindMenuItemRecursive(handle, uId, targetMenuHandle, itemIndex);
    }

    if (found) {
        auto& item = s_menus[targetMenuHandle].items[itemIndex];
        LOG_INFO << "[User32] GetMenuState hMenu=0x" << std::hex << handle << std::dec 
                 << " id=" << uId << " flags=0x" << std::hex << item.flags << std::dec << std::endl;
        
        if (item.subMenuHandle != 0 && s_menus.count(item.subMenuHandle)) {
            uint32_t subMenuCount = (uint32_t)s_menus[item.subMenuHandle].items.size();
            return (subMenuCount << 8) | (item.flags & 0xFF);
        }
        
        return item.flags;
    }

    return 0xFFFFFFFF;
}

// Menus here keep no default item (MF_DEFAULT is not stored), so there is none to report.
uint32_t GetMenuDefaultItem(void* hMenu, uint32_t fByPos, uint32_t gmdiFlags) {
    (void)fByPos; (void)gmdiFlags;
    if (!s_menus.count((uint32_t)(uintptr_t)hMenu)) guest::set_last_error(1401); // ERROR_INVALID_MENU_HANDLE
    return 0xFFFFFFFFu;
}

// Text of an item for GetMenuString: the full string, accelerator included.
// Returns false when the item does not exist.
static bool GetMenuItemText(void* hMenu, uint32_t uIDItem, uint32_t uFlag, std::wstring& out) {
    uint32_t menu = 0;
    size_t index = 0;
    if (!ResolveMenuItem((uint32_t)(uintptr_t)hMenu, uIDItem, uFlag, menu, index)) return false;
    out = s_menus[menu].items[index].text;
    return true;
}

int GetMenuStringW(void* hMenu, uint32_t uIDItem, wchar_t* lpString, int nMaxCount, uint32_t uFlag) {
    std::wstring text;
    if (!GetMenuItemText(hMenu, uIDItem, uFlag, text)) {
        if (lpString && nMaxCount > 0) guest::write_wstring(lpString, L"", (uint32_t)nMaxCount);
        return 0;
    }
    if (!lpString || nMaxCount <= 0) return (int)text.size();
    if (text.size() >= (size_t)nMaxCount) text.resize((size_t)nMaxCount - 1);
    guest::write_wstring(lpString, text, (uint32_t)nMaxCount);
    return (int)text.size();
}

int GetMenuStringA(void* hMenu, uint32_t uIDItem, char* lpString, int nMaxCount, uint32_t uFlag) {
    std::wstring text;
    bool found = GetMenuItemText(hMenu, uIDItem, uFlag, text);
    if (!lpString || nMaxCount <= 0) return found ? (int)text.size() : 0;
    uint8_t* dst = guest::ptr((uintptr_t)lpString);
    if (!dst) return 0;
    size_t n = found ? std::min(text.size(), (size_t)nMaxCount - 1) : 0;
    for (size_t i = 0; i < n; ++i) dst[i] = MenuAnsiByte(text[i]);
    dst[n] = '\0';
    return (int)n;
}

int SetMenuItemBitmaps(void* hMenu, uint32_t uPosition, uint32_t uFlags, void* hBitmapUnchecked, void* hBitmapChecked) {
    uint32_t menu = 0;
    size_t index = 0;
    if (!ResolveMenuItem((uint32_t)(uintptr_t)hMenu, uPosition, uFlags, menu, index)) return 0;
    auto& item = s_menus[menu].items[index];
    item.uncheckedBitmap = (uint32_t)(uintptr_t)hBitmapUnchecked;
    item.checkedBitmap = (uint32_t)(uintptr_t)hBitmapChecked;
    return 1;
}

uint32_t GetMenuCheckMarkDimensions() {
    // Return width/height packed in LOW/HIGH word
    LOG_INFO << "[User32] GetMenuCheckMarkDimensions" << std::endl;
    return (13u << 16) | 13u;
}

static int SetMenuItemInfoHelper(void* hMenu, uint32_t uItem, int fByPosition, const void* lpmii, bool isWide) {
    const auto* mi = ReadMenuItemInfo(lpmii, true);
    if (!mi) return 0;
    uint32_t menu = 0;
    size_t index = 0;
    if (!ResolveMenuItem((uint32_t)(uintptr_t)hMenu, uItem,
                         fByPosition ? kMF_BYPOSITION : 0, menu, index)) {
        return uItem == 0xF130u /* SC_TASKLIST */ && !fByPosition &&
            s_menus.count((uint32_t)(uintptr_t)hMenu) ? 1 : 0;
    }
    // Validate first so a failed update leaves the original item alone.
    auto item = s_menus[menu].items[index];
    if (!ApplyMenuItemInfo(item, mi, isWide)) return 0;
    if (item.subMenuHandle && MenuContainsMenu(item.subMenuHandle, menu)) return 0;
    s_menus[menu].items[index] = std::move(item);
    return 1;
}

int SetMenuItemInfoW(void* hMenu, uint32_t uItem, int fByPosition, void* lpmii) {
    return SetMenuItemInfoHelper(hMenu, uItem, fByPosition, lpmii, true);
}

int SetMenuItemInfoA(void* hMenu, uint32_t uItem, int fByPosition, void* lpmii) {
    return SetMenuItemInfoHelper(hMenu, uItem, fByPosition, lpmii, false);
}

static int GetMenuItemInfoHelper(void* hMenu, uint32_t uItem, int byPosition, void* info, bool wide) {
    auto* mi = ReadMenuItemInfo(info, false);
    if (!mi) return 0;
    uint32_t menu = 0;
    size_t index = 0;
    if (!ResolveMenuItem((uint32_t)(uintptr_t)hMenu, uItem,
                         byPosition ? kMF_BYPOSITION : 0, menu, index)) return 0;
    const auto& item = s_menus[menu].items[index];
    const uint32_t mask = *(uint32_t*)(mi + 4);
    auto put = [&](unsigned offset, uint32_t value) { *(uint32_t*)(mi + offset) = value; };
    if (mask & (MIIM_TYPE | MIIM_FTYPE)) {
        uint32_t type = item.flags & (kMenuTypeMask & ~MFT_BITMAP);
        // The legacy MIIM_TYPE view exposes ordinary bitmaps as MFT_BITMAP.
        if ((mask & MIIM_TYPE) && ((item.flags & MFT_BITMAP) || item.bitmap > 11)) type |= MFT_BITMAP;
        put(8, type);
    }
    if (mask & MIIM_STATE) put(12, item.flags & kMenuStateMask);
    if (mask & MIIM_ID) put(16, item.id);
    if (mask & MIIM_SUBMENU) put(20, item.subMenuHandle);
    else if (mask & MIIM_TYPE) put(20, 0);
    if (mask & kMenuInfoCheckmarks) {
        put(24, item.checkedBitmap);
        put(28, item.uncheckedBitmap);
    }
    if (mask & kMenuInfoData) put(32, item.itemData);
    if (*(uint32_t*)mi == 48 && (mask & (kMenuInfoBitmap | MIIM_TYPE))) put(44, item.bitmap);
    if (mask & (MIIM_TYPE | MIIM_STRING)) {
        const uint32_t buffer = *(uint32_t*)(mi + 36);
        const uint32_t capacity = *(uint32_t*)(mi + 40);
        const bool legacyNonString = (mask & MIIM_TYPE) &&
            ((item.flags & (MFT_BITMAP | MFT_OWNERDRAW | MFT_SEPARATOR)) || item.bitmap > 11);
        size_t length = item.text.size();
        if (legacyNonString) put(36, item.bitmap);
        else if (buffer && capacity) {
            auto* dst = guest::ptr(buffer);
            if (!dst) return 0;
            length = std::min(length, (size_t)capacity - 1);
            if (wide) {
                for (size_t i = 0; i < length; ++i) ((uint16_t*)dst)[i] = (uint16_t)item.text[i];
                ((uint16_t*)dst)[length] = 0;
            } else {
                for (size_t i = 0; i < length; ++i) dst[i] = MenuAnsiByte(item.text[i]);
                dst[length] = 0;
            }
        }
        put(40, (uint32_t)length);
    }
    return 1;
}

int GetMenuItemInfoW(void* hMenu, uint32_t uItem, int byPosition, void* info) {
    return GetMenuItemInfoHelper(hMenu, uItem, byPosition, info, true);
}

int GetMenuItemInfoA(void* hMenu, uint32_t uItem, int byPosition, void* info) {
    return GetMenuItemInfoHelper(hMenu, uItem, byPosition, info, false);
}

int GetMenuItemRect(void* hWnd, void* hMenu, uint32_t uItem, void* lprcItem) {
    if (lprcItem) {
        guest::wr32((uintptr_t)lprcItem, 0);
        guest::wr32((uintptr_t)lprcItem + 4, 0);
        guest::wr32((uintptr_t)lprcItem + 8, 10);
        guest::wr32((uintptr_t)lprcItem + 12, 10);
    }
    return 1;
}

// EndMenu may come from the owner's own procedure (WM_ENTERMENULOOP,
// WM_ENTERIDLE, a timer) while the menu loop below runs on the stack.
static std::atomic<bool> s_endMenuRequested{false};

static void SendMenuNotify(uint32_t ownerHwnd, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    if (ownerHwnd) SendMessageToWndProc(ownerHwnd, msg, wParam, lParam);
}

static void RenderOwnerDrawMenuItems(uint32_t menuHandle, uint32_t ownerHwnd, std::set<uint32_t>& visited) {
    if (!ownerHwnd || !visited.insert(menuHandle).second) return;
    auto menuIt = s_menus.find(menuHandle);
    if (menuIt == s_menus.end()) return;

    static uint32_t s_structAddr = 0;
    if (!s_structAddr) s_structAddr = guest::alloc(48);
    if (!s_structAddr) return;

    for (size_t i = 0; i < menuIt->second.items.size(); ++i) {
        auto& item = menuIt->second.items[i];
        if (item.subMenuHandle) {
            RenderOwnerDrawMenuItems(item.subMenuHandle, ownerHwnd, visited);
            menuIt = s_menus.find(menuHandle);
            if (menuIt == s_menus.end() || i >= menuIt->second.items.size()) return;
        }
        auto& cur = menuIt->second.items[i];
        if (!(cur.flags & 0x0100 /* MF_OWNERDRAW */) || (cur.flags & 0x0800 /* MF_SEPARATOR */)) continue;

        const uint32_t mis[6] = {1 /* ODT_MENU */, 0, cur.id, 0, 0, cur.itemData};
        guest::write(s_structAddr, mis, sizeof(mis));
        SendMenuNotify(ownerHwnd, 0x002C /* WM_MEASUREITEM */, 0, s_structAddr);

        int w = (int)guest::rd32(s_structAddr + 12);
        int h = (int)guest::rd32(s_structAddr + 16);
        w = (w > 0) ? std::clamp(w, 16, 640) : 150;
        h = (h > 0) ? std::clamp(h, 16, 128) : 22;

        void* memDC = Gdi32::CreateCompatibleDC(nullptr);
        void* bmp = Gdi32::CreateBitmap(w, h, 1, 32, nullptr);
        if (!memDC || !bmp) {
            if (bmp) Gdi32::DeleteObject(bmp);
            if (memDC) Gdi32::DeleteDC(memDC);
            continue;
        }
        void* oldBmp = Gdi32::SelectObject(memDC, bmp);
        const uint32_t bmpHandle = (uint32_t)(uintptr_t)bmp;

        uint32_t baseState = 0;
        if (cur.flags & 0x0001) baseState |= 0x0002; // MF_GRAYED -> ODS_GRAYED
        if (cur.flags & 0x0002) baseState |= 0x0004; // MF_DISABLED -> ODS_DISABLED
        if (cur.flags & 0x0008) baseState |= 0x0008; // MF_CHECKED -> ODS_CHECKED

        auto drawState = [&](uint32_t state, uint8_t bgB, uint8_t bgG, uint8_t bgR, std::vector<uint8_t>& outPixels) {
            if (auto* gdiBmp = const_cast<Gdi32::GdiBitmap*>(Gdi32::GetGdiBitmap(bmpHandle))) {
                for (size_t p = 0; p + 3 < gdiBmp->pixels.size(); p += 4) {
                    gdiBmp->pixels[p + 0] = bgB;
                    gdiBmp->pixels[p + 1] = bgG;
                    gdiBmp->pixels[p + 2] = bgR;
                    gdiBmp->pixels[p + 3] = 255;
                }
            }
            const uint32_t dis[12] = {
                1 /* ODT_MENU */, 0, cur.id, 1 /* ODA_DRAWENTIRE */, state,
                menuHandle, (uint32_t)(uintptr_t)memDC,
                0, 0, (uint32_t)w, (uint32_t)h, cur.itemData
            };
            guest::write(s_structAddr, dis, sizeof(dis));
            SendMenuNotify(ownerHwnd, 0x002B /* WM_DRAWITEM */, 0, s_structAddr);
            if (const auto* gdiBmp = Gdi32::GetGdiBitmap(bmpHandle)) {
                outPixels = gdiBmp->pixels;
                for (size_t p = 3; p < outPixels.size(); p += 4) outPixels[p] = 255;
            }
        };

        std::vector<uint8_t> normalPx, selPx;
        drawState(baseState, 212, 212, 212, normalPx);
        if (!(cur.flags & 0x0003)) {
            drawState(baseState | 0x0001 /* ODS_SELECTED */, 215, 120, 0, selPx);
        }

        Gdi32::SelectObject(memDC, oldBmp);
        Gdi32::DeleteObject(bmp);
        Gdi32::DeleteDC(memDC);

        menuIt = s_menus.find(menuHandle);
        if (menuIt == s_menus.end() || i >= menuIt->second.items.size()) return;
        auto& dst = menuIt->second.items[i];
        dst.ownerDrawW = w;
        dst.ownerDrawH = h;
        dst.ownerDrawPixels = std::move(normalPx);
        dst.ownerDrawSelectedPixels = std::move(selPx);
    }
}

// Each open popup level is a real window of the menu class (#32768), as in
// Windows: created when the level opens (HCBT_CREATEWND, EVENT_OBJECT_CREATE),
// shown without activation (EVENT_OBJECT_SHOW) and announced with
// EVENT_SYSTEM_MENUPOPUPSTART; closing it announces EVENT_SYSTEM_MENUPOPUPEND,
// destroys the window (HCBT_DESTROYWND, EVENT_OBJECT_HIDE/DESTROY) and then
// tells the owner WM_UNINITMENUPOPUP. The desktop still draws the menu itself;
// the window has no size of its own.
struct MenuPopupLevel {
    uint32_t menu = 0;
    uint32_t hwnd = 0;
};

static uint32_t CreateMenuPopupWindow(uint32_t ownerHwnd, int x, int y) {
    static uint32_t s_menuClassName = 0;
    if (!s_menuClassName) s_menuClassName = AllocateGuestString("#32768");
    if (!s_menuClassName) return 0;
    void* hwnd = CreateWindowExA(0x00000181u /* WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_TOOLWINDOW */,
                                              (const char*)(uintptr_t)s_menuClassName, nullptr,
                                              0x84000000u /* WS_POPUP | WS_CLIPSIBLINGS */, x, y, 0, 0,
                                              (void*)(uintptr_t)ownerHwnd, nullptr, nullptr, nullptr);
    return (uint32_t)(uintptr_t)hwnd;
}

static void ShowMenuPopupWindow(uint32_t hwnd) {
    if (!hwnd || !s_desktop->IsWindowOpen(hwnd)) return;
    SetWindowPos((void*)(uintptr_t)hwnd, (void*)(intptr_t)-1 /* HWND_TOPMOST */, 0, 0, 0, 0,
                              0x0040u /* SWP_SHOWWINDOW */ | 0x0010u /* SWP_NOACTIVATE */ |
                              0x0002u /* SWP_NOMOVE */ | 0x0001u /* SWP_NOSIZE */);
    // Windows places the popup as it shows it.
    NotifyWinEvent(0x800B /* EVENT_OBJECT_LOCATIONCHANGE */, (HWND)(uintptr_t)hwnd, 0, 0);
    NotifyWinEvent(0x0006 /* EVENT_SYSTEM_MENUPOPUPSTART */, (HWND)(uintptr_t)hwnd, -4 /* OBJID_CLIENT */, 0);
}

static uint32_t OpenMenuPopupWindow(uint32_t ownerHwnd, int x, int y) {
    const uint32_t hwnd = CreateMenuPopupWindow(ownerHwnd, x, y);
    ShowMenuPopupWindow(hwnd);
    return hwnd;
}

// Closes one level: its window goes, then the owner hears WM_UNINITMENUPOPUP.
static void CloseMenuPopupLevel(uint32_t ownerHwnd, const MenuPopupLevel& level) {
    if (level.hwnd && s_desktop->IsWindowOpen(level.hwnd)) {
        if (IsWindowVisible((void*)(uintptr_t)level.hwnd))
            NotifyWinEvent(0x0007 /* EVENT_SYSTEM_MENUPOPUPEND */, (HWND)(uintptr_t)level.hwnd,
                                        -4 /* OBJID_CLIENT */, 0);
        DestroyWindow((void*)(uintptr_t)level.hwnd);
    }
    SendMenuNotify(ownerHwnd, 0x0125 /* WM_UNINITMENUPOPUP */, level.menu, 0);
}

static void CloseMenuPopupLevels(uint32_t ownerHwnd, std::vector<MenuPopupLevel>& levels) {
    while (!levels.empty()) {
        const MenuPopupLevel level = levels.back();
        levels.pop_back();
        CloseMenuPopupLevel(ownerHwnd, level);
    }
}

static bool IsKeyboardMessage(uint32_t msg) {
    return msg >= 0x0100 /* WM_KEYDOWN */ && msg <= 0x0109 /* WM_UNICHAR */;
}

// The menu loop owns the keyboard while it runs: key-downs move through the
// menu and every other keyboard message is consumed, so none reaches the owner.
static void RunPopupMenuLoop(uint32_t ownerHwnd, std::vector<MenuPopupLevel>* levels) {
    const uint32_t guestMsgAddr = guest::alloc(sizeof(GuestMsg));
    bool idleSent = false;
    while (guestMsgAddr && s_desktop->HasActivePopup() && !s_endMenuRequested) {
        if (ownerHwnd && !s_desktop->IsWindowOpen(ownerHwnd)) break;
        if (!idleSent && ComputeThreadWakeMask(GetCurrentThreadId()) == 0) {
            idleSent = true;
            SendMenuNotify(ownerHwnd, 0x0121 /* WM_ENTERIDLE */, 2 /* MSGF_MENU */, 0);
            continue;
        }
        bool quit = false;
        const bool gotMessage = HostModalGetMessage(guestMsgAddr, &quit);
        if (!gotMessage && quit) {
            PostQuitMessage((int)guest::rd32(guestMsgAddr + 8));
            break;
        }
        if (gotMessage) {
            idleSent = false;
            auto* m = (GuestMsg*)guest::ptr(guestMsgAddr);
            if (m && IsKeyboardMessage(m->message)) {
                if (m->message != 0x0100 /* WM_KEYDOWN */ && m->message != 0x0104 /* WM_SYSKEYDOWN */) continue;
                const uint32_t key = m->wParam;
                if (key == 0x12 /* VK_MENU */) continue;
                const size_t prevDepth = s_desktop->GetPopupDepth();
                const uint32_t prevMenu = s_desktop->GetActivePopupMenuHandle();
                const int prevHover = s_desktop->GetHoveredPopupItem();
                if (s_desktop->HandlePopupMenuKey(key) && levels) {
                    const size_t newDepth = s_desktop->GetPopupDepth();
                    const uint32_t newMenu = s_desktop->GetActivePopupMenuHandle();
                    if (newDepth > prevDepth && newMenu != prevMenu) {
                        SendMenuNotify(ownerHwnd, 0x0117 /* WM_INITMENUPOPUP */, newMenu, (uint32_t)(prevHover >= 0 ? prevHover : 0));
                        levels->push_back({newMenu, OpenMenuPopupWindow(ownerHwnd, 0, 0)});
                        const int hover = s_desktop->GetHoveredPopupItem();
                        auto mit = s_menus.find(newMenu);
                        if (mit != s_menus.end() && hover >= 0 && hover < (int)mit->second.items.size()) {
                            const auto& hi = mit->second.items[hover];
                            const uint32_t wp = hi.subMenuHandle ? ((0x0090u << 16) | (uint32_t)hover) : ((0x0080u << 16) | (hi.id & 0xFFFF));
                            SendMenuNotify(ownerHwnd, 0x011F /* WM_MENUSELECT */, wp, newMenu);
                        }
                    } else if (newDepth < prevDepth && levels->size() > 1) {
                        const MenuPopupLevel level = levels->back();
                        levels->pop_back();
                        CloseMenuPopupLevel(ownerHwnd, level);
                    }
                }
                continue;
            }
            TranslateMessage((void*)(uintptr_t)guestMsgAddr);
            DispatchMessageA((void*)(uintptr_t)guestMsgAddr);
        }
    }
    s_desktop->ClosePopupMenu();
    s_endMenuRequested = false;
}

static bool MatchMenuMnemonic(const std::wstring& text, uint32_t keyChar) {
    const uint32_t target = (uint32_t)std::towlower((wint_t)(keyChar & 0xFFFF));
    if (!target) return false;
    for (size_t i = 0; i + 1 < text.size(); ++i) {
        if (text[i] == L'&') {
            if (text[i + 1] == L'&') {
                ++i;
                continue;
            }
            return (uint32_t)std::towlower((wint_t)text[i + 1]) == target;
        }
    }
    return false;
}

// TrackPopupMenu, with the messages Windows sends the owner around its menu
// loop: WM_ENTERMENULOOP, capture taken from whoever held it, WM_INITMENU and
// WM_INITMENUPOPUP, WM_ENTERIDLE(MSGF_MENU) each time the queue runs dry, then
// on the way out WM_CAPTURECHANGED, WM_UNINITMENUPOPUP, WM_MENUSELECT(0xFFFF)
// and WM_EXITMENULOOP. An empty menu is never shown and returns FALSE.
static int TrackPopupMenuCommon(uint32_t menuHandle, uint32_t uFlags, int x, int y, uint32_t ownerHwnd) {
    if (!s_desktop) return 0;
    auto menuIt = s_menus.find(menuHandle);
    if (menuIt == s_menus.end()) {
        guest::set_last_error(1401); // ERROR_INVALID_MENU_HANDLE
        return 0;
    }
    if (!ownerHwnd || !s_desktop->IsWindowOpen(ownerHwnd)) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    if (s_menuCaptureOwner) {
        guest::set_last_error(1446); // ERROR_POPUP_ALREADY_ACTIVE
        return 0;
    }
    const bool returnCmd = (uFlags & 0x0100u) != 0; // TPM_RETURNCMD

    struct MenuCaptureGuard {
        uint32_t previousOwner = s_menuCaptureOwner;
        uint32_t previousThread = s_menuCaptureThread;
        ~MenuCaptureGuard() {
            if (s_captureWindow == s_menuCaptureOwner) {
                s_captureWindow = 0;
                SyncHostAbsoluteMouseCapture(false);
            }
            s_menuCaptureOwner = previousOwner;
            s_menuCaptureThread = previousThread;
        }
    } captureGuard;
    s_menuCaptureOwner = ownerHwnd;
    s_menuCaptureThread = GetCurrentThreadId();
    s_endMenuRequested = false;
    // The popup's window exists before the loop starts; it is shown once
    // WM_INITMENUPOPUP has had its say about the menu's contents.
    std::vector<MenuPopupLevel> levels{{menuHandle, CreateMenuPopupWindow(ownerHwnd, x, y)}};
    struct LevelsGuard {
        std::vector<MenuPopupLevel>& levels;
        ~LevelsGuard() {
            for (const auto& level : levels)
                if (level.hwnd && s_desktop->IsWindowOpen(level.hwnd))
                    DestroyWindow((void*)(uintptr_t)level.hwnd);
        }
    } levelsGuard{levels};
    SendMenuNotify(ownerHwnd, 0x0211 /* WM_ENTERMENULOOP */, 1 /* TrackPopupMenu */, 0);
    if (ownerHwnd && !s_desktop->IsWindowOpen(ownerHwnd)) return 0;

    // The menu takes the mouse capture; a window that held it is told.
    const uint32_t prevCapture = s_captureWindow;
    s_captureWindow = ownerHwnd;
    SyncHostAbsoluteMouseCapture(ownerHwnd != 0);
    if (prevCapture) SendMessageToWndProc(prevCapture, 0x0215 /* WM_CAPTURECHANGED */, 0, ownerHwnd);
    // Capture callbacks may destroy the menu owner. Do not create a popup
    // for a dead window or re-enter its procedure while unwinding destruction.
    if (ownerHwnd && !s_desktop->IsWindowOpen(ownerHwnd)) return 0;

    SendMenuNotify(ownerHwnd, 0x0116 /* WM_INITMENU */, menuHandle, 0);
    if (ownerHwnd && !s_desktop->IsWindowOpen(ownerHwnd)) return 0;
    SendMenuNotify(ownerHwnd, 0x0117 /* WM_INITMENUPOPUP */, menuHandle, 0);
    if (ownerHwnd && !s_desktop->IsWindowOpen(ownerHwnd)) return 0;

    // WM_INITMENUPOPUP may populate an initially empty menu, or remove it.
    menuIt = s_menus.find(menuHandle);
    if (menuIt == s_menus.end() || menuIt->second.items.empty()) {
        s_captureWindow = 0;
        SyncHostAbsoluteMouseCapture(false);
        SendMenuNotify(ownerHwnd, 0x0215 /* WM_CAPTURECHANGED */, 0, 0);
        SendMenuNotify(ownerHwnd, 0x0212 /* WM_EXITMENULOOP */, 1, 0);
        CloseMenuPopupLevels(ownerHwnd, levels);
        return 0;
    }

    {
        std::set<uint32_t> visited;
        RenderOwnerDrawMenuItems(menuHandle, ownerHwnd, visited);
    }

    s_desktop->ShowPopupMenu(menuHandle, ownerHwnd, x, y, returnCmd);
    ShowMenuPopupWindow(levels.front().hwnd);
    RunPopupMenuLoop(ownerHwnd, &levels);

    if (s_captureWindow == ownerHwnd) {
        s_captureWindow = 0;
        SyncHostAbsoluteMouseCapture(false);
    }
    SendMenuNotify(ownerHwnd, 0x0215 /* WM_CAPTURECHANGED */, 0, 0);
    CloseMenuPopupLevels(ownerHwnd, levels);
    SendMenuNotify(ownerHwnd, 0x011F /* WM_MENUSELECT */, 0xFFFF0000u, 0);
    SendMenuNotify(ownerHwnd, 0x0212 /* WM_EXITMENULOOP */, 1, 0);

    if (returnCmd) return (int)s_desktop->GetPopupSelectedId();
    return 1;
}

void TrackMenuBarKey(void* hWnd, uint32_t keyChar) {
    const uint32_t ownerHwnd = (uint32_t)(uintptr_t)hWnd;
    if (!s_desktop || !ownerHwnd || !s_desktop->IsWindowOpen(ownerHwnd)) return;
    if (s_menuCaptureOwner) return;

    VirtualWindow* win = s_desktop->GetWindow(ownerHwnd);
    const uint32_t menuHandle = win ? win->menuHandle : 0;

    struct MenuCaptureGuard {
        uint32_t previousOwner = s_menuCaptureOwner;
        uint32_t previousThread = s_menuCaptureThread;
        ~MenuCaptureGuard() {
            if (s_captureWindow == s_menuCaptureOwner) {
                s_captureWindow = 0;
                SyncHostAbsoluteMouseCapture(false);
            }
            s_menuCaptureOwner = previousOwner;
            s_menuCaptureThread = previousThread;
        }
    } captureGuard;
    s_menuCaptureOwner = ownerHwnd;
    s_menuCaptureThread = GetCurrentThreadId();
    s_endMenuRequested = false;

    SendMenuNotify(ownerHwnd, 0x0211 /* WM_ENTERMENULOOP */, 0, 0);
    if (!s_desktop->IsWindowOpen(ownerHwnd)) return;

    const uint32_t prevCapture = s_captureWindow;
    s_captureWindow = ownerHwnd;
    SyncHostAbsoluteMouseCapture(true);
    if (prevCapture) SendMessageToWndProc(prevCapture, 0x0215 /* WM_CAPTURECHANGED */, 0, ownerHwnd);
    if (!s_desktop->IsWindowOpen(ownerHwnd)) return;

    SendMenuNotify(ownerHwnd, 0x0116 /* WM_INITMENU */, menuHandle, 0);
    if (!s_desktop->IsWindowOpen(ownerHwnd)) return;

    auto releaseAndExit = [&]() {
        if (s_captureWindow == ownerHwnd) {
            s_captureWindow = 0;
            SyncHostAbsoluteMouseCapture(false);
        }
        SendMenuNotify(ownerHwnd, 0x0215 /* WM_CAPTURECHANGED */, 0, 0);
        SendMenuNotify(ownerHwnd, 0x011F /* WM_MENUSELECT */, 0xFFFF0000u, 0);
        SendMenuNotify(ownerHwnd, 0x0212 /* WM_EXITMENULOOP */, 0, 0);
    };

    auto menuIt = menuHandle ? s_menus.find(menuHandle) : s_menus.end();
    int matchPos = -1;
    if (menuIt != s_menus.end()) {
        for (size_t i = 0; i < menuIt->second.items.size(); ++i) {
            if (MatchMenuMnemonic(menuIt->second.items[i].text, keyChar)) {
                matchPos = (int)i;
                break;
            }
        }
    }

    if (matchPos < 0) {
        const uint32_t menuFlag = menuHandle ? 0u : 0x2000u /* MF_SYSMENU */;
        SendMenuNotify(ownerHwnd, 0x0120 /* WM_MENUCHAR */, (menuFlag << 16) | (keyChar & 0xFFFFu), menuHandle);
        releaseAndExit();
        return;
    }

    const bool rootNotifyByPos = (menuIt->second.style & 0x08000000u /* MNS_NOTIFYBYPOS */) != 0;
    const MenuItem matchedItem = menuIt->second.items[matchPos];

    if (matchedItem.subMenuHandle == 0) {
        SendMenuNotify(ownerHwnd, 0x011F /* WM_MENUSELECT */,
                       (0x0080u /* MF_HILITE */ << 16) | (matchedItem.id & 0xFFFFu), menuHandle);
        releaseAndExit();
        if (!(matchedItem.flags & 0x0003u)) {
            if (rootNotifyByPos) {
                SendMenuNotify(ownerHwnd, 0x0126 /* WM_MENUCOMMAND */, (uint32_t)matchPos, menuHandle);
            } else {
                SendMenuNotify(ownerHwnd, 0x0111 /* WM_COMMAND */, matchedItem.id & 0xFFFFu, 0);
            }
        }
        return;
    }

    const uint32_t subHandle = matchedItem.subMenuHandle;
    SendMenuNotify(ownerHwnd, 0x011F /* WM_MENUSELECT */,
                   ((0x0080u /* MF_HILITE */ | 0x0010u /* MF_POPUP */) << 16) | (uint32_t)matchPos, menuHandle);
    SendMenuNotify(ownerHwnd, 0x0117 /* WM_INITMENUPOPUP */, subHandle, (uint32_t)matchPos);
    if (!s_desktop->IsWindowOpen(ownerHwnd)) return;

    auto subIt = s_menus.find(subHandle);
    if (subIt == s_menus.end() || subIt->second.items.empty()) {
        SendMenuNotify(ownerHwnd, 0x0125 /* WM_UNINITMENUPOPUP */, subHandle, 0);
        releaseAndExit();
        return;
    }

    {
        std::set<uint32_t> visited;
        RenderOwnerDrawMenuItems(subHandle, ownerHwnd, visited);
    }

    const int popX = win ? (win->rect.x + 8) : 8;
    const int popY = win ? (win->rect.y + 44) : 44;
    std::vector<MenuPopupLevel> levels{{subHandle, OpenMenuPopupWindow(ownerHwnd, popX, popY)}};
    s_desktop->ShowPopupMenu(subHandle, ownerHwnd, popX, popY, true /* returnCmd */);
    s_desktop->HandlePopupMenuKey(0x28 /* VK_DOWN */);
    const int firstHover = s_desktop->GetHoveredPopupItem();
    subIt = s_menus.find(subHandle);
    if (subIt != s_menus.end() && firstHover >= 0 && firstHover < (int)subIt->second.items.size()) {
        const auto& fi = subIt->second.items[firstHover];
        const uint32_t wp = fi.subMenuHandle ? ((0x0090u << 16) | (uint32_t)firstHover) : ((0x0080u << 16) | (fi.id & 0xFFFFu));
        SendMenuNotify(ownerHwnd, 0x011F /* WM_MENUSELECT */, wp, subHandle);
    }

    RunPopupMenuLoop(ownerHwnd, &levels);

    if (s_captureWindow == ownerHwnd) {
        s_captureWindow = 0;
        SyncHostAbsoluteMouseCapture(false);
    }
    SendMenuNotify(ownerHwnd, 0x0215 /* WM_CAPTURECHANGED */, 0, 0);
    CloseMenuPopupLevels(ownerHwnd, levels);
    SendMenuNotify(ownerHwnd, 0x011F /* WM_MENUSELECT */, 0xFFFF0000u, 0);
    SendMenuNotify(ownerHwnd, 0x0212 /* WM_EXITMENULOOP */, 0, 0);

    const uint32_t selId = s_desktop->GetPopupSelectedId();
    const uint32_t selMenu = s_desktop->GetPopupSelectedMenu();
    const int selPos = s_desktop->GetPopupSelectedPos();
    if (selMenu && selPos >= 0) {
        if (rootNotifyByPos) {
            SendMenuNotify(ownerHwnd, 0x0126 /* WM_MENUCOMMAND */, (uint32_t)selPos, selMenu);
        } else {
            SendMenuNotify(ownerHwnd, 0x0111 /* WM_COMMAND */, selId & 0xFFFFu, 0);
        }
    }
}

int EndMenu() {
    s_endMenuRequested = true;
    return 1;
}

int TrackPopupMenu(void* hMenu, uint32_t uFlags, int x, int y, int nReserved, void* hWnd, const void* prcRect) {
    uint32_t menuHandle = (uint32_t)(uintptr_t)hMenu;
    (void)nReserved; (void)prcRect;

    LOG_INFO << "[User32] TrackPopupMenu hMenu=" << menuHandle
             << " x=" << x << " y=" << y
             << " hWnd=" << (uint32_t)(uintptr_t)hWnd
             << " uFlags=0x" << std::hex << uFlags << std::dec << std::endl;

    return TrackPopupMenuCommon(menuHandle, uFlags, x, y, (uint32_t)(uintptr_t)hWnd);
}

int TrackPopupMenuEx(void* hMenu, uint32_t uFlags, int x, int y, void* hWnd, void* tpmpParams) {
    uint32_t menuHandle = (uint32_t)(uintptr_t)hMenu;
    (void)tpmpParams;

    LOG_INFO << "[User32] TrackPopupMenuEx hMenu=" << menuHandle
             << " x=" << x << " y=" << y
             << " hWnd=" << (uint32_t)(uintptr_t)hWnd
             << " uFlags=0x" << std::hex << uFlags << std::dec << std::endl;

    return TrackPopupMenuCommon(menuHandle, uFlags, x, y, (uint32_t)(uintptr_t)hWnd);
}

int IsMenu(void* hMenu) {
    uint32_t h = (uint32_t)(uintptr_t)hMenu;
    return s_menus.count(h) ? 1 : 0;
}

const Menu* GetMenuData(uint32_t handle) {
    if (s_menus.count(handle)) {
        return &s_menus[handle];
    }
    return nullptr;
}
} // namespace User32
