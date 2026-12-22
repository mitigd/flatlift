// Description: Input handling: key state, SDL event pump, message push, DInput
#include "user32_internal.hpp"
#include "../../menu/menu.h"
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

// ============================================================

// Anonymous namespace: SDL scancode to DirectInput offset mapping
namespace User32 {
namespace {
static uint32_t MapSDLScancodeToDInputOffset(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_ESCAPE: return 0x01;
        case SDL_SCANCODE_1: return 0x02;
        case SDL_SCANCODE_2: return 0x03;
        case SDL_SCANCODE_3: return 0x04;
        case SDL_SCANCODE_4: return 0x05;
        case SDL_SCANCODE_5: return 0x06;
        case SDL_SCANCODE_6: return 0x07;
        case SDL_SCANCODE_7: return 0x08;
        case SDL_SCANCODE_8: return 0x09;
        case SDL_SCANCODE_9: return 0x0A;
        case SDL_SCANCODE_0: return 0x0B;
        case SDL_SCANCODE_MINUS: return 0x0C;
        case SDL_SCANCODE_EQUALS: return 0x0D;
        case SDL_SCANCODE_BACKSPACE: return 0x0E;
        case SDL_SCANCODE_TAB: return 0x0F;
        case SDL_SCANCODE_Q: return 0x10;
        case SDL_SCANCODE_W: return 0x11;
        case SDL_SCANCODE_E: return 0x12;
        case SDL_SCANCODE_R: return 0x13;
        case SDL_SCANCODE_T: return 0x14;
        case SDL_SCANCODE_Y: return 0x15;
        case SDL_SCANCODE_U: return 0x16;
        case SDL_SCANCODE_I: return 0x17;
        case SDL_SCANCODE_O: return 0x18;
        case SDL_SCANCODE_P: return 0x19;
        case SDL_SCANCODE_LEFTBRACKET: return 0x1A;
        case SDL_SCANCODE_RIGHTBRACKET: return 0x1B;
        case SDL_SCANCODE_RETURN: return 0x1C;
        case SDL_SCANCODE_LCTRL: return 0x1D;
        case SDL_SCANCODE_A: return 0x1E;
        case SDL_SCANCODE_S: return 0x1F;
        case SDL_SCANCODE_D: return 0x20;
        case SDL_SCANCODE_F: return 0x21;
        case SDL_SCANCODE_G: return 0x22;
        case SDL_SCANCODE_H: return 0x23;
        case SDL_SCANCODE_J: return 0x24;
        case SDL_SCANCODE_K: return 0x25;
        case SDL_SCANCODE_L: return 0x26;
        case SDL_SCANCODE_SEMICOLON: return 0x27;
        case SDL_SCANCODE_APOSTROPHE: return 0x28;
        case SDL_SCANCODE_GRAVE: return 0x29;
        case SDL_SCANCODE_LSHIFT: return 0x2A;
        case SDL_SCANCODE_BACKSLASH: return 0x2B;
        case SDL_SCANCODE_Z: return 0x2C;
        case SDL_SCANCODE_X: return 0x2D;
        case SDL_SCANCODE_C: return 0x2E;
        case SDL_SCANCODE_V: return 0x2F;
        case SDL_SCANCODE_B: return 0x30;
        case SDL_SCANCODE_N: return 0x31;
        case SDL_SCANCODE_M: return 0x32;
        case SDL_SCANCODE_COMMA: return 0x33;
        case SDL_SCANCODE_PERIOD: return 0x34;
        case SDL_SCANCODE_SLASH: return 0x35;
        case SDL_SCANCODE_RSHIFT: return 0x36;
        case SDL_SCANCODE_KP_MULTIPLY: return 0x37;
        case SDL_SCANCODE_LALT: return 0x38;
        case SDL_SCANCODE_SPACE: return 0x39;
        case SDL_SCANCODE_CAPSLOCK: return 0x3A;
        case SDL_SCANCODE_F1: return 0x3B;
        case SDL_SCANCODE_F2: return 0x3C;
        case SDL_SCANCODE_F3: return 0x3D;
        case SDL_SCANCODE_F4: return 0x3E;
        case SDL_SCANCODE_F5: return 0x3F;
        case SDL_SCANCODE_F6: return 0x40;
        case SDL_SCANCODE_F7: return 0x41;
        case SDL_SCANCODE_F8: return 0x42;
        case SDL_SCANCODE_F9: return 0x43;
        case SDL_SCANCODE_F10: return 0x44;
        case SDL_SCANCODE_NUMLOCKCLEAR: return 0x45;
        case SDL_SCANCODE_SCROLLLOCK: return 0x46;
        case SDL_SCANCODE_KP_7: return 0x47;
        case SDL_SCANCODE_KP_8: return 0x48;
        case SDL_SCANCODE_KP_9: return 0x49;
        case SDL_SCANCODE_KP_MINUS: return 0x4A;
        case SDL_SCANCODE_KP_4: return 0x4B;
        case SDL_SCANCODE_KP_5: return 0x4C;
        case SDL_SCANCODE_KP_6: return 0x4D;
        case SDL_SCANCODE_KP_PLUS: return 0x4E;
        case SDL_SCANCODE_KP_1: return 0x4F;
        case SDL_SCANCODE_KP_2: return 0x50;
        case SDL_SCANCODE_KP_3: return 0x51;
        case SDL_SCANCODE_KP_0: return 0x52;
        case SDL_SCANCODE_KP_PERIOD: return 0x53;
        case SDL_SCANCODE_F11: return 0x57;
        case SDL_SCANCODE_F12: return 0x58;
        case SDL_SCANCODE_UP: return 0xC8;
        case SDL_SCANCODE_LEFT: return 0xCB;
        case SDL_SCANCODE_RIGHT: return 0xCD;
        case SDL_SCANCODE_DOWN: return 0xD0;
        default: return 0;
    }
}

} // namespace

