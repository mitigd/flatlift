/* Host presentation loop for flatlift: one SDL window, Desktop composition,
 * text input, and guest boot on a worker thread.
 * with Flatlift's native enhancement overlay and SDL controller input. */
#include "user32_internal.hpp"
#include "../EnhancementMenu.h"
#include "../../../menu/menu.h"
#include "../../../presentation/VulkanPresenter.h"
#include "../../ddraw/vulkan/VulkanBridge.h"
#include <SDL3/SDL.h>
#include "sdl/relative_mouse.h"
#include "HostCanvas.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <algorithm>

/* Optional project config (e.g. config/game.c):
 * const char *const fl_window_title = "My Game";
 * Fixes the host window title; otherwise it follows the guest's main window. */
extern "C" const char *const fl_window_title __attribute__((weak));

extern VulkanPresenter g_vulkanPresenter;
extern "C" void win32_boot_guest(Ctx *c);

namespace User32 {
SDL_Window* s_window = nullptr;
bool s_vkDesktopPresent = false;
std::atomic<bool> s_externalVulkanActive{false};
std::mutex s_vulkanPresentMutex;
void ComposeDesktopForVulkan(Desktop& desktop, SDL_Renderer* renderer);
}

static std::atomic<bool> s_nativePresenterActive{false};

extern "C" void fl_native_presenter_set_active(int active) {
    s_nativePresenterActive.store(active != 0, std::memory_order_release);
}

namespace {

std::string FallbackCaption(const char* path) {
    std::string name = path ? path : "";
    size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name = name.substr(slash + 1);
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name = name.substr(0, dot);
    bool allCaps = !name.empty();
    for (char ch : name)
        if (std::islower((unsigned char)ch)) { allCaps = false; break; }
    if (allCaps)
        for (size_t i = 1; i < name.size(); ++i)
            name[i] = (char)std::tolower((unsigned char)name[i]);
    return name.empty() ? "flatlift" : name;
}

void PresentDesktopVulkan(User32::Desktop& desktop, SDL_Renderer* renderer) {
    const int dw = desktop.GetScreenWidth();
    const int dh = desktop.GetScreenHeight();
    if (dw <= 0 || dh <= 0) return;
    static SDL_Texture* target = nullptr;
    static int targetW = 0, targetH = 0;
    if (!target || targetW != dw || targetH != dh) {
        if (target) SDL_DestroyTexture(target);
        target = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                   SDL_TEXTUREACCESS_TARGET, dw, dh);
        targetW = dw; targetH = dh;
    }
    if (!target) {
        desktop.Render(renderer);
        return;
    }
    SDL_SetRenderTarget(renderer, target);
    desktop.Render(renderer);
    std::vector<uint8_t> pixels((size_t)dw * dh * 4);
    const bool ok = FlRenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_BGRA32,
                                       pixels.data(), dw * 4);
    User32::GetHostCanvas().Bind();
    if (ok) g_vulkanPresenter.PresentBGRA(pixels.data(), (uint32_t)dw, (uint32_t)dh,
                                           (uint32_t)dw * 4, true);
}

} // namespace

