// Description: Keyboard, mouse, focus, character, and cursor input APIs
#include "user32_internal.hpp"
#include "../../menu/menu.h"
#include <SDL3/SDL.h>
#include "sdl/relative_mouse.h"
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
static bool s_lastGuestWarpValid = false;
static int s_lastGuestWarpGuestX = 0;
static int s_lastGuestWarpGuestY = 0;
static int s_lastGuestWarpHostX = 0;
static int s_lastGuestWarpHostY = 0;

static bool IsVirtualKeyDownFromSDL(int vKey) {
    if (fl_menu_open()) return false;
    Uint32 mouseState = SDL_GetMouseState(nullptr, nullptr);
    switch (vKey) {
        case 0x01: return !fl_menu_mouse_blocked(SDL_BUTTON_LEFT) && (mouseState & SDL_BUTTON_MASK(SDL_BUTTON_LEFT)) != 0;
        case 0x02: return !fl_menu_mouse_blocked(SDL_BUTTON_RIGHT) && (mouseState & SDL_BUTTON_MASK(SDL_BUTTON_RIGHT)) != 0;
        case 0x04: return !fl_menu_mouse_blocked(SDL_BUTTON_MIDDLE) && (mouseState & SDL_BUTTON_MASK(SDL_BUTTON_MIDDLE)) != 0;
        case 0x05: return !fl_menu_mouse_blocked(SDL_BUTTON_X1) && (mouseState & SDL_BUTTON_MASK(SDL_BUTTON_X1)) != 0;
        case 0x06: return !fl_menu_mouse_blocked(SDL_BUTTON_X2) && (mouseState & SDL_BUTTON_MASK(SDL_BUTTON_X2)) != 0;
        default: break;
    }
    int keyCount = 0;
    const bool* kbd = SDL_GetKeyboardState(&keyCount);
    if (!kbd || keyCount <= 0) return false;
    auto isDown = [&](SDL_Scancode sc) -> bool {
        return (int)sc >= 0 && (int)sc < keyCount && !fl_menu_key_blocked(sc) && kbd[(int)sc] != 0;
    };
    if (vKey >= 0x41 && vKey <= 0x5A) {
        return isDown((SDL_Scancode)((int)SDL_SCANCODE_A + (vKey - 0x41)));
    }
    if (vKey >= 0x30 && vKey <= 0x39) {
        static const SDL_Scancode kDigitScans[10] = {
            SDL_SCANCODE_0, SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4,
            SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9
        };
        return isDown(kDigitScans[vKey - 0x30]);
    }
    switch (vKey) {
        case 0x08: return isDown(SDL_SCANCODE_BACKSPACE);
        case 0x09: return isDown(SDL_SCANCODE_TAB);
        case 0x0D: return isDown(SDL_SCANCODE_RETURN);
        case 0x10: return isDown(SDL_SCANCODE_LSHIFT) || isDown(SDL_SCANCODE_RSHIFT);
        case 0x11: return isDown(SDL_SCANCODE_LCTRL) || isDown(SDL_SCANCODE_RCTRL);
        case 0x12: return isDown(SDL_SCANCODE_LALT) || isDown(SDL_SCANCODE_RALT);
        case 0x1B: return isDown(SDL_SCANCODE_ESCAPE);
        case 0x20: return isDown(SDL_SCANCODE_SPACE);
        case 0x25: return isDown(SDL_SCANCODE_LEFT);
        case 0x26: return isDown(SDL_SCANCODE_UP);
        case 0x27: return isDown(SDL_SCANCODE_RIGHT);
        case 0x28: return isDown(SDL_SCANCODE_DOWN);
        case 0x70: return isDown(SDL_SCANCODE_F1);
        case 0x71: return isDown(SDL_SCANCODE_F2);
        case 0x72: return isDown(SDL_SCANCODE_F3);
        case 0x73: return isDown(SDL_SCANCODE_F4);
        case 0x74: return isDown(SDL_SCANCODE_F5);
        case 0x75: return isDown(SDL_SCANCODE_F6);
        case 0x76: return isDown(SDL_SCANCODE_F7);
        case 0x77: return isDown(SDL_SCANCODE_F8);
        case 0x78: return isDown(SDL_SCANCODE_F9);
        case 0x79: return isDown(SDL_SCANCODE_F10);
        case 0x7A: return isDown(SDL_SCANCODE_F11);
        case 0x7B: return isDown(SDL_SCANCODE_F12);
        default: return false;
    }
}


int GetAsyncKeyState(int vKey) {
    if (fl_menu_open()) return 0;
    // Poll-driven games can query GetAsyncKeyState in tight loops without
    // ever entering Get/PeekMessage. Pump host events here to keep state live.
    if (GetInstance()) {
        PumpSDLEvents();
    }

    // High-order bit (0x8000) = key is currently down
    // Low-order bit (0x0001) = compatibility "pressed" latch
    //
    // Some older games poll GetAsyncKeyState from multiple subsystems per
    // frame and effectively expect the press edge to remain visible until the
    // key is released. If we consume the edge on the first query, menu/input
    // handling becomes extremely lossy.
    bool down = false;
    bool restrictFocusLoss = s_instance && s_instance->m_gameSettings.restrictFocusLoss;
    auto getGuestMouseButtonDown = [&](int mouseVk) -> bool {
        if (!s_desktop) return false;
        uint32_t buttons = s_desktop->GetMouseButtonState();
        switch (mouseVk) {
            case 0x01: return (buttons & SDL_BUTTON_MASK(SDL_BUTTON_LEFT)) != 0;   // VK_LBUTTON
            case 0x02: return (buttons & SDL_BUTTON_MASK(SDL_BUTTON_RIGHT)) != 0;  // VK_RBUTTON
            case 0x04: return (buttons & SDL_BUTTON_MASK(SDL_BUTTON_MIDDLE)) != 0; // VK_MBUTTON
            case 0x05: return (buttons & SDL_BUTTON_MASK(SDL_BUTTON_X1)) != 0;     // VK_XBUTTON1
            case 0x06: return (buttons & SDL_BUTTON_MASK(SDL_BUTTON_X2)) != 0;     // VK_XBUTTON2
            default: return false;
        }
    };
    {
        // Lock s_keyStatesMutex for cross-thread safety (main thread writes
        // via SetKeyState, guest thread reads here).
        std::lock_guard<std::mutex> lock(s_keyStatesMutex);
        auto it = s_keyStates.find(vKey);
        if (it != s_keyStates.end() && it->second) {
            down = true;
        }
        if (getGuestMouseButtonDown(vKey)) {
            down = true;
        } else if (!restrictFocusLoss && vKey != 0x01 && vKey != 0x02 && vKey != 0x04 && vKey != 0x05 && vKey != 0x06 &&
                   IsVirtualKeyDownFromSDL(vKey)) {
            down = true;
        }
        // In restrictFocusLoss mode, never let SDL's focus-loss key clears
        // overwrite our event-tracked s_keyStates.  Only update when the state
        // changes due to actual events (mouse buttons handled below, keyboard
        // events tracked by main.cpp's SetKeyState).
        if (!restrictFocusLoss && s_keyStates[vKey] != down) {
            bool wasDown = s_keyStates[vKey];
            s_keyStates[vKey] = down;
            if (!wasDown && down) {
                s_keyEdgePressed[vKey] = true;
            }
        }
    }

    int result = 0;
    if (down) {
        result |= 0x8000;
    }
    {
        std::lock_guard<std::mutex> lock(s_keyStatesMutex);
        auto edgeIt = s_keyEdgePressed.find(vKey);
        if (edgeIt != s_keyEdgePressed.end() && edgeIt->second) {
            result |= 0x0001;
        }
    }

    static std::map<int, int> s_asyncLast;
    int last = s_asyncLast.count(vKey) ? s_asyncLast[vKey] : -1;
    if (result != last || result != 0) {
        s_asyncLast[vKey] = result;
        LOG_INFO << "[User32] GetAsyncKeyState vk=0x" << std::hex << vKey
                 << " -> 0x" << result << std::dec
                 << " focused=0x" << std::hex << s_focusedWindow << std::dec << std::endl;
    }
    return result;
}

uint16_t VkKeyScanA(char ch) {
    return VkKeyScanW((uint8_t)ch);
}

uint16_t VkKeyScanW(uint16_t ch) {
    // Invert the active US character mapping, preferring unmodified keys.
    if (ch > 0x7F) return 0xFFFF;
    uint8_t state[256] = {};
    for (uint16_t modifiers = 0; modifiers < 4; ++modifiers) {
        state[0x10] = (modifiers & 1) ? 0x80 : 0;
        state[0x11] = (modifiers & 2) ? 0x80 : 0;
        for (uint16_t vk = 1; vk < 256; ++vk) {
            if (vk >= 0x60 && vk <= 0x6F) continue; // Prefer the main keyboard over the keypad.
            uint16_t chars[2] = {};
            if (FlToAscii(vk, state, chars) == 1 && chars[0] == ch)
                return vk | (modifiers << 8);
        }
    }
    return 0xFFFF;
}

