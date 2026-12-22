#include "user32_internal.hpp"
namespace User32 {
struct FlInputEvent {
    uint32_t ofs;
    uint32_t data;
    uint32_t time_ms;
};
static std::mutex s_prInputMutex;
static std::deque<FlInputEvent> s_mouseEvents;
static std::deque<FlInputEvent> s_keyEvents;
static int32_t s_mouseDx = 0;
static int32_t s_mouseDy = 0;
static int32_t s_mouseDz = 0;
static int32_t s_mouseAbsX = 0;
static int32_t s_mouseAbsY = 0;
static bool s_mouseAcquired = false;
static bool s_mouseExclusive = false;
void FlInputClearEvents() {
    std::lock_guard<std::mutex> lock(s_prInputMutex);
    s_mouseEvents.clear(); s_keyEvents.clear();
    s_mouseDx = s_mouseDy = s_mouseDz = 0;
}
void FlInputQueueMouseEvent(uint32_t ofs, uint32_t data) {
    const uint32_t now = SDL_GetTicks();
    std::lock_guard<std::mutex> lock(s_prInputMutex);
    if (ofs == 0x00) { s_mouseDx += (int32_t)data; s_mouseAbsX += (int32_t)data; }
    else if (ofs == 0x04) { s_mouseDy += (int32_t)data; s_mouseAbsY += (int32_t)data; }
    else if (ofs == 0x08) { s_mouseDz += (int32_t)data; }
    s_mouseEvents.push_back({ofs, data, now});
    while (s_mouseEvents.size() > 1024) s_mouseEvents.pop_front();
}
void FlInputQueueKeyEvent(uint32_t ofs, uint32_t data) {
    const uint32_t now = SDL_GetTicks();
    std::lock_guard<std::mutex> lock(s_prInputMutex);
    s_keyEvents.push_back({ofs, data, now});
    while (s_keyEvents.size() > 1024) s_keyEvents.pop_front();
}
bool FlInputIsMouseAcquired(bool exclusiveOnly) {
    std::lock_guard<std::mutex> lock(s_prInputMutex);
    return exclusiveOnly ? (s_mouseAcquired && s_mouseExclusive) : s_mouseAcquired;
}
bool HasAcquiredExclusiveMouse() {
    return FlInputIsMouseAcquired(true);
}
bool HasAcquiredMouse() {
    return FlInputIsMouseAcquired(false);
}
int FlInputMouseAcquire(int acquire, uint32_t coopHwnd, uint32_t coopLevel) {
    LOG_INFO << "[FlInput] Mouse " << (acquire ? "acquire" : "unacquire") << " hwnd=0x" << std::hex << coopHwnd
             << " coop=0x" << coopLevel << std::dec << ((coopLevel & 0x1) ? " (exclusive)" : "") << std::endl;
    std::lock_guard<std::mutex> lock(s_prInputMutex);
    s_mouseAcquired = (acquire != 0);
    s_mouseExclusive = (acquire != 0) && ((coopLevel & 0x1) != 0);
    if (acquire) {
        s_mouseDx = 0;
        s_mouseDy = 0;
        s_mouseDz = 0;
        s_mouseEvents.clear();
    }
    return 1;
}
} // namespace User32
