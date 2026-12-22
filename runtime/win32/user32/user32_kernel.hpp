// Thread and process helpers used by USER32. Originally generated; now maintained by hand.
#pragma once
#include "../guest.hpp"
#include <atomic>

namespace User32 {
inline uint32_t GetCurrentThreadId() {
    if (guest::on_other_thread()) return 1;
    return guest::rd32(guest::ctx()->fs + 0x24);
}
inline uint32_t GetCurrentProcessId() {
    static std::atomic<uint32_t> cached{0};
    if (guest::on_other_thread()) {
        uint32_t v = cached.load(std::memory_order_relaxed);
        return v ? v : 1u;
    }
    const uint32_t v = (uint32_t)guest::call_export("kernel32.dll", "GetCurrentProcessId", {});
    cached.store(v, std::memory_order_relaxed);
    return v;
}
inline void* GetCurrentProcess() {
    return (void*)(uintptr_t)0xffffffffu;
}
inline void* GetModuleHandleA(const char* name) {
    return (void*)(uintptr_t)guest::call_export("kernel32.dll", "GetModuleHandleA", {(uint32_t)(uintptr_t)name});
}
inline void* LoadLibraryA(const char* lpLibFileName) {
    return (void*)(uintptr_t)guest::call_export("kernel32.dll", "LoadLibraryA", {(uint32_t)(uintptr_t)lpLibFileName});
}
inline void* FindResourceA(void* hModule, const char* lpName, const char* lpType) {
    return (void*)(uintptr_t)guest::call_export("kernel32.dll", "FindResourceA", {(uint32_t)(uintptr_t)hModule, (uint32_t)(uintptr_t)lpName, (uint32_t)(uintptr_t)lpType});
}
inline void* FindResourceW(void* hModule, const wchar_t* lpName, const wchar_t* lpType) {
    return (void*)(uintptr_t)guest::call_export("kernel32.dll", "FindResourceW", {(uint32_t)(uintptr_t)hModule, (uint32_t)(uintptr_t)lpName, (uint32_t)(uintptr_t)lpType});
}
inline void* FindResourceExA(void* hModule, const char* lpType, const char* lpName, uint16_t wLanguage) {
    return (void*)(uintptr_t)guest::call_export("kernel32.dll", "FindResourceExA", {(uint32_t)(uintptr_t)hModule, (uint32_t)(uintptr_t)lpType, (uint32_t)(uintptr_t)lpName, (uint32_t)(uintptr_t)wLanguage});
}
inline void* LoadResource(void* hModule, void* hResInfo) {
    return (void*)(uintptr_t)guest::call_export("kernel32.dll", "LoadResource", {(uint32_t)(uintptr_t)hModule, (uint32_t)(uintptr_t)hResInfo});
}
inline void* LockResource(void* hResData) {
    return (void*)(uintptr_t)guest::call_export("kernel32.dll", "LockResource", {(uint32_t)(uintptr_t)hResData});
}
inline uint32_t SizeofResource(void* hModule, void* hResInfo) {
    return (uint32_t)guest::call_export("kernel32.dll", "SizeofResource", {(uint32_t)(uintptr_t)hModule, (uint32_t)(uintptr_t)hResInfo});
}
inline void* LocalAlloc(uint32_t uFlags, uint32_t dwBytes) {
    return (void*)(uintptr_t)guest::call_export("kernel32.dll", "LocalAlloc", {(uint32_t)(uintptr_t)uFlags, (uint32_t)(uintptr_t)dwBytes});
}
inline void* LocalFree(void* hMem) {
    return (void*)(uintptr_t)guest::call_export("kernel32.dll", "LocalFree", {(uint32_t)(uintptr_t)hMem});
}
inline int MultiByteToWideChar(uint32_t CodePage, uint32_t dwFlags, const char* lpMultiByteStr, int cbMultiByte, wchar_t* lpWideCharStr, int cchWideChar) {
    return (int)guest::call_export("kernel32.dll", "MultiByteToWideChar", {(uint32_t)(uintptr_t)CodePage, (uint32_t)(uintptr_t)dwFlags, (uint32_t)(uintptr_t)lpMultiByteStr, (uint32_t)(uintptr_t)cbMultiByte, (uint32_t)(uintptr_t)lpWideCharStr, (uint32_t)(uintptr_t)cchWideChar});
}
inline int WideCharToMultiByte(uint32_t CodePage, uint32_t dwFlags, const wchar_t* lpWideCharStr, int cchWideChar, char* lpMultiByteStr, int cbMultiByte, const char* lpDefaultChar, int* lpUsedDefaultChar) {
    return (int)guest::call_export("kernel32.dll", "WideCharToMultiByte", {(uint32_t)(uintptr_t)CodePage, (uint32_t)(uintptr_t)dwFlags, (uint32_t)(uintptr_t)lpWideCharStr, (uint32_t)(uintptr_t)cchWideChar, (uint32_t)(uintptr_t)lpMultiByteStr, (uint32_t)(uintptr_t)cbMultiByte, (uint32_t)(uintptr_t)lpDefaultChar, (uint32_t)(uintptr_t)lpUsedDefaultChar});
}
inline uint32_t GetTickCount() {
    return win32_tick_ms(nullptr);
}
inline void* VirtualAlloc(void* lpAddress, uint32_t dwSize, uint32_t flAllocationType, uint32_t flProtect) {
    return (void*)(uintptr_t)guest::call_export("kernel32.dll", "VirtualAlloc", {(uint32_t)(uintptr_t)lpAddress, (uint32_t)(uintptr_t)dwSize, (uint32_t)(uintptr_t)flAllocationType, (uint32_t)(uintptr_t)flProtect});
}
inline int VirtualFree(void* lpAddress, uint32_t dwSize, uint32_t dwFreeType) {
    return (int)guest::call_export("kernel32.dll", "VirtualFree", {(uint32_t)(uintptr_t)lpAddress, (uint32_t)(uintptr_t)dwSize, (uint32_t)(uintptr_t)dwFreeType});
}
} // namespace User32