uint32_t OemKeyScan(uint16_t wOemChar) {
    // Only the low byte is an OEM character; high bits are ignored.
    uint8_t oemChar = (uint8_t)(wOemChar & 0xFF);
    if (oemChar >= 0x80) return 0xFFFFFFFF;
    uint16_t vkey = VkKeyScanW((uint16_t)oemChar);
    if (vkey == 0xFFFF) return 0xFFFFFFFF;
    uint32_t scan = MapVirtualKeyA(vkey & 0xFF, 0);
    if (scan == 0) return 0xFFFFFFFF;
    return ((uint32_t)(vkey & 0xFF00) << 8) | scan;
}

uint32_t MapVirtualKeyA(uint32_t uCode, uint32_t uMapType) {
    // VK -> scan code table (US standard layout, set 1)
    static const uint8_t vkToScan[256] = {
        // 0x00
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x0E, 0x0F, 0x00, 0x00, 0x00, 0x1C, 0x00, 0x00, // 08-0F: Back,Tab,_,_,_,Ret
        // 0x10
        0x2A, 0x1D, 0x38, 0x00, 0x3A, 0x00, 0x00, 0x00, // 10-17: Shift,Ctrl,Alt,_,Caps
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, // 18-1F: _,_,_,Esc
        // 0x20
        0x39, 0x49, 0x51, 0x4F, 0x47, 0x4B, 0x48, 0x4D, // 20-27: Spc,PgUp,PgDn,End,Home,Left,Up,Right
        0x50, 0x52, 0x53, 0x00, 0x00, 0x00, 0x00, 0x00, // 28-2F: Down,Ins,Del
        // 0x30  numbers row
        0x0B, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, // 30-37: 0-7
        0x09, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // 38-3F: 8,9
        // 0x40  letters A-Z
        0x00, 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, // 40-47
        0x23, 0x17, 0x24, 0x25, 0x26, 0x32, 0x31, 0x18, // 48-4F
        0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, // 50-57
        0x2D, 0x15, 0x2C, 0x00, 0x00, 0x00, 0x00, 0x00, // 58-5F: X,Y,Z
        // 0x60  numpad
        0x52, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, // 60-67: Num0-7
        0x48, 0x49, 0x37, 0x4E, 0x00, 0x4A, 0x53, 0x35, // 68-6F: Num8,Num9,Mul,Add,_,Sub,Dec,Div
        // 0x70  F-keys
        0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, // 70-77: F1-F8
        0x43, 0x44, 0x57, 0x58, 0x00, 0x00, 0x00, 0x00, // 78-7F: F9-F12
        // 0x80-0xFF: fill with zeros
        0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, // 80-8F
        0x45, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // 90-97: NumLock(90),ScrollLock(91)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // 98-9F
        0x2A, 0x36, 0x1D, 0x1D, 0x38, 0x38, 0x00, 0x00, // A0-A7: LShift,RShift,LCtrl,RCtrl,LAlt,RAlt
        0,0,0,0,0,0,0,0, // A8-AF
        0,0,0,0,0,0,0,0, // B0-B7
        0x00, 0x00, 0x27, 0x0D, 0x33, 0x0C, 0x34, 0x35, // B8-BF: VK_OEM_1(;) PLUS(=) COMMA MINUS PERIOD OEM_2(/)
        0x29, 0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,           // C0-CF: VK_OEM_3(`)
        0,0,0,0,0,0,0,0,                                // D0-D7
        0x00, 0x00, 0x00, 0x1A, 0x2B, 0x1B, 0x28, 0x00, // D8-DF: VK_OEM_4([) OEM_5(\) OEM_6(]) OEM_7(')
        0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, // E0-EF
        0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, // F0-FF
    };
    // Scan code -> VK table (reverse, using same data)
    static uint8_t scanToVk[128] = {0};
    static bool scanToVkInited = false;
    if (!scanToVkInited) {
        for (int v = 0; v < 256; v++) {
            uint8_t sc = vkToScan[v];
            if (sc && sc < 128 && scanToVk[sc] == 0)
                scanToVk[sc] = (uint8_t)v;
        }
        // Unextended 0x35 is the '/' key; keypad '/' (VK_DIVIDE) is E0 35.
        scanToVk[0x35] = 0xBF;
        scanToVk[0x36] = 0x10; // VK_SHIFT (RShift maps to generic VK_SHIFT in MAPVK_VSC_TO_VK)
        scanToVkInited = true;
    }

    switch (uMapType) {
        case 0: // MAPVK_VK_TO_VSC
            if (uCode < 256) return vkToScan[uCode];
            return 0;
        case 1: // MAPVK_VSC_TO_VK
            if (uCode < 128) return scanToVk[uCode];
            return 0;
        case 3: // MAPVK_VSC_TO_VK_EX
            switch (uCode) {
                case 0x2A: return 0xA0; // VK_LSHIFT
                case 0x36: return 0xA1; // VK_RSHIFT
                case 0x1D: return 0xA2; // VK_LCONTROL
                case 0xE01D: return 0xA3; // VK_RCONTROL
                case 0xE11D: return 0x13; // VK_PAUSE
                case 0x38: return 0xA4; // VK_LMENU
                case 0xE038: return 0xA5; // VK_RMENU
                case 0x37: return 0x6A; // VK_MULTIPLY
                case 0xE037: return 0x2C; // VK_SNAPSHOT
                case 0xE046: return 0x03; // VK_CANCEL
                default: return uCode < 128 ? scanToVk[uCode] : 0;
            }
        case 4: // MAPVK_VK_TO_VSC_EX
            switch (uCode) {
                case 0xA1: return 0x36;   // VK_RSHIFT
                case 0xA3: return 0xE01D; // VK_RCONTROL
                case 0xA5: return 0xE038; // VK_RMENU
                case 0x13: return 0xE11D; // VK_PAUSE
                case 0x03: return 0xE046; // VK_CANCEL
                case 0x2C: return 0x54;   // VK_SNAPSHOT
                default: return uCode < 256 ? vkToScan[uCode] : 0;
            }
        case 2: { // MAPVK_VK_TO_CHAR
            // Return the unshifted character for a VK
            if (uCode >= 0x30 && uCode <= 0x39) return uCode; // digits
            if (uCode >= 0x41 && uCode <= 0x5A) return uCode; // letters (uppercase)
            // OEM keys (using ASCII codes to avoid char literal ambiguity)
            if (uCode == 0xBC) return 0x2C; // ,
            if (uCode == 0xBE) return 0x2E; // .
            if (uCode == 0xBF) return 0x2F; // /
            if (uCode == 0xBA) return 0x3B; // ;
            if (uCode == 0xDE) return 0x27; // '
            if (uCode == 0xDB) return 0x5B; // [
            if (uCode == 0xDD) return 0x5D; // ]
            if (uCode == 0xBB) return 0x3D; // =
            if (uCode == 0xBD) return 0x2D; // -
            if (uCode == 0xC0) return 0x60; // `
            if (uCode == 0xDC) return 0x5C; // backslash
            return 0;
        }
        default:
            return 0;
    }
}

uint32_t MapVirtualKeyW(uint32_t uCode, uint32_t uMapType) {
    return MapVirtualKeyA(uCode, uMapType);
}

uint32_t MapVirtualKeyExA(uint32_t uCode, uint32_t uMapType, void* dwhkl) {
    // Same as MapVirtualKeyA — ignore locale handle (dwhkl) for now
    return MapVirtualKeyA(uCode, uMapType);
}

uint32_t MapVirtualKeyExW(uint32_t uCode, uint32_t uMapType, void* dwhkl) {
    return MapVirtualKeyA(uCode, uMapType);
}

