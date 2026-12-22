#pragma once
// Work that guest-side inline stubs queue (the D3D7 command ring, the OpenGL
// immediate-mode ring) must be applied before the host handles any trapped API
// call, since that call may read what the queued work would have produced
// (render target, textures, device state). Engines that run the trap hooks at
// the start of every trapped call set g_apiTrapHookSupported; queuing stubs
// are only enabled then.
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

inline constexpr int kMaxApiTrapHooks = 4;
inline std::atomic<void (*)()> g_apiTrapHooks[kMaxApiTrapHooks]{};
inline std::atomic<bool> g_apiTrapHookSupported{false};

// Registers fn once; hooks run in registration order.
inline void AddApiTrapHook(void (*fn)()) {
    for (auto& slot : g_apiTrapHooks) {
        void (*expected)() = nullptr;
        if (slot.compare_exchange_strong(expected, fn) || expected == fn) return;
    }
}

inline void RunApiTrapHooks() {
    for (auto& slot : g_apiTrapHooks) {
        void (*fn)() = slot.load(std::memory_order_relaxed);
        if (!fn) return;
        fn();
    }
}

// Asked by an engine that runs the trap hooks each time it creates an API trap:
// return true with guest code (argBytes popped) that handles the call in the
// guest, jumping to trapAddr when it cannot. Registered at static init by the
// OpenGL layer (immediate-mode ring) and the CRT (malloc/new arena).
using QueueStubBuilder = bool (*)(const std::string& library, const std::string& function,
                                  uint32_t trapAddr, std::vector<uint8_t>& code, uint32_t& argBytes);
inline std::atomic<QueueStubBuilder> g_queueStubBuilders[4]{};

inline bool AddQueueStubBuilder(QueueStubBuilder build) {
    for (auto& slot : g_queueStubBuilders) {
        QueueStubBuilder expected = nullptr;
        if (slot.compare_exchange_strong(expected, build)) return true;
    }
    return false;
}
