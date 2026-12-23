#include "menu.h"
#include "MenuFrame.h"
#include "../sdl/relative_mouse.h"
#include <SDL3_ttf/SDL_ttf.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace FlMenuFont { extern const unsigned char data[]; extern const size_t size; }
extern "C" const char *const fl_game_name __attribute__((weak));

namespace {
struct Row {
    std::string id, label, help, suffix, locked;
    std::vector<std::string> choices;
    int tab = 0, value = 0, min = 0, max = 0, step = 1;
    FlMenuChange change = nullptr;
    void *userdata = nullptr;
    bool action = false;
};
struct Pad {
    SDL_Gamepad *handle = nullptr;
    std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> buttons{};
    bool chord = false;
    int x = 0, y = 0, direction = 0;
    uint64_t repeat = 0;
};
SDL_Window *window;
std::vector<Row> rows;
std::vector<Row> fileRows;
std::vector<std::filesystem::path> filePaths;
std::filesystem::path browsePath;
FlMenuFile fileChosen;
void *fileData;
bool browsing;
int fileSelection, fileScroll;
std::map<SDL_JoystickID, Pad> pads;
std::atomic<bool> opened{false};
std::array<std::atomic<bool>, SDL_SCANCODE_COUNT> blockedKeys{};
std::array<std::atomic<bool>, 8> blockedMouse{};
FlMenuCapture capture;
void *captureData;
bool relativeBefore, grabBefore, padInput, dirty, ttfOwned, controllersOwned, focusLost;
SDL_GamepadType padType = SDL_GAMEPAD_TYPE_STANDARD;
bool cursorBefore = true;
int tab, selection[5]{}, scroll[5]{}, pointerX, pointerY;
int canvasW, canvasH;
float uiScale;
SDL_Rect panel, list, closeRect, tabRects[5];
SDL_Rect bar, thumb;  // of the list's scrollbar; empty when every row fits
int barRows;          // rows shown at once
int barGrab = -1;     // where the thumb is held, or -1
std::vector<std::pair<SDL_Rect, int>> hits;
TTF_Font *font, *titleFont, *smallFont;
int fontPixels;
std::string caption, heading, status;
std::filesystem::path configPath;
std::map<std::string, int> saved;
std::mutex frameMutex;
std::shared_ptr<const FlMenu::Frame> frame;
uint64_t serial;
constexpr const char *tabs[] = {"Display", "Performance", "Input", "Game", "Help"};
// Background alpha is carried through the canvas to the presenter's blend pass.
// Keep text and accents opaque so they stay readable over the running game.
constexpr SDL_Color surface{24, 31, 43, 200}, raised{33, 43, 57, 215};
constexpr SDL_Color ink{185, 198, 208, 255}, muted{132, 151, 169, 255};
constexpr SDL_Color accent{112, 184, 177, 255}, selected{42, 65, 75, 220};
constexpr SDL_Color track{52, 66, 82, 255};

std::vector<Row>& activeRows() { return browsing ? fileRows : rows; }
int& currentSelection() { return browsing ? fileSelection : selection[tab]; }
int& currentScroll() { return browsing ? fileScroll : scroll[tab]; }
void readDirectory();

int px(int n) { return int(n * uiScale + 0.5f); }
bool inside(SDL_Rect r, int x, int y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}
std::vector<int> visibleRows() {
    std::vector<int> indices;
    auto& items = activeRows();
    for (size_t i = 0; i < items.size(); ++i) if (browsing || items[i].tab == tab) indices.push_back(int(i));
    return indices;
}
void publish(std::shared_ptr<const FlMenu::Frame> next) {
    std::lock_guard<std::mutex> lock(frameMutex);
    frame = std::move(next);
}
void save() {
    if (configPath.empty()) { status = "Changes kept for this session"; return; }
    std::error_code ec;
    std::filesystem::create_directories(configPath.parent_path(), ec);
    auto tmp = configPath;
    tmp += ".tmp";
    std::ofstream out(tmp);
    for (const auto& r : rows) if (r.locked.empty() && !r.id.starts_with("session.")) saved[r.id] = r.value;
    for (const auto& [id, value] : saved) out << id << '=' << value << '\n';
    out.close();
    if (!ec && out) std::filesystem::rename(tmp, configPath, ec);
    status = ec || !out ? "Could not save settings; changes work for this session"
                        : "Saved for this game";
}
void setOpen(bool on) {
    if (!window || on == opened.load()) return;
    if (on) {
        relativeBefore = fl_sdl_relative_mouse();
        grabBefore = SDL_GetWindowMouseGrab(window);
        cursorBefore = SDL_CursorVisible();
        focusLost = false;
        int count = 0;
        const bool* keys = SDL_GetKeyboardState(&count);
        for (int i = 0; i < count && i < SDL_SCANCODE_COUNT; ++i)
            if (keys[i]) blockedKeys[i] = true;
        Uint32 buttons = SDL_GetMouseState(nullptr, nullptr);
        for (int b = 1; b < 8; ++b) if (buttons & SDL_BUTTON_MASK(b)) blockedMouse[b] = true;
        opened.store(true, std::memory_order_release);
        fl_sdl_set_relative_mouse(false);
        SDL_SetWindowMouseGrab(window, false);
        padInput ? SDL_HideCursor() : SDL_ShowCursor();
    } else {
        opened.store(false, std::memory_order_release);
        barGrab = -1;
        publish(nullptr);
        cursorBefore ? SDL_ShowCursor() : SDL_HideCursor();
        if (!focusLost && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS)) {
            SDL_SetWindowMouseGrab(window, grabBefore ? true : false);
            if (relativeBefore) fl_sdl_set_relative_mouse(true);
        }
        SDL_GetRelativeMouseState(nullptr, nullptr);
    }
    if (capture) capture(on, captureData);
    dirty = true;
}
void change(int direction) {
    auto indices = visibleRows();
    if (indices.empty()) return;
    Row& r = activeRows()[indices[currentSelection()]];
    if (!r.locked.empty() || !r.change) return;
    int next = r.value + direction * r.step;
    if (!r.choices.empty()) {
        if (next > r.max) next = r.min;
        if (next < r.min) next = r.max;
    }
    r.value = std::clamp(next, r.min, r.max);
    auto callback = r.change;
    auto userdata = r.userdata;
    int value = r.value;
    // A callback may register new rows (for instance a refreshed disc list).
    bool wasBrowsing = browsing;
    bool transient = r.id.starts_with("session.");
    callback(value, userdata);
    if (!wasBrowsing && !transient) save();
    dirty = true;
}
void scrollTo(int y) {
    int total = int(visibleRows().size()), last = total - barRows, travel = bar.h - thumb.h;
    if (bar.h <= 0 || last <= 0 || travel <= 0) return;
    int top = std::clamp(y - barGrab - bar.y, 0, travel);
    currentScroll() = (top * last + travel / 2) / travel;
    // The selected row has to stay in view: it goes along.
    currentSelection() = std::clamp(currentSelection(), currentScroll(), currentScroll() + barRows - 1);
    dirty = true;
}
void navigate(int action) {
    // up, down, left, right, confirm, back, previous tab, next tab
    auto indices = visibleRows();
    if (action == 5) {
        if (browsing) { browsing = false; dirty = true; }
        else setOpen(false);
        return;
    }
    if (action == 6 || action == 7) {
        if (browsing) return;
        tab = (tab + (action == 7 ? 1 : 4)) % 5;
    } else if (!indices.empty()) {
        if (action < 2) currentSelection() = (currentSelection() + (action ? 1 : int(indices.size()) - 1)) % int(indices.size());
        else if (action <= 4) change(action == 2 ? -1 : 1);
    }
    dirty = true;
}
void openPad(SDL_JoystickID id) {
    if (!SDL_IsGamepad(id)) return;
    SDL_Gamepad *handle = SDL_OpenGamepad(id);
    if (!handle) return;
    if (pads.count(id)) SDL_CloseGamepad(handle);
    else pads[id].handle = handle;
}
void readDirectory() {
    fileRows.clear(); filePaths.clear(); fileSelection = fileScroll = 0;
    filePaths.push_back(browsePath.parent_path());
    std::vector<std::filesystem::path> directories, files;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(browsePath, ec);
         !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        if (it->is_directory(ec)) directories.push_back(it->path());
        else {
            auto ext = it->path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) { return std::tolower(ch); });
            if (ext == ".iso" || ext == ".cue") files.push_back(it->path());
        }
    }
    std::sort(directories.begin(), directories.end()); std::sort(files.begin(), files.end());
    filePaths.insert(filePaths.end(), directories.begin(), directories.end());
    filePaths.insert(filePaths.end(), files.begin(), files.end());
    for (size_t i = 0; i < filePaths.size(); ++i) {
        Row r; r.label = i == 0 ? "..  Parent folder" : filePaths[i].filename().string();
        bool directory = std::filesystem::is_directory(filePaths[i], ec);
        r.choices = {directory ? "Open folder" : "Add disc"};
        r.help = browsePath.string() + "\nSelect an ISO image or a CUE file with its BIN data.";
        r.userdata = (void *)(intptr_t)i;
        r.change = [](int, void *index) {
            auto path = filePaths[(intptr_t)index];
            std::error_code err;
            if (std::filesystem::is_directory(path, err)) { browsePath = path; readDirectory(); }
            else { browsing = false; if (fileChosen) { auto u8 = path.u8string(); fileChosen(reinterpret_cast<const char *>(u8.c_str()), fileData); } }
        };
        fileRows.push_back(std::move(r));
    }
    dirty = true;
}
void device(bool pad) {
    if (padInput == pad) return;
    padInput = pad;
    if (opened) pad ? SDL_HideCursor() : SDL_ShowCursor();
    dirty = true;
}
void rect(SDL_Surface *s, SDL_Rect r, SDL_Color color) {
    SDL_FillSurfaceRect(s, &r, SDL_MapSurfaceRGBA(s, color.r, color.g, color.b, color.a));
}
void text(SDL_Surface *s, const std::string& value, int x, int y, SDL_Color color,
          int maxWidth, TTF_Font *face = nullptr) {
    if (!face) face = font;
    if (!face || value.empty() || maxWidth <= 0) return;
    SDL_Surface *glyph = TTF_RenderText_Blended_Wrapped(face, value.c_str(), 0, color, maxWidth);
    if (!glyph) return;
    SDL_Rect at{x, y, glyph->w, glyph->h};
    SDL_BlitSurface(glyph, nullptr, s, &at);
    SDL_DestroySurface(glyph);
}
void fonts(int size) {
    if (size == fontPixels && font) return;
    if (font) TTF_CloseFont(font);
    if (titleFont) TTF_CloseFont(titleFont);
    if (smallFont) TTF_CloseFont(smallFont);
    font = titleFont = smallFont = nullptr;
    fontPixels = size;
    auto open = [](int pixels) {
        if (const char *custom = std::getenv("FL_MENU_FONT"); custom && *custom)
            if (auto face = TTF_OpenFont(custom, pixels)) return face;
        return TTF_OpenFontIO(SDL_IOFromConstMem(FlMenuFont::data, FlMenuFont::size), true, (float)pixels);
    };
    font = open(size); titleFont = open(int(size * 1.4f));
    smallFont = open(std::max(10, int(size * 0.85f)));
}
void render() {
    int w = 0, h = 0;
    SDL_GetWindowSize(window, &w, &h);
    // Window coordinates keep SDL logical-size conversion and high DPI out of hit testing.
    if (w < 160 || h < 160) { publish(nullptr); return; }
    canvasW = w; canvasH = h;
    uiScale = std::clamp(std::min(w / 900.0f, h / 650.0f), 0.7f, 2.0f);
    fonts(std::max(12, px(17)));
    auto s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (!s) return;
    rect(s, {0, 0, w, h}, {10, 15, 23, 70});
    int pw = std::min(w - px(24), px(1000)), ph = std::min(h - px(24), px(640));
    panel = {(w - pw) / 2, (h - ph) / 2, pw, ph};
    rect(s, {panel.x - 1, panel.y - 1, pw + 2, ph + 2}, {65, 84, 99, 255});
    rect(s, panel, surface);
    text(s, heading, panel.x + px(22), panel.y + px(17), ink, pw - px(80), titleFont);
    text(s, browsing ? "Add disc · " + browsePath.string() : caption, panel.x + px(22), panel.y + px(51), muted, pw - px(85), smallFont);
    closeRect = {panel.x + pw - px(48), panel.y + px(14), px(32), px(32)};
    rect(s, closeRect, raised);
    text(s, "×", closeRect.x + px(8), closeRect.y + px(2), ink, closeRect.w);
    for (int i = 0; i < 5; ++i) {
        SDL_Rect r{panel.x + px(16) + i * (pw - px(32)) / 5, panel.y + px(83), (pw - px(32)) / 5, px(38)};
        tabRects[i] = r;
        if (i == tab && !browsing) {
            rect(s, r, raised);
            rect(s, {r.x, r.y + r.h - px(2), r.w, px(2)}, accent);
        }
        text(s, tabs[i], r.x + px(8), r.y + px(8), i == tab ? accent : muted, r.w - px(10), smallFont);
    }
    bool wide = pw >= px(820);
    int helpHeight = wide ? 0 : px(94);
    list = {panel.x + px(16), panel.y + px(136), wide ? pw * 63 / 100 : pw - px(32),
            ph - px(228) - helpHeight};
    list.h = std::max(px(32), list.h);
    auto indices = visibleRows();
    int rowHeight = px(44), count = std::max(1, list.h / rowHeight);
    hits.clear();
    bar = thumb = {};
    if (!indices.empty()) {
        currentSelection() = std::clamp(currentSelection(), 0, int(indices.size()) - 1);
        currentScroll() = std::clamp(currentScroll(), std::max(0, currentSelection() - count + 1), currentSelection());
        bool scrolls = int(indices.size()) > count;
        int rowWidth = list.w - (scrolls ? px(18) : 0);
        SDL_SetSurfaceClipRect(s, &list);
        for (int i = currentScroll(); i < int(indices.size()) && i < currentScroll() + count; ++i) {
            const Row& r = activeRows()[indices[i]];
            SDL_Rect box{list.x, list.y + (i - currentScroll()) * rowHeight, rowWidth, rowHeight - px(3)};
            SDL_SetSurfaceClipRect(s, &box);
            if (i == currentSelection()) {
                rect(s, box, selected);
                rect(s, {box.x, box.y, px(3), box.h}, accent);
            }
            text(s, r.label, box.x + px(12), box.y + px(10), r.locked.empty() ? ink : muted, box.w * 58 / 100, smallFont);
            std::string value = r.choices.empty() ? std::to_string(r.value) + r.suffix : r.choices[r.value];
            if (r.locked.empty() && r.change) value = "‹ " + value + " ›";
            text(s, value, box.x + box.w * 60 / 100, box.y + px(10), r.locked.empty() ? accent : muted, box.w * 39 / 100, smallFont);
            hits.push_back({box, i});
        }
        SDL_SetSurfaceClipRect(s, nullptr);
        if (scrolls) {
            int total = int(indices.size()), height = std::min(count * rowHeight - px(3), list.h);
            barRows = count;
            bar = {list.x + list.w - px(10), list.y, px(10), height};
            thumb = {bar.x, 0, bar.w, std::max(px(24), height * count / total)};
            thumb.y = bar.y + currentScroll() * (height - thumb.h) / (total - count);
            rect(s, bar, track);
            rect(s, {thumb.x + px(2), thumb.y + px(2), thumb.w - px(4), thumb.h - px(4)}, accent);
        }
        const Row& r = activeRows()[indices[currentSelection()]];
        int hx = wide ? list.x + list.w + px(24) : list.x + px(6);
        int hy = wide ? list.y + px(10) : list.y + list.h + px(12);
        int hw = wide ? pw - (hx - panel.x) - px(20) : list.w - px(12);
        SDL_Rect helpClip{hx, hy, hw, panel.y + ph - px(90) - hy};
        SDL_SetSurfaceClipRect(s, &helpClip);
        text(s, r.label, hx, hy, accent, hw, smallFont);
        text(s, r.locked.empty() ? r.help : r.locked + "\n" + r.help, hx, hy + px(26), muted, hw, smallFont);
        SDL_SetSurfaceClipRect(s, nullptr);
    } else {
        std::string body = tab == 2 ? "Shift + ~  ·  Open / close\nSelect + Start  ·  Controller toggle\nThe menu owns input while open."
            : tab == 3 ? "No game-specific enhancements registered."
            : "Flatlift native Vulkan presentation\nThe game continues running while this menu is open.\n\nKeyboard: arrows adjust; Tab changes category.\nController: D-pad / left stick; shoulders change category.\nConfirm changes a value; Back closes the menu.";
        text(s, body, list.x + px(12), list.y + px(12), ink, list.w - px(24));
    }
    int foot = panel.y + ph - px(74);
    rect(s, {panel.x + px(16), foot - px(8), pw - px(32), 1}, raised);
    text(s, status.empty() ? "Changes apply immediately · Game continues running" : status,
         panel.x + px(22), foot, muted, pw - px(40), smallFont);
    const char *padHints = "Shoulders  Category     D-pad  Adjust     Confirm  Change     Back  Close";
    if (padType == SDL_GAMEPAD_TYPE_XBOX360 || padType == SDL_GAMEPAD_TYPE_XBOXONE)
        padHints = "LB / RB  Category     D-pad  Adjust     A  Change     B  Close";
    if (padType == SDL_GAMEPAD_TYPE_PS3 || padType == SDL_GAMEPAD_TYPE_PS4 || padType == SDL_GAMEPAD_TYPE_PS5)
        padHints = "L1 / R1  Category     D-pad  Adjust     ×  Change     ○  Close";
    if (padType == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO)
        padHints = "L / R  Category     D-pad  Adjust     B  Change     A  Close";
    text(s, padInput ? padHints : "Tab  Category     ↑ ↓  Select     ← →  Adjust     Esc  Close",
         panel.x + px(22), foot + px(29), accent, pw - px(40), smallFont);
    auto next = std::make_shared<FlMenu::Frame>();
    next->width = w; next->height = h; next->serial = ++serial;
    next->pixels.resize(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        std::copy_n(static_cast<uint8_t *>(s->pixels) + size_t(y) * s->pitch, size_t(w) * 4, next->pixels.data() + size_t(y) * w * 4);
    SDL_DestroySurface(s);
    publish(next);
    dirty = false;
}
} // namespace

