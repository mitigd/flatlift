#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
static uint64_t s_flipSlotUs = 0;
static int s_flipSlotLimit = 0;
static std::atomic<uint64_t> s_lastFlipPacedUs{0}, s_flipSeq{0};
#include "boundary.hpp"
#include <chrono>
#include <thread>
static uint32_t s_fallbackDDrawHwnd = 0;
uint32_t DDraw::EnsureDirectDrawWindow() {
    uint32_t hwnd = ResolveTopLevelWindow(false);
    if (hwnd != 0) return hwnd;
    if (!s_desktop) return 0;

    int w = s_ddrawWidth != 0 ? (int)s_ddrawWidth : User32::display_mode().width;
    int h = s_ddrawHeight != 0 ? (int)s_ddrawHeight : User32::display_mode().height;
    if (w <= 0) w = 640;
    if (h <= 0) h = 480;

    hwnd = s_desktop->CreateVirtualWindow("DirectDraw", 0, 0, w, h, 0, 0, 0x80000000, 0, "DirectDraw");
    // NOTE: Do NOT set s_activeWindow or s_focusedWindow here. This is a
    // rendering-only fallback window with no registered window class.
    // Setting it as active would cause GetActiveWindow/GetForegroundWindow
    // to return a garbage handle, and the game would crash trying to use it
    // (e.g. calling through lpfnWndProc=0 or reading garbage from GetClassLong).
    s_fallbackDDrawHwnd = hwnd;
    LOG_INFO << "[User32::Host] Created fallback DirectDraw HWND=" << hwnd
             << " size=" << w << "x" << h << std::endl;
    return hwnd;
}
void DDraw::RetireFallbackDirectDrawWindow(uint32_t boundHwnd) {
    if (!s_desktop || s_fallbackDDrawHwnd == 0) return;
    if (boundHwnd == 0 || boundHwnd == s_fallbackDDrawHwnd) return;
    LOG_INFO << "[User32::Host] Closing fallback DirectDraw HWND=" << s_fallbackDDrawHwnd
             << " (bound 0x" << std::hex << boundHwnd << std::dec << ")" << std::endl;
    s_desktop->CloseWindow(s_fallbackDDrawHwnd);
    s_fallbackDDrawHwnd = 0;
}
void DDraw::SetDesktopFullscreen(uint32_t windowHandle, bool fullscreen) {
    if (s_desktop) {
        s_desktop->SetFullscreen(windowHandle, fullscreen);
    }
}
static uint64_t GetHostPerformanceCounterMicros() {
    uint64_t hostCounter = SDL_GetPerformanceCounter();
    uint64_t hostFreq = SDL_GetPerformanceFrequency();
    return (hostCounter / hostFreq) * 1000000ULL +
           ((hostCounter % hostFreq) * 1000000ULL) / hostFreq;
}
bool DDraw::WaitForFlipSlot() {

    User32::Host* host = GetInstance();
    const int limit = host ? host->GetGameSettings().frameRateLimit : 0;
    if (limit <= 0) return false;
    const uint64_t targetUs = 1000000ULL / (uint64_t)limit;

    uint64_t now = GetHostPerformanceCounterMicros();
    if (s_flipSlotUs == 0 || s_flipSlotLimit != limit || now - s_flipSlotUs >= 2 * targetUs) {
        s_flipSlotUs = now; // first Flip, new limit, or a stall: restart the schedule
        s_flipSlotLimit = limit;
    } else {
        const uint64_t due = s_flipSlotUs + targetUs;
        if (now + 1000 < due && DDraw::Host::GetEngine()) {
            DDraw::Host::GetEngine()->ThreadSleep((uint32_t)((due - now) / 1000));
            DDraw::Host::GetEngine()->DeferCurrentTrapReturn();
            return true;
        }
        while (now < due) { // under a millisecond left
            std::this_thread::yield();
            now = GetHostPerformanceCounterMicros();
        }
        s_flipSlotUs = due;
    }
    s_lastFlipPacedUs.store(now, std::memory_order_relaxed);
    s_flipSeq.fetch_add(1, std::memory_order_release);
    return false;
}
