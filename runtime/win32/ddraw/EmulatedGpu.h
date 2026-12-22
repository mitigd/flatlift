#pragma once
#include <cstdint>
#include <algorithm>

// Guest-visible adapter identities. The host GPU remains the rendering device.
struct EmulatedGpuProfile {
    const char* key;
    const char* name;
    const char* driver;
    uint32_t vendorId;
    uint32_t deviceId;
    int defaultVideoMemoryMB;
};

inline constexpr EmulatedGpuProfile kEmulatedGpuProfiles[] = {
    {"geforce4_ti_4600", "NVIDIA GeForce4 Ti 4600", "nv4_disp.dll", 0x10de, 0x0250, 128},
    {"geforce_fx_5900_ultra", "NVIDIA GeForce FX 5900 Ultra", "nv4_disp.dll", 0x10de, 0x0330, 256},
    {"geforce_7800_gtx", "NVIDIA GeForce 7800 GTX", "nv4_disp.dll", 0x10de, 0x0091, 256},
};

inline constexpr int kEmulatedGpuProfileCount = sizeof(kEmulatedGpuProfiles) / sizeof(kEmulatedGpuProfiles[0]);
inline constexpr uint64_t kEmulatedGpuDriverVersion =
    (6ull << 48) | (14ull << 32) | (10ull << 16) | 5678ull;

inline const EmulatedGpuProfile& GetEmulatedGpuProfile(int index) {
    return kEmulatedGpuProfiles[index >= 0 && index < kEmulatedGpuProfileCount ? index : 0];
}

inline uint32_t EmulatedVideoMemoryBytes(int megabytes) {
    return (uint32_t)std::clamp(megabytes, 8, 1024) * 1024u * 1024u;
}