// Key name for a WM_KEYDOWN-style lParam (scan code in bits 16-23, extended flag in
// bit 24); shared by GetKeyNameTextA and GetKeyNameTextW.
static std::string KeyNameForLParam(int32_t lParam) {
    // lParam contains the OEM scan code and extended key flag.
    // Extract scan code (bits 16-23) and extended flag (bit 24).
    uint32_t scanCode = ((uint32_t)lParam >> 16) & 0xFF;
    uint32_t extended = ((uint32_t)lParam >> 24) & 0x1;

    // Map scan code to a simple key name.
    std::string keyName;
    if (extended) {
        // Extended keys (e.g., right-side Ctrl/Alt, arrow keys)
        switch (scanCode) {
            case 0x1C: keyName = "Num Enter"; break;
            case 0x1D: keyName = "Right Ctrl"; break;
            case 0x35: keyName = "Num /"; break;
            case 0x37: keyName = "Prnt Scrn"; break;
            case 0x38: keyName = "Right Alt"; break;
            case 0x45: keyName = "Num Lock"; break;
            case 0x46: keyName = "Break"; break;
            case 0x47: keyName = "Home"; break;
            case 0x48: keyName = "Up"; break;
            case 0x49: keyName = "Page Up"; break;
            case 0x4B: keyName = "Left"; break;
            case 0x4D: keyName = "Right"; break;
            case 0x4F: keyName = "End"; break;
            case 0x50: keyName = "Down"; break;
            case 0x51: keyName = "Page Down"; break;
            case 0x52: keyName = "Insert"; break;
            case 0x53: keyName = "Delete"; break;
            case 0x5B: keyName = "Left Windows"; break;
            case 0x5C: keyName = "Right Windows"; break;
            case 0x5D: keyName = "Application"; break;
            default: break;
        }
    } else {
        // Standard keys by scan code
        switch (scanCode) {
            case 0x01: keyName = "Esc"; break;
            case 0x02: keyName = "1"; break;
            case 0x03: keyName = "2"; break;
            case 0x04: keyName = "3"; break;
            case 0x05: keyName = "4"; break;
            case 0x06: keyName = "5"; break;
            case 0x07: keyName = "6"; break;
            case 0x08: keyName = "7"; break;
            case 0x09: keyName = "8"; break;
            case 0x0A: keyName = "9"; break;
            case 0x0B: keyName = "0"; break;
            case 0x0C: keyName = "-"; break;
            case 0x0D: keyName = "="; break;
            case 0x0E: keyName = "Backspace"; break;
            case 0x0F: keyName = "Tab"; break;
            case 0x10: keyName = "Q"; break;
            case 0x11: keyName = "W"; break;
            case 0x12: keyName = "E"; break;
            case 0x13: keyName = "R"; break;
            case 0x14: keyName = "T"; break;
            case 0x15: keyName = "Y"; break;
            case 0x16: keyName = "U"; break;
            case 0x17: keyName = "I"; break;
            case 0x18: keyName = "O"; break;
            case 0x19: keyName = "P"; break;
            case 0x1A: keyName = "["; break;
            case 0x1B: keyName = "]"; break;
            case 0x1C: keyName = "Enter"; break;
            case 0x1D: keyName = "Ctrl"; break;
            case 0x1E: keyName = "A"; break;
            case 0x1F: keyName = "S"; break;
            case 0x20: keyName = "D"; break;
            case 0x21: keyName = "F"; break;
            case 0x22: keyName = "G"; break;
            case 0x23: keyName = "H"; break;
            case 0x24: keyName = "J"; break;
            case 0x25: keyName = "K"; break;
            case 0x26: keyName = "L"; break;
            case 0x27: keyName = ";"; break;
            case 0x28: keyName = "'"; break;
            case 0x29: keyName = "`"; break;
            case 0x2A: keyName = "Left Shift"; break;
            case 0x2B: keyName = "\\"; break;
            case 0x2C: keyName = "Z"; break;
            case 0x2D: keyName = "X"; break;
            case 0x2E: keyName = "C"; break;
            case 0x2F: keyName = "V"; break;
            case 0x30: keyName = "B"; break;
            case 0x31: keyName = "N"; break;
            case 0x32: keyName = "M"; break;
            case 0x33: keyName = ","; break;
            case 0x34: keyName = "."; break;
            case 0x35: keyName = "/"; break;
            case 0x36: keyName = "Right Shift"; break;
            case 0x37: keyName = "Num *"; break;
            case 0x38: keyName = "Alt"; break;
            case 0x39: keyName = "Space"; break;
            case 0x3A: keyName = "Caps Lock"; break;
            case 0x3B: keyName = "F1"; break;
            case 0x3C: keyName = "F2"; break;
            case 0x3D: keyName = "F3"; break;
            case 0x3E: keyName = "F4"; break;
            case 0x3F: keyName = "F5"; break;
            case 0x40: keyName = "F6"; break;
            case 0x41: keyName = "F7"; break;
            case 0x42: keyName = "F8"; break;
            case 0x43: keyName = "F9"; break;
            case 0x44: keyName = "F10"; break;
            case 0x45: keyName = "Pause"; break;
            case 0x46: keyName = "Scroll Lock"; break;
            case 0x47: keyName = "Num 7"; break;
            case 0x48: keyName = "Num 8"; break;
            case 0x49: keyName = "Num 9"; break;
            case 0x4A: keyName = "Num -"; break;
            case 0x4B: keyName = "Num 4"; break;
            case 0x4C: keyName = "Num 5"; break;
            case 0x4D: keyName = "Num 6"; break;
            case 0x4E: keyName = "Num +"; break;
            case 0x4F: keyName = "Num 1"; break;
            case 0x50: keyName = "Num 2"; break;
            case 0x51: keyName = "Num 3"; break;
            case 0x52: keyName = "Num 0"; break;
            case 0x53: keyName = "Num Del"; break;
            case 0x57: keyName = "F11"; break;
            case 0x58: keyName = "F12"; break;
            default: break;
        }
    }
    return keyName;
}

int GetKeyNameTextA(int32_t lParam, char* lpString, int nSize) {
    const uint32_t scanCode = ((uint32_t)lParam >> 16) & 0xFF;
    const uint32_t extended = ((uint32_t)lParam >> 24) & 0x1;
    const std::string keyName = KeyNameForLParam(lParam);

    LOG_INFO << "[User32] GetKeyNameTextA(scan=0x" << std::hex << scanCode << " ext=" << extended << std::dec << ") -> '" << keyName << "'" << std::endl;

    if (lpString) {
        uint8_t* ptr = guest::ptr((uintptr_t)lpString);
        if (ptr) {
            if (nSize <= 0) {
                ptr[0] = '\0';
                return 0;
            }
            strncpy((char*)ptr, keyName.c_str(), nSize - 1);
            ((char*)ptr)[nSize - 1] = '\0';
            return (int)strlen((const char*)ptr);
        }
    }
    return 0;
}

int GetKeyNameTextW(int32_t lParam, wchar_t* lpString, int nSize) {
    if (!lpString || nSize <= 0) return 0;
    const std::string keyName = KeyNameForLParam(lParam);
    // The names are ASCII; copy them as UTF-16, truncated like the A version.
    const int len = std::min((int)keyName.size(), nSize - 1);
    for (int i = 0; i < len; i++)
        guest::wr16((uintptr_t)lpString + i * 2, (uint16_t)(unsigned char)keyName[i]);
    guest::wr16((uintptr_t)lpString + len * 2, 0);
    return len;
}

static bool IsAsyncKeyDown(int nVirtKey) {
    bool down = false;
    {
        std::lock_guard<std::mutex> lock(s_keyStatesMutex);
        auto checkKey = [&](int vk) {
            auto it = s_keyStates.find(vk);
            return it != s_keyStates.end() && it->second;
        };
        down = checkKey(nVirtKey);
        if (!down && nVirtKey == 0x10) down = checkKey(0xA0) || checkKey(0xA1);
        else if (!down && nVirtKey == 0x11) down = checkKey(0xA2) || checkKey(0xA3);
        else if (!down && nVirtKey == 0x12) down = checkKey(0xA4) || checkKey(0xA5);
    }
    if (s_instance && s_instance->m_gameSettings.restrictFocusLoss) {
        return down;
    }
    if (!down && s_desktop) {
        uint32_t buttons = s_desktop->GetMouseButtonState();
        switch (nVirtKey) {
            case 0x01: down = (buttons & SDL_BUTTON_MASK(SDL_BUTTON_LEFT)) != 0; break;
            case 0x02: down = (buttons & SDL_BUTTON_MASK(SDL_BUTTON_RIGHT)) != 0; break;
            case 0x04: down = (buttons & SDL_BUTTON_MASK(SDL_BUTTON_MIDDLE)) != 0; break;
            case 0x05: down = (buttons & SDL_BUTTON_MASK(SDL_BUTTON_X1)) != 0; break;
            case 0x06: down = (buttons & SDL_BUTTON_MASK(SDL_BUTTON_X2)) != 0; break;
            default: break;
        }
    }
    if (!down && nVirtKey != 0x01 && nVirtKey != 0x02 && nVirtKey != 0x04 && nVirtKey != 0x05 && nVirtKey != 0x06) {
        down = IsVirtualKeyDownFromSDL(nVirtKey);
    }
    return down;
}

static bool HasPendingKeyMessageForThread(uint32_t tid, int vk) {
    auto matchesVk = [vk](uint32_t msgVk) {
        if ((int)msgVk == vk) return true;
        if (vk == 0x10 && (msgVk == 0xA0 || msgVk == 0xA1)) return true;
        if (vk == 0x11 && (msgVk == 0xA2 || msgVk == 0xA3)) return true;
        if (vk == 0x12 && (msgVk == 0xA4 || msgVk == 0xA5)) return true;
        return false;
    };
    std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
    for (const auto& msg : s_msgQueue) {
        if (msg.message != 0x0100 && msg.message != 0x0101 &&
            msg.message != 0x0104 && msg.message != 0x0105) {
            continue;
        }
        if (msg.threadId != 0 && msg.threadId != tid) continue;
        if (WindowMessageBelongsToOtherThread(msg.threadId, msg.hwnd, tid)) continue;
        if (matchesVk(msg.wParam)) return true;
    }
    return false;
}

