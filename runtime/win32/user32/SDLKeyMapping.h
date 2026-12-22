#pragma once
#include <SDL3/SDL.h>
#include <map>

// Map SDL scancodes to Windows Virtual-Key codes
// Reference: https://docs.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes
namespace User32 {
inline int SDLKeyToVirtualKey(SDL_Keycode key) {
    static const std::map<SDL_Keycode, int> keyMap = {
        // Letters
        {SDLK_A, 0x41}, {SDLK_B, 0x42}, {SDLK_C, 0x43}, {SDLK_D, 0x44},
        {SDLK_E, 0x45}, {SDLK_F, 0x46}, {SDLK_G, 0x47}, {SDLK_H, 0x48},
        {SDLK_I, 0x49}, {SDLK_J, 0x4A}, {SDLK_K, 0x4B}, {SDLK_L, 0x4C},
        {SDLK_M, 0x4D}, {SDLK_N, 0x4E}, {SDLK_O, 0x4F}, {SDLK_P, 0x50},
        {SDLK_Q, 0x51}, {SDLK_R, 0x52}, {SDLK_S, 0x53}, {SDLK_T, 0x54},
        {SDLK_U, 0x55}, {SDLK_V, 0x56}, {SDLK_W, 0x57}, {SDLK_X, 0x58},
        {SDLK_Y, 0x59}, {SDLK_Z, 0x5A},
        
        // Numbers
        {SDLK_0, 0x30}, {SDLK_1, 0x31}, {SDLK_2, 0x32}, {SDLK_3, 0x33},
        {SDLK_4, 0x34}, {SDLK_5, 0x35}, {SDLK_6, 0x36}, {SDLK_7, 0x37},
        {SDLK_8, 0x38}, {SDLK_9, 0x39},
        
        // Function keys
        {SDLK_F1, 0x70}, {SDLK_F2, 0x71}, {SDLK_F3, 0x72}, {SDLK_F4, 0x73},
        {SDLK_F5, 0x74}, {SDLK_F6, 0x75}, {SDLK_F7, 0x76}, {SDLK_F8, 0x77},
        {SDLK_F9, 0x78}, {SDLK_F10, 0x79}, {SDLK_F11, 0x7A}, {SDLK_F12, 0x7B},
        
        // Special keys
        {SDLK_ESCAPE, 0x1B},     // VK_ESCAPE
        {SDLK_RETURN, 0x0D},     // VK_RETURN
        {SDLK_SPACE, 0x20},      // VK_SPACE
        {SDLK_TAB, 0x09},        // VK_TAB
        {SDLK_BACKSPACE, 0x08},  // VK_BACK
        {SDLK_INSERT, 0x2D},     // VK_INSERT
        {SDLK_DELETE, 0x2E},     // VK_DELETE
        {SDLK_HOME, 0x24},       // VK_HOME
        {SDLK_END, 0x23},        // VK_END
        {SDLK_PAGEUP, 0x21},     // VK_PRIOR
        {SDLK_PAGEDOWN, 0x22},   // VK_NEXT
        
        // Arrow keys
        {SDLK_LEFT, 0x25},       // VK_LEFT
        {SDLK_UP, 0x26},         // VK_UP
        {SDLK_RIGHT, 0x27},      // VK_RIGHT
        {SDLK_DOWN, 0x28},       // VK_DOWN
        
        // Punctuation (VK_OEM_*); their characters still come from SDL_EVENT_TEXT_INPUT
        {SDLK_SEMICOLON, 0xBA}, {SDLK_EQUALS, 0xBB}, {SDLK_COMMA, 0xBC},
        {SDLK_MINUS, 0xBD}, {SDLK_PERIOD, 0xBE}, {SDLK_SLASH, 0xBF},
        {SDLK_GRAVE, 0xC0}, {SDLK_LEFTBRACKET, 0xDB}, {SDLK_BACKSLASH, 0xDC},
        {SDLK_RIGHTBRACKET, 0xDD}, {SDLK_APOSTROPHE, 0xDE},
        {SDLK_CAPSLOCK, 0x14},   // VK_CAPITAL

        // Numeric keypad (many older games bind these)
        {SDLK_KP_0, 0x60}, {SDLK_KP_1, 0x61}, {SDLK_KP_2, 0x62}, {SDLK_KP_3, 0x63},
        {SDLK_KP_4, 0x64}, {SDLK_KP_5, 0x65}, {SDLK_KP_6, 0x66}, {SDLK_KP_7, 0x67},
        {SDLK_KP_8, 0x68}, {SDLK_KP_9, 0x69},
        {SDLK_KP_MULTIPLY, 0x6A}, {SDLK_KP_PLUS, 0x6B}, {SDLK_KP_MINUS, 0x6D},
        {SDLK_KP_PERIOD, 0x6E}, {SDLK_KP_DIVIDE, 0x6F},
        {SDLK_KP_ENTER, 0x0D},   // VK_RETURN (extended)
        {SDLK_NUMLOCKCLEAR, 0x90}, // VK_NUMLOCK

        // Modifiers
        {SDLK_LSHIFT, 0x10},     // VK_SHIFT
        {SDLK_RSHIFT, 0x10},     // VK_SHIFT
        {SDLK_LCTRL, 0x11},      // VK_CONTROL
        {SDLK_RCTRL, 0x11},      // VK_CONTROL
        {SDLK_LALT, 0x12},       // VK_MENU
        {SDLK_RALT, 0x12},       // VK_MENU
    };
    
    auto it = keyMap.find(key);
    if (it != keyMap.end()) {
        return it->second;
    }
    return 0; // Unknown key
}

// True for characters whose key has a VK mapping above that TranslateMessage
// (FlToAscii) turns into WM_CHAR. SDL_EVENT_TEXT_INPUT must not also post WM_CHAR for
// these, or the guest gets every letter twice (LR2 name entry: "MmIi...").
// FlToAscii covers the whole US layout, so that is every printable ASCII char.
inline bool IsCharPostedByTranslateMessage(unsigned char ch) {
    return ch >= 0x20 && ch <= 0x7E;
}
} // namespace User32