uint32_t SdlScancodeToDik(int sdlScancode) {
    return MapSDLScancodeToDInputOffset((SDL_Scancode)sdlScancode);
}

// Map Windows virtual-key code to DInput keyboard offset (scancode set 1).
// Used to remap DInput events alongside the vKey remap.
uint32_t VkToDInputOffset(int vk) {
    switch (vk) {
        case 0x1B: return 0x01; // Esc
        case 0x31: return 0x02; case 0x32: return 0x03; case 0x33: return 0x04;
        case 0x34: return 0x05; case 0x35: return 0x06; case 0x36: return 0x07;
        case 0x37: return 0x08; case 0x38: return 0x09; case 0x39: return 0x0A;
        case 0x30: return 0x0B;
        case 0xBD: return 0x0C; // -
        case 0xBB: return 0x0D; // =
        case 0x08: return 0x0E; // Bksp
        case 0x09: return 0x0F; // Tab
        case 0x51: return 0x10; // Q
        case 0x57: return 0x11; // W
        case 0x45: return 0x12; // E
        case 0x52: return 0x13; // R
        case 0x54: return 0x14; // T
        case 0x59: return 0x15; // Y
        case 0x55: return 0x16; // U
        case 0x49: return 0x17; // I
        case 0x4F: return 0x18; // O
        case 0x50: return 0x19; // P
        case 0xDB: return 0x1A; // [
        case 0xDD: return 0x1B; // ]
        case 0x0D: return 0x1C; // Enter
        case 0x11: return 0x1D; // Ctrl
        case 0x41: return 0x1E; case 0x53: return 0x1F; case 0x44: return 0x20;
        case 0x46: return 0x21; case 0x47: return 0x22; case 0x48: return 0x23;
        case 0x4A: return 0x24; case 0x4B: return 0x25; case 0x4C: return 0x26;
        case 0xBA: return 0x27; // ;
        case 0xDE: return 0x28; // '
        case 0xC0: return 0x29; // ` (VK_OEM_3)
        case 0x10: return 0x2A; // Shift (left, but DInput 0x36 for right)
        case 0xDC: return 0x2B; // \
        case 0x5A: return 0x2C; case 0x58: return 0x2D; case 0x43: return 0x2E;
        case 0x56: return 0x2F; case 0x42: return 0x30; case 0x4E: return 0x31;
        case 0x4D: return 0x32;
        case 0xBC: return 0x33; case 0xBE: return 0x34; case 0xBF: return 0x35;
        // Right shift is 0x36, but we only have one vKey (0x10) for both shifts
        case 0x12: return 0x38; // Alt
        case 0x20: return 0x39; // Space
        case 0x14: return 0x3A; // Caps
        case 0x70: return 0x3B; case 0x71: return 0x3C; case 0x72: return 0x3D;
        case 0x73: return 0x3E; case 0x74: return 0x3F; case 0x75: return 0x40;
        case 0x76: return 0x41; case 0x77: return 0x42; case 0x78: return 0x43;
        case 0x79: return 0x44; // F10
        case 0x7A: return 0x57; case 0x7B: return 0x58; // F11, F12
        case 0x26: return 0xC8; // Up
        case 0x25: return 0xCB; // Left
        case 0x27: return 0xCD; // Right
        case 0x28: return 0xD0; // Down
        case 0x2D: return 0xD2; // Insert
        case 0x2E: return 0xD3; // Delete
        case 0x24: return 0xC7; // Home
        case 0x23: return 0xCF; // End
        case 0x21: return 0xC9; // PgUp
        case 0x22: return 0xD1; // PgDn
        // Numeric keypad
        case 0x67: return 0x47; case 0x68: return 0x48; case 0x69: return 0x49; // 7 8 9
        case 0x6D: return 0x4A; // -
        case 0x64: return 0x4B; case 0x65: return 0x4C; case 0x66: return 0x4D; // 4 5 6
        case 0x6B: return 0x4E; // +
        case 0x61: return 0x4F; case 0x62: return 0x50; case 0x63: return 0x51; // 1 2 3
        case 0x60: return 0x52; // 0
        case 0x6E: return 0x53; // .
        case 0x6A: return 0x37; // *
        case 0x6F: return 0xB5; // /
        case 0x90: return 0x45; // NumLock
        default: return 0;
    }
}