int GetKeyboardState(uint8_t* lpKeyState) {
    if (!lpKeyState) return 0;
    if (GetInstance()) {
        PumpSDLEvents();
    }
    uint8_t* p = guest::ptr((uintptr_t)lpKeyState);
    if (!p) return 0;
    if (fl_menu_open()) { std::memset(p, 0, 256); return 1; }

    const uint32_t tid = GetCurrentThreadId();
    std::lock_guard<std::mutex> lock(s_threadKeyStatesMutex);
    auto it = s_threadKeyStates.find(tid);
    if (it != s_threadKeyStates.end()) {
        std::memcpy(p, it->second.keys, 256);
        if (!it->second.hasSetKeyboardState) {
            const uint32_t toggles = CurrentKeyToggles();
            if (toggles & 1) p[0x14] |= 0x01;
            if (toggles & 2) p[0x90] |= 0x01;
            if (toggles & 4) p[0x91] |= 0x01;
        }
    } else {
        std::memset(p, 0, 256);
        const uint32_t toggles = CurrentKeyToggles();
        if (toggles & 1) p[0x14] |= 0x01;
        if (toggles & 2) p[0x90] |= 0x01;
        if (toggles & 4) p[0x91] |= 0x01;
    }
    return 1;
}

int SetKeyboardState(const uint8_t* lpKeyState) {
    if (!lpKeyState) return 0;
    const uint8_t* p = guest::ptr((uintptr_t)lpKeyState);
    if (!p) return 0;
    const uint32_t tid = GetCurrentThreadId();
    std::lock_guard<std::mutex> lock(s_threadKeyStatesMutex);
    ThreadKeyState& st = EnsureThreadKeyStateLocked(tid);
    std::memcpy(st.keys, p, 256);
    st.hasSetKeyboardState = true;
    return 1;
}

uint32_t CurrentKeyToggles() {
    if (s_haveForwardedKeyToggles.load()) return s_forwardedKeyToggles.load();
    const SDL_Keymod mod = SDL_GetModState();
    return ((mod & SDL_KMOD_CAPS) ? 1u : 0u) | ((mod & SDL_KMOD_NUM) ? 2u : 0u);
}

void* GetKeyboardLayout(uint32_t idThread) {
    // Return US English layout handle
    return (void*)0x04090409;
}

int GetKeyboardLayoutList(int nBuff, uint32_t* lpList) {
    if (nBuff < 0) return 0;
    if (nBuff == 0 || !lpList) return 1;
    guest::wr32((uintptr_t)lpList, 0x04090409u);
    return 1;
}

void* ActivateKeyboardLayout(void* hkl, uint32_t Flags) {
    (void)hkl;
    (void)Flags;
    return (void*)0x04090409;
}

void* LoadKeyboardLayoutA(const char* pwszKLID, uint32_t Flags) {
    return (void*)0x04090409;
}

int GetKeyboardType(int nTypeFlag) {
    LOG_INFO << "[User32] GetKeyboardType(nTypeFlag=" << nTypeFlag << ")" << std::endl;
    switch (nTypeFlag) {
        case 0: // Keyboard type
            return 4; // IBM enhanced (101- or 102-key) keyboard
        case 1: // Keyboard subtype
            return 0; // Subtype (usually 0)
        case 2: // Number of function keys
            return 12; // 12 function keys
        default:
            return 0;
    }
}

int GetKeyboardLayoutNameA(char* pszName) {
    LOG_INFO << "[User32] GetKeyboardLayoutNameA" << std::endl;
    if (pszName) {
        uint8_t* ptr = guest::ptr((uintptr_t)pszName);
        if (ptr) {
            strncpy((char*)ptr, "00000409", 8); // US English layout
            ptr[8] = '\0';
            return 1; // TRUE
        }
    }
    return 0; // FALSE
}

int GetKeyboardLayoutNameW(wchar_t* pwszKLID) {
    if (!pwszKLID) {
        guest::set_last_error(998); // ERROR_NOACCESS
        return 0;
    }
    static const char kName[] = "00000409";
    for (int i = 0; i <= 8; ++i) {
        guest::wr16((uintptr_t)pwszKLID + i * 2, (uint16_t)(unsigned char)kName[i]);
    }
    return 1;
}

int16_t GetKeyState(int nVirtKey) {
    if (fl_menu_open()) return 0;
    if (nVirtKey < 0 || nVirtKey >= 256) return 0;
    if (GetInstance()) {
        PumpSDLEvents();
    }
    const uint32_t tid = GetCurrentThreadId();
    const bool pendingMsg = HasPendingKeyMessageForThread(tid, nVirtKey);

    std::lock_guard<std::mutex> lock(s_threadKeyStatesMutex);
    auto it = s_threadKeyStates.find(tid);
    if (it == s_threadKeyStates.end()) {
        // First query on a thread without a queue creates its queue and snapshots
        // the current async sequence so it does not retroactively catch prior presses.
        EnsureThreadKeyStateLocked(tid);
        int16_t toggled = 0;
        if (nVirtKey == 0x14 || nVirtKey == 0x90 || nVirtKey == 0x91) {
            const uint32_t bit = nVirtKey == 0x14 ? 1u : nVirtKey == 0x90 ? 2u : 4u;
            toggled = (CurrentKeyToggles() & bit) ? 1 : 0;
        }
        return toggled;
    }

    ThreadKeyState& st = it->second;
    const uint64_t curSeq = s_asyncKeySeq[nVirtKey].load(std::memory_order_acquire);
    if (st.seenSeq[nVirtKey] != curSeq && !pendingMsg) {
        if (IsAsyncKeyDown(nVirtKey)) st.keys[nVirtKey] |= 0x80;
        else st.keys[nVirtKey] &= ~0x80;
        st.seenSeq[nVirtKey] = curSeq;
    }

    const bool down = (st.keys[nVirtKey] & 0x80) != 0;
    int16_t toggled = (st.keys[nVirtKey] & 0x01) ? 1 : 0;
    if (!st.hasSetKeyboardState && (nVirtKey == 0x14 || nVirtKey == 0x90 || nVirtKey == 0x91)) {
        const uint32_t bit = nVirtKey == 0x14 ? 1u : nVirtKey == 0x90 ? 2u : 4u;
        toggled = (CurrentKeyToggles() & bit) ? 1 : 0;
    }
    return (int16_t)((down ? 0x8000 : 0) | toggled);
}

int ToUnicode(uint32_t wVirtKey, uint32_t wScanCode, const uint8_t* lpKeyState, wchar_t* pwszBuff, int cchBuff, uint32_t wFlags) {
    if (!lpKeyState || !pwszBuff || cchBuff <= 0) return 0;
    const uint8_t* state = guest::ptr((uintptr_t)lpKeyState);
    uint16_t* out = (uint16_t*)guest::ptr((uintptr_t)pwszBuff);
    if (!state || !out) return 0;
    uint16_t chars[2] = {};
    int result = (wScanCode & 0x8000) ? 0 : FlToAscii(wVirtKey, state, chars);
    out[0] = result > 0 ? chars[0] : 0;
    if (result > 0 && cchBuff > 1) out[1] = 0;
    return result;
}

int ToUnicodeEx(uint32_t wVirtKey, uint32_t wScanCode, const uint8_t* lpKeyState, wchar_t* pwszBuff, int cchBuff, uint32_t wFlags, void* dwhkl) {
    // The HLE currently exposes only the US layout.
    return ToUnicode(wVirtKey, wScanCode, lpKeyState, pwszBuff, cchBuff, wFlags);
}

int ToAscii(uint32_t uVirtKey, uint32_t uScanCode, const uint8_t* lpKeyState, uint16_t* lpChar, uint32_t uFlags) {
    // Converts a virtual-key code and key state to the corresponding ASCII character(s)
    // uVirtKey: virtual-key code
    // uScanCode: scan code (hardware-dependent)
    // lpKeyState: pointer to 256-byte array of key states
    // lpChar: pointer to buffer that receives one or two characters
    // uFlags: menu activation (0 for key press, or 1 if released)
    // Returns: number of characters generated (0, 1, or 2)
    
    if (!lpChar || !lpKeyState) {
        return 0;
    }
    
    const uint8_t* keyState = guest::ptr((uintptr_t)lpKeyState);
    if (!keyState) return 0;
    
    // Get pointer to output buffer in guest memory
    uint8_t* outPtr = guest::ptr((uintptr_t)lpChar);
    if (!outPtr) {
        return 0;
    }
    
    // Translate using the same US mapping as ToUnicode and TranslateMessage.
    uint16_t chars[2] = {0};
    int result = (uScanCode & 0x8000) ? 0 : FlToAscii(uVirtKey, keyState, chars);
    
    // Copy result to guest memory
    if (result > 0) {
        *(uint16_t*)outPtr = chars[0];
        if (result > 1) {
            // Write second character if present
            ((uint16_t*)outPtr)[1] = chars[1];
        }
        
        LOG_INFO << "[User32] ToAscii: vk=" << uVirtKey << " scan=" << uScanCode 
                  << " result=" << result << " (" << (char)chars[0];
        if (result > 1) LOG_INFO << (char)chars[1];
        LOG_INFO << ")" << std::endl;
    }
    
    return result;
}

