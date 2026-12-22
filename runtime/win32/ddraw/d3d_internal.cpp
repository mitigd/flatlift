#include <atomic>
#include <SDL3/SDL.h>
#include "d3d_internal.h"
#include "sphere_visibility.h"
#include "ddraw_interfaces.h"
#include "host.h"
#include "diagnostics/log.h"
#include <vulkan/vulkan.h>
#include "vulkan/VulkanBridge.h"
#include "../../presentation/VulkanPresenter.h"
#include "d3d_msaa.h"
#include "d3d_gpublt.h"
#include "shaders/d3d7_process_comp.h"
#include "surface_main.h"
#include <iostream>
#include <algorithm>
#include <tuple>
#include <cmath>
#include <set>
#include <chrono> // FL_PERF
#include "diagnostics/PerfCounters.h"
#include "diagnostics/ApiTrapHook.h"
#include <cstdlib>
namespace { // FL_PERF
using PerfClock = std::chrono::steady_clock;
struct PerfStats {
    PerfClock::time_point windowStart = PerfClock::now(), sceneBegin, lastEnd;
    double drawMs = 0, sceneMs = 0, outsideMs = 0, submitMs = 0, cleanupMs = 0, readbackMs = 0, writebackMs = 0, uploadMs = 0, submitCallMs = 0, midSubmitMs = 0;
    double beginWaitMs = 0, beginColorMs = 0, beginDepthMs = 0, beginSetupMs = 0;
    double sceneFenceWaitMs = 0, lightingMs = 0, unpackMs = 0, stateMs = 0, cmdMs = 0;
    uint64_t frames = 0, draws = 0, uploads = 0, verts = 0, spheres = 0, culledSpheres = 0, midSubmits = 0;
    uint64_t scenes = 0, transformedVerts = 0, gpuTnlDraws = 0, directFlips = 0, uploadBytes = 0, readbacks = 0, readbackBytes = 0, rtAccesses = 0, sceneFenceWaits = 0;
    uint64_t textureUploadSubmits = 0, textureUploadWaits = 0;
    uint64_t gpuBlts = 0, gpuBltFallbacks = 0; // Blts into a GPU-resident target: recorded / CPU path
    double textureUploadWaitMs = 0;
} g_perf;
double MsSince(PerfClock::time_point t) { return std::chrono::duration<double, std::milli>(PerfClock::now() - t).count(); }
// Times a scope only under FL_PERF=1, so the instrumentation is free otherwise.
struct PerfScope {
    double& acc;
    PerfClock::time_point t;
    explicit PerfScope(double& a) : acc(a) { if (PerfReportEnabled()) t = PerfClock::now(); }
    ~PerfScope() { if (PerfReportEnabled()) acc += MsSince(t); }
};
void PerfMaybeReport() {
    if (!PerfReportEnabled()) return;
    double win = MsSince(g_perf.windowStart);
    if (win < 2000) return;
    auto f = g_perf.frames ? (double)g_perf.frames : 1.0;
    std::cerr << "[PERF] fps=" << (g_perf.frames * 1000.0 / win) << " draws/f=" << g_perf.draws / f << " verts/f=" << g_perf.verts / f
              << " tverts/f=" << g_perf.transformedVerts / f << " gpuTnlDraws/f=" << g_perf.gpuTnlDraws / f
              << " directFlips/f=" << g_perf.directFlips / f << " scenes/f=" << g_perf.scenes / f
              << " gpuBlts/f=" << g_perf.gpuBlts / f << " gpuBltFallbacks/f=" << g_perf.gpuBltFallbacks / f
              << " uploadKiB/f=" << g_perf.uploadBytes / (1024.0 * f)
              << " readbacks/f=" << g_perf.readbacks / f << " readbackKiB/f=" << g_perf.readbackBytes / (1024.0 * f)
              << " rtAccess/f=" << g_perf.rtAccesses / f << " sceneFenceWaits/f=" << g_perf.sceneFenceWaits / f
              << " queueIdleWaits/f=" << g_enginePerf.queueIdleWaits.exchange(0) / f
              << " textureUploadSubmits/f=" << g_perf.textureUploadSubmits / f
              << " textureUploadWaits/f=" << g_perf.textureUploadWaits / f
              << " textureUploadWaitMs/f=" << g_perf.textureUploadWaitMs / f
              << " | per frame ms: outside=" << g_perf.outsideMs / f << " scene=" << g_perf.sceneMs / f
              << " (drawHost=" << g_perf.drawMs / f << " [light=" << g_perf.lightingMs / f << " unpack=" << g_perf.unpackMs / f
              << " state=" << g_perf.stateMs / f << " cmd=" << g_perf.cmdMs / f << "]"
              << " upload=" << g_perf.uploadMs / f << " n=" << g_perf.uploads / f << ")"
              << " submit=" << g_perf.submitMs / f << " (vkQueueSubmit=" << g_perf.submitCallMs / f << ") cleanup=" << g_perf.cleanupMs / f
              << " sceneFenceWait=" << g_perf.sceneFenceWaitMs / f
              << " midSubmitWait=" << g_perf.midSubmitMs / f << " n=" << g_perf.midSubmits / f
              << " readback=" << g_perf.readbackMs / f << " writeback=" << g_perf.writebackMs / f
              << " | begin/f: wait=" << g_perf.beginWaitMs / f
              << " color=" << g_perf.beginColorMs / f << " depth=" << g_perf.beginDepthMs / f
              << " setup=" << g_perf.beginSetupMs / f
              << " spheres/f=" << g_perf.spheres / f << " culled/f=" << g_perf.culledSpheres / f
              << " | engine/f: guest=" << g_enginePerf.guestNs.exchange(0) / 1e6 / f
              << "ms apiHost=" << g_enginePerf.trapNs.exchange(0) / 1e6 / f
              << "ms traps=" << g_enginePerf.traps.exchange(0) / f
              << " exits=" << g_enginePerf.exits.exchange(0) / f
              << " | flip/f: wait=" << g_enginePerf.flipWaitNs.exchange(0) / 1e6 / f
              << " copy=" << g_enginePerf.flipCopyNs.exchange(0) / 1e6 / f
              << " present=" << g_enginePerf.flipPresentNs.exchange(0) / 1e6 / f
              << " convert=" << g_enginePerf.presentConvertNs.exchange(0) / 1e6 / f
              << " | wb/f: readback=" << g_enginePerf.wbReadbackNs.exchange(0) / 1e6 / f
              << " convert=" << g_enginePerf.wbConvertNs.exchange(0) / 1e6 / f
              << " snapshot=" << g_enginePerf.wbSnapshotNs.exchange(0) / 1e6 / f << std::endl;
    PerfStats fresh; fresh.lastEnd = g_perf.lastEnd; g_perf = fresh;
}
}
#include <cstring>
#include <mutex>
#include <cstdio>
#include <filesystem>

extern VulkanPresenter g_vulkanPresenter; // defined in render.cpp (global scope)

namespace DDraw {

Guest* D3DInternal::s_engine = nullptr;
std::map<uint32_t, D3DDeviceState*> D3DInternal::s_devices;

// Helper: read D3D7 device addr stored at self+4 (used by d3ddev_v2 and d3ddev_v3)
uint32_t GetD3D7DeviceAddr(void* self) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 0;
    return engine->Read32((uint32_t)(uintptr_t)self + 4);
}

// --- Device identity and lifetime ---
// One reference count per device (keyed by its D3D7 core object), shared by
// every version view and IUnknown. Which versions a device answers depends on
// the interface that created it: IDirect3D7 -> Device7 only; IDirect3D3 ->
// Device3, 2, 1; IDirect3D2 -> Device2, 1 (ddraw tests device_qi). A DX3
// device made by QueryInterface on a surface is part of that surface: its
// QueryInterface and count are the surface's IDirectDrawSurface ones.
namespace {
struct DeviceRec {
    int created = 7;
    uint32_t refs = 0;
    uint32_t surface = 0; // DX3 device: the surface it belongs to
};
std::map<uint32_t, DeviceRec> s_deviceRecs;
std::mutex s_deviceRecMutex;

uint32_t DeviceCore(void* self, int version) {
    return version == 7 ? (uint32_t)(uintptr_t)self : GetD3D7DeviceAddr(self);
}
} // namespace

void RegisterDeviceIdentity(uint32_t d3d7, int createdVersion, uint32_t surface) {
    std::lock_guard<std::mutex> lock(s_deviceRecMutex);
    DeviceRec& r = s_deviceRecs[d3d7];
    r.created = createdVersion;
    r.refs = surface ? 0 : 1; // a DX3 device counts on its surface
    r.surface = surface;
}

int DeviceCreatedVersion(uint32_t d3d7) {
    std::lock_guard<std::mutex> lock(s_deviceRecMutex);
    auto it = s_deviceRecs.find(d3d7);
    return it != s_deviceRecs.end() ? it->second.created : 7;
}

uint32_t DeviceAddRef(void* self, int version) {
    uint32_t surface = 0;
    {
        std::lock_guard<std::mutex> lock(s_deviceRecMutex);
        auto it = s_deviceRecs.find(DeviceCore(self, version));
        if (it == s_deviceRecs.end()) return Host::MyDD_AddRef(self);
        if (!it->second.surface) return ++it->second.refs;
        surface = it->second.surface;
    }
    return DDrawSurfaceInternal::SurfaceAddRef(DDrawSurfaceInternal::InterfaceFor(surface, 1));
}

uint32_t DeviceRelease(void* self, int version) {
    uint32_t surface = 0;
    uint32_t rtToRelease = 0;
    uint32_t rem = 0;
    uint32_t goneDevice = 0;
    int goneVersion = 7;
    {
        std::lock_guard<std::mutex> lock(s_deviceRecMutex);
        auto it = s_deviceRecs.find(DeviceCore(self, version));
        if (it == s_deviceRecs.end()) return Host::MyDD_Release(self);
        if (!it->second.surface) {
            if (it->second.refs == 0) return 0;
            rem = --it->second.refs;
            if (rem == 0) {
                goneDevice = it->first;
                goneVersion = it->second.created;
                if (D3DDeviceState* st = D3DInternal::GetDeviceState(it->first)) {
                    rtToRelease = st->renderTargetIfaceUnowned ? 0 : st->renderTargetIface;
                    st->renderTargetIface = 0;
                    st->renderTargetIfaceUnowned = false;
                    st->renderTargetAddr = 0;
                }
            }
        } else {
            surface = it->second.surface;
        }
    }
    if (rtToRelease) DDraw::DDrawSurfaceInternal::SurfaceRelease(rtToRelease);
    if (goneDevice) DeviceReleaseViewports(goneDevice, goneVersion);
    if (!surface) return rem;
    return DDrawSurfaceInternal::SurfaceRelease(DDrawSurfaceInternal::InterfaceFor(surface, 1));
}

// IDirect3DDevice, 2 and 3 are views of one D3D7 device (self+4). A device
// answers IUnknown and its own IID with itself, and the other legacy IIDs with
// a view of the same D3D7 device, created once and reused. King's Quest 8 QIs
// its Device2 for IID_IDirect3DDevice2 before texture setup.
int DeviceQueryInterface(void* self, void* riid, void** ppvObj, int version) {
    static const uint8_t kIUnknown[16] = {0,0,0,0, 0,0, 0,0, 0xC0,0,0,0,0,0,0,0x46};
    static const uint8_t kIids[4][16] = {
        {0x00,0x88,0x10,0x64, 0x7D,0x95, 0xD0,0x11, 0x89,0xAB,0x00,0xA0,0xC9,0x05,0x41,0x29}, // Device
        {0x01,0x15,0x28,0x93, 0xF8,0x8C, 0xD0,0x11, 0x89,0xAB,0x00,0xA0,0xC9,0x05,0x41,0x29}, // Device2
        {0x60,0x3B,0xAB,0xB0, 0xD7,0x33, 0xD1,0x11, 0xA9,0x81,0x00,0xC0,0x4F,0xD7,0xB1,0x74}, // Device3
        {0x79,0x9E,0x04,0xF5, 0x61,0x48, 0xD2,0x11, 0xA4,0x07,0x00,0xA0,0xC9,0x06,0x29,0xA8}, // Device7
    };
    static std::mutex s_viewMutex;
    static std::map<std::pair<uint32_t, int>, uint32_t> s_views; // (D3D7 dev, version) -> view

    Guest* engine = Host::GetEngine();
    const uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    const uint32_t ppvAddr = (uint32_t)(uintptr_t)ppvObj;
    const uint8_t* iid = engine && riid ? engine->GetPointer((uint32_t)(uintptr_t)riid) : nullptr;
    if (!iid || !ppvAddr) return 0x80004003; // E_POINTER

    DeviceRec rec;
    bool known = false;
    {
        std::lock_guard<std::mutex> lock(s_deviceRecMutex);
        auto it = s_deviceRecs.find(DeviceCore(self, version));
        if (it != s_deviceRecs.end()) { rec = it->second; known = true; }
    }
    // A DX3 device answers as its surface does.
    if (known && rec.surface)
        return Host::MyDDS_QueryInterface((void*)(uintptr_t)DDrawSurfaceInternal::InterfaceFor(rec.surface, 1), riid, ppvObj);

    int want = -1;
    for (int v = 0; v < 4; v++)
        if (std::memcmp(iid, kIids[v], 16) == 0) want = v == 3 ? 7 : v + 1;
    if (std::memcmp(iid, kIUnknown, 16) == 0) want = version;
    if (known) {
        const bool allowed = rec.created == 7 ? want == 7
                           : rec.created == 3 ? (want >= 1 && want <= 3)
                           : (want == 1 || want == 2);
        if (!allowed) {
            engine->Write32(ppvAddr, 0);
            return 0x80004002; // E_NOINTERFACE
        }
    }
    if (want == version) {
        engine->Write32(ppvAddr, selfAddr);
        DeviceAddRef(self, version);
        return 0;
    }
    // A DX3 device is an interface of its render target surface, so it answers
    // the surface IIDs with that surface (ddraw1.c test_coop_level_d3d_state).
    static const uint8_t kSurfaceIids[3][16] = {
        {0x81,0xDB,0x14,0x6C, 0x33,0xA7, 0xCE,0x11, 0xA5,0x21,0x00,0x20,0xAF,0x0B,0xE5,0x60}, // IDirectDrawSurface
        {0x85,0x58,0x80,0x57, 0xEC,0x6E, 0xCF,0x11, 0x94,0x41,0xA8,0x23,0x03,0xC1,0x0E,0x27}, // IDirectDrawSurface2
        {0x00,0x4E,0x04,0xDA, 0xB2,0x69, 0xD0,0x11, 0xA1,0xD5,0x00,0xAA,0x00,0xB8,0xDF,0xBB}, // IDirectDrawSurface3
    };
    if (version == 1) {
        for (const auto& s : kSurfaceIids) {
            if (std::memcmp(iid, s, 16) != 0) continue;
            D3DDeviceState* state = D3DInternal::GetDeviceState(GetD3D7DeviceAddr(self));
            if (!state || !state->renderTargetAddr) break;
            return Host::MyDDS_QueryInterface((void*)(uintptr_t)state->renderTargetAddr, riid, ppvObj);
        }
    }
    // Legacy views only: the D3D7 device is not reachable from Device1-3.
    if (version == 7 || (want != 1 && want != 2 && want != 3))
        return Host::MyDD_QueryInterface(self, riid, ppvObj);

    const uint32_t d3d7 = GetD3D7DeviceAddr(self);
    uint32_t view = 0;
    {
        std::lock_guard<std::mutex> lock(s_viewMutex);
        if (d3d7) s_views.emplace(std::make_pair(d3d7, version), selfAddr);
        auto it = d3d7 ? s_views.find({d3d7, want}) : s_views.end();
        if (it != s_views.end()) {
            view = it->second;
        } else {
            view = Host::AllocateGuest(24);
            if (want == 1) CreateIDirect3DDeviceV1(view, d3d7);
            else if (want == 2) CreateIDirect3DDeviceV2(view, d3d7);
            else CreateIDirect3DDeviceV3(view, d3d7);
            if (d3d7) s_views[{d3d7, want}] = view;
        }
    }
    LOG_INFO << "[D3D] Device" << version << " QI -> Device" << want << " view 0x" << std::hex << view
             << " (D3D7=0x" << d3d7 << ")" << std::dec << std::endl;
    engine->Write32(ppvAddr, view);
    DeviceAddRef((void*)(uintptr_t)view, want);
    return 0;
}

void D3DInternal::Initialize(Guest* engine) {
    s_engine = engine;
}

D3DDeviceState::~D3DDeviceState() {
    VkDevice device = VulkanBridge::Get().GetDevice();
    D3DGpuBltImpl::Destroy(this); // waits for its 2D pass, which draws into offscreenImage
    if (device != nullptr) {
        // A scene can be discarded after submitting texture uploads, so its
        // fence alone does not cover every upload at device destruction.
        for (auto& upload : textureUploads) {
            if (upload.pending) vkWaitForFences(device, 1, &upload.fence, VK_TRUE, UINT64_MAX);
            if (upload.mapped) vkUnmapMemory(device, upload.memory);
            if (upload.buffer) vkDestroyBuffer(device, upload.buffer, nullptr);
            if (upload.memory) vkFreeMemory(device, upload.memory, nullptr);
            if (upload.fence) vkDestroyFence(device, upload.fence, nullptr);
        }
        if (textureUploadPool) vkDestroyCommandPool(device, textureUploadPool, nullptr);
        if (scenePending && sceneFence != nullptr)
            vkWaitForFences(device, 1, &sceneFence, VK_TRUE, UINT64_MAX);
        if (sceneFence != nullptr)
            vkDestroyFence(device, sceneFence, nullptr);
        if (descSetLayout != nullptr) {
            vkDestroyDescriptorSetLayout(device, descSetLayout, nullptr);
        }
        if (descPool != nullptr) {
            vkDestroyDescriptorPool(device, descPool, nullptr);
        }
        for (VkDescriptorPool pool : extraDescPools) vkDestroyDescriptorPool(device, pool, nullptr);
        if (sampler != nullptr) {
            vkDestroySampler(device, sampler, nullptr);
        }
        for (VkSampler variant : samplerVariants) {
            if (variant != nullptr) vkDestroySampler(device, variant, nullptr);
        }
        if (graphicsPipeline != nullptr) vkDestroyPipeline(device, graphicsPipeline, nullptr);
        for (auto& pair : tnlPipelineVariants) {
            if (pair.second != nullptr) vkDestroyPipeline(device, pair.second, nullptr);
        }
        if (tnlPool != nullptr) vkDestroyDescriptorPool(device, tnlPool, nullptr);
        if (tnlSetLayout != nullptr) vkDestroyDescriptorSetLayout(device, tnlSetLayout, nullptr);
        if (tnlBuffer != nullptr) {
            vkUnmapMemory(device, tnlMemory);
            vkDestroyBuffer(device, tnlBuffer, nullptr);
            vkFreeMemory(device, tnlMemory, nullptr);
        }
        for (auto& pending : pendingCleanup) {
            vkDestroyBuffer(device, pending.first, nullptr);
            vkFreeMemory(device, pending.second, nullptr);
        }
        if (streamBuffer != nullptr) {
            vkUnmapMemory(device, streamMemory);
            vkDestroyBuffer(device, streamBuffer, nullptr);
            vkFreeMemory(device, streamMemory, nullptr);
        }
        for (auto& pair : pipelineVariants) {
            if (pair.second != nullptr) vkDestroyPipeline(device, pair.second, nullptr);
        }
        for (auto& tex : retiredTextures) {
            if (tex.view != nullptr) vkDestroyImageView(device, tex.view, nullptr);
            if (tex.image != nullptr) vkDestroyImage(device, tex.image, nullptr);
            if (tex.memory != nullptr) vkFreeMemory(device, tex.memory, nullptr);
        }
        for (auto& pair : textureCache) {
            if (pair.second.view != nullptr) vkDestroyImageView(device, pair.second.view, nullptr);
            if (pair.second.image != nullptr) vkDestroyImage(device, pair.second.image, nullptr);
            if (pair.second.memory != nullptr) vkFreeMemory(device, pair.second.memory, nullptr);
        }
        for (auto& tex : freeTextureImages) {
            if (tex.view != nullptr) vkDestroyImageView(device, tex.view, nullptr);
            if (tex.image != nullptr) vkDestroyImage(device, tex.image, nullptr);
            if (tex.memory != nullptr) vkFreeMemory(device, tex.memory, nullptr);
        }
    }
}

static void DestroyRetiredTextures(D3DDeviceState* state);
static void ReplenishTexturePool(D3DDeviceState* state);

// Scenes finish in about a millisecond; polling briefly skips the futex sleep/wake
// latency of a blocking wait. Falls back to the blocking wait.
static VkResult WaitFenceSpin(VkDevice device, VkFence fence) {
    VkResult result = VK_NOT_READY;
    const auto spinStart = PerfClock::now();
    do {
        result = vkGetFenceStatus(device, fence);
    } while (result == VK_NOT_READY && MsSince(spinStart) < 0.25);
    if (result == VK_NOT_READY) result = vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
    return result;
}

// Waits for the scene EndScene submitted (if any) and frees what it used.
static bool GrowTargetImages(D3DDeviceState* state, uint32_t w, uint32_t h);
// FL_PERF: stage times of the current OnRenderTargetAccess, for its slow-call line.
struct RtAccessPerf {
    uint64_t gpuBltWait = 0, fenceWait = 0, readback = 0, convert = 0;
    uint64_t sceneAgeNs = 0, sceneDraws = 0; // the waited scene: time since submit, draws
};
static RtAccessPerf s_rtAccessPerf;
// FL_PERF: when the newest scene was submitted, and how many draws it held, so a slow
// fence wait tells a heavy scene (just submitted) from one stuck behind other work.
static uint64_t s_lastSceneSubmitNs = 0;
static uint64_t s_lastSceneDraws = 0, s_drawsAtSceneSubmit = 0;

static bool WaitForScene(D3DDeviceState* state) {
    // Blts recorded into the target since the scene (2D pass): submitted after it, so
    // waiting for them also covers it. Everything that waits for the scene before
    // reading or reusing the target (BeginScene, CPU access, resizes) comes through here.
    uint64_t t0 = PerfNowNs();
    if (state->gpuBlt && !D3DGpuBltImpl::Wait(state)) return false;
    s_rtAccessPerf.gpuBltWait += PerfNowNs() - t0;
    if (!state->scenePending) return true;
    s_rtAccessPerf.sceneAgeNs = s_lastSceneSubmitNs ? PerfNowNs() - s_lastSceneSubmitNs : 0;
    s_rtAccessPerf.sceneDraws = s_lastSceneDraws;
    g_perf.sceneFenceWaits++;
    VkDevice device = VulkanBridge::Get().GetDevice();
    const auto waitStart = PerfClock::now();
    t0 = PerfNowNs();
    const VkResult waitResult = WaitFenceSpin(device, state->sceneFence);
    s_rtAccessPerf.fenceWait += PerfNowNs() - t0;
    g_perf.sceneFenceWaitMs += MsSince(waitStart);
    if (waitResult != VK_SUCCESS) {
        std::cerr << "[D3DInternal] Scene fence wait failed VkResult=" << (int)waitResult << std::endl;
        return false;
    }
    state->scenePending = false;
    for (auto& pending : state->pendingCleanup) {
        vkDestroyBuffer(device, pending.first, nullptr);
        vkFreeMemory(device, pending.second, nullptr);
    }
    state->pendingCleanup.clear();
    DestroyRetiredTextures(state);
    ReplenishTexturePool(state);
    return true;
}

// FL_D3D_DEFER_WB=0: EndScene waits and writes the frame to guest memory at once
// (the pre-port behaviour) instead of leaving it on the GPU until the CPU reads it.
static bool DeferredWritebackEnabled() {
    static const bool enabled = [] {
        const char* v = std::getenv("FL_D3D_DEFER_WB");
        return !(v && v[0] == '0');
    }();
    return enabled;
}

static void RecordClear(D3DDeviceState* state, uint32_t flags, uint32_t color, float z,
                        const std::vector<VkClearRect>& clearRects);

// A new command buffer / render pass starts with nothing bound.
static void ResetBoundState(D3DDeviceState* state) {
    state->boundPipeline = nullptr;
    state->boundDescSet = nullptr;
    state->boundDescSet1 = nullptr;
    state->boundDescSet2 = nullptr;
    state->boundScissorValid = false;
    state->boundPushValid = false;
    state->tnlBoundOffset = UINT32_MAX;
}

static void ReplayRing(D3DDeviceState* state);
static void EnsureCommandRing(D3DDeviceState* state);

// Every host entry into a device comes through here, so this is where the
// state the inline stubs wrote (and any queued work) reaches replayState.
D3DDeviceState* D3DInternal::GetDeviceState(uint32_t deviceAddr) {
    auto it = s_devices.find(deviceAddr);
    if (it == s_devices.end()) return nullptr;
    D3DDeviceState* state = it->second;
    if (!state->replaying && state->gs) {
        if (state->gs->ringBase) {
            if (state->gs->ringWrite) ReplayRing(state);
        } else {
            state->PullStateFromGuest();
        }
    }
    return state;
}

void D3DInternal::RegisterDevice(uint32_t deviceAddr, D3DDeviceState* state) {
    s_devices[deviceAddr] = state;
}

bool D3DInternal::HasActiveDevice() {
    return !s_devices.empty();
}

static uint32_t D3D7EnumRetTrap(uint32_t result) {
    LOG_INFO << "[D3DInternal] EnumDevices Callback returned " << result << std::endl;
    return 0; // S_OK;
}

struct LocalGuid {
    uint8_t bytes[16];
};

#pragma pack(push, 4)
struct LocalD3DPrimCaps {
    uint32_t dwSize;
    uint32_t dwMiscCaps;
    uint32_t dwRasterCaps;
    uint32_t dwZCmpCaps;
    uint32_t dwSrcBlendCaps;
    uint32_t dwDestBlendCaps;
    uint32_t dwAlphaCmpCaps;
    uint32_t dwShadeCaps;
    uint32_t dwTextureCaps;
    uint32_t dwTextureFilterCaps;
    uint32_t dwTextureBlendCaps;
    uint32_t dwTextureAddressCaps;
    uint32_t dwStippleWidth;
    uint32_t dwStippleHeight;
};

struct LocalD3DDeviceDesc7 {
    uint32_t dwDevCaps;
    LocalD3DPrimCaps dpcLineCaps;
    LocalD3DPrimCaps dpcTriCaps;
    uint32_t dwDeviceRenderBitDepth;
    uint32_t dwDeviceZBufferBitDepth;
    uint32_t dwMinTextureWidth;
    uint32_t dwMinTextureHeight;
    uint32_t dwMaxTextureWidth;
    uint32_t dwMaxTextureHeight;
    uint32_t dwMaxTextureRepeat;
    uint32_t dwMaxTextureAspectRatio;
    uint32_t dwMaxAnisotropy;
    float dvGuardBandLeft;
    float dvGuardBandTop;
    float dvGuardBandRight;
    float dvGuardBandBottom;
    float dvExtentsAdjust;
    uint32_t dwStencilCaps;
    uint32_t dwFVFCaps;
    uint32_t dwTextureOpCaps;
    uint16_t wMaxTextureBlendStages;
    uint16_t wMaxSimultaneousTextures;
    uint32_t dwMaxActiveLights;
    float dvMaxVertexW;
    LocalGuid deviceGUID;
    uint16_t wMaxUserClipPlanes;
    uint16_t wMaxVertexBlendMatrices;
    uint32_t dwVertexProcessingCaps;
    uint32_t dwReserved1;
    uint32_t dwReserved2;
    uint32_t dwReserved3;
    uint32_t dwReserved4;
};
#pragma pack(pop)

static_assert(sizeof(LocalD3DPrimCaps) == 56, "LocalD3DPrimCaps size mismatch");
static_assert(sizeof(LocalD3DDeviceDesc7) == 236, "LocalD3DDeviceDesc7 size mismatch");

static const uint8_t kGuidRgb[16] = {
    0x60,0x5C,0x66,0xA4, 0x73,0x26, 0xCF,0x11, 0xA3,0x1A,0x00,0xAA,0x00,0xB9,0x33,0x56
};
static const uint8_t kGuidHal[16] = {
    0xE0,0x3D,0xE6,0x84, 0xAA,0x46, 0xCF,0x11, 0x81,0x6F,0x00,0x00,0xC0,0x20,0x15,0x6E
};
static const uint8_t kGuidTnlHal[16] = {
    0x78,0x9E,0x04,0xF5, 0x61,0x48, 0xD2,0x11, 0xA4,0x07,0x00,0xA0,0xC9,0x06,0x29,0xA8
};

constexpr uint32_t kBaseDevCaps = 0x00020000 | 0x00000800 | 0x00000400 | 0x00000010 | 0x00000020 |
                                  0x00000001 | 0x00001000 | 0x00000200 | 0x00000040 | 0x00000080;
constexpr uint32_t kHalExtraCaps = 0x00080000 | 0x00002000 | 0x00008000;
constexpr uint32_t kTnlExtraCaps = kHalExtraCaps | 0x00010000;

static void ResolveDeviceCapsFromGuid(Guest* engine, uint32_t iidAddr, const uint8_t*& deviceGuid, uint32_t& devCaps) {
    deviceGuid = kGuidHal;
    devCaps = kBaseDevCaps | kHalExtraCaps;
    if (!engine || !iidAddr) return;

    uint8_t* iidPtr = engine->GetPointer(iidAddr);
    if (!iidPtr) return;

    // Ramp and MMX (IDirect3D/2 software devices) render like the RGB device.
    static const uint8_t kGuidRamp[16] = {0x20,0x6B,0x08,0xF2, 0x9F,0x25, 0xCF,0x11,
                                          0xA3,0x1A,0x00,0xAA,0x00,0xB9,0x33,0x56};
    static const uint8_t kGuidMmx[16] = {0xA1,0x49,0x19,0x88, 0xF3,0xD6, 0xD0,0x11,
                                         0x89,0xAB,0x00,0xA0,0xC9,0x05,0x41,0x29};
    if (std::memcmp(iidPtr, kGuidRgb, 16) == 0 || std::memcmp(iidPtr, kGuidRamp, 16) == 0 ||
        std::memcmp(iidPtr, kGuidMmx, 16) == 0) {
        deviceGuid = kGuidRgb;
        devCaps = kBaseDevCaps;
    } else if (std::memcmp(iidPtr, kGuidTnlHal, 16) == 0) {
        deviceGuid = kGuidTnlHal;
        devCaps = kBaseDevCaps | kTnlExtraCaps;
    } else if (std::memcmp(iidPtr, kGuidHal, 16) == 0) {
        deviceGuid = kGuidHal;
        devCaps = kBaseDevCaps | kHalExtraCaps;
    }
}

static void FillD3DDeviceDesc7Caps(Guest* engine, uint32_t capsAddr, bool forceMask,
                                   const uint8_t* deviceGuid, uint32_t devCaps) {
    if (!engine || !capsAddr) return;

    uint8_t* capsPtr = engine->GetPointer(capsAddr);
    if (!capsPtr) return;

    // GetCaps hands us the caller's D3DDEVICEDESC7, often a stack local: never
    // touch a byte past its 236. (Clearing 256 zeroed Hitman's return address.)
    std::memset(capsPtr, 0, sizeof(LocalD3DDeviceDesc7));

    if (forceMask) {
        std::memset(capsPtr, 0xFF, sizeof(LocalD3DDeviceDesc7));
        if (deviceGuid) {
            std::memcpy(capsPtr + offsetof(LocalD3DDeviceDesc7, deviceGUID), deviceGuid, 16);
        }
        return;
    }

    LocalD3DPrimCaps prim = {};
    prim.dwSize = sizeof(LocalD3DPrimCaps);
    prim.dwMiscCaps = 0x00000072;
    prim.dwRasterCaps = 0x003373B1;
    prim.dwZCmpCaps = 0x000000FF;
    prim.dwSrcBlendCaps = 0x00001FFF;
    prim.dwDestBlendCaps = 0x00001FFF;
    prim.dwAlphaCmpCaps = 0x000000FF;
    prim.dwShadeCaps = 0x000C528A;
    prim.dwTextureCaps = 0x00000CDD; // includes D3DPTEXTURECAPS_CUBEMAP
    prim.dwTextureFilterCaps = 0x0703073F;
    prim.dwTextureBlendCaps = 0x000000FF;
    prim.dwTextureAddressCaps = 0x0000001F;
    prim.dwStippleWidth = 32;
    prim.dwStippleHeight = 32;

    LocalD3DDeviceDesc7 desc = {};
    desc.dwDevCaps = devCaps;
    desc.dpcLineCaps = prim;
    desc.dpcTriCaps = prim;
    desc.dwDeviceRenderBitDepth = 0x00000700;
    desc.dwDeviceZBufferBitDepth = 0x00000600;
    desc.dwMinTextureWidth = 1;
    desc.dwMinTextureHeight = 1;
    desc.dwMaxTextureWidth = 2048;
    desc.dwMaxTextureHeight = 2048;
    desc.dwMaxTextureRepeat = 8192;
    desc.dwMaxTextureAspectRatio = 8192;
    desc.dwMaxAnisotropy = 16;
    desc.dvGuardBandLeft = -32768.0f;
    desc.dvGuardBandTop = -32768.0f;
    desc.dvGuardBandRight = 32768.0f;
    desc.dvGuardBandBottom = 32768.0f;
    desc.dvExtentsAdjust = 0.0f;
    desc.dwStencilCaps = 0x000000FF;
    desc.dwFVFCaps = 8;
    desc.dwTextureOpCaps = 0x00FFFFFF; // every D3DTOP_* through DOTPRODUCT3
    // d3d7_simple.frag runs stages 0-2. (With stage 1 dropped, Unreal's one-pass
    // lightmaps came out as a white sky and over-bright walls.)
    desc.wMaxTextureBlendStages = 3;
    desc.wMaxSimultaneousTextures = 3;
    desc.dwMaxActiveLights = 8;
    desc.dvMaxVertexW = 1.0e10f;
    if (deviceGuid) {
        std::memcpy(desc.deviceGUID.bytes, deviceGuid, 16);
    }
    desc.wMaxUserClipPlanes = 6;
    desc.wMaxVertexBlendMatrices = 4;
    desc.dwVertexProcessingCaps = 0x0000003F;

    std::memcpy(capsPtr, &desc, sizeof(desc));
}

void D3DInternal::WriteDeviceDesc7Caps(uint32_t capsAddr, bool forceMask, const uint8_t* deviceGuid, uint32_t devCaps) {
    FillD3DDeviceDesc7Caps(s_engine, capsAddr, forceMask, deviceGuid, devCaps);
}

int D3DInternal::EnumDevices(uint32_t callbackAddr, uint32_t contextAddr) {
    if (!s_engine || !callbackAddr) return DDERR_INVALIDPARAMS;

    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    LOG_INFO << "[D3DInternal] EnumDevices" << std::endl;

    bool enumForceMask = Host::GetInstance() &&
                         Host::GetInstance()->GetGameSettings().forceD3DEnumMask;

    struct EnumDeviceSpecFast {
        const char* desc;
        const char* name;
        const uint8_t* guid;
        uint32_t devCaps;
    };

    const EnumDeviceSpecFast fastDevices[] = {
        { "Direct3D RGB",     "Direct3D RGB",     kGuidRgb,    kBaseDevCaps },
        { "Direct3D HAL",     "Direct3D HAL",     kGuidHal,    kBaseDevCaps | kHalExtraCaps },
        { "Direct3D T&L HAL", "Direct3D T&L HAL", kGuidTnlHal, kBaseDevCaps | kTnlExtraCaps },
    };

    // Real DirectDraw returns persistent static string pointers per device across calls.
    static Guest* s_strEngine = nullptr;
    static uint32_t s_nameAddrs[3] = {};
    static uint32_t s_descAddrs[3] = {};
    static uint32_t s_capsAddr = 0;
    if (s_strEngine != s_engine) {
        s_strEngine = s_engine;
        s_capsAddr = Host::AllocateGuest(256);
        for (size_t i = 0; i < 3; ++i) {
            s_nameAddrs[i] = Host::AllocateGuest(32);
            s_descAddrs[i] = Host::AllocateGuest(64);
            s_engine->WriteBlock(s_nameAddrs[i], fastDevices[i].name, (uint32_t)std::strlen(fastDevices[i].name) + 1);
            s_engine->WriteBlock(s_descAddrs[i], fastDevices[i].desc, (uint32_t)std::strlen(fastDevices[i].desc) + 1);
        }
    }

    for (size_t i = 0; i < 3; ++i) {
        const auto& device = fastDevices[i];
        FillD3DDeviceDesc7Caps(s_engine, s_capsAddr, enumForceMask, device.guid, device.devCaps);

        std::vector<uint32_t> callbackArgs = { s_descAddrs[i], s_nameAddrs[i], s_capsAddr, contextAddr };
        uint32_t cbRet = s_engine->InvokeGuest(callbackAddr, callbackArgs);
        LOG_INFO << "[D3DInternal] EnumDevices callback for " << device.name
                 << " returned 0x" << std::hex << cbRet << std::dec << std::endl;
        if (cbRet != 1) { // DDENUMRET_OK == 1
            return 0;
        }
    }
    return 0;

    uint32_t nameAddr = 0, descAddr = 0, capsAddr = 0;
    s_engine->WriteBlock(nameAddr, "Direct3D HAL", 13);
    s_engine->WriteBlock(descAddr, "Direct3D Hardware Acceleration", 31);
    
    // Per-game override: fill entire D3DDEVICEDESC7 with 0xFFFFFFFF
    // so the game's callback accepts the device regardless of which
    // caps fields it checks.
    bool forceMask = Host::GetInstance() &&
                     Host::GetInstance()->GetGameSettings().forceD3DEnumMask;
    if (forceMask) {
        // Write a valid HAL device GUID (D3DDEVTYPE_HAL) at offset 0
        // {84E63DE0-46AA-11CF-816F-0000C02015E6}
        const uint8_t halGuid[16] = {0xE0,0x3D,0xE6,0x84, 0xAA,0x46, 0xCF,0x11, 0x81,0x6F,0x00,0x00,0xC0,0x20,0x15,0xE6};
        s_engine->WriteBlock(capsAddr, halGuid, 16);
        // Fill rest of D3DDEVICEDESC7 with 0xFFFFFFFF (all caps enabled)
        for (uint32_t off = 16; off < 252; off += 4) {
            s_engine->Write32(capsAddr + off, 0xFFFFFFFF);
        }
        LOG_INFO << "[D3DInternal] Force D3D enum mask active — HAL guid + 0xFF caps" << std::endl;
    } else {
        // Fill D3DDEVICEDESC7 with HAL capabilities (matching GetCaps layout)
        // dwDevCaps: D3DDEVCAPS_DRAWPRIMTLVERTEX|HWRASTERIZATION|EXECUTESYSTEMMEMORY|EXECUTEVIDEOMEMORY
        s_engine->Write32(capsAddr + 0,  0x80430);
        // dpcLineCaps
        s_engine->Write32(capsAddr + 4,  0x0F);        // dwMiscCaps: MASKZ|LINEPATTERNREP|CULLNONE|CULLCW|CULLCCW
        s_engine->Write32(capsAddr + 8,  0x10091);     // dwRasterCaps: DITHER|ZTEST|FOGVERTEX|FOGRANGE
        s_engine->Write32(capsAddr + 12, 0xFF);        // dwZCmpCaps: all compare funcs
        s_engine->Write32(capsAddr + 16, 0x1FFF);      // dwSrcBlendCaps
        s_engine->Write32(capsAddr + 20, 0x1FFF);      // dwDestBlendCaps
        s_engine->Write32(capsAddr + 24, 0xFF);        // dwAlphaCmpCaps
        s_engine->Write32(capsAddr + 28, 0x208);       // dwShadeCaps: COLORGOURAUDRGB|SPECULARGOURAUDRGB
        s_engine->Write32(capsAddr + 32, 0x07);        // dwTextureCaps: PERSPECTIVE|POW2|ALPHA
        s_engine->Write32(capsAddr + 36, 0x7070700);   // dwTextureFilterCaps
        s_engine->Write32(capsAddr + 40, 0xFF);        // dwTextureBlendCaps
        s_engine->Write32(capsAddr + 44, 0x1F);        // dwTextureAddressCaps
        // dwStencilCaps
        s_engine->Write32(capsAddr + 48, 0xFF);
        // dwFVFCaps: D3DFVFCAPS_TEXCOORDCOUNT3|PSIZE
        s_engine->Write32(capsAddr + 52, 0x80008);
        // dwLineCaps
        s_engine->Write32(capsAddr + 56, 0);
        // dwMaxTextureWidth/Height
        s_engine->Write32(capsAddr + 60, 2048);
        s_engine->Write32(capsAddr + 64, 2048);
        // dwMaxVolumeExtent
        s_engine->Write32(capsAddr + 68, 256);
        // dwMaxTextureRepeat
        s_engine->Write32(capsAddr + 72, 8192);
        // dwMaxAnisotropy
        s_engine->Write32(capsAddr + 76, 16);
        // dvGuardBand values (floats stored as uint32)
        s_engine->Write32(capsAddr + 80, 0xC7000000);  // -32768.0f
        s_engine->Write32(capsAddr + 84, 0xC7000000);  // -32768.0f
        s_engine->Write32(capsAddr + 88, 0x46FFFE00);  //  32767.0f
        s_engine->Write32(capsAddr + 92, 0x46FFFE00);  //  32767.0f
        // dvExtentsAdjust
        s_engine->Write32(capsAddr + 96, 0x00000000);  // 0.0f
        // dwStencilCaps (stencil op caps)
        s_engine->Write32(capsAddr + 100, 0xFF);
        // wMaxTextureBlendStages, wMaxSimultaneousTextures (packed)
        s_engine->Write32(capsAddr + 104, 8);
        s_engine->Write32(capsAddr + 108, 8);
        // dwVertexProcessingCaps
        s_engine->Write32(capsAddr + 112, 0x33F);
        // dwMaxActiveLights
        s_engine->Write32(capsAddr + 116, 8);
        // dwMaxUserClipPlanes
        s_engine->Write32(capsAddr + 120, 6);
        // dwMaxVertexBlendMatrices
        s_engine->Write32(capsAddr + 124, 4);
    }

    static const uint8_t kGuidRgb[16] = {
        0x60,0x5C,0x66,0xA4, 0x73,0x26, 0xCF,0x11, 0xA3,0x1A,0x00,0xAA,0x00,0xB9,0x33,0x56
    };
    static const uint8_t kGuidHal[16] = {
        0xE0,0x3D,0xE6,0x84, 0xAA,0x46, 0xCF,0x11, 0x81,0x6F,0x00,0x00,0xC0,0x20,0x15,0x6E
    };
    static const uint8_t kGuidTnlHal[16] = {
        0x78,0x9E,0x04,0xF5, 0x61,0x48, 0xD2,0x11, 0xA4,0x07,0x00,0xA0,0xC9,0x06,0x29,0xA8
    };

    // Values mirrored from d7vk/native d3dcaps.h to avoid include churn in this TU.
    constexpr uint32_t kBaseDevCaps =
        0x00020000 | // D3DDEVCAPS_CANBLTSYSTONONLOCAL
        0x00000800 | // D3DDEVCAPS_CANRENDERAFTERFLIP
        0x00000400 | // D3DDEVCAPS_DRAWPRIMTLVERTEX
        0x00000010 | // D3DDEVCAPS_EXECUTESYSTEMMEMORY
        0x00000020 | // D3DDEVCAPS_EXECUTEVIDEOMEMORY
        0x00000001 | // D3DDEVCAPS_FLOATTLVERTEX
        0x00001000 | // D3DDEVCAPS_TEXTURENONLOCALVIDMEM
        0x00000200 | // D3DDEVCAPS_TEXTUREVIDEOMEMORY
        0x00000040 | // D3DDEVCAPS_TLVERTEXSYSTEMMEMORY
        0x00000080;  // D3DDEVCAPS_TLVERTEXVIDEOMEMORY
    constexpr uint32_t kHalExtraCaps =
        0x00080000 | // D3DDEVCAPS_HWRASTERIZATION
        0x00002000 | // D3DDEVCAPS_DRAWPRIMITIVES2
        0x00008000;  // D3DDEVCAPS_DRAWPRIMITIVES2EX
    constexpr uint32_t kTnlExtraCaps = kHalExtraCaps | 0x00010000; // D3DDEVCAPS_HWTRANSFORMANDLIGHT

    struct EnumDeviceSpec {
        const char* desc;
        const char* name;
        const uint8_t* guid;
        uint32_t devCaps;
    };

    const EnumDeviceSpec devices[] = {
        { "Direct3D RGB",     "Direct3D RGB",     kGuidRgb,    kBaseDevCaps },
        { "Direct3D HAL",     "Direct3D HAL",     kGuidHal,    kBaseDevCaps | kHalExtraCaps },
        { "Direct3D T&L HAL", "Direct3D T&L HAL", kGuidTnlHal, kBaseDevCaps | kTnlExtraCaps },
    };

    for (const auto& device : devices) {
        s_engine->WriteBlock(nameAddr, device.name, (uint32_t)std::strlen(device.name) + 1);
        s_engine->WriteBlock(descAddr, device.desc, (uint32_t)std::strlen(device.desc) + 1);
        FillD3DDeviceDesc7Caps(s_engine, capsAddr, forceMask, device.guid, device.devCaps);

        if (forceMask) {
            LOG_INFO << "[D3DInternal] Force D3D enum mask normalized to D3DDEVICEDESC7 layout for " << device.name << std::endl;
        }

        std::vector<uint32_t> callbackArgs = {
            descAddr,
            nameAddr,
            capsAddr,
            contextAddr
        };
        uint32_t cbRet = s_engine->InvokeGuest(callbackAddr, callbackArgs);
        LOG_INFO << "[D3DInternal] EnumDevices callback for " << device.name
                 << " returned 0x" << std::hex << cbRet << std::dec << std::endl;
        if (cbRet == 0) {
            break;
        }
    }
    return 0;
}

// Vertex-shader T&L constant ring. Each draw with new constants takes one
// 1280-byte slot (256-aligned, the largest minUniformBufferOffsetAlignment).
constexpr VkDeviceSize kTnlRingBytes = 8u << 20;
constexpr VkDeviceSize kTnlAlign = 256;

static bool CreateTnlResources(D3DDeviceState* state) {
    VkDevice device = VulkanBridge::Get().GetDevice();
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;
    if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &state->tnlSetLayout) != VK_SUCCESS)
        return false;

    VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &state->tnlPool) != VK_SUCCESS) return false;

    VkBufferCreateInfo bufInfo{};
    bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufInfo.size = kTnlRingBytes;
    bufInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &bufInfo, nullptr, &state->tnlBuffer) != VK_SUCCESS) return false;
    VkMemoryRequirements memReq;
    vkGetBufferMemoryRequirements(device, state->tnlBuffer, &memReq);
    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memReq.size;
    allocInfo.memoryTypeIndex = VulkanBridge::Get().FindMemoryType(memReq.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(device, &allocInfo, nullptr, &state->tnlMemory) != VK_SUCCESS) return false;
    vkBindBufferMemory(device, state->tnlBuffer, state->tnlMemory, 0);
    void* mapped = nullptr;
    if (vkMapMemory(device, state->tnlMemory, 0, kTnlRingBytes, 0, &mapped) != VK_SUCCESS) return false;
    state->tnlMapped = (uint8_t*)mapped;

    VkDescriptorSetAllocateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    setInfo.descriptorPool = state->tnlPool;
    setInfo.descriptorSetCount = 1;
    setInfo.pSetLayouts = &state->tnlSetLayout;
    VkDescriptorSet set = nullptr;
    if (vkAllocateDescriptorSets(device, &setInfo, &set) != VK_SUCCESS) return false;
    VkDescriptorBufferInfo bufferDesc{state->tnlBuffer, 0, kTnlAlign * 5}; // one TnlConstants slot
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    write.pBufferInfo = &bufferDesc;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    state->tnlSet = set; // set last: a non-null tnlSet enables the GPU path
    return true;
}

// QueryInterface hands out per-version wrapper objects; map one back to its surface.
static uint32_t ResolveSurfaceWrapper(uint32_t addr) {
    auto& wrappers = DDraw::DDrawSurfaceInternal::GetSurfaceWrappers();
    auto it = wrappers.find(addr);
    return it != wrappers.end() ? it->second : addr;
}

int D3DInternal::CreateDevice(uint32_t iidAddr, uint32_t surfaceAddr, uint32_t& deviceAddr, uint32_t parentD3DAddr,
                              int d3dVersion) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    LOG_INFO << "[D3DInternal] CreateDevice" << std::endl;

    const uint8_t* createdDeviceGuid = nullptr;
    uint32_t createdDeviceDevCaps = 0;
    ResolveDeviceCapsFromGuid(s_engine, iidAddr, createdDeviceGuid, createdDeviceDevCaps);
    const bool isHwDevice = (createdDeviceGuid == kGuidHal || createdDeviceGuid == kGuidTnlHal);
    // Render target rules in Windows' order (test_rt_caps, all four ddraw tests):
    // 3DDEVICE caps, palette, Z-buffer, video memory, then the format.
    if (DDraw::InternalSurface* surf = DDraw::DDrawSurfaceInternal::GetSurface(ResolveSurfaceWrapper(surfaceAddr))) {
        deviceAddr = 0;
        if (!(surf->ddsCaps & 0x00002000 /*DDSCAPS_3DDEVICE*/)) return DDERR_INVALIDCAPS;
        const bool paletted = surf->bpp == 8 && !surf->fourCC && !surf->yuvFourCC &&
                              !(surf->ddsCaps & 0x00020000 /*DDSCAPS_ZBUFFER*/);
        if (paletted && surf->paletteAddr == 0) return DDERR_NOPALETTEATTACHED;
        if (surf->ddsCaps & 0x00020000 /*DDSCAPS_ZBUFFER*/) return DDERR_INVALIDCAPS;
        if (paletted) {
            // A palettized target: no device draws to one in video memory; in system
            // memory a HAL wants video memory, the DX7 software device fails and the
            // older software devices accept it.
            if (surf->ddsCaps & 0x00004000 /*DDSCAPS_VIDEOMEMORY*/) {
                if (isHwDevice || d3dVersion >= 7) return DDERR_INVALIDPIXELFORMAT;
            } else if (isHwDevice) {
                return D3DERR_SURFACENOTINVIDMEM;
            } else if (d3dVersion >= 7) {
                return DDERR_GENERIC; // E_FAIL
            }
        }
        if (isHwDevice && (surf->ddsCaps & 0x00000800 /*DDSCAPS_SYSTEMMEMORY*/)) return D3DERR_SURFACENOTINVIDMEM;
        if (surf->fourCC || surf->yuvFourCC || surf->bumpFormat) return DDERR_INVALIDPIXELFORMAT;
    }
    LOG_INFO << "D3D: Device created from DDraw surface" << std::endl;
    
    // Initialize Vulkan Backend
    if (!VulkanBridge::Get().InitVulkan()) {
        std::cerr << "[D3DInternal] Failed to initialize Vulkan backend" << std::endl;
        deviceAddr = 0;
        return DDERR_NO3D;
    }
    
    LOG_INFO << "[D3DInternal] Vulkan initialized. Creating offscreen resources..." << std::endl;
    
    const uint32_t defW = Host::GetInitialScreenWidth() > 0 ? (uint32_t)Host::GetInitialScreenWidth() : 640;
    const uint32_t defH = Host::GetInitialScreenHeight() > 0 ? (uint32_t)Host::GetInitialScreenHeight() : 480;
    uint32_t width = Host::s_ddrawWidth > 0 ? Host::s_ddrawWidth : defW;
    uint32_t height = Host::s_ddrawHeight > 0 ? Host::s_ddrawHeight : defH;
    
    LOG_INFO << "[D3DInternal] Creating offscreen image " << width << "x" << height << std::endl;

    // Create device state
    D3DDeviceState* state = new D3DDeviceState();
    state->width = width;
    state->height = height;
    state->viewport.dwWidth = width;
    state->viewport.dwHeight = height;
    if (createdDeviceGuid) {
        std::memcpy(state->deviceGuid, createdDeviceGuid, 16);
    }
    state->deviceDevCaps = createdDeviceDevCaps;
    
    // Usage: Color Attachment (to render to) + Transfer Src (to read back); with
    // FL_D3D_MSAA also sampled, by the passes that load it into the multisampled images.
    const bool wantMsaa = D3DMsaaImpl::RequestedSamples() >= 2;
    const VkImageUsageFlags msaaSampled = wantMsaa ? VK_IMAGE_USAGE_SAMPLED_BIT : 0;
    VulkanBridge::Get().CreateImage(width, height, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL, 
                                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                        msaaSampled,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 
                                    state->offscreenImage, state->offscreenMemory);
                                    
    if (!state->offscreenImage) {
        std::cerr << "[D3DInternal] Failed to create Vulkan offscreen image" << std::endl;
        delete state;
        deviceAddr = 0;
        return DDERR_NO3D;
    }
    
    LOG_INFO << "[D3DInternal] Vulkan Offscreen Image Created (" << width << "x" << height << ")" << std::endl;
    state->imageWidth = width;
    state->imageHeight = height;
    
    // Create image view for the offscreen image
    state->offscreenImageView = VulkanBridge::Get().CreateImageView(state->offscreenImage, VK_FORMAT_R8G8B8A8_UNORM);
    if (!state->offscreenImageView) {
        std::cerr << "[D3DInternal] Failed to create image view" << std::endl;
        delete state;
        deviceAddr = 0;
        return DDERR_GENERIC;
    }
    
    // Create depth buffer image
    VkFormat depthFormat = VulkanBridge::Get().FindDepthFormat();
    VulkanBridge::Get().CreateImage(width, height, depthFormat, VK_IMAGE_TILING_OPTIMAL,
                                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                        msaaSampled,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    state->depthImage, state->depthMemory);
    if (!state->depthImage) {
        std::cerr << "[D3DInternal] Failed to create depth image" << std::endl;
        delete state;
        deviceAddr = 0;
        return DDERR_GENERIC;
    }
    
    state->depthImageView = VulkanBridge::Get().CreateImageView(state->depthImage, depthFormat);
    if (!state->depthImageView) {
        std::cerr << "[D3DInternal] Failed to create depth image view" << std::endl;
        delete state;
        deviceAddr = 0;
        return DDERR_GENERIC;
    }
    
    LOG_INFO << "[D3DInternal] Depth buffer created (" << width << "x" << height << ")" << std::endl;
    
    // FL_D3D_MSAA: multisampled render pass and framebuffer; otherwise the plain 1x ones.
    if (wantMsaa) {
        state->msaa = new D3DMsaa;
        if (!D3DMsaaImpl::Init(state)) {
            delete state->msaa;
            state->msaa = nullptr;
        }
    }
    if (!state->msaa) {
        // Create render pass
        state->renderPass = VulkanBridge::Get().CreateRenderPass(VK_FORMAT_R8G8B8A8_UNORM);
        if (!state->renderPass) {
            std::cerr << "[D3DInternal] Failed to create render pass" << std::endl;
            delete state;
            deviceAddr = 0;
            return DDERR_GENERIC;
        }

        // Create framebuffer (color + depth)
        state->framebuffer = VulkanBridge::Get().CreateFramebuffer(state->renderPass, state->offscreenImageView, state->depthImageView, width, height);
        if (!state->framebuffer) {
            std::cerr << "[D3DInternal] Failed to create framebuffer" << std::endl;
            delete state;
            deviceAddr = 0;
            return DDERR_GENERIC;
        }
    }
    
    // Allocate command buffer
    state->commandBuffer = VulkanBridge::Get().AllocateCommandBuffer();
    if (!state->commandBuffer) {
        std::cerr <<  "[D3DInternal] Failed to allocate command buffer" << std::endl;
        delete state;
        deviceAddr = 0;
        return DDERR_GENERIC;
    }

    VkDevice device = VulkanBridge::Get().GetDevice();

    // 1. Create Descriptor Set Layout
    VkDescriptorSetLayoutBinding samplerLayoutBinding{};
    samplerLayoutBinding.binding = 0;
    samplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    samplerLayoutBinding.descriptorCount = 1;
    samplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    samplerLayoutBinding.pImmutableSamplers = nullptr;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &samplerLayoutBinding;

    if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &state->descSetLayout) != VK_SUCCESS) {
        std::cerr << "[D3DInternal] Failed to create descriptor set layout" << std::endl;
        delete state;
        deviceAddr = 0;
        return DDERR_GENERIC;
    }

    // 2. Create Descriptor Pool
    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSize.descriptorCount = 1000;

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    poolInfo.maxSets = 1000;

    if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &state->descPool) != VK_SUCCESS) {
        std::cerr << "[D3DInternal] Failed to create descriptor pool" << std::endl;
        delete state;
        deviceAddr = 0;
        return DDERR_GENERIC;
    }

    // 4. Create Sampler
    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.anisotropyEnable = VK_FALSE;
    samplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
    samplerInfo.unnormalizedCoordinates = VK_FALSE;
    samplerInfo.compareEnable = VK_FALSE;
    samplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    samplerInfo.maxLod = 0.0f;

    if (vkCreateSampler(device, &samplerInfo, nullptr, &state->sampler) != VK_SUCCESS) {
        std::cerr << "[D3DInternal] Failed to create sampler" << std::endl;
        delete state;
        deviceAddr = 0;
        return DDERR_GENERIC;
    }
    
    // Vertex-shader T&L resources; without them every draw takes the CPU path.
    if (!CreateTnlResources(state))
        std::cerr << "[D3DInternal] Vertex-shader T&L unavailable; using CPU transform" << std::endl;

    // Create graphics pipeline (and the pipeline layout every variant shares)
    D3DPipelineVariant baseVariant;
    if (state->msaa) baseVariant.samples = state->msaa->samples;
    state->graphicsPipeline = VulkanBridge::Get().CreateGraphicsPipeline(state->renderPass, state->pipelineLayout,
                                                                         state->descSetLayout, baseVariant,
                                                                         state->tnlSetLayout);
    if (!state->graphicsPipeline) {
        std::cerr << "[D3DInternal] Failed to create graphics pipeline" << std::endl;
        delete state;
        deviceAddr = 0;
        return DDERR_GENERIC;
    }
    
    LOG_INFO << "[D3DInternal] Vulkan rendering resources created (including graphics pipeline)" << std::endl;
    
    // Allocate guest IDirect3DDevice7 object (vtable pointer, state tracking,
    // and at +24 the address of the guest-visible D3DGuestState block)
    deviceAddr = Host::AllocateGuest(32);
    state->guestAddr = deviceAddr;
    if (uint32_t block = Host::AllocateGuest(sizeof(D3DGuestState))) {
        if (auto* g = reinterpret_cast<D3DGuestState*>(s_engine ? s_engine->GetPointer(block) : nullptr)) {
            state->BindGuestState(g);
            s_engine->Write32(deviceAddr + D3DGuestLayout::kDeviceStateOffset, block);
        }
    }
    
    LOG_INFO << "[D3DInternal] CreateDevice allocated guest device at 0x" << std::hex << deviceAddr << std::dec << std::endl;
    
    // Store parent D3D object reference
    state->parentD3DAddr = parentD3DAddr;
    
    // Store render target surface — this is the DDraw surface that will receive
    // the rendered pixels, so Blt from this surface finds the correct content.
    // D3D3/D3D7 take a QueryInterface'd IDirectDrawSurface4/7 wrapper (GK3); track the
    // underlying surface, which is what Flip/Blt/Lock look up.
    state->renderTargetIface = surfaceAddr;
    // A DX3 device (surface QueryInterface) is part of its surface and shares its
    // count; it holds no reference of its own (ddraw1 test_rt_caps refcounts).
    if (parentD3DAddr && surfaceAddr && d3dVersion != 1) {
        DDraw::DDrawSurfaceInternal::SurfaceAddRef(surfaceAddr);
    }
    surfaceAddr = ResolveSurfaceWrapper(surfaceAddr);
    state->renderTargetAddr = surfaceAddr;
    // The device draws to its render target: size and default viewport are the
    // target's, not the display mode's (Windows; images grow if it is larger).
    if (DDraw::InternalSurface* rt = DDraw::DDrawSurfaceInternal::GetSurface(surfaceAddr)) {
        if (rt->width && rt->height) {
            GrowTargetImages(state, rt->width, rt->height);
            state->width = std::min(rt->width, state->imageWidth);
            state->height = std::min(rt->height, state->imageHeight);
            state->viewport.dwWidth = state->width;
            state->viewport.dwHeight = state->height;
        }
    }
    LOG_INFO << "[D3DInternal] CreateDevice: renderTargetAddr=0x" << std::hex << surfaceAddr << std::dec
             << " " << state->width << "x" << state->height << std::endl;
    
    // Register device state
    RegisterDevice(deviceAddr, state);
    
    return 0; // DD_OK
}

// Bytes of texture coordinate sets 0..set-1. D3DFVF_TEXCOORDSIZEn (two bits per set
// from bit 16) gives each set 2 (0), 3 (1), 4 (2) or 1 (3) floats.
static uint32_t TexCoordSetOffset(uint32_t fvf, uint32_t set) {
    static const uint32_t kSetBytes[4] = {8, 12, 16, 4};
    uint32_t bytes = 0;
    for (uint32_t i = 0; i < set && i < 8; i++) bytes += kSetBytes[(fvf >> (16 + i * 2)) & 3];
    return bytes;
}

uint32_t GetVertexSize(uint32_t fvf) {
    uint32_t size = 0;
    
    // Position (D3DFVF_XYZ = 0x002, D3DFVF_XYZRHW = 0x004)
    if (fvf & 0x004) size += 4 * 4; // XYZRHW
    else if (fvf & 0x002) size += 3 * 4; // XYZ
    else if (fvf & 0x006) size += 3 * 4; // XYZB1 (blending) - simplified
    
    // Normal (D3DFVF_NORMAL = 0x010)
    if (fvf & 0x010) size += 3 * 4;

    // D3DFVF_RESERVED1 (DX6; D3DFVF_PSIZE later) = 0x020: D3DLVERTEX's dwReserved.
    if (fvf & 0x020) size += 4;
    
    // Diffuse (D3DFVF_DIFFUSE = 0x040)
    if (fvf & 0x040) size += 4;
    
    // Specular (D3DFVF_SPECULAR = 0x080)
    if (fvf & 0x080) size += 4;
    
    // Tex coords (D3DFVF_TEXCOUNT_MASK = 0xf00), each sized by D3DFVF_TEXCOORDSIZEn
    size += TexCoordSetOffset(fvf, (fvf >> 8) & 0xf);
    
    return size;
}

int D3DInternal::CreateVertexBuffer(uint32_t descAddr, uint32_t& outVertexBufferAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    LOG_INFO << "[D3DInternal] CreateVertexBuffer desc=" << std::hex << descAddr << std::dec << std::endl;
    
    if (!s_engine) return 0x80004005; // E_FAIL

    // D3DVERTEXBUFFERDESC structure
    // DWORD dwSize; (0)
    // DWORD dwCaps; (4)
    // DWORD dwFVF;  (8)
    // DWORD dwNumVertices; (12)
    
    uint32_t dwSize = s_engine->Read32(descAddr);
    uint32_t dwCaps = s_engine->Read32(descAddr + 4);
    uint32_t dwFVF  = s_engine->Read32(descAddr + 8);
    uint32_t dwNumVertices = s_engine->Read32(descAddr + 12);
    
    LOG_INFO << "[D3DInternal] VB Desc: Size=" << dwSize << " Caps=" << std::hex << dwCaps 
              << " FVF=" << dwFVF << std::dec << " NumVerts=" << dwNumVertices << std::endl;
              
    uint32_t vertexSize = GetVertexSize(dwFVF);
    uint32_t bufferSize = vertexSize * dwNumVertices;
    
    // Allocate the IDirect3DVertexBuffer7 object
    // We let the factory handle the allocation details
    uint32_t objAddr = Host::AllocateGuest(32); // Container object
    CreateIDirect3DVertexBuffer7(objAddr, bufferSize, dwCaps, dwFVF, dwNumVertices);
    
    outVertexBufferAddr = objAddr;
    
    return 0; // D3D_OK
}

// --- Rendering Methods Implementation ---

// Zero masks mean the mode default (565 unless forceRGB555), as create.cpp seeds
// them; a flip chain's back buffer has none.
static bool RenderTargetIs555(const DDraw::InternalSurface* rtSurf) {
    return rtSurf->gBitMask == 0x03E0 ||
        (!rtSurf->gBitMask && Host::GetInstance() &&
         Host::GetInstance()->GetGameSettings().forceRGB555);
}

static uint8_t* RenderTargetGuestBytes(D3DDeviceState* state, DDraw::InternalSurface*& rtSurf, size_t& size) {
    rtSurf = state->renderTargetAddr ? DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr) : nullptr;
    if (!rtSurf || !rtSurf->guestBufferAddr || !rtSurf->pitch || !Host::GetEngine()) return nullptr;
    size = (size_t)rtSurf->height * rtSurf->pitch;
    return Host::GetEngine()->GetPointer(rtSurf->guestBufferAddr);
}

// Remembers the render target bytes EndScene just wrote, so the next BeginScene
// can tell whether the game changed them (Lock, Blt, GetDC) in between.
static void SnapshotRenderTarget(D3DDeviceState* state) {
    DDraw::InternalSurface* rtSurf = nullptr;
    size_t size = 0;
    uint8_t* guestBuf = RenderTargetGuestBytes(state, rtSurf, size);
    if (!guestBuf) { state->writebackSurface = 0; state->writebackSnapshot.clear(); state->colorSyncUniqueness = 0; return; }
    state->writebackSurface = state->renderTargetAddr;
    state->writebackSnapshot.assign(guestBuf, guestBuf + size);
    state->colorSyncUniqueness = rtSurf->uniquenessValue;
}

static void UnionRows(uint32_t& begin, uint32_t& end, uint32_t addBegin, uint32_t addEnd) {
    if (addEnd <= addBegin) return;
    if (end <= begin) { begin = addBegin; end = addEnd; return; }
    begin = std::min(begin, addBegin);
    end = std::max(end, addEnd);
}

// Row converters for SyncRenderTargetToGpu: guest pixels to opaque R8G8B8A8 bytes
// (R in the low byte). 32bpp is a B/R swap (SSE2, four pixels per step); 16bpp
// goes through a per-format table of all 65,536 values.
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

static void ConvertRowBgraToRgbaOpaque(const uint32_t* src, uint32_t* dst, uint32_t n) {
    uint32_t x = 0;
#if defined(__SSE2__)
    const __m128i g = _mm_set1_epi32(0x0000FF00), rb = _mm_set1_epi32(0x00FF00FF);
    const __m128i alpha = _mm_set1_epi32((int)0xFF000000u);
    for (; x + 4 <= n; x += 4) {
        const __m128i px = _mm_loadu_si128((const __m128i*)(src + x));
        const __m128i swapped = _mm_or_si128(_mm_srli_epi32(_mm_and_si128(px, rb), 16),
                                             _mm_slli_epi32(_mm_and_si128(px, rb), 16));
        _mm_storeu_si128((__m128i*)(dst + x), _mm_or_si128(_mm_or_si128(_mm_and_si128(px, g), swapped), alpha));
    }
#endif
    for (; x < n; x++) {
        const uint32_t px = src[x];
        dst[x] = (px & 0x0000FF00u) | ((px >> 16) & 0xFFu) | ((px & 0xFFu) << 16) | 0xFF000000u;
    }
}

static const uint32_t* Rgba16Table(bool is555) {
    static std::vector<uint32_t> tables[2];
    std::vector<uint32_t>& t = tables[is555 ? 1 : 0];
    if (t.empty()) {
        t.resize(65536);
        for (uint32_t v = 0; v < 65536; v++) {
            const uint32_t r = is555 ? (v >> 10) & 0x1F : (v >> 11) & 0x1F;
            const uint32_t g = is555 ? ((v >> 5) & 0x1F) << 1 : (v >> 5) & 0x3F;
            const uint32_t b = v & 0x1F;
            t[v] = ((r << 3) | (r >> 2)) | (((g << 2) | (g >> 4)) << 8) | (((b << 3) | (b >> 2)) << 16) | 0xFF000000u;
        }
    }
    return t.data();
}

// Brings the offscreen colour image up to date with the guest render target before
// a scene loads it. Only rows whose guest bytes differ from what the last writeback
// (or upload) left there are converted, into the colour staging; the scene's command
// buffer copies them in (RecordStagedColorUpload), so there is no GPU wait here.
// Revenant runs ~10 scenes a frame with DirectDraw blits between them; a full
// 640x480 convert + upload + wait per scene held it near 20 fps.
static void SyncRenderTargetToGpu(D3DDeviceState* state) {
    DDraw::InternalSurface* rtSurf = nullptr;
    size_t size = 0;
    uint8_t* guestBuf = RenderTargetGuestBytes(state, rtSurf, size);
    const uint32_t W = state->width, H = state->height;
    const bool sameSnapshot = guestBuf && state->writebackSurface == state->renderTargetAddr &&
                              state->writebackSnapshot.size() == size;
    uint32_t rowBegin = 0, rowEnd = H;
    if (state->colorPrimed) {
        if (!guestBuf) return; // nothing to compare against: keep what the GPU has
        if (sameSnapshot) {
            if (state->colorForceBegin >= state->colorForceEnd &&
                rtSurf->uniquenessValue == state->colorSyncUniqueness) {
                return;
            }
            rowBegin = H;
            rowEnd = 0;
            const uint32_t rows = std::min(H, rtSurf->height);
            for (uint32_t y = 0; y < rows; y++) {
                const size_t off = (size_t)y * rtSurf->pitch;
                if (std::memcmp(state->writebackSnapshot.data() + off, guestBuf + off, rtSurf->pitch) != 0) {
                    rowBegin = std::min(rowBegin, y);
                    rowEnd = y + 1;
                }
            }
            UnionRows(rowBegin, rowEnd, state->colorForceBegin, std::min(state->colorForceEnd, H));
            if (rowBegin >= rowEnd) {
                state->colorSyncUniqueness = rtSurf->uniquenessValue;
                return;
            }
        }
    }
    state->colorForceBegin = state->colorForceEnd = 0;
    UnionRows(rowBegin, rowEnd, state->colorStagedBegin, state->colorStagedEnd); // still unrecorded

    uint8_t* staging = VulkanBridge::Get().ColorStaging((VkDeviceSize)W * H * 4);
    if (!staging) return;
    const bool convertible = guestBuf && (rtSurf->bpp == 32 || rtSurf->bpp == 16);
    const uint32_t* table16 = convertible && rtSurf->bpp == 16 ? Rgba16Table(RenderTargetIs555(rtSurf)) : nullptr;
    for (uint32_t y = rowBegin; y < rowEnd; y++) {
        uint32_t* dstRow = (uint32_t*)(staging + (size_t)(y - rowBegin) * W * 4);
        uint32_t done = 0;
        if (convertible && y < rtSurf->height) {
            const uint8_t* srcRow = guestBuf + (size_t)y * rtSurf->pitch;
            if (rtSurf->bpp == 32) {
                done = std::min<uint32_t>(W, rtSurf->pitch / 4);
                if (rtSurf->aBitMask) { // keep the target's alpha (DESTALPHA blending reads it)
                    const uint32_t* px = (const uint32_t*)srcRow;
                    for (uint32_t x = 0; x < done; x++)
                        dstRow[x] = (px[x] & 0xFF00FF00u) | ((px[x] >> 16) & 0xFFu) | ((px[x] & 0xFFu) << 16);
                } else {
                    ConvertRowBgraToRgbaOpaque((const uint32_t*)srcRow, dstRow, done);
                }
            } else {
                done = std::min<uint32_t>(W, rtSurf->pitch / 2);
                const uint16_t* src16 = (const uint16_t*)srcRow;
                for (uint32_t x = 0; x < done; x++) dstRow[x] = table16[src16[x]];
            }
        }
        std::fill(dstRow + done, dstRow + W, 0xFF000000u); // opaque black where the guest has nothing
    }
    state->colorStagedBegin = rowBegin;
    state->colorStagedEnd = rowEnd;
    state->colorPrimed = true;
    if (sameSnapshot) {
        const uint32_t rows = std::min(rowEnd, rtSurf->height);
        for (uint32_t y = rowBegin; y < rows; y++) {
            const size_t off = (size_t)y * rtSurf->pitch;
            std::memcpy(state->writebackSnapshot.data() + off, guestBuf + off, rtSurf->pitch);
        }
        state->colorSyncUniqueness = rtSurf->uniquenessValue;
    } else {
        SnapshotRenderTarget(state);
    }
}

// Right after vkBeginCommandBuffer, outside the render pass: copies the rows
// SyncRenderTargetToGpu staged into the colour image.
static void RecordStagedColorUpload(D3DDeviceState* state) {
    if (state->colorStagedEnd <= state->colorStagedBegin) return;
    VulkanBridge::Get().RecordColorUpload(state->commandBuffer, state->offscreenImage, state->width,
                                          state->colorStagedBegin, state->colorStagedEnd - state->colorStagedBegin);
    UnionRows(state->colorRecordedBegin, state->colorRecordedEnd, state->colorStagedBegin, state->colorStagedEnd);
    state->colorStagedBegin = state->colorStagedEnd = 0;
}

// Drops the recorded command buffer unsubmitted (the scene drew nothing): the upload
// it carried never happens, so those rows go back to the next sync.
static void DiscardScene(D3DDeviceState* state) {
    UnionRows(state->colorForceBegin, state->colorForceEnd, state->colorRecordedBegin, state->colorRecordedEnd);
    state->colorRecordedBegin = state->colorRecordedEnd = 0;
}

// Something was drawn or cleared; rows [begin, end) of the colour image may differ.
static void NoteSceneWork(D3DDeviceState* state, uint32_t rowBegin = 0, uint32_t rowEnd = 0) {
    state->sceneHasWork = true;
    state->gpuDepthDirty = true;
    UnionRows(state->drawnRowBegin, state->drawnRowEnd, rowBegin, std::min(rowEnd, state->height));
}

static void ResetSceneWork(D3DDeviceState* state) {
    state->sceneHasWork = false;
    state->drawnRowBegin = state->drawnRowEnd = 0;
}

// Brings the depth image up to date with the render target's attached guest
// z-buffer. Games that composite 3D over software-drawn 2D write their own depth
// into that surface: Revenant blits per-tile 16-bit z values into it before and
// during a scene (restoring each region's depth just before drawing the character
// standing in it), and its characters must be depth-tested against them. Only rows
// that changed since the last upload are sent, so depth that models already wrote
// elsewhere survives, as it would in a hardware z-buffer.
// Returns true when the depth image needs (or received) an update; when dryRun is
// set nothing is uploaded, only the dirty row range is reported.
static bool SyncDepthBufferToGpu(D3DDeviceState* state, bool dryRun = false,
                                 uint32_t* outRowBegin = nullptr, uint32_t* outRowEnd = nullptr) {
    DDraw::InternalSurface* rtSurf = state->renderTargetAddr
        ? DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr) : nullptr;
    DDraw::InternalSurface* zSurf = (rtSurf && rtSurf->zBufferAddr)
        ? DDraw::DDrawSurfaceInternal::GetSurface(rtSurf->zBufferAddr) : nullptr;
    if (!zSurf || (zSurf->bpp != 16 && zSurf->bpp != 32) || !zSurf->guestBufferAddr || !Host::GetEngine() ||
        zSurf->width < state->width || zSurf->height < state->height || zSurf->pitch < zSurf->width * (zSurf->bpp / 8)) {
        return false;
    }
    const size_t rowBytes = (size_t)state->width * (zSurf->bpp / 8);
    const size_t size = (size_t)zSurf->height * zSurf->pitch;
    const bool sameSurface = state->depthSyncSurface == rtSurf->zBufferAddr && state->depthSnapshot.size() == size;
    const bool sameUniqueness = (zSurf->uniquenessValue == state->depthSyncUniqueness);
    state->depthSyncUniqueness = zSurf->uniquenessValue;
    if (sameSurface && state->depthForceBegin >= state->depthForceEnd && sameUniqueness) {
        return false;
    }
    uint8_t* guestBuf = Host::GetEngine()->GetPointer(zSurf->guestBufferAddr);
    if (!guestBuf) return false;

    uint32_t rowBegin = 0, rowEnd = state->height;
    if (sameSurface) {
        rowBegin = state->height;
        rowEnd = 0;
        // Explicit writes must be uploaded even when their bytes match the snapshot.
        // Comparing those rows again cannot change the upload range.
        const uint32_t forcedBegin = std::min(state->depthForceBegin, state->height);
        const uint32_t forcedEnd = std::min(state->depthForceEnd, state->height);
        for (uint32_t y = 0; y < state->height; y++) {
            if (y >= forcedBegin && y < forcedEnd) continue;
            size_t off = (size_t)y * zSurf->pitch;
            if (std::memcmp(state->depthSnapshot.data() + off, guestBuf + off, rowBytes) != 0) {
                rowBegin = std::min(rowBegin, y);
                rowEnd = y + 1;
            }
        }
        if (state->depthForceEnd > state->depthForceBegin) {
            rowBegin = std::min(rowBegin, state->depthForceBegin);
            rowEnd = std::max(rowEnd, std::min(state->depthForceEnd, state->height));
        }
        if (rowBegin >= rowEnd) return false;
    } else if (std::all_of(guestBuf, guestBuf + size, [](uint8_t b) { return b == 0; })) {
        // Most D3D games never touch z-buffer memory and clear it through the device; an
        // untouched surface is all zeros, which as depth would reject every fragment.
        state->depthSyncSurface = rtSurf->zBufferAddr;
        state->depthSnapshot.assign(guestBuf, guestBuf + size);
        return false;
    }
    if (outRowBegin) *outRowBegin = rowBegin;
    if (outRowEnd) *outRowEnd = rowEnd;
    if (dryRun) return true;

    state->depthForceBegin = state->depthForceEnd = 0;
    const bool preserve = sameSurface && state->depthPrimed;
    VulkanBridge::Get().UploadDepthImage(state->depthImage, state->width, state->height, guestBuf,
                                         rowBegin, rowEnd, preserve, zSurf->bpp, zSurf->pitch);
    if (state->msaa) // the 1x image only stages the upload
        D3DMsaaImpl::LoadDepthRows(state, preserve ? rowBegin : 0, preserve ? rowEnd : state->height);
    if (rowBegin == 0 && rowEnd == state->height) state->gpuDepthDirty = false;
    state->depthPrimed = true; // contents defined now: BeginScene must not clear them
    state->depthSyncSurface = rtSurf->zBufferAddr;
    if (preserve) {
        for (uint32_t y = rowBegin; y < rowEnd; y++) {
            size_t off = (size_t)y * zSurf->pitch;
            memcpy(state->depthSnapshot.data() + off, guestBuf + off, zSurf->pitch);
        }
    } else {
        state->depthSnapshot.assign(guestBuf, guestBuf + size);
    }
    return true;
}

// Starts (or restarts) recording a scene: fresh command buffer, render pass that
// loads the existing colour/depth contents, full-target viewport and scissor.
static bool BeginSceneRecording(D3DDeviceState* state) {
    if (vkResetCommandBuffer(state->commandBuffer, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    if (vkBeginCommandBuffer(state->commandBuffer, &beginInfo) != VK_SUCCESS) return false;
    RecordStagedColorUpload(state);
    if (state->msaa) D3DMsaaImpl::RecordColorLoad(state, state->commandBuffer);
    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = state->renderPass;
    renderPassInfo.framebuffer = state->framebuffer;
    renderPassInfo.renderArea.extent = {state->width, state->height};
    vkCmdBeginRenderPass(state->commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
    ResetBoundState(state);
    VkViewport viewport{0.0f, 0.0f, (float)state->width, (float)state->height, 0.0f, 1.0f};
    vkCmdSetViewport(state->commandBuffer, 0, 1, &viewport);
    VkRect2D scissor{};
    scissor.extent = {state->width, state->height};
    vkCmdSetScissor(state->commandBuffer, 0, 1, &scissor);
    return true;
}

// Wait only for this scene's submission. Waiting for the entire graphics queue also
// holds VulkanQueueMutex across unrelated presentation work on the shared queue.
static bool SubmitSceneCommandsAndWait(VkCommandBuffer commandBuffer, double* submitCallMs = nullptr) {
    VkDevice device = VulkanBridge::Get().GetDevice();
    // Scenes submit ~60 times a second: recycle the fence instead of creating and
    // destroying one per submit. A fence whose wait failed is dropped, not recycled.
    static std::mutex fencePoolMutex;
    static std::vector<VkFence> fencePool;
    VkFence fence = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> pl(fencePoolMutex);
        if (!fencePool.empty()) { fence = fencePool.back(); fencePool.pop_back(); }
    }
    if (fence == VK_NULL_HANDLE) {
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (vkCreateFence(device, &fenceInfo, nullptr, &fence) != VK_SUCCESS) {
            std::cerr << "[D3DInternal] Failed to create scene fence" << std::endl;
            return false;
        }
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;
    const auto submitStart = PerfClock::now();
    VkResult result;
    {
        std::lock_guard<std::recursive_mutex> qlock(VulkanQueueMutex());
        result = vkQueueSubmit(VulkanBridge::Get().GetGraphicsQueue(), 1, &submitInfo, fence);
    }
    if (submitCallMs) *submitCallMs += MsSince(submitStart);
    const bool submitted = result == VK_SUCCESS;
    if (submitted) result = WaitFenceSpin(device, fence);
    if (!submitted || result == VK_SUCCESS) {
        if (submitted && vkResetFences(device, 1, &fence) == VK_SUCCESS) {
            std::lock_guard<std::mutex> pl(fencePoolMutex);
            fencePool.push_back(fence);
        } else {
            vkDestroyFence(device, fence, nullptr);
        }
    }
    if (result != VK_SUCCESS) {
        std::cerr << "[D3DInternal] Scene submit/wait failed VkResult=" << (int)result << std::endl;
        return false;
    }
    return true;
}

// Runs the commands recorded so far and waits for them. The command buffer is left
// ended: BeginSceneRecording must run before anything else is recorded.
// readback: also copy the colour image for WriteBackRenderTarget(state, true).
static bool SubmitSceneAndWait(D3DDeviceState* state, bool readback = false) {
    vkCmdEndRenderPass(state->commandBuffer);
    if (readback && !VulkanBridge::Get().RecordReadback(state->commandBuffer, state->offscreenImage,
                                                        state->width, state->height)) readback = false;
    if (vkEndCommandBuffer(state->commandBuffer) != VK_SUCCESS) return false;
    const auto waitStart = PerfClock::now();
    if (!SubmitSceneCommandsAndWait(state->commandBuffer)) return false;
    g_perf.midSubmitMs += MsSince(waitStart);
    g_perf.midSubmits++;
    state->colorRecordedBegin = state->colorRecordedEnd = 0;
    VkDevice device = VulkanBridge::Get().GetDevice();
    for (auto& pending : state->pendingCleanup) {
        vkDestroyBuffer(device, pending.first, nullptr);
        vkFreeMemory(device, pending.second, nullptr);
    }
    state->pendingCleanup.clear();
    DestroyRetiredTextures(state);
    ReplenishTexturePool(state);
    return true;
}

// Called before each draw: if the game rewrote part of the z-buffer since the last
// sync (mid-scene), run the draws recorded so far, upload the changed rows, and
// continue the scene in a new command buffer.
static void SyncDepthMidScene(D3DDeviceState* state) {
    DDraw::InternalSurface* rtSurf = state->renderTargetAddr
        ? DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr) : nullptr;
    DDraw::InternalSurface* zSurf = (rtSurf && rtSurf->zBufferAddr)
        ? DDraw::DDrawSurfaceInternal::GetSurface(rtSurf->zBufferAddr) : nullptr;
    if (!zSurf || zSurf->uniquenessValue == state->depthSyncUniqueness) return;
    if (!SyncDepthBufferToGpu(state, true)) return; // counter moved but bytes didn't

    if (!SubmitSceneAndWait(state)) return;
    SyncDepthBufferToGpu(state);
    BeginSceneRecording(state);
}

// Continues a scene that OnRenderTargetAccess flushed: picks up whatever DirectDraw
// wrote to the render target (and z-buffer) meanwhile, then records into a new pass.
static void ResumeSuspendedScene(D3DDeviceState* state) {
    if (!state->sceneSuspended) return;
    state->sceneSuspended = false;
    ResetSceneWork(state); // the suspension wrote everything back
    SyncRenderTargetToGpu(state);
    SyncDepthBufferToGpu(state);
    BeginSceneRecording(state);
}

// Row converters for WriteBackRenderTarget. Source pixels are R8G8B8A8 bytes
// (R in the low byte). SSE2 does four pixels per step; the scalar tail and the
// non-x86 build use the same formulas.
#if defined(__SSE2__)
#include <emmintrin.h>
#include "ddraw_errors.h"
#endif

static void ConvertRowRgbaTo565(const uint32_t* src, uint16_t* dst, uint32_t n, bool is555) {
    uint32_t x = 0;
#if defined(__SSE2__)
    const __m128i rMask = _mm_set1_epi32(0xF8), g565 = _mm_set1_epi32(0x7E0), g555 = _mm_set1_epi32(0x3E0);
    const __m128i bMask = _mm_set1_epi32(0x1F);
    auto pack = [](__m128i v0, __m128i v1) { // 32-bit lanes < 65536 -> 16-bit
        v0 = _mm_srai_epi32(_mm_slli_epi32(v0, 16), 16);
        v1 = _mm_srai_epi32(_mm_slli_epi32(v1, 16), 16);
        return _mm_packs_epi32(v0, v1);
    };
    for (; x + 8 <= n; x += 8) {
        __m128i v[2];
        for (int i = 0; i < 2; i++) {
            const __m128i px = _mm_loadu_si128((const __m128i*)(src + x + i * 4));
            __m128i r, g;
            if (is555) {
                r = _mm_slli_epi32(_mm_and_si128(px, rMask), 7);
                g = _mm_and_si128(_mm_srli_epi32(px, 6), g555);
            } else {
                r = _mm_slli_epi32(_mm_and_si128(px, rMask), 8);
                g = _mm_and_si128(_mm_srli_epi32(px, 5), g565);
            }
            const __m128i b = _mm_and_si128(_mm_srli_epi32(px, 19), bMask);
            v[i] = _mm_or_si128(_mm_or_si128(r, g), b);
        }
        _mm_storeu_si128((__m128i*)(dst + x), pack(v[0], v[1]));
    }
#endif
    for (; x < n; x++) {
        const uint32_t px = src[x];
        dst[x] = is555 ? (uint16_t)(((px & 0xF8u) << 7) | ((px >> 6) & 0x3E0u) | ((px >> 19) & 0x1Fu))
                       : (uint16_t)(((px & 0xF8u) << 8) | ((px >> 5) & 0x7E0u) | ((px >> 19) & 0x1Fu));
    }
}

static void ConvertRowRgbaToBgra(const uint32_t* src, uint32_t* dst, uint32_t n) {
    uint32_t x = 0;
#if defined(__SSE2__)
    const __m128i ag = _mm_set1_epi32((int)0xFF00FF00u), rb = _mm_set1_epi32(0x00FF00FF);
    for (; x + 4 <= n; x += 4) {
        const __m128i px = _mm_loadu_si128((const __m128i*)(src + x));
        __m128i swapped = _mm_or_si128(_mm_srli_epi32(_mm_and_si128(px, rb), 16),
                                       _mm_slli_epi32(_mm_and_si128(px, rb), 16));
        _mm_storeu_si128((__m128i*)(dst + x), _mm_or_si128(_mm_and_si128(px, ag), swapped));
    }
#endif
    for (; x < n; x++) { // swap R and B: RGBA bytes -> BGRA
        const uint32_t px = src[x];
        dst[x] = (px & 0xFF00FF00u) | ((px >> 16) & 0xFFu) | ((px & 0xFFu) << 16);
    }
}

// Reads the offscreen colour image back into the guest render target, so Blt, Lock
// and Flip see the rendered pixels.
// recorded: the scene's command buffer already copied the image into the
// readback buffer (RecordReadback before its submit), so no second GPU trip.
static bool WriteBackRenderTarget(D3DDeviceState* state, bool recorded = false) {
    PerfScope writebackTime{g_perf.writebackMs};
    state->readbackScenes = 4; // the CPU reads this target: record the readback in the next scenes' submits
    const size_t frameBytes = (size_t)state->width * state->height * 4;
    uint64_t perfT = PerfNowNs(); // FL_PERF
    std::vector<uint8_t> fallbackPixels;
    const uint8_t* pixelData = recorded ? VulkanBridge::Get().ReadbackData(frameBytes) : nullptr;
    if (!pixelData) {
        PerfScope readbackTime{g_perf.readbackMs};
        VulkanBridge::Get().ReadbackImage(state->offscreenImage, state->width, state->height, fallbackPixels);
        if (fallbackPixels.size() >= frameBytes) pixelData = fallbackPixels.data();
    }
    if (pixelData) {
        g_perf.readbacks++;
        g_perf.readbackBytes += frameBytes;
    }
    g_enginePerf.wbReadbackNs.fetch_add(PerfNowNs() - perfT); // FL_PERF
    s_rtAccessPerf.readback += PerfNowNs() - perfT;
    perfT = PerfNowNs();

    if (!pixelData) {
        std::cerr << "[D3DInternal] Failed to readback pixels" << std::endl;
        return false;
    }

    LOG_INFO << "[D3DInternal] Read back " << frameBytes << " bytes. Blitting to window..." << std::endl;
    
    // Write back rendered pixels to the D3D render target surface's guest memory
    // so subsequent Blt operations from this surface find the correct pixels.
    if (state->renderTargetAddr) {
        DDraw::InternalSurface* rtSurf = DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr);
        if (rtSurf && rtSurf->guestBufferAddr) {
            uint8_t* guestBuf = Host::GetEngine()->GetPointer(rtSurf->guestBufferAddr);
            if (guestBuf) {
                size_t copyBytes = std::min<size_t>(frameBytes, (size_t)rtSurf->height * rtSurf->pitch);
                size_t srcPitch = state->width * 4;
                const bool is555 = rtSurf->bpp == 16 && RenderTargetIs555(rtSurf);
                // Only rows the scene drew to or cleared can differ from guest memory
                // (SyncRenderTargetToGpu uploaded every other change before the scene).
                const bool snapshotValid = state->writebackSurface == state->renderTargetAddr &&
                    state->writebackSnapshot.size() == (size_t)rtSurf->height * rtSurf->pitch;
                uint32_t rowBegin = 0, rowEnd = state->height;
                if (snapshotValid) {
                    rowBegin = state->gpuDirtyRowBegin;
                    rowEnd = state->gpuDirtyRowEnd;
                    UnionRows(rowBegin, rowEnd, state->drawnRowBegin, state->drawnRowEnd);
                }
                rowEnd = std::min(rowEnd, std::min(rtSurf->height, state->height));
                for (uint32_t y = rowBegin; y < rowEnd; y++) {
                    uint8_t* dstRow = guestBuf + y * rtSurf->pitch;
                    const uint32_t* srcRow = (const uint32_t*)(pixelData + y * srcPitch); // R8G8B8A8 bytes
                    if (rtSurf->bpp == 32) {
                        ConvertRowRgbaToBgra(srcRow, (uint32_t*)dstRow, std::min<uint32_t>(state->width, rtSurf->pitch / 4));
                    } else if (rtSurf->bpp == 16) {
                        ConvertRowRgbaTo565(srcRow, (uint16_t*)dstRow, std::min<uint32_t>(state->width, rtSurf->pitch / 2), is555);
                    } else {
                        memcpy(dstRow, srcRow, std::min((size_t)rtSurf->pitch, srcPitch));
                    }
                }
                if (rowEnd > rowBegin) rtSurf->MarkDirty();
                g_enginePerf.wbConvertNs.fetch_add(PerfNowNs() - perfT); // FL_PERF
                s_rtAccessPerf.convert += PerfNowNs() - perfT;
                perfT = PerfNowNs();
                if (snapshotValid) {
                    if (rowEnd > rowBegin) {
                        const size_t off = (size_t)rowBegin * rtSurf->pitch;
                        const size_t bytes = (size_t)(rowEnd - rowBegin) * rtSurf->pitch;
                        std::memcpy(state->writebackSnapshot.data() + off, guestBuf + off, bytes);
                    }
                    state->colorSyncUniqueness = rtSurf->uniquenessValue;
                } else {
                    SnapshotRenderTarget(state);
                }
                state->drawnRowBegin = state->drawnRowEnd = 0;
                state->gpuDirtyRowBegin = state->gpuDirtyRowEnd = 0;
                state->gpuColorDirty = false;
                g_enginePerf.wbSnapshotNs.fetch_add(PerfNowNs() - perfT); // FL_PERF
                LOG_INFO << "[D3DInternal] Wrote back " << copyBytes << " bytes to render target guest buffer 0x"
                          << std::hex << rtSurf->guestBufferAddr << std::dec << std::endl;
            } else {
                std::cerr << "[D3DInternal] Warning: cannot get guest pointer for render target buffer" << std::endl;
            }
        } else {
            std::cerr << "[D3DInternal] Warning: render target surface not found" << std::endl;
        }
    }
    return true;
}

// The readback buffer still holds the copy this device's last EndScene recorded.
// Call only after that scene's fence completed.
static bool HasRecordedReadback(const D3DDeviceState* state) {
    return state->readbackGeneration != 0 &&
           state->readbackGeneration == VulkanBridge::Get().ReadbackGeneration();
}

// Copies rendering EndScene left on the GPU to guest memory (no-op if none).
static void ResolveDeferredWriteback(D3DDeviceState* state) {
    if (!state->gpuColorDirty || state->inScene) return;
    if (WaitForScene(state)) WriteBackRenderTarget(state, HasRecordedReadback(state));
}

bool D3DInternal::ResolvePendingWriteback(uint32_t surfAddr) {
    // Callers pass the interface they got, which may be a version wrapper
    // (QueryInterface); devices track the underlying surface.
    surfAddr = ResolveSurfaceWrapper(surfAddr);
    bool wrote = false;
    for (auto& [addr, state] : s_devices) {
        if (state->renderTargetAddr != surfAddr || !state->gpuColorDirty) continue;
        ResolveDeferredWriteback(state);
        wrote |= !state->gpuColorDirty;
    }
    return wrote;
}

int D3DInternal::BeginScene(uint32_t deviceAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) {
        std::cerr << "[D3DInternal] BeginScene: Invalid device" << std::endl;
        return DDERR_INVALIDOBJECT;
    }
    
    if (state->inScene) {
        if (state->implicitScene) {
            // A draw already opened this scene on the game's behalf; its own
            // BeginScene now just claims it.
            state->implicitScene = false;
            return 0;
        }
        std::cerr << "[D3DInternal] BeginScene: Already in scene" << std::endl;
        return D3DERR_SCENE_IN_SCENE;
    }
    // The previous scene may still be using the command buffer, color staging,
    // vertex stream and texture descriptors. The next scene reuses them all.
    {
        PerfScope timer{g_perf.beginWaitMs};
        if (!WaitForScene(state)) return DDERR_GENERIC;
    }
    
    ResetSceneWork(state);
    {
        PerfScope timer{g_perf.beginColorMs};
        SyncRenderTargetToGpu(state);
    }
    {
        PerfScope timer{g_perf.beginDepthMs};
        SyncDepthBufferToGpu(state);
    }
    PerfScope setupTimer{g_perf.beginSetupMs};
    bool clearDepth = !state->depthPrimed;
    if (clearDepth) {
        VulkanBridge::Get().PrepareDepthImage(state->depthImage);
        if (state->msaa) D3DMsaaImpl::PrepareDepth(state);
        state->depthPrimed = true;
    }

    state->inScene = true;
    state->everBeganScene = true;
    g_perf.scenes++;
    state->streamOffset = 0;
    state->tnlOffset = 0; // the previous scene's fence completed in WaitForScene
    state->tnlLastOffset = -1;
    g_perf.sceneBegin = PerfClock::now(); // FL_PERF
    if (g_perf.lastEnd.time_since_epoch().count()) g_perf.outsideMs += std::chrono::duration<double, std::milli>(g_perf.sceneBegin - g_perf.lastEnd).count();
    
    // Reset command buffer from previous frame
    if (vkResetCommandBuffer(state->commandBuffer, 0) != VK_SUCCESS) {
        std::cerr << "[D3DInternal] Failed to reset command buffer" << std::endl;
        state->inScene = false;
        return DDERR_GENERIC;
    }
    
    // Begin command buffer
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    
    if (vkBeginCommandBuffer(state->commandBuffer, &beginInfo) != VK_SUCCESS) {
        std::cerr << "[D3DInternal] Failed to begin command buffer" << std::endl;
        state->inScene = false;
        return DDERR_GENERIC;
    }
    RecordStagedColorUpload(state);
    if (state->msaa) D3DMsaaImpl::RecordColorLoad(state, state->commandBuffer);
    
    // Begin render pass
    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = state->renderPass;
    renderPassInfo.framebuffer = state->framebuffer;
    renderPassInfo.renderArea.offset = {0, 0};
    renderPassInfo.renderArea.extent = {state->width, state->height};
    
    // Both attachments LOAD (see CreateRenderPass): nothing is cleared implicitly.
    renderPassInfo.clearValueCount = 0;
    renderPassInfo.pClearValues = nullptr;

    vkCmdBeginRenderPass(state->commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
    ResetBoundState(state);

    if (clearDepth) { // first scene: the z-buffer's contents are still undefined
        NoteSceneWork(state);
        VkClearAttachment att{};
        att.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        att.clearValue.depthStencil.depth = 1.0f;
        VkClearRect rect{};
        rect.rect.extent = {state->width, state->height};
        rect.layerCount = 1;
        vkCmdClearAttachments(state->commandBuffer, 1, &att, 1, &rect);
    }
    for (const auto& pc : state->pendingClears) {
        std::vector<VkClearRect> rects;
        for (const auto& r : pc.rects) {
            VkClearRect cr{};
            cr.rect.offset = {r.x, r.y};
            cr.rect.extent = {r.w, r.h};
            cr.layerCount = 1;
            rects.push_back(cr);
        }
        RecordClear(state, pc.flags, pc.color, pc.z, rects);
    }
    state->pendingClears.clear();
    for (const auto& pc : state->pendingDepthClears) {
        NoteSceneWork(state);
        VkClearAttachment att{};
        att.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        att.clearValue.depthStencil.depth = pc.depth;
        VkClearRect rect{};
        rect.rect.offset = {pc.x, pc.y};
        rect.rect.extent = {pc.w, pc.h};
        rect.layerCount = 1;
        vkCmdClearAttachments(state->commandBuffer, 1, &att, 1, &rect);
    }
    state->pendingDepthClears.clear();

    // Set viewport
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = (float)state->width;
    viewport.height = (float)state->height;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(state->commandBuffer, 0, 1, &viewport);
    
    // Set scissor
    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = {state->width, state->height};
    vkCmdSetScissor(state->commandBuffer, 0, 1, &scissor);

    EnsureCommandRing(state);
    state->gs->drawEnabled = state->gs->ringBase ? 1u : 0u; // DrawPrimitive stub may record
    return 0; // D3D_OK
}

int D3DInternal::EndScene(uint32_t deviceAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) {
        std::cerr << "[D3DInternal] EndScene: Invalid device" << std::endl;
        return DDERR_INVALIDOBJECT;
    }
    
    if (!state->inScene) {
        std::cerr << "[D3DInternal] EndScene: Not in scene" << std::endl;
        return D3DERR_SCENE_NOT_IN_SCENE;
    }
    
    state->inScene = false;
    state->implicitScene = false;
    state->gs->drawEnabled = 0; // GetDeviceState above replayed what the scene recorded
    g_perf.sceneMs += MsSince(g_perf.sceneBegin); // FL_PERF
    auto perfT = PerfClock::now();

    // Flushed for a DirectDraw access and nothing drawn since: guest memory already
    // holds the scene, and the next BeginScene uploads whatever DirectDraw changed.
    if (state->sceneSuspended) {
        state->sceneSuspended = false;
        return 0; // D3D_OK
    }
    // Nothing drawn or cleared: guest memory already matches, skip the submit and the
    // readback (the next BeginScene resets the command buffer).
    if (!state->sceneHasWork) {
        DiscardScene(state);
        return 0; // D3D_OK
    }

    // End render pass
    vkCmdEndRenderPass(state->commandBuffer);
    // Copy the frame out in the same submit; it is read only when a CPU consumer
    // (Flip, Lock, Blt) needs it. A separate readback submit per flip costs a
    // second GPU round trip and an extra full-frame copy.
    // Only while the CPU has been reading the render target: a game that flips straight
    // from the GPU image never needs the full-frame copy, and the first CPU read after a
    // stretch of such frames takes one synchronous readback instead.
    state->readbackGeneration = 0;
    if (state->readbackScenes > 0) {
        --state->readbackScenes;
        if (VulkanBridge::Get().RecordReadback(state->commandBuffer, state->offscreenImage,
                                               state->width, state->height))
            state->readbackGeneration = VulkanBridge::Get().ReadbackGeneration();
    }

    // End command buffer
    if (vkEndCommandBuffer(state->commandBuffer) != VK_SUCCESS) {
        std::cerr << "[D3DInternal] Failed to end command buffer" << std::endl;
        return DDERR_INVALIDPARAMS;
    }
    
    LOG_INFO << "[D3DInternal] Submitting command buffer..." << std::endl;

    VkDevice device = VulkanBridge::Get().GetDevice();
    if (state->sceneFence == nullptr) {
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (vkCreateFence(device, &fenceInfo, nullptr, &state->sceneFence) != VK_SUCCESS)
            return DDERR_GENERIC;
    } else if (vkResetFences(device, 1, &state->sceneFence) != VK_SUCCESS) {
        return DDERR_GENERIC;
    }

    // Submit without waiting: BeginScene and CPU access (OnRenderTargetAccess) wait
    // on the scene fence. Scene resources are freed by WaitForScene.
    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &state->commandBuffer;
    {
        const auto submitStart = PerfClock::now();
        std::lock_guard<std::recursive_mutex> qlock(VulkanQueueMutex());
        const VkResult sr = vkQueueSubmit(VulkanBridge::Get().GetGraphicsQueue(), 1, &submitInfo, state->sceneFence);
        g_perf.submitCallMs += MsSince(submitStart);
        if (sr != VK_SUCCESS) {
            // -4 = VK_ERROR_DEVICE_LOST: every later submit fails too
            std::cerr << "[D3DInternal] Scene submit failed VkResult=" << (int)sr << std::endl;
            return DDERR_INVALIDPARAMS;
        }
        state->scenePending = true;
        // These uploads belong to the submitted command buffer. An empty later
        // scene must not requeue them and restore stale guest pixels over the GPU.
        state->colorRecordedBegin = state->colorRecordedEnd = 0;
        if (PerfReportEnabled()) {
            s_lastSceneSubmitNs = PerfNowNs();
            const uint64_t draws = (uint64_t)g_perf.draws;
            s_lastSceneDraws = draws >= s_drawsAtSceneSubmit ? draws - s_drawsAtSceneSubmit : draws;
            s_drawsAtSceneSubmit = draws;
        }
    }
    g_perf.submitMs += MsSince(perfT); perfT = PerfClock::now(); // FL_PERF

    UnionRows(state->gpuDirtyRowBegin, state->gpuDirtyRowEnd,
              state->drawnRowBegin, state->drawnRowEnd);
    state->gpuColorDirty = true;
    // The primary is read lock-free by the present paths (main thread, deferred
    // present thread), which can't call OnRenderTargetAccess: write it back now.
    DDraw::InternalSurface* rtSurf = DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr);
    if (!DeferredWritebackEnabled() || (rtSurf && rtSurf->isPrimary)) ResolveDeferredWriteback(state);
    g_perf.cleanupMs += MsSince(perfT); // FL_PERF
    g_perf.frames++; g_perf.lastEnd = PerfClock::now(); PerfMaybeReport();
    return 0; // D3D_OK
}

int D3DInternal::Clear(uint32_t deviceAddr, uint32_t count, uint32_t rectsAddr, uint32_t flags, uint32_t color, float z, uint32_t stencil,
                       const uint32_t* clip) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) {
        std::cerr << "[D3DInternal] Clear: Invalid device" << std::endl;
        return DDERR_INVALIDOBJECT;
    }
    
    // D3DCLEAR_TARGET = 0x00000001
    // D3DCLEAR_ZBUFFER = 0x00000002
    // D3DCLEAR_STENCIL = 0x00000004
    
    LOG_INFO << "[D3DInternal] Clear: flags=0x" << std::hex << flags 
              << " color=0x" << color << std::dec 
              << " z=" << z << " stencil=" << stencil << std::endl;
    
    // Store clear color for potential use
    if (flags & 0x00000001) { // D3DCLEAR_TARGET
        state->clearColor = color;
    }
    if (!(flags & 0x00000003)) return 0; // stencil only: no stencil buffer to clear

    // No rects clears the whole viewport; rects (D3DRECT: x1,y1,x2,y2) are clipped to it.
    const uint32_t cx = clip ? clip[0] : state->viewport.dwX, cy = clip ? clip[1] : state->viewport.dwY;
    const uint32_t cw = clip ? clip[2] : state->viewport.dwWidth, ch = clip ? clip[3] : state->viewport.dwHeight;
    int32_t vx1 = (int32_t)std::min(cx, state->width);
    int32_t vy1 = (int32_t)std::min(cy, state->height);
    int32_t vx2 = (int32_t)std::min<uint64_t>((uint64_t)cx + cw, state->width);
    int32_t vy2 = (int32_t)std::min<uint64_t>((uint64_t)cy + ch, state->height);
    std::vector<VkClearRect> clearRects;
    auto addRect = [&](int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
        x1 = std::max(x1, vx1); y1 = std::max(y1, vy1);
        x2 = std::min(x2, vx2); y2 = std::min(y2, vy2);
        if (x2 <= x1 || y2 <= y1) return;
        VkClearRect r{};
        r.rect.offset = {x1, y1};
        r.rect.extent = {(uint32_t)(x2 - x1), (uint32_t)(y2 - y1)};
        r.layerCount = 1;
        clearRects.push_back(r);
    };
    if (count && rectsAddr && s_engine) {
        for (uint32_t i = 0; i < count; i++) {
            uint32_t base = rectsAddr + i * 16;
            addRect((int32_t)s_engine->Read32(base), (int32_t)s_engine->Read32(base + 4),
                    (int32_t)s_engine->Read32(base + 8), (int32_t)s_engine->Read32(base + 12));
        }
    } else {
        addRect(vx1, vy1, vx2, vy2);
    }
    if (clearRects.empty()) return 0;

    // Clear is legal outside BeginScene/EndScene. Running it as a scene of its own
    // costs a submit, a GPU wait and a full render-target readback, every frame for
    // games that clear before BeginScene (Unreal), so it waits for the next scene.
    if (!state->inScene) {
        D3DDeviceState::PendingClear pc{flags, color, z, {}};
        for (const VkClearRect& r : clearRects)
            pc.rects.push_back({r.rect.offset.x, r.rect.offset.y, r.rect.extent.width, r.rect.extent.height});
        state->pendingClears.push_back(std::move(pc));
        return 0; // D3D_OK
    }
    ResumeSuspendedScene(state);
    RecordClear(state, flags, color, z, clearRects);
    return 0; // D3D_OK
}

static void RecordClear(D3DDeviceState* state, uint32_t flags, uint32_t color, float z,
                        const std::vector<VkClearRect>& clearRects) {
    NoteSceneWork(state);
    if (flags & 0x00000001) {
        for (const VkClearRect& r : clearRects)
            NoteSceneWork(state, (uint32_t)std::max(r.rect.offset.y, 0), (uint32_t)std::max(r.rect.offset.y, 0) + r.rect.extent.height);
    }
    VkClearAttachment atts[2];
    uint32_t attCount = 0;
    if (flags & 0x00000001) {
        VkClearAttachment& a = atts[attCount++];
        a = VkClearAttachment{};
        a.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        a.colorAttachment = 0;
        a.clearValue.color.float32[0] = ((color >> 16) & 0xFF) / 255.0f;
        a.clearValue.color.float32[1] = ((color >> 8) & 0xFF) / 255.0f;
        a.clearValue.color.float32[2] = (color & 0xFF) / 255.0f;
        // A target with an alpha channel keeps the clear's alpha (DESTALPHA blending
        // reads it; ddraw visual test_blend); without one it reads as opaque.
        DDraw::InternalSurface* rt = DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr);
        a.clearValue.color.float32[3] = (rt && rt->aBitMask) ? ((color >> 24) & 0xFF) / 255.0f : 1.0f;
    }
    if (flags & 0x00000002) {
        VkClearAttachment& a = atts[attCount++];
        a = VkClearAttachment{};
        a.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        a.clearValue.depthStencil.depth = std::min(1.0f, std::max(0.0f, z));
    }
    vkCmdClearAttachments(state->commandBuffer, attCount, atts, (uint32_t)clearRects.size(), clearRects.data());
}

void D3DInternal::FlushPendingClears(uint32_t surfAddr) {
    // Callers pass the interface they got, which may be a version wrapper
    // (QueryInterface); devices track the underlying surface.
    surfAddr = ResolveSurfaceWrapper(surfAddr);
    if (!surfAddr) return;
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    for (auto& [addr, state] : s_devices) {
        if (state->inScene || state->pendingClears.empty()) continue;
        DDraw::InternalSurface* rtSurf = state->renderTargetAddr
            ? DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr) : nullptr;
        if (state->renderTargetAddr != surfAddr && !(rtSurf && rtSurf->zBufferAddr == surfAddr)) continue;
        // An empty scene: BeginScene records the clears, EndScene writes them back.
        if (BeginScene(addr) == 0) EndScene(addr);
        else state->pendingClears.clear();
    }
}

void D3DInternal::OnDepthFill(uint32_t zSurfAddr, int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t fillDepth) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    DDraw::InternalSurface* zSurf = DDraw::DDrawSurfaceInternal::GetSurface(zSurfAddr);
    if (!zSurf || !s_engine) return;
    const uint32_t bits = zSurf->bpp >= 32 ? 32 : (zSurf->bpp == 24 ? 24 : 16);
    const double maxZ = bits == 32 ? 4294967295.0 : (double)((1u << bits) - 1);
    const float depth = (float)std::min(1.0, (double)fillDepth / maxZ);
    FlushPendingClears(zSurfAddr);

    for (auto& [addr, state] : s_devices) {
        DDraw::InternalSurface* rtSurf = state->renderTargetAddr
            ? DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr) : nullptr;
        if (!rtSurf || rtSurf->zBufferAddr != zSurfAddr) continue;

        const bool synced = (zSurf->bpp == 16 || zSurf->bpp == 32) && state->depthSyncSurface == zSurfAddr &&
                            state->depthSnapshot.size() == (size_t)zSurf->height * zSurf->pitch;
        if (synced && !state->inScene) {
            // Outside a scene the next BeginScene uploads these rows from guest memory,
            // which also keeps depth the game writes there after the fill (Revenant-style).
            if (state->depthForceEnd <= state->depthForceBegin) {
                state->depthForceBegin = (uint32_t)y1;
                state->depthForceEnd = (uint32_t)y2;
            } else {
                state->depthForceBegin = std::min(state->depthForceBegin, (uint32_t)y1);
                state->depthForceEnd = std::max(state->depthForceEnd, (uint32_t)y2);
            }
            continue;
        }
        if (synced) {
            // Mid-scene: clear the attachment directly and record the filled bytes so
            // the z-buffer sync does not re-upload the fill as game-written depth.
            if (uint8_t* guestBuf = s_engine->GetPointer(zSurf->guestBufferAddr)) {
                size_t off = (size_t)y1 * zSurf->pitch;
                memcpy(state->depthSnapshot.data() + off, guestBuf + off, (size_t)(y2 - y1) * zSurf->pitch);
            }
            state->depthSyncUniqueness = zSurf->uniquenessValue;
        }

        int32_t cx2 = std::min(x2, (int32_t)state->width), cy2 = std::min(y2, (int32_t)state->height);
        if (cx2 <= x1 || cy2 <= y1) continue;
        const uint32_t w = (uint32_t)(cx2 - x1), h = (uint32_t)(cy2 - y1);
        if (state->inScene) {
            ResumeSuspendedScene(state);
            NoteSceneWork(state);
            VkClearAttachment a{};
            a.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            a.clearValue.depthStencil.depth = depth;
            VkClearRect r{};
            r.rect.offset = {x1, y1};
            r.rect.extent = {w, h};
            r.layerCount = 1;
            vkCmdClearAttachments(state->commandBuffer, 1, &a, 1, &r);
        } else {
            state->pendingDepthClears.push_back({x1, y1, w, h, depth});
        }
    }
}

// A Blt into a render target's z-buffer: the next depth sync re-uploads these rows
// even if the guest bytes are unchanged. The GPU image holds depth the models wrote
// there, which guest memory never sees, so Revenant restoring a region's background
// depth writes the same bytes and the row diff alone would keep the stale model depth.
void D3DInternal::OnDepthWrite(uint32_t zSurfAddr, int32_t y1, int32_t y2) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    if (y2 <= y1) return;
    const uint32_t b = (uint32_t)std::max(y1, 0), e = (uint32_t)std::max(y2, 0);
    for (auto& [addr, state] : s_devices) {
        if (state->depthSyncSurface != zSurfAddr) continue; // unsynced: next sync uploads it all
        if (state->depthForceEnd <= state->depthForceBegin) {
            state->depthForceBegin = b;
            state->depthForceEnd = e;
        } else {
            state->depthForceBegin = std::min(state->depthForceBegin, b);
            state->depthForceEnd = std::max(state->depthForceEnd, e);
        }
    }
}

// --- Direct flip (D3D frames presented from the GPU) ---
// Flip runs on the game thread and the main thread presents (its pump reads the
// primary's guest memory every tick). A direct flip copies the back buffer's colour
// image into this GPU front copy instead of reading it back; the pump presents the
// copy while it is valid, and the primary's guest memory goes stale until the CPU
// touches the primary (MaterializeFront) or the CPU flip path rewrites it.
namespace {
struct GpuFront {
    std::mutex m;                     // image lifetime vs the main thread's present
    VkImage image = nullptr;          // RGBA8, TRANSFER_SRC_OPTIMAL between copies
    VkDeviceMemory memory = nullptr;
    VkImageView view = nullptr;       // storage view for the 16-bit quantize pass
    uint32_t w = 0, h = 0;
    VkCommandBuffer cmd = nullptr;    // the copy; game thread only
    VkFence fence = nullptr;
    bool submitted = false;
    std::atomic<uint32_t> primaryAddr{0}; // primary the copy stands for; 0 = none
} s_front;
}

// Brings the primary's guest memory up to date from the GPU front copy.
static void MaterializeFront(uint32_t primaryAddr) {
    std::lock_guard<std::mutex> fl(s_front.m);
    if (s_front.primaryAddr.load() != primaryAddr) return;
    s_front.primaryAddr = 0;
    DDraw::InternalSurface* prim = DDraw::DDrawSurfaceInternal::GetSurface(primaryAddr);
    if (!prim || !prim->guestBufferAddr || (prim->bpp != 32 && prim->bpp != 16) || !s_front.image ||
        !Host::GetEngine()) return;
    uint8_t* guestBuf = Host::GetEngine()->GetPointer(prim->guestBufferAddr);
    if (!guestBuf) return;
    std::vector<uint8_t> pixels; // EndSingleTimeCommands waits idle, so the copy is done
    VulkanBridge::Get().ReadbackTransferSrcImage(s_front.image, s_front.w, s_front.h, pixels);
    if (pixels.size() < (size_t)s_front.w * s_front.h * 4) return;
    g_perf.readbacks++;
    g_perf.readbackBytes += pixels.size();
    const uint32_t rows = std::min(s_front.h, prim->height);
    if (prim->bpp == 16) {
        // The copy was quantized to what the 16-bit path shows: truncating recovers the pixels.
        const uint32_t cols = std::min<uint32_t>(s_front.w, prim->pitch / 2);
        const bool is555 = RenderTargetIs555(prim);
        for (uint32_t y = 0; y < rows; y++)
            ConvertRowRgbaTo565((const uint32_t*)(pixels.data() + (size_t)y * s_front.w * 4),
                                (uint16_t*)(guestBuf + (size_t)y * prim->pitch), cols, is555);
    } else {
        const uint32_t cols = std::min<uint32_t>(s_front.w, prim->pitch / 4);
        for (uint32_t y = 0; y < rows; y++)
            ConvertRowRgbaToBgra((const uint32_t*)(pixels.data() + (size_t)y * s_front.w * 4),
                                 (uint32_t*)(guestBuf + (size_t)y * prim->pitch), cols);
    }
    LOG_INFO << "[D3DInternal] Primary 0x" << std::hex << primaryAddr << std::dec
             << " materialized from the GPU front copy" << std::endl;
}

// Copies the device's colour image into the front copy (one submit, not waited on).
// quantize16: a 16-bit flip chain; the copy is reduced to the 565/555 pixels the CPU
// path would present (front_quantize16.comp), is555 picking the format.
static bool CopyToFront(D3DDeviceState* state, bool quantize16 = false, bool is555 = false) {
    VkDevice device = VulkanBridge::Get().GetDevice();
    if (!s_front.image || s_front.w != state->width || s_front.h != state->height) {
        if (s_front.image) {
            { std::lock_guard<std::recursive_mutex> ql(VulkanQueueMutex()); vkDeviceWaitIdle(device); }
            if (s_front.view) vkDestroyImageView(device, s_front.view, nullptr);
            vkDestroyImage(device, s_front.image, nullptr);
            vkFreeMemory(device, s_front.memory, nullptr);
            s_front.image = nullptr;
            s_front.memory = nullptr;
            s_front.view = nullptr;
        }
        VulkanBridge::Get().CreateImage(state->width, state->height, VK_FORMAT_R8G8B8A8_UNORM,
                                        VK_IMAGE_TILING_OPTIMAL,
                                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, s_front.image, s_front.memory);
        if (!s_front.image) return false;
        s_front.view = VulkanBridge::Get().CreateImageView(s_front.image, VK_FORMAT_R8G8B8A8_UNORM);
        s_front.w = state->width;
        s_front.h = state->height;
    }
    if (!s_front.cmd) s_front.cmd = VulkanBridge::Get().AllocateCommandBuffer();
    if (!s_front.fence) {
        VkFenceCreateInfo fi{};
        fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (vkCreateFence(device, &fi, nullptr, &s_front.fence) != VK_SUCCESS) s_front.fence = nullptr;
    }
    if (!s_front.cmd || !s_front.fence) return false;
    if (s_front.submitted) {
        if (WaitFenceSpin(device, s_front.fence) != VK_SUCCESS) return false;
        s_front.submitted = false;
    }
    vkResetFences(device, 1, &s_front.fence);
    vkResetCommandBuffer(s_front.cmd, 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(s_front.cmd, &bi);
    VkCommandBuffer cmd = s_front.cmd;
    auto barrier = [cmd](VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess,
                         VkAccessFlags dstAccess, VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        b.subresourceRange.levelCount = 1;
        b.subresourceRange.layerCount = 1;
        b.srcAccessMask = srcAccess;
        b.dstAccessMask = dstAccess;
        vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    // The scene's colour writes (an earlier submit on this queue) finish before the copy;
    // the previous front copy's present blits (also earlier) finish before it is overwritten.
    barrier(state->offscreenImage, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    barrier(s_front.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkImageCopy copy{};
    copy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.srcSubresource.layerCount = 1;
    copy.dstSubresource = copy.srcSubresource;
    copy.extent = {state->width, state->height, 1};
    vkCmdCopyImage(cmd, state->offscreenImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   s_front.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    if (quantize16) {
        barrier(s_front.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        D3DGpuBltImpl::RecordQuantize16(cmd, s_front.view, state->width, state->height, is555);
        barrier(s_front.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    } else {
        barrier(s_front.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    }
    // Hand the colour image back in the layout the next scene renders in.
    barrier(state->offscreenImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) return false;
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    std::lock_guard<std::recursive_mutex> ql(VulkanQueueMutex());
    if (vkQueueSubmit(VulkanBridge::Get().GetGraphicsQueue(), 1, &si, s_front.fence) != VK_SUCCESS) return false;
    s_front.submitted = true;
    return true;
}

// FL_D3D_DIRECT_FLIP=0: always flip through guest memory.
static bool DirectFlipEnabled() {
    static const bool enabled = [] {
        const char* v = std::getenv("FL_D3D_DIRECT_FLIP");
        return !(v && v[0] == '0');
    }();
    return enabled;
}

bool D3DInternal::TryDirectFlip(uint32_t backAddr, uint32_t primaryAddr) {
    if (!DirectFlipEnabled() || !backAddr || !primaryAddr ||
        Host::s_ddrawBackend != Host::RenderBackend::Native_Vulkan_2D)
        return false;
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    backAddr = ResolveSurfaceWrapper(backAddr);
    primaryAddr = ResolveSurfaceWrapper(primaryAddr);
    DDraw::InternalSurface* prim = DDraw::DDrawSurfaceInternal::GetSurface(primaryAddr);
    DDraw::InternalSurface* back = DDraw::DDrawSurfaceInternal::GetSurface(backAddr);
    if (!prim || !back || prim->bpp != back->bpp || (prim->bpp != 32 && prim->bpp != 16) ||
        prim->width != back->width || prim->height != back->height) return false;
    // A 16-bit chain is quantized on the GPU to the pixels the CPU path presents; the
    // primary's format has to be the one the render target is written back in.
    const bool quantize16 = prim->bpp == 16;
    const bool is555 = quantize16 && RenderTargetIs555(back);
    if (quantize16 && RenderTargetIs555(prim) != is555) return false;
    for (auto& [addr, state] : s_devices) {
        if (state->renderTargetAddr != backAddr) continue;
        // Only a frame that exists solely on the GPU: after a writeback guest memory is
        // current and the normal path presents it.
        if (state->inScene || state->sceneSuspended || !state->gpuColorDirty || !state->offscreenImage ||
            state->width != prim->width || state->height != prim->height) return false;
        D3DGpuBltImpl::Flush(state); // Blts since the scene: submitted before the copy
        std::lock_guard<std::mutex> fl(s_front.m);
        if (!CopyToFront(state, quantize16, is555)) {
            s_front.primaryAddr = 0;
            return false;
        }
        s_front.primaryAddr = primaryAddr;
        prim->MarkDirty(); // the pump presents it as a new frame
        g_perf.directFlips++;
        return true;
    }
    return false;
}

// The device whose render target surfAddr is, when a Blt into it can be recorded on the
// GPU: its newest pixels are there (EndScene deferred the writeback), no scene is open or
// suspended, and no out-of-scene clear waits for the next scene (it would land after the
// Blt). 16-bit targets only.
// FL_PERF: the first few Blts into a render target that stayed on the CPU path, and why.
void D3DInternal::NoteGpuBltSkipped(const char* reason, uint32_t surfAddr) {
    static int s_reported = 0;
    if (!PerfReportEnabled() || s_reported >= 10) return;
    s_reported++;
    std::cerr << "[PERF] GPU Blt skipped (" << reason << ") dest=0x" << std::hex << surfAddr << std::dec << std::endl;
}

static D3DDeviceState* GpuBltTargetDevice(const std::map<uint32_t, D3DDeviceState*>& devices, uint32_t surfAddr,
                                          bool report = false) {
    if (!D3DGpuBltImpl::Enabled() || !surfAddr) return nullptr;
    for (auto& [addr, state] : devices) {
        if (state->renderTargetAddr != surfAddr) continue;
        const char* why = state->inScene ? "in scene"
                        : state->sceneSuspended ? "scene suspended"
                        : !state->gpuColorDirty ? "frame already in guest memory"
                        : !state->offscreenImage ? "no colour image"
                        : !state->pendingClears.empty() ? "pending clear"
                        : !state->pendingDepthClears.empty() ? "pending depth fill" : nullptr;
        DDraw::InternalSurface* rt = DDraw::DDrawSurfaceInternal::GetSurface(surfAddr);
        if (!why && (!rt || rt->bpp != 16 || rt->isPrimary)) why = "target not a 16-bit back buffer";
        if (why) {
            if (report) D3DInternal::NoteGpuBltSkipped(why, surfAddr);
            return nullptr;
        }
        return state;
    }
    return nullptr;
}

bool D3DInternal::IsGpuBltTarget(uint32_t surfAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    return GpuBltTargetDevice(s_devices, ResolveSurfaceWrapper(surfAddr), true) != nullptr;
}

bool D3DInternal::TryGpuBlt(uint32_t destAddr, uint32_t srcAddr, int32_t srcX, int32_t srcY, int32_t dstX, int32_t dstY,
                            const std::vector<std::array<int32_t, 4>>& rects, bool useKey, uint32_t keyLow, uint32_t keyHigh) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    destAddr = ResolveSurfaceWrapper(destAddr);
    srcAddr = ResolveSurfaceWrapper(srcAddr);
    D3DDeviceState* state = GpuBltTargetDevice(s_devices, destAddr);
    DDraw::InternalSurface* rt = destAddr ? DDraw::DDrawSurfaceInternal::GetSurface(destAddr) : nullptr;
    DDraw::InternalSurface* src = srcAddr ? DDraw::DDrawSurfaceInternal::GetSurface(srcAddr) : nullptr;
    // The source is read from guest memory: it must not be a target the GPU holds newer
    // pixels of (Blt materialized it already, but a second device could still).
    bool srcOnGpu = false;
    for (auto& [addr, other] : s_devices)
        if (other->renderTargetAddr == srcAddr && other->gpuColorDirty) srcOnGpu = true;
    const bool ok = state && rt && src && srcAddr != destAddr && !srcOnGpu && !HasGpuFront(srcAddr) &&
                    src->bpp == 16 && !src->fourCC && !src->yuvFourCC &&
                    RenderTargetIs555(src) == RenderTargetIs555(rt);
    D3DGpuBltImpl::Request req;
    if (ok) {
        req.src = src;
        req.srcAddr = srcAddr;
        req.srcX = srcX;
        req.srcY = srcY;
        req.dstX = dstX;
        req.dstY = dstY;
        req.useKey = useKey;
        req.keyLow = keyLow;
        req.keyHigh = keyHigh;
        req.is555 = RenderTargetIs555(rt);
        for (const auto& r : rects) {
            // Inside the colour image, and reading only source pixels that exist.
            const int32_t x1 = std::max(r[0], 0), y1 = std::max(r[1], 0);
            const int32_t x2 = std::min<int32_t>(r[0] + r[2], (int32_t)state->width);
            const int32_t y2 = std::min<int32_t>(r[1] + r[3], (int32_t)state->height);
            if (x2 <= x1 || y2 <= y1) continue;
            const int32_t sx1 = srcX + (x1 - dstX), sy1 = srcY + (y1 - dstY);
            const int32_t sx2 = srcX + (x2 - dstX), sy2 = srcY + (y2 - dstY);
            if (sx1 < 0 || sy1 < 0 || sx2 > (int32_t)src->width || sy2 > (int32_t)src->height) {
                req.rects.clear(); // the CPU path's edge handling decides these
                break;
            }
            req.rects.push_back({x1, y1, x2 - x1, y2 - y1});
        }
    }
    if (!ok || req.rects.empty() || !D3DGpuBltImpl::Record(state, req)) {
        g_perf.gpuBltFallbacks++;
        NoteGpuBltSkipped(!ok ? "source not usable" : req.rects.empty() ? "rects outside the source" : "recording failed",
                          destAddr);
        return false;
    }
    for (const auto& r : req.rects)
        UnionRows(state->gpuDirtyRowBegin, state->gpuDirtyRowEnd, (uint32_t)r.y, (uint32_t)(r.y + r.h));
    // The readback the last scene recorded predates the Blt: a CPU reader must read again.
    state->readbackGeneration = 0;
    g_perf.gpuBlts++;
    return true;
}

void D3DInternal::InvalidateFront(uint32_t primaryAddr) {
    primaryAddr = ResolveSurfaceWrapper(primaryAddr);
    uint32_t expected = primaryAddr;
    s_front.primaryAddr.compare_exchange_strong(expected, 0);
}

bool D3DInternal::HasGpuFront(uint32_t primaryAddr) {
    return primaryAddr && s_front.primaryAddr.load(std::memory_order_acquire) == primaryAddr;
}

void D3DInternal::MaterializeGpuFront(uint32_t primaryAddr) {
    if (HasGpuFront(primaryAddr)) MaterializeFront(primaryAddr);
}

bool D3DInternal::PresentGpuFront(uint32_t primaryAddr, bool isUpdate) {
    if (!HasGpuFront(primaryAddr)) return false;
    std::lock_guard<std::mutex> fl(s_front.m);
    if (s_front.primaryAddr.load() != primaryAddr || !s_front.image) return false;
    return g_vulkanPresenter.PresentGpuImage(s_front.image, s_front.w, s_front.h, isUpdate, s_front.view);
}

bool D3DInternal::DiscardGpuDepth(uint32_t zSurfAddr) {
    zSurfAddr = ResolveSurfaceWrapper(zSurfAddr);
    if (!zSurfAddr) return false;
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    std::vector<D3DDeviceState*> owners;
    for (auto& [addr, state] : s_devices) {
        DDraw::InternalSurface* rt = DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr);
        if (!rt || rt->zBufferAddr != zSurfAddr) continue;
        if (state->inScene && !state->sceneSuspended) return false;
        // Clears and depth fills still queued for the next scene would land on top of
        // the copy; OnRenderTargetAccess runs them first.
        if (!state->pendingClears.empty() || !state->pendingDepthClears.empty()) return false;
        owners.push_back(state);
    }
    // The next depth sync uploads the whole surface: OnDepthWrite forces the rows of a
    // synced surface, and an unsynced one is uploaded in full. Uploads happen in
    // BeginScene after it waited for the previous scene, so the GPU's in-flight depth
    // writes cannot land on top.
    for (D3DDeviceState* state : owners) state->gpuDepthDirty = false;
    return true;
}

bool D3DInternal::WouldWaitForScene(uint32_t surfAddr) {
    surfAddr = ResolveSurfaceWrapper(surfAddr);
    if (!surfAddr) return false;
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    VkDevice device = VulkanBridge::Get().GetDevice();
    for (auto& [addr, state] : s_devices) {
        if (!state->scenePending || !state->sceneFence) continue;
        // The two OnRenderTargetAccess paths that end in WaitForScene: the colour
        // writeback of a finished scene, and the depth readback outside an open scene
        // (an open scene is submitted there first, which re-issuing cannot skip).
        bool waits = state->renderTargetAddr == surfAddr && !state->inScene && state->gpuColorDirty;
        if (!waits) {
            DDraw::InternalSurface* rt = DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr);
            waits = rt && rt->zBufferAddr == surfAddr && state->gpuDepthDirty && state->depthPrimed &&
                    !state->msaa && !(state->inScene && !state->sceneSuspended);
        }
        if (waits && vkGetFenceStatus(device, state->sceneFence) == VK_NOT_READY) return true;
    }
    return false;
}

void D3DInternal::OnRenderTargetAccess(uint32_t surfAddr) {
    // Callers pass the interface they got, which may be a version wrapper
    // (QueryInterface); devices track the underlying surface.
    surfAddr = ResolveSurfaceWrapper(surfAddr);
    if (!surfAddr) return;
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    // FL_PERF: one [RTACCESSSLOW] line per call of 8 ms or more, by stage and path.
    const bool perf = PerfReportEnabled();
    const uint64_t perfStart = perf ? PerfNowNs() : 0;
    uint64_t perfClears = 0, perfFront = 0, perfMidSubmit = 0;
    const char* perfPath = "none";
    bool perfRecorded = false;
    s_rtAccessPerf = {};
    struct SlowLine {
        bool on; uint64_t start; uint64_t& clears; uint64_t& front; uint64_t& midSubmit;
        const char*& path; bool& recorded; uint32_t surf;
        ~SlowLine() {
            if (!on) return;
            const uint64_t total = PerfNowNs() - start;
            if (total < 8000000ull) return;
            const RtAccessPerf& r = s_rtAccessPerf;
            std::fprintf(stderr,
                "[RTACCESSSLOW] %.2f ms: path=%s recorded=%d clears=%.2f front=%.2f gpuBltWait=%.2f"
                " fenceWait=%.2f midSubmit=%.2f readback=%.2f convert=%.2f scene_age_ms=%.2f"
                " scene_draws=%llu surf=0x%x\n",
                total / 1e6, path, (int)recorded, clears / 1e6, front / 1e6, r.gpuBltWait / 1e6,
                r.fenceWait / 1e6, midSubmit / 1e6, r.readback / 1e6, r.convert / 1e6,
                r.sceneAgeNs / 1e6, (unsigned long long)r.sceneDraws, surf);
        }
    } slowLine{perf, perfStart, perfClears, perfFront, perfMidSubmit, perfPath, perfRecorded, surfAddr};
    uint64_t perfT = perfStart;
    FlushPendingClears(surfAddr);
    if (perf) { perfClears = PerfNowNs() - perfT; perfT = PerfNowNs(); }
    if (HasGpuFront(surfAddr)) MaterializeFront(surfAddr);
    if (perf) { perfFront = PerfNowNs() - perfT; perfT = PerfNowNs(); }
    for (auto& [addr, state] : s_devices) {
        InternalSurface* rt = DDrawSurfaceInternal::GetSurface(state->renderTargetAddr);
        if (rt && rt->zBufferAddr == surfAddr) {
            if (!state->gpuDepthDirty || !state->depthPrimed || state->msaa) continue;
            perfPath = "depth";
            InternalSurface* z = DDrawSurfaceInternal::GetSurface(surfAddr);
            if (!z || (z->bpp != 16 && z->bpp != 32) || !s_engine) continue;
            // CPU copies of a z-buffer must include scenery rendered by the GPU.
            // Nocturne saves that depth once, then restores it before drawing actors.
            if (state->inScene && !state->sceneSuspended) {
                if (!SubmitSceneAndWait(state, true)) continue;
                state->sceneSuspended = true;
                WriteBackRenderTarget(state, true);
            }
            if (!WaitForScene(state)) continue;
            uint8_t* bytes = s_engine->GetPointer(z->guestBufferAddr);
            if (bytes && z->width >= state->width && z->height >= state->height &&
                VulkanBridge::Get().ReadbackDepthImage(state->depthImage, state->width, state->height,
                                                       bytes, z->bpp, z->pitch)) {
                state->depthSyncSurface = surfAddr;
                state->depthSnapshot.assign(bytes, bytes + (size_t)z->height * z->pitch);
                state->depthSyncUniqueness = z->uniquenessValue;
                state->gpuDepthDirty = false;
                LOG_INFO << "[D3DInternal] Materialized GPU depth for guest z-buffer 0x"
                         << std::hex << surfAddr << std::dec << " (" << state->width << "x"
                         << state->height << "@" << z->bpp << ")" << std::endl;
            }
            continue;
        }
        if (state->renderTargetAddr != surfAddr) continue;
        g_perf.rtAccesses++;
        if (!state->inScene) {
            if (state->gpuColorDirty) {
                perfPath = "deferred";
                perfRecorded = !state->scenePending ? HasRecordedReadback(state) : state->readbackGeneration != 0;
            }
            ResolveDeferredWriteback(state);
            continue;
        }
        if (state->sceneSuspended) continue;
        // G-Police blits its 2D background onto the back buffer between two Executes of
        // one scene: the draws before it must be under the blit, the ones after on top.
        LOG_INFO << "[D3DInternal] Render target 0x" << std::hex << surfAddr << std::dec
                 << " accessed mid-scene: flushing recorded draws" << std::endl;
        state->sceneSuspended = true;
        if (!state->sceneHasWork) {
            DiscardScene(state);
            if (state->gpuColorDirty) WriteBackRenderTarget(state, HasRecordedReadback(state));
            continue;
        }
        perfPath = "midscene";
        perfRecorded = true;
        perfT = perf ? PerfNowNs() : 0;
        const bool submitted = SubmitSceneAndWait(state, true);
        if (perf) perfMidSubmit += PerfNowNs() - perfT;
        if (submitted) WriteBackRenderTarget(state, true);
    }
}

struct UnpackedVertex {
    float x, y, z, w;
    uint32_t color;
    float u, v;
    float fog; // 1 = unfogged
    float u1, v1; // the coordinate sets stages 1 and 2 sample
    float u2, v2;
    uint32_t specular; // R8G8B8A8, as color
    float q[3];   // per-stage divisor of D3DTTFF_PROJECTED coordinates, 1 otherwise
                  // (layout matches the pipeline's 64-byte vertex input)
};
static_assert(sizeof(UnpackedVertex) == 64, "UnpackedVertex must match the pipeline vertex stride");

// XYZRHW and legacy viewport vertices already use full-target clip coordinates.
// Ordinary D3D7 vertices still need the guest viewport after projection/clipping.
static VkViewport DrawViewport(const D3DDeviceState* state, bool transformed) {
    VkViewport vp{0.0f, 0.0f, (float)state->width, (float)state->height, 0.0f, 1.0f};
    if (!transformed && state->legacyViewport.kind == 0) {
        vp.x = (float)state->viewport.dwX;
        vp.y = (float)state->viewport.dwY;
        vp.width = (float)state->viewport.dwWidth;
        vp.height = (float)state->viewport.dwHeight;
        vp.minDepth = state->viewport.dvMinZ;
        vp.maxDepth = state->viewport.dvMaxZ;
    }
    return vp;
}

static void ApplyViewportScissor(D3DDeviceState* state, bool transformed) {
    VkViewport vp = DrawViewport(state, transformed);
    // D3D (up to 9) puts pixel centres on integer screen coordinates, Vulkan at
    // +0.5: shift the raster by half a pixel so D3D screen position s lands on
    // framebuffer position s + 0.5 (filling convention, texel-exact quads).
    // Only the raster viewport; clip extents and row tracking stay in D3D space.
    vp.x += 0.5f;
    vp.y += 0.5f;
    vkCmdSetViewport(state->commandBuffer, 0, 1, &vp);
    // Screen-space vertices bypass viewport scaling but still obey its rectangle.
    const auto& guest = state->viewport;
    const uint32_t x1 = std::min(guest.dwX, state->width);
    const uint32_t y1 = std::min(guest.dwY, state->height);
    const uint32_t x2 = (uint32_t)std::min<uint64_t>((uint64_t)guest.dwX + guest.dwWidth, state->width);
    const uint32_t y2 = (uint32_t)std::min<uint64_t>((uint64_t)guest.dwY + guest.dwHeight, state->height);
    VkRect2D scissor{};
    scissor.offset = {(int32_t)x1, (int32_t)y1};
    scissor.extent = {x2 - x1, y2 - y1};
    const int32_t key[4] = {scissor.offset.x, scissor.offset.y,
                            (int32_t)scissor.extent.width, (int32_t)scissor.extent.height};
    if (state->boundScissorValid && std::memcmp(state->boundScissor, key, sizeof(key)) == 0) return;
    vkCmdSetScissor(state->commandBuffer, 0, 1, &scissor);
    std::memcpy(state->boundScissor, key, sizeof(key));
    state->boundScissorValid = true;
}

// D3D7 fixed-function vertex lighting, with the material folded into each
// light. Colours are RGB; alpha comes from the material's diffuse alpha.
struct VertexLighting {
    D3DMATRIX world;
    float base[3];      // emissive + global ambient * material ambient (no emissive when it comes from a vertex colour)
    float alpha;
    // D3DRENDERSTATE_COLORVERTEX material sources: 0 = material, 1 = vertex diffuse, 2 = vertex specular.
    uint32_t srcDiffuse = 0, srcAmbient = 0, srcSpecular = 0, srcEmissive = 0;
    float matDiffuse[4] = {}, matAmbient[3] = {}, matSpecular[3] = {}, matEmissive[3] = {};
    float specAlpha = 1.0f; // the material's specular alpha (ProcessVertices' specular colour)
    float globalAmbient[3] = {};
    // The GPU shader only reads the material, plus the vertex diffuse as emissive.
    bool gpuOk = true;
    // D3DRENDERSTATE_SPECULARENABLE: highlights toward the eye (world space), or along
    // the view direction without LOCALVIEWER
    bool specular = false;
    bool localViewer = true;
    float power = 0.0f;
    float eye[3] = {}, viewDir[3] = {}; // viewDir points from the scene toward the viewer
    struct Light {
        uint32_t type;  // D3DLIGHT_POINT=1, SPOT=2, DIRECTIONAL=3
        float diffuse[3], ambient[3], specular[3];
        float rawDiffuse[3], rawAmbient[3], rawSpecular[3]; // before the material
        float pos[3], dir[3]; // dir: unit vector the light shines along
        float range, falloff, att0, att1, att2, cosHalfTheta, cosHalfPhi;
        // Before D3D7 attenuation multiplies by att0 + att1*d' + att2*d'^2 with
        // d' = (range - d) / range, instead of dividing by att0 + att1*d + att2*d^2.
        bool legacyAtt;
    } lights[8];
    uint32_t count = 0;
};

// Unlit vertices (a normal, no diffuse colour) lit from the D3D7 material and
// lights. Without this they drew full white: Typing of the Dead colours its
// whole 3D scene through SetMaterial/SetLight on D3DFVF_VERTEX meshes.
// DX5/6 lighting state as D3D7 structures: the D3DLIGHTSTATE_MATERIAL material and
// the active lights of the device's current IDirect3DViewport (as Wine converts them).
// Revenant selects a material per model and adds its torch lights to the viewport;
// without this every lit vertex drew opaque white, including its translucent sword trail.
static bool GetLegacyLighting(const D3DDeviceState* state, D3DMATERIAL7& m, std::vector<D3DLIGHT7>& lights) {
    std::vector<uint8_t> d;
    auto f = [&d](size_t o) { float v = 0; if (o + 4 <= d.size()) std::memcpy(&v, d.data() + o, 4); return v; };
    // D3DMATERIAL: dwSize, diffuse(4), ambient(20), specular(36), emissive(52), power(68)
    if (!GetMaterialData(state->legacyMaterial, d) || d.size() < 72) return false;
    for (int c = 0; c < 4; c++) {
        m.diffuse[c] = f(4 + c * 4);
        m.ambient[c] = f(20 + c * 4);
        m.specular[c] = f(36 + c * 4);
        m.emissive[c] = f(52 + c * 4);
    }
    m.power = f(68);
    // D3DLIGHT: dwSize, type(4), color(8), position(24), direction(36), range(48),
    // falloff(52), attenuation0-2(56), theta(68), phi(72); D3DLIGHT2 adds dwFlags(76).
    for (uint32_t la : GetViewportLights(state->currentLegacyViewport)) {
        if (lights.size() >= 8 || !GetLightData(la, d) || d.size() < 76) continue;
        uint32_t size, type, flags = 1;
        std::memcpy(&size, d.data(), 4);
        std::memcpy(&type, d.data() + 4, 4);
        if (size >= 80 && d.size() >= 80) std::memcpy(&flags, d.data() + 76, 4);
        if (!(flags & 1)) continue; // D3DLIGHT_ACTIVE
        // A black light adds nothing; leaving it out keeps the 8-light limit for
        // lights that do (ddraw4 test_specular_lighting adds 64 black ones first).
        if (f(8) == 0.0f && f(12) == 0.0f && f(16) == 0.0f) continue;
        D3DLIGHT7 l{};
        l.dwType = type;
        // One colour lights both diffuse and specular, unless D3DLIGHT_NO_SPECULAR.
        const bool noSpecular = (flags & 2) != 0;
        for (int c = 0; c < 3; c++) {
            l.diffuse[c] = f(8 + c * 4);
            l.specular[c] = noSpecular ? 0.0f : f(8 + c * 4);
            l.position[c] = f(24 + c * 4);
            l.direction[c] = f(36 + c * 4);
        }
        l.range = f(48);
        l.falloff = f(52);
        l.attenuation0 = f(56); l.attenuation1 = f(60); l.attenuation2 = f(64);
        l.theta = f(68);
        l.phi = f(72);
        lights.push_back(l);
    }
    return true;
}

static bool BuildVertexLighting(const D3DDeviceState* state, uint32_t fvf, VertexLighting& out) {
    if ((fvf & 0x004) || !(fvf & 0x010)) return false;
    if (!state->renderstate[D3DRENDERSTATE_LIGHTING]) return false;
    D3DMATERIAL7 legacyMat{};
    std::vector<D3DLIGHT7> legacyLights;
    const bool legacy = state->legacyMaterial && GetLegacyLighting(state, legacyMat, legacyLights);
    if (!legacy && !state->replayState.materialSet) return false;
    const D3DMATERIAL7& m = legacy ? legacyMat : *state->material;
    const uint32_t amb = state->renderstate[D3DRENDERSTATE_AMBIENT]; // D3DCOLOR
    const float ga[3] = {((amb >> 16) & 0xFF) / 255.0f, ((amb >> 8) & 0xFF) / 255.0f, (amb & 0xFF) / 255.0f};
    out.world = state->transforms[D3DTRANSFORMSTATE_WORLD];
    if (state->renderstate[D3DRENDERSTATE_COLORVERTEX]) {
        const uint32_t* rs = state->renderstate;
        out.srcDiffuse = std::min(rs[D3DRENDERSTATE_DIFFUSEMATERIALSOURCE], 2u);
        out.srcSpecular = std::min(rs[D3DRENDERSTATE_SPECULARMATERIALSOURCE], 2u);
        out.srcAmbient = std::min(rs[D3DRENDERSTATE_AMBIENTMATERIALSOURCE], 2u);
        out.srcEmissive = std::min(rs[D3DRENDERSTATE_EMISSIVEMATERIALSOURCE], 2u);
        // A source naming a colour the vertex format lacks falls back to the material
        // (the default ambient source is COLOR2, so a vertex without specular lit black;
        // the default diffuse source COLOR1 lit vertices without a colour white).
        auto resolve = [fvf](uint32_t& src) {
            if ((src == 1 && !(fvf & 0x040)) || (src == 2 && !(fvf & 0x080))) src = 0;
        };
        resolve(out.srcDiffuse);
        resolve(out.srcAmbient);
        resolve(out.srcSpecular);
        resolve(out.srcEmissive);
    }
    for (int c = 0; c < 3; c++) {
        out.matDiffuse[c] = m.diffuse[c]; out.matAmbient[c] = m.ambient[c];
        out.matSpecular[c] = m.specular[c]; out.matEmissive[c] = m.emissive[c];
        out.globalAmbient[c] = ga[c];
    }
    out.matDiffuse[3] = m.diffuse[3];
    out.specAlpha = m.specular[3];
    out.gpuOk = out.srcDiffuse == 0 && out.srcAmbient == 0 && out.srcSpecular == 0 && out.srcEmissive != 2;
    for (int c = 0; c < 3; c++)
        out.base[c] = (out.srcEmissive == 0 ? m.emissive[c] : 0.0f) + ga[c] * m.ambient[c];
    out.alpha = m.diffuse[3];
    out.specular = state->renderstate[D3DRENDERSTATE_SPECULARENABLE] != 0;
    // Before D3D7 a material power of 0 has no highlight (D3D7: pow(x, 0) = 1).
    if (legacy && m.power == 0.0f) out.specular = false;
    if (out.specular) {
        // View matrix rows are the camera axes in world space (orthonormal for a
        // rigid camera): the eye is -t * R^T and the view direction its -z axis.
        const auto& v = state->transforms[D3DTRANSFORMSTATE_VIEW].m;
        out.power = m.power;
        // D3DRENDERSTATE_LOCALVIEWER is D3D7's; older devices always use the local viewer.
        out.localViewer = legacy || state->renderstate[D3DRENDERSTATE_LOCALVIEWER] != 0;
        for (int c = 0; c < 3; c++) {
            out.eye[c] = -(v[3][0] * v[c][0] + v[3][1] * v[c][1] + v[3][2] * v[c][2]);
            out.viewDir[c] = -v[c][2];
        }
    }
    out.count = 0;
    const uint32_t lightCount = legacy ? (uint32_t)legacyLights.size() : 8;
    for (uint32_t i = 0; i < lightCount; i++) {
        if (!legacy && !state->lightEnable[i]) continue;
        const D3DLIGHT7& l = legacy ? legacyLights[i] : state->lights[i];
        // D3DLIGHT_PARALLELPOINT (4, DX5/6): a directional light shining from its
        // position toward the origin.
        if (l.dwType < 1 || l.dwType > 4) continue;
        VertexLighting::Light& o = out.lights[out.count++];
        o.type = l.dwType == 4 ? 3u : l.dwType;
        for (int c = 0; c < 3; c++) {
            o.rawDiffuse[c] = l.diffuse[c]; o.rawAmbient[c] = l.ambient[c]; o.rawSpecular[c] = l.specular[c];
            o.diffuse[c] = l.diffuse[c] * m.diffuse[c];
            o.ambient[c] = l.ambient[c] * m.ambient[c];
            o.specular[c] = l.specular[c] * m.specular[c];
            o.pos[c] = l.position[c];
        }
        const float* dir = l.direction;
        float negPos[3] = {-l.position[0], -l.position[1], -l.position[2]};
        if (l.dwType == 4) dir = negPos;
        float len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        for (int c = 0; c < 3; c++) o.dir[c] = len > 0.0f ? dir[c] / len : 0.0f;
        o.range = l.range;
        o.falloff = l.falloff;
        o.att0 = l.attenuation0; o.att1 = l.attenuation1; o.att2 = l.attenuation2;
        o.legacyAtt = legacy;
        o.cosHalfTheta = std::cos(l.theta * 0.5f);
        o.cosHalfPhi = std::cos(l.phi * 0.5f);
    }
    return true;
}

// vDiffuse/vSpecular: the vertex's D3DCOLORs (0xAARRGGBB), or null when the vertex has none;
// a missing diffuse reads as white and a missing specular as black.
static uint32_t LightVertex(const VertexLighting& lt, const float* pos, const float* nrm, uint32_t* specularOut,
                            const uint32_t* vDiffuse = nullptr, const uint32_t* vSpecular = nullptr) {
    auto vcolor = [](const uint32_t* c, uint32_t dflt, float out[4]) {
        const uint32_t v = c ? *c : dflt;
        out[0] = ((v >> 16) & 0xFF) / 255.0f; out[1] = ((v >> 8) & 0xFF) / 255.0f;
        out[2] = (v & 0xFF) / 255.0f; out[3] = (v >> 24) / 255.0f;
    };
    float c1[4], c2[4];
    vcolor(vDiffuse, 0xFFFFFFFFu, c1);
    vcolor(vSpecular, 0u, c2);
    auto pick = [&](uint32_t src, const float* mat, int c) { return src == 1 ? c1[c] : src == 2 ? c2[c] : mat[c]; };
    float mD[3], mA[3], mS[3], mE[3];
    for (int c = 0; c < 3; c++) {
        mD[c] = pick(lt.srcDiffuse, lt.matDiffuse, c);
        mA[c] = pick(lt.srcAmbient, lt.matAmbient, c);
        mS[c] = pick(lt.srcSpecular, lt.matSpecular, c);
        mE[c] = pick(lt.srcEmissive, lt.matEmissive, c);
    }
    const float alpha = pick(lt.srcDiffuse, lt.matDiffuse, 3);
    const auto& w = lt.world.m;
    float p[3], n[3];
    for (int c = 0; c < 3; c++) {
        p[c] = pos[0] * w[0][c] + pos[1] * w[1][c] + pos[2] * w[2][c] + w[3][c];
        n[c] = nrm[0] * w[0][c] + nrm[1] * w[1][c] + nrm[2] * w[2][c];
    }
    float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (nl > 0.0f) for (float& v : n) v /= nl;

    float col[3];
    for (int c = 0; c < 3; c++) col[c] = mE[c] + lt.globalAmbient[c] * mA[c];
    float spec[3] = {0.0f, 0.0f, 0.0f};
    float V[3] = {lt.viewDir[0], lt.viewDir[1], lt.viewDir[2]}; // toward the viewer
    if (lt.specular && lt.localViewer) {
        float e[3] = {lt.eye[0] - p[0], lt.eye[1] - p[1], lt.eye[2] - p[2]};
        float el = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
        if (el > 0.0f) for (int c = 0; c < 3; c++) V[c] = e[c] / el;
    }
    for (uint32_t i = 0; i < lt.count; i++) {
        const VertexLighting::Light& l = lt.lights[i];
        float L[3], atten = 1.0f;
        if (l.type == 3) { // directional
            for (int c = 0; c < 3; c++) L[c] = -l.dir[c];
        } else {
            float d[3] = {l.pos[0] - p[0], l.pos[1] - p[1], l.pos[2] - p[2]};
            float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (dist > l.range) continue;
            for (int c = 0; c < 3; c++) L[c] = dist > 0.0f ? d[c] / dist : 0.0f;
            if (l.legacyAtt) {
                const float dp = l.range > 0.0f ? (l.range - dist) / l.range : 0.0f;
                atten = l.att0 + l.att1 * dp + l.att2 * dp * dp;
            } else {
                float den = l.att0 + l.att1 * dist + l.att2 * dist * dist;
                atten = den > 0.0f ? 1.0f / den : 1.0f;
            }
            if (l.type == 2) { // spot
                float rho = -(L[0] * l.dir[0] + L[1] * l.dir[1] + L[2] * l.dir[2]);
                if (rho <= l.cosHalfPhi) continue;
                if (rho < l.cosHalfTheta) {
                    float span = l.cosHalfTheta - l.cosHalfPhi;
                    float t = span > 0.0f ? (rho - l.cosHalfPhi) / span : 1.0f;
                    atten *= (l.falloff == 1.0f) ? t : std::pow(t, l.falloff);
                }
            }
        }
        float ndotl = std::max(0.0f, n[0] * L[0] + n[1] * L[1] + n[2] * L[2]);
        for (int c = 0; c < 3; c++) col[c] += atten * (l.rawAmbient[c] * mA[c] + ndotl * l.rawDiffuse[c] * mD[c]);
        if (lt.specular && ndotl > 0.0f) { // Blinn half vector; power 0 is pow(x, 0) = 1
            float h[3] = {L[0] + V[0], L[1] + V[1], L[2] + V[2]};
            float hl = std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]);
            float ndoth = hl > 0.0f ? std::max(0.0f, (n[0] * h[0] + n[1] * h[1] + n[2] * h[2]) / hl) : 0.0f;
            float f = atten * std::pow(ndoth, lt.power);
            for (int c = 0; c < 3; c++) spec[c] += f * l.rawSpecular[c] * mS[c];
        }
    }
    auto byte = [](float v) -> uint32_t {
        return (uint32_t)(std::clamp(std::isfinite(v) ? v : 0.0f, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    if (specularOut) *specularOut = byte(spec[0]) | (byte(spec[1]) << 8) | (byte(spec[2]) << 16) | 0xFF000000u;
    // R8G8B8A8 byte order, as the unpacked diffuse
    return byte(col[0]) | (byte(col[1]) << 8) | (byte(col[2]) << 16) | (byte(alpha) << 24);
}

// Per-vertex D3D fog factor (1 = no fog). Table (pixel) fog is evaluated at
// the vertices and interpolated, which is exact for LINEAR between start and end.
struct VertexFog {
    enum Source { Specular, Depth } source = Specular;
    uint32_t mode = 0;       // D3DFOG_NONE=0, EXP=1, EXP2=2, LINEAR=3
    bool table = false;      // FOGTABLEMODE (pixel fog) rather than FOGVERTEXMODE
    bool range = false;      // RANGEFOGENABLE: radial distance (vertex fog only)
    bool wFog = false;       // table fog on eye depth (perspective projection), else on z/w
    float start = 0, end = 1, density = 1;
    D3DMATRIX worldView;
};

static float FogFactor(const VertexFog& f, float d) {
    float v;
    switch (f.mode) {
    case 1: v = std::exp(-d * f.density); break;
    case 2: v = std::exp(-(d * f.density) * (d * f.density)); break;
    case 3: v = (f.end != f.start) ? (f.end - d) / (f.end - f.start) : (d < f.start ? 1.0f : 0.0f); break;
    default: return 1.0f;
    }
    return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 1.0f;
}

static bool BuildVertexFog(const D3DDeviceState* state, uint32_t fvf, VertexFog& out) {
    const uint32_t* rs = state->renderstate;
    if (!rs[D3DRENDERSTATE_FOGENABLE]) return false;
    auto asFloat = [](uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; };
    const uint32_t tableMode = rs[D3DRENDERSTATE_FOGTABLEMODE] <= 3 ? rs[D3DRENDERSTATE_FOGTABLEMODE] : 0;
    const uint32_t vertexMode = rs[D3DRENDERSTATE_FOGVERTEXMODE] <= 3 ? rs[D3DRENDERSTATE_FOGVERTEXMODE] : 0;
    const bool transformed = (fvf & 0x004) != 0;
    // Table fog wins; vertex fog needs untransformed vertices; otherwise the
    // application supplies the factor in the specular alpha.
    if (tableMode) {
        out.source = VertexFog::Depth; out.mode = tableMode; out.table = true;
    } else if (vertexMode && !transformed) {
        out.source = VertexFog::Depth; out.mode = vertexMode;
        out.range = rs[D3DRENDERSTATE_RANGEFOGENABLE] != 0;
    } else {
        out.source = VertexFog::Specular;
    }
    out.start = asFloat(rs[D3DRENDERSTATE_FOGSTART]);
    out.end = asFloat(rs[D3DRENDERSTATE_FOGEND]);
    out.density = asFloat(rs[D3DRENDERSTATE_FOGDENSITY]);
    const D3DMATRIX& proj = state->transforms[D3DTRANSFORMSTATE_PROJECTION];
    out.wFog = proj.m[2][3] != 0.0f; // perspective projection: eye-space depth ("W fog")
    const D3DMATRIX& world = state->transforms[D3DTRANSFORMSTATE_WORLD];
    const D3DMATRIX& view = state->transforms[D3DTRANSFORMSTATE_VIEW];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            out.worldView.m[r][c] = world.m[r][0] * view.m[0][c] + world.m[r][1] * view.m[1][c] +
                                    world.m[r][2] * view.m[2][c] + world.m[r][3] * view.m[3][c];
    return true;
}

// How each pipeline stage gets its texture coordinates: a vertex coordinate set or
// D3DTSS_TCI_* camera-space generation (D3DTSS_TEXCOORDINDEX), then optionally the
// stage's texture matrix (D3DTSS_TEXTURETRANSFORMFLAGS, D3DTRANSFORMSTATE_TEXTUREn).
struct TexCoordSetup {
    struct Stage {
        uint32_t set = 0;   // vertex coordinate set
        uint32_t gen = 0;   // 0 = the set; 1 CAMERASPACENORMAL, 2 CAMERASPACEPOSITION, 3 CAMERASPACEREFLECTIONVECTOR
        uint32_t count = 0; // D3DTTFF_COUNTn: matrix output components used (0 = no transform)
        bool projected = false; // D3DTTFF_PROJECTED: divide by the last component
        bool cube = false;      // the stage's texture is a cube map: q carries the third component
        D3DMATRIX m;
    } stage[3];
    bool camera = false;    // some stage generates coordinates: worldView is needed
    bool localViewer = true;
    D3DMATRIX worldView;
};

static D3DMATRIX MatMul(const D3DMATRIX& a, const D3DMATRIX& b) {
    D3DMATRIX out;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            out.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c] + a.m[r][3] * b.m[3][c];
    return out;
}

// A cube map root (created with DDSCAPS2_CUBEMAP; its other faces attached).
static bool IsCubeTexture(uint32_t surfAddr) {
    DDraw::InternalSurface* s = surfAddr ? DDraw::DDrawSurfaceInternal::GetSurface(surfAddr) : nullptr;
    return s && s->cubeFaces[1] != 0;
}

static TexCoordSetup BuildTexCoordSetup(const D3DDeviceState* state) {
    TexCoordSetup t;
    for (uint32_t s = 0; s < 3; s++) {
        const uint32_t* tss = state->textureStageState[s];
        TexCoordSetup::Stage& st = t.stage[s];
        st.set = tss[D3DTSS_TEXCOORDINDEX] & 0xFFFF;
        st.gen = (tss[D3DTSS_TEXCOORDINDEX] >> 16) & 0xF;
        if (st.gen > 3) st.gen = 0;
        const uint32_t flags = tss[D3DTSS_TEXTURETRANSFORMFLAGS];
        st.count = std::min<uint32_t>(flags & 0xFF, 4);
        st.projected = (flags & 0x100) != 0 && st.count >= 2;
        st.cube = IsCubeTexture(state->textures[s]);
        if (st.cube) st.projected = false;
        if (st.count) st.m = state->transforms[D3DTRANSFORMSTATE_TEXTURE0 + s];
        if (st.gen) t.camera = true;
    }
    if (t.camera) {
        t.worldView = MatMul(state->transforms[D3DTRANSFORMSTATE_WORLD], state->transforms[D3DTRANSFORMSTATE_VIEW]);
        t.localViewer = state->renderstate[D3DRENDERSTATE_LOCALVIEWER] != 0;
    }
    return t;
}

// Returns a per-thread scratch vector, valid until the next call (no heap
// allocation per draw; Unreal issues ~700 small draws a frame).
static const std::vector<UnpackedVertex>& UnpackVertices(
    Guest* engine,
    uint8_t* vertexData, uint32_t srcStride, uint32_t fvf,
    uint16_t* indexData, uint32_t indexCount,
    uint32_t primitiveType, uint32_t vertexCount,
    uint32_t width, uint32_t height,
    const D3DMATRIX& wvp,
    const TexCoordSetup& tcs,
    const D3DDeviceState::LegacyViewportMap* legacyViewport,
    const VkViewport& rasterViewport,
    const VertexLighting* lighting = nullptr,
    const VertexFog* fog = nullptr,
    std::vector<uint16_t>* outIndices = nullptr
) {
    bool hasXYRWH = (fvf & 0x004) != 0;
    bool hasNormal = (fvf & 0x010) != 0;
    bool hasDiffuse = (fvf & 0x040) != 0;
    bool hasSpecular = (fvf & 0x080) != 0;
    uint32_t texCount = (fvf >> 8) & 0xF;
    bool hasTex = texCount != 0;
    
    uint32_t posBytes = (hasXYRWH ? 4 : 3) * 4;
    uint32_t diffuseOff = posBytes;
    if (hasNormal) diffuseOff += 12;
    // D3DFVF_RESERVED1 (0x020): D3DLVERTEX (FVF 0x1E2) carries a DWORD dwReserved
    // between position and colour. Skipping it misaligned every field after it and,
    // through GetVertexSize, every vertex after the first (Revenant's 3D models).
    if (fvf & 0x020) diffuseOff += 4;
    
    uint32_t texBase = diffuseOff;
    if (hasDiffuse) texBase += 4;
    if (hasSpecular) texBase += 4;
    // Each stage's coordinate set: its offset and component count (D3DFVF_TEXCOORDSIZEn).
    // Generated coordinates need a normal or a position in camera space, which
    // pre-transformed (XYZRHW) vertices lack: those read their set instead.
    struct StageSource { uint32_t off, comps, gen; } src[3];
    static const uint32_t kSetComps[4] = {2, 3, 4, 1};
    bool needCamera = false;
    for (uint32_t s = 0; s < 3; s++) {
        uint32_t set = tcs.stage[s].set < texCount ? tcs.stage[s].set : 0;
        src[s].off = texBase + TexCoordSetOffset(fvf, set);
        src[s].comps = hasTex ? kSetComps[(fvf >> (16 + set * 2)) & 3] : 0;
        src[s].gen = hasXYRWH ? 0 : tcs.stage[s].gen;
        if (src[s].gen) needCamera = true;
    }

    auto getVertex = [&](uint32_t idx) -> UnpackedVertex {
        float* srcPos = (float*)(vertexData + idx * srcStride);
        UnpackedVertex dst;
        if (hasXYRWH) {
            // Screen-space vertex: rebuild clip space with w = 1/RHW so the GPU's
            // divide lands back on the screen position and UVs stay perspective
            // correct. Passing RHW as w scaled geometry by 1/RHW.
            // Negative RHW comes from ProcessVertices for vertices behind the camera
            // (clip.w < 0); keep negative w and unclamped sz so Vulkan's clipper
            // clips those triangles at the near/w=0 plane instead of spiking across
            // the screen.
            float rhw = srcPos[3];
            float w = (rhw != 0.0f && std::isfinite(rhw)) ? 1.0f / rhw : 1.0f;
            // 1/16-pixel snap, as D3D hardware did: keeps edges shared by separately
            // generated triangles watertight.
            const float sx = std::isfinite(srcPos[0]) ? std::round(srcPos[0] * 16.0f) / 16.0f : 0.0f;
            const float sy = std::isfinite(srcPos[1]) ? std::round(srcPos[1] * 16.0f) / 16.0f : 0.0f;
            dst.x = ((sx / (float)width) * 2.0f - 1.0f) * w;
            dst.y = ((sy / (float)height) * 2.0f - 1.0f) * w;
            // Pre-transformed vertices with w > 0 were never near/far clipped by
            // DX-era rasterizers; an sz outside [0,1] (common without a z-buffer)
            // must not make Vulkan clip.
            float sz = std::isfinite(srcPos[2])
                ? (w < 0.0f ? srcPos[2] : std::clamp(srcPos[2], 0.0f, 1.0f))
                : 0.0f;
            dst.z = sz * w;
            dst.w = w;
        } else {
            float x = srcPos[0];
            float y = srcPos[1];
            float z = srcPos[2];
            float w = 1.0f;
            dst.x = x * wvp.m[0][0] + y * wvp.m[1][0] + z * wvp.m[2][0] + w * wvp.m[3][0];
            dst.y = -(x * wvp.m[0][1] + y * wvp.m[1][1] + z * wvp.m[2][1] + w * wvp.m[3][1]);
            dst.z = x * wvp.m[0][2] + y * wvp.m[1][2] + z * wvp.m[2][2] + w * wvp.m[3][2];
            dst.w = x * wvp.m[0][3] + y * wvp.m[1][3] + z * wvp.m[2][3] + w * wvp.m[3][3];
            if (legacyViewport && legacyViewport->kind != 0 && dst.w != 0.0f && std::isfinite(dst.w)) {
                // DX5/6 viewports own the projected-to-screen step: Revenant's projection
                // scales by 1/65536 and relies on D3DVIEWPORT::dvScaleX/Y to reach pixels.
                const auto& lv = *legacyViewport;
                float px = dst.x / dst.w;
                float py = -dst.y / dst.w; // D3D projected y points up
                float sx, sy;
                if (lv.kind == 1) {
                    sx = lv.x + lv.w * 0.5f + px * lv.scaleX;
                    sy = lv.y + lv.h * 0.5f - py * lv.scaleY;
                } else {
                    sx = lv.x + (px - lv.clipX) * lv.w / (lv.clipW != 0.0f ? lv.clipW : 2.0f);
                    sy = lv.y + (lv.clipY - py) * lv.h / (lv.clipH != 0.0f ? lv.clipH : 2.0f);
                }
                dst.x = ((sx / (float)width) * 2.0f - 1.0f) * dst.w;
                dst.y = ((sy / (float)height) * 2.0f - 1.0f) * dst.w;
            }
        }
        dst.specular = 0xFF000000u;
        const uint32_t* vDiffuse = hasDiffuse ? (const uint32_t*)(vertexData + idx * srcStride + diffuseOff) : nullptr;
        const uint32_t* vSpecular = hasSpecular ? (const uint32_t*)(vertexData + idx * srcStride + diffuseOff + (hasDiffuse ? 4 : 0)) : nullptr;
        if (lighting && hasNormal) {
            // Lit, with the vertex colours as material sources where COLORVERTEX asks for them.
            dst.color = LightVertex(*lighting, srcPos, srcPos + 3, &dst.specular, vDiffuse, vSpecular);
        } else {
            if (vDiffuse) {
                // D3DCOLOR is 0xAARRGGBB; the pipeline reads the bytes as R8G8B8A8.
                uint32_t c = *vDiffuse;
                dst.color = (c & 0xFF00FF00) | ((c >> 16) & 0xFF) | ((c & 0xFF) << 16);
            } else {
                dst.color = 0xFFFFFFFF;
            }
            if (vSpecular) {
                uint32_t c = *vSpecular;
                dst.specular = (c & 0xFF00FF00) | ((c >> 16) & 0xFF) | ((c & 0xFF) << 16);
            }
        }
        dst.fog = 1.0f;
        if (fog && fog->source == VertexFog::Specular) {
            if (hasSpecular) {
                uint32_t spec = *(uint32_t*)(vertexData + idx * srcStride + diffuseOff + (hasDiffuse ? 4 : 0));
                dst.fog = (spec >> 24) / 255.0f;
            }
        } else if (fog) {
            float d;
            if (hasXYRWH) {
                d = fog->wFog ? dst.w : (dst.w != 0.0f ? dst.z / dst.w : 0.0f);
            } else {
                const auto& m = fog->worldView.m;
                float ex = srcPos[0] * m[0][0] + srcPos[1] * m[1][0] + srcPos[2] * m[2][0] + m[3][0];
                float ey = srcPos[0] * m[0][1] + srcPos[1] * m[1][1] + srcPos[2] * m[2][1] + m[3][1];
                float ez = srcPos[0] * m[0][2] + srcPos[1] * m[1][2] + srcPos[2] * m[2][2] + m[3][2];
                if (fog->range) d = std::sqrt(ex * ex + ey * ey + ez * ez);
                else if (fog->table && !fog->wFog) d = dst.w != 0.0f ? dst.z / dst.w : 0.0f;
                else d = ez;
            }
            dst.fog = FogFactor(*fog, d);
        }
        // Camera-space position, normal and reflection vector for generated coordinates.
        float camPos[3] = {}, camNrm[3] = {}, camRefl[3] = {};
        if (needCamera) {
            const auto& m = tcs.worldView.m;
            const float* nrm = hasNormal ? srcPos + 3 : nullptr;
            for (int c = 0; c < 3; c++) {
                camPos[c] = srcPos[0] * m[0][c] + srcPos[1] * m[1][c] + srcPos[2] * m[2][c] + m[3][c];
                if (nrm) camNrm[c] = nrm[0] * m[0][c] + nrm[1] * m[1][c] + nrm[2] * m[2][c];
            }
            float nl = std::sqrt(camNrm[0] * camNrm[0] + camNrm[1] * camNrm[1] + camNrm[2] * camNrm[2]);
            if (nl > 0.0f) for (float& v : camNrm) v /= nl;
            // R = E - 2(N.E)N, E the unit vector from the eye to the vertex (+z
            // without D3DRENDERSTATE_LOCALVIEWER).
            float e[3] = {0.0f, 0.0f, 1.0f};
            float pl = std::sqrt(camPos[0] * camPos[0] + camPos[1] * camPos[1] + camPos[2] * camPos[2]);
            if (tcs.localViewer && pl > 0.0f) for (int c = 0; c < 3; c++) e[c] = camPos[c] / pl;
            const float ne = camNrm[0] * e[0] + camNrm[1] * e[1] + camNrm[2] * e[2];
            for (int c = 0; c < 3; c++) camRefl[c] = e[c] - 2.0f * ne * camNrm[c];
        }
        float* uv[3] = {&dst.u, &dst.u1, &dst.u2};
        float* vv[3] = {&dst.v, &dst.v1, &dst.v2};
        for (uint32_t s = 0; s < 3; s++) {
            const TexCoordSetup::Stage& st = tcs.stage[s];
            // Input vector: the generated 3-vector or the set's components, then 1
            // after the last component and 0 beyond (so a 2D set's matrix
            // translation sits in the third row, as Direct3D has it).
            float in[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            uint32_t n = 0;
            if (src[s].gen) {
                const float* g = src[s].gen == 1 ? camNrm : src[s].gen == 2 ? camPos : camRefl;
                in[0] = g[0]; in[1] = g[1]; in[2] = g[2];
                n = 3;
            } else {
                n = src[s].comps;
                for (uint32_t c = 0; c < n; c++) in[c] = *(float*)(vertexData + idx * srcStride + src[s].off + c * 4);
            }
            if (n < 4) in[n] = 1.0f;
            dst.q[s] = 1.0f;
            if (!st.count) {
                *uv[s] = n ? in[0] : 0.0f;
                *vv[s] = n > 1 ? in[1] : 0.0f;
                if (st.cube) dst.q[s] = in[2]; // the direction's third component
                continue;
            }
            float out[4];
            for (int c = 0; c < 4; c++)
                out[c] = in[0] * st.m.m[0][c] + in[1] * st.m.m[1][c] + in[2] * st.m.m[2][c] + in[3] * st.m.m[3][c];
            *uv[s] = out[0];
            *vv[s] = st.count > 1 ? out[1] : 0.0f;
            if (st.cube) dst.q[s] = out[2];
            if (st.projected) {
                const float q = out[st.count - 1];
                dst.q[s] = (q != 0.0f && std::isfinite(q)) ? q : 1e-7f;
            }
        }
        return dst;
    };

    static thread_local std::vector<UnpackedVertex> out;
    out.clear();

    // The pipeline only rasterizes triangle lists, so points and lines become
    // one-pixel-wide quads. Treating them as triangles turned Thief's star
    // POINTLISTs into large white triangles across the night sky.
    const float pxX = rasterViewport.width > 0.0f ? 1.0f / rasterViewport.width : 0.0f;   // half a pixel in NDC
    const float pxY = rasterViewport.height > 0.0f ? 1.0f / rasterViewport.height : 0.0f;
    auto emitQuad = [&](UnpackedVertex a, UnpackedVertex b, UnpackedVertex c, UnpackedVertex d) {
        out.push_back(a); out.push_back(b); out.push_back(c);
        out.push_back(a); out.push_back(c); out.push_back(d);
    };
    auto emitPoint = [&](const UnpackedVertex& v) {
        const float ox = pxX * v.w, oy = pxY * v.w;
        UnpackedVertex a = v, b = v, c = v, d = v;
        a.x -= ox; a.y -= oy;
        b.x += ox; b.y -= oy;
        c.x += ox; c.y += oy;
        d.x -= ox; d.y += oy;
        emitQuad(a, b, c, d);
    };
    auto emitLine = [&](const UnpackedVertex& v0, const UnpackedVertex& v1) {
        if (v0.w == 0.0f || v1.w == 0.0f || pxX == 0.0f || pxY == 0.0f) return;
        // Direction in pixels, then a half-pixel perpendicular offset in NDC.
        float dx = (v1.x / v1.w - v0.x / v0.w) / (2.0f * pxX);
        float dy = (v1.y / v1.w - v0.y / v0.w) / (2.0f * pxY);
        float len = std::sqrt(dx * dx + dy * dy);
        if (len <= 0.0f || !std::isfinite(len)) { emitPoint(v0); return; }
        const float nx = -dy / len * pxX, ny = dx / len * pxY;
        UnpackedVertex a = v0, b = v1, c = v1, d = v0;
        a.x += nx * v0.w; a.y += ny * v0.w;
        b.x += nx * v1.w; b.y += ny * v1.w;
        c.x -= nx * v1.w; c.y -= ny * v1.w;
        d.x -= nx * v0.w; d.y -= ny * v0.w;
        emitQuad(a, b, c, d);
    };
    auto emitPointsOrLines = [&](uint32_t count, auto&& fetch) {
        if (primitiveType == 1) {                         // D3DPT_POINTLIST
            out.reserve(count * 6);
            for (uint32_t i = 0; i < count; i++) emitPoint(fetch(i));
        } else if (primitiveType == 2) {                  // D3DPT_LINELIST
            out.reserve((count / 2) * 6);
            for (uint32_t i = 0; i + 1 < count; i += 2) emitLine(fetch(i), fetch(i + 1));
        } else if (primitiveType == 3) {                  // D3DPT_LINESTRIP
            if (count >= 2) out.reserve((count - 1) * 6);
            for (uint32_t i = 0; i + 1 < count; i++) emitLine(fetch(i), fetch(i + 1));
        }
    };

    if (indexData && indexCount > 0 && outIndices && primitiveType >= 4 && primitiveType <= 6) {
        // Transform each referenced vertex once and emit triangle-list indices into
        // the compacted output. Meshes share each vertex among several triangles, so
        // one transform per index repeated the T&L work several times over. Strips
        // and fans become lists with the same winding as the expanded path below.
        uint16_t lo = 0xFFFF, hi = 0;
        for (uint32_t i = 0; i < indexCount; i++) {
            lo = std::min(lo, indexData[i]);
            hi = std::max(hi, indexData[i]);
        }
        static thread_local std::vector<uint32_t> remap;
        remap.assign((size_t)hi - lo + 1, UINT32_MAX);
        out.reserve(std::min<size_t>(remap.size(), indexCount));
        auto slotFor = [&](uint16_t index) -> uint16_t {
            uint32_t& slot = remap[index - lo];
            if (slot == UINT32_MAX) {
                slot = (uint32_t)out.size();
                out.push_back(getVertex(index));
            }
            return (uint16_t)slot; // at most 65536 distinct vertices
        };
        auto& idx = *outIndices;
        if (primitiveType == 4) { // D3DPT_TRIANGLELIST
            idx.reserve(indexCount);
            for (uint32_t i = 0; i < indexCount; i++) idx.push_back(slotFor(indexData[i]));
        } else if (indexCount >= 3) {
            idx.reserve((indexCount - 2) * 3);
            for (uint32_t i = 2; i < indexCount; i++) {
                if (primitiveType == 6) { // D3DPT_TRIANGLEFAN
                    idx.push_back(slotFor(indexData[0]));
                    idx.push_back(slotFor(indexData[i - 1]));
                } else if (i % 2 == 0) { // D3DPT_TRIANGLESTRIP, even triangle
                    idx.push_back(slotFor(indexData[i - 2]));
                    idx.push_back(slotFor(indexData[i - 1]));
                } else {
                    idx.push_back(slotFor(indexData[i - 1]));
                    idx.push_back(slotFor(indexData[i - 2]));
                }
                idx.push_back(slotFor(indexData[i]));
            }
        }
    } else if (indexData && indexCount > 0) {
        // Indexed drawing
        if (primitiveType == 4) { // D3DPT_TRIANGLELIST
            out.reserve(indexCount);
            for (uint32_t i = 0; i < indexCount; i++) {
                out.push_back(getVertex(indexData[i]));
            }
        } else if (primitiveType == 6) { // D3DPT_TRIANGLEFAN
            if (indexCount >= 3) {
                out.reserve((indexCount - 2) * 3);
                for (uint32_t i = 2; i < indexCount; i++) {
                    out.push_back(getVertex(indexData[0]));
                    out.push_back(getVertex(indexData[i - 1]));
                    out.push_back(getVertex(indexData[i]));
                }
            }
        } else if (primitiveType == 5) { // D3DPT_TRIANGLESTRIP
            if (indexCount >= 3) {
                out.reserve((indexCount - 2) * 3);
                for (uint32_t i = 0; i < indexCount - 2; i++) {
                    if (i % 2 == 0) {
                        out.push_back(getVertex(indexData[i]));
                        out.push_back(getVertex(indexData[i + 1]));
                        out.push_back(getVertex(indexData[i + 2]));
                    } else {
                        out.push_back(getVertex(indexData[i + 1]));
                        out.push_back(getVertex(indexData[i]));
                        out.push_back(getVertex(indexData[i + 2]));
                    }
                }
            }
        } else {
            emitPointsOrLines(indexCount, [&](uint32_t i) { return getVertex(indexData[i]); });
        }
    } else {
        // Non-indexed drawing
        if (primitiveType == 4) { // D3DPT_TRIANGLELIST
            out.reserve(vertexCount);
            for (uint32_t i = 0; i < vertexCount; i++) {
                out.push_back(getVertex(i));
            }
        } else if (primitiveType == 6) { // D3DPT_TRIANGLEFAN
            if (vertexCount >= 3) {
                out.reserve((vertexCount - 2) * 3);
                for (uint32_t i = 2; i < vertexCount; i++) {
                    out.push_back(getVertex(0));
                    out.push_back(getVertex(i - 1));
                    out.push_back(getVertex(i));
                }
            }
        } else if (primitiveType == 5) { // D3DPT_TRIANGLESTRIP
            if (vertexCount >= 3) {
                out.reserve((vertexCount - 2) * 3);
                for (uint32_t i = 0; i < vertexCount - 2; i++) {
                    if (i % 2 == 0) {
                        out.push_back(getVertex(i));
                        out.push_back(getVertex(i + 1));
                        out.push_back(getVertex(i + 2));
                    } else {
                        out.push_back(getVertex(i + 1));
                        out.push_back(getVertex(i));
                        out.push_back(getVertex(i + 2));
                    }
                }
            }
        } else {
            emitPointsOrLines(vertexCount, [&](uint32_t i) { return getVertex(i); });
        }
    }
    return out;
}

static VkDescriptorSet AllocateAndWriteDescriptorSet(D3DDeviceState* state, VkImageView view,
                                                     VkSampler sampler = nullptr) {
    VkDevice device = VulkanBridge::Get().GetDevice();
    
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = state->descPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &state->descSetLayout;
    
    VkDescriptorSet descSet = nullptr;
    if (vkAllocateDescriptorSets(device, &allocInfo, &descSet) != VK_SUCCESS) {
        descSet = nullptr;
        // descPool is full: try the overflow pools, newest first, then add one.
        VkDescriptorPool from = nullptr;
        for (auto it = state->extraDescPools.rbegin(); it != state->extraDescPools.rend() && !from; ++it) {
            allocInfo.descriptorPool = *it;
            if (vkAllocateDescriptorSets(device, &allocInfo, &descSet) == VK_SUCCESS) from = *it;
            else descSet = nullptr;
        }
        if (!from) {
            constexpr uint32_t kPoolSets = 1024;
            VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kPoolSets};
            VkDescriptorPoolCreateInfo poolInfo{};
            poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
            poolInfo.poolSizeCount = 1;
            poolInfo.pPoolSizes = &poolSize;
            poolInfo.maxSets = kPoolSets;
            VkDescriptorPool pool = nullptr;
            if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool) == VK_SUCCESS) {
                state->extraDescPools.push_back(pool);
                LOG_INFO << "[D3DInternal] Descriptor pool full, added overflow pool #"
                         << state->extraDescPools.size() << std::endl;
                allocInfo.descriptorPool = pool;
                if (vkAllocateDescriptorSets(device, &allocInfo, &descSet) == VK_SUCCESS) from = pool;
                else descSet = nullptr;
            }
        }
        if (!from) {
            LOG_INFO << "[D3DInternal] Failed to allocate descriptor set" << std::endl;
            return nullptr;
        }
        state->extraDescSetPool[descSet] = from;
    }
    
    VkWriteDescriptorSet descriptorWrite{};
    descriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptorWrite.dstSet = descSet;
    descriptorWrite.dstBinding = 0;
    descriptorWrite.dstArrayElement = 0;
    descriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    descriptorWrite.descriptorCount = 1;
    
    VkDescriptorImageInfo imageInfo{};
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    imageInfo.imageView = view;
    imageInfo.sampler = sampler ? sampler : state->sampler;
    
    descriptorWrite.pImageInfo = &imageInfo;
    
    vkUpdateDescriptorSets(device, 1, &descriptorWrite, 0, nullptr);
    return descSet;
}

static VulkanTexture GetOrCreateDummyTexture(D3DDeviceState* state) {
    auto it = state->textureCache.find(0);
    if (it != state->textureCache.end()) return it->second;

    VulkanTexture tex;
    tex.width = 1;
    tex.height = 1;
    tex.uniquenessValue = 0;
    
    VkDevice device = VulkanBridge::Get().GetDevice();
    VulkanBridge::Get().CreateImage(1, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, tex.image, tex.memory);
        
    VkBuffer stagingBuffer;
    VkDeviceMemory stagingBufferMemory;
    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = 4;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vkCreateBuffer(device, &bufferInfo, nullptr, &stagingBuffer);
    
    VkMemoryRequirements memReqs;
    vkGetBufferMemoryRequirements(device, stagingBuffer, &memReqs);
    VkMemoryAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memReqs.size;
    allocInfo.memoryTypeIndex = VulkanBridge::Get().FindMemoryType(memReqs.memoryTypeBits, 
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    vkAllocateMemory(device, &allocInfo, nullptr, &stagingBufferMemory);
    vkBindBufferMemory(device, stagingBuffer, stagingBufferMemory, 0);
    
    void* data;
    vkMapMemory(device, stagingBufferMemory, 0, 4, 0, &data);
    uint32_t white = 0xFFFFFFFF;
    std::memcpy(data, &white, 4);
    vkUnmapMemory(device, stagingBufferMemory);
    
    VkCommandBuffer cmd = VulkanBridge::Get().BeginSingleTimeCommands();
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = tex.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    
    VkBufferImageCopy region = {};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {1, 1, 1};
    vkCmdCopyBufferToImage(cmd, stagingBuffer, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    
    VulkanBridge::Get().EndSingleTimeCommands(cmd);
    
    vkDestroyBuffer(device, stagingBuffer, nullptr);
    vkFreeMemory(device, stagingBufferMemory, nullptr);
    
    tex.view = VulkanBridge::Get().CreateImageView(tex.image, VK_FORMAT_R8G8B8A8_UNORM);
    tex.descSet = AllocateAndWriteDescriptorSet(state, tex.view);
    state->textureCache[0] = tex;
    return tex;
}

// CLI texdump=1: write each texture upload (every new surface version) as a
// 32-bit top-down BMP of the decoded RGBA to <game dir>/texdump.
// Decode DXT1-5 blocks (4x4 texels each, rows of blocks packed) to RGBA8 laid out
// as A<<24 | B<<16 | G<<8 | R. DXT2/4 (premultiplied) decode like DXT3/5.
static void DecodeDxt(uint32_t fourCC, const uint8_t* src, uint32_t width, uint32_t height, uint32_t* dst) {
    const bool dxt1 = fourCC == 0x31545844;
    const bool explicitAlpha = fourCC == 0x32545844 || fourCC == 0x33545844;
    const uint32_t blocksW = std::max<uint32_t>(1, (width + 3) / 4);
    const uint32_t blocksH = std::max<uint32_t>(1, (height + 3) / 4);
    auto expand565 = [](uint16_t c, uint32_t& r, uint32_t& g, uint32_t& b) {
        r = ((c >> 11) & 0x1F) * 255 / 31;
        g = ((c >> 5) & 0x3F) * 255 / 63;
        b = (c & 0x1F) * 255 / 31;
    };
    for (uint32_t by = 0; by < blocksH; by++) {
        for (uint32_t bx = 0; bx < blocksW; bx++) {
            const uint8_t* block = src;
            src += dxt1 ? 8 : 16;
            uint32_t alpha[16];
            for (uint32_t& a : alpha) a = 255;
            if (!dxt1) {
                if (explicitAlpha) {
                    for (int i = 0; i < 16; i++) alpha[i] = ((block[i / 2] >> ((i & 1) * 4)) & 0xF) * 17;
                } else {
                    uint32_t a[8] = {block[0], block[1]};
                    if (a[0] > a[1]) {
                        for (int i = 1; i < 7; i++) a[i + 1] = ((7 - i) * a[0] + i * a[1]) / 7;
                    } else {
                        for (int i = 1; i < 5; i++) a[i + 1] = ((5 - i) * a[0] + i * a[1]) / 5;
                        a[6] = 0;
                        a[7] = 255;
                    }
                    uint64_t bits = 0;
                    for (int i = 0; i < 6; i++) bits |= (uint64_t)block[2 + i] << (8 * i);
                    for (int i = 0; i < 16; i++) alpha[i] = a[(bits >> (3 * i)) & 7];
                }
                block += 8;
            }
            const uint16_t c0 = (uint16_t)(block[0] | (block[1] << 8));
            const uint16_t c1 = (uint16_t)(block[2] | (block[3] << 8));
            uint32_t r[4], g[4], b[4], a[4] = {255, 255, 255, 255};
            expand565(c0, r[0], g[0], b[0]);
            expand565(c1, r[1], g[1], b[1]);
            if (!dxt1 || c0 > c1) {
                r[2] = (2 * r[0] + r[1]) / 3; g[2] = (2 * g[0] + g[1]) / 3; b[2] = (2 * b[0] + b[1]) / 3;
                r[3] = (r[0] + 2 * r[1]) / 3; g[3] = (g[0] + 2 * g[1]) / 3; b[3] = (b[0] + 2 * b[1]) / 3;
            } else {
                r[2] = (r[0] + r[1]) / 2; g[2] = (g[0] + g[1]) / 2; b[2] = (b[0] + b[1]) / 2;
                r[3] = g[3] = b[3] = 0;
                a[3] = 0; // 1-bit transparent black
            }
            const uint32_t indices = block[4] | (block[5] << 8) | (block[6] << 16) | ((uint32_t)block[7] << 24);
            for (uint32_t py = 0; py < 4; py++) {
                const uint32_t y = by * 4 + py;
                if (y >= height) break;
                for (uint32_t px = 0; px < 4; px++) {
                    const uint32_t x = bx * 4 + px;
                    if (x >= width) break;
                    const uint32_t i = py * 4 + px;
                    const uint32_t idx = (indices >> (2 * i)) & 3;
                    const uint32_t texelA = dxt1 ? a[idx] : alpha[i];
                    dst[y * width + x] = (texelA << 24) | (b[idx] << 16) | (g[idx] << 8) | r[idx];
                }
            }
        }
    }
}

static void DumpTexture(uint32_t surfAddr, uint32_t version, uint32_t bpp,
                        uint32_t width, uint32_t height, const std::vector<uint32_t>& rgba) {
    static const std::string dir = Host::GetExeDirectory() + "/texdump";
    static bool dirReady = false;
    if (!dirReady) {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            LOG_ERROR << "[D3DInternal] texdump: cannot create " << dir << ": " << ec.message() << std::endl;
            Host::s_texDump = false;
            return;
        }
        LOG_INFO << "[D3DInternal] texdump: writing textures to " << dir << std::endl;
        dirReady = true;
    }

    char name[64];
    std::snprintf(name, sizeof(name), "/tex_%08x_v%u_%ux%u_%ubpp.bmp", surfAddr, version, width, height, bpp);
    FILE* f = std::fopen((dir + name).c_str(), "wb");
    if (!f) return;

    const uint32_t pixelBytes = width * height * 4;
    auto put16 = [f](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    auto put32 = [f](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    // BITMAPFILEHEADER + BITMAPINFOHEADER (40 bytes).
    put16(0x4D42); put32(14 + 40 + pixelBytes); put16(0); put16(0); put32(14 + 40);
    put32(40); put32(width); put32((uint32_t)-(int32_t)height); // negative height: top-down
    put16(1); put16(32); put32(0 /*BI_RGB*/); put32(pixelBytes);
    put32(2835); put32(2835); put32(0); put32(0);

    std::vector<uint8_t> bgra(pixelBytes);
    for (size_t i = 0; i < rgba.size(); ++i) {
        uint32_t p = rgba[i]; // bytes R,G,B,A
        bgra[i * 4 + 0] = (uint8_t)(p >> 16);
        bgra[i * 4 + 1] = (uint8_t)(p >> 8);
        bgra[i * 4 + 2] = (uint8_t)p;
        bgra[i * 4 + 3] = (uint8_t)(p >> 24);
    }
    std::fwrite(bgra.data(), 1, bgra.size(), f);
    std::fclose(f);
}

static void DestroyVulkanTexture(D3DDeviceState* state, const VulkanTexture& tex) {
    VkDevice device = VulkanBridge::Get().GetDevice();
    // Keep the image for the next same-size upload (the GPU is done with it by now).
    constexpr size_t kMaxFreeTextureImages = 128;
    if (tex.image != nullptr && tex.memory != nullptr && tex.view != nullptr &&
        state->freeTextureImages.size() < kMaxFreeTextureImages) {
        VulkanTexture pooled;
        pooled.image = tex.image;
        pooled.memory = tex.memory;
        pooled.view = tex.view;
        pooled.width = tex.width;
        pooled.height = tex.height;
        pooled.mipLevels = tex.mipLevels;
        state->freeTextureImages.push_back(pooled);
    } else {
        if (tex.view != nullptr) vkDestroyImageView(device, tex.view, nullptr);
        if (tex.image != nullptr) vkDestroyImage(device, tex.image, nullptr);
        if (tex.memory != nullptr) vkFreeMemory(device, tex.memory, nullptr);
    }
    auto freeSet = [&](VkDescriptorSet set) {
        if (set == nullptr) return;
        VkDescriptorPool pool = state->descPool;
        auto it = state->extraDescSetPool.find(set);
        if (it != state->extraDescSetPool.end()) {
            pool = it->second;
            state->extraDescSetPool.erase(it);
        }
        vkFreeDescriptorSets(device, pool, 1, &set);
    };
    freeSet(tex.descSet);
    for (VkDescriptorSet set : tex.variantSets) freeSet(set);
}

static void NoteTexturePoolMiss(D3DDeviceState* state, uint32_t width, uint32_t height, uint32_t mipLevels) {
    for (auto& w : state->texturePoolWants) {
        if (w.width == width && w.height == height && w.mipLevels == mipLevels) {
            w.misses++;
            return;
        }
    }
    if (state->texturePoolWants.size() < 16)
        state->texturePoolWants.push_back({width, height, mipLevels, 0, 1});
}

// Between scenes: create a few images toward each size's burst count (at most four
// per call, ~1 ms, inside the frame time the game spends waiting anyway).
static void ReplenishTexturePool(D3DDeviceState* state) {
    constexpr uint32_t kMaxWant = 32;
    int budget = 8;
    for (auto& w : state->texturePoolWants) {
        w.want = std::min(kMaxWant, std::max(w.want, w.misses));
        w.misses = 0;
        uint32_t have = 0;
        for (const auto& f : state->freeTextureImages)
            if (f.width == w.width && f.height == w.height && f.mipLevels == w.mipLevels) have++;
        while (have < w.want && budget > 0) {
            VulkanTexture pooled;
            pooled.width = w.width;
            pooled.height = w.height;
            pooled.mipLevels = w.mipLevels;
            VulkanBridge::Get().CreateImage(w.width, w.height, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, pooled.image, pooled.memory, w.mipLevels);
            if (!pooled.image || !pooled.memory) return;
            pooled.view = VulkanBridge::Get().CreateImageView(pooled.image, VK_FORMAT_R8G8B8A8_UNORM, w.mipLevels);
            state->freeTextureImages.push_back(pooled);
            have++;
            budget--;
        }
    }
}

// Call only after the scene's submission has completed (queue idle or fence).
static void DestroyRetiredTextures(D3DDeviceState* state) {
    for (const auto& tex : state->retiredTextures) DestroyVulkanTexture(state, tex);
    state->retiredTextures.clear();
}

// Keep a bounded number of transfers in flight rather than draining the entire
// graphics queue at every texture miss. The transfer's final shader-read barrier
// also applies to the scene submitted later on this same queue.
static D3DDeviceState::TextureUpload* AcquireTextureUpload(D3DDeviceState* state, VkDeviceSize bytes) {
    VkDevice device = VulkanBridge::Get().GetDevice();
    if (!state->textureUploadPool) {
        VkCommandPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        info.queueFamilyIndex = VulkanBridge::Get().GetGraphicsQueueFamilyIndex();
        if (vkCreateCommandPool(device, &info, nullptr, &state->textureUploadPool) != VK_SUCCESS) return nullptr;
    }
    D3DDeviceState::TextureUpload* slot = nullptr;
    for (auto& upload : state->textureUploads) {
        if (upload.pending) {
            const VkResult status = vkGetFenceStatus(device, upload.fence);
            if (status == VK_NOT_READY) continue;
            if (status != VK_SUCCESS) return nullptr;
            upload.pending = false;
        }
        slot = &upload;
        break;
    }
    if (!slot) {
        constexpr size_t kMaxUploads = 8;
        if (state->textureUploads.size() < kMaxUploads) {
            state->textureUploads.emplace_back();
            slot = &state->textureUploads.back();
        } else {
            slot = &state->textureUploads.front();
            ++g_perf.textureUploadWaits;
            PerfScope waitTime{g_perf.textureUploadWaitMs};
            if (vkWaitForFences(device, 1, &slot->fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) return nullptr;
            slot->pending = false;
        }
    }
    if (!slot->fence) {
        VkFenceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (vkCreateFence(device, &info, nullptr, &slot->fence) != VK_SUCCESS) return nullptr;
    }
    if (!slot->command) {
        VkCommandBufferAllocateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        info.commandPool = state->textureUploadPool;
        info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        info.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device, &info, &slot->command) != VK_SUCCESS) return nullptr;
    }
    if (slot->capacity < bytes) {
        if (slot->mapped) vkUnmapMemory(device, slot->memory);
        if (slot->buffer) vkDestroyBuffer(device, slot->buffer, nullptr);
        if (slot->memory) vkFreeMemory(device, slot->memory, nullptr);
        slot->buffer = nullptr;
        slot->memory = nullptr;
        slot->mapped = nullptr;
        slot->capacity = 0;
        VkBufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = std::max<VkDeviceSize>(bytes, 1024 * 1024);
        info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device, &info, nullptr, &slot->buffer) != VK_SUCCESS) return nullptr;
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, slot->buffer, &requirements);
        VkMemoryAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc.allocationSize = requirements.size;
        alloc.memoryTypeIndex = VulkanBridge::Get().FindMemoryType(requirements.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (vkAllocateMemory(device, &alloc, nullptr, &slot->memory) != VK_SUCCESS ||
            vkBindBufferMemory(device, slot->buffer, slot->memory, 0) != VK_SUCCESS ||
            vkMapMemory(device, slot->memory, 0, info.size, 0, &slot->mapped) != VK_SUCCESS) return nullptr;
        slot->capacity = info.size;
    }
    if (vkResetCommandBuffer(slot->command, 0) != VK_SUCCESS) return nullptr;
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(slot->command, &begin) != VK_SUCCESS) return nullptr;
    return slot;
}

static bool SubmitTextureUpload(D3DDeviceState::TextureUpload& upload) {
    VkDevice device = VulkanBridge::Get().GetDevice();
    if (vkEndCommandBuffer(upload.command) != VK_SUCCESS ||
        vkResetFences(device, 1, &upload.fence) != VK_SUCCESS) return false;
    VkSubmitInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    info.commandBufferCount = 1;
    info.pCommandBuffers = &upload.command;
    {
        std::lock_guard<std::recursive_mutex> lock(VulkanQueueMutex());
        if (vkQueueSubmit(VulkanBridge::Get().GetGraphicsQueue(), 1, &info, upload.fence) != VK_SUCCESS) return false;
    }
    upload.pending = true;
    ++g_perf.textureUploadSubmits;
    // Runtime comparison switch: retain identical transfers but wait per upload.
    static const bool async = [] {
        const char* e = std::getenv("FL_D3D_ASYNC_UPLOAD");
        return !(e && e[0] == '0');
    }();
    if (async) return true;
    ++g_perf.textureUploadWaits;
    PerfScope waitTime{g_perf.textureUploadWaitMs};
    return vkWaitForFences(device, 1, &upload.fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
}

// One surface's pixels as R8G8B8A8 (texture upload). A cube map calls it per face.
static void DecodeSurfaceRgba(DDraw::InternalSurface* surf, uint8_t* guestBuf, std::vector<uint32_t>& rgbaPixels) {
    const struct { uint32_t width, height; } tex{surf->width, surf->height};
    rgbaPixels.assign((size_t)tex.width * tex.height, 0xFFFFFFFF);

    if (surf->fourCC) {
        DecodeDxt(surf->fourCC, guestBuf, tex.width, tex.height, rgbaPixels.data());
    } else if (surf->bumpFormat && (surf->bpp == 16 || surf->bpp == 32)) {
        // Bump map: signed du/dv stored offset by 128 in R/G (so filtering stays
        // linear) and luminance in B (255 without one); d3d7_simple.frag decodes.
        struct Field { uint32_t mask = 0, shift = 0, bits = 0; };
        auto field = [](uint32_t mask) {
            Field f;
            f.mask = mask;
            if (!mask) return f;
            while (!((mask >> f.shift) & 1)) f.shift++;
            while ((mask >> (f.shift + f.bits)) & 1) f.bits++;
            return f;
        };
        const Field du = field(surf->rBitMask), dv = field(surf->gBitMask), lum = field(surf->bBitMask);
        auto signedByte = [](const Field& f, uint32_t pixel) -> uint32_t {
            if (!f.bits) return 128;
            int32_t v = (int32_t)((pixel & f.mask) >> f.shift);
            if (v & (1 << (f.bits - 1))) v -= 1 << f.bits;
            return (uint32_t)std::clamp(128 + v * 128 / (1 << (f.bits - 1)), 0, 255);
        };
        const bool wide = surf->bpp == 32;
        for (uint32_t y = 0; y < tex.height; y++) {
            const uint8_t* srcRow = guestBuf + y * surf->pitch;
            uint32_t* dstRow = rgbaPixels.data() + y * tex.width;
            for (uint32_t x = 0; x < tex.width; x++) {
                const uint32_t p = wide ? *(const uint32_t*)(srcRow + x * 4) : *(const uint16_t*)(srcRow + x * 2);
                const uint32_t l = lum.bits ? ((p & lum.mask) >> lum.shift) * 255 / ((1u << lum.bits) - 1) : 255;
                dstRow[x] = 0xFF000000u | (l << 16) | (signedByte(dv, p) << 8) | signedByte(du, p);
            }
        }
    } else if (surf->bpp == 32 || surf->bpp == 16) {
        // Decode through the surface's own channel masks. Alpha exists only for
        // DDPF_ALPHAPIXELS formats; X8R8G8B8/R5G6B5-style textures are opaque.
        bool hasMasks = surf->rBitMask || surf->gBitMask || surf->bBitMask;
        bool wide = surf->bpp == 32;
        uint32_t rMask = hasMasks ? surf->rBitMask : (wide ? 0x00FF0000 : 0xF800);
        uint32_t gMask = hasMasks ? surf->gBitMask : (wide ? 0x0000FF00 : 0x07E0);
        uint32_t bMask = hasMasks ? surf->bBitMask : (wide ? 0x000000FF : 0x001F);
        uint32_t aMask = surf->aBitMask;
        struct Channel { uint32_t mask = 0, shift = 0, max = 1; };
        auto makeChannel = [](uint32_t mask) {
            Channel c;
            if (!mask) return c;
            c.mask = mask;
            while (!((mask >> c.shift) & 1)) c.shift++;
            c.max = mask >> c.shift;
            return c;
        };
        const Channel cr = makeChannel(rMask), cg = makeChannel(gMask), cb = makeChannel(bMask), ca = makeChannel(aMask);
        auto decode = [&](uint32_t pixel) -> uint32_t {
            auto ch = [pixel](const Channel& c) -> uint32_t {
                return c.mask ? ((pixel & c.mask) >> c.shift) * 255 / c.max : 0;
            };
            uint32_t a = aMask ? ch(ca) : 0xFF;
            return (a << 24) | (ch(cb) << 16) | (ch(cg) << 8) | ch(cr);
        };
        // A8R8G8B8 / X8R8G8B8: the channels are already 8-bit, so decoding is a
        // swap of R and B (and an opaque alpha without an alpha mask). The general
        // decoder below divides per channel per pixel (~0.5 ms for 256x256).
        if (wide && rMask == 0x00FF0000u && gMask == 0x0000FF00u && bMask == 0x000000FFu &&
            (aMask == 0 || aMask == 0xFF000000u)) {
            const bool ck = surf->hasCKSrcBlt;
            const uint32_t opaque = aMask ? 0u : 0xFF000000u;
            for (uint32_t y = 0; y < tex.height; y++) {
                const uint32_t* srcRow = (const uint32_t*)(guestBuf + y * surf->pitch);
                uint32_t* dstRow = rgbaPixels.data() + y * tex.width;
                for (uint32_t x = 0; x < tex.width; x++) {
                    const uint32_t v = srcRow[x];
                    uint32_t c = (v & 0xFF00FF00u) | ((v >> 16) & 0xFFu) | ((v & 0xFFu) << 16) | opaque;
                    if (ck && v >= surf->ckSrcBltLow && v <= surf->ckSrcBltHigh) c &= 0x00FFFFFF;
                    dstRow[x] = c;
                }
            }
        } else if (wide) {
            const bool ck = surf->hasCKSrcBlt;
            for (uint32_t y = 0; y < tex.height; y++) {
                uint8_t* srcRow = guestBuf + y * surf->pitch;
                uint32_t* dstRow = rgbaPixels.data() + y * tex.width;
                for (uint32_t x = 0; x < tex.width; x++) {
                    const uint32_t v = *(const uint32_t*)(srcRow + x * 4);
                    uint32_t c = decode(v);
                    if (ck && v >= surf->ckSrcBltLow && v <= surf->ckSrcBltHigh) c &= 0x00FFFFFF;
                    dstRow[x] = c;
                }
            }
        } else {
            // Every 16-bit texel value decoded once per pixel format.
            struct LutKey {
                uint32_t r, g, b, a, ck, ckLow, ckHigh;
                bool operator<(const LutKey& o) const {
                    return std::tie(r, g, b, a, ck, ckLow, ckHigh) <
                           std::tie(o.r, o.g, o.b, o.a, o.ck, o.ckLow, o.ckHigh);
                }
            };
            static std::map<LutKey, std::vector<uint32_t>> s_luts;
            const bool ck = surf->hasCKSrcBlt;
            LutKey key{rMask, gMask, bMask, aMask, ck ? 1u : 0u,
                       ck ? surf->ckSrcBltLow : 0u, ck ? surf->ckSrcBltHigh : 0u};
            std::vector<uint32_t>& lut = s_luts[key];
            if (lut.empty()) {
                lut.resize(65536);
                for (uint32_t v = 0; v < 65536; v++) {
                    uint32_t c = decode(v);
                    if (ck && v >= surf->ckSrcBltLow && v <= surf->ckSrcBltHigh) c &= 0x00FFFFFF;
                    lut[v] = c;
                }
            }
            for (uint32_t y = 0; y < tex.height; y++) {
                const uint16_t* srcRow = (const uint16_t*)(guestBuf + y * surf->pitch);
                uint32_t* dstRow = rgbaPixels.data() + y * tex.width;
                for (uint32_t x = 0; x < tex.width; x++) dstRow[x] = lut[srcRow[x]];
            }
        }
    } else if (surf->bpp == 24) {
        // R8G8B8 (D3DX picks it for 24-bit .bmp textures): three bytes per texel,
        // read through the surface's masks, always opaque. Without this branch
        // the texture stayed at the 0xFFFFFFFF fill and drew solid white.
        auto shiftOf = [](uint32_t mask, uint32_t fallback) {
            if (!mask) return fallback;
            uint32_t shift = 0;
            while (!((mask >> shift) & 1)) shift++;
            return shift;
        };
        const uint32_t rShift = shiftOf(surf->rBitMask, 16);
        const uint32_t gShift = shiftOf(surf->gBitMask, 8);
        const uint32_t bShift = shiftOf(surf->bBitMask, 0);
        const bool ck = surf->hasCKSrcBlt;
        for (uint32_t y = 0; y < tex.height; y++) {
            const uint8_t* srcRow = guestBuf + y * surf->pitch;
            uint32_t* dstRow = rgbaPixels.data() + y * tex.width;
            for (uint32_t x = 0; x < tex.width; x++) {
                const uint8_t* t = srcRow + x * 3;
                const uint32_t v = (uint32_t)t[0] | ((uint32_t)t[1] << 8) | ((uint32_t)t[2] << 16);
                uint32_t c = 0xFF000000u | (((v >> bShift) & 0xFF) << 16) | (((v >> gShift) & 0xFF) << 8) |
                             ((v >> rShift) & 0xFF);
                if (ck && v >= surf->ckSrcBltLow && v <= surf->ckSrcBltHigh) c &= 0x00FFFFFF;
                dstRow[x] = c;
            }
        }
    } else if (surf->bpp == 8) {
        DDraw::InternalPalette pal;
        bool hasPal = false;
        if (surf->paletteAddr) {
            hasPal = DDraw::DDrawInternal::GetPalette(surf->paletteAddr, pal);
        }
        if (!hasPal) {
            DDraw::DDrawInternal::GetAnyPalette(pal);
        }
        for (uint32_t y = 0; y < tex.height; y++) {
            uint8_t* srcRow = guestBuf + y * surf->pitch;
            uint32_t* dstRow = rgbaPixels.data() + y * tex.width;
            for (uint32_t x = 0; x < tex.width; x++) {
                uint8_t idx = srcRow[x];
                uint8_t r = pal.entries[idx].peRed;
                uint8_t g = pal.entries[idx].peGreen;
                uint8_t b = pal.entries[idx].peBlue;
                uint8_t a = 0xFF;
                if (surf->hasCKSrcBlt && idx >= surf->ckSrcBltLow && idx <= surf->ckSrcBltHigh) {
                    a = 0;
                }
                dstRow[x] = (a << 24) | (b << 16) | (g << 8) | r;
            }
        }
    }

    // Keyed texels are alpha 0 but keep the key colour (magenta), which bilinear
    // filtering bleeds into the edges of the opaque texels (pink outlines). Give
    // them the average colour of their opaque neighbours instead.
    if (surf->hasCKSrcBlt && !surf->bumpFormat && (surf->bpp == 32 || surf->bpp == 24 || surf->bpp == 16 || surf->bpp == 8) &&
        guestBuf) {
        const int w = (int)tex.width, h = (int)tex.height;
        auto keyed = [&](int x, int y) {
            const uint8_t* row = guestBuf + (size_t)y * surf->pitch;
            const uint8_t* t = row + (size_t)x * 3;
            const uint32_t v = (surf->bpp == 32) ? ((const uint32_t*)row)[x]
                             : (surf->bpp == 24) ? ((uint32_t)t[0] | ((uint32_t)t[1] << 8) | ((uint32_t)t[2] << 16))
                             : (surf->bpp == 16) ? ((const uint16_t*)row)[x]
                                                 : row[x];
            return v >= surf->ckSrcBltLow && v <= surf->ckSrcBltHigh;
        };
        const std::vector<uint32_t> src = rgbaPixels;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                if ((src[y * w + x] >> 24) || !keyed(x, y)) continue;
                uint32_t r = 0, g = 0, b = 0, n = 0;
                for (int dy = -1; dy <= 1; dy++) {
                    for (int dx = -1; dx <= 1; dx++) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h || keyed(nx, ny)) continue;
                        const uint32_t p = src[ny * w + nx];
                        r += p & 0xFF; g += (p >> 8) & 0xFF; b += (p >> 16) & 0xFF; n++;
                    }
                }
                if (n) rgbaPixels[y * w + x] = ((b / n) << 16) | ((g / n) << 8) | (r / n);
            }
        }
    }

}

static VulkanTexture UploadD3DTexture(D3DDeviceState* state, uint32_t surfAddr) {
    LOG_INFO << "[D3DInternal] UploadD3DTexture: surfAddr = 0x" << std::hex << surfAddr << std::dec << std::endl;
    if (!surfAddr) {
        return GetOrCreateDummyTexture(state);
    }
    
    DDraw::InternalSurface* surf = DDraw::DDrawSurfaceInternal::GetSurface(surfAddr);
    if (!surf) {
        LOG_INFO << "[D3DInternal] UploadD3DTexture: surf NOT found for 0x" << std::hex << surfAddr << std::dec << std::endl;
        return GetOrCreateDummyTexture(state);
    }
    
    LOG_INFO << "[D3DInternal] UploadD3DTexture: surf found: " << surf->width << "x" << surf->height << " bpp=" << surf->bpp << std::endl;
    
    // Render-to-texture: a target's last scene may still be on the GPU only. Write
    // it back and bump the uniqueness so the cached texture is re-uploaded.
    if (D3DInternal::ResolvePendingWriteback(surfAddr)) surf->uniquenessValue++;

    // A cube map changes when any face does.
    uint32_t uniqueness = surf->uniquenessValue;
    for (int i = 1; i < 6; ++i)
        if (DDraw::InternalSurface* f = surf->cubeFaces[i] ? DDraw::DDrawSurfaceInternal::GetSurface(surf->cubeFaces[i]) : nullptr)
            uniqueness += f->uniquenessValue * (uint32_t)(i * 2 + 1);

    auto it = state->textureCache.find(surfAddr);
    if (it != state->textureCache.end() && it->second.uniquenessValue == uniqueness) {
        return it->second;
    }
    
    if (it != state->textureCache.end()) {
        // Earlier draws in this scene may still reference the old texture; freeing its
        // descriptor set now lets the next allocation reuse it, so those draws sample
        // the wrong image (or a destroyed one). Retire it until the scene completes.
        if (state->inScene || state->scenePending) state->retiredTextures.push_back(it->second);
        else DestroyVulkanTexture(state, it->second);
        state->textureCache.erase(it);
    }
    
    uint8_t* guestBuf = nullptr;
    if (surf->guestBufferAddr) {
        guestBuf = Host::GetEngine()->GetPointer(surf->guestBufferAddr);
    }
    if (!guestBuf && !surf->pixels.empty()) {
        guestBuf = surf->pixels.data();
    }
    
    LOG_INFO << "[D3DInternal] UploadD3DTexture: guestBuf = " << (void*)guestBuf 
             << " guestBufferAddr = 0x" << std::hex << surf->guestBufferAddr 
             << " pixels.size() = " << std::dec << surf->pixels.size() << std::endl;
             
    VulkanTexture tex;
    tex.width = surf->width;
    tex.height = surf->height;
    tex.uniquenessValue = uniqueness;
    
    if (!guestBuf || tex.width == 0 || tex.height == 0) {
        LOG_INFO << "[D3DInternal] UploadD3DTexture: NULL guestBuf or zero dimensions, returning dummy texture" << std::endl;
        return GetOrCreateDummyTexture(state);
    }
    
    LOG_INFO << "[D3DInternal] UploadD3DTexture: Uploading texture data to Vulkan..." << std::endl;
    PerfScope perfUpload{g_perf.uploadMs}; g_perf.uploads++; // FL_PERF
    // FL_PERF: per-stage cost of the first uploads ([TEXUPLOAD] on stderr).
    const bool stageTrace = PerfReportEnabled() && [] { static int n = 0; return n++ < 60; }();
    uint64_t stageT = stageTrace ? PerfNowNs() : 0;
    std::string stages;
    auto stage = [&](const char* name) {
        if (!stageTrace) return;
        const uint64_t now = PerfNowNs();
        stages += std::string(" ") + name + "=" + std::to_string((now - stageT) / 1000) + "us";
        stageT = now;
    };

    std::vector<uint32_t> rgbaPixels;
    DecodeSurfaceRgba(surf, guestBuf, rgbaPixels);
    stage("decode");
    // A cube map: the other five faces below +X, one face-height each (the
    // fragment shader's cubeAtlas picks the face).
    const uint32_t faceHeight = tex.height;
    if (surf->cubeFaces[1]) {
        rgbaPixels.resize((size_t)tex.width * faceHeight * 6, 0xFF000000u);
        std::vector<uint32_t> facePixels;
        for (int i = 1; i < 6; ++i) {
            DDraw::InternalSurface* face = DDraw::DDrawSurfaceInternal::GetSurface(surf->cubeFaces[i]);
            uint8_t* faceBuf = (face && face->guestBufferAddr) ? Host::GetEngine()->GetPointer(face->guestBufferAddr) : nullptr;
            if (!faceBuf || face->width != tex.width || face->height != faceHeight) continue;
            DecodeSurfaceRgba(face, faceBuf, facePixels);
            std::copy(facePixels.begin(), facePixels.end(), rgbaPixels.begin() + (size_t)i * tex.width * faceHeight);
        }
        tex.height = faceHeight * 6;
    }

    if (Host::s_texDump) {
        // Bounded: streaming games re-upload the same surface thousands of times.
        static std::map<uint32_t, uint32_t> s_dumpsPerSurface;
        static uint32_t s_dumpsTotal = 0;
        uint32_t& n = s_dumpsPerSurface[surfAddr];
        if (n < 3 && s_dumpsTotal < 3000) {
            ++n; ++s_dumpsTotal;
            DumpTexture(surfAddr, surf->uniquenessValue, surf->bpp, tex.width, tex.height, rgbaPixels);
        }
    }

    LOG_INFO << "[D3DInternal] UploadD3DTexture: surf=0x" << std::hex << surfAddr
             << " version=" << std::dec << tex.uniquenessValue
             << " pixels(first/center/last)=0x" << std::hex << rgbaPixels.front()
             << "/0x" << rgbaPixels[rgbaPixels.size() / 2]
             << "/0x" << rgbaPixels.back() << std::dec << std::endl;
    
    // The game's textures carry no usable mip chain, so build a full one on the GPU;
    // without it minified surfaces (fences, ground) alias and shimmer.
    uint32_t mipLevels = 1;
    for (uint32_t m = std::max(tex.width, faceHeight); m > 1; m >>= 1) mipLevels++;
    tex.mipLevels = mipLevels;

    // Reuse a released image of the same size (and its view) when there is one.
    VkImageView pooledView = nullptr;
    for (size_t i = 0; i < state->freeTextureImages.size(); i++) {
        const VulkanTexture& f = state->freeTextureImages[i];
        if (f.width == tex.width && f.height == tex.height && f.mipLevels == mipLevels) {
            tex.image = f.image;
            tex.memory = f.memory;
            pooledView = f.view;
            state->freeTextureImages[i] = state->freeTextureImages.back();
            state->freeTextureImages.pop_back();
            break;
        }
    }
    const bool pooledImage = tex.image != VK_NULL_HANDLE;
    if (!pooledImage) NoteTexturePoolMiss(state, tex.width, tex.height, mipLevels);
    if (!tex.image) {
        VulkanBridge::Get().CreateImage(tex.width, tex.height, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, tex.image, tex.memory, mipLevels);
    }
    stage(pooledImage ? "image(pooled)" : "image(new)");

    const VkDeviceSize uploadBytes = rgbaPixels.size() * 4;
    g_perf.uploadBytes += uploadBytes;
    auto* upload = AcquireTextureUpload(state, uploadBytes);
    if (!upload) {
        std::cerr << "[D3DInternal] Failed to acquire texture upload slot" << std::endl;
        tex.view = pooledView;
        DestroyVulkanTexture(state, tex);
        return GetOrCreateDummyTexture(state);
    }
    stage("staging");
    std::memcpy(upload->mapped, rgbaPixels.data(), (size_t)uploadBytes);
    stage("copy");
    VkBuffer stagingBuffer = upload->buffer;
    VkCommandBuffer cmd = upload->command;
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = tex.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = mipLevels;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    
    VkBufferImageCopy region = {};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {tex.width, tex.height, 1};
    vkCmdCopyBufferToImage(cmd, stagingBuffer, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    
    // Blit each level from the one above, then hand every level to the shader.
    VkImageMemoryBarrier mb = barrier;
    mb.subresourceRange.levelCount = 1;
    int32_t mw = (int32_t)tex.width, mh = (int32_t)tex.height;
    for (uint32_t level = 1; level < mipLevels; level++) {
        mb.subresourceRange.baseMipLevel = level - 1;
        mb.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        mb.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &mb);
        const int32_t nw = std::max(1, mw / 2), nh = std::max(1, mh / 2);
        VkImageBlit blit = {};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
        blit.srcOffsets[1] = {mw, mh, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        blit.dstOffsets[1] = {nw, nh, 1};
        vkCmdBlitImage(cmd, tex.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        mb.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        mb.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        mb.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &mb);
        mw = nw; mh = nh;
    }
    mb.subresourceRange.baseMipLevel = mipLevels - 1;
    mb.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    mb.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &mb);
    
    stage("record");
    const bool submitted = SubmitTextureUpload(*upload);
    stage("submit");
    if (!submitted) {
        std::cerr << "[D3DInternal] Failed to submit texture upload" << std::endl;
        tex.view = pooledView;
        if (upload->pending) state->retiredTextures.push_back(tex);
        else DestroyVulkanTexture(state, tex);
        return GetOrCreateDummyTexture(state);
    }

    tex.view = pooledView ? pooledView : VulkanBridge::Get().CreateImageView(tex.image, VK_FORMAT_R8G8B8A8_UNORM, mipLevels);
    stage("view");
    tex.descSet = AllocateAndWriteDescriptorSet(state, tex.view);
    stage("desc");
    if (stageTrace)
        std::fprintf(stderr, "[TEXUPLOAD] %ux%u bpp=%u mips=%u%s\n", tex.width, tex.height, surf->bpp, mipLevels,
                     stages.c_str());
    state->textureCache[surfAddr] = tex;
    return tex;
}

// Copies a draw's vertices into the device's persistently mapped stream buffer.
// When the stream is full mid-scene the old buffer is still referenced by the
// command buffer, so it is retired to pendingCleanup and a larger one replaces it.
// Vertices and 16-bit indices share the stream; each append starts at a multiple
// of align (the bind offset of an index buffer must be a multiple of its size).
static bool AppendToStream(D3DDeviceState* state, const void* data, VkDeviceSize bytes, VkDeviceSize align,
                           VkBuffer& outBuffer, VkDeviceSize& outOffset) {
    VkDevice device = VulkanBridge::Get().GetDevice();
    state->streamOffset = (state->streamOffset + align - 1) / align * align;
    if (!state->streamBuffer || state->streamOffset + bytes > state->streamCapacity) {
        VkDeviceSize capacity = std::max<VkDeviceSize>({state->streamCapacity * 2, bytes, 4 * 1024 * 1024});
        if (state->streamBuffer) {
            vkUnmapMemory(device, state->streamMemory);
            state->pendingCleanup.push_back({state->streamBuffer, state->streamMemory});
            state->streamBuffer = nullptr;
            state->streamMemory = nullptr;
            state->streamMapped = nullptr;
            state->streamCapacity = 0;
        }

        VkBufferCreateInfo bufInfo{};
        bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufInfo.size = capacity;
        bufInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkBuffer buffer = nullptr;
        if (vkCreateBuffer(device, &bufInfo, nullptr, &buffer) != VK_SUCCESS) {
            std::cerr << "[D3DInternal] Failed to create vertex stream buffer" << std::endl;
            return false;
        }

        VkMemoryRequirements memReq;
        vkGetBufferMemoryRequirements(device, buffer, &memReq);
        VkMemoryAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocInfo.allocationSize = memReq.size;
        allocInfo.memoryTypeIndex = VulkanBridge::Get().FindMemoryType(memReq.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkDeviceMemory memory = nullptr;
        if (vkAllocateMemory(device, &allocInfo, nullptr, &memory) != VK_SUCCESS) {
            std::cerr << "[D3DInternal] Failed to allocate vertex stream memory" << std::endl;
            vkDestroyBuffer(device, buffer, nullptr);
            return false;
        }
        vkBindBufferMemory(device, buffer, memory, 0);

        void* mapped = nullptr;
        vkMapMemory(device, memory, 0, capacity, 0, &mapped);
        state->streamBuffer = buffer;
        state->streamMemory = memory;
        state->streamMapped = (uint8_t*)mapped;
        state->streamCapacity = capacity;
        state->streamOffset = 0;
    }

    std::memcpy(state->streamMapped + state->streamOffset, data, (size_t)bytes);
    outBuffer = state->streamBuffer;
    outOffset = state->streamOffset;
    state->streamOffset += bytes;
    return true;
}

static bool AppendToVertexStream(D3DDeviceState* state, const UnpackedVertex* verts, VkDeviceSize bytes,
                                 VkBuffer& outBuffer, VkDeviceSize& outOffset) {
    return AppendToStream(state, verts, bytes, 4, outBuffer, outOffset);
}

static VkBlendFactor MapD3DBlend(uint32_t blend) {
    switch (blend) {
    case 1:  return VK_BLEND_FACTOR_ZERO;
    case 2:  return VK_BLEND_FACTOR_ONE;
    case 3:  return VK_BLEND_FACTOR_SRC_COLOR;
    case 4:  return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 5:  return VK_BLEND_FACTOR_SRC_ALPHA;
    case 6:  return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 7:  return VK_BLEND_FACTOR_DST_ALPHA;
    case 8:  return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 9:  return VK_BLEND_FACTOR_DST_COLOR;
    case 10: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 11: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    default: return VK_BLEND_FACTOR_ONE;
    }
}

static VkCompareOp MapD3DCmp(uint32_t cmp) {
    switch (cmp) {
    case 1:  return VK_COMPARE_OP_NEVER;
    case 2:  return VK_COMPARE_OP_LESS;
    case 3:  return VK_COMPARE_OP_EQUAL;
    case 4:  return VK_COMPARE_OP_LESS_OR_EQUAL;
    case 5:  return VK_COMPARE_OP_GREATER;
    case 6:  return VK_COMPARE_OP_NOT_EQUAL;
    case 7:  return VK_COMPARE_OP_GREATER_OR_EQUAL;
    default: return VK_COMPARE_OP_ALWAYS;
    }
}

// Binds the pipeline for the current blend/depth render states (building it
// on first use) and pushes texture stage 0 plus the alpha test to the shader.
// Stages run in order until the first colour op of D3DTOP_DISABLE; the pipeline
// has three. Stage 0 is skipped without a texture (see below), and so is a later
// stage that reads D3DTA_TEXTURE (or is a bump stage) with none bound.
constexpr uint32_t kPipelineStages = 3;
static bool StageActive(const D3DDeviceState* state, uint32_t stage) {
    if (stage >= kPipelineStages || !state->textures[0]) return false;
    for (uint32_t s = 0; s <= stage; s++) {
        const uint32_t* tss = state->textureStageState[s];
        if (tss[D3DTSS_COLOROP] <= 1) return false;
        if (s == 0 || state->textures[s]) continue;
        auto readsTexture = [](uint32_t arg) { return (arg & 0x0F) == 2; }; // D3DTA_TEXTURE
        const uint32_t op = tss[D3DTSS_COLOROP];
        if (op == 22 || op == 23 || readsTexture(tss[D3DTSS_COLORARG1]) || readsTexture(tss[D3DTSS_COLORARG2]) ||
            (tss[D3DTSS_ALPHAOP] > 1 && (readsTexture(tss[D3DTSS_ALPHAARG1]) || readsTexture(tss[D3DTSS_ALPHAARG2]))))
            return false;
    }
    return true;
}

// layout: the vertex-shader T&L layout (its tnl* fields), or null for the CPU path.
// False only when the T&L pipeline could not be built (the caller falls back).
static bool BindPipelineForRenderState(D3DDeviceState* state, const D3DPipelineVariant* layout = nullptr) {
    const uint32_t* rs = state->renderstate;

    D3DPipelineVariant variant;
    if (state->msaa) variant.samples = state->msaa->samples;
    std::array<uint32_t, 16> layoutKey{};
    if (layout) {
        variant.tnlStride = layout->tnlStride;
        layoutKey[1] = layout->tnlStride;
        for (uint32_t i = 0; i < 7; i++) {
            variant.tnlOffset[i] = layout->tnlOffset[i];
            variant.tnlFormat[i] = layout->tnlFormat[i];
            layoutKey[2 + i] = layout->tnlOffset[i];
            layoutKey[9 + i] = (uint32_t)layout->tnlFormat[i];
        }
    }
    uint32_t srcBlend = rs[D3DRENDERSTATE_SRCBLEND] & 0xF;
    uint32_t dstBlend = rs[D3DRENDERSTATE_DESTBLEND] & 0xF;
    variant.blendEnable = rs[D3DRENDERSTATE_ALPHABLENDENABLE] != 0;
    if (srcBlend == 12) {        // D3DBLEND_BOTHSRCALPHA
        srcBlend = 5; dstBlend = 6;
    } else if (srcBlend == 13) { // D3DBLEND_BOTHINVSRCALPHA
        srcBlend = 6; dstBlend = 5;
    }
    if (variant.blendEnable) {
        variant.srcFactor = MapD3DBlend(srcBlend);
        variant.dstFactor = MapD3DBlend(dstBlend);
    }
    uint32_t zFunc = rs[D3DRENDERSTATE_ZFUNC] & 0xF;
    // ZENABLE only has an effect with a z-buffer attached to the render target. Tomb
    // Raider II without its ZBuffer option sets ZENABLE but attaches none and relies
    // on polygon sorting; testing against our never-cleared depth image hid rooms.
    DDraw::InternalSurface* rtSurf = state->renderTargetAddr
        ? DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr) : nullptr;
    const bool hasZBuffer = rtSurf && rtSurf->zBufferAddr;
    variant.depthTest = hasZBuffer && rs[D3DRENDERSTATE_ZENABLE] != 0;
    variant.depthWrite = variant.depthTest && rs[D3DRENDERSTATE_ZWRITEENABLE] != 0;
    variant.depthCompare = MapD3DCmp(zFunc);
    // Back-face culling: always drawing both sides showed the inside of whatever the
    // camera passed through (3DMark's Adventure: a beam smeared across the screen, the
    // inside of the ship as a black shape). Points and lines become quads whose
    // winding means nothing, so they are never culled.
    uint32_t cull = rs[D3DRENDERSTATE_CULLMODE] & 0x3; // D3DCULL_NONE=1, CW=2, CCW=3
    if (state->drawPointsOrLines || cull < 2) cull = 1;
    variant.cullMode = cull == 3 ? VK_CULL_MODE_BACK_BIT : cull == 2 ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;

    uint32_t key = (variant.blendEnable ? 1u : 0u) | (srcBlend << 1) | (dstBlend << 5) |
                   (variant.depthTest ? 1u << 9 : 0u) | (variant.depthWrite ? 1u << 10 : 0u) | (zFunc << 11) |
                   (cull << 15);
    if (!variant.blendEnable) key &= ~0x1FEu; // factors are irrelevant with blending off

    VkPipeline pipeline = nullptr;
    if (layout) {
        layoutKey[0] = key;
        auto it = state->tnlPipelineVariants.find(layoutKey);
        if (it != state->tnlPipelineVariants.end()) {
            pipeline = it->second;
        } else {
            pipeline = VulkanBridge::Get().CreateGraphicsPipeline(state->renderPass, state->pipelineLayout,
                                                                  state->descSetLayout, variant);
            state->tnlPipelineVariants[layoutKey] = pipeline;
            LOG_INFO << "[D3DInternal] Built T&L pipeline variant key=0x" << std::hex << key << std::dec
                     << " stride=" << variant.tnlStride << std::endl;
        }
        if (!pipeline) return false; // the CPU pipeline cannot read the game's vertex layout
    } else {
        auto it = state->pipelineVariants.find(key);
        if (it != state->pipelineVariants.end()) {
            pipeline = it->second;
        } else {
            pipeline = VulkanBridge::Get().CreateGraphicsPipeline(state->renderPass, state->pipelineLayout,
                                                                  state->descSetLayout, variant);
            state->pipelineVariants[key] = pipeline;
            LOG_INFO << "[D3DInternal] Built pipeline variant key=0x" << std::hex << key << std::dec
                     << " blend=" << variant.blendEnable << " src=" << srcBlend << " dst=" << dstBlend
                     << " ztest=" << variant.depthTest << " zwrite=" << variant.depthWrite << " zfunc=" << zFunc << std::endl;
        }
    }
    if (!pipeline) pipeline = state->graphicsPipeline;
    if (pipeline != state->boundPipeline) {
        vkCmdBindPipeline(state->commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        state->boundPipeline = pipeline;
    }

    const uint32_t* tss = state->textureStageState[0];
    D3DStageConstants pc{};
    pc.colorOp = tss[D3DTSS_COLOROP];
    pc.colorArg1 = tss[D3DTSS_COLORARG1];
    pc.colorArg2 = tss[D3DTSS_COLORARG2];
    pc.alphaOp = tss[D3DTSS_ALPHAOP];
    pc.alphaArg1 = tss[D3DTSS_ALPHAARG1];
    pc.alphaArg2 = tss[D3DTSS_ALPHAARG2];
    // A stage with no texture passes the diffuse colour and alpha through. Revenant's
    // sword trail is untextured, lit and translucent, drawn with SELECTARG1(TEXTURE):
    // sampling the white dummy texture made it solid white.
    if (!state->textures[0]) pc.colorOp = 1; // D3DTOP_DISABLE
    pc.alphaFunc = rs[D3DRENDERSTATE_ALPHATESTENABLE] ? (rs[D3DRENDERSTATE_ALPHAFUNC] & 0xF) : 0;
    pc.alphaRef = rs[D3DRENDERSTATE_ALPHAREF] & 0xFF;
    const bool forceColorKey = Host::GetInstance() &&
                               Host::GetInstance()->GetGameSettings().forceD3DColorKey;
    if ((rs[D3DRENDERSTATE_COLORKEYENABLE] || forceColorKey) && state->textures[0]) {
        // Keyed texels are rejected outright (no colour, no depth), not merely
        // blended away: Sonic R draws keyed sprites before the backdrop.
        DDraw::InternalSurface* texSurf = DDraw::DDrawSurfaceInternal::GetSurface(state->textures[0]);
        pc.colorKey = (texSurf && texSurf->hasCKSrcBlt) ? 1u : 0u;
    }
    pc.fogEnable = rs[D3DRENDERSTATE_FOGENABLE] ? 1u : 0u;
    pc.fogColor = rs[D3DRENDERSTATE_FOGCOLOR] & 0x00FFFFFF;
    pc.tfactor = rs[D3DRENDERSTATE_TEXTUREFACTOR];
    pc.specularEnable = rs[D3DRENDERSTATE_SPECULARENABLE] ? 1u : 0u;
    for (uint32_t s = 0; s < 3; s++)
        if (IsCubeTexture(state->textures[s])) pc.cubeMask |= 1u << s;
    const uint32_t* tss1 = state->textureStageState[1];
    pc.colorOp1 = StageActive(state, 1) ? tss1[D3DTSS_COLOROP] : 1u; // D3DTOP_DISABLE
    pc.colorArg1_1 = tss1[D3DTSS_COLORARG1];
    pc.colorArg2_1 = tss1[D3DTSS_COLORARG2];
    pc.alphaOp1 = tss1[D3DTSS_ALPHAOP];
    pc.alphaArg1_1 = tss1[D3DTSS_ALPHAARG1];
    pc.alphaArg2_1 = tss1[D3DTSS_ALPHAARG2];
    const uint32_t* tss2 = state->textureStageState[2];
    pc.colorOp2 = StageActive(state, 2) ? tss2[D3DTSS_COLOROP] : 1u;
    pc.colorArg1_2 = tss2[D3DTSS_COLORARG1];
    pc.colorArg2_2 = tss2[D3DTSS_COLORARG2];
    pc.alphaOp2 = tss2[D3DTSS_ALPHAOP];
    pc.alphaArg1_2 = tss2[D3DTSS_ALPHAARG1];
    pc.alphaArg2_2 = tss2[D3DTSS_ALPHAARG2];
    // The bump stage's matrix and luminance terms (floats stored as DWORDs). One bump
    // stage per draw: the next stage consumes its offset.
    const uint32_t ops[2] = {tss[D3DTSS_COLOROP], pc.colorOp1};
    for (uint32_t s = 0; s < 2; s++) {
        if (ops[s] != 22 && ops[s] != 23) continue;
        const uint32_t* bt = state->textureStageState[s];
        std::memcpy(&pc.bumpMat[0], &bt[D3DTSS_BUMPENVMAT00], 4);
        std::memcpy(&pc.bumpMat[1], &bt[D3DTSS_BUMPENVMAT01], 4);
        std::memcpy(&pc.bumpMat[2], &bt[D3DTSS_BUMPENVMAT10], 4);
        std::memcpy(&pc.bumpMat[3], &bt[D3DTSS_BUMPENVMAT11], 4);
        std::memcpy(&pc.bumpLScale, &bt[D3DTSS_BUMPENVLSCALE], 4);
        std::memcpy(&pc.bumpLOffset, &bt[D3DTSS_BUMPENVLOFFSET], 4);
        break;
    }
    static_assert(sizeof(pc) <= sizeof(state->boundPush), "boundPush too small");
    if (!state->boundPushValid || std::memcmp(state->boundPush, &pc, sizeof(pc)) != 0) {
        vkCmdPushConstants(state->commandBuffer, state->pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(pc), &pc);
        std::memcpy(state->boundPush, &pc, sizeof(pc));
        state->boundPushValid = true;
    }
    return true;
}

// Stage 0's D3DTSS_ADDRESSU/V and MAGFILTER as a sampler variant index. Unset
// states (0) keep the default wrap + bilinear sampler (variant 0).
// A 2D screen-space draw: an orthographic projection, or pre-transformed (XYZRHW)
// vertices that are genuinely flat 2D rather than CPU-transformed 3D perspective
// geometry (Unreal Engine 1's D3DDrv submits every 3D wall, lightmap, and mesh as
// XYZRHW with perspective 1/Z in RHW).
static bool IsScreenSpaceDraw(const D3DDeviceState* state, uint32_t fvf,
                              const std::vector<UnpackedVertex>* unpacked = nullptr) {
    if (StageActive(state, 1)) return false;
    if (fvf & 0x004) { // D3DFVF_XYZRHW
        if (!unpacked || unpacked->empty()) return false;
        const float w0 = (*unpacked)[0].w;
        if (!(w0 > 0.0f) || !std::isfinite(w0)) return false;
        const float z0 = (*unpacked)[0].z / w0;
        for (const UnpackedVertex& v : *unpacked) {
            if (std::abs(v.w - w0) > 1e-3f) return false;
            if (std::abs(v.z / v.w - z0) > 1e-4f) return false;
        }
        const uint32_t* rs = state->renderstate;
        const bool zTested = rs[D3DRENDERSTATE_ZENABLE] != 0 && rs[D3DRENDERSTATE_ZFUNC] != 8; // D3DCMP_ALWAYS
        return !zTested || std::abs(w0 - 1.0f) < 1e-3f;
    }
    const D3DMATRIX& proj = state->transforms[D3DTRANSFORMSTATE_PROJECTION];
    return proj.m[3][3] == 1.0f && proj.m[2][3] == 0.0f;
}

static std::atomic<bool> g_nearestFilter2D{false};
static std::atomic<int> g_anisotropy{0};

void D3DInternal::SetNearestFilter2D(bool on) { g_nearestFilter2D = on; }
void D3DInternal::SetAnisotropy(int level) {
    g_anisotropy = (level >= 16) ? 16 : (level >= 8) ? 8 : (level >= 4) ? 4 : (level >= 2) ? 2 : 0;
}

static uint32_t SamplerVariantIndex(const D3DDeviceState* state, uint32_t stage = 0) {
    const uint32_t* tss = state->textureStageState[stage];
    // D3DTADDRESS_WRAP=1, MIRROR=2, CLAMP=3, BORDER=4 -> 0..3
    auto addr = [](uint32_t v) -> uint32_t { return (v >= 2 && v <= 4) ? v - 1 : 0; };
    const uint32_t addrBits = addr(tss[D3DTSS_ADDRESSU]) | (addr(tss[D3DTSS_ADDRESSV]) << 2);
    const bool forceNearest = stage == 0 && state->drawPretransformed && g_nearestFilter2D.load(std::memory_order_relaxed);
    const bool magPoint = tss[D3DTSS_MAGFILTER] == 1 || forceNearest; // D3DTFG_POINT
    const bool minPoint = tss[D3DTSS_MINFILTER] == 1 || forceNearest; // D3DTFN_POINT
    if (stage == 0 && !state->drawPretransformed && !magPoint && !minPoint) {
        int aniso = g_anisotropy.load(std::memory_order_relaxed);
        if (aniso < 2 && (tss[D3DTSS_MINFILTER] == 3 || tss[D3DTSS_MAGFILTER] == 3))
            aniso = (int)tss[D3DTSS_MAXANISOTROPY];
        if (aniso >= 2 && VulkanBridge::Get().GetMaxSamplerAnisotropy() >= 2.0f) {
            const uint32_t anisoIdx = (aniso >= 16) ? 3u : (aniso >= 8) ? 2u : (aniso >= 4) ? 1u : 0u;
            return 192u + anisoIdx * 16u + addrBits;
        }
    }
    // D3DTSS_MIPFILTER: 0 (unset) / 1 (D3DTFP_NONE) -> 0, 2 (POINT) -> 1, 3 (LINEAR) -> 2
    const uint32_t mipRaw = tss[D3DTSS_MIPFILTER];
    const uint32_t mip = (mipRaw == 2) ? 1u : (mipRaw == 3) ? 2u : 0u;
    return addrBits | (magPoint ? 16u : 0u) | (minPoint ? 32u : 0u) | (mip << 6);
}

static VkSampler GetSamplerVariant(D3DDeviceState* state, uint32_t variant) {
    if (variant == 0 || variant >= kSamplerVariants) return state->sampler;
    if (state->samplerVariants[variant]) return state->samplerVariants[variant];
    static const VkSamplerAddressMode kModes[4] = {
        VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER};
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    info.compareOp = VK_COMPARE_OP_ALWAYS;
    if (variant >= 192u) {
        const uint32_t anisoIdx = (variant - 192u) >> 4;
        const uint32_t addrBits = (variant - 192u) & 15u;
        info.magFilter = VK_FILTER_LINEAR;
        info.minFilter = VK_FILTER_LINEAR;
        info.addressModeU = kModes[addrBits & 3];
        info.addressModeV = kModes[(addrBits >> 2) & 3];
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.maxLod = VK_LOD_CLAMP_NONE;
        info.anisotropyEnable = VK_TRUE;
        info.maxAnisotropy = std::min((float)(2u << anisoIdx), VulkanBridge::Get().GetMaxSamplerAnisotropy());
    } else {
        const uint32_t mip = (variant >> 6) & 3u;
        info.magFilter = (variant & 16) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        info.minFilter = (variant & 32) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        info.addressModeU = kModes[variant & 3];
        info.addressModeV = kModes[(variant >> 2) & 3];
        info.mipmapMode = (mip == 1) ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.maxLod = (mip == 0) ? 0.0f : VK_LOD_CLAMP_NONE;
    }
    if (vkCreateSampler(VulkanBridge::Get().GetDevice(), &info, nullptr, &state->samplerVariants[variant]) != VK_SUCCESS) {
        state->samplerVariants[variant] = nullptr;
        return state->sampler;
    }
    return state->samplerVariants[variant];
}

// The descriptor set for `texAddr` sampled with stage `stage`'s address/filter state.
static VkDescriptorSet StageDescriptorSet(D3DDeviceState* state, uint32_t stage, uint32_t texAddr) {
    VulkanTexture tex = UploadD3DTexture(state, texAddr);

    // Unreal draws screen tiles with CLAMP and the world with WRAP; wrapping a
    // clamped tile's bilinear taps pulled in the opposite edge (seams).
    uint32_t variant = SamplerVariantIndex(state, stage);
    if (variant != 0 && tex.view != nullptr) {
        auto it = state->textureCache.find(texAddr);
        if (it == state->textureCache.end() || it->second.view != tex.view) it = state->textureCache.find(0);
        if (it != state->textureCache.end() && it->second.view == tex.view) {
            VkDescriptorSet& set = it->second.variantSets[variant];
            if (!set) set = AllocateAndWriteDescriptorSet(state, tex.view, GetSamplerVariant(state, variant));
            if (set) tex.descSet = set;
        }
    }
    return tex.descSet;
}

static void BindTextureDescriptorSet(D3DDeviceState* state) {
    LOG_INFO << "[D3DInternal] BindTextureDescriptorSet: textures[0] = 0x" << std::hex << state->textures[0] << std::dec << std::endl;
    VkDescriptorSet set0 = StageDescriptorSet(state, 0, state->textures[0]);
    if (set0 == nullptr) {
        LOG_INFO << "[D3DInternal] BindTextureDescriptorSet: texture has null descSet!" << std::endl;
        return;
    }
    // Every set must hold something; an inactive stage keeps what is bound (or
    // repeats stage 0's).
    VkDescriptorSet* bound[kPipelineStages] = {&state->boundDescSet, &state->boundDescSet1, &state->boundDescSet2};
    for (uint32_t stage = 0; stage < kPipelineStages; stage++) {
        VkDescriptorSet set = stage == 0 ? set0
            : StageActive(state, stage) ? StageDescriptorSet(state, stage, state->textures[stage]) : nullptr;
        if (set == nullptr) set = *bound[stage] ? *bound[stage] : set0;
        if (set == *bound[stage]) continue;
        vkCmdBindDescriptorSets(state->commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, state->pipelineLayout,
                                stage, 1, &set, 0, nullptr);
        *bound[stage] = set;
    }
}

// Marks the rows a draw can touch (its vertices' screen rows plus a margin for
// point/line quads); a vertex at or behind the eye can reach any row.
static void NoteDrawnRows(D3DDeviceState* state, const std::vector<UnpackedVertex>& verts, bool transformed) {
    const VkViewport vp = DrawViewport(state, transformed);
    const float H = (float)state->height;
    float minY = H, maxY = 0.0f;
    for (const UnpackedVertex& v : verts) {
        if (!(v.w > 0.0f) || !std::isfinite(v.w) || !std::isfinite(v.y)) { minY = 0.0f; maxY = H; break; }
        const float sy = vp.y + (v.y / v.w + 1.0f) * 0.5f * vp.height;
        minY = std::min(minY, sy);
        maxY = std::max(maxY, sy);
    }
    if (maxY < minY) return;
    const uint32_t b = (uint32_t)std::clamp(minY - 2.0f, 0.0f, H);
    const uint32_t e = (uint32_t)std::clamp(maxY + 3.0f, 0.0f, H);
    NoteSceneWork(state, b, e);
}

// D3DDP_DONOTUPDATEEXTENTS
constexpr uint32_t kD3DDPDoNotUpdateExtents = 0x8;

// Grows the clip status extents by a draw's vertices, in render-target pixels
// clipped to the viewport, as the HAL reports them through GetClipStatus.
static void UpdateClipExtents(D3DDeviceState* state, const std::vector<UnpackedVertex>& verts, uint32_t drawFlags, bool transformed) {
    const VkViewport vp = DrawViewport(state, transformed);
    if (!state->clipStatusUsed || (drawFlags & kD3DDPDoNotUpdateExtents)) return;
    const float vx1 = (float)std::min(state->viewport.dwX, state->width);
    const float vy1 = (float)std::min(state->viewport.dwY, state->height);
    const float vx2 = (float)std::min<uint64_t>((uint64_t)state->viewport.dwX + state->viewport.dwWidth, state->width);
    const float vy2 = (float)std::min<uint64_t>((uint64_t)state->viewport.dwY + state->viewport.dwHeight, state->height);
    float minx = vx2, maxx = vx1, miny = vy2, maxy = vy1, minz = 1.0f, maxz = 0.0f;
    bool any = false;
    for (const UnpackedVertex& v : verts) {
        if (!(v.w > 0.0f) || !std::isfinite(v.w)) continue; // behind the eye: clipped away
        const float sx = std::clamp(vp.x + (v.x / v.w + 1.0f) * 0.5f * vp.width, vx1, vx2);
        const float sy = std::clamp(vp.y + (v.y / v.w + 1.0f) * 0.5f * vp.height, vy1, vy2);
        const float sz = vp.minDepth + std::clamp(v.z / v.w, 0.0f, 1.0f) * (vp.maxDepth - vp.minDepth);
        if (!std::isfinite(sx) || !std::isfinite(sy)) continue;
        minx = std::min(minx, sx); maxx = std::max(maxx, sx);
        miny = std::min(miny, sy); maxy = std::max(maxy, sy);
        if (std::isfinite(sz)) { minz = std::min(minz, sz); maxz = std::max(maxz, sz); }
        any = true;
    }
    if (!any) return;
    D3DDeviceState::ClipStatus& cs = state->clipStatus;
    constexpr uint32_t kExtents = 0x2 | 0x4; // D3DCLIPSTATUS_EXTENTS2 | EXTENTS3
    if (!(cs.flags & kExtents)) {
        cs.minx = minx; cs.maxx = maxx; cs.miny = miny; cs.maxy = maxy; cs.minz = minz; cs.maxz = maxz;
        cs.flags |= kExtents;
        return;
    }
    cs.minx = std::min(cs.minx, minx); cs.maxx = std::max(cs.maxx, maxx);
    cs.miny = std::min(cs.miny, miny); cs.maxy = std::max(cs.maxy, maxy);
    cs.minz = std::min(cs.minz, minz); cs.maxz = std::max(cs.maxz, maxz);
}

// DrawPrimitive once the vertices are in host-addressable memory: guest memory
// for a trapped call, or the copy in a replayed ring record.
// A draw issued outside BeginScene/EndScene. Native Direct3D accepts it from
// Eschalon: its BlitzMax driver calls BeginScene once at start-up, then ends the
// scene in every Flip and never begins another, so enforcing the scene rule left
// every frame after the first black. Only devices whose game has called BeginScene
// are given this; the scene ends at the game's next EndScene.
// Windows takes such a draw on any device, even one that never began a scene
// (ddraw2/4/7 test_draw_primitive draws before any BeginScene).
static bool BeginImplicitScene(D3DDeviceState* state, uint32_t deviceAddr) {
    if (state->inScene) return true;
    if (D3DInternal::BeginScene(deviceAddr) != 0) return false;
    state->implicitScene = true;
    return true;
}


// FL_D3D_DIAG=1: saved log lines per distinct draw setup, plus draws whose geometry
// crosses the eye plane or spans far beyond the screen (rate-limited), to pin down
// stretched/doubled geometry without per-draw logging.
static void DiagDraw(D3DDeviceState* state, uint32_t fvf, uint32_t prim, uint32_t vcount, uint32_t icount,
                     const std::vector<UnpackedVertex>& v, const uint8_t* src, uint32_t stride) {
    static const bool on = [] { const char* e = std::getenv("FL_D3D_DIAG"); return e && e[0] && e[0] != '0'; }();
    if (!on || !g_loggingEnabled) return;
    auto log = [](const char* format, auto... args) {
        char line[2048];
        std::snprintf(line, sizeof(line), format, args...);
        LOG_INFO_ALWAYS << line;
    };
    const uint32_t* rs = state->renderstate;
    auto stageStr = [&](int s) {
        const uint32_t* t = state->textureStageState[s];
        char b[160];
        std::snprintf(b, sizeof b, "s%d[op=%u a=%x,%x aop=%u tci=%x ttff=%x tex=%x]", s, t[D3DTSS_COLOROP],
                      t[D3DTSS_COLORARG1], t[D3DTSS_COLORARG2], t[D3DTSS_ALPHAOP], t[D3DTSS_TEXCOORDINDEX],
                      t[D3DTSS_TEXTURETRANSFORMFLAGS], state->textures[s]);
        return std::string(b);
    };
    // Stage-0 texture format: alpha mask and source colour key decide what blending sees.
    char texFmt[96] = "none";
    if (DDraw::InternalSurface* t0 = state->textures[0] ? DDraw::DDrawSurfaceInternal::GetSurface(state->textures[0]) : nullptr)
        std::snprintf(texFmt, sizeof texFmt, "%ux%u bpp=%u a=%x ck=%d", t0->width, t0->height, t0->bpp, t0->aBitMask,
                      t0->hasCKSrcBlt ? 1 : 0);
    std::string key = std::to_string(fvf) + "/" + std::to_string(prim) + "/" + std::to_string(rs[151]) + "/" +
                      std::to_string(rs[D3DRENDERSTATE_ALPHABLENDENABLE]) + "/" + std::to_string(rs[D3DRENDERSTATE_ZENABLE]) +
                      "/" + std::to_string(rs[D3DRENDERSTATE_SRCBLEND]) + "," + std::to_string(rs[D3DRENDERSTATE_DESTBLEND]) +
                      "/" + std::to_string(rs[D3DRENDERSTATE_ALPHATESTENABLE]) + "," + std::to_string(rs[D3DRENDERSTATE_COLORKEYENABLE]) +
                      "/" + std::to_string(state->textureStageState[0][D3DTSS_ALPHAARG1]) + "," +
                      std::to_string(state->textureStageState[0][D3DTSS_ALPHAARG2]) + "/" + texFmt;
    for (int s = 0; s < 3; s++) {
        const uint32_t* t = state->textureStageState[s];
        key += "/" + std::to_string(t[D3DTSS_COLOROP]) + ":" + std::to_string(t[D3DTSS_TEXCOORDINDEX]) + ":" +
               std::to_string(t[D3DTSS_TEXTURETRANSFORMFLAGS]);
    }
    static std::set<std::string> seen;
    if (seen.insert(key).second)
        log("[D3DDiag] setup fvf=0x%x prim=%u vblend=%u blend=%u(%u,%u) atest=%u(%u,%u) ckey=%u aarg=%x,%x tex0=[%s] "
            "z=%u/%u/%u cull=%u light=%u spec=%u %s %s %s\n",
                fvf, prim, rs[151], rs[D3DRENDERSTATE_ALPHABLENDENABLE], rs[D3DRENDERSTATE_SRCBLEND],
                rs[D3DRENDERSTATE_DESTBLEND], rs[D3DRENDERSTATE_ALPHATESTENABLE], rs[D3DRENDERSTATE_ALPHAFUNC],
                rs[D3DRENDERSTATE_ALPHAREF], rs[D3DRENDERSTATE_COLORKEYENABLE],
                state->textureStageState[0][D3DTSS_ALPHAARG1], state->textureStageState[0][D3DTSS_ALPHAARG2], texFmt,
                rs[D3DRENDERSTATE_ZENABLE], rs[D3DRENDERSTATE_ZWRITEENABLE],
                rs[D3DRENDERSTATE_ZFUNC], rs[D3DRENDERSTATE_CULLMODE], rs[D3DRENDERSTATE_LIGHTING],
                rs[D3DRENDERSTATE_SPECULARENABLE], stageStr(0).c_str(), stageStr(1).c_str(), stageStr(2).c_str());

    // Blended draws: UV and screen extents, twice per stage-0 texture.
    if (rs[D3DRENDERSTATE_ALPHABLENDENABLE] && !v.empty()) {
        static std::map<uint32_t, int> perTex;
        if (perTex[state->textures[0]]++ < 2) {
            float u0 = 1e30f, u1 = -1e30f, v0 = 1e30f, v1 = -1e30f, x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
            for (const auto& p : v) {
                u0 = std::min(u0, p.u); u1 = std::max(u1, p.u); v0 = std::min(v0, p.v); v1 = std::max(v1, p.v);
                x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y);
            }
            log("[D3DDiag] blended tex=%x [%s] blend=(%u,%u) verts=%zu uv=(%.4f..%.4f, %.4f..%.4f) xy=(%.1f..%.1f, %.1f..%.1f) "
                "w=%.4f color0=%08x addr=%u/%u mip=%u min=%u mag=%u\n",
                state->textures[0], texFmt, rs[D3DRENDERSTATE_SRCBLEND], rs[D3DRENDERSTATE_DESTBLEND], v.size(),
                u0, u1, v0, v1, x0, x1, y0, y1, v[0].w, v[0].color,
                state->textureStageState[0][D3DTSS_ADDRESSU], state->textureStageState[0][D3DTSS_ADDRESSV],
                state->textureStageState[0][D3DTSS_MIPFILTER], state->textureStageState[0][D3DTSS_MINFILTER],
                state->textureStageState[0][D3DTSS_MAGFILTER]);
        }
    }

    int behind = 0, ahead = 0;
    float minX = 1e30f, maxX = -1e30f, minY = 1e30f, maxY = -1e30f;
    size_t firstBehind = SIZE_MAX;
    for (size_t i = 0; i < v.size(); i++) {
        if (!(v[i].w > 1e-4f)) { behind++; if (firstBehind == SIZE_MAX) firstBehind = i; continue; }
        ahead++;
        minX = std::min(minX, v[i].x / v[i].w); maxX = std::max(maxX, v[i].x / v[i].w);
        minY = std::min(minY, v[i].y / v[i].w); maxY = std::max(maxY, v[i].y / v[i].w);
    }
    const bool straddles = behind > 0 && ahead > 0;
    const bool huge = ahead > 0 && (maxX - minX > 8.0f || maxY - minY > 8.0f);
    // Renew the budget throughout the run: an early burst must not consume all
    // samples before the camera reaches the tunnel or water.
    static uint32_t windowStart = 0;
    static unsigned samples = 0;
    const uint32_t now = SDL_GetTicks();
    if (now - windowStart >= 1000) { windowStart = now; samples = 0; }
    if (!(straddles || huge) || samples >= 4) return;
    ++samples;
    const D3DMATRIX& w = state->transforms[D3DTRANSFORMSTATE_WORLD];
    log("[D3DDiag] odd fvf=0x%x prim=%u verts=%u idx=%u out=%zu behind=%d ndc=(%.1f..%.1f, %.1f..%.1f) "
                    "worldT=(%.1f,%.1f,%.1f) %s %s\n",
            fvf, prim, vcount, icount, v.size(), behind, minX, maxX, minY, maxY, w.m[3][0], w.m[3][1], w.m[3][2],
            stageStr(0).c_str(), stageStr(1).c_str());
    const D3DMATRIX& view = state->transforms[D3DTRANSFORMSTATE_VIEW];
    const D3DMATRIX& proj = state->transforms[D3DTRANSFORMSTATE_PROJECTION];
    for (int row = 0; row < 4; ++row)
        log("[D3DDiag] matrix row=%d world=(%.9g,%.9g,%.9g,%.9g) view=(%.9g,%.9g,%.9g,%.9g) proj=(%.9g,%.9g,%.9g,%.9g)\n",
            row, w.m[row][0], w.m[row][1], w.m[row][2], w.m[row][3],
            view.m[row][0], view.m[row][1], view.m[row][2], view.m[row][3],
            proj.m[row][0], proj.m[row][1], proj.m[row][2], proj.m[row][3]);
    const size_t k = firstBehind != SIZE_MAX ? firstBehind : 0;
    if (k < v.size())
        log("[D3DDiag]   v%zu clip=(%.2f,%.2f,%.2f,%.3f) uv=(%.3f,%.3f) uv1=(%.3f,%.3f) q=(%.3f,%.3f,%.3f) stride=%u sourceVertex0=(%.2f,%.2f,%.2f)\n",
                k, v[k].x, v[k].y, v[k].z, v[k].w, v[k].u, v[k].v, v[k].u1, v[k].v1, v[k].q[0], v[k].q[1], v[k].q[2], stride,
                src ? ((const float*)src)[0] : 0.0f, src ? ((const float*)src)[1] : 0.0f, src ? ((const float*)src)[2] : 0.0f);
}

// --- Vertex-shader T&L (d3d7_tnl.vert) ---
// Untransformed triangles are drawn from the game's own vertex bytes: the CPU
// copies the vertices and indices and writes one constant block, and the GPU
// does transform, lighting, fog and texture coordinates. UnpackVertices remains
// the path for everything the shader does not cover (see UseGpuTnl).

// std140 layout of the shader's Tnl block; D3D matrices are copied row-major.
struct TnlLight {
    float diffuseType[4], ambientRange[4], specularFalloff[4], posAtt0[4], dirAtt1[4], att2Cos[4];
};
struct TnlConstants {
    D3DMATRIX wvp, world, worldView, texMat[3];
    float baseAlpha[4], eyePower[4], viewDir[4], fogParams[4];
    uint32_t flags[4];
    uint32_t texSetup[3][4];
    TnlLight lights[8];
};
static_assert(sizeof(D3DMATRIX) == 64, "D3DMATRIX must be 16 floats");
static_assert(sizeof(TnlConstants) == kTnlAlign * 5, "TnlConstants must match d3d7_tnl.vert and the descriptor range");

enum : uint32_t {
    kTnlNormal = 1, kTnlDiffuse = 2, kTnlSpecular = 4, kTnlLighting = 8,
    kTnlSpecLight = 16, kTnlLocalViewer = 32, kTnlFog = 64, kTnlFogSpecular = 128,
    kTnlFogRange = 256, kTnlFogTable = 512, kTnlWFog = 1024, kTnlTexLocalViewer = 2048,
    kTnlCamera = 4096, kTnlEmissiveVC = 8192,
};

// Draws the shader handles exactly: D3DFVF_XYZ positions (no RHW, no blend
// weights), triangles, a D3D7 viewport, and no clip-status extents to report
// (those need the transformed positions on the CPU). FL_D3D_GPUTNL=0 forces
// the CPU path for every draw.
static bool UseGpuTnl(const D3DDeviceState* state, uint32_t fvf, uint32_t primitiveType) {
    static const bool enabled = [] {
        const char* v = std::getenv("FL_D3D_GPUTNL");
        return !(v && v[0] == '0');
    }();
    return enabled && state->tnlSet != nullptr && (fvf & 0x00E) == 0x002 &&
           primitiveType >= 4 && primitiveType <= 6 &&
           state->legacyViewport.kind == 0 && !state->clipStatusUsed;
}

static VkFormat TnlFloatFormat(uint32_t comps) {
    switch (comps) {
    case 1: return VK_FORMAT_R32_SFLOAT;
    case 3: return VK_FORMAT_R32G32B32_SFLOAT;
    case 4: return VK_FORMAT_R32G32B32A32_SFLOAT;
    default: return VK_FORMAT_R32G32_SFLOAT;
    }
}

// The matrices, vertex-format flags and lighting of a TnlConstants block, shared by
// the draw path and ProcessVertices. Returns 1 when lit on the GPU, 0 without
// lighting, -1 when the lighting needs the CPU (vertex-colour material sources).
static int FillTnlTransformAndLighting(const D3DDeviceState* state, uint32_t fvf, TnlConstants& c,
                                       float* specAlpha = nullptr) {
    const bool hasNormal = (fvf & 0x010) != 0;
    const bool hasDiffuse = (fvf & 0x040) != 0;
    const bool hasSpecular = (fvf & 0x080) != 0;
    c.world = state->transforms[D3DTRANSFORMSTATE_WORLD];
    c.worldView = MatMul(c.world, state->transforms[D3DTRANSFORMSTATE_VIEW]);
    c.wvp = MatMul(c.worldView, state->transforms[D3DTRANSFORMSTATE_PROJECTION]);
    const VkViewport snapVp = DrawViewport(state, false);
    c.fogParams[3] = snapVp.width;
    c.viewDir[3] = snapVp.height;
    uint32_t& flags = c.flags[0];
    if (hasNormal) flags |= kTnlNormal;
    if (hasDiffuse) flags |= kTnlDiffuse;
    if (hasSpecular) flags |= kTnlSpecular;

    VertexLighting lighting;
    int lit = 0;
    if (BuildVertexLighting(state, fvf, lighting)) {
        lit = 1;
        if (specAlpha) *specAlpha = lighting.specAlpha;
        if (!lighting.gpuOk) return -1; // vertex-colour material sources beyond emissive: CPU
        flags |= kTnlLighting;
        if (lighting.srcEmissive == 1) flags |= kTnlEmissiveVC;
        if (lighting.specular) flags |= kTnlSpecLight;
        if (lighting.localViewer) flags |= kTnlLocalViewer;
        for (int i = 0; i < 3; i++) {
            c.baseAlpha[i] = lighting.base[i];
            c.eyePower[i] = lighting.eye[i];
            c.viewDir[i] = lighting.viewDir[i];
        }
        c.baseAlpha[3] = lighting.alpha;
        c.eyePower[3] = lighting.power;
        c.flags[1] = lighting.count;
        for (uint32_t i = 0; i < lighting.count; i++) {
            const VertexLighting::Light& l = lighting.lights[i];
            TnlLight& o = c.lights[i];
            for (int k = 0; k < 3; k++) {
                o.diffuseType[k] = l.diffuse[k];
                o.ambientRange[k] = l.ambient[k];
                o.specularFalloff[k] = l.specular[k];
                o.posAtt0[k] = l.pos[k];
                o.dirAtt1[k] = l.dir[k];
            }
            o.diffuseType[3] = (float)l.type;
            o.ambientRange[3] = l.range;
            o.specularFalloff[3] = l.falloff;
            o.posAtt0[3] = l.att0;
            o.dirAtt1[3] = l.att1;
            o.att2Cos[0] = l.att2;
            o.att2Cos[1] = l.cosHalfTheta;
            o.att2Cos[2] = l.cosHalfPhi;
            o.att2Cos[3] = l.legacyAtt ? 1.0f : 0.0f;
        }
    }
    return lit;
}

// Returns false (nothing drawn) when the CPU path must draw this instead.
static bool DrawPrimitiveTnl(D3DDeviceState* state, uint32_t primitiveType, uint32_t fvf,
                             const uint8_t* vertexData, uint32_t vertexCount,
                             const uint16_t* indexData, uint32_t indexCount) {
    const uint32_t stride = GetVertexSize(fvf);
    if (!stride || !vertexCount || (stride & 3)) return false;
    if (indexData && !indexCount) return false;
    // Pipelines are triangle lists: strips and fans draw through generated indices.
    if (!indexData && primitiveType != 4 && vertexCount > 0x10000) return false;
    const bool hasNormal = (fvf & 0x010) != 0;
    const bool hasDiffuse = (fvf & 0x040) != 0;
    const bool hasSpecular = (fvf & 0x080) != 0;
    const uint32_t texCount = (fvf >> 8) & 0xF;

    // Vertex layout, as UnpackVertices reads it.
    D3DPipelineVariant layout;
    layout.tnlStride = stride;
    uint32_t diffuseOff = 12 + (hasNormal ? 12 : 0) + ((fvf & 0x020) ? 4 : 0);
    const uint32_t specularOff = diffuseOff + (hasDiffuse ? 4 : 0);
    const uint32_t texBase = specularOff + (hasSpecular ? 4 : 0);
    layout.tnlOffset[0] = 0;                        layout.tnlFormat[0] = VK_FORMAT_R32G32B32_SFLOAT;
    layout.tnlOffset[1] = hasNormal ? 12 : 0;       layout.tnlFormat[1] = VK_FORMAT_R32G32B32_SFLOAT;
    layout.tnlOffset[2] = hasDiffuse ? diffuseOff : 0;   layout.tnlFormat[2] = VK_FORMAT_R8G8B8A8_UNORM;
    layout.tnlOffset[3] = hasSpecular ? specularOff : 0; layout.tnlFormat[3] = VK_FORMAT_R8G8B8A8_UNORM;

    TnlConstants c{};
    if (FillTnlTransformAndLighting(state, fvf, c) < 0) return false; // vertex-colour material sources: CPU
    uint32_t& flags = c.flags[0];

    VertexFog fog;
    if (BuildVertexFog(state, fvf, fog)) {
        flags |= kTnlFog;
        if (fog.source == VertexFog::Specular) flags |= kTnlFogSpecular;
        if (fog.range) flags |= kTnlFogRange;
        if (fog.table) flags |= kTnlFogTable;
        if (fog.wFog) flags |= kTnlWFog;
        c.flags[2] = fog.mode;
        c.fogParams[0] = fog.start;
        c.fogParams[1] = fog.end;
        c.fogParams[2] = fog.density;
    }

    static const uint32_t kSetComps[4] = {2, 3, 4, 1};
    const TexCoordSetup tcs = BuildTexCoordSetup(state);
    if (tcs.camera) {
        flags |= kTnlCamera;
        if (tcs.localViewer) flags |= kTnlTexLocalViewer;
    }
    for (uint32_t s = 0; s < 3; s++) {
        const TexCoordSetup::Stage& st = tcs.stage[s];
        const uint32_t set = st.set < texCount ? st.set : 0;
        const uint32_t comps = texCount ? kSetComps[(fvf >> (16 + set * 2)) & 3] : 0;
        layout.tnlOffset[4 + s] = comps ? texBase + TexCoordSetOffset(fvf, set) : 0;
        layout.tnlFormat[4 + s] = TnlFloatFormat(comps);
        c.texSetup[s][0] = comps;
        c.texSetup[s][1] = st.gen;
        c.texSetup[s][2] = st.count;
        c.texSetup[s][3] = st.cube ? 2u : st.projected ? 1u : 0u;
        if (st.count) c.texMat[s] = st.m;
    }

    // Constants: reuse the last slot while nothing changed.
    uint32_t constOffset;
    if (state->tnlLastOffset >= 0 && state->tnlLast.size() == sizeof(c) &&
        std::memcmp(state->tnlLast.data(), &c, sizeof(c)) == 0) {
        constOffset = (uint32_t)state->tnlLastOffset;
    } else {
        const VkDeviceSize off = (state->tnlOffset + kTnlAlign - 1) / kTnlAlign * kTnlAlign;
        if (off + sizeof(c) > kTnlRingBytes) {
            static bool warned = false;
            if (!warned) {
                warned = true;
                std::cerr << "[D3DInternal] T&L constant ring full; remaining draws of the scene use the CPU path" << std::endl;
            }
            return false;
        }
        std::memcpy(state->tnlMapped + off, &c, sizeof(c));
        state->tnlLast.assign((const uint8_t*)&c, (const uint8_t*)&c + sizeof(c));
        state->tnlLastOffset = (int64_t)off;
        state->tnlOffset = off + sizeof(c);
        constOffset = (uint32_t)off;
    }

    // Vertices (only the referenced range for indexed draws) and triangle-list indices.
    uint32_t lo = 0, hi = vertexCount - 1;
    if (indexData) {
        lo = 0xFFFF; hi = 0;
        for (uint32_t i = 0; i < indexCount; i++) {
            lo = std::min<uint32_t>(lo, indexData[i]);
            hi = std::max<uint32_t>(hi, indexData[i]);
        }
    }
    const uint32_t count = indexData ? indexCount : vertexCount;
    const uint16_t* listIndices = indexData;
    uint32_t listCount = indexData ? indexCount : 0;
    if (primitiveType != 4) {
        static thread_local std::vector<uint16_t> generated;
        generated.clear();
        auto at = [&](uint32_t i) -> uint16_t { return indexData ? indexData[i] : (uint16_t)i; };
        if (count >= 3) {
            generated.reserve((count - 2) * 3);
            for (uint32_t i = 2; i < count; i++) {
                if (primitiveType == 6) { // D3DPT_TRIANGLEFAN
                    generated.push_back(at(0));
                    generated.push_back(at(i - 1));
                } else if (i % 2 == 0) { // D3DPT_TRIANGLESTRIP, even triangle
                    generated.push_back(at(i - 2));
                    generated.push_back(at(i - 1));
                } else {
                    generated.push_back(at(i - 1));
                    generated.push_back(at(i - 2));
                }
                generated.push_back(at(i));
            }
        }
        if (generated.empty()) return true; // nothing to draw
        listIndices = generated.data();
        listCount = (uint32_t)generated.size();
    }

    VkBuffer vertexBuf = nullptr, indexBuf = nullptr;
    VkDeviceSize vertexOff = 0, indexOff = 0;
    if (!AppendToStream(state, vertexData + (size_t)lo * stride, (VkDeviceSize)(hi - lo + 1) * stride, 4,
                        vertexBuf, vertexOff))
        return false;
    if (listIndices && !AppendToStream(state, listIndices, (VkDeviceSize)listCount * 2, 2, indexBuf, indexOff))
        return false;

    ResumeSuspendedScene(state);
    SyncDepthMidScene(state);
    state->drawPointsOrLines = false;
    if (!BindPipelineForRenderState(state, &layout)) return false;
    // Positions are transformed on the GPU, so the draw may cover the whole viewport.
    const uint32_t vy = std::min(state->viewport.dwY, state->height);
    NoteSceneWork(state, vy, (uint32_t)std::min<uint64_t>((uint64_t)vy + state->viewport.dwHeight, state->height));
    state->drawPretransformed = IsScreenSpaceDraw(state, fvf);
    BindTextureDescriptorSet(state);
    ApplyViewportScissor(state, false);

    if (state->tnlBoundOffset != constOffset) {
        vkCmdBindDescriptorSets(state->commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, state->pipelineLayout,
                                3, 1, &state->tnlSet, 1, &constOffset);
        state->tnlBoundOffset = constOffset;
    }
    vkCmdBindVertexBuffers(state->commandBuffer, 0, 1, &vertexBuf, &vertexOff);
    if (listIndices) {
        vkCmdBindIndexBuffer(state->commandBuffer, indexBuf, indexOff, VK_INDEX_TYPE_UINT16);
        vkCmdDrawIndexed(state->commandBuffer, listCount, 1, 0, -(int32_t)lo, 0);
    } else {
        vkCmdDraw(state->commandBuffer, vertexCount, 1, 0, 0);
    }
    g_perf.gpuTnlDraws++;
    return true;
}

// --- ProcessVertices on the GPU (d3d7_process.comp) ---------------------------

// Matches the push constants in d3d7_process.comp.
struct ProcessParams {
    float vp[4];     // viewport x, y, width, height
    float depth[2];  // minZ, maxZ
    uint32_t count, stride, normalWord, diffuseWord, light;
    float specAlpha;
};
static_assert(sizeof(ProcessParams) == 48, "ProcessParams must match d3d7_process.comp");

// One compute pipeline and its host-visible buffers, shared by every device
// (there is one VkDevice); guarded by its own mutex.
struct ProcessGpu {
    std::mutex mutex;
    bool tried = false, ok = false;
    VkDescriptorSetLayout setLayout = nullptr;
    VkPipelineLayout layout = nullptr;
    VkPipeline pipeline = nullptr;
    VkDescriptorPool pool = nullptr;
    VkDescriptorSet set = nullptr;
    VkCommandPool cmdPool = nullptr;
    VkCommandBuffer cmd = nullptr;
    VkFence fence = nullptr;
    struct Buf { VkBuffer buffer = nullptr; VkDeviceMemory memory = nullptr; uint8_t* mapped = nullptr; VkDeviceSize size = 0; };
    Buf ubo, src, dst;
};
static ProcessGpu g_processGpu;

static bool ProcessGpuBuffer(ProcessGpu::Buf& b, VkDeviceSize size, VkBufferUsageFlags usage) {
    if (b.size >= size) return true;
    VkDevice device = VulkanBridge::Get().GetDevice();
    if (b.mapped) vkUnmapMemory(device, b.memory);
    if (b.buffer) vkDestroyBuffer(device, b.buffer, nullptr);
    if (b.memory) vkFreeMemory(device, b.memory, nullptr);
    b = {};
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = std::max<VkDeviceSize>(size, 64 * 1024);
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &info, nullptr, &b.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, b.buffer, &req);
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = VulkanBridge::Get().FindMemoryType(req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* mapped = nullptr;
    if (vkAllocateMemory(device, &alloc, nullptr, &b.memory) != VK_SUCCESS ||
        vkBindBufferMemory(device, b.buffer, b.memory, 0) != VK_SUCCESS ||
        vkMapMemory(device, b.memory, 0, info.size, 0, &mapped) != VK_SUCCESS) return false;
    b.mapped = (uint8_t*)mapped;
    b.size = info.size;
    return true;
}

static bool InitProcessGpu(ProcessGpu& g) {
    if (g.tried) return g.ok;
    g.tried = true;
    VkDevice device = VulkanBridge::Get().GetDevice();
    if (!device) return false;
    VkDescriptorSetLayoutBinding bindings[3]{};
    for (uint32_t i = 0; i < 3; i++) {
        bindings[i].binding = i;
        bindings[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dsl{};
    dsl.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dsl.bindingCount = 3;
    dsl.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(device, &dsl, nullptr, &g.setLayout) != VK_SUCCESS) return false;
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(ProcessParams)};
    VkPipelineLayoutCreateInfo pl{};
    pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &g.setLayout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(device, &pl, nullptr, &g.layout) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo sm{};
    sm.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    sm.codeSize = sizeof(kD3D7ProcessCompSpv);
    sm.pCode = kD3D7ProcessCompSpv;
    VkShaderModule module = nullptr;
    if (vkCreateShaderModule(device, &sm, nullptr, &module) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo cp{};
    cp.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cp.stage.module = module;
    cp.stage.pName = "main";
    cp.layout = g.layout;
    const VkResult pr = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cp, nullptr, &g.pipeline);
    vkDestroyShaderModule(device, module, nullptr);
    if (pr != VK_SUCCESS) return false;
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}};
    VkDescriptorPoolCreateInfo dp{};
    dp.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dp.maxSets = 1;
    dp.poolSizeCount = 2;
    dp.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(device, &dp, nullptr, &g.pool) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    ds.descriptorPool = g.pool;
    ds.descriptorSetCount = 1;
    ds.pSetLayouts = &g.setLayout;
    if (vkAllocateDescriptorSets(device, &ds, &g.set) != VK_SUCCESS) return false;
    VkCommandPoolCreateInfo cpool{};
    cpool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpool.queueFamilyIndex = VulkanBridge::Get().GetGraphicsQueueFamilyIndex();
    if (vkCreateCommandPool(device, &cpool, nullptr, &g.cmdPool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cb.commandPool = g.cmdPool;
    cb.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cb.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device, &cb, &g.cmd) != VK_SUCCESS) return false;
    VkFenceCreateInfo fi{};
    fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(device, &fi, nullptr, &g.fence) != VK_SUCCESS) return false;
    if (!ProcessGpuBuffer(g.ubo, sizeof(TnlConstants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) return false;
    g.ok = true;
    return true;
}

// Transforms (and lights) `count` vertices on the GPU; false leaves it to the CPU.
static bool ProcessVerticesOnGpu(const D3DDeviceState* state, const TnlConstants& c, const ProcessParams& params,
                                 const uint8_t* src, std::vector<D3DInternal::ProcessedVertex>& out) {
    static const bool enabled = [] {
        const char* v = std::getenv("FL_D3D_GPUTNL");
        return !(v && v[0] == '0');
    }();
    if (!enabled || !state->tnlSet) return false; // no Vulkan T&L on this device
    ProcessGpu& g = g_processGpu;
    std::lock_guard<std::mutex> lock(g.mutex);
    if (!InitProcessGpu(g)) return false;
    VkDevice device = VulkanBridge::Get().GetDevice();
    const VkDeviceSize srcBytes = (VkDeviceSize)params.count * params.stride * 4;
    const VkDeviceSize dstBytes = (VkDeviceSize)params.count * 24;
    const VkDeviceSize oldSrc = g.src.size, oldDst = g.dst.size;
    if (!ProcessGpuBuffer(g.src, srcBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
        !ProcessGpuBuffer(g.dst, dstBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        g.ok = false; // a half-made buffer: stop using the GPU path
        return false;
    }
    if (oldSrc != g.src.size || oldDst != g.dst.size || !oldSrc) {
        VkDescriptorBufferInfo infos[3] = {{g.ubo.buffer, 0, sizeof(TnlConstants)},
                                           {g.src.buffer, 0, VK_WHOLE_SIZE},
                                           {g.dst.buffer, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet writes[3]{};
        for (uint32_t i = 0; i < 3; i++) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = g.set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &infos[i];
        }
        vkUpdateDescriptorSets(device, 3, writes, 0, nullptr);
    }
    std::memcpy(g.ubo.mapped, &c, sizeof(c));
    std::memcpy(g.src.mapped, src, (size_t)srcBytes);

    if (vkResetCommandBuffer(g.cmd, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(g.cmd, &begin) != VK_SUCCESS) return false;
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.pipeline);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.layout, 0, 1, &g.set, 0, nullptr);
    vkCmdPushConstants(g.cmd, g.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), &params);
    vkCmdDispatch(g.cmd, (params.count + 63) / 64, 1, 1);
    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                         1, &barrier, 0, nullptr, 0, nullptr);
    if (vkEndCommandBuffer(g.cmd) != VK_SUCCESS) return false;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &g.cmd;
    {
        std::lock_guard<std::recursive_mutex> qlock(VulkanQueueMutex());
        if (vkQueueSubmit(VulkanBridge::Get().GetGraphicsQueue(), 1, &submit, g.fence) != VK_SUCCESS) return false;
    }
    const VkResult wr = vkWaitForFences(device, 1, &g.fence, VK_TRUE, UINT64_MAX);
    vkResetFences(device, 1, &g.fence);
    if (wr != VK_SUCCESS) return false;
    out.resize(params.count);
    std::memcpy(out.data(), g.dst.mapped, (size_t)dstBytes);
    return true;
}

bool D3DInternal::ProcessVertices(uint32_t deviceAddr, uint32_t srcFVF, const uint8_t* src, uint32_t srcStride,
                                  uint32_t count, bool light, std::vector<ProcessedVertex>& out, bool& lit) {
    static_assert(sizeof(ProcessedVertex) == 24, "ProcessedVertex must match d3d7_process.comp's output");
    lit = false;
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    // Plain D3DFVF_XYZ positions (no RHW, no blend weights), DWORD-sized fields.
    if (!state || !src || !count || (srcFVF & 0x00E) != 0x002 || !srcStride || (srcStride & 3)) return false;
    const bool hasNormal = (srcFVF & 0x010) != 0;
    const bool hasDiffuse = (srcFVF & 0x040) != 0;
    const bool hasSpecular = (srcFVF & 0x080) != 0;
    const uint32_t normalOff = 12;
    const uint32_t diffuseOff = 12 + (hasNormal ? 12 : 0) + ((srcFVF & 0x020) ? 4 : 0);
    const uint32_t specularOff = diffuseOff + (hasDiffuse ? 4 : 0);

    TnlConstants c{};
    float specAlpha = 1.0f;
    const int gpuLit = FillTnlTransformAndLighting(state, srcFVF, c, &specAlpha);
    lit = light && gpuLit != 0;
    // With material power 0, Windows' ProcessVertices keeps lighting with the last
    // non-zero power it saw (ddraw7 test_specular_lighting; draws use 0). DX6
    // devices light from their D3DLIGHTSTATE_MATERIAL (power as set; power 0 has
    // no highlight there) and report a specular alpha of 0 (ddraw4).
    const bool legacy = state->legacyMaterial != 0;
    float power = c.eyePower[3];
    if (!legacy) {
        power = state->material ? state->material->power : 0.0f;
        if (power != 0.0f) state->processLastPower = power;
        else power = state->processLastPower;
        c.eyePower[3] = power;
    } else {
        specAlpha = 0.0f;
    }

    ProcessParams params{};
    params.vp[0] = (float)state->viewport.dwX;
    params.vp[1] = (float)state->viewport.dwY;
    params.vp[2] = state->viewport.dwWidth ? (float)state->viewport.dwWidth : 640.0f;
    params.vp[3] = state->viewport.dwHeight ? (float)state->viewport.dwHeight : 480.0f;
    params.depth[0] = state->viewport.dvMinZ;
    params.depth[1] = state->viewport.dvMaxZ;
    params.count = count;
    params.stride = srcStride / 4;
    params.normalWord = normalOff / 4;
    params.diffuseWord = diffuseOff / 4;
    params.light = (lit && gpuLit > 0) ? 1u : 0u;
    params.specAlpha = specAlpha;

    const bool onGpu = ProcessVerticesOnGpu(state, c, params, src, out);
    const bool cpuLight = lit && (!onGpu || gpuLit < 0);
    if (onGpu && !cpuLight) return true;

    // CPU: the same transform as d3d7_process.comp, and LightVertex for the colours.
    VertexLighting lighting;
    if (cpuLight && !BuildVertexLighting(state, srcFVF, lighting)) { lit = false; }
    if (!legacy) lighting.power = power;
    out.resize(count);
    const auto& m = c.wvp.m;
    auto rgbaToD3D = [](uint32_t v) { return (v & 0xFF00FF00u) | ((v >> 16) & 0xFFu) | ((v & 0xFFu) << 16); };
    const uint32_t specA = (uint32_t)(std::clamp(specAlpha, 0.0f, 1.0f) * 255.0f + 0.5f) << 24;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* v = src + (size_t)i * srcStride;
        const float* p = (const float*)v;
        ProcessedVertex& o = out[i];
        if (!onGpu) {
            float clip[4];
            for (int k = 0; k < 4; k++) clip[k] = p[0] * m[0][k] + p[1] * m[1][k] + p[2] * m[2][k] + m[3][k];
            const float rhw = clip[3] != 0.0f ? 1.0f / clip[3] : 1.0f;
            o.x = params.vp[0] + params.vp[2] * (clip[0] * rhw + 1.0f) * 0.5f;
            o.y = params.vp[1] + params.vp[3] * (1.0f - clip[1] * rhw) * 0.5f;
            o.z = params.depth[0] + (params.depth[1] - params.depth[0]) * clip[2] * rhw;
            o.rhw = rhw;
        }
        if (lit) {
            static const float kNoNormal[3] = {0.0f, 0.0f, 0.0f};
            uint32_t spec = 0;
            const uint32_t col = LightVertex(lighting, p, hasNormal ? (const float*)(v + normalOff) : kNoNormal, &spec,
                                             hasDiffuse ? (const uint32_t*)(v + diffuseOff) : nullptr,
                                             hasSpecular ? (const uint32_t*)(v + specularOff) : nullptr);
            o.diffuse = rgbaToD3D(col);
            o.specular = (rgbaToD3D(spec) & 0x00FFFFFFu) | specA;
        }
    }
    return true;
}

static int DrawPrimitiveHost(D3DDeviceState* state, uint32_t primitiveType, uint32_t fvf,
                             const uint8_t* vertexData, uint32_t vertexCount, uint32_t drawFlags = 0) {
    PerfScope perfScope{g_perf.drawMs}; g_perf.draws++; g_perf.verts += vertexCount; // FL_PERF
    if (UseGpuTnl(state, fvf, primitiveType) &&
        DrawPrimitiveTnl(state, primitiveType, fvf, vertexData, vertexCount, nullptr, 0))
        return 0;
    uint32_t srcStride = GetVertexSize(fvf);

    D3DMATRIX wvp;
    bool hasXYRWH = (fvf & 0x004) != 0;
    if (!hasXYRWH) {
        const D3DMATRIX& world = state->transforms[D3DTRANSFORMSTATE_WORLD];
        const D3DMATRIX& view = state->transforms[D3DTRANSFORMSTATE_VIEW];
        const D3DMATRIX& proj = state->transforms[D3DTRANSFORMSTATE_PROJECTION];
        
        auto matMul = [](const D3DMATRIX& a, const D3DMATRIX& b) {
            D3DMATRIX out;
            for (int r = 0; r < 4; r++) {
                for (int c = 0; c < 4; c++) {
                    out.m[r][c] = a.m[r][0] * b.m[0][c] +
                                  a.m[r][1] * b.m[1][c] +
                                  a.m[r][2] * b.m[2][c] +
                                  a.m[r][3] * b.m[3][c];
                }
            }
            return out;
        };
        wvp = matMul(matMul(world, view), proj);
    }

    VertexLighting lighting;
    VertexFog fog;
    const std::vector<UnpackedVertex>& unpacked = UnpackVertices(
        Host::GetEngine(), const_cast<uint8_t*>(vertexData), srcStride, fvf,
        nullptr, 0, primitiveType, vertexCount,
        state->width, state->height, wvp,
        BuildTexCoordSetup(state),
        &state->legacyViewport,
        DrawViewport(state, hasXYRWH),
        BuildVertexLighting(state, fvf, lighting) ? &lighting : nullptr,
        BuildVertexFog(state, fvf, fog) ? &fog : nullptr
    );

    if (unpacked.empty()) return 0;
    g_perf.transformedVerts += unpacked.size();
    DiagDraw(state, fvf, primitiveType, vertexCount, 0, unpacked, vertexData, srcStride);
    UpdateClipExtents(state, unpacked, drawFlags, hasXYRWH);
    
    uint32_t dstStride = sizeof(UnpackedVertex);
    uint32_t bufferSize = dstStride * unpacked.size();

    VkBuffer streamBuf = nullptr;
    VkDeviceSize streamOff = 0;
    if (!AppendToVertexStream(state, unpacked.data(), bufferSize, streamBuf, streamOff))
        return DDERR_GENERIC;

    ResumeSuspendedScene(state);
    SyncDepthMidScene(state);
    NoteDrawnRows(state, unpacked, hasXYRWH); // after the resume, which resets the scene's work
    state->drawPointsOrLines = primitiveType <= 3; // D3DPT_POINTLIST..LINESTRIP
    BindPipelineForRenderState(state);
    state->drawPretransformed = IsScreenSpaceDraw(state, fvf, &unpacked);
    BindTextureDescriptorSet(state);
    ApplyViewportScissor(state, hasXYRWH);
    vkCmdBindVertexBuffers(state->commandBuffer, 0, 1, &streamBuf, &streamOff);
    vkCmdDraw(state->commandBuffer, (uint32_t)unpacked.size(), 1, 0, 0);
    return 0;
}

// --- Command ring (see D3DGuestState) ---

static uint32_t s_ringPendingGuest = 0;       // guest dword the stubs set after appending
static uint32_t* s_ringPendingHost = nullptr;

static bool CommandRingsEnabled() {
    static const bool envOn = [] {
        const char* v = std::getenv("FL_D3D_INLINE");
        const char* r = std::getenv("FL_D3D_RING"); // bisecting: stubs on, ring off
        return !(v && v[0] == '0') && !(r && r[0] == '0');
    }();
    return envOn && g_apiTrapHookSupported.load(std::memory_order_relaxed);
}

uint32_t D3DInternal::RingPendingFlagAddr() {
    if (!s_ringPendingGuest && s_engine) {
        s_ringPendingGuest = Host::AllocateGuest(4);
        s_ringPendingHost = s_ringPendingGuest
            ? reinterpret_cast<uint32_t*>(s_engine->GetPointer(s_ringPendingGuest)) : nullptr;
        if (s_ringPendingHost) *s_ringPendingHost = 0;
    }
    return s_ringPendingHost ? s_ringPendingGuest : 0;
}

// First BeginScene of a device in guest memory: give it a ring. (D3DX creates
// dozens of probe devices that never render; they stay ringless.)
static void EnsureCommandRing(D3DDeviceState* state) {
    D3DGuestState* g = state->gs;
    if (!g || g->ringBase || g == &state->localGuestState || !CommandRingsEnabled()) return;
    if (!D3DInternal::RingPendingFlagAddr()) return;
    constexpr uint32_t kRingBytes = 2u << 20; // a heavy Typing of the Dead frame records ~1 MB
    const uint32_t base = Host::AllocateGuest(kRingBytes, true);
    if (!base) return;
    state->PullStateFromGuest(); // from here on gs changes arrive as records
    g->ringWrite = 0;
    g->ringSize = kRingBytes;
    g->ringBase = base;
    AddApiTrapHook(&D3DInternal::FlushAllRings);
    LOG_INFO << "[D3DInternal] Command ring for device 0x" << std::hex << state->guestAddr
             << " at 0x" << base << std::dec << " (" << kRingBytes << " bytes)" << std::endl;
}

// A trapped draw with this FVF worked: let the DrawPrimitive stub record it.
static void NoteRecordableFvf(D3DDeviceState* state, uint32_t fvf) {
    D3DGuestState* g = state->gs;
    const uint32_t stride = GetVertexSize(fvf);
    if (!g || !stride || (stride & 3)) return;
    for (auto& e : g->fvfCache) if (e[0] == fvf) return;
    auto& e = g->fvfCache[state->fvfCacheNext++ & 3];
    e[0] = fvf;
    e[1] = stride;
}

static int DrawIndexedPrimitiveHost(D3DDeviceState* state, uint32_t primitiveType, uint32_t fvf,
        const uint8_t* vertexData, uint32_t vertexCount, const uint16_t* indexData, uint32_t indexCount, uint32_t flags = 0);
static void ApplyLegacyRenderState(D3DDeviceState* dev, uint32_t state, uint32_t value);

static void ReplayRing(D3DDeviceState* state) {
    namespace GL = D3DGuestLayout;
    D3DGuestState* g = state->gs;
    const uint32_t used = g->ringWrite;
    if (!used || state->replaying) return;
    g->ringWrite = 0;
    const uint8_t* base = (g->ringBase && Host::GetEngine())
        ? Host::GetEngine()->GetPointer(g->ringBase) : nullptr;
    if (!base || used > g->ringSize) return;

    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    state->replaying = true;
    uint32_t off = 0;
    bool ok = true;
    while (ok && off + 4 <= used) {
        const uint32_t* r = reinterpret_cast<const uint32_t*>(base + off);
        const uint32_t remain = used - off;
        auto need = [&](uint32_t bytes) { ok = remain >= bytes; return ok; };
        switch (r[0]) {
        case GL::kOpRenderState:
            if (!need(12)) break;
            if (r[1] < D3DRENDERSTATE_MAX) {
                state->renderstate[r[1]] = r[2];
                ApplyLegacyRenderState(state, r[1], r[2]);
            }
            off += 12;
            break;
        case GL::kOpTextureStageState:
            if (!need(16)) break;
            if (r[1] < 8 && r[2] < D3DTSS_MAX) {
                state->textureStageState[r[1]][r[2]] = r[3];
                if (r[2] == D3DTSS_ADDRESS) { // sets both ADDRESSU and ADDRESSV
                    state->textureStageState[r[1]][D3DTSS_ADDRESSU] = r[3];
                    state->textureStageState[r[1]][D3DTSS_ADDRESSV] = r[3];
                }
            }
            off += 16;
            break;
        case GL::kOpTexture:
            if (!need(12)) break;
            if (r[1] < 8) state->textures[r[1]] = r[2];
            off += 12;
            break;
        case GL::kOpLightEnable:
            if (!need(12)) break;
            if (r[1] < 8) state->lightEnable[r[1]] = r[2] ? 1u : 0u;
            off += 12;
            break;
        case GL::kOpMaterial:
            if (!need(4 + sizeof(D3DMATERIAL7))) break;
            std::memcpy(state->material, r + 1, sizeof(D3DMATERIAL7));
            state->replayState.materialSet = 1;
            off += 4 + sizeof(D3DMATERIAL7);
            break;
        case GL::kOpTransform:
            if (!need(8 + sizeof(D3DMATRIX))) break;
            if (r[1] < D3DTRANSFORMSTATE_MAX) std::memcpy(&state->transforms[r[1]], r + 2, sizeof(D3DMATRIX));
            off += 8 + sizeof(D3DMATRIX);
            break;
        case GL::kOpDraw:
            if (!need(20) || r[4] > remain - 20) { ok = false; break; }
            if (state->inScene) DrawPrimitiveHost(state, r[1] & 0xFF, r[2], base + off + 20, r[3], r[1] >> 8);
            off += 20 + r[4];
            break;
        case GL::kOpDrawIndexed: { // primType, fvf, vertexCount, indexCount, vertex bytes, index bytes
            if (!need(28) || r[5] > remain - 28 || r[6] > remain - 28 - r[5]) { ok = false; break; }
            const uint8_t* vtx = base + off + 28;
            if (state->inScene)
                DrawIndexedPrimitiveHost(state, r[1] & 0xFF, r[2], vtx, r[3],
                                         reinterpret_cast<const uint16_t*>(vtx + r[5]), r[4], r[1] >> 8);
            off += 28 + r[5] + r[6];
            break;
        }
        default:
            ok = false;
            break;
        }
    }
    state->replaying = false;
    if (!ok)
        std::cerr << "[D3DInternal] Command ring: bad record at +" << off << " of " << used
                  << " (op " << *reinterpret_cast<const uint32_t*>(base + off) << "), rest dropped" << std::endl;
}

void D3DInternal::FlushAllRings() {
    if (!s_ringPendingHost || !*s_ringPendingHost) return;
    *s_ringPendingHost = 0;
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    for (auto& entry : s_devices) {
        D3DDeviceState* state = entry.second;
        if (state && state->gs && state->gs->ringWrite) ReplayRing(state);
    }
}

int D3DInternal::DrawPrimitive(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf, uint32_t verticesAddr, uint32_t vertexCount, uint32_t flags) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) {
        std::cerr << "[D3DInternal] DrawPrimitive: Invalid device" << std::endl;
        return DDERR_INVALIDOBJECT;
    }
    
    if (!BeginImplicitScene(state, deviceAddr)) {
        std::cerr << "[D3DInternal] DrawPrimitive: Not in scene" << std::endl;
        return DDERR_GENERIC;
    }
    if (!vertexCount) return 0; // nothing to draw, whatever the pointer (ddraw7 test_draw_primitive)
    
    const char* primTypeName[] = {"UNKNOWN", "POINTLIST", "LINELIST", "LINESTRIP", "TRIANGLELIST", "TRIANGLESTRIP", "TRIANGLEFAN"};
    const char* typeName = (primitiveType >= 1 && primitiveType <= 6) ? primTypeName[primitiveType] : "UNKNOWN";
    
    LOG_INFO << "[D3DInternal] DrawPrimitive: type=" << typeName 
              << " fvf=0x" << std::hex << fvf << std::dec
              << " vertexCount=" << vertexCount 
              << " verticesAddr=0x" << std::hex << verticesAddr << std::dec << std::endl;
    
    if (!s_engine) {
        std::cerr << "[D3DInternal] No execution engine" << std::endl;
        return DDERR_INVALIDPARAMS;
    }
    
    uint8_t* vertexData = s_engine->GetPointer(verticesAddr);
    if (!vertexData) {
        std::cerr << "[D3DInternal] Failed to get vertex data pointer" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    const int hr = DrawPrimitiveHost(state, primitiveType, fvf, vertexData, vertexCount, flags);
    if (hr == 0) NoteRecordableFvf(state, fvf);
    return hr;
}

// DrawIndexedPrimitive once vertices and indices are in host-addressable memory:
// guest memory for a trapped call, or the copies in a replayed ring record.
static int DrawIndexedPrimitiveHost(D3DDeviceState* state, uint32_t primitiveType, uint32_t fvf,
        const uint8_t* vertexData, uint32_t vertexCount, const uint16_t* indexData, uint32_t indexCount, uint32_t flags) {
    PerfScope perfScope{g_perf.drawMs}; g_perf.draws++; g_perf.verts += indexCount; // FL_PERF
    if (UseGpuTnl(state, fvf, primitiveType) &&
        DrawPrimitiveTnl(state, primitiveType, fvf, vertexData, vertexCount, indexData, indexCount))
        return 0;
    uint32_t srcStride = GetVertexSize(fvf);

    D3DMATRIX wvp;
    bool hasXYRWH = (fvf & 0x004) != 0;
    if (!hasXYRWH) {
        const D3DMATRIX& world = state->transforms[D3DTRANSFORMSTATE_WORLD];
        const D3DMATRIX& view = state->transforms[D3DTRANSFORMSTATE_VIEW];
        const D3DMATRIX& proj = state->transforms[D3DTRANSFORMSTATE_PROJECTION];
        
        auto matMul = [](const D3DMATRIX& a, const D3DMATRIX& b) {
            D3DMATRIX out;
            for (int r = 0; r < 4; r++) {
                for (int c = 0; c < 4; c++) {
                    out.m[r][c] = a.m[r][0] * b.m[0][c] +
                                  a.m[r][1] * b.m[1][c] +
                                  a.m[r][2] * b.m[2][c] +
                                  a.m[r][3] * b.m[3][c];
                }
            }
            return out;
        };
        wvp = matMul(matMul(world, view), proj);
    }

    const PerfClock::time_point tLight = PerfClock::now();
    VertexLighting lighting;
    VertexFog fog;
    const bool useLighting = BuildVertexLighting(state, fvf, lighting);
    const bool useFog = BuildVertexFog(state, fvf, fog);
    g_perf.lightingMs += MsSince(tLight);

    // Triangles stay indexed; points and lines are expanded to quads (no indices).
    const bool keepIndexed = primitiveType >= 4 && primitiveType <= 6;
    static thread_local std::vector<uint16_t> indices;
    indices.clear();
    const PerfClock::time_point tUnpack = PerfClock::now();
    const std::vector<UnpackedVertex>& unpacked = UnpackVertices(
        Host::GetEngine(), const_cast<uint8_t*>(vertexData), srcStride, fvf,
        const_cast<uint16_t*>(indexData), indexCount, primitiveType, vertexCount,
        state->width, state->height, wvp,
        BuildTexCoordSetup(state),
        &state->legacyViewport,
        DrawViewport(state, hasXYRWH),
        useLighting ? &lighting : nullptr,
        useFog ? &fog : nullptr,
        keepIndexed ? &indices : nullptr
    );
    g_perf.unpackMs += MsSince(tUnpack);

    if (unpacked.empty()) return 0;
    g_perf.transformedVerts += unpacked.size();
    DiagDraw(state, fvf, primitiveType, vertexCount, indexCount, unpacked, vertexData, srcStride);
    UpdateClipExtents(state, unpacked, flags, hasXYRWH);

    const PerfClock::time_point tState = PerfClock::now();
    VkBuffer streamBuf = nullptr, indexBuf = nullptr;
    VkDeviceSize streamOff = 0, indexOff = 0;
    if (!AppendToVertexStream(state, unpacked.data(), sizeof(UnpackedVertex) * unpacked.size(), streamBuf, streamOff))
        return DDERR_GENERIC;
    if (!indices.empty() &&
        !AppendToStream(state, indices.data(), sizeof(uint16_t) * indices.size(), sizeof(uint16_t), indexBuf, indexOff))
        return DDERR_INVALIDPARAMS;

    ResumeSuspendedScene(state);
    SyncDepthMidScene(state);
    NoteDrawnRows(state, unpacked, hasXYRWH); // after the resume, which resets the scene's work
    state->drawPointsOrLines = primitiveType <= 3; // D3DPT_POINTLIST..LINESTRIP
    BindPipelineForRenderState(state);
    state->drawPretransformed = IsScreenSpaceDraw(state, fvf, &unpacked);
    BindTextureDescriptorSet(state);
    ApplyViewportScissor(state, hasXYRWH);
    g_perf.stateMs += MsSince(tState);

    const PerfClock::time_point tCmd = PerfClock::now();
    vkCmdBindVertexBuffers(state->commandBuffer, 0, 1, &streamBuf, &streamOff);
    if (!indices.empty()) {
        vkCmdBindIndexBuffer(state->commandBuffer, indexBuf, indexOff, VK_INDEX_TYPE_UINT16);
        vkCmdDrawIndexed(state->commandBuffer, (uint32_t)indices.size(), 1, 0, 0, 0);
    } else {
        vkCmdDraw(state->commandBuffer, (uint32_t)unpacked.size(), 1, 0, 0);
    }
    g_perf.cmdMs += MsSince(tCmd);
    return 0;
}

int D3DInternal::DrawIndexedPrimitive(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf,
        uint32_t verticesAddr, uint32_t vertexCount, uint32_t indicesAddr, uint32_t indexCount, uint32_t flags) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) return DDERR_INVALIDOBJECT;
    if (!BeginImplicitScene(state, deviceAddr)) return DDERR_GENERIC;
    if (!s_engine || !verticesAddr || !indicesAddr || !vertexCount || !indexCount) return 0;
    const uint8_t* vertexData = s_engine->GetPointer(verticesAddr);
    const uint16_t* indexData = (const uint16_t*)s_engine->GetPointer(indicesAddr);
    if (!vertexData || !indexData) return DDERR_INVALIDPARAMS;
    const int hr = DrawIndexedPrimitiveHost(state, primitiveType, fvf, vertexData, vertexCount, indexData, indexCount, flags);
    if (hr == 0) NoteRecordableFvf(state, fvf);
    return hr;
}

// D3DDRAWPRIMITIVESTRIDEDDATA: position, normal, diffuse, specular and eight
// texture coordinate sets, each a D3DDP_PTRSTRIDE {lpvData, dwStride}. The
// streams are gathered into one vertex in the FVF's own layout and drawn as
// an ordinary DrawPrimitive.
static bool GatherStrided(uint32_t fvf, uint32_t strided, uint32_t count, std::vector<uint8_t>& out) {
    Guest* const s_engine = Host::GetEngine();
    if (!s_engine) return false;
    const uint32_t vsize = GetVertexSize(fvf);
    out.assign((size_t)vsize * count, 0);
    if (!count) return true;
    struct Stream { uint32_t ptr, stride, bytes; };
    std::vector<Stream> streams;
    auto stream = [&](int idx, uint32_t bytes) {
        streams.push_back({s_engine->Read32(strided + idx * 8), s_engine->Read32(strided + idx * 8 + 4), bytes});
    };
    const uint32_t posBytes = (fvf & 0x004) ? 16 : ((fvf & 0x00E) ? 12 : 0);
    if (posBytes) stream(0, posBytes);
    if (fvf & 0x010) stream(1, 12);
    if (fvf & 0x020) streams.push_back({0, 0, 4}); // D3DFVF_RESERVED1: no stream, zero
    if (fvf & 0x040) stream(2, 4);
    if (fvf & 0x080) stream(3, 4);
    const uint32_t texCount = (fvf >> 8) & 0xf;
    for (uint32_t t = 0; t < texCount && t < 8; t++)
        stream(4 + (int)t, TexCoordSetOffset(fvf, t + 1) - TexCoordSetOffset(fvf, t));
    for (uint32_t i = 0; i < count; i++) {
        uint8_t* dst = out.data() + (size_t)i * vsize;
        uint32_t off = 0;
        for (const Stream& st : streams) {
            if (off + st.bytes > vsize) break;
            if (st.ptr) {
                const uint8_t* src = s_engine->GetPointer(st.ptr + i * st.stride);
                if (!src) return false;
                std::memcpy(dst + off, src, st.bytes);
            }
            off += st.bytes;
        }
    }
    return true;
}

int D3DInternal::DrawPrimitiveStrided(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf,
        uint32_t stridedAddr, uint32_t vertexCount, uint32_t flags) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) return DDERR_INVALIDOBJECT;
    if (!s_engine || !stridedAddr) return DDERR_INVALIDPARAMS;
    if (!BeginImplicitScene(state, deviceAddr)) return DDERR_GENERIC;
    if (!vertexCount) return 0;
    std::vector<uint8_t> verts;
    if (!GatherStrided(fvf, stridedAddr, vertexCount, verts)) return DDERR_INVALIDPARAMS;
    const int hr = DrawPrimitiveHost(state, primitiveType, fvf, verts.data(), vertexCount, flags);
    if (hr == 0) NoteRecordableFvf(state, fvf);
    return hr;
}

int D3DInternal::DrawIndexedPrimitiveStrided(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf,
        uint32_t stridedAddr, uint32_t vertexCount, uint32_t indicesAddr, uint32_t indexCount, uint32_t flags) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) return DDERR_INVALIDOBJECT;
    if (!s_engine || !stridedAddr) return DDERR_INVALIDPARAMS;
    if (!BeginImplicitScene(state, deviceAddr)) return DDERR_GENERIC;
    if (!vertexCount || !indicesAddr || !indexCount) return 0;
    const uint16_t* indexData = (const uint16_t*)s_engine->GetPointer(indicesAddr);
    if (!indexData) return DDERR_INVALIDPARAMS;
    std::vector<uint8_t> verts;
    if (!GatherStrided(fvf, stridedAddr, vertexCount, verts)) return DDERR_INVALIDPARAMS;
    const int hr = DrawIndexedPrimitiveHost(state, primitiveType, fvf, verts.data(), vertexCount, indexData, indexCount, flags);
    if (hr == 0) NoteRecordableFvf(state, fvf);
    return hr;
}

int D3DInternal::DrawPrimitiveVB(uint32_t deviceAddr, uint32_t primitiveType, uint32_t vbAddr, uint32_t startVertex, uint32_t vertexCount, uint32_t flags) {
    if (!s_engine || !vbAddr) return DDERR_INVALIDPARAMS;
    // Read VB metadata: buffer at +4, FVF at +16
    uint32_t vertAddr = s_engine->Read32(vbAddr + 4);
    uint32_t vbFvf = s_engine->Read32(vbAddr + 16);
    if (!vertAddr) return DDERR_INVALIDPARAMS;
    uint32_t stride = GetVertexSize(vbFvf);
    uint32_t vertBase = vertAddr + startVertex * stride;
    return DrawPrimitive(deviceAddr, primitiveType, vbFvf, vertBase, vertexCount, flags);
}

int D3DInternal::DrawIndexedPrimitiveVB(uint32_t deviceAddr, uint32_t primitiveType, uint32_t vbAddr, uint32_t startVertex, uint32_t vertexCount, uint32_t indicesAddr, uint32_t indexCount, uint32_t flags) {
    if (!s_engine || !vbAddr || !indicesAddr) return DDERR_INVALIDPARAMS;
    // Read VB metadata: buffer at +4, FVF at +16
    uint32_t vertAddr = s_engine->Read32(vbAddr + 4);
    uint32_t vbFvf = s_engine->Read32(vbAddr + 16);
    if (!vertAddr) return DDERR_INVALIDPARAMS;
    uint32_t stride = GetVertexSize(vbFvf);
    uint32_t vertBase = vertAddr + startVertex * stride;
    return DrawIndexedPrimitive(deviceAddr, primitiveType, vbFvf, vertBase, vertexCount, indicesAddr, indexCount, flags);
}

// --- Render Target + Texture Methods ---

// The colour/depth images and framebuffer must cover the render target: a
// target larger than them (SetRenderTarget to a bigger surface; they start at
// the display mode's size) made copies, clears and viewports run past the
// image, which lost the Vulkan device and with it every later readback (ddraw
// tests test_viewport). Grows them, never shrinks: a smaller target just uses
// the top-left part. The next scene uploads the target from guest memory.
static bool GrowTargetImages(D3DDeviceState* state, uint32_t w, uint32_t h) {
    if (w <= state->imageWidth && h <= state->imageHeight) return true;
    if (state->msaa || state->inScene || !WaitForScene(state)) return false;
    w = std::max(w, state->imageWidth);
    h = std::max(h, state->imageHeight);
    VulkanBridge& vk = VulkanBridge::Get();
    VkDevice dev = vk.GetDevice();
    const VkFormat depthFormat = vk.FindDepthFormat();
    VkImage color = VK_NULL_HANDLE, depth = VK_NULL_HANDLE;
    VkDeviceMemory colorMem = VK_NULL_HANDLE, depthMem = VK_NULL_HANDLE;
    VkImageView colorView = VK_NULL_HANDLE, depthView = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
    vk.CreateImage(w, h, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL,
                   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, color, colorMem);
    if (color) colorView = vk.CreateImageView(color, VK_FORMAT_R8G8B8A8_UNORM);
    if (colorView)
        vk.CreateImage(w, h, depthFormat, VK_IMAGE_TILING_OPTIMAL,
                       VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, depth, depthMem);
    if (depth) depthView = vk.CreateImageView(depth, depthFormat);
    if (depthView) fb = vk.CreateFramebuffer(state->renderPass, colorView, depthView, w, h);
    if (!fb) {
        if (depthView) vkDestroyImageView(dev, depthView, nullptr);
        if (depth) vkDestroyImage(dev, depth, nullptr);
        if (depthMem) vkFreeMemory(dev, depthMem, nullptr);
        if (colorView) vkDestroyImageView(dev, colorView, nullptr);
        if (color) vkDestroyImage(dev, color, nullptr);
        if (colorMem) vkFreeMemory(dev, colorMem, nullptr);
        LOG_INFO << "[D3DInternal] Could not grow render target images to " << w << "x" << h << std::endl;
        return false;
    }
    vkDestroyFramebuffer(dev, state->framebuffer, nullptr);
    vkDestroyImageView(dev, state->depthImageView, nullptr);
    vkDestroyImage(dev, state->depthImage, nullptr);
    vkFreeMemory(dev, state->depthMemory, nullptr);
    vkDestroyImageView(dev, state->offscreenImageView, nullptr);
    vkDestroyImage(dev, state->offscreenImage, nullptr);
    vkFreeMemory(dev, state->offscreenMemory, nullptr);
    state->offscreenImage = color;
    state->offscreenMemory = colorMem;
    state->offscreenImageView = colorView;
    state->depthImage = depth;
    state->depthMemory = depthMem;
    state->depthImageView = depthView;
    state->framebuffer = fb;
    state->imageWidth = w;
    state->imageHeight = h;
    // New images hold nothing: upload the target and clear depth at the next scene.
    state->colorPrimed = false;
    state->depthPrimed = false;
    state->gpuColorDirty = false;
    state->gpuDepthDirty = false;
    state->writebackSurface = 0;
    state->readbackGeneration = 0;
    LOG_INFO << "[D3DInternal] Grew render target images to " << w << "x" << h << std::endl;
    return true;
}

int D3DInternal::SetRenderTarget(uint32_t deviceAddr, uint32_t surfAddr, uint32_t flags, int deviceVersion) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) return DDERR_INVALIDOBJECT;
    // Windows (test_rt_caps): a surface without DDSCAPS_3DDEVICE, or a palettized
    // one without a palette, is refused and the target stays; a Z-buffer is
    // refused with DDERR_INVALIDPIXELFORMAT but still becomes what
    // GetRenderTarget reports (drawing keeps going to the old target).
    bool depthTarget = false;
    if (DDraw::InternalSurface* s = DDraw::DDrawSurfaceInternal::GetSurface(ResolveSurfaceWrapper(surfAddr))) {
        if (!(s->ddsCaps & 0x00002000 /*DDSCAPS_3DDEVICE*/)) return DDERR_INVALIDCAPS;
        const bool paletted = s->bpp == 8 && !s->fourCC && !s->yuvFourCC && !(s->ddsCaps & 0x00020000);
        if (paletted && s->paletteAddr == 0) return DDERR_INVALIDCAPS;
        depthTarget = (s->ddsCaps & 0x00020000 /*DDSCAPS_ZBUFFER*/) != 0;
    }
    const uint32_t oldIface = state->renderTargetIface;
    const bool oldOwned = !state->renderTargetIfaceUnowned;
    state->renderTargetIface = surfAddr;
    // IDirect3DDevice2 takes no reference on a Z-buffer it is given (ddraw2 test_rt_caps).
    state->renderTargetIfaceUnowned = depthTarget && deviceVersion == 2;
    if (surfAddr && !state->renderTargetIfaceUnowned) {
        DDraw::DDrawSurfaceInternal::SurfaceAddRef(surfAddr);
    }
    if (oldIface && oldOwned) {
        DDraw::DDrawSurfaceInternal::SurfaceRelease(oldIface);
    }
    if (depthTarget) return DDERR_INVALIDPIXELFORMAT;
    surfAddr = ResolveSurfaceWrapper(surfAddr);
    if (surfAddr != state->renderTargetAddr) {
        OnRenderTargetAccess(state->renderTargetAddr);
        state->readbackGeneration = 0; // the recorded copy belongs to the old target
    }
    state->renderTargetAddr = surfAddr;
    // Update dimensions from surface
    DDraw::InternalSurface* surf = DDraw::DDrawSurfaceInternal::GetSurface(surfAddr);
    if (surf) {
        GrowTargetImages(state, surf->width, surf->height);
        // Never past the images, even if they couldn't grow.
        state->width = std::min(surf->width, state->imageWidth);
        state->height = std::min(surf->height, state->imageHeight);
    }
    return 0;
}

int D3DInternal::GetRenderTarget(uint32_t deviceAddr, uint32_t surfPtrAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !surfPtrAddr) return DDERR_INVALIDPARAMS;
    const uint32_t iface = state->renderTargetIface ? state->renderTargetIface : state->renderTargetAddr;
    if (iface) DDraw::DDrawSurfaceInternal::SurfaceAddRef(iface);
    s_engine->Write32(surfPtrAddr, iface);
    return iface ? 0 : DDERR_INVALIDOBJECT;
}

int D3DInternal::EnumTextureFormats(uint32_t deviceAddr, uint32_t callbackAddr, uint32_t contextAddr, bool surfaceDesc) {
    if (!s_engine || !callbackAddr) return 0;
    // Report common texture formats via callback.
    // D3D6/7 callbacks receive a DDPIXELFORMAT; D3D1/2 (D3DENUMTEXTUREFORMATSCALLBACK)
    // receive a DDSURFACEDESC with the pixel format embedded at +0x48.
    const uint32_t descSize = 0x6C;
    uint32_t descAddr = 0, pfAddr = 0;
    if (surfaceDesc) {
        descAddr = Host::AllocateGuest(descSize);
        pfAddr = descAddr + 0x48;
    } else {
        pfAddr = Host::AllocateGuest(32);
    }
    auto writePF = [&](uint32_t flags, uint32_t fourCC, uint32_t bpp, uint32_t rMask, uint32_t gMask, uint32_t bMask, uint32_t aMask) {
        s_engine->Write32(pfAddr + 0, 32);    // dwSize
        s_engine->Write32(pfAddr + 4, flags);  // dwFlags
        s_engine->Write32(pfAddr + 8, fourCC); // dwFourCC
        s_engine->Write32(pfAddr + 12, bpp);   // dwRGBBitCount
        s_engine->Write32(pfAddr + 16, rMask); // dwRBitMask
        s_engine->Write32(pfAddr + 20, gMask); // dwGBitMask
        s_engine->Write32(pfAddr + 24, bMask); // dwBBitMask
        s_engine->Write32(pfAddr + 28, aMask); // dwRGBAlphaBitMask
    };

    // DDPF_RGB = 0x40, DDPF_ALPHAPIXELS = 0x01, DDPF_FOURCC = 0x04
    struct TexFmt { uint32_t flags, fourCC, bpp, r, g, b, a; };
    TexFmt fmts[] = {
        {0x40, 0, 16, 0xF800, 0x07E0, 0x001F, 0},          // R5G6B5
        {0x41, 0, 16, 0x7C00, 0x03E0, 0x001F, 0x8000},      // A1R5G5B5
        {0x40, 0, 16, 0x7C00, 0x03E0, 0x001F, 0},           // X1R5G5B5
        {0x41, 0, 16, 0x0F00, 0x00F0, 0x000F, 0xF000},      // A4R4G4B4
        {0x40, 0, 24, 0xFF0000, 0x00FF00, 0x0000FF, 0},     // R8G8B8
        {0x41, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000}, // A8R8G8B8
        {0x40, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0}, // X8R8G8B8
        // DDPF_BUMPDUDV = 0x80000, DDPF_BUMPLUMINANCE = 0x40000: du, dv, luminance masks
        // Omit X8L8V8U8 here: RenderWare 3.x D3D7 classifies any non-FourCC 32bpp 8/8/8/0
        // format without checking DDPF_BUMPDUDV, overwriting X8R8G8B8 with X8L8V8U8.
        {0x80000, 0, 16, 0x00FF, 0xFF00, 0, 0},             // V8U8
        {0xC0000, 0, 16, 0x001F, 0x03E0, 0xFC00, 0},        // L6V5U5
        {0x04, 0x31545844, 0, 0, 0, 0, 0},                  // FOURCC DXT1
        {0x04, 0x32545844, 0, 0, 0, 0, 0},                  // FOURCC DXT2
        {0x04, 0x33545844, 0, 0, 0, 0, 0},                  // FOURCC DXT3
        {0x04, 0x34545844, 0, 0, 0, 0, 0},                  // FOURCC DXT4
        {0x04, 0x35545844, 0, 0, 0, 0, 0},                  // FOURCC DXT5
    };

    for (const auto& f : fmts) {
        if (surfaceDesc) {
            // No FOURCC texture formats before DX6; some games (Sonic R) treat any
            // non-palettized entry as RGB and bit-scan the zero masks forever.
            if (f.flags & (0x04 | 0x80000)) continue; // nor bump formats
            for (uint32_t off = 0; off < descSize; off += 4) s_engine->Write32(descAddr + off, 0);
            s_engine->Write32(descAddr + 0x00, descSize);          // dwSize
            s_engine->Write32(descAddr + 0x04, 0x00001001);        // DDSD_CAPS | DDSD_PIXELFORMAT
            s_engine->Write32(descAddr + 0x68, 0x00001000);        // ddsCaps = DDSCAPS_TEXTURE
        }
        writePF(f.flags, f.fourCC, f.bpp, f.r, f.g, f.b, f.a);
        std::vector<uint32_t> args = { surfaceDesc ? descAddr : pfAddr, contextAddr };
        uint32_t ret = s_engine->InvokeGuest(callbackAddr, args);
        if (ret == 0) break; // DDENUMRET_CANCEL
    }
    return 0;
}

int D3DInternal::SetTexture(uint32_t deviceAddr, uint32_t stage, uint32_t surfAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || stage >= 8) return DDERR_INVALIDPARAMS;
    state->textures[stage] = surfAddr;
    state->MirrorStateToGuest();
    return 0;
}

int D3DInternal::GetTexture(uint32_t deviceAddr, uint32_t stage, uint32_t surfPtrAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || stage >= 8 || !s_engine || !surfPtrAddr) return DDERR_INVALIDPARAMS;
    s_engine->Write32(surfPtrAddr, state->textures[stage]);
    return DD_OK; // an empty stage gives NULL and D3D_OK (Windows, Wine)
}

int D3DInternal::SetTextureStageState(uint32_t deviceAddr, uint32_t stage, uint32_t stateType, uint32_t value) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || stage >= 8 || stateType >= D3DTSS_MAX) return DDERR_INVALIDPARAMS;
    state->textureStageState[stage][stateType] = value;
    if (stateType == D3DTSS_ADDRESS) { // sets both ADDRESSU and ADDRESSV
        state->textureStageState[stage][D3DTSS_ADDRESSU] = value;
        state->textureStageState[stage][D3DTSS_ADDRESSV] = value;
    }
    state->MirrorStateToGuest();
    return 0;
}

int D3DInternal::GetTextureStageState(uint32_t deviceAddr, uint32_t stage, uint32_t stateType, uint32_t valuePtr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || stage >= 8 || stateType >= D3DTSS_MAX) return DDERR_INVALIDPARAMS;
    if (!s_engine || !valuePtr) return DDERR_INVALIDPARAMS;
    s_engine->Write32(valuePtr, state->textureStageState[stage][stateType]);
    return 0;
}

int D3DInternal::GetDirect3D(uint32_t deviceAddr, uint32_t d3dPtrAddr, int d3dVersion) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !d3dPtrAddr) return DDERR_INVALIDPARAMS;
    uint32_t d3dAddr = state->parentD3DAddr;
    if (!d3dAddr) {
        s_engine->Write32(d3dPtrAddr, 0);
        return DDERR_INVALIDOBJECT;
    }
    if (d3dVersion > 0) {
        d3dAddr = DDraw::Direct3DInterfaceFor(d3dAddr, d3dVersion);
    }
    s_engine->Write32(d3dPtrAddr, d3dAddr);
    if (!d3dAddr) return DDERR_INVALIDOBJECT;
    Host::MyDD_AddRef((void*)(uintptr_t)d3dAddr);  // COM: the caller releases it
    return DD_OK;
}

int D3DInternal::SetClipPlane(uint32_t deviceAddr, uint32_t idx, uint32_t planeAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || idx >= 6 || !s_engine || !planeAddr) return DDERR_INVALIDPARAMS;
    float* src = (float*)s_engine->GetPointer(planeAddr);
    if (!src) return DDERR_INVALIDPARAMS;
    for (int i = 0; i < 4; i++) state->clipPlanes[idx][i] = src[i];
    state->gs->gen++;
    return 0;
}

int D3DInternal::GetClipPlane(uint32_t deviceAddr, uint32_t idx, uint32_t planeAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || idx >= 6 || !s_engine || !planeAddr) return DDERR_INVALIDPARAMS;
    float* dst = (float*)s_engine->GetPointer(planeAddr);
    if (!dst) return DDERR_INVALIDPARAMS;
    for (int i = 0; i < 4; i++) dst[i] = state->clipPlanes[idx][i];
    return 0;
}

// D3DCLIPSTATUS: dwFlags, dwStatus, then minx, maxx, miny, maxy, minz, maxz.
int D3DInternal::SetClipStatus(uint32_t deviceAddr, uint32_t clipStatusAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !clipStatusAddr) return DDERR_INVALIDPARAMS;
    const uint32_t* src = (const uint32_t*)s_engine->GetPointer(clipStatusAddr);
    if (!src) return DDERR_INVALIDPARAMS;
    D3DDeviceState::ClipStatus& cs = state->clipStatus;
    const uint32_t flags = src[0];
    const float* ext = (const float*)(src + 2);
    if (flags & 0x1) cs.status = src[1]; // D3DCLIPSTATUS_STATUS
    if (flags & 0x6) {                   // EXTENTS2 / EXTENTS3
        cs.minx = ext[0]; cs.maxx = ext[1]; cs.miny = ext[2]; cs.maxy = ext[3];
        if (flags & 0x4) { cs.minz = ext[4]; cs.maxz = ext[5]; }
    }
    cs.flags = flags;
    state->clipStatusUsed = true;
    return 0;
}

int D3DInternal::GetClipStatus(uint32_t deviceAddr, uint32_t clipStatusAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !clipStatusAddr) return DDERR_INVALIDPARAMS;
    uint32_t* dst = (uint32_t*)s_engine->GetPointer(clipStatusAddr);
    if (!dst) return DDERR_INVALIDPARAMS;
    const D3DDeviceState::ClipStatus& cs = state->clipStatus;
    dst[0] = cs.flags | 0x1; // the status is always valid
    dst[1] = cs.status;
    const float ext[6] = {cs.minx, cs.maxx, cs.miny, cs.maxy, cs.minz, cs.maxz};
    std::memcpy(dst + 2, ext, sizeof(ext));
    state->clipStatusUsed = true;
    return 0;
}

// --- State Tracking Methods ---

int ComputeSphereVisibility(uint32_t deviceAddr, uint32_t centersAddr,
                            uint32_t radiiAddr, uint32_t count, uint32_t resultsAddr, bool legacy) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    auto* state = D3DInternal::GetDeviceState(deviceAddr);
    auto* engine = Host::GetEngine();
    if (!state || !engine) return DDERR_INVALIDOBJECT;
    if (!count) return 0;
    // Check whole arrays before touching guest memory, including 32-bit wrap.
    auto validRange = [&](uint32_t address, uint64_t bytes) {
        return address && uint64_t(address) + bytes <= engine->GetMemorySize()
            && uint64_t(address) + bytes <= 0x100000000ULL;
    };
    if (!validRange(centersAddr, uint64_t(count) * 12)
        || !validRange(radiiAddr, uint64_t(count) * 4)
        || !validRange(resultsAddr, uint64_t(count) * 4)) return 0x80070057;
    auto* centers = engine->GetPointer(centersAddr);
    auto* radii = engine->GetPointer(radiiAddr);
    auto* results = engine->GetPointer(resultsAddr);
    if (!centers || !radii || !results) return 0x80070057;

    SphereFrustum frustum;
    if (!frustum.Initialize(state->transforms[D3DTRANSFORMSTATE_WORLD].m,
                            state->transforms[D3DTRANSFORMSTATE_VIEW].m,
                            state->transforms[D3DTRANSFORMSTATE_PROJECTION].m))
        return D3DERR_INVALIDMATRIX;
    if (!legacy) {
        const uint32_t enabled = state->renderstate[152]; // D3DRENDERSTATE_CLIPPLANEENABLE
        for (unsigned i = 0; i < 6; ++i)
            if (enabled & (1u << i)) frustum.SetUserPlane(i, state->clipPlanes[i]);
        // Hand the planes to the inline IDirect3DDevice7 stub until they change.
        D3DGuestState* g = state->gs;
        frustum.Export(g->planes, g->planeMask, g->planeAtInfinity);
        g->planesGen = g->gen;
    }
    for (uint32_t i = 0; i < count; ++i) {
        float center[3], radius;
        std::memcpy(center, centers + size_t(i) * 12, sizeof(center));
        std::memcpy(&radius, radii + size_t(i) * 4, sizeof(radius));
        const uint32_t visibility = frustum.Classify(center, radius, legacy);
        std::memcpy(results + size_t(i) * 4, &visibility, sizeof(visibility));
        ++g_perf.spheres;
        if (visibility & (legacy ? 2u : 0xfff000u)) ++g_perf.culledSpheres;
    }
    return 0;
}

// D3DTS_WORLDMATRIX(n) is 256 + n; matrices 0..3 are the WORLD..WORLD3 slots.
static uint32_t NormalizeTransformState(uint32_t stateType) {
    static const uint32_t worldSlots[4] = {D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_WORLD1,
                                           D3DTRANSFORMSTATE_WORLD2, D3DTRANSFORMSTATE_WORLD3};
    if (stateType >= 256 && stateType < 256 + 4) return worldSlots[stateType - 256];
    return stateType;
}

int D3DInternal::SetTransform(uint32_t deviceAddr, uint32_t stateType, uint32_t matrixAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) return DDERR_INVALIDOBJECT;
    stateType = NormalizeTransformState(stateType);
    LOG_DEBUG << "[D3DInternal] SetTransform stateType=" << stateType << " matrixAddr=0x" << std::hex << matrixAddr << std::dec << std::endl;
    if (stateType >= D3DTRANSFORMSTATE_MAX) {
        LOG_DEBUG << "[D3DInternal] SetTransform stateType exceeds D3DTRANSFORMSTATE_MAX (" << D3DTRANSFORMSTATE_MAX << ")" << std::endl;
        return DDERR_INVALIDPARAMS;
    }
    if (!s_engine || !matrixAddr) return DDERR_INVALIDPARAMS;
    float* src = (float*)s_engine->GetPointer(matrixAddr);
    if (!src) return DDERR_INVALIDPARAMS;
    std::memcpy(&state->transforms[stateType], src, 64); // 16 floats
    state->gs->gen++;
    state->MirrorStateToGuest();
    
    LOG_DEBUG << "[D3DInternal] Transform Matrix (" << stateType << "):\n"
              << "  " << src[0] << ", " << src[1] << ", " << src[2] << ", " << src[3] << "\n"
              << "  " << src[4] << ", " << src[5] << ", " << src[6] << ", " << src[7] << "\n"
              << "  " << src[8] << ", " << src[9] << ", " << src[10] << ", " << src[11] << "\n"
              << "  " << src[12] << ", " << src[13] << ", " << src[14] << ", " << src[15] << std::endl;
    return 0;
}

int D3DInternal::GetTransform(uint32_t deviceAddr, uint32_t stateType, uint32_t matrixAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (state) stateType = NormalizeTransformState(stateType);
    if (!state || stateType >= D3DTRANSFORMSTATE_MAX) return DDERR_INVALIDPARAMS;
    if (!s_engine || !matrixAddr) return DDERR_INVALIDPARAMS;
    float* dst = (float*)s_engine->GetPointer(matrixAddr);
    if (!dst) return DDERR_INVALIDPARAMS;
    std::memcpy(dst, &state->transforms[stateType], 64);
    return 0;
}

int D3DInternal::MultiplyTransform(uint32_t deviceAddr, uint32_t stateType, uint32_t matrixAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    stateType = NormalizeTransformState(stateType);
    if (!state || stateType >= D3DTRANSFORMSTATE_MAX) return DDERR_INVALIDPARAMS;
    if (!s_engine || !matrixAddr) return DDERR_INVALIDPARAMS;
    float* src = (float*)s_engine->GetPointer(matrixAddr);
    if (!src) return DDERR_INVALIDPARAMS;
    // Multiply: result = src * current (D3D post-multiplies)
    D3DMATRIX result;
    float* cur = (float*)&state->transforms[stateType];
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            float sum = 0;
            for (int k = 0; k < 4; k++) sum += src[i*4+k] * cur[k*4+j];
            result.m[i][j] = sum;
        }
    }
    state->transforms[stateType] = result;
    state->gs->gen++;
    state->MirrorStateToGuest();
    return 0;
}

void D3DInternal::SetLegacyViewport(uint32_t deviceAddr, uint32_t viewportObj, int kind, const uint8_t* data, size_t size, bool makeCurrent) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !data || size < 44 || (kind != 1 && kind != 2)) return;
    if (!makeCurrent && state->currentLegacyViewport != 0 && state->currentLegacyViewport != viewportObj) return;
    state->currentLegacyViewport = viewportObj;

    auto u32 = [&](size_t off) { uint32_t v; memcpy(&v, data + off, 4); return v; };
    auto f32 = [&](size_t off) { float v; memcpy(&v, data + off, 4); return v; };
    auto& lv = state->legacyViewport;
    lv.kind = kind;
    lv.x = (float)u32(4); lv.y = (float)u32(8); lv.w = (float)u32(12); lv.h = (float)u32(16);
    if (kind == 1) {   // D3DVIEWPORT: dvScaleX(20) dvScaleY(24) dvMaxX(28) dvMaxY(32) dvMinZ(36) dvMaxZ(40)
        lv.scaleX = f32(20); lv.scaleY = f32(24);
    } else {           // D3DVIEWPORT2: dvClipX(20) dvClipY(24) dvClipWidth(28) dvClipHeight(32) dvMinZ(36) dvMaxZ(40)
        lv.clipX = f32(20); lv.clipY = f32(24); lv.clipW = f32(28); lv.clipH = f32(32);
    }
    // Viewport clears use the D3D7 rectangle.
    state->viewport.dwX = u32(4); state->viewport.dwY = u32(8);
    state->viewport.dwWidth = u32(12); state->viewport.dwHeight = u32(16);
    state->viewport.dvMinZ = f32(36); state->viewport.dvMaxZ = f32(40);
    LOG_INFO << "[D3DInternal] Legacy viewport kind=" << kind << " rect=" << lv.x << "," << lv.y << " "
             << lv.w << "x" << lv.h << " scale=" << lv.scaleX << "," << lv.scaleY
             << " clip=" << lv.clipX << "," << lv.clipY << " " << lv.clipW << "x" << lv.clipH << std::endl;
}

int D3DInternal::SetViewport(uint32_t deviceAddr, uint32_t viewportAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !viewportAddr) return DDERR_INVALIDPARAMS;
    uint8_t* src = s_engine->GetPointer(viewportAddr);
    if (!src) return DDERR_INVALIDPARAMS;
    // A viewport must lie inside the render target (Windows: E_INVALIDARG, and
    // the old viewport stays; ddraw tests test_viewport).
    {
        const uint64_t x = *(uint32_t*)(src + 0), y = *(uint32_t*)(src + 4);
        const uint64_t w = *(uint32_t*)(src + 8), h = *(uint32_t*)(src + 12);
        DDraw::InternalSurface* rt = DDraw::DDrawSurfaceInternal::GetSurface(state->renderTargetAddr);
        const uint64_t rtW = rt ? rt->width : state->width, rtH = rt ? rt->height : state->height;
        if (x + w > rtW || y + h > rtH) return DDERR_INVALIDPARAMS; // E_INVALIDARG
    }
    state->legacyViewport.kind = 0; // D3D7 viewport is applied by Vulkan
    state->currentLegacyViewport = 0;
    state->viewport.dwX = *(uint32_t*)(src + 0);
    state->viewport.dwY = *(uint32_t*)(src + 4);
    state->viewport.dwWidth = *(uint32_t*)(src + 8);
    state->viewport.dwHeight = *(uint32_t*)(src + 12);
    state->viewport.dvMinZ = *(float*)(src + 16);
    state->viewport.dvMaxZ = *(float*)(src + 20);
    LOG_DEBUG << "[D3DInternal] SetViewport rect=" << state->viewport.dwX << "," << state->viewport.dwY
              << " " << state->viewport.dwWidth << "x" << state->viewport.dwHeight
              << " depth=" << state->viewport.dvMinZ << ".." << state->viewport.dvMaxZ << std::endl;
    return 0;
}

int D3DInternal::GetViewport(uint32_t deviceAddr, uint32_t viewportAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !viewportAddr) return DDERR_INVALIDPARAMS;
    uint8_t* dst = s_engine->GetPointer(viewportAddr);
    if (!dst) return DDERR_INVALIDPARAMS;
    *(uint32_t*)(dst + 0) = state->viewport.dwX;
    *(uint32_t*)(dst + 4) = state->viewport.dwY;
    *(uint32_t*)(dst + 8) = state->viewport.dwWidth;
    *(uint32_t*)(dst + 12) = state->viewport.dwHeight;
    *(float*)(dst + 16) = state->viewport.dvMinZ;
    *(float*)(dst + 20) = state->viewport.dvMaxZ;
    return 0;
}

int D3DInternal::SetMaterial(uint32_t deviceAddr, uint32_t materialAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !materialAddr) return DDERR_INVALIDPARAMS;
    uint8_t* src = s_engine->GetPointer(materialAddr);
    if (!src) return DDERR_INVALIDPARAMS;
    // D3DMATERIAL7: diffuse[4], ambient[4], specular[4], emissive[4], power
    std::memcpy(state->material, src, sizeof(D3DMATERIAL7));
    state->replayState.materialSet = 1;
    state->MirrorStateToGuest();
    return 0;
}

int D3DInternal::SetLegacyMaterial(uint32_t deviceAddr, uint32_t materialHandle) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) return DDERR_INVALIDOBJECT;
    state->legacyMaterial = materialHandle;
    return 0;
}

int D3DInternal::GetLegacyMaterial(uint32_t deviceAddr, uint32_t valueAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !valueAddr) return DDERR_INVALIDPARAMS;
    s_engine->Write32(valueAddr, state->legacyMaterial);
    return 0;
}

int D3DInternal::GetMaterial(uint32_t deviceAddr, uint32_t materialAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !materialAddr) return DDERR_INVALIDPARAMS;
    uint8_t* dst = s_engine->GetPointer(materialAddr);
    if (!dst) return DDERR_INVALIDPARAMS;
    std::memcpy(dst, state->material, sizeof(D3DMATERIAL7));
    return 0;
}

int D3DInternal::SetLight(uint32_t deviceAddr, uint32_t lightIndex, uint32_t lightAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !lightAddr) return DDERR_INVALIDPARAMS;
    uint8_t* src = s_engine->GetPointer(lightAddr);
    if (!src) return DDERR_INVALIDPARAMS;
    D3DLIGHT7 light{};
    std::memcpy(&light, src, sizeof(D3DLIGHT7));
    if (light.dwType < 1 || light.dwType > 3) return DDERR_INVALIDPARAMS;
    if (light.dwType != 3) { // POINT or SPOT validate attenuation >= 0 (NaN allowed)
        if (light.attenuation0 < 0.0f || light.attenuation1 < 0.0f || light.attenuation2 < 0.0f)
            return DDERR_INVALIDPARAMS;
    }
    if (lightIndex < 8) {
        state->lights[lightIndex] = light;
        state->lightSet[lightIndex] = true;
        if (lightIndex >= state->lightCount) state->lightCount = lightIndex + 1;
    } else {
        state->extraLights[lightIndex] = light;
        state->extraLightEnable.try_emplace(lightIndex, false);
    }
    return 0;
}

int D3DInternal::GetLight(uint32_t deviceAddr, uint32_t lightIndex, uint32_t lightAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !lightAddr) return DDERR_INVALIDPARAMS;
    uint8_t* dst = s_engine->GetPointer(lightAddr);
    if (!dst) return DDERR_INVALIDPARAMS;
    if (lightIndex < 8) {
        if (!state->lightSet[lightIndex]) return DDERR_INVALIDPARAMS;
        std::memcpy(dst, &state->lights[lightIndex], sizeof(D3DLIGHT7));
    } else {
        auto it = state->extraLights.find(lightIndex);
        if (it == state->extraLights.end()) return DDERR_INVALIDPARAMS;
        std::memcpy(dst, &it->second, sizeof(D3DLIGHT7));
    }
    return 0;
}

int D3DInternal::LightEnable(uint32_t deviceAddr, uint32_t lightIndex, uint32_t enable) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state) return DDERR_INVALIDOBJECT;
    auto defaultLight = []() {
        D3DLIGHT7 l{};
        l.dwType = 3; // D3DLIGHT_DIRECTIONAL
        l.diffuse[0] = 1.0f; l.diffuse[1] = 1.0f; l.diffuse[2] = 1.0f;
        l.direction[2] = 1.0f;
        return l;
    };
    if (lightIndex < 8) {
        if (!state->lightSet[lightIndex]) {
            if (!enable) return 0;
            state->lights[lightIndex] = defaultLight();
            state->lightSet[lightIndex] = true;
            if (lightIndex >= state->lightCount) state->lightCount = lightIndex + 1;
        }
        state->lightEnable[lightIndex] = (enable != 0);
        state->MirrorStateToGuest();
    } else {
        auto it = state->extraLights.find(lightIndex);
        if (it == state->extraLights.end()) {
            // Typing of the Dead disables 8..15 every frame without SetLight first.
            if (!enable) return 0;
            state->extraLights[lightIndex] = defaultLight();
        }
        state->extraLightEnable[lightIndex] = (enable != 0);
    }
    return 0;
}

int D3DInternal::GetLightEnable(uint32_t deviceAddr, uint32_t lightIndex, uint32_t enableAddr) {
    D3DDeviceState* state = GetDeviceState(deviceAddr);
    if (!state || !s_engine || !enableAddr) return DDERR_INVALIDPARAMS;
    if (lightIndex < 8) {
        if (!state->lightSet[lightIndex]) return DDERR_INVALIDPARAMS;
        s_engine->Write32(enableAddr, state->lightEnable[lightIndex] ? 1u : 0u);
    } else {
        auto it = state->extraLights.find(lightIndex);
        if (it == state->extraLights.end()) return DDERR_INVALIDPARAMS;
        s_engine->Write32(enableAddr, state->extraLightEnable[lightIndex] ? 1u : 0u);
    }
    return 0;
}

static void ApplyLegacyRenderState(D3DDeviceState* dev, uint32_t state, uint32_t value) {
    // DX3-5 texture sampling and blending render states alias stage 0's texture stage states.
    if (state == 3) { // D3DRENDERSTATE_TEXTUREADDRESS
        dev->textureStageState[0][D3DTSS_ADDRESSU] = value;
        dev->textureStageState[0][D3DTSS_ADDRESSV] = value;
    } else if (state == 44) {
        dev->textureStageState[0][D3DTSS_ADDRESSU] = value; // TEXTUREADDRESSU
    } else if (state == 45) {
        dev->textureStageState[0][D3DTSS_ADDRESSV] = value; // TEXTUREADDRESSV
    } else if (state == 17) {
        dev->textureStageState[0][D3DTSS_MAGFILTER] = value; // TEXTUREMAG
    } else if (state == 18) {
        // D3DTEXTUREFILTER: 1=NEAREST, 2=LINEAR, 3=MIPNEAREST, 4=MIPLINEAR,
        // 5=LINEARMIPNEAREST, 6=LINEARMIPLINEAR
        switch (value) {
        case 1: dev->textureStageState[0][D3DTSS_MINFILTER] = 1; dev->textureStageState[0][D3DTSS_MIPFILTER] = 1; break;
        case 2: dev->textureStageState[0][D3DTSS_MINFILTER] = 2; dev->textureStageState[0][D3DTSS_MIPFILTER] = 1; break;
        case 3: dev->textureStageState[0][D3DTSS_MINFILTER] = 1; dev->textureStageState[0][D3DTSS_MIPFILTER] = 2; break;
        case 4: dev->textureStageState[0][D3DTSS_MINFILTER] = 2; dev->textureStageState[0][D3DTSS_MIPFILTER] = 2; break;
        case 5: dev->textureStageState[0][D3DTSS_MINFILTER] = 1; dev->textureStageState[0][D3DTSS_MIPFILTER] = 3; break;
        case 6: dev->textureStageState[0][D3DTSS_MINFILTER] = 2; dev->textureStageState[0][D3DTSS_MIPFILTER] = 3; break;
        default: dev->textureStageState[0][D3DTSS_MINFILTER] = value; break;
        }
    } else if (state == D3DRENDERSTATE_TEXTUREMAPBLEND) {
        auto& tss = dev->textureStageState[0];
        switch (value) {
        case 1: // D3DTBLEND_DECAL
        case 7: // D3DTBLEND_COPY
            tss[D3DTSS_COLOROP]   = 2; // D3DTOP_SELECTARG1
            tss[D3DTSS_COLORARG1] = 2; // D3DTA_TEXTURE
            tss[D3DTSS_ALPHAOP]   = 2; // D3DTOP_SELECTARG1
            tss[D3DTSS_ALPHAARG1] = 2; // D3DTA_TEXTURE
            break;
        case 2: // D3DTBLEND_MODULATE
            tss[D3DTSS_COLOROP]   = 4; // D3DTOP_MODULATE
            tss[D3DTSS_COLORARG1] = 2; // D3DTA_TEXTURE
            tss[D3DTSS_COLORARG2] = 0; // D3DTA_DIFFUSE
            tss[D3DTSS_ALPHAOP]   = 2; // D3DTOP_SELECTARG1
            tss[D3DTSS_ALPHAARG1] = 2; // D3DTA_TEXTURE
            break;
        case 3: // D3DTBLEND_DECALALPHA
            tss[D3DTSS_COLOROP]   = 13; // D3DTOP_BLENDTEXTUREALPHA
            tss[D3DTSS_COLORARG1] = 2;  // D3DTA_TEXTURE
            tss[D3DTSS_COLORARG2] = 0;  // D3DTA_DIFFUSE
            tss[D3DTSS_ALPHAOP]   = 3;  // D3DTOP_SELECTARG2
            tss[D3DTSS_ALPHAARG2] = 0;  // D3DTA_DIFFUSE
            break;
        case 4: // D3DTBLEND_MODULATEALPHA
            tss[D3DTSS_COLOROP]   = 4; // D3DTOP_MODULATE
            tss[D3DTSS_COLORARG1] = 2; // D3DTA_TEXTURE
            tss[D3DTSS_COLORARG2] = 0; // D3DTA_DIFFUSE
            tss[D3DTSS_ALPHAOP]   = 4; // D3DTOP_MODULATE
            tss[D3DTSS_ALPHAARG1] = 2; // D3DTA_TEXTURE
            tss[D3DTSS_ALPHAARG2] = 0; // D3DTA_DIFFUSE
            break;
        case 8: // D3DTBLEND_ADD
            tss[D3DTSS_COLOROP]   = 7; // D3DTOP_ADD
            tss[D3DTSS_COLORARG1] = 2; // D3DTA_TEXTURE
            tss[D3DTSS_COLORARG2] = 0; // D3DTA_DIFFUSE
            tss[D3DTSS_ALPHAOP]   = 3; // D3DTOP_SELECTARG2
            tss[D3DTSS_ALPHAARG2] = 0; // D3DTA_DIFFUSE
            break;
        default:
            break;
        }
    }
}

int D3DInternal::SetRenderState(uint32_t deviceAddr, uint32_t state, uint32_t value) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev || state >= D3DRENDERSTATE_MAX) return DDERR_INVALIDPARAMS;
    dev->renderstate[state] = value;
    ApplyLegacyRenderState(dev, state, value);
    if (state == 152) dev->gs->gen++; // D3DRENDERSTATE_CLIPPLANEENABLE feeds the sphere planes
    if (state == D3DRENDERSTATE_TEXTUREHANDLE) {
        LOG_INFO << "[D3DInternal] SetRenderState: TEXTUREHANDLE = 0x" << std::hex << value << std::dec << std::endl;
        dev->textures[0] = DDraw::ResolveLegacyTextureHandle(value); // DX3 handles may be swapped
    }
    // Record state change if recording a block
    if (dev->gs->recordingStateBlock) {
        dev->pendingStateChanges.push_back(state);
        dev->pendingStateChanges.push_back(value);
    }
    dev->MirrorStateToGuest();
    return 0;
}

int D3DInternal::GetRenderState(uint32_t deviceAddr, uint32_t state, uint32_t valueAddr) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev || state >= D3DRENDERSTATE_MAX) return DDERR_INVALIDPARAMS;
    if (!s_engine || !valueAddr) return DDERR_INVALIDPARAMS;
    s_engine->Write32(valueAddr, dev->renderstate[state]);
    return 0;
}

// --- State Block Methods ---

int D3DInternal::BeginStateBlock(uint32_t deviceAddr) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev) return DDERR_INVALIDOBJECT;
    dev->gs->recordingStateBlock = 1;
    dev->pendingStateChanges.clear();
    return 0;
}

int D3DInternal::EndStateBlock(uint32_t deviceAddr, uint32_t handlePtr) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev || !s_engine || !handlePtr) return DDERR_INVALIDPARAMS;
    dev->gs->recordingStateBlock = 0;
    uint32_t handle = dev->nextBlockHandle++;
    dev->stateBlocks[handle] = dev->pendingStateChanges;
    dev->pendingStateChanges.clear();
    s_engine->Write32(handlePtr, handle);
    return 0;
}

int D3DInternal::CreateStateBlock(uint32_t deviceAddr, uint32_t type, uint32_t handlePtr) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev || !s_engine || !handlePtr) return DDERR_INVALIDPARAMS;
    uint32_t handle = dev->nextBlockHandle++;
    // Capture full render state array
    std::vector<uint32_t>& block = dev->stateBlocks[handle];
    block.clear();
    for (uint32_t i = 0; i < D3DRENDERSTATE_MAX; i++) {
        block.push_back(i);
        block.push_back(dev->renderstate[i]);
    }
    s_engine->Write32(handlePtr, handle);
    return 0;
}

int D3DInternal::ApplyStateBlock(uint32_t deviceAddr, uint32_t handle) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev) return DDERR_INVALIDOBJECT;
    auto it = dev->stateBlocks.find(handle);
    if (it == dev->stateBlocks.end()) return DDERR_INVALIDPARAMS;
    const std::vector<uint32_t>& changes = it->second;
    for (size_t i = 0; i + 1 < changes.size(); i += 2) {
        uint32_t state = changes[i];
        uint32_t value = changes[i + 1];
        if (state < D3DRENDERSTATE_MAX) dev->renderstate[state] = value;
    }
    dev->gs->gen++;
    dev->MirrorStateToGuest();
    return 0;
}

int D3DInternal::CaptureStateBlock(uint32_t deviceAddr, uint32_t handle) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev) return DDERR_INVALIDOBJECT;
    auto it = dev->stateBlocks.find(handle);
    if (it == dev->stateBlocks.end()) return DDERR_INVALIDPARAMS;
    std::vector<uint32_t>& block = it->second;
    block.clear();
    for (uint32_t i = 0; i < D3DRENDERSTATE_MAX; i++) {
        block.push_back(i);
        block.push_back(dev->renderstate[i]);
    }
    return 0;
}

int D3DInternal::DeleteStateBlock(uint32_t deviceAddr, uint32_t handle) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev) return DDERR_INVALIDOBJECT;
    dev->stateBlocks.erase(handle);
    return 0;
}

// === Immediate-Mode Legacy Path (Begin/Vertex/End) ===

int D3DInternal::BeginImmediate(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf, uint32_t flags) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev) return DDERR_INVALIDOBJECT;
    dev->im_primitiveType = primitiveType;
    dev->im_fvf = fvf;
    dev->im_flags = flags;
    dev->im_vertexSize = GetVertexSize(fvf);
    dev->im_vertexCount = 0;
    dev->im_vertexBuf.clear();
    dev->im_inBegin = true;
    return 0;
}

int D3DInternal::BeginIndexedImmediate(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf, uint32_t vertexCount, uint32_t flags) {
    // Indexed path: game provides pre-filled vertex array + indices.
    // In BeginIndexed, the game passes (vertices, vertexCount). We buffer nothing here —
    // the game calls Index() for each index, then End(). On End we decode using the
    // vertex array pointer from BeginIndexed.
    // For now: stub. Wine stubs this too (FIXME).
    (void)deviceAddr; (void)primitiveType; (void)fvf; (void)vertexCount; (void)flags;
    return 0;
}

int D3DInternal::VertexImmediate(uint32_t deviceAddr, uint32_t vertexAddr) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev || !dev->im_inBegin || !s_engine) return DDERR_INVALIDPARAMS;
    // Read vertex data from guest memory
    const uint32_t vs = dev->im_vertexSize;
    if (vs == 0) return DDERR_INVALIDPARAMS;
    uint8_t* src = s_engine->GetPointer(vertexAddr);
    if (!src) return DDERR_INVALIDPARAMS;
    size_t off = dev->im_vertexBuf.size();
    dev->im_vertexBuf.resize(off + vs);
    std::memcpy(dev->im_vertexBuf.data() + off, src, vs);
    dev->im_vertexCount++;
    return 0;
}

int D3DInternal::IndexImmediate(uint32_t deviceAddr, uint16_t index) {
    // Stub — Wine stubs this too. Indexed immediate mode not implemented.
    (void)deviceAddr; (void)index;
    return 0;
}

int D3DInternal::EndImmediate(uint32_t deviceAddr, uint32_t flags) {
    D3DDeviceState* dev = GetDeviceState(deviceAddr);
    if (!dev || !dev->im_inBegin) return DDERR_INVALIDPARAMS;
    dev->im_inBegin = false;

    const uint32_t count = dev->im_vertexCount;
    if (count == 0 || dev->im_vertexBuf.empty()) return 0;

    // Allocate guest memory for vertex data and copy
    uint32_t vbSize = (uint32_t)dev->im_vertexBuf.size();
    uint32_t guestVertAddr = Host::AllocateGuest(vbSize);
    if (!s_engine) return 0x80004005;
    uint8_t* dst = s_engine->GetPointer(guestVertAddr);
    if (!dst) return 0x80004005;
    std::memcpy(dst, dev->im_vertexBuf.data(), vbSize);

    // Draw via D3D7 DrawPrimitive
    int hr = DrawPrimitive(deviceAddr, dev->im_primitiveType, dev->im_fvf,
                           guestVertAddr, count, dev->im_flags | flags);

    // Cleanup
    dev->im_vertexBuf.clear();
    dev->im_vertexCount = 0;
    return hr;
}

} // namespace DDraw
