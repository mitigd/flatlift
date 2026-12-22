// ntdll/cdrom/drive.cpp: drive D: backed by CD images (ISO, or CUE/BIN through IsoReader).
//
// Images come from FL_CD_IMAGES ("a.iso;b.iso", host paths) or else from the port's
// compiled-in list `const char *const fl_cd_images[] = {"Disc1.iso", ..., 0};` (relative to
// the game directory). Disc 1 is in the drive at start. Ctrl+Shift+D asks for the next disc;
// The input thread only records the request and a guest thread applies it at
// its next checkpoint: media generation changes (handles opened on the old disc become
// invalid) and WM_DEVICECHANGE removal/arrival for D: is posted to the game's windows.
#include "IsoReader.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

extern "C" {
#include "../ntdll.h"
}

extern "C" const char *const fl_cd_images[] __attribute__((weak));
extern "C" void fl_user32_media_changed(Ctx *c, int arrival) __attribute__((weak));

/* See dispatch.c: a pending swap makes dispatch run the checkpoint. */
extern "C" { __attribute__((weak)) unsigned rn_checkpoint_work; }

namespace {

std::mutex g_mutex;             // IsoReader keeps one stream; guest threads read concurrently
IsoReader g_reader;
std::vector<std::string> g_images;
size_t g_current = 0;
bool g_mounted = false;
std::atomic<int> g_wanted{-1};
std::atomic<uint32_t> g_generation{1};
std::atomic<int> g_swapStatus{0};
std::once_flag g_once;

void init() {
    std::string list;
    if (const char *env = std::getenv("FL_CD_IMAGES"); env && *env) {
        list = env;
        size_t start = 0;
        while (start <= list.size()) {
            size_t end = list.find(';', start);
            std::string item = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!item.empty()) g_images.push_back(item);
            if (end == std::string::npos) break;
            start = end + 1;
        }
    } else if (fl_cd_images) {
        for (const char *const *p = fl_cd_images; *p; ++p) {
            std::filesystem::path path(*p);
            if (path.is_relative()) path = std::filesystem::path(g_game_dir) / path;
            g_images.push_back(path.string());
        }
    }
    if (g_images.empty()) return;
    for (size_t i = 0; i < g_images.size(); ++i) {
        if (g_reader.Open(g_images[i])) {
            g_current = i;
            g_mounted = true;
            std::fprintf(stderr, "flatlift: D: disc %zu/%zu %s (label \"%s\")\n", i + 1, g_images.size(),
                         g_images[i].c_str(), g_reader.GetVolumeLabel().c_str());
            return;
        }
        std::fprintf(stderr, "flatlift: cannot read CD image %s\n", g_images[i].c_str());
    }
}

void ensure_init() { std::call_once(g_once, init); }

std::string disc_path(const char *path) {
    std::string p = path ? path : "";
    return p;
}

} // namespace

extern "C" {

int cd_image_mounted(void) {
    ensure_init();
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_mounted;
}

uint32_t cd_generation(void) { return g_generation.load(std::memory_order_acquire); }
int cd_swap_status(void) { return g_swapStatus.load(std::memory_order_acquire); }
int cd_image_count(void) {
    ensure_init();
    std::lock_guard<std::mutex> lock(g_mutex);
    return (int)g_images.size();
}
int cd_image_info(int index, char *path, size_t cap) {
    ensure_init();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (index < 0 || (size_t)index >= g_images.size()) return -1;
    if (path && cap) std::snprintf(path, cap, "%s", g_images[(size_t)index].c_str());
    return g_mounted && g_current == (size_t)index;
}
int cd_add_image(const char *path) {
    ensure_init();
    if (!path || !*path) return -1;
    IsoReader candidate;
    if (!candidate.Open(path)) return -1;
    std::lock_guard<std::mutex> lock(g_mutex);
    std::error_code ec;
    const auto normalized = std::filesystem::weakly_canonical(path, ec).string();
    for (size_t i = 0; i < g_images.size(); ++i) {
        if (std::filesystem::weakly_canonical(g_images[i], ec).string() == normalized) return (int)i;
    }
    g_images.push_back(path);
    return (int)g_images.size() - 1;
}
int cd_request_disc(int index) {
    ensure_init();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (index < 0 || (size_t)index >= g_images.size()) return 0;
    g_swapStatus.store(1, std::memory_order_release);
    if (g_wanted.exchange(index, std::memory_order_acq_rel) < 0)
        __atomic_add_fetch(&rn_checkpoint_work, 1u, __ATOMIC_RELEASE);
    return 1;
}

void cd_request_next_disc(void) {
    ensure_init();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_images.size() < 2) {
        std::fprintf(stderr, "flatlift: Ctrl+Shift+D: only %zu CD image(s) mounted\n", g_images.size());
        return;
    }
    const int base = g_wanted.load() >= 0 ? g_wanted.load() : (int)g_current;
    g_swapStatus.store(1, std::memory_order_release);
    if (g_wanted.exchange((base + 1) % (int)g_images.size(), std::memory_order_acq_rel) < 0)
        __atomic_add_fetch(&rn_checkpoint_work, 1u, __ATOMIC_RELEASE);
}