extern "C" int win32_host_run(Ctx* c, const char* exe_path) {
    using namespace User32;
    s_guestExePath = exe_path ? exe_path : "";
    s_mainThreadId = (uint32_t)SDL_GetCurrentThreadID();
    s_pendingDisplayModeWidth = -1;
    s_pendingDisplayModeHeight = -1;
    s_sdlQuitRequested = false;

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        fprintf(stderr, "flatlift: SDL video init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_InitSubSystem(SDL_INIT_AUDIO);
    // DirectInput / RAWMOUSE consume physical relative counts; the event loop
    // (HostInput.cpp) keeps them unscaled when it maps pointers to logical space.

    const int initialW = 640, initialH = 480;
    // Host output and guest display mode are independent. Low-resolution games
    // retain their metrics/framebuffers and scale into a menu-sized host window.
    SDL_Rect usable{0, 0, 1280, 720};
    SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable);
    const int hostW = std::min(1280, usable.w > 0 ? usable.w : 1280);
    const int hostH = std::min(720, usable.h > 0 ? usable.h : 720);
    s_window = SDL_CreateWindow("flatlift", hostW, hostH, SDL_WINDOW_RESIZABLE | SDL_WINDOW_VULKAN);
    if (!s_window) {
        /* Dummy/minimal video drivers have no Vulkan window support. */
        s_window = SDL_CreateWindow("flatlift", hostW, hostH, SDL_WINDOW_RESIZABLE);
    }
    if (!s_window) {
        fprintf(stderr, "flatlift: SDL window creation failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_SetWindowMinimumSize(s_window, hostW, hostH);
    SDL_StartTextInput(s_window);  // SDL3 sends no SDL_EVENT_TEXT_INPUT (WM_CHAR) until asked

    Desktop desktop(initialW, initialH);
    s_desktop = &desktop;
    desktop.SetTaskbarHidden(true);
    // A port's fl_window_title replaces, and locks out, the guest's own captions.
    const char *title = &fl_window_title ? fl_window_title : nullptr;
    const bool lockTitle = title && *title;
    desktop.SetHostWindow(s_window, lockTitle ? title : FallbackCaption(exe_path), lockTitle);

    // Off-window software renderer: Vulkan alone presents to the window (HostCanvas.h).
    HostCanvas& canvas = GetHostCanvas();
    SDL_Renderer* renderer = canvas.Create(s_window) ? canvas.Renderer() : nullptr;
    if (!renderer) {
        fprintf(stderr, "flatlift: SDL renderer creation failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(s_window);
        s_window = nullptr;
        SDL_Quit();
        return 1;
    }
    canvas.SetLogicalSize(initialW, initialH);
    desktop.SetRenderer(renderer);
    StartDisplayMode(initialW, initialH);

    /* Desktop presentation through Vulkan; if unavailable,
     * the SDL software renderer presents directly. */
    {
        int outW = 0, outH = 0;
        SDL_GetWindowSizeInPixels(s_window, &outW, &outH);
        auto& bridge = VulkanBridge::Get();
        bridge.SetWindow(s_window);
        if (outW > 0 && outH > 0 &&
            bridge.InitVulkan() && g_vulkanPresenter.Initialize(s_window, (uint32_t)outW, (uint32_t)outH,
                {bridge.GetInstance(), bridge.GetPhysicalDevice(), bridge.GetDevice(),
                 bridge.GetGraphicsQueue(), bridge.GetGraphicsQueueFamilyIndex()})) {
            s_vkDesktopPresent = true;
        }
    }
    SDL_HideCursor();
    InitializeEnhancementMenu(exe_path);

    std::atomic<bool> guestDone{false};
    std::thread guestThread([&] {
        guest::Scope scope(c);
        DDraw::Startup((uint32_t)initialW, (uint32_t)initialH);
        win32_boot_guest(c);
        guestDone.store(true, std::memory_order_release);
    });

    bool running = true;
    int stopGrace = 0;
    bool rawMouseGrab = false;
    while (running) {
        desktop.ApplyPendingHostCaption();

        if (!guestDone.load(std::memory_order_acquire)) {
            stopGrace = 0;
        } else if (++stopGrace > 30) {
            running = false;
            break;
        }

        if (const char* ac = std::getenv("FL_AUTO_CLICKS")) {
            struct C { int x, y, at, stage; uint64_t t; };
            static std::vector<C> cs; static bool parsed = false;
            if (!parsed) { parsed = true; const char* q = ac; while (q && *q) { int x=0,y=0,a=0; if (std::sscanf(q,"%d,%d@%d",&x,&y,&a)==3) cs.push_back({x,y,a,0,0}); q = std::strchr(q,';'); if(q) ++q; } }
            uint64_t now = SDL_GetTicks();
            for (auto& c : cs) {
                if (c.stage == 0 && now >= (uint64_t)c.at) {
                    SDL_Event e{}; e.type=SDL_EVENT_MOUSE_MOTION; e.motion.windowID=SDL_GetWindowID(s_window); e.motion.x=c.x; e.motion.y=c.y; SDL_PushEvent(&e); c.t=now; c.stage=1;
                } else if (c.stage == 1 && now-c.t > 150) {
                    SDL_Event e{}; e.type=SDL_EVENT_MOUSE_BUTTON_DOWN; e.button.windowID=SDL_GetWindowID(s_window); e.button.button=SDL_BUTTON_LEFT; e.button.down=true; e.button.clicks=1; e.button.x=c.x; e.button.y=c.y; SDL_PushEvent(&e); c.t=now; c.stage=2;
                } else if (c.stage == 2 && now-c.t > 150) {
                    SDL_Event e{}; e.type=SDL_EVENT_MOUSE_BUTTON_UP; e.button.windowID=SDL_GetWindowID(s_window); e.button.button=SDL_BUTTON_LEFT; e.button.down=false; e.button.clicks=1; e.button.x=c.x; e.button.y=c.y; SDL_PushEvent(&e); c.stage=3;
                }
            }
        }
        if (!PumpSDLEvents()) {
            s_sdlQuitRequested = true;
        }
        if (s_externalVulkanActive) fl_menu_close();
        TickEnhancementMenu();
        const bool wantsRawMouse = RawInputMouseExclusive();
        if (!fl_menu_open() && wantsRawMouse && !s_userReleasedMouse &&
            (SDL_GetWindowFlags(s_window) & SDL_WINDOW_INPUT_FOCUS)) {
            if (!fl_sdl_relative_mouse() && fl_sdl_set_relative_mouse(true)) {
                SDL_SetWindowMouseGrab(s_window, true);
                desktop.SetMouseReleased(false);
                rawMouseGrab = true;
                LOG_INFO << "[Input] Enabled exclusive raw mouse capture" << std::endl;
            }
        } else if (!wantsRawMouse && rawMouseGrab) {
            fl_sdl_set_relative_mouse(false);
            SDL_SetWindowMouseGrab(s_window, false);
            rawMouseGrab = false;
        }
        // SetCursorPos runs on the guest thread. Apply its mouselook request
        // here, where SDL's window and event state are owned.
        if (s_guestMouseLookRequested.exchange(false) && !fl_menu_open() && !s_userReleasedMouse &&
            !fl_sdl_relative_mouse() &&
            (SDL_GetWindowFlags(s_window) & SDL_WINDOW_INPUT_FOCUS)) {
            if (fl_sdl_set_relative_mouse(true)) {
                SDL_SetWindowMouseGrab(s_window, true);
                desktop.SetMouseReleased(false);
                LOG_INFO << "[Input] Enabled guest relative mouselook" << std::endl;
            }
        }
        if (s_sdlQuitRequested) {
            guest::request_stop();
            running = false;
            break;
        }

        if (s_pendingDisplayModeWidth > 0 && s_pendingDisplayModeHeight > 0) {
            const int w = s_pendingDisplayModeWidth;
            const int h = s_pendingDisplayModeHeight;
            s_pendingDisplayModeWidth = -1;
            s_pendingDisplayModeHeight = -1;
            int viewW = w, viewH = h;
            desktop.GetViewSize(viewW, viewH);
            canvas.SetLogicalSize(viewW, viewH);
        }

        if (std::lock_guard<std::mutex> presentLock(s_vulkanPresentMutex);
            !s_externalVulkanActive && !s_nativePresenterActive.load(std::memory_order_acquire)) {
            canvas.Sync();
            /* Non-Vulkan DirectDraw presents first so the queued framebuffer is
             * consumed in the same frame. */
            if (DDraw::s_ddrawBackend != DDraw::RenderBackend::Native_Vulkan_2D) {
                if (DDraw::ShouldPresentDirectDrawNow(false))
                    DDraw::RenderDirectDrawFrame();
                desktop.ProcessFramebufferQueue(renderer);
            } else {
                desktop.ProcessFramebufferQueue(renderer);
            }

            const bool vkDdraw = DDraw::VulkanDirectDrawPresenting();
            if (!vkDdraw) desktop.Render(renderer);
            ComposeDesktopForVulkan(desktop, renderer);

            if (vkDdraw && g_vulkanPresenter.IsInitialized()) {
                DDraw::RenderDirectDrawFrame();
            } else if (s_vkDesktopPresent && g_vulkanPresenter.IsInitialized()) {
                PresentDesktopVulkan(desktop, renderer);
            } else {
                canvas.PresentToWindow();
            }
        }
        SDL_Delay(1);
    }

    if (!guestDone.load(std::memory_order_acquire)) guest::request_stop();
    if (guestThread.joinable()) guestThread.join();
    fl_menu_shutdown();

    fl_native_presenter_set_active(0);
    DDraw::ShutdownDirectDrawRendering();
    g_vulkanPresenter.Shutdown();
    s_vkDesktopPresent = false;
    canvas.Destroy();
    if (s_window) SDL_DestroyWindow(s_window);
    s_window = nullptr;
    s_desktop = nullptr;
    SDL_Quit();
    return c->exited ? c->exit_code : c->halt ? 1 : 0;
}