void PushDInputEvent(bool isMouse, uint32_t ofs, uint32_t data) {
    std::lock_guard<std::mutex> lock(s_dinputMutex);
    // Apply the overlay mouse-sensitivity setting to mouse-axis deltas.
    // The virtual Win32 cursor (Desktop::mouseX/mouseY) is scaled in
    // Desktop::HandleEvent, but DirectInput deltas used to bypass it here
    // with raw SDL xrel/yrel, so the slider had no effect in DInput games.
    // Sub-pixel remainders are carried across pushes so sensitivity < 1.0
    // stays smooth instead of dropping small motions.
    if (isMouse && (ofs == 0x00 || ofs == 0x04)) {
        float sensitivity = (s_desktop != nullptr) ? s_desktop->GetMouseSensitivity() : 1.0f;
        if (sensitivity < 0.999f || sensitivity > 1.001f) {
            static float s_sensRemX = 0.0f;
            static float s_sensRemY = 0.0f;
            float& rem = (ofs == 0x00) ? s_sensRemX : s_sensRemY;
            const float scaled = (float)(int32_t)data * sensitivity + rem;
            const int32_t whole = (int32_t)scaled; // truncates toward zero
            rem = scaled - (float)whole;
            data = (uint32_t)whole;
        }
    }
    uint32_t now = GetGuestTickCount();
    if (isMouse) FlInputQueueMouseEvent(ofs, data);
    else FlInputQueueKeyEvent(ofs, data);
    LOG_INFO << "[DInput] PushDInputEvent: isMouse=" << isMouse << " ofs=0x" << std::hex << ofs
             << " data=0x" << data << " devices=" << s_dinputDevices.size() << std::dec << std::endl;
    for (auto& pair : s_dinputDevices) {
        auto& dev = pair.second;
        LOG_INFO << "[DInput] PushDInputEvent: dev key=0x" << std::hex << pair.first
                 << " isMouse=" << dev.isMouse << " isKeyboard=" << dev.isKeyboard
                 << " bufSize=" << dev.bufferSize << std::dec << std::endl;
        if ((isMouse && dev.isMouse) || (!isMouse && dev.isKeyboard)) {
            // Buffered data reports the offset from the app's data format, not
            // the DIMOFS_* constant, and objects outside the format are not
            // reported. Tribes packs B0 at 12 behind a 6-entry table; an
            // untranslated event hit its stale entry and moved the cursor.
            uint32_t evOfs = ofs;
            bool inFormat = true;
            if (isMouse && dev.isMouse && !dev.formatObjects.empty()) {
                inFormat = false;
                for (const auto& obj : dev.formatObjects) {
                    if (obj.devOfs == ofs) {
                        evOfs = obj.dwOfs;
                        inFormat = true;
                        break;
                    }
                }
            }
            // Accumulate mouse deltas per-device for GetDeviceState
            if (isMouse) {
                if (ofs == 0x00) { dev.accumulatedDx += (int32_t)data; dev.absX += (int32_t)data; } // DIMOFS_X
                if (ofs == 0x04) { dev.accumulatedDy += (int32_t)data; dev.absY += (int32_t)data; } // DIMOFS_Y
                if (ofs == 0x08) dev.accumulatedDz += (int32_t)data; // DIMOFS_Z (wheel)
            }
            if (dev.bufferSize > 0 && inFormat) {
                // Absolute-mode axes report the new position, not the motion.
                uint32_t evData = data;
                if (isMouse && dev.axisAbsolute) {
                    if (ofs == 0x00) evData = (uint32_t)dev.absX;
                    else if (ofs == 0x04) evData = (uint32_t)dev.absY;
                }
                DInputEvent ev = { evOfs, evData, now, dev.sequence++ };
                dev.eventBuffer.push_back(ev);
                while (dev.eventBuffer.size() > dev.bufferSize) {
                    dev.eventBuffer.pop_front();
                }
            }
            if (dev.eventHandle != 0) {
                nt_object_signal(dev.eventHandle);
            }
        }
    }
}

void PushDInputKeyboardEvent(int sdlScancode, bool pressed) {
    uint32_t diOfs = MapSDLScancodeToDInputOffset((SDL_Scancode)sdlScancode);
    if (diOfs != 0) {
        PushDInputEvent(false, diOfs, pressed ? 0x80u : 0u);
    }
}

