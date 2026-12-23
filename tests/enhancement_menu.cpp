#include "menu/menu.h"
#include "menu/MenuFrame.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

static int changed = -1, captures = 0;
static int key(SDL_Scancode scan, Uint32 type = SDL_EVENT_KEY_DOWN, Uint16 mod = 0, bool repeat = false) {
    SDL_Event e{}; e.type = type; e.key.scancode = scan;
    e.key.key = SDL_GetKeyFromScancode(scan, SDL_KMOD_NONE, false); e.key.mod = mod; e.key.repeat = repeat;
    return fl_menu_event(&e);
}
static int button(SDL_JoystickID id, Uint8 b, bool down = true) {
    SDL_Event e{}; e.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
    e.gbutton.which = id; e.gbutton.button = b;
    return fl_menu_event(&e);
}
int main() {
    char config[] = "/tmp/flatlift-menu-XXXXXX";
    assert(mkdtemp(config)); setenv("XDG_CONFIG_HOME", config, 1);
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    assert(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD));
    auto window = SDL_CreateWindow("Flatlift menu check", 900, 650, SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
    assert(window);
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    SDL_JoystickID virtualId = SDL_AttachVirtualJoystick(&desc);
    assert(virtualId && SDL_IsGamepad(virtualId));
    auto joystick = SDL_OpenJoystick(virtualId);
    auto id = SDL_GetJoystickID(joystick);
    auto setup = [&] {
        fl_menu_init(window, "/test/Game.exe", [](int, void *) { ++captures; }, nullptr);
        fl_menu_add_choice("test.scale", 0, "Scaling", "Keep the picture's original proportions.",
            "Aspect|Integer|Stretch", 0, nullptr, [](int v, void *) { changed = v; }, nullptr);
        fl_menu_add_choice("test.locked", 0, "Locked setting", "Keep launch values authoritative.",
            "Off|On", 0, "Set at launch", [](int v, void *) { assert(v == 0); }, nullptr);
    };
    setup(); assert(changed == 0 && !fl_menu_open());
    assert(key(SDL_SCANCODE_GRAVE, SDL_EVENT_KEY_DOWN, SDL_KMOD_LSHIFT)); assert(fl_menu_open());
    key(SDL_SCANCODE_GRAVE, SDL_EVENT_KEY_DOWN, SDL_KMOD_LSHIFT, true); assert(fl_menu_open());
    key(SDL_SCANCODE_GRAVE, SDL_EVENT_KEY_UP);
    key(SDL_SCANCODE_RIGHT); assert(changed == 1);
    fl_menu_tick();
    auto shot = fl_menu_surface(); assert(shot && shot->w == 900 && shot->h == 650);
    SDL_SaveBMP(shot, "menu-preview.bmp"); SDL_DestroySurface(shot);
    auto first = FlMenu::Snapshot();
    fl_menu_tick(); assert(FlMenu::Snapshot()->serial == first->serial); // no idle repaint/upload
    key(SDL_SCANCODE_DOWN); key(SDL_SCANCODE_RIGHT); // locked row cannot change
    key(SDL_SCANCODE_ESCAPE); assert(!fl_menu_open() && !FlMenu::Snapshot());
    assert(fl_menu_key_blocked(SDL_SCANCODE_RIGHT));
    assert(key(SDL_SCANCODE_RIGHT, SDL_EVENT_KEY_UP)); assert(!fl_menu_key_blocked(SDL_SCANCODE_RIGHT));
    key(SDL_SCANCODE_ESCAPE, SDL_EVENT_KEY_UP);
    // Both chord orders; holding/releasing only one constituent cannot retrigger.
    button(id, SDL_GAMEPAD_BUTTON_BACK); button(id, SDL_GAMEPAD_BUTTON_START);
    assert(fl_menu_open());
    button(id, SDL_GAMEPAD_BUTTON_START, false); button(id, SDL_GAMEPAD_BUTTON_START);
    assert(fl_menu_open());
    button(id, SDL_GAMEPAD_BUTTON_START, false); button(id, SDL_GAMEPAD_BUTTON_BACK, false);
    assert(button(id, SDL_GAMEPAD_BUTTON_EAST)); assert(!fl_menu_open()); // closing event stays owned
    button(id, SDL_GAMEPAD_BUTTON_EAST, false);
    button(id, SDL_GAMEPAD_BUTTON_START); button(id, SDL_GAMEPAD_BUTTON_BACK);
    assert(fl_menu_open());
    button(id, SDL_GAMEPAD_BUTTON_START, false); button(id, SDL_GAMEPAD_BUTTON_BACK, false);
    fl_menu_tick();
    for (auto size : {SDL_Point{640,480}, SDL_Point{1280,720}, SDL_Point{480,320}}) {
        SDL_SetWindowSize(window, size.x, size.y); fl_menu_tick();
        auto f = FlMenu::Snapshot(); assert(f && f->width == size.x && f->height == size.y);
        if (size.x == 640) { auto s = fl_menu_surface(); SDL_SaveBMP(s, "menu-preview-640.bmp"); SDL_DestroySurface(s); }
    }
    // More rows than fit: a scrollbar that can be dragged.
    SDL_SetWindowSize(window, 900, 650);
    static int row = -1;
    for (intptr_t i = 0; i < 14; ++i) {
        std::string name = "Setting " + std::to_string(i + 1);
        fl_menu_add_choice(("session.row" + std::to_string(i)).c_str(), 3, name.c_str(), "One of many.", "Off|On", 0, nullptr,
                           [](int, void *index) { row = int((intptr_t)index); }, (void *)i);
    }
    for (int i = 0; i < 3; ++i) { key(SDL_SCANCODE_TAB); key(SDL_SCANCODE_TAB, SDL_EVENT_KEY_UP); }
    fl_menu_tick();
    auto mouse = [](Uint32 type, float x, float y) {
        SDL_Event e{}; e.type = type;
        if (type == SDL_EVENT_MOUSE_MOTION) { e.motion.x = x; e.motion.y = y; }
        else { e.button.button = SDL_BUTTON_LEFT; e.button.x = x; e.button.y = y; }
        fl_menu_event(&e); fl_menu_tick();
    };
    const SDL_Rect area{12 + 16, 12 + 136, 876 * 63 / 100, 300};
    auto top = [&] {  // clicks the first row in view
        mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, area.x + 40, area.y + 12); mouse(SDL_EVENT_MOUSE_BUTTON_UP, area.x + 40, area.y + 12);
        return row;
    };
    auto full = fl_menu_surface(); SDL_SaveBMP(full, "menu-preview-scroll.bmp");
    // The bar is the column of the accent color at the right of the list.
    int barX = -1, barY = -1;
    for (int x = area.x + area.w - 12; x < area.x + area.w && barX < 0; ++x)
        for (int y = area.y; y < area.y + 40; ++y) {
            Uint8 r, g, b, alpha; SDL_ReadSurfacePixel(full, x, y, &r, &g, &b, &alpha);
            if (r == 112 && g == 184 && b == 177) { barX = x + 2; barY = y + 5; break; }
        }
    SDL_DestroySurface(full);
    assert(barX > 0 && top() == 0);
    mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, barX, barY); mouse(SDL_EVENT_MOUSE_MOTION, barX, 640);
    full = fl_menu_surface(); SDL_SaveBMP(full, "menu-preview-scrolled.bmp"); SDL_DestroySurface(full);
    mouse(SDL_EVENT_MOUSE_BUTTON_UP, barX, 640);
    const int end = top(); assert(end > 0 && end < 14);
    mouse(SDL_EVENT_MOUSE_MOTION, barX, 0); assert(top() == end);         // let go: no longer dragged
    mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, barX, barY); mouse(SDL_EVENT_MOUSE_BUTTON_UP, barX, barY);
    assert(top() == 0);                                                    // a click beside the thumb
    fl_menu_shutdown(); setup(); assert(changed == 1); // per-game round trip
    fl_menu_shutdown();
    assert(captures >= 6);
    SDL_CloseJoystick(joystick); SDL_DetachVirtualJoystick(virtualId);
    SDL_DestroyWindow(window); SDL_Quit();
    std::filesystem::remove_all(config);
    puts("Menu: toggle, repeat, controller chords, release isolation, layout, scrollbar, persistence passed");
}
