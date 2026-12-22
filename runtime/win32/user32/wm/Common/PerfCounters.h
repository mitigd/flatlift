#pragma once
// FL_PERF=1: per-frame timing on stderr. The D3D [PERF] line (fps, draw/scene
// times, engine guest vs API-host time, trap and exit counts, Flip and
// EndScene breakdown) every 2 s, and the KVM [TRAPS] histogram of the API
// calls costing the most host time. Off by default; the counters are skipped.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <cstdio>
#include <mutex>
#include <vector>

namespace User32 {
struct EnginePerfCounters {
    std::atomic<uint64_t> guestNs{0}; // time inside KVM_RUN (guest code)
    std::atomic<uint64_t> exits{0};   // KVM_RUN returns
    std::atomic<uint64_t> traps{0};   // API trap dispatches
    std::atomic<uint64_t> trapNs{0};  // host time handling API traps (includes nested guest callbacks)
    // DirectDraw Flip and D3D EndScene breakdown
    std::atomic<uint64_t> flipWaitNs{0}, flipCopyNs{0}, flipPresentNs{0};
    std::atomic<uint64_t> presentConvertNs{0}; // PresentSnapshot work before the present call
    std::atomic<uint64_t> wbReadbackNs{0}, wbConvertNs{0}, wbSnapshotNs{0};
    std::atomic<uint64_t> queueIdleWaits{0}; // vkQueueWaitIdle calls (one-shot submits)
};
inline uint64_t PerfNowNs() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline EnginePerfCounters g_enginePerf;

inline bool PerfReportEnabled() {
    static const bool enabled = [] {
        const char* v = std::getenv("FL_PERF");
        return v && v[0] && v[0] != '0';
    }();
    return enabled;
}

// FL_AUDIO_TRACE=1 (audiotrace=1): per-event DirectSound sync trace on stderr,
// the [DSYNC CURSOR] / [DSYNC WRITE] / [DSYNC MIX] lines (several per frame).
// Separate from FL_PERF so the 2 s perf reports stay readable.
inline bool AudioTraceEnabled() {
    static const bool enabled = [] {
        const char* v = std::getenv("FL_AUDIO_TRACE");
        return v && v[0] && v[0] != '0';
    }();
    return enabled;
}

// Frame pacing ([PACE] line on stderr under FL_PERF=1): the distribution of the
// intervals between Mark() calls, reported every 2 s. Averages hide stutter; the
// p95/max and the count of intervals over 1.5x the median show it.
struct PaceTracker {
    const char* name;
    std::mutex m;
    uint64_t lastNs = 0, windowStartNs = 0;
    std::vector<float> intervalsMs;
    explicit PaceTracker(const char* n) : name(n) {}
    void Mark() {
        if (!PerfReportEnabled()) return;
        const uint64_t now = PerfNowNs();
        std::lock_guard<std::mutex> lock(m);
        if (lastNs) {
            const double gapMs = double(now - lastNs) / 1e6;
            intervalsMs.push_back((float)gapMs);
            if (gapMs >= 33.0)
                std::fprintf(stderr, "[HITCH] cadence=%s end_ns=%llu gap_ms=%.3f\n",
                    name, (unsigned long long)now, gapMs);
        }
        lastNs = now;
        if (!windowStartNs) windowStartNs = now;
        if (now - windowStartNs < 2000000000ull || intervalsMs.empty()) return;
        std::vector<float> v = intervalsMs;
        std::sort(v.begin(), v.end());
        const float p50 = v[v.size() / 2], p95 = v[std::min(v.size() - 1, v.size() * 95 / 100)];
        size_t hitches = 0;
        for (float x : v) if (x > p50 * 1.5f) hitches++;
        std::fprintf(stderr, "[PACE] %s n=%zu p50=%.1fms p95=%.1fms max=%.1fms min=%.1fms hitches(>1.5x p50)=%zu\n",
                     name, v.size(), p50, p95, v.back(), v.front(), hitches);
        intervalsMs.clear();
        windowStartNs = now;
    }
};
inline PaceTracker g_flipPace{"flip"};       // game frames (DirectDraw Flip)
inline PaceTracker g_presentPace{"present"}; // frames sent to the swapchain
} // namespace User32