void KeybdEvent(uint8_t bVk, uint8_t bScan, uint32_t dwFlags, uint32_t dwExtraInfo) {
    (void)dwExtraInfo;
    const bool pressed = (dwFlags & 0x0002) == 0; // KEYEVENTF_KEYUP
    SetKeyState(bVk, pressed);
    // Bump async seq even if the key was already in that state.
    s_asyncKeySeq[bVk].fetch_add(1, std::memory_order_release);
    if (bVk == 0xA0 || bVk == 0xA1) s_asyncKeySeq[0x10].fetch_add(1, std::memory_order_release);
    else if (bVk == 0xA2 || bVk == 0xA3) s_asyncKeySeq[0x11].fetch_add(1, std::memory_order_release);
    else if (bVk == 0xA4 || bVk == 0xA5) s_asyncKeySeq[0x12].fetch_add(1, std::memory_order_release);

    uint32_t targetHwnd = s_focusedWindow ? s_focusedWindow : s_activeWindow;
    if (s_desktop) {
        uint32_t resolved = s_desktop->ResolveKeyboardTarget(DDraw::CooperativeWindow(), targetHwnd);
        if (resolved != 0) targetHwnd = resolved;
    }
    if (targetHwnd != 0) {
        const bool altDown = IsAsyncKeyDown(0x12);  // VK_MENU
        const bool ctrlDown = IsAsyncKeyDown(0x11); // VK_CONTROL
        const bool isSys = (!ctrlDown && (altDown || (pressed && (bVk == 0x12 || bVk == 0xA4 || bVk == 0xA5)) || bVk == 0x79 /* VK_F10 */));
        uint32_t scan = bScan;
        uint32_t lParam = 1u | (scan << 16);
        if (dwFlags & 0x0001) lParam |= (1u << 24); // KEYEVENTF_EXTENDEDKEY
        if (altDown) lParam |= (1u << 29);          // KF_ALTDOWN
        if (!pressed) lParam |= (1u << 30) | (1u << 31);
        uint32_t msg = isSys ? (pressed ? 0x0104 : 0x0105) : (pressed ? 0x0100 : 0x0101);
        PushMessage(targetHwnd, msg, bVk, lParam);
    }
}

void MouseEvent(uint32_t dwFlags, uint32_t dx, uint32_t dy, uint32_t dwData, uint32_t dwExtraInfo) {
    (void)dwData; (void)dwExtraInfo;
    if (!s_desktop) return;
    int32_t nx = s_desktop->GetMouseX();
    int32_t ny = s_desktop->GetMouseY();
    if (dwFlags & 0x0001u /* MOUSEEVENTF_MOVE */) {
        if (dwFlags & 0x8000u /* MOUSEEVENTF_ABSOLUTE */) {
            const int sw = std::max(1, (int)GetSystemMetrics(0));
            const int sh = std::max(1, (int)GetSystemMetrics(1));
            nx = (int32_t)(((int64_t)(uint32_t)dx * sw) / 65535);
            ny = (int32_t)(((int64_t)(uint32_t)dy * sh) / 65535);
        } else {
            nx += (int32_t)dx;
            ny += (int32_t)dy;
        }
        ApplyCursorClip(nx, ny);
        s_desktop->SetMousePos(nx, ny);
    }
    uint32_t target = s_captureWindow ? s_captureWindow : (uint32_t)(uintptr_t)WindowFromPoint(nx, ny);
    if (!target) return;
    int32_t cx = nx, cy = ny;
    if (VirtualWindow* w = s_desktop->GetWindow(target)) {
        cx = nx - w->rect.x;
        cy = ny - w->rect.y;
    }
    const uint32_t lp = ((uint32_t)(uint16_t)cx) | ((uint32_t)(uint16_t)cy << 16);
    if (dwFlags & 0x0001u) PushMessage(target, 0x0200 /* WM_MOUSEMOVE */, 0, lp);
    if (dwFlags & 0x0002u) PushMessage(target, 0x0201 /* WM_LBUTTONDOWN */, 0x0001, lp);
    if (dwFlags & 0x0004u) PushMessage(target, 0x0202 /* WM_LBUTTONUP */, 0, lp);
    if (dwFlags & 0x0008u) PushMessage(target, 0x0204 /* WM_RBUTTONDOWN */, 0x0002, lp);
    if (dwFlags & 0x0010u) PushMessage(target, 0x0205 /* WM_RBUTTONUP */, 0, lp);
    if (dwFlags & 0x0020u) PushMessage(target, 0x0207 /* WM_MBUTTONDOWN */, 0x0010, lp);
    if (dwFlags & 0x0040u) PushMessage(target, 0x0208 /* WM_MBUTTONUP */, 0, lp);
}

char* CharUpperA(char* lpsz) {
    LOG_INFO << "[User32] CharUpperA ptr=0x" << std::hex << (uintptr_t)lpsz << std::dec << std::endl;

    if ((uintptr_t)lpsz < 0x10000) {
        char c = (char)(uintptr_t)lpsz;
        return (char*)(uintptr_t)(uint8_t)toupper((unsigned char)c);
    }

    uint8_t* ptr = guest::ptr((uintptr_t)lpsz);
    if (!ptr) return lpsz;
    for (size_t i = 0; ptr[i] != 0; ++i) {
        ptr[i] = (uint8_t)toupper(ptr[i]);
    }
    return lpsz;
}

wchar_t* CharUpperW(wchar_t* lpsz) {
    
    if ((uintptr_t)lpsz < 0x10000) {
        // Single character
        return (wchar_t*)(uintptr_t)towupper((wchar_t)(uintptr_t)lpsz);
    } else {
        // String in place
        std::wstring s = guest::read_wstring(lpsz);
        std::transform(s.begin(), s.end(), s.begin(), ::towupper);
        
        // Write back
        uint16_t* ptr = (uint16_t*)guest::ptr((uintptr_t)lpsz);
        if (ptr) {
            for(size_t i=0; i<s.length(); i++) ptr[i] = (uint16_t)s[i];
            ptr[s.length()] = 0;
        }
        return lpsz;
    }
}

char* CharLowerA(char* lpsz) {
    // LOG_INFO << "[User32] CharLowerA ptr=0x" << std::hex << (uintptr_t)lpsz << std::dec << std::endl;

    if ((uintptr_t)lpsz < 0x10000) {
        char c = (char)(uintptr_t)lpsz;
        return (char*)(uintptr_t)(uint8_t)tolower((unsigned char)c);
    }

    uint8_t* ptr = guest::ptr((uintptr_t)lpsz);
    if (!ptr) return lpsz;
    std::string s = (const char*)ptr;
    for (size_t i = 0; ptr[i] != 0; ++i) {
        ptr[i] = (uint8_t)tolower(ptr[i]);
    }
    LOG_INFO << "[User32] CharLowerA: '" << s << "' -> '" << (const char*)ptr << "'" << std::endl;
    return lpsz;
}

wchar_t* CharLowerW(wchar_t* lpsz) {
    LOG_INFO << "[User32] CharLowerW ptr=0x" << std::hex << (uintptr_t)lpsz << std::dec << std::endl;

    if ((uintptr_t)lpsz < 0x10000) {
        return (wchar_t*)(uintptr_t)towlower((wchar_t)(uintptr_t)lpsz);
    } else {
        uint16_t* ptr = (uint16_t*)guest::ptr((uintptr_t)lpsz);
        if (ptr) {
            for (size_t i = 0; ptr[i] != 0; ++i) {
                ptr[i] = (uint16_t)towlower((wchar_t)ptr[i]);
            }
        }
        return lpsz;
    }
}

uint32_t CharUpperBuffA(char* lpsz, uint32_t cchLength) {
    if (!lpsz || cchLength == 0) return 0;
    uint8_t* ptr = guest::ptr((uintptr_t)lpsz);
    if (!ptr) return 0;
    for (uint32_t i = 0; i < cchLength; ++i) {
        ptr[i] = (uint8_t)toupper(ptr[i]);
    }
    return cchLength;
}

uint32_t CharLowerBuffA(char* lpsz, uint32_t cchLength) {
    if (!lpsz || cchLength == 0) return 0;
    uint8_t* ptr = guest::ptr((uintptr_t)lpsz);
    if (!ptr) return 0;
    std::string s((const char*)ptr, std::min(cchLength, 128u));
    for (uint32_t i = 0; i < cchLength; ++i) {
        ptr[i] = (uint8_t)tolower(ptr[i]);
    }
    LOG_INFO << "[User32] CharLowerBuffA len=" << cchLength << ": '" << s << "'" << std::endl;
    return cchLength;
}

uint32_t CharUpperBuffW(wchar_t* lpsz, uint32_t cchLength) {
    if (!lpsz || cchLength == 0) return 0;
    uint16_t* ptr = (uint16_t*)guest::ptr((uintptr_t)lpsz);
    if (!ptr) return 0;
    for (uint32_t i = 0; i < cchLength; ++i) {
        ptr[i] = (uint16_t)towupper((wchar_t)ptr[i]);
    }
    return cchLength;
}