void SetKeyState(int vKey, bool pressed) {
    bool wasPressed = false;
    {
        std::lock_guard<std::mutex> lock(s_keyStatesMutex);
        auto it = s_keyStates.find(vKey);
        if (it != s_keyStates.end()) wasPressed = it->second;
        s_keyStates[vKey] = pressed;
        if (!wasPressed && pressed) {
            s_keyEdgePressed[vKey] = true;
        } else if (wasPressed && !pressed) {
            s_keyEdgePressed[vKey] = false;
        }
        if (wasPressed != pressed && vKey >= 0 && vKey < 256) {
            s_asyncKeySeq[vKey].fetch_add(1, std::memory_order_release);
            if (vKey == 0xA0 || vKey == 0xA1) s_asyncKeySeq[0x10].fetch_add(1, std::memory_order_release);
            else if (vKey == 0xA2 || vKey == 0xA3) s_asyncKeySeq[0x11].fetch_add(1, std::memory_order_release);
            else if (vKey == 0xA4 || vKey == 0xA5) s_asyncKeySeq[0x12].fetch_add(1, std::memory_order_release);
        }
    }
    if (wasPressed != pressed) {
        static int logBudget = 0;
        if (logBudget < 80) {
            logBudget++;
            LOG_INFO << "[Input] KeyState vk=0x" << std::hex << vKey
                     << (pressed ? " DOWN" : " UP")
                     << " focus=0x" << s_focusedWindow << std::dec << std::endl;
        }
    }
}

extern "C" void cd_request_next_disc(void); // ntdll/cdrom/drive.cpp

