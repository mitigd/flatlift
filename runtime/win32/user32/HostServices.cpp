#include "user32_internal.hpp"
namespace User32 {
void ApplyCursorClip(int& x, int& y) {
    if (!s_hasCursorClip) return;

    int gx = x;
    int gy = y;
    int originX = 0, originY = 0;
    if (s_desktop) {
        s_desktop->MapHostToGuest(x, y, gx, gy);
        const uint32_t topHwnd = s_desktop->ResolveTopLevelWindow(DDraw::CooperativeWindow(), GetFocusedWindow(), true);
        if (VirtualWindow* win = topHwnd ? s_desktop->GetWindow(topHwnd) : nullptr;
            win && win->parentHandle == 0 && win->fullscreen && win->hostFullscreenOverride && !win->ncCustom) {
            ClientPointToScreen(topHwnd, originX, originY);
            gx += originX;
            gy += originY;
        }
    }

    // Windows RECT right/bottom are exclusive bounds.
    int maxX = s_cursorClipRight - 1;
    int maxY = s_cursorClipBottom - 1;
    if (maxX < s_cursorClipLeft) maxX = s_cursorClipLeft;
    if (maxY < s_cursorClipTop) maxY = s_cursorClipTop;
    gx = std::max(s_cursorClipLeft, std::min(gx, maxX));
    gy = std::max(s_cursorClipTop, std::min(gy, maxY));

    if (s_desktop) {
        gx -= originX;
        gy -= originY;
        s_desktop->MapGuestToHost(gx, gy, x, y);
    } else {
        x = gx;
        y = gy;
    }
}
void RequestDisplayModeResize(int width, int height) {
    LOG_INFO << "[Win32Host] Requesting display mode resize from guest thread: " << width << "x" << height << std::endl;
    s_pendingDisplayModeWidth = width;
    s_pendingDisplayModeHeight = height;
}
uint32_t ResolveTopLevelWindow(bool preferVisible) {
    if (!s_desktop) return 0;
    return s_desktop->ResolveTopLevelWindow(DDraw::CooperativeWindow(), s_focusedWindow, preferVisible);
}
void ThrottleBusyPoll() {
    static const char mode = [] {
        const char* e = std::getenv("FL_SLEEP0_THROTTLE");
        return e && e[0] ? e[0] : '1';
    }();
    if (mode == '0') return;
    constexpr uint64_t kSpinGapNs = 100000;
    constexpr uint32_t kStreakBeforeRest = 64;
    constexpr uint32_t kRestUs = 100;
    thread_local uint64_t lastNs = 0;
    thread_local uint32_t streak = 0;
    const uint64_t now = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    streak = (lastNs && now - lastNs < kSpinGapNs) ? streak + 1 : 0;
    if (streak >= kStreakBeforeRest &&
        (mode == '2' || !(guest::has_other_runnable_thread()))) {
        std::this_thread::sleep_for(std::chrono::microseconds(kRestUs));
        streak = kStreakBeforeRest; // stay throttled while the spin continues
        lastNs = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        return;
    }
    lastNs = now;
}
} // namespace User32