/* Guest thread: apply a requested disc change. */
void cd_poll(Ctx *c) {
    if (g_wanted.load(std::memory_order_acquire) < 0) return;
    size_t next;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const int wanted = g_wanted.exchange(-1);
        if (wanted >= 0) __atomic_sub_fetch(&rn_checkpoint_work, 1u, __ATOMIC_RELEASE);
        if (wanted < 0 || (size_t)wanted >= g_images.size()) return;
        if (g_mounted && (size_t)wanted == g_current) { g_swapStatus.store(2); return; }
        IsoReader candidate;
        if (!candidate.Open(g_images[(size_t)wanted])) {
            std::fprintf(stderr, "flatlift: could not load disc %s\n", g_images[(size_t)wanted].c_str());
            g_swapStatus.store(-1, std::memory_order_release);
            return;
        }
        g_reader.Swap(candidate);
        g_current = next = (size_t)wanted;
        g_mounted = true;
        g_generation.fetch_add(1, std::memory_order_acq_rel);
        g_swapStatus.store(2, std::memory_order_release);
    }
    std::fprintf(stderr, "flatlift: D: disc %zu/%zu %s (label \"%s\")\n", next + 1, g_images.size(),
                 g_images[next].c_str(), cd_label());
    if (fl_user32_media_changed) {
        fl_user32_media_changed(c, 0);
        fl_user32_media_changed(c, 1);
    }
}

/* path is inside the disc ("\\SETUP\\FILE.DLL", "" for the root). */
int cd_lookup(const char *path, uint32_t *extent, uint32_t *size, int *is_dir) {
    ensure_init();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_mounted) return 0;
    IsoReader::Entry e;
    if (!g_reader.GetEntry(disc_path(path), e)) return 0;
    *extent = e.extent;
    *size = e.size;
    *is_dir = e.isDirectory;
    return 1;
}

uint32_t cd_read(uint32_t extent, uint64_t offset, void *buf, uint32_t n) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_mounted || offset > 0xffffffffull) return 0;
    return (uint32_t)g_reader.Read(extent, (uint32_t)offset, buf, n);
}

int cd_list(const char *path, void (*cb)(void *ctx, const char *name, uint32_t size, int is_dir), void *ctx) {
    ensure_init();
    std::vector<IsoReader::Entry> entries;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_mounted) return 0;
        IsoReader::Entry dir;
        if (!g_reader.GetEntry(disc_path(path), dir) || !dir.isDirectory) return 0;
        entries = g_reader.ListDirectory(disc_path(path));
    }
    for (const auto &e : entries) cb(ctx, e.name.c_str(), e.size, e.isDirectory);
    return 1;
}

const char *cd_label(void) {
    static thread_local std::string label;
    std::lock_guard<std::mutex> lock(g_mutex);
    label = g_mounted ? g_reader.GetVolumeLabel() : std::string();
    return label.c_str();
}

uint64_t cd_volume_bytes(void) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_mounted) return 0;
    std::error_code ec;
    const uint64_t bytes = std::filesystem::file_size(g_images[g_current], ec);
    return ec ? 0 : bytes;
}

} // extern "C"