uint32_t CharLowerBuffW(wchar_t* lpsz, uint32_t cchLength) {
    if (!lpsz || cchLength == 0) return 0;
    uint16_t* ptr = (uint16_t*)guest::ptr((uintptr_t)lpsz);
    if (!ptr) return 0;
    for (uint32_t i = 0; i < cchLength; ++i) {
        ptr[i] = (uint16_t)towlower((wchar_t)ptr[i]);
    }
    return cchLength;
}

char* CharNextA(const char* lpsz) {
    if (!lpsz) return (char*)lpsz;
    // Just ptr + 1 for ASCII/ANSI.
    // Need to handle null terminator? 
    // If points to null, return ptr.
    uint8_t* ptr = guest::ptr((uintptr_t)lpsz);
    if (!ptr || *ptr == 0) return (char*)lpsz;
    return (char*)lpsz + 1;
}

wchar_t* CharNextW(const wchar_t* lpsz) {
    if (!lpsz) return (wchar_t*)lpsz;
    
    uint32_t guestAddr = (uint32_t)(uintptr_t)lpsz;
    const uint16_t* ptr = (const uint16_t*)guest::ptr(guestAddr);
    
    // If pointing to null or empty, return the same pointer
    if (!ptr || *ptr == 0) return (wchar_t*)lpsz;
    
    // Check for high surrogate (0xD800-0xDBFF)
    // In a surrogate pair, we need to skip 2 wchar_t (4 bytes total)
    if (*ptr >= 0xD800 && *ptr <= 0xDBFF) {
        // This is a high surrogate, check if there's a low surrogate following
        uint16_t next = ptr[1];
        if (next >= 0xDC00 && next <= 0xDFFF) {
            // Valid surrogate pair, skip both
            return (wchar_t*)(uintptr_t)(guestAddr + 4);
        }
    }
    
    // Regular character, just skip one wchar_t (2 bytes)
    return (wchar_t*)(uintptr_t)(guestAddr + 2);
}

int OemToCharA(const char* lpszSrc, char* lpszDst) {
    if (!lpszSrc || !lpszDst) return 0;
    return OemToCharBuffA(lpszSrc, lpszDst, (uint32_t)guest::read_string(lpszSrc).size() + 1);
}

int OemToCharBuffA(const char* lpszSrc, char* lpszDst, uint32_t cchDst) {
    return CharToOemBuffA(lpszSrc, lpszDst, cchDst);
}

int GetCursorPos(void* lpPoint) {
    if (lpPoint) {
        uint8_t* ptr = guest::ptr((uintptr_t)lpPoint);
        if (ptr) {
            int32_t* p = (int32_t*)ptr;
            if (s_forwardedCursorValid && s_desktop && s_desktop->IsRemote()) {
                p[0] = s_forwardedCursorX;
                p[1] = s_forwardedCursorY;
                return 1;
            }
            int hx = s_desktop ? s_desktop->GetMouseX() : 0;
            int hy = s_desktop ? s_desktop->GetMouseY() : 0;
            int gx = hx;
            int gy = hy;

            if (s_desktop) {
                // MapHostToGuest handles fullscreen DDraw scaling
                // (e.g. host 800x600 -> DDraw 640x480) and framebuffer scaling.
                s_desktop->MapHostToGuest(hx, hy, gx, gy);

                uint32_t targetHwnd = GetCaptureWindow();
                if (targetHwnd == 0) targetHwnd = GetFocusedWindow();
                if (targetHwnd == 0) targetHwnd = GetActiveWindowHandle();
                if (targetHwnd == 0) targetHwnd = DDraw::CooperativeWindow();

                if (targetHwnd != 0) {
                    VirtualWindow* win = s_desktop->GetWindow(targetHwnd);
                    if (win) {
                        const bool forcedGdiFullscreen =
                            win->parentHandle == 0 && win->fullscreen &&
                            !(win->ncCustom && win->hostFullscreenOverride) &&
                            DDraw::CooperativeWindow() == 0 &&
                            win->fbWidth <= 0 && win->fbHeight <= 0 &&
                            win->displayOverride.w > 0 && win->displayOverride.h > 0;

                        // GetCursorPos returns screen coordinates regardless of
                        // which child window has focus or mouse capture.

                        // Forced GDI fullscreen often recenters with SetCursorPos
                        // every frame. Preserve exact symmetry by calibrating the
                        // current mapping against the last guest-requested warp.
                        if (forcedGdiFullscreen && s_lastGuestWarpValid) {
                            int warpGx = s_lastGuestWarpHostX;
                            int warpGy = s_lastGuestWarpHostY;
                            s_desktop->MapHostToGuest(s_lastGuestWarpHostX, s_lastGuestWarpHostY, warpGx, warpGy);
                            gx += s_lastGuestWarpGuestX - warpGx;
                            gy += s_lastGuestWarpGuestY - warpGy;
                        }

                        // Host-only fullscreen keeps the guest's windowed client
                        // origin. GetCursorPos must return screen coordinates,
                        // consistent with ClientToScreen and ScreenToClient.
                        if (win->parentHandle == 0 && win->hostFullscreenOverride && !win->ncCustom) {
                            ClientPointToScreen(targetHwnd, gx, gy);
                        }

                        if (gx < 0) gx = 0;
                        if (gy < 0) gy = 0;
                    }
                }
            }

            static uint32_t s_lastGetCursorPosLogTick = 0;
            static int s_lastLoggedGx = -1;
            static int s_lastLoggedGy = -1;
            uint32_t now = SDL_GetTicks();
            if (gx != s_lastLoggedGx || gy != s_lastLoggedGy) {
                if (now - s_lastGetCursorPosLogTick >= 100) {
                    LOG_INFO << "[User32] GetCursorPos host=(" << hx << "," << hy
                             << ") guest=(" << gx << "," << gy << ")"
                             << " capture=0x" << std::hex << GetCaptureWindow()
                             << " focus=0x" << GetFocusedWindow()
                             << std::dec << std::endl;
                    s_lastGetCursorPosLogTick = now;
                    s_lastLoggedGx = gx;
                    s_lastLoggedGy = gy;
                }
            }

            p[0] = gx;
            p[1] = gy;
            return 1;
        }
    }
    return 0;
}

int ShowCursor(int bShow) {
    s_cursorDisplayCount += bShow ? 1 : -1;
    return s_cursorDisplayCount;
}

void* SetCursor(void* hCursor) {
    uint32_t prev = s_currentCursorHandle;
    s_currentCursorHandle = (uint32_t)(uintptr_t)hCursor;
    s_cursorClearedByGuest.store(hCursor == nullptr, std::memory_order_relaxed);
    LOG_INFO << "[User32] MySetCursor cursor=0x" << std::hex << (uintptr_t)hCursor
              << " old=0x" << prev << std::dec << std::endl;
    return (void*)(uintptr_t)prev;
}