namespace FlMenu {
std::shared_ptr<const Frame> Snapshot() {
    std::lock_guard<std::mutex> lock(frameMutex);
    return frame;
}
}

extern "C" void fl_menu_init(SDL_Window *win, const char *game, FlMenuCapture fn, void *userdata) {
    fl_menu_shutdown();
    window = win; capture = fn; captureData = userdata;
    caption = game ? std::filesystem::path(game).filename().string() : "Game";
    const char *name = &fl_game_name ? fl_game_name : nullptr;
    heading = name && *name ? name : std::filesystem::path(caption).stem().string();
    if (heading.empty()) heading = "Game";
    heading += " Enhancements";
    tab = 0; padInput = false; status.clear();
    std::fill_n(selection, 5, 0); std::fill_n(scroll, 5, 0);
    for (auto& key : blockedKeys) key = false;
    for (auto& button : blockedMouse) button = false;
    if (!TTF_WasInit()) ttfOwned = TTF_Init();
    controllersOwned = !SDL_WasInit(SDL_INIT_GAMEPAD) && SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    int padCount = 0;
    if (SDL_JoystickID *ids = SDL_GetGamepads(&padCount)) {
        for (int i = 0; i < padCount; ++i) openPad(ids[i]);
        SDL_free(ids);
    }
    const char *base = std::getenv("XDG_CONFIG_HOME");
    std::filesystem::path config;
    if (base && *base) config = base;
#ifdef _WIN32
    else if (const char *appdata = std::getenv("APPDATA"); appdata && *appdata) config = appdata;
#endif
    else if (const char *home = std::getenv("HOME")) config = std::filesystem::path(home) / ".config";
    if (!config.empty()) {
        // Stable path identity, no std::hash (which need not be stable across builds).
        uint64_t id = 14695981039346656037ull;
        std::error_code ec;
        auto path = std::filesystem::weakly_canonical(game ? game : "game", ec).string();
        for (unsigned char ch : path) { id ^= ch; id *= 1099511628211ull; }
        configPath = config / "flatlift" / "games" / (std::to_string(id) + ".ini");
        std::ifstream in(configPath);
        std::string line;
        while (std::getline(in, line)) {
            auto sep = line.find('=');
            if (sep == std::string::npos) continue;
            try { size_t end; int value = std::stoi(line.substr(sep + 1), &end);
                if (end == line.size() - sep - 1) saved[line.substr(0, sep)] = value;
            } catch (...) { /* Invalid preferences never prevent startup. */ }
        }
    }
}
extern "C" void fl_menu_shutdown() {
    if (opened) setOpen(false);
    for (auto& [id, pad] : pads) SDL_CloseGamepad(pad.handle);
    if (controllersOwned) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    controllersOwned = false;
    pads.clear(); rows.clear(); fileRows.clear(); filePaths.clear(); saved.clear(); configPath.clear(); browsing = false;
    if (font) TTF_CloseFont(font);
    if (titleFont) TTF_CloseFont(titleFont);
    if (smallFont) TTF_CloseFont(smallFont);
    font = titleFont = smallFont = nullptr; fontPixels = 0;
    if (ttfOwned) TTF_Quit();
    ttfOwned = false; window = nullptr; capture = nullptr;
    publish(nullptr);
}
static void add(Row r) {
    auto it = saved.find(r.id);
    if (r.locked.empty() && it != saved.end() && it->second >= r.min && it->second <= r.max)
        r.value = it->second;
    if (r.change && !r.action) r.change(r.value, r.userdata);
    rows.push_back(std::move(r)); dirty = true;
}
extern "C" void fl_menu_add_choice(const char *id, int category, const char *label, const char *help,
                                    const char *options, int initial, const char *locked, FlMenuChange fn, void *data) {
    Row r; r.id = id; r.tab = std::clamp(category, 0, 4); r.label = label; r.help = help;
    r.locked = locked ? locked : ""; r.change = fn; r.userdata = data;
    std::istringstream split(options); std::string item;
    while (std::getline(split, item, '|')) r.choices.push_back(item);
    if (r.choices.empty()) return;
    r.max = int(r.choices.size()) - 1; r.value = std::clamp(initial, 0, r.max);
    add(std::move(r));
}
extern "C" void fl_menu_add_range(const char *id, int category, const char *label, const char *help,
                                   int initial, int min, int max, int step, const char *suffix, FlMenuChange fn, void *data) {
    Row r; r.id = id; r.tab = std::clamp(category, 0, 4); r.label = label; r.help = help;
    r.min = min; r.max = max; r.step = step; r.value = std::clamp(initial, min, max);
    r.suffix = suffix; r.change = fn; r.userdata = data;
    add(std::move(r));
}
extern "C" int fl_menu_open() { return opened.load(std::memory_order_acquire); }
extern "C" void fl_menu_add_action(const char *id, int category, const char *label, const char *help, FlMenuChange fn, void *data) {
    Row r; r.id = id; r.tab = category; r.label = label; r.help = help;
    r.choices = {"Select"}; r.change = fn; r.userdata = data; r.action = true;
    add(std::move(r));
}
extern "C" void fl_menu_set_choices(const char *id, const char *choices, int value) {
    for (auto& r : rows) if (r.id == id) {
        std::vector<std::string> next;
        std::istringstream split(choices); std::string item;
        while (std::getline(split, item, '|')) next.push_back(item);
        if (next.empty()) next.push_back("None");
        value = std::clamp(value, 0, int(next.size()) - 1);
        if (r.choices == next && r.value == value) return;
        r.choices = std::move(next);
        r.max = int(r.choices.size()) - 1; r.value = std::clamp(value, 0, r.max);
        dirty = true; return;
    }
}
extern "C" void fl_menu_remove_rows(const char *prefix) {
    std::erase_if(rows, [prefix](const Row& r) { return r.id.starts_with(prefix); });
    dirty = true;
}
extern "C" void fl_menu_status(const char *message) {
    if (status != message) { status = message; dirty = true; }
}
extern "C" void fl_menu_pick_disc(FlMenuFile chosen, void *data) {
    fileChosen = chosen; fileData = data; browsing = true;
    if (browsePath.empty()) {
        std::error_code ec;
        browsePath = std::filesystem::current_path(ec);
        if (ec) browsePath = "/";
    }
    readDirectory();
}
extern "C" void fl_menu_close() { setOpen(false); }
extern "C" int fl_menu_key_blocked(SDL_Scancode sc) {
    return opened || (sc >= 0 && sc < SDL_SCANCODE_COUNT && blockedKeys[sc]);
}
extern "C" int fl_menu_mouse_blocked(int b) {
    return opened || (b > 0 && b < 8 && blockedMouse[b]);
}
extern "C" int fl_menu_event(const SDL_Event *input) {
    if (!window) return 0;
    SDL_Event e = *input;
    if (e.type == SDL_EVENT_GAMEPAD_ADDED) { openPad(e.gdevice.which); return 1; }
    if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
        auto it = pads.find(e.gdevice.which);
        if (it != pads.end()) { SDL_CloseGamepad(it->second.handle); pads.erase(it); }
        return 1;
    }
    if (e.type >= SDL_EVENT_WINDOW_FIRST && e.type <= SDL_EVENT_WINDOW_LAST) {
        if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST && opened) focusLost = true;
        dirty = true; return 0;
    }
    if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) {
        auto sc = e.key.scancode;
        if (sc < 0 || sc >= SDL_SCANCODE_COUNT) return opened;
        device(false);
        bool wasBlocked = blockedKeys[sc];
        if (e.type == SDL_EVENT_KEY_UP) { blockedKeys[sc] = false; return opened || wasBlocked; }
        bool toggle = (sc == SDL_SCANCODE_GRAVE || e.key.key == SDLK_GRAVE || e.key.key == '~') &&
                      (e.key.mod & SDL_KMOD_SHIFT);
        if (toggle) {
            blockedKeys[sc] = true;
            if (!e.key.repeat && !wasBlocked) setOpen(!opened);
            return 1;
        }
        if (!opened) return wasBlocked;
        blockedKeys[sc] = true;
        int action = -1;
        switch (sc) {
        case SDL_SCANCODE_UP: action = 0; break; case SDL_SCANCODE_DOWN: action = 1; break;
        case SDL_SCANCODE_LEFT: action = 2; break; case SDL_SCANCODE_RIGHT: action = 3; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_SPACE: if (!e.key.repeat) action = 4; break;
        case SDL_SCANCODE_ESCAPE: if (!e.key.repeat) action = 5; break;
        case SDL_SCANCODE_TAB: action = (e.key.mod & SDL_KMOD_SHIFT) ? 6 : 7; break;
        case SDL_SCANCODE_HOME: currentSelection() = 0; dirty = true; break;
        case SDL_SCANCODE_END: currentSelection() = std::max(0, int(visibleRows().size()) - 1); dirty = true; break;
        default: break;
        }
        if (action >= 0) navigate(action);
        return 1;
    }
    if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
        bool wasOpen = opened;
        device(true);
        auto it = pads.find(e.gbutton.which);
        if (it == pads.end() || e.gbutton.button >= SDL_GAMEPAD_BUTTON_COUNT) return opened;
        auto& pad = it->second;
        auto type = SDL_GetGamepadType(pad.handle);
        if (type != padType) { padType = type; dirty = true; }
        bool down = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        bool previous = pad.buttons[e.gbutton.button];
        pad.buttons[e.gbutton.button] = down;
        bool chord = pad.buttons[SDL_GAMEPAD_BUTTON_BACK] && pad.buttons[SDL_GAMEPAD_BUTTON_START];
        if (chord && !pad.chord) { pad.chord = true; setOpen(!opened); }
        if (!pad.buttons[SDL_GAMEPAD_BUTTON_BACK] && !pad.buttons[SDL_GAMEPAD_BUTTON_START]) pad.chord = false;
        if (opened && down && !previous && !pad.chord) {
            int action = -1;
            switch (e.gbutton.button) {
            case SDL_GAMEPAD_BUTTON_DPAD_UP: action = 0; break; case SDL_GAMEPAD_BUTTON_DPAD_DOWN: action = 1; break;
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT: action = 2; break; case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: action = 3; break;
            case SDL_GAMEPAD_BUTTON_SOUTH: action = 4; break; case SDL_GAMEPAD_BUTTON_EAST: action = 5; break;
            case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: action = 6; break; case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: action = 7; break;
            default: break;
            }
            if (action >= 0) {
                navigate(action);
                if (action < 4) { pad.direction = action + 1; pad.repeat = SDL_GetTicks() + 350; }
            }
        }
        // Chord buttons are reserved for the host; none of these events reach a guest.
        return wasOpen || opened || pad.chord || e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK || e.gbutton.button == SDL_GAMEPAD_BUTTON_START;
    }
    if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        auto it = pads.find(e.gaxis.which);
        if (it == pads.end()) return opened;
        if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) it->second.x = e.gaxis.value;
        if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) it->second.y = e.gaxis.value;
        if (std::abs(int(e.gaxis.value)) > 16000) device(true);
        return opened;
    }
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        device(false);
        int b = e.button.button;
        bool previous = b < 8 && blockedMouse[b];
        if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            if (b < 8) blockedMouse[b] = false;
            if (b == SDL_BUTTON_LEFT) barGrab = -1;
            return opened || previous;
        }
        if (!opened) return previous;
        if (b < 8) blockedMouse[b] = true;
        if (b != SDL_BUTTON_LEFT) return 1;
        int x = e.button.x, y = e.button.y;
        if (inside(closeRect, x, y)) { setOpen(false); return 1; }
        for (int i = 0; i < 5; ++i) if (!browsing && inside(tabRects[i], x, y)) { tab = i; dirty = true; return 1; }
        if (inside(bar, x, y)) {  // beside the thumb: bring its middle there
            barGrab = inside(thumb, x, y) ? y - thumb.y : thumb.h / 2;
            scrollTo(y);
            return 1;
        }
        for (auto [box, index] : hits) if (inside(box, x, y)) {
            currentSelection() = index;
            change(x >= box.x + box.w * 92 / 100 ? 1 : x >= box.x + box.w * 60 / 100 ? -1 : 1);
            break;
        }
        return 1;
    }
    if (e.type == SDL_EVENT_MOUSE_MOTION && opened) {
        device(false);
        pointerX = e.motion.x; pointerY = e.motion.y;
        if (barGrab >= 0) { scrollTo(pointerY); return 1; }
        for (auto [box, index] : hits) if (inside(box, pointerX, pointerY) && currentSelection() != index) {
            currentSelection() = index; dirty = true;
        }
        return 1;
    }
    if (e.type == SDL_EVENT_MOUSE_WHEEL && opened) {
        device(false);
        if (e.wheel.y) navigate((e.wheel.y > 0) != (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? 0 : 1);
        return 1;
    }
    if (e.type == SDL_EVENT_TEXT_INPUT || e.type == SDL_EVENT_TEXT_EDITING) {
        // SDL may emit a TEXTINPUT after the closing key event in the same pump.
        if (opened || blockedKeys[SDL_SCANCODE_GRAVE]) return 1;
    }
    return 0;
}
extern "C" void fl_menu_tick() {
    if (!window || !opened) return;
    for (auto& [id, pad] : pads) {
        int direction = pad.buttons[SDL_GAMEPAD_BUTTON_DPAD_UP] ? 1
            : pad.buttons[SDL_GAMEPAD_BUTTON_DPAD_DOWN] ? 2
            : pad.buttons[SDL_GAMEPAD_BUTTON_DPAD_LEFT] ? 3
            : pad.buttons[SDL_GAMEPAD_BUTTON_DPAD_RIGHT] ? 4
            : std::abs(pad.y) > 16000 ? (pad.y < 0 ? 1 : 2)
            : std::abs(pad.x) > 16000 ? (pad.x < 0 ? 3 : 4) : 0;
        uint64_t now = SDL_GetTicks();
        if (direction && (direction != pad.direction || now >= pad.repeat)) {
            navigate(direction - 1); device(true);
            pad.repeat = now + (direction != pad.direction ? 350 : 110);
        }
        pad.direction = direction;
    }
    int w, h; SDL_GetWindowSize(window, &w, &h);
    if (w != canvasW || h != canvasH) dirty = true;
    if (dirty) render();
}
extern "C" SDL_Surface *fl_menu_surface() {
    auto snap = FlMenu::Snapshot();
    if (!snap) return nullptr;
    auto s = SDL_CreateSurface(snap->width, snap->height, SDL_PIXELFORMAT_RGBA32);
    if (s) for (int y = 0; y < snap->height; ++y)
        std::copy_n(snap->pixels.data() + size_t(y) * snap->width * 4, size_t(snap->width) * 4,
                    static_cast<uint8_t *>(s->pixels) + size_t(y) * s->pitch);
    return s;
}
