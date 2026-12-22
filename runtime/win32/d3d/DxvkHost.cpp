// Host DXVK library loading and the single SDL window DXVK presents into.
#include "DxvkHost.h"
#include "compat.hpp"
#include "GuestCom.h"
#include "../ddraw/present.hpp"
#ifdef _WIN32
#include "host/host_platform.h"
#define FL_SETENV(k, v) SDL_setenv_unsafe((k), (v), 0)
#else
#include <dlfcn.h>
#define FL_SETENV(k, v) setenv((k), (v), 0)
#endif
#include <mutex>
#include <atomic>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace User32 {
extern SDL_Window* s_window;
extern std::atomic<bool> s_externalVulkanActive;
extern bool s_vkDesktopPresent;
extern std::mutex s_vulkanPresentMutex;
}

namespace DxvkHost {
namespace {

struct Library { bool tried = false; void* handle = nullptr; };
std::mutex g_libMutex;
Library g_d3d9, g_d3d8;
std::mutex g_deviceMutex;
std::set<void*> g_liveDevices;
int g_pendingDevices = 0;

bool FileExists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0;
}

std::string ExeDir() {
#ifdef _WIN32
    return fl_host_exe_dir();
#else
    char path[1024];
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n <= 0) return ".";
    path[n] = 0;
    char* slash = strrchr(path, '/');
    if (!slash) return ".";
    *slash = 0;
    return path;
#endif
}

std::string LibraryPath(Api api) {
    const char* env = getenv("FL_DXVK_PATH");
    if (env && *env) return env;
#ifdef _WIN32
    // A DXVK build of d3d9.dll beside the game wins; otherwise the system's.
    const char* name = api == Api::D3D9 ? "d3d9.dll" : "d3d8.dll";
    const std::string dir = ExeDir();
    for (const std::string& candidate : {dir + "/" + name, dir + "/dxvk/" + name})
        if (FileExists(candidate)) return candidate;
    return name;
#else
    const char* name = api == Api::D3D9 ? "libdxvk_d3d9.so" : "libdxvk_d3d8.so";
    const std::string dir = ExeDir();
    const std::string local = dir + "/" + name;
    if (FileExists(local)) return local;
    const std::string dxvksub = dir + "/dxvk/" + name;
    if (FileExists(dxvksub)) return dxvksub;
    const char* root = getenv("FLATLIFT_ROOT");
    if (root && *root) {
        const std::string built = std::string(root) + "/build/dxvk-out/" + name;
        if (FileExists(built)) return built;
    }
    return local;
#endif
}

void* Load(Api api) {
    Library& lib = api == Api::D3D9 ? g_d3d9 : g_d3d8;
    if (lib.tried) return lib.handle;
    lib.tried = true;
    if (api == Api::D3D8) {
        if (!Load(Api::D3D9)) return nullptr;
    }
#ifndef _WIN32
    FL_SETENV("DXVK_WSI_DRIVER", "SDL3");
#endif
    const std::string exePath = DxvkBridge::GuestExePath();
    if (!exePath.empty()) FL_SETENV("DXVK_EXE_PATH", exePath.c_str());
    if (g_game_dir[0] && strcmp(g_game_dir, ".") != 0) {
        const std::string gameConf = std::string(g_game_dir) + "/dxvk.conf";
        if (FileExists(gameConf)) FL_SETENV("DXVK_CONFIG_FILE", gameConf.c_str());
    }
    const std::string path = LibraryPath(api);
#ifdef _WIN32
    lib.handle = fl_host_dlopen(path.c_str());
    if (!lib.handle) {
        LOG_ERROR << "[D3D9] LoadLibrary " << path << ": " << fl_host_dlerror() << std::endl;
        return nullptr;
    }
#else
    if (!FileExists(path)) {
        LOG_ERROR << "[DXVK] " << path << " not found" << std::endl;
        return nullptr;
    }
    lib.handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib.handle) {
        LOG_ERROR << "[DXVK] dlopen: " << dlerror() << std::endl;
        return nullptr;
    }
#endif
    LOG_INFO << "[DXVK] Loaded " << path << std::endl;
    return lib.handle;
}

} // namespace

void* GetProc(Api api, const char* name) {
    std::lock_guard<std::mutex> lock(g_libMutex);
    void* lib = Load(api);
    if (!lib) return nullptr;
#ifdef _WIN32
    void* fn = fl_host_dlsym(lib, name);
#else
    void* fn = dlsym(lib, name);
#endif
    if (!fn) LOG_ERROR << "[DXVK] Missing export " << name << std::endl;
    return fn;
}

void BeginInstanceCreation() {}
void EndInstanceCreation() {}

bool IsInstalled(Api api) {
#ifdef _WIN32
    (void)api;
    return true; // Windows always has d3d9.dll
#else
    return FileExists(LibraryPath(api));
#endif
}

void* HostWindow() {
#ifdef _WIN32
    // Native d3d9 wants the HWND.
    if (!User32::s_window) return nullptr;
    return SDL_GetPointerProperty(SDL_GetWindowProperties(User32::s_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#else
    return (void*)User32::s_window;
#endif
}

void OnModeChange(uint32_t width, uint32_t height) {
    if (!width || !height) return;
    if (User32::s_window) {
        int curW = 0, curH = 0;
        SDL_GetWindowSize(User32::s_window, &curW, &curH);
        if (curW != (int)width || curH != (int)height)
            SDL_SetWindowSize(User32::s_window, (int)width, (int)height);
    }
}

void BeginDevice(uint32_t width, uint32_t height) {
    {
        std::lock_guard<std::mutex> lock(g_deviceMutex);
        if (g_liveDevices.empty() && g_pendingDevices == 0) {
            std::lock_guard<std::mutex> presentLock(User32::s_vulkanPresentMutex);
            User32::s_externalVulkanActive = true;
            // Stop in-flight desktop presentation and release its swapchain
            // before DXVK takes ownership of the same native window.
            DDraw::ShutdownDirectDrawRendering();
            User32::s_vkDesktopPresent = false;
        }
        ++g_pendingDevices;
    }
    OnModeChange(width, height);
}

void AbortDevice() {
    std::lock_guard<std::mutex> lock(g_deviceMutex);
    if (--g_pendingDevices == 0 && g_liveDevices.empty()) {
        std::lock_guard<std::mutex> presentLock(User32::s_vulkanPresentMutex);
        User32::s_externalVulkanActive = false;
    }
}

void DeviceCreated(void* hostDevice) {
    std::lock_guard<std::mutex> lock(g_deviceMutex);
    --g_pendingDevices;
    g_liveDevices.insert(hostDevice);
}

void OnDeviceDestroyed(void* hostDevice) {
    std::lock_guard<std::mutex> lock(g_deviceMutex);
    if (g_liveDevices.erase(hostDevice) && g_liveDevices.empty() && g_pendingDevices == 0) {
        std::lock_guard<std::mutex> presentLock(User32::s_vulkanPresentMutex);
        User32::s_externalVulkanActive = false;
    }
}

} // namespace DxvkHost