int SetCursorPos(int X, int Y) {
    {
        // Recentring games call this every frame: log the first call and then
        // at most one summary a second.
        static uint32_t s_lastLogTick = 0, s_calls = 0;
        ++s_calls;
        const uint32_t now = SDL_GetTicks();
        if (!s_lastLogTick || now - s_lastLogTick >= 1000) {
            LOG_INFO << "[User32] SetCursorPos (" << X << "," << Y << ") calls=" << s_calls
                     << " capture=0x" << std::hex << GetCaptureWindow() << " focus=0x" << GetFocusedWindow()
                     << std::dec << std::endl;
            s_lastLogTick = now;
            s_calls = 0;
        }
    }
    if (IsHostInputSuppressed()) {
        return 1;
    }
    if (s_instance && s_instance->GetGameSettings().ignoreGuestSetCursorPos) {
        LOG_INFO << "[User32] SetCursorPos (" << X << "," << Y << ") ignored (game setting)" << std::endl;
        return 1;
    }
    if (s_desktop && s_desktop->IsRemote()) {
        // Child process: the parent owns the real pointer and forwards absolute
        // positions, so it has to move too or the next forwarded move undoes the
        // warp. Until it acknowledges, GetCursorPos reads back the warp target.
        int clipX = X, clipY = Y;
        if (s_hasCursorClip) {
            clipX = std::max(s_cursorClipLeft, std::min(clipX, std::max(s_cursorClipLeft, s_cursorClipRight - 1)));
            clipY = std::max(s_cursorClipTop, std::min(clipY, std::max(s_cursorClipTop, s_cursorClipBottom - 1)));
        }
        s_forwardedCursorX = clipX;
        s_forwardedCursorY = clipY;
        s_forwardedCursorValid = true;
        uint32_t top = GetCaptureWindow();
        if (top == 0) top = GetFocusedWindow();
        if (top == 0) top = GetActiveWindowHandle();
        if (top == 0) top = DDraw::CooperativeWindow();
        while (VirtualWindow* w = top ? s_desktop->GetWindow(top) : nullptr) {
            if (w->parentHandle == 0) break;
            top = w->parentHandle;
        }
        int originX = 0, originY = 0;
        if (top != 0 && ClientPointToScreen(top, originX, originY)) {
            s_desktop->RequestRemoteCursorWarp(top, clipX - originX, clipY - originY);
        }
    }

    if (s_desktop) {
        if (s_hasCursorClip) {
            // ClipCursor rectangle is guest-space. Do not run it through
            // ApplyCursorClip here because that helper expects host-space input.
            int maxX = s_cursorClipRight - 1;
            int maxY = s_cursorClipBottom - 1;
            if (maxX < s_cursorClipLeft) maxX = s_cursorClipLeft;
            if (maxY < s_cursorClipTop) maxY = s_cursorClipTop;
            X = std::max(s_cursorClipLeft, std::min(X, maxX));
            Y = std::max(s_cursorClipTop, std::min(Y, maxY));
        }
        
        // Map guest coordinates to host coordinates
        uint32_t targetHwnd = GetCaptureWindow();
        if (targetHwnd == 0) targetHwnd = GetFocusedWindow();
        if (targetHwnd == 0) targetHwnd = GetActiveWindowHandle();
        if (targetHwnd == 0) targetHwnd = DDraw::CooperativeWindow();
        int clientX = X, clientY = Y;
        if (VirtualWindow* win = targetHwnd ? s_desktop->GetWindow(targetHwnd) : nullptr;
            win && win->parentHandle == 0 && win->hostFullscreenOverride &&
            win->fbWidth <= 0 && win->fbHeight <= 0) {
            int originX = 0, originY = 0;
            if (ClientPointToScreen(targetHwnd, originX, originY)) {
                clientX -= originX;
                clientY -= originY;
            }
        }
        int hx = clientX, hy = clientY;
        s_desktop->MapGuestToHost(clientX, clientY, hx, hy);
        if (VirtualWindow* win = targetHwnd ? s_desktop->GetWindow(targetHwnd) : nullptr;
            win && win->fullscreen && win->parentHandle == 0) {
            // Scaled fullscreen: keep the pointer's offset inside its guest
            // pixel. Warping to the pixel's edge dropped the sub-pixel motion at
            // every recentre; at 2x a 1-pixel host move right read as 0 and left
            // as -1, so recentre-per-poll mice (Descent 3 menus) crawled and drifted.
            const int curHx = s_desktop->GetMouseX();
            const int curHy = s_desktop->GetMouseY();
            int curGx, curGy, edgeHx, edgeHy;
            s_desktop->MapHostToGuest(curHx, curHy, curGx, curGy);
            s_desktop->MapGuestToHost(curGx, curGy, edgeHx, edgeHy);
            const int candHx = hx + (curHx - edgeHx);
            const int candHy = hy + (curHy - edgeHy);
            int checkGx, checkGy;
            s_desktop->MapHostToGuest(candHx, candHy, checkGx, checkGy);
            if (checkGx == clientX && checkGy == clientY) {
                hx = candHx;
                hy = candHy;
            }
        }
        
        const int prevHx = s_desktop->GetMouseX();
        const int prevHy = s_desktop->GetMouseY();
        s_desktop->SetMousePos(hx, hy);
        // Synthesize WM_MOUSEMOVE when SetCursorPos moves the pointer: games that
        // track mouselook via WM_MOUSEMOVE and recenter with SetCursorPos (e.g.
        // Delta Force) otherwise keep reading the last non-center coordinates
        // after the user stops moving, causing continuous drift.
        if (targetHwnd != 0 && (hx != prevHx || hy != prevHy)) {
            if (VirtualWindow* win = s_desktop->GetWindow(targetHwnd); win && win->visible) {
                int moveClientX = X;
                int moveClientY = Y;
                int originX = 0, originY = 0;
                if (ClientPointToScreen(targetHwnd, originX, originY)) {
                    moveClientX -= originX;
                    moveClientY -= originY;
                }
                const uint32_t lParam =
                    (uint32_t)(((uint32_t)(int16_t)moveClientY << 16) |
                               ((uint32_t)(uint16_t)(int16_t)moveClientX));
                extern uint32_t BuildCurrentMouseKeyFlags();
                // Do not overwrite an unread hardware WM_MOUSEMOVE in the queue,
                // or SetCursorPos recentering drops in-flight mouselook deltas.
                PushMessage(targetHwnd, 0x0200, BuildCurrentMouseKeyFlags(), lParam, 0, false, true);
            }
        }
        // SetCapture is also used by GUI games with software cursors. Only a
        // clipped cursor or repeated warps to the same point indicate mouselook.
        // A single captured warp must keep SDL in absolute mode so subsequent
        // WM_MOUSEMOVE coordinates match the game's own cursor position.
        static int lastWarpX = 0, lastWarpY = 0;
        static uint32_t lastWarpTick = 0;
        const uint32_t warpTick = SDL_GetTicks();
        const bool repeatedCapturedWarp = s_captureWindow != 0 && lastWarpTick != 0 &&
            X == lastWarpX && Y == lastWarpY &&
            warpTick - lastWarpTick <= 250;
        lastWarpX = X;
        lastWarpY = Y;
        lastWarpTick = warpTick;
        if ((s_hasCursorClip || repeatedCapturedWarp) && !fl_sdl_relative_mouse()) {
            s_guestMouseLookRequested = true;
        } else {
            SyncHostCursorToDesktopPos(hx, hy);
        }
        s_lastGuestWarpValid = true;
        s_lastGuestWarpGuestX = X;
        s_lastGuestWarpGuestY = Y;
        s_lastGuestWarpHostX = hx;
        s_lastGuestWarpHostY = hy;
        
        LOG_INFO << "[User32] SetCursorPos virtual=(" << X << "," << Y
                 << ") hostWarp=(" << hx << "," << hy << ")" << std::endl;
        return 1;
    }
    return 0;
}

void* SetCapture(void* hWnd) {
    if (s_menuCaptureOwner && s_menuCaptureThread == GetCurrentThreadId()) return nullptr;
    uint32_t prev = s_captureWindow;
    s_captureWindow = (uint32_t)(uintptr_t)hWnd;
    LOG_INFO << "[User32] SetCapture hwnd=0x" << std::hex << s_captureWindow
             << " prev=0x" << prev << std::dec << std::endl;
    LogHostInputState("Before MySetCapture");
    if (s_captureWindow != 0) {
        s_focusedWindow = s_captureWindow;
        SyncHostAbsoluteMouseCapture(true);
    }
    LogHostInputState("After MySetCapture");
    if (s_captureWindow && prev != s_captureWindow)
        NotifyWinEvent(0x0008 /* EVENT_SYSTEM_CAPTURESTART */, (HWND)(uintptr_t)s_captureWindow, 0, 0);
    // The window losing the capture is told, with the new holder in lParam.
    if (prev && prev != s_captureWindow)
        SendMessageToWndProc(prev, 0x0215 /* WM_CAPTURECHANGED */, 0, s_captureWindow);
    return (void*)(uintptr_t)prev;
}

void* GetCapture() {
    return (void*)(uintptr_t)s_captureWindow;
}

int ReleaseCapture() {
    if (s_menuCaptureOwner && s_menuCaptureThread == GetCurrentThreadId()) return 0;
    LOG_INFO << "[User32] ReleaseCapture hwnd=0x" << std::hex << s_captureWindow << std::dec << std::endl;
    LogHostInputState("Before MyReleaseCapture");
    const uint32_t prev = s_captureWindow;
    s_captureWindow = 0;
    SyncHostAbsoluteMouseCapture(false);
    LogHostInputState("After MyReleaseCapture");
    // Cleared first, so a handler that calls ReleaseCapture again sends nothing.
    if (prev) {
        NotifyWinEvent(0x0009 /* EVENT_SYSTEM_CAPTUREEND */, (HWND)(uintptr_t)prev, 0, 0);
        SendMessageToWndProc(prev, 0x0215 /* WM_CAPTURECHANGED */, 0, 0);
    }
    return 1;
}

