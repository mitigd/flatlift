#pragma once
#include "../user32/user32_internal.hpp"
#include "host.h"
#include "guest.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "../../presentation/VulkanPresenter.h"
#include "diagnostics/PerfCounters.h"
#include "decls.hpp"
namespace User32 {
extern SDL_Window* s_window;
extern bool s_vkDesktopPresent;
}
namespace DDraw {
extern uint32_t s_ddrawHwnd;
uint32_t EnsureDirectDrawWindow();
void RetireFallbackDirectDrawWindow(uint32_t hwnd);
void SetDesktopFullscreen(uint32_t hwnd, bool fullscreen);
bool WaitForFlipSlot();
}