bool PumpSDLEvents() {
    if (s_mainThreadId != 0 && (uint32_t)SDL_GetCurrentThreadID() != s_mainThreadId) {
        return true;
    }
    static bool s_inPumpEvents = false;
    if (s_inPumpEvents) return true;
    
    struct PumpGuard {
        bool* flag;
        PumpGuard(bool* f) : flag(f) { *flag = true; }
        ~PumpGuard() { *flag = false; }
    } guard(&s_inPumpEvents);

    auto resolveKeyboardTarget = [&]() -> uint32_t {
        if (s_desktop) {
            return s_desktop->ResolveKeyboardTarget(DDraw::CooperativeWindow(), s_focusedWindow);
        }
        return s_focusedWindow;
    };

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        // SDL2 converted pointer events to the renderer's logical (guest) space;
        // SDL3 leaves that to us. Relative counts stay physical, as DirectInput
        // and RAWMOUSE expect (SDL2's MOUSE_RELATIVE_SCALING=0).
        // The menu always hit-tests in host window coordinates.
        const SDL_Event menuEvent = event;
        if (s_desktop && s_desktop->GetRenderer()) GetHostCanvas().ConvertEvent(event);
        extern std::atomic<bool> s_externalVulkanActive;
        if (!s_externalVulkanActive && g_vulkanPresenter.IsInitialized() && fl_menu_event(&menuEvent)) continue;
        if (!s_externalVulkanActive && s_desktop && !fl_sdl_relative_mouse() &&
            (event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP)) {
            VulkanPresenter::ContentMapping mapping;
            int ww, wh; SDL_Window *win = SDL_GetWindowFromID(menuEvent.motion.windowID);
            if (win && g_vulkanPresenter.GetContentMapping(mapping)) {
                SDL_GetWindowSize(win, &ww, &wh);
                float x, y;
                const bool motion = event.type == SDL_EVENT_MOUSE_MOTION;
                if (mapping.WindowToCanvas(ww, wh, s_desktop->GetScreenWidth(), s_desktop->GetScreenHeight(),
                        motion ? menuEvent.motion.x : menuEvent.button.x,
                        motion ? menuEvent.motion.y : menuEvent.button.y, x, y)) {
                    if (motion) { event.motion.x = (int)std::lround(x); event.motion.y = (int)std::lround(y); }
                    else { event.button.x = (int)std::lround(x); event.button.y = (int)std::lround(y); }
                }
            }
        }
        if (event.type == SDL_EVENT_QUIT) {
            s_sdlQuitRequested = true;
            return false;
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            bool pressed = (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
            switch (event.button.button) {
                case SDL_BUTTON_LEFT: SetKeyState(0x01, pressed); break;   // VK_LBUTTON
                case SDL_BUTTON_RIGHT: SetKeyState(0x02, pressed); break;  // VK_RBUTTON
                case SDL_BUTTON_MIDDLE: SetKeyState(0x04, pressed); break; // VK_MBUTTON
                case SDL_BUTTON_X1: SetKeyState(0x05, pressed); break;     // VK_XBUTTON1
                case SDL_BUTTON_X2: SetKeyState(0x06, pressed); break;     // VK_XBUTTON2
                default: break;
            }

            uint32_t diOfs = 0;
            switch (event.button.button) {
                case SDL_BUTTON_LEFT: diOfs = 0x0C; break;   // DIMOFS_BUTTON0
                case SDL_BUTTON_RIGHT: diOfs = 0x0D; break;  // DIMOFS_BUTTON1
                case SDL_BUTTON_MIDDLE: diOfs = 0x0E; break; // DIMOFS_BUTTON2
                case SDL_BUTTON_X1: diOfs = 0x0F; break;     // DIMOFS_BUTTON3
                case SDL_BUTTON_X2: diOfs = 0x10; break;     // DIMOFS_BUTTON4
                default: break;
            }
            if (diOfs != 0) {
                PushDInputEvent(true, diOfs, pressed ? 0x80u : 0u);
            }
            uint16_t rawFlags = 0;
            switch (event.button.button) {
                case SDL_BUTTON_LEFT: rawFlags = pressed ? 0x0001 : 0x0002; break;
                case SDL_BUTTON_RIGHT: rawFlags = pressed ? 0x0004 : 0x0008; break;
                case SDL_BUTTON_MIDDLE: rawFlags = pressed ? 0x0010 : 0x0020; break;
                case SDL_BUTTON_X1: rawFlags = pressed ? 0x0040 : 0x0080; break;
                case SDL_BUTTON_X2: rawFlags = pressed ? 0x0100 : 0x0200; break;
                default: break;
            }
            if (rawFlags) RawInputDeliverMouse(0, 0, rawFlags, 0);
        } else if (event.type == SDL_EVENT_MOUSE_MOTION) {
            if (event.motion.xrel != 0) {
                PushDInputEvent(true, 0x00, (uint32_t)event.motion.xrel); // DIMOFS_X
            }
            if (event.motion.yrel != 0) {
                PushDInputEvent(true, 0x04, (uint32_t)event.motion.yrel); // DIMOFS_Y
            }
            if (event.motion.xrel != 0 || event.motion.yrel != 0)
                RawInputDeliverMouse(event.motion.xrel, event.motion.yrel);
        } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
            // integer_y accumulates fractional (touchpad) scrolling into whole notches, as SDL2's y did.
            if (event.wheel.integer_y != 0) {
                int32_t notches = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event.wheel.integer_y : event.wheel.integer_y;
                PushDInputEvent(true, 0x08, (uint32_t)(notches * 120)); // DIMOFS_Z, WHEEL_DELTA per notch
                RawInputDeliverMouse(0, 0, 0x0400, (uint16_t)(notches * 120));
            }
        } else if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
            if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_RETURN &&
                (SDL_GetModState() & SDL_KMOD_ALT)) {
                SDL_Window* win = SDL_GetKeyboardFocus();
                if (win && !event.key.repeat) {
                    uint32_t flags = SDL_GetWindowFlags(win);
                    const bool relative = fl_sdl_relative_mouse();
                    const bool grabbed = SDL_GetWindowMouseGrab(win);
                    const bool mode = !(flags & SDL_WINDOW_FULLSCREEN);  // borderless desktop fullscreen
                    if (relative) fl_sdl_set_relative_mouse(false);
                    const bool result = SDL_SetWindowFullscreen(win, mode);
                    if (!result) {
                        LOG_INFO << "[Input] Fullscreen switch failed: " << SDL_GetError() << std::endl;
                    }
                    // Recreate the backend's relative grab even if SDL retained
                    // its logical mode flag through the display transition.
                    if (!fl_sdl_set_relative_mouse(relative)) {
                        LOG_INFO << "[Input] Restoring relative mouse failed: " << SDL_GetError() << std::endl;
                    }
                    SDL_SetWindowMouseGrab(win, grabbed);
                    if (result) {
                        LOG_INFO << "[Input] Fullscreen=" << mode
                                 << " relative=" << (relative == true)
                                 << "->" << (fl_sdl_relative_mouse() == true)
                                 << " grab=" << (SDL_GetWindowMouseGrab(win) == true) << std::endl;
                    }
                }
                // Suppress Alt+Enter from reaching the guest (same as main loop).
                SetKeyState(0x12, false); // VK_MENU
                SetKeyState(0x0D, false); // VK_RETURN
            } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_D &&
                       (SDL_GetModState() & SDL_KMOD_CTRL) && (SDL_GetModState() & SDL_KMOD_SHIFT)) {
                // Next CD image into drive D:; a guest thread applies the swap.
                if (!event.key.repeat) cd_request_next_disc();
            } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_G &&
                       (SDL_GetModState() & SDL_KMOD_CTRL) && (SDL_GetModState() & SDL_KMOD_SHIFT)) {
                // Cycle relative, center returning, and absolute input.
                const bool wasRelative = fl_sdl_relative_mouse();
                const bool wasCenterReturning = s_desktop && s_desktop->IsCenterReturningMouse();
                const bool centerReturning = wasRelative && !wasCenterReturning;
                const bool rel = !wasRelative || centerReturning;
                if (s_desktop) s_desktop->SetCenterReturningMouse(centerReturning);
                fl_sdl_set_relative_mouse(rel ? true : false);
                if (rel) {
                    s_userReleasedMouse = false;
                    if (SDL_Window* win = SDL_GetKeyboardFocus()) SDL_SetWindowMouseGrab(win, true);
                }
                LOG_INFO << (centerReturning ? "Mouse: center returning mode" :
                            rel ? "Mouse: relative mode" : "Mouse: absolute mode") << std::endl;
            } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_G &&
                       (SDL_GetModState() & SDL_KMOD_CTRL)) {
                // Same toggle as the main loop, which re-applies the grab.
                s_userReleasedMouse = !s_userReleasedMouse;
                if (s_userReleasedMouse) {
                    fl_sdl_set_relative_mouse(false);
                    if (SDL_Window* win = SDL_GetKeyboardFocus()) SDL_SetWindowMouseGrab(win, false);
                    LOG_INFO << "Mouse released (Ctrl+G or click to grab)" << std::endl;
                } else {
                    LOG_INFO << "Mouse grabbed (Ctrl+G to release)" << std::endl;
                }
            } else {
                int vKey = SDLKeyToVirtualKey(event.key.key);
                if (vKey != 0) {
                    bool pressed = (event.type == SDL_EVENT_KEY_DOWN);
                    SetKeyState(vKey, pressed);
                    // Use remapped vKey for DInput offset too — if a physical key
                    // was remapped, DInput must report the *target* key as pressed.
                    uint32_t diOfs = VkToDInputOffset(vKey);
                    if (diOfs != 0) {
                        PushDInputEvent(false, diOfs, pressed ? 0x80u : 0u);
                    }
                    uint32_t targetHwnd = resolveKeyboardTarget();
                    if (targetHwnd != 0) {
                        if (s_activeWindow != targetHwnd) {
                            SetActiveWindow((void*)(uintptr_t)targetHwnd);
                        }
                        if (s_focusedWindow != targetHwnd) {
                            SetFocus((void*)(uintptr_t)targetHwnd);
                        }
                    uint32_t scan = MapVirtualKeyA(vKey, 0);
                    uint32_t lParam = 1 | (scan << 16);
                    bool isExtended = (vKey == 0x25 || vKey == 0x26 || vKey == 0x27 || vKey == 0x28 || // Arrow keys
                                       vKey == 0x2D || vKey == 0x2E || // Insert, Delete
                                       vKey == 0x24 || vKey == 0x23 || // Home, End
                                       vKey == 0x21 || vKey == 0x22 || // Page Up, Page Down
                                       vKey == 0xA3 || vKey == 0xA5);  // Right Ctrl, Right Alt
                    if (isExtended) {
                        lParam |= (1u << 24);
                    }
                    if (event.key.repeat && pressed) lParam |= (1u << 30);
                    if (!pressed) lParam |= (1u << 30) | (1u << 31);
                    PushMessage(targetHwnd, pressed ? 0x0100 : 0x0101, vKey, lParam);
                    if (!event.key.repeat || !pressed)
                        RawInputDeliverKeyboard((uint16_t)vKey, (uint16_t)scan, pressed, isExtended);
                    }
                }
            }
        } else if (event.type == SDL_EVENT_TEXT_INPUT) {
            uint32_t targetHwnd = resolveKeyboardTarget();
            if (targetHwnd != 0) {
                for (int i = 0; event.text.text[i] != '\0'; i++) {
                    uint8_t ch = (uint8_t)event.text.text[i];
                    if (ch >= 0x20 && ch <= 0x7E && !IsCharPostedByTranslateMessage(ch))
                        PushMessage(targetHwnd, 0x0102, ch, 0);
                }
            }
        }
        if (s_desktop) {
            s_dinputMotionPushed = event.type == SDL_EVENT_MOUSE_MOTION;
            s_desktop->HandleEvent(event);
            s_dinputMotionPushed = false;
        }
    }

    // Keep async key state in sync even if SDL coalesces/loses discrete KEYDOWN events.
    int keyCount = 0;
    const bool* kbd = SDL_GetKeyboardState(&keyCount);
    if (kbd && keyCount > 0) {
        auto isScDown = [&](SDL_Scancode sc) -> bool {
            return (int)sc >= 0 && (int)sc < keyCount && kbd[(int)sc] != 0;
        };
        auto updatePolledKey = [&](SDL_Scancode sc, int vk) {
            SetKeyState(vk, !fl_menu_key_blocked(sc) && isScDown(sc));
        };
        updatePolledKey(SDL_SCANCODE_UP, 0x26);
        updatePolledKey(SDL_SCANCODE_DOWN, 0x28);
        updatePolledKey(SDL_SCANCODE_LEFT, 0x25);
        updatePolledKey(SDL_SCANCODE_RIGHT, 0x27);
        updatePolledKey(SDL_SCANCODE_W, 0x57);
        updatePolledKey(SDL_SCANCODE_A, 0x41);
        updatePolledKey(SDL_SCANCODE_S, 0x53);
        updatePolledKey(SDL_SCANCODE_D, 0x44);
        updatePolledKey(SDL_SCANCODE_SPACE, 0x20);
        SetKeyState(0x11, (!fl_menu_key_blocked(SDL_SCANCODE_LCTRL) && isScDown(SDL_SCANCODE_LCTRL)) ||
                          (!fl_menu_key_blocked(SDL_SCANCODE_RCTRL) && isScDown(SDL_SCANCODE_RCTRL)));
        SetKeyState(0x10, (!fl_menu_key_blocked(SDL_SCANCODE_LSHIFT) && isScDown(SDL_SCANCODE_LSHIFT)) ||
                          (!fl_menu_key_blocked(SDL_SCANCODE_RSHIFT) && isScDown(SDL_SCANCODE_RSHIFT)));
        // Do NOT poll-update VK_MENU (Alt) or VK_RETURN (Enter) from physical key state.
        // These keys participate in the Alt+Enter fullscreen toggle which is handled by the
        // host; if we re-set them here, the game will detect Alt+Enter via GetAsyncKeyState
        // and call ChangeDisplaySettings, fighting with the SDL fullscreen toggle.
        // Discrete KEYDOWN/KEYUP events are sufficient for reliable forwarding.
        updatePolledKey(SDL_SCANCODE_ESCAPE, 0x1B);

        // Some mode switches stop delivering SDL_EVENT_KEY_DOWN/UP events reliably.
        // Keep host-side window cycling available via polled edge detection.
        static bool s_prevCtrl = false;
        static bool s_prevLeft = false;
        static bool s_prevRight = false;
        bool ctrlDown = isScDown(SDL_SCANCODE_LCTRL) || isScDown(SDL_SCANCODE_RCTRL);
        bool leftDown = isScDown(SDL_SCANCODE_LEFT);
        bool rightDown = isScDown(SDL_SCANCODE_RIGHT);

        if (s_desktop && ctrlDown && !fl_menu_open()) {
            if (rightDown && !s_prevRight) {
                s_desktop->CycleTopLevelWindow(1);
            } else if (leftDown && !s_prevLeft) {
                s_desktop->CycleTopLevelWindow(-1);
            }
        }

        s_prevCtrl = ctrlDown;
        s_prevLeft = leftDown;
        s_prevRight = rightDown;
    }

    return true;
}