int ClipCursor(const void* lpRect) {
    LOG_INFO << "[User32] ClipCursor rect=" << (lpRect ? "SET" : "CLEAR") << std::endl;
    if (lpRect) {
        bool readGuestRect = false;
        {
            uintptr_t addr = (uintptr_t)lpRect;
            uint64_t memSize = guest::memsize();
            // Only treat pointer as guest memory when the numeric address
            // is inside guest address space. This avoids misclassifying
            // host stack pointers from internal emulator calls.
            if (addr <= (uintptr_t)(memSize - 16)) {
                readGuestRect = true;
            }
        }

        if (readGuestRect) {
            // RECT in guest memory: left, top, right, bottom.
            s_cursorClipLeft = (int)guest::rd32((uintptr_t)lpRect + 0);
            s_cursorClipTop = (int)guest::rd32((uintptr_t)lpRect + 4);
            s_cursorClipRight = (int)guest::rd32((uintptr_t)lpRect + 8);
            s_cursorClipBottom = (int)guest::rd32((uintptr_t)lpRect + 12);
        } else {
            // Host caller (internal emulator path) passed a native RECT-like struct.
            const int32_t* r = reinterpret_cast<const int32_t*>(lpRect);
            s_cursorClipLeft = r[0];
            s_cursorClipTop = r[1];
            s_cursorClipRight = r[2];
            s_cursorClipBottom = r[3];
        }
        LOG_INFO << "[User32] ClipCursor rect=(" << s_cursorClipLeft << "," << s_cursorClipTop
                 << ")-(" << s_cursorClipRight << "," << s_cursorClipBottom << ")" << std::endl;
        if (s_cursorClipRight <= s_cursorClipLeft || s_cursorClipBottom <= s_cursorClipTop) {
            s_hasCursorClip = false;
            return 1;
        }
        s_hasCursorClip = true;
        if (IsHostInputSuppressed()) {
            return 1;
        }
        if (s_desktop) {
            int hx = s_desktop->GetMouseX();
            int hy = s_desktop->GetMouseY();
            if (!fl_sdl_relative_mouse()) {
                float fx, fy;
                SDL_GetMouseState(&fx, &fy);
                hx = (int)fx; hy = (int)fy;
            }
            ApplyCursorClip(hx, hy);
            s_desktop->SetMousePos(hx, hy);
            SyncHostCursorToDesktopPos(hx, hy);
        }
    } else {
        s_hasCursorClip = false;
    }
    return 1;
}

int GetClipCursor(void* lpRect) {
    if (!lpRect) return 0;
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    if (s_hasCursorClip) {
        left = s_cursorClipLeft;
        top = s_cursorClipTop;
        right = s_cursorClipRight;
        bottom = s_cursorClipBottom;
    } else {
        left = GetSystemMetrics(76);  // SM_XVIRTUALSCREEN
        top = GetSystemMetrics(77);   // SM_YVIRTUALSCREEN
        right = left + GetSystemMetrics(78);  // SM_CXVIRTUALSCREEN
        bottom = top + GetSystemMetrics(79);  // SM_CYVIRTUALSCREEN
    }
    guest::wr32((uintptr_t)lpRect + 0, (uint32_t)left);
    guest::wr32((uintptr_t)lpRect + 4, (uint32_t)top);
    guest::wr32((uintptr_t)lpRect + 8, (uint32_t)right);
    guest::wr32((uintptr_t)lpRect + 12, (uint32_t)bottom);
    return 1;
}

static uint32_t WindowUnderPoint(int sx, int sy) {
    if (!s_desktop) return 0;
    uint32_t hwnd = (uint32_t)(uintptr_t)WindowFromPoint(sx, sy);
    return hwnd;
}

void CheckTrackMouseEventForThread(uint32_t tid) {
    if (tid == 0 || !s_desktop) return;
    int32_t sx = 0, sy = 0;
    {
        uint32_t pt[2] = {};
        if (s_desktop) {
            sx = s_desktop->GetMouseX();
            sy = s_desktop->GetMouseY();
        }
        (void)pt;
    }
    uint32_t curHwnd = WindowUnderPoint(sx, sy);
    const uint32_t now = GetGuestTickCount();

    uint32_t postLeaveHwnd = 0;
    uint32_t postHoverHwnd = 0;
    uint32_t hoverLParam = 0;
    {
        std::lock_guard<std::mutex> lock(s_trackMouseMutex);
        auto it = s_trackMouseStates.find(tid);
        if (it == s_trackMouseStates.end() || it->second.flags == 0 || it->second.hwnd == 0) return;
        TrackMouseState& tm = it->second;
        if (!IsWindow((void*)(uintptr_t)tm.hwnd)) {
            tm = TrackMouseState{};
            return;
        }
        if ((tm.flags & 0x0002u /* TME_LEAVE */) && curHwnd != tm.hwnd) {
            postLeaveHwnd = tm.hwnd;
            tm.flags &= ~0x0002u;
        }
        if ((tm.flags & 0x0001u /* TME_HOVER */) && curHwnd == tm.hwnd) {
            if (std::abs(sx - tm.hoverX) > 2 || std::abs(sy - tm.hoverY) > 2) {
                tm.hoverX = sx;
                tm.hoverY = sy;
                tm.startTick = now;
            } else if ((uint32_t)(now - tm.startTick) >= tm.hoverTime) {
                postHoverHwnd = tm.hwnd;
                tm.flags &= ~0x0001u;
                int cx = sx, cy = sy;
                if (VirtualWindow* w = s_desktop->GetWindow(tm.hwnd)) {
                    cx = sx - w->rect.x;
                    cy = sy - w->rect.y;
                }
                hoverLParam = ((uint32_t)(uint16_t)cx) | ((uint32_t)(uint16_t)cy << 16);
            }
        }
        if (tm.flags == 0) {
            tm.hwnd = 0;
            tm.hoverTime = 0;
        }
    }
    if (postLeaveHwnd) {
        PushMessage(postLeaveHwnd, 0x02A3 /* WM_MOUSELEAVE */, 0, 0, tid);
    }
    if (postHoverHwnd) {
        PushMessage(postHoverHwnd, 0x02A1 /* WM_MOUSEHOVER */, 0, hoverLParam, tid);
    }
}

int TrackMouseEvent(void* lpEventTrack) {
    if (!lpEventTrack) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    const uintptr_t addr = (uintptr_t)lpEventTrack;
    const uint32_t cbSize = guest::rd32(addr + 0);
    if (cbSize != 16) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    const uint32_t dwFlags = guest::rd32(addr + 4);
    const uint32_t hwndTrack = guest::rd32(addr + 8);
    uint32_t dwHoverTime = guest::rd32(addr + 12);
    const uint32_t tid = GetCurrentThreadId();

    if (dwFlags & 0x40000000u /* TME_QUERY */) {
        std::lock_guard<std::mutex> lock(s_trackMouseMutex);
        auto it = s_trackMouseStates.find(tid);
        if (it != s_trackMouseStates.end() && it->second.flags != 0) {
            guest::wr32(addr + 4, it->second.flags);
            guest::wr32(addr + 8, it->second.hwnd);
            guest::wr32(addr + 12, it->second.hoverTime);
        } else {
            guest::wr32(addr + 4, 0);
            guest::wr32(addr + 8, 0);
            guest::wr32(addr + 12, 0);
        }
        return 1;
    }

    if (!hwndTrack || !IsWindow((void*)(uintptr_t)hwndTrack)) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }

    if (dwFlags & 0x80000000u /* TME_CANCEL */) {
        std::lock_guard<std::mutex> lock(s_trackMouseMutex);
        auto it = s_trackMouseStates.find(tid);
        if (it != s_trackMouseStates.end() && it->second.hwnd == hwndTrack) {
            it->second.flags &= ~(dwFlags & ~0x80000000u);
            if (!(it->second.flags & 0x0001u)) it->second.hoverTime = 0;
            if (it->second.flags == 0) {
                it->second.hwnd = 0;
                it->second.hoverTime = 0;
            }
        }
        return 1;
    }

    const int32_t sx = s_desktop ? s_desktop->GetMouseX() : 0;
    const int32_t sy = s_desktop ? s_desktop->GetMouseY() : 0;
    const uint32_t underHwnd = WindowUnderPoint(sx, sy);
    if (underHwnd != hwndTrack) {
        if (dwFlags & 0x0002u /* TME_LEAVE */) {
            PushMessage(hwndTrack, 0x02A3 /* WM_MOUSELEAVE */, 0, 0, tid);
        }
        return 1;
    }

    if (dwHoverTime == 0 || dwHoverTime == 0xFFFFFFFFu) {
        dwHoverTime = 400;
    }

    std::lock_guard<std::mutex> lock(s_trackMouseMutex);
    TrackMouseState& tm = s_trackMouseStates[tid];
    tm.hwnd = hwndTrack;
    tm.flags = dwFlags & 0x0013u; // TME_HOVER | TME_LEAVE | TME_NONCLIENT
    tm.hoverTime = (tm.flags & 0x0001u) ? dwHoverTime : 0;
    tm.startTick = GetGuestTickCount();
    tm.hoverX = sx;
    tm.hoverY = sy;
    return 1;
}

int GetInputState() {
    uint32_t currentThreadId = GetCurrentThreadId();
    std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
    for (const auto& msg : s_msgQueue) {
        const bool input = (msg.message >= 0x0100 && msg.message <= 0x0109) ||
                           (msg.message >= 0x0200 && msg.message <= 0x020E) ||
                           (msg.message >= 0x00A0 && msg.message <= 0x00AD);
        if (input && (msg.threadId == 0 || msg.threadId == currentThreadId)) {
            return 1;
        }
    }
    return 0;
}

int ToAsciiEx(uint32_t uVirtKey, uint32_t uScanCode, const uint8_t* lpKeyState, uint16_t* lpChar, uint32_t uFlags, void* dwhkl) {
    // Same as ToAscii — ignore locale handle (dwhkl) for now
    return ToAscii(uVirtKey, uScanCode, lpKeyState, lpChar, uFlags);
}
} // namespace User32
