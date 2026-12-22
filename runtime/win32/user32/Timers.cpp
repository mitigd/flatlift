// Description: Timer processing (User32 timers + WinMM timers)
#include "user32_internal.hpp"
#include <SDL3/SDL.h>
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
void ProcessTimers() {
    std::lock_guard<std::recursive_mutex> lock(s_timerMutex);
    // Fast path: skip when no timers are registered (common during loading/gameplay).
    if (s_timers.empty()) return;

    uint32_t currentTick = GetGuestTickCount();
    
    // 1. Process User32 Timers (WM_TIMER)
    // Real Windows does NOT store WM_TIMER in the message queue; it synthesizes on-demand
    // in PeekMessage/GetMessage only when the queue is empty.  We mark the timer as
    // "pendingMessage" here and let the message functions synthesize the MSG struct.
    for (auto& timer : s_timers) {
        if (currentTick - timer.lastTick >= timer.interval) {
            timer.lastTick = currentTick;
            timer.pendingMessage = true; // will be delivered lazily by PeekMessage/GetMessage
        }
    }

}
} // namespace User32
