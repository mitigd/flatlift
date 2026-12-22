#include "PresentTiming.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace DxvkBridge {
namespace {
// Keep disk writes outside gameplay. About 28 minutes at 72 presents/second.
constexpr size_t capacity = 120000;
struct Recorder {
    std::mutex mutex;
    FILE* file = nullptr;
    std::vector<PresentTimingSample> samples;
    struct Previous { uint64_t entry, end; };
    std::unordered_map<uint64_t, Previous> previous;
    uint64_t origin = 0, written = 0, dropped = 0;
    Recorder() {
        const char* path = std::getenv("FL_PRESENT_TIMING_FILE");
        if (!path || !*path) return;
        file = std::fopen(path, "w");
        if (!file) { std::perror("flatlift: opening present timing file"); return; }
        try { samples.reserve(capacity); }
        catch (...) { std::fclose(file); file = nullptr; return; }
        std::fprintf(file, "frame,time_ns,object,kind,width,height,windowed,guest_hz,observed_host_hz,interval,hr,has_previous,frame_interval_ns,between_presents_ns,pre_pace_ns,pacing_active,period_ns,requested_sleep_ns,wake_late_ns,pace_ns,bridge_ns,native_present_ns,total_present_ns\n");
        std::fflush(file);
    }
    void flush() {
        std::lock_guard<std::mutex> lock(mutex);
        if (!file) return;
        std::sort(samples.begin(), samples.end(), [](const auto& a, const auto& b) { return a.entry < b.entry; });
        for (const auto& s : samples) {
            const uint64_t key = (uint64_t(s.object) << 32) | s.kind;
            const auto it = previous.find(key);
            const bool hasPrevious = it != previous.end();
            const uint64_t frameInterval = hasPrevious ? s.entry - it->second.entry : 0;
            const int64_t between = hasPrevious ? int64_t(s.entry) - int64_t(it->second.end) : 0;
            if (!written) origin = s.entry;
            std::fprintf(file,
                "%llu,%llu,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%lld,%llu,%u,%llu,%lld,%lld,%llu,%llu,%llu,%llu\n",
                (unsigned long long)++written, (unsigned long long)(s.entry - origin),
                s.object, s.kind, s.width, s.height, unsigned(s.windowed), s.guestHz, s.hostHz,
                s.interval, s.result, unsigned(hasPrevious),
                (unsigned long long)frameInterval, (long long)between,
                (unsigned long long)(s.paceBegin - s.entry), unsigned(s.paced),
                (unsigned long long)s.period, (long long)s.requestedSleep, (long long)s.wakeLate,
                (unsigned long long)(s.paceEnd - s.paceBegin),
                (unsigned long long)(s.nativeBegin - s.paceEnd),
                (unsigned long long)(s.nativeEnd - s.nativeBegin),
                (unsigned long long)(s.nativeEnd - s.entry));
            previous[key] = {s.entry, s.nativeEnd};
        }
        samples.clear();
        std::fflush(file);
    }
    ~Recorder() {
        flush();
        if (file) {
            if (std::ferror(file)) std::perror("flatlift: writing present timings");
            std::fclose(file);
            std::fprintf(stderr, "[PresentTiming] wrote %llu frames; dropped %llu (buffer limit %zu)\n",
                         (unsigned long long)written, (unsigned long long)dropped, capacity);
        }
    }
};
Recorder& recorder() { static Recorder r; return r; }
}
bool PresentTimingEnabled() { return recorder().file != nullptr; }
uint64_t PresentTimingNow() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
void RecordPresentTiming(const PresentTimingSample& sample) {
    auto& r = recorder();
    if (!r.file) return;
    std::lock_guard<std::mutex> lock(r.mutex);
    if (r.samples.size() < capacity) r.samples.push_back(sample);
    else ++r.dropped;
}
void FlushPresentTiming() { recorder().flush(); }
}
