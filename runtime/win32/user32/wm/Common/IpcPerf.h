#pragma once
#include "PerfCounters.h"
#include <unordered_map>
#include <atomic>
#include <string>
#ifdef _WIN32
#include "host/host_platform.h"
#else
#include <unistd.h>
#endif

// Opt-in wall-clock measurements. Each thread owns its samples; no shared
// profiling mutex on the frame path. Emit on activity every two seconds.
namespace User32 {
namespace PR::IpcPerf {
// perf=1 frame-source tracing: which code path handed the child's
// Desktop::SetFramebuffer its pixels, and which guest Flip it followed.
inline thread_local const char* t_frameSite = "untagged";
inline std::atomic<uint64_t> g_flipSeq{0};
// Set by the execution engine: returns this frame's guest-run / per-API / per-thread
// attribution (when emit is true) and starts a new frame window. Called by Flip.
inline std::string (*g_frameSummary)(bool emit) = nullptr;
struct FrameSite {
    const char* prev;
    explicit FrameSite(const char* site) : prev(t_frameSite) { t_frameSite = site; }
    ~FrameSite() { t_frameSite = prev; }
};
struct Samples {
    uint64_t start = 0, total = 0, bytes = 0, lastId = 0;
    std::vector<double> ms;
};
inline void Record(const char* stage, uint64_t ns, uint64_t bytes = 0, uint64_t id = 0) {
    if (!PerfReportEnabled()) return;
    thread_local std::unordered_map<const char*, Samples> samples;
    auto& s = samples[stage];
    const auto now = PerfNowNs();
    // Frame-age samples carry IDs and may describe intentionally repeated
    // static frames. Immediate hitch events are for measured work durations.
    if (id == 0 && ns >= 33000000ULL) {
#ifdef _WIN32
        const auto hitchPid = fl_host_pid();
#else
        const auto hitchPid = (unsigned long)getpid();
#endif
        std::fprintf(stderr, "[HITCH] pid=%lu stage=%s end_ns=%llu duration_ms=%.3f id=%llu\n",
            hitchPid, stage, (unsigned long long)now, double(ns) / 1e6, (unsigned long long)id);
    }
    if (!s.start) s.start = now;
    s.total += ns;
    s.bytes += bytes;
    s.lastId = id;
    s.ms.push_back(double(ns) / 1e6);
    if (now - s.start < 2000000000ULL) return;
    std::sort(s.ms.begin(), s.ms.end());
#ifdef _WIN32
    const auto pid = fl_host_pid();
#else
    const auto pid = (unsigned long)getpid();
#endif
    std::fprintf(stderr,
        "[IPC PERF] pid=%lu stage=%s n=%zu rate=%.1f/s MiB/s=%.2f avg=%.3fms p50=%.3fms p95=%.3fms max=%.3fms last_id=%llu\n",
        pid, stage, s.ms.size(), s.ms.size() * 1e9 / double(now - s.start),
        s.bytes * 1e9 / double(now - s.start) / 1048576.0,
        double(s.total) / s.ms.size() / 1e6, s.ms[s.ms.size()/2],
        s.ms[(s.ms.size()-1)*95/100], s.ms.back(), (unsigned long long)s.lastId);
    s.start = now;
    s.total = s.bytes = 0;
    s.ms.clear();
}
class Scope {
    const char* stage;
    uint64_t start, bytes;
public:
    explicit Scope(const char* name, uint64_t byteCount = 0)
        : stage(name), start(PerfReportEnabled() ? PerfNowNs() : 0), bytes(byteCount) {}
    ~Scope() { if (start) Record(stage, PerfNowNs() - start, bytes); }
};
}
} // namespace User32