void PurgeQueuedMessages(uint32_t hwnd, uint32_t message) {
    std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
    s_msgQueue.erase(
        std::remove_if(s_msgQueue.begin(), s_msgQueue.end(),
                       [&](const GuestMsg& m) {
                           return m.hwnd == hwnd && m.message == message;
                       }),
        s_msgQueue.end());
}

void PushMessage(uint32_t hwnd, uint32_t message, uint32_t wParam, uint32_t lParam, uint32_t targetThreadId, bool postedQuit, bool skipIfPending) {
    if (s_desktop && !s_desktop->IsRemote()) {
        if (s_desktop->ForwardMessageToClient(hwnd, message, wParam, lParam)) {
            return; // Successfully forwarded to client process
        }
    }

    if (message == 0x0005) {
        LOG_INFO << "[PushMessage] WM_SIZE posted for HWND " << hwnd << std::endl;
    }

    if (targetThreadId == 0 && hwnd != 0 && s_desktop) {
        if (VirtualWindow* win = s_desktop->GetWindow(hwnd)) {
            // Win9x-era games often create windows on one thread (typically main thread)
            // and process messages on a separate message-pump thread.  On real Win9x,
            // all threads in a process share the same message queue, so thread 2 can
            // receive messages for windows created by thread 0. Setting targetThreadId
            // from ownerThreadId breaks this — the message-pump thread never sees any
            // messages and the game hangs in Sleep(). Keep targetThreadId=0 so that
            // window messages are visible to all guest threads, matching Win9x behaviour.
            // targetThreadId = win->ownerThreadId;
        }
    }

    // Resolve the message's screen point before taking the queue lock.
    // MapHostToGuest takes the Desktop mutex, and Desktop::HandleEvent holds
    // that mutex while it calls PushMessage, so taking it under the queue
    // lock deadlocks the guest thread against the host thread (Civ2 ToT
    // main menu: InvalidateRect in WM_PAINT vs. a host mouse move).
    int32_t msgX = 0;
    int32_t msgY = 0;
    if (s_desktop) {
        msgX = s_desktop->GetMouseX();
        msgY = s_desktop->GetMouseY();
        s_desktop->MapHostToGuest(msgX, msgY, msgX, msgY);
    }

    // Coalesce high-frequency WM_MOUSEMOVE to keep the queue from starving
    // game logic/render loops. Search backwards for an existing WM_MOUSEMOVE
    // for the same hwnd anywhere in the queue and update it in place, so
    // mouse-moves don't accumulate even when other messages interleave.
    std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
    // WM_ACTIVATEAPP only fires on an activation change, so Windows never delivers
    // two identical ones back to back. SetCooperativeLevel + SetDisplayMode each
    // re-post it; Nancy Drew's OnActivateApp saves the running game state and a
    // repeat saves its own "resume" state instead, stalling the engine for good.
    if (message == 0x001C) { // WM_ACTIVATEAPP
        for (const auto& queued : s_msgQueue) {
            if (queued.hwnd == hwnd && queued.message == 0x001C && queued.wParam == wParam &&
                queued.threadId == targetThreadId)
                return;
        }
    }
    // WM_SIZE / WM_DISPLAYCHANGE describe the current state, so a pending one is
    // updated rather than queued twice. Startup posts WM_SIZE from both
    // SetCooperativeLevel calls and SetDisplayMode; King's Quest 8 rebuilds its
    // D3D device (~4s of texture setup) for each one it receives.
    if (message == 0x0005 || message == 0x007E) {
        for (auto& queued : s_msgQueue) {
            if (queued.hwnd == hwnd && queued.message == message && queued.threadId == targetThreadId) {
                queued.wParam = wParam;
                queued.lParam = lParam;
                return;
            }
        }
    }
    if (message == 0x0200) { // WM_MOUSEMOVE
        if (!s_msgQueue.empty()) {
            // Search backwards for any existing WM_MOUSEMOVE for this hwnd
            // (not just the tail — other messages may have been posted in between).
            for (auto it = s_msgQueue.rbegin(); it != s_msgQueue.rend(); ++it) {
                if (it->hwnd == hwnd && it->message == 0x0200 && it->threadId == targetThreadId &&
                    it->guestPosted == s_guestPostingMessage) {
                    if (skipIfPending) return;
                    int x = (int16_t)(lParam & 0xFFFF);
                    int y = (int16_t)((lParam >> 16) & 0xFFFF);
                    static uint32_t s_lastCoalesceLogTick = 0;
                    uint32_t now = SDL_GetTicks();
                    if (now - s_lastCoalesceLogTick >= 500) {
                        LOG_INFO << "[PushMessage] Coalescing WM_MOUSEMOVE hwnd=0x" << std::hex << hwnd
                                 << std::dec << " pos=(" << x << "," << y << ")"
                                 << " oldPt=(" << it->pt_x << "," << it->pt_y << ")"
                                 << " queue=" << s_msgQueue.size() << std::endl;
                        s_lastCoalesceLogTick = now;
                    }
                    it->wParam = wParam;
                    it->lParam = lParam;
                    it->dwTime = GetGuestTickCount();
                    it->pt_x = msgX;
                    it->pt_y = msgY;
                    return;
                }
            }
        }
        // If queue is already heavily backlogged, drop additional mouse-move
        // packets; newer movement will arrive shortly anyway.
        // CRITICAL: never drop when a mouse button is held (drag operations
        // depend on receiving WM_MOUSEMOVE between down and up).
        static const bool s_dropMouseMove = false; // disabled — was too aggressive, broke drag
        if (s_dropMouseMove && s_msgQueue.size() > 500) {
            bool mouseButtonHeld = (wParam & 0x7) != 0; // MK_LBUTTON|MK_RBUTTON|MK_MBUTTON
            if (!mouseButtonHeld) {
                static uint32_t s_lastDropLogTick = 0;
                uint32_t now = SDL_GetTicks();
                if (now - s_lastDropLogTick >= 250) {
                    int x = (int16_t)(lParam & 0xFFFF);
                    int y = (int16_t)((lParam >> 16) & 0xFFFF);
                    LOG_INFO << "[PushMessage] Dropping WM_MOUSEMOVE hwnd=0x" << std::hex << hwnd
                             << std::dec << " pos=(" << x << "," << y
                             << ") queue=" << s_msgQueue.size() << std::endl;
                    s_lastDropLogTick = now;
                }
                return;
            }
        }
    }

    uint32_t msgTime = GetGuestTickCount();
    s_msgQueue.push_back({hwnd, message, wParam, lParam, targetThreadId, msgTime, msgX, msgY, postedQuit, s_guestPostingMessage});
    s_msgQueueCond.notify_all();
    // DIAG: trace every custom message push
    if (message >= 0xC000 && message <= 0xC002) {
        LOG_INFO << "[PushMessage] DIAG pushed msg=0x" << std::hex << message << std::dec
                 << " hwnd=" << hwnd << " threadId=" << targetThreadId
                 << " queue=" << s_msgQueue.size() << std::endl;
    }
}
} // namespace User32
