/* Operations supplied by flatlift rather than the application host. */
#pragma once
namespace User32 {
inline uint32_t GetGuestTickCount() { return win32_tick_ms(nullptr); }
inline uint32_t AllocateGuestString(const std::string& value) {
    const uint32_t p = guest::alloc((uint32_t)value.size() + 1);
    if (p) guest::write(p, value.c_str(), value.size() + 1);
    return p;
}
inline void* FindResourceInternal(void *module, const char *name, const char *type, uint16_t language) {
    return FindResourceExA(module, type, name, language);
}
inline void RtlUnwind(void* frame, void* ip, void* record, void* value) {
    guest::call_export("kernel32.dll", "RtlUnwind", {(uint32_t)(uintptr_t)frame,
        (uint32_t)(uintptr_t)ip, (uint32_t)(uintptr_t)record, (uint32_t)(uintptr_t)value});
}
uint32_t FlGuestThreadHandle(uint32_t tid);
uint32_t FlGuestThreadId(uint32_t handle);
void FlInputQueueMouseEvent(uint32_t offset, uint32_t data);
void FlInputQueueKeyEvent(uint32_t offset, uint32_t data);
void SignalChildGuestExited(uint32_t pid, uint32_t exitCode);
void SignalRemoteThreadExited(uint32_t pid, uint32_t tid, uint32_t exitCode);
bool WatchThreadForParent(uint32_t tid, bool& exited, uint32_t& exitCode);
} // namespace User32
