#pragma once
#include <cstdint>

namespace DxvkBridge {
struct PresentTimingSample {
    uint64_t entry = 0, paceBegin = 0, paceEnd = 0, nativeBegin = 0, nativeEnd = 0;
    int64_t requestedSleep = 0, wakeLate = 0;
    uint64_t period = 0;
    uint32_t object = 0, kind = 0, width = 0, height = 0, guestHz = 0, hostHz = 0;
    uint32_t interval = 0, result = 0;
    bool windowed = true, paced = false;
};
bool PresentTimingEnabled();
uint64_t PresentTimingNow();
void RecordPresentTiming(const PresentTimingSample& sample);
void FlushPresentTiming();
}
