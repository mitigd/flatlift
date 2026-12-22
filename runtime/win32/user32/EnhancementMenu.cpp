#include "user32_internal.hpp"
#include "EnhancementMenu.h"
#include "../../menu/menu.h"
#include "../../presentation/VulkanPresenter.h"
#include <filesystem>
#include <fstream>

/* Optional, defined by a port: adds its own rows (tab 3, Game). See menu.h. */
extern "C" void fl_port_menu(void) __attribute__((weak));

extern VulkanPresenter g_vulkanPresenter;
namespace User32 {
extern SDL_Window *s_window;
namespace {
std::filesystem::path mediaConfig;
int shownDiscCount = -1;
uint32_t shownGeneration = 0;
int shownSwapStatus = 0;
void RefreshDiscs() {
    fl_menu_remove_rows("session.disc.");
    shownDiscCount = cd_image_count();
    shownGeneration = cd_generation();
    for (int i = 0; i < shownDiscCount; ++i) {
        char path[4096];
        bool inserted = cd_image_info(i, path, sizeof(path)) == 1;
        auto id = "session.disc." + std::to_string(i);
        auto label = "Disc " + std::to_string(i + 1) + " · " + std::filesystem::path(path).filename().string();
        fl_menu_add_action(id.c_str(), 3, label.c_str(),
            inserted ? "Currently inserted in drive D:." : "Insert this disc in drive D:. The game keeps running.",
            [](int, void *index) {
                cd_request_disc((int)(intptr_t)index);
                fl_menu_status("Switching disc…");
            }, (void *)(intptr_t)i);
        fl_menu_set_choices(id.c_str(), inserted ? "Inserted" : "Insert", 0);
    }
}
void AddDisc(const char *path, void *) {
    if (cd_add_image(path) < 0) { fl_menu_status("Could not read this disc. Choose a supported ISO or CUE/BIN image."); return; }
    RefreshDiscs();
    if (mediaConfig.empty()) { fl_menu_status("Disc added for this session; no configuration home is available."); return; }
    std::error_code ec;
    std::filesystem::create_directories(mediaConfig.parent_path(), ec);
    auto tmp = mediaConfig; tmp += ".tmp";
    std::ofstream out(tmp);
    for (int i = 0; i < cd_image_count(); ++i) {
        char source[4096]; cd_image_info(i, source, sizeof(source)); out << source << '\n';
    }
    out.close();
    if (out && !ec) std::filesystem::rename(tmp, mediaConfig, ec);
    fl_menu_status(ec || !out ? "Disc added for this session; could not save the list." : "Disc added. Select Insert to switch to it.");
}
}

void TickEnhancementMenu() {
    if (fl_menu_open()) fl_menu_set_choices("display.fullscreen", "Off|On",
        (SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN) != 0);
    int swap = cd_swap_status();
    if (shownDiscCount != cd_image_count() || shownGeneration != cd_generation()) RefreshDiscs();
    if (swap != shownSwapStatus) {
        shownSwapStatus = swap;
        if (swap == 1) fl_menu_status("Switching disc…");
        if (swap == 2) fl_menu_status("Disc inserted in drive D:");
        if (swap == -1) fl_menu_status("Could not insert disc; the previous disc is still inserted.");
    }
    fl_menu_tick();
}

void ResetEnhancementInput() {
    std::vector<int> held;
    {
        std::lock_guard<std::mutex> lock(s_keyStatesMutex);
        for (auto [key, down] : s_keyStates) if (down) held.push_back(key);
        s_keyEdgePressed.clear();
    }
    for (int key : held) SetKeyState(key, false);
    {
        std::lock_guard<std::mutex> lock(s_threadKeyStatesMutex);
        for (auto& [tid, state] : s_threadKeyStates) std::memset(state.keys, 0, sizeof(state.keys));
    }
    {
        std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
        std::erase_if(s_msgQueue, [](const GuestMsg& m) {
            return (m.message >= 0x100 && m.message <= 0x109) ||
                   (m.message >= 0x200 && m.message <= 0x20E) || m.message == 0xFF;
        });
    }
    {
        std::lock_guard<std::mutex> lock(s_dinputMutex);
        for (auto& [ptr, d] : s_dinputDevices) {
            d.eventBuffer.clear(); d.accumulatedDx = d.accumulatedDy = d.accumulatedDz = 0;
        }
    }
    if (s_desktop) s_desktop->ResetHostMouseInput();
    FlInputClearEvents();
    ClearRawInputEvents();
    s_guestMouseLookRequested.store(false);
    // Release messages keep message-driven games from retaining pre-menu movement.
    uint16_t mouseReleases = 0;
    for (int key : held) {
        if (key > 6) {
            auto scan = MapVirtualKeyA(key, 0);
            if (s_focusedWindow) PushMessage(s_focusedWindow, 0x101, key, 1u | (scan << 16) | 0xC0000000u);
            RawInputDeliverKeyboard(key, (uint16_t)scan, false, scan > 0xFF);
        } else {
            if (key == 1) mouseReleases |= 0x0002;
            if (key == 2) mouseReleases |= 0x0008;
            if (key == 4) mouseReleases |= 0x0020;
            if (key == 5) mouseReleases |= 0x0080;
            if (key == 6) mouseReleases |= 0x0200;
        }
    }
    if (mouseReleases) RawInputDeliverMouse(0, 0, mouseReleases, 0);
}

void InitializeEnhancementMenu(const char *exe) {
    fl_menu_init(s_window, exe, [](int open, void *) {
        SetHostInputSuppressed(open != 0);
        ResetEnhancementInput();
    }, nullptr);
    auto option = [](int value, void *id) {
        auto opt = static_cast<VulkanPresenter::MenuOption>((intptr_t)id);
        // Output scaling belongs to the presenter, independently of guest desktop layout.
        g_vulkanPresenter.SetMenuOption(opt, value);
    };
    using O = VulkanPresenter::MenuOption;
    auto choice = [&](const char *id, const char *label, const char *help, const char *values, int initial, O opt) {
        fl_menu_add_choice(id, 0, label, help, values, initial, nullptr, option, (void *)(intptr_t)opt);
    };
    choice("display.scale", "Scaling", "Keep proportions, use whole-pixel scaling, or fill the window.", "Aspect|Integer|Stretch", 0, O::Scale);
    choice("display.filter", "Texture filtering", "Sharp bilinear keeps pixel interiors crisp while smoothing fractional scaling.", "Nearest|Linear|Sharp bilinear", 0, O::Filter);
    fl_menu_add_range("display.zoom", 0, "Zoom", "Enlarge the game picture around the center; its edges are cropped.",
                      100, 100, 400, 5, "%", option, (void *)(intptr_t)O::Zoom);
    fl_menu_add_choice("display.barfill", 0, "Bar fill", "Fill the bars beside or above a picture that doesn't fill the window (a 4:3 game on a widescreen) with a blurred copy of the game. Off leaves them black.",
        "Off|On", ColorGrade::AmbientFill() ? 1 : 0, nullptr,
        [](int value, void *) { ColorGrade::SetAmbientFill(value != 0); }, nullptr);
    fl_menu_add_choice("display.fullscreen", 0, "Host fullscreen", "Fill the monitor. Alt + Enter remains available outside this menu.",
        "Off|On", (SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN) != 0, nullptr,
        [](int value, void *) { SDL_SetWindowFullscreen(s_window, value != 0); }, nullptr);
    choice("display.fsr", "FSR 1 upscaling", "Edge-adaptive upscaling with sharpening. Takes priority over texture filtering.", "Off|On", 0, O::Fsr);
    choice("display.fxaa", "FXAA", "Smooth jagged edges in the presented picture. May soften fine details.", "Off|On", 0, O::Fxaa);
    fl_menu_add_choice("display.buffering", 1, "Presentation", "VSync modes avoid tearing. Mailbox and Immediate depend on driver support.",
        "Double VSync|Triple VSync|Mailbox|Immediate", 1, nullptr, option, (void *)(intptr_t)O::Buffering);
    // Append choices: saved settings store their index, so existing entries stay put.
    // Include halves/thirds/quarters of common refresh rates (e.g. 144 / 2 = 72).
    fl_menu_add_choice("performance.limit", 1, "Frame limit", "Limit native presentation. Match a refresh-rate divisor, such as 72 FPS for 144 Hz or 48 FPS for 144/240 Hz. An existing game/port limit may impose a lower rate.",
        "Unlimited|30 FPS|60 FPS|90 FPS|120 FPS|144 FPS|240 FPS|24 FPS|36 FPS|40 FPS|48 FPS|50 FPS|72 FPS|75 FPS|80 FPS|100 FPS", 0, nullptr,
        [](int value, void *) {
            static const int limits[]{0, 30, 60, 90, 120, 144, 240, 24, 36, 40, 48, 50, 72, 75, 80, 100};
            g_vulkanPresenter.SetMenuOption(O::FrameRate, limits[value]);
        }, nullptr);
    auto grade = [](int value, void *id) {
        auto p = ColorGrade::GetParams();
        if ((intptr_t)id == 0) p.brightness = value / 100.0f;
        else p.gamma = value / 100.0f;
        ColorGrade::SetParams(p);
    };
    fl_menu_add_range("display.brightness", 0, "Brightness", "Adjust the game picture; the menu colors stay unchanged.", 0, -50, 50, 5, "%", grade, nullptr);
    fl_menu_add_range("display.gamma", 0, "Gamma", "Brighten or darken mid-tones in the game picture.", 100, 50, 250, 5, "%", grade, (void *)1);
    // A structured, per-installation list avoids FL_CD_IMAGES' delimiter limits.
    const char *base = std::getenv("XDG_CONFIG_HOME"), *home = std::getenv("HOME");
#ifdef _WIN32
    // Windows: %APPDATA%\flatlift, as the menu's settings file.
    if (!(base && *base)) if (const char *appdata = std::getenv("APPDATA"); appdata && *appdata) base = appdata;
#endif
    uint64_t hash = 14695981039346656037ull;
    std::error_code ec;
    auto identity = std::filesystem::weakly_canonical(exe ? exe : "game", ec).string();
    for (unsigned char ch : identity) { hash ^= ch; hash *= 1099511628211ull; }
    mediaConfig.clear();
    if ((base && *base) || home)
        mediaConfig = std::filesystem::path(base && *base ? base : std::string(home) + "/.config") /
            "flatlift" / "games" / (std::to_string(hash) + ".discs");
    if (!mediaConfig.empty() && !std::getenv("FL_CD_IMAGES")) {
        std::ifstream in(mediaConfig); std::string path;
        while (std::getline(in, path)) cd_add_image(path.c_str());
    }
    if (fl_port_menu) fl_port_menu();
    fl_menu_add_action("session.media.add", 3, "Add disc image", "Browse folders with keyboard, mouse, or controller. Supports ISO and CUE/BIN data discs.",
        [](int, void *) { fl_menu_pick_disc(AddDisc, nullptr); }, nullptr);
    fl_menu_add_action("session.media.next", 3, "Next disc", "Cycle the configured discs. Ctrl + Shift + D also works outside this menu.",
        [](int, void *) { cd_request_next_disc(); }, nullptr);
    shownDiscCount = -1; shownGeneration = 0; shownSwapStatus = 0;
    RefreshDiscs();
}
}
