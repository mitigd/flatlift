#include "user32_internal.hpp"
namespace User32 {
uint32_t FlGuestThreadHandle(uint32_t tid) { return guest::thread_active(tid) ? tid : 0; }
uint32_t FlGuestThreadId(uint32_t handle) { return guest::thread_active(handle) ? handle : 0; }
bool WatchThreadForParent(uint32_t tid, bool& exited, uint32_t& code) {
    return guest::thread_status(tid, exited, code);
}
namespace {
std::mutex remoteExitMutex;
std::map<uint32_t, uint32_t> childExits;
std::map<std::pair<uint32_t, uint32_t>, uint32_t> remoteThreadExits;
}
void SignalChildGuestExited(uint32_t pipe, uint32_t code) {
    std::lock_guard<std::mutex> lock(remoteExitMutex);
    childExits[pipe] = code;
}
void SignalRemoteThreadExited(uint32_t pipe, uint32_t tid, uint32_t code) {
    std::lock_guard<std::mutex> lock(remoteExitMutex);
    remoteThreadExits[{pipe, tid}] = code;
}
}
