#include "ddraw_interfaces.h"
#include "d3d_internal.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "host.h"
#include "diagnostics/log.h"
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>
#include <algorithm>
#include <limits>
#include "ddraw_errors.h"

namespace DDraw {

static std::map<uint32_t, std::vector<uint8_t>> s_viewportData;
static std::map<uint32_t, std::vector<uint32_t>> s_viewportLights;
static std::map<uint32_t, uint32_t> s_viewportDevice;     // viewport -> D3D7 device (AddViewport)
static std::map<uint32_t, uint32_t> s_viewportBackground; // viewport -> material handle
static std::map<uint32_t, int> s_viewportKind;            // 1 = SetViewport (D3DVIEWPORT), 2 = SetViewport2
static std::map<uint32_t, uint32_t> s_viewportRefs;      // COM reference count

// Pushes a viewport's DX5/6 screen mapping to the device it was added to.
void ApplyLegacyViewportToDevice(uint32_t viewportAddr, bool makeCurrent) {
    auto dev = s_viewportDevice.find(viewportAddr);
    auto data = s_viewportData.find(viewportAddr);
    auto kind = s_viewportKind.find(viewportAddr);
    if (dev == s_viewportDevice.end() || data == s_viewportData.end() || kind == s_viewportKind.end()) return;
    D3DInternal::SetLegacyViewport(dev->second, viewportAddr, kind->second,
                                   data->second.data(), data->second.size(), makeCurrent);
}

bool GetLegacyViewportData(uint32_t viewportAddr, std::vector<uint8_t>& out, int& kind) {
    auto data = s_viewportData.find(viewportAddr);
    auto k = s_viewportKind.find(viewportAddr);
    if (data == s_viewportData.end() || k == s_viewportKind.end()) return false;
    out = data->second;
    kind = k->second;
    return true;
}

std::vector<uint32_t> GetViewportLights(uint32_t viewportAddr) {
    auto it = s_viewportLights.find(viewportAddr);
    return it != s_viewportLights.end() ? it->second : std::vector<uint32_t>();
}

void LinkViewportToDevice(uint32_t viewportAddr, uint32_t d3d7DeviceAddr) {
    if (!viewportAddr || !d3d7DeviceAddr) return;
    if (s_viewportDevice.find(viewportAddr) == s_viewportDevice.end())
        ++s_viewportRefs[viewportAddr]; // IDirect3DDevice::AddViewport holds a reference
    s_viewportDevice[viewportAddr] = d3d7DeviceAddr;
    ApplyLegacyViewportToDevice(viewportAddr, false);
}

// Legacy viewport clears go to the device the viewport was added to. The target is
// cleared to the background material's diffuse colour (black without one).
static int ViewportClear(uint32_t vp, uint32_t count, uint32_t rects, uint32_t flags, bool haveColor, uint32_t color, float z) {
    auto dev = s_viewportDevice.find(vp);
    if (dev == s_viewportDevice.end()) return 0;
    if (!haveColor) {
        color = 0xFF000000;
        auto bg = s_viewportBackground.find(vp);
        if (bg != s_viewportBackground.end()) GetMaterialDiffuseColor(bg->second, color);
    }
    // Clipped to this viewport's own rectangle, not the device's current one
    // (ddraw visual D3D3_ViewportClearTest). D3DVIEWPORT and D3DVIEWPORT2 both
    // have dwX, dwY, dwWidth, dwHeight at 4..19.
    auto data = s_viewportData.find(vp);
    if (data != s_viewportData.end() && data->second.size() >= 20) {
        uint32_t clip[4];
        std::memcpy(clip, data->second.data() + 4, sizeof(clip));
        return D3DInternal::Clear(dev->second, count, rects, flags, color, z, 0, clip);
    }
    return D3DInternal::Clear(dev->second, count, rects, flags, color, z, 0);
}

static uint32_t __stdcall D3DViewport_AddRef(void* self) {
    return ++s_viewportRefs[(uint32_t)(uintptr_t)self];
}

// IUnknown and IDirect3DViewport/2/3 are the same object with one count;
// anything else is E_NOINTERFACE with the out pointer cleared (test_viewport_object).
static int __stdcall D3DViewport_QueryInterface(void* self, void* riid, void** ppvObj) {
    Guest* engine = Host::GetEngine();
    if (!engine || !ppvObj) return DDERR_INVALIDPARAMS;
    static const uint8_t kIids[4][16] = {
        {0,0,0,0, 0,0, 0,0, 0xC0,0,0,0,0,0,0,0x46},                                     // IUnknown
        {0x46,0xC1,0x17,0x44, 0xAD,0x33, 0xCF,0x11, 0x81,0x6F,0x00,0x00,0xC0,0x20,0x15,0x6E}, // IDirect3DViewport
        {0x00,0x15,0x28,0x93, 0xF8,0x8C, 0xD0,0x11, 0x89,0xAB,0x00,0xA0,0xC9,0x05,0x41,0x29}, // IDirect3DViewport2
        {0x61,0x3B,0xAB,0xB0, 0xD7,0x33, 0xD1,0x11, 0xA9,0x81,0x00,0xC0,0x4F,0xD7,0xB1,0x74}, // IDirect3DViewport3
    };
    const uint8_t* iid = riid ? engine->GetPointer((uint32_t)(uintptr_t)riid) : nullptr;
    bool match = false;
    for (const auto& k : kIids) if (iid && std::memcmp(iid, k, 16) == 0) match = true;
    if (!match) {
        engine->Write32((uint32_t)(uintptr_t)ppvObj, 0);
        return 0x80004002; // E_NOINTERFACE
    }
    engine->Write32((uint32_t)(uintptr_t)ppvObj, (uint32_t)(uintptr_t)self);
    D3DViewport_AddRef(self);
    return 0;
}

// Viewport state (rect/scale, lights, device link) must survive until the last
// reference goes away. Revenant does CreateViewport, QueryInterface, AddViewport,
// SetViewport, then Release: dropping the state on that Release unlinked the
// viewport from its device, so every later SetViewport (the inventory portrait's
// rect among them) never reached the renderer.
static uint32_t __stdcall D3DViewport_Release(void* self) {
    auto ref = s_viewportRefs.find((uint32_t)(uintptr_t)self);
    if (ref != s_viewportRefs.end() && ref->second > 1) return --ref->second;
    s_viewportRefs.erase((uint32_t)(uintptr_t)self);
    s_viewportData.erase((uint32_t)(uintptr_t)self);
    if (auto lit = s_viewportLights.find((uint32_t)(uintptr_t)self); lit != s_viewportLights.end()) {
        for (uint32_t la : lit->second) D3DLightRelease(la);
        s_viewportLights.erase(lit);
    }
    s_viewportDevice.erase((uint32_t)(uintptr_t)self);
    s_viewportBackground.erase((uint32_t)(uintptr_t)self);
    s_viewportKind.erase((uint32_t)(uintptr_t)self);
    return 0;
}

uint32_t ViewportDevice(uint32_t viewportAddr) {
    auto it = s_viewportDevice.find(viewportAddr);
    return it != s_viewportDevice.end() ? it->second : 0;
}

void UnlinkViewportFromDevice(uint32_t viewportAddr) {
    if (!viewportAddr) return;
    if (s_viewportDevice.erase(viewportAddr) > 0)
        D3DViewport_Release((void*)(uintptr_t)viewportAddr);
}

// Initialize — per MSDN: returns DDERR_ALREADYINITIALIZED
static int __stdcall D3DViewport_Initialize(void* self, void* d3d) {
    return DDERR_ALREADYINITIALIZED;
}

static int __stdcall D3DViewport_GetViewport(void* self, void* data) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    if (!data || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    Guest* engine = Host::GetEngine();
    uint32_t reqSize = engine->Read32((uint32_t)(uintptr_t)data);
    if (reqSize != 44) return DDERR_INVALIDPARAMS;
    auto it = s_viewportData.find(addr);
    if (it == s_viewportData.end() || it->second.size() < 44) return D3DERR_VIEWPORTDATANOTSET;
    uint8_t* dst = engine->GetPointer((uint32_t)(uintptr_t)data);
    if (!dst) return DDERR_INVALIDPARAMS;
    std::memcpy(dst, it->second.data(), 44);
    auto readU32 = [&](size_t off) { uint32_t v; std::memcpy(&v, it->second.data() + off, 4); return v; };
    auto readF32 = [&](size_t off) { float v; std::memcpy(&v, it->second.data() + off, 4); return v; };
    auto writeF32 = [&](size_t off, float v) { std::memcpy(dst + off, &v, 4); };
    float w = (float)readU32(12), h = (float)readU32(16);
    float inf = std::numeric_limits<float>::infinity();
    if (s_viewportKind[addr] == 2) {
        // D3DVIEWPORT2 dvClipX/Y/Width/Height (20..32) as D3DVIEWPORT's dvScaleX/Y and
        // dvMaxX/Y: scale = size / clip size, max X = clip X + clip width, max Y = clip Y.
        float cx = readF32(20), cy = readF32(24), cw = readF32(28), ch = readF32(32);
        writeF32(20, cw != 0.0f ? (w / cw) : inf);
        writeF32(24, ch != 0.0f ? (h / ch) : inf);
        writeF32(28, cx + cw);
        writeF32(32, cy);
    } else {
        float sx = readF32(20), sy = readF32(24);
        if (sx == 0.0f) writeF32(20, inf);
        if (sy == 0.0f) writeF32(24, inf);
    }
    writeF32(36, 0.0f);
    writeF32(40, 1.0f);
    return 0;
}

// SetViewport/SetViewport2 checks (Windows, test_viewport): a 44-byte struct, a
// device to belong to, and from IDirect3DDevice2 on a rect inside its render target.
static int ValidateViewportRect(uint32_t addr, uint32_t data) {
    Guest* engine = Host::GetEngine();
    if (engine->Read32(data) != 44) return DDERR_INVALIDPARAMS;
    auto dev = s_viewportDevice.find(addr);
    if (dev == s_viewportDevice.end()) return D3DERR_VIEWPORTHASNODEVICE;
    if (DeviceCreatedVersion(dev->second) > 1) {
        D3DDeviceState* state = D3DInternal::GetDeviceState(dev->second);
        InternalSurface* rt = state ? DDrawSurfaceInternal::GetSurface(state->renderTargetAddr) : nullptr;
        if (rt) {
            const uint64_t x = engine->Read32(data + 4), y = engine->Read32(data + 8);
            const uint64_t w = engine->Read32(data + 12), h = engine->Read32(data + 16);
            if (x + w > rt->width || y + h > rt->height) return DDERR_INVALIDPARAMS;
        }
    }
    return DD_OK;
}

static int __stdcall D3DViewport_SetViewport(void* self, void* data) {
    if (!data || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    Guest* engine = Host::GetEngine();
    uint32_t addr = (uint32_t)(uintptr_t)self;
    if (int hr = ValidateViewportRect(addr, (uint32_t)(uintptr_t)data)) return hr;
    uint32_t dwSize = engine->Read32((uint32_t)(uintptr_t)data);
    auto& buf = s_viewportData[addr];
    buf.resize(dwSize);
    uint8_t* src = engine->GetPointer((uint32_t)(uintptr_t)data);
    if (src) std::memcpy(buf.data(), src, dwSize);
    s_viewportKind[addr] = 1;
    ApplyLegacyViewportToDevice(addr, false);
    return 0;
}

// TransformVertices — implemented next to the device's matrix state (d3ddev_v1.cpp)
static int __stdcall D3DViewport_TransformVertices(void* self, uint32_t count, void* data, uint32_t flags, uint32_t* offscreen) {
    return LegacyTransformVertices((uint32_t)(uintptr_t)self, count, (uint32_t)(uintptr_t)data, flags,
                                   (uint32_t)(uintptr_t)offscreen);
}

// LightElements — per MSDN: "not currently implemented"
static int __stdcall D3DViewport_LightElements(void* self, uint32_t count, void* data) {
    return DDERR_UNSUPPORTED;
}

static int __stdcall D3DViewport_SetBackground(void* self, uint32_t hMat) {
    s_viewportBackground[(uint32_t)(uintptr_t)self] = hMat;
    return 0;
}

static int __stdcall D3DViewport_GetBackground(void* self, uint32_t* material, uint32_t* valid) {
    if (!material || !valid || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    auto it = s_viewportBackground.find((uint32_t)(uintptr_t)self);
    bool have = it != s_viewportBackground.end();
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)material, have ? it->second : 0);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)valid, have ? 1 : 0);
    return 0;
}

static int __stdcall D3DViewport_SetBackgroundDepth(void* self, void* surface) {
    return 0;
}

static int __stdcall D3DViewport_GetBackgroundDepth(void* self, void** surface, uint32_t* valid) {
    if (!surface || !valid || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)surface, 0);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)valid, 0);
    return 0;
}

// Clear — D3DCLEAR_TARGET uses the background material, D3DCLEAR_ZBUFFER clears to 1.0
static int __stdcall D3DViewport_Clear(void* self, uint32_t count, void* rects, uint32_t flags) {
    return ViewportClear((uint32_t)(uintptr_t)self, count, (uint32_t)(uintptr_t)rects, flags & 0x3, false, 0, 1.0f);
}

static int __stdcall D3DViewport_AddLight(void* self, void* light) {
    if (!light) return DDERR_INVALIDPARAMS;
    uint32_t vp = (uint32_t)(uintptr_t)self;
    uint32_t la = (uint32_t)(uintptr_t)light;
    auto& v = s_viewportLights[vp];
    if (std::find(v.begin(), v.end(), la) == v.end()) {
        v.push_back(la);
        D3DLightAddRef(la);
    }
    return 0;
}

static int __stdcall D3DViewport_DeleteLight(void* self, void* light) {
    uint32_t vp = (uint32_t)(uintptr_t)self;
    uint32_t la = (uint32_t)(uintptr_t)light;
    auto it = s_viewportLights.find(vp);
    if (it != s_viewportLights.end()) {
        auto& v = it->second;
        auto pos = std::find(v.begin(), v.end(), la);
        if (pos != v.end()) {
            v.erase(pos);
            D3DLightRelease(la);
        }
    }
    return 0;
}

static int __stdcall D3DViewport_NextLight(void* self, void* ref, void** light, uint32_t flags) {
    if (!light || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    uint32_t vp = (uint32_t)(uintptr_t)self;
    auto it = s_viewportLights.find(vp);
    if (it == s_viewportLights.end() || it->second.empty()) {
        Host::GetEngine()->Write32((uint32_t)(uintptr_t)light, 0);
        return DDERR_INVALIDPARAMS;
    }
    // Simple: return first light, ignore ref/flags
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)light, it->second[0]);
    D3DLightAddRef(it->second[0]);
    return 0;
}

// --- IDirect3DViewport2 methods (slots 16-17) ---

// GetViewport2 — returns D3DVIEWPORT2 (clip-space based) from stored D3DVIEWPORT1 data
static int __stdcall D3DViewport_GetViewport2(void* self, void* data) {
    if (!data || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    Guest* engine = Host::GetEngine();
    uint32_t addr = (uint32_t)(uintptr_t)self;
    // D3DVIEWPORT2 dwSize is first field
    uint32_t reqSize = engine->Read32((uint32_t)(uintptr_t)data);
    if (reqSize != 44) return DDERR_INVALIDPARAMS;
    auto it = s_viewportData.find(addr);
    if (it == s_viewportData.end()) return D3DERR_VIEWPORTDATANOTSET;
    // Try to fill from stored data (may be D3DVIEWPORT1 or D3DVIEWPORT2)
    uint8_t* dst = engine->GetPointer((uint32_t)(uintptr_t)data);
    if (!dst) return DDERR_INVALIDPARAMS;
    uint32_t copySize = (uint32_t)it->second.size();
    if (copySize > reqSize) copySize = reqSize;
    std::memcpy(dst, it->second.data(), copySize);
    if (s_viewportKind[addr] != 2 && copySize >= 44) {
        auto readU32 = [&](size_t off) { uint32_t v; std::memcpy(&v, it->second.data() + off, 4); return v; };
        auto readF32 = [&](size_t off) { float v; std::memcpy(&v, it->second.data() + off, 4); return v; };
        auto writeF32 = [&](size_t off, float v) { std::memcpy(dst + off, &v, 4); };
        // D3DVIEWPORT scale as D3DVIEWPORT2 clip space: clip size = size / scale,
        // clip X = -width / (2 * scaleX), clip Y = height / (2 * scaleY); a zero
        // scale gives zeros (d3d ViewportTest).
        float sx = readF32(20), sy = readF32(24);
        float w = (float)readU32(12), h = (float)readU32(16);
        writeF32(20, sx != 0.0f ? -w / (2.0f * sx) : 0.0f);
        writeF32(24, sy != 0.0f ? h / (2.0f * sy) : 0.0f);
        writeF32(28, sx != 0.0f ? (w / sx) : 0.0f);
        writeF32(32, sy != 0.0f ? (h / sy) : 0.0f);
        writeF32(36, 0.0f);
        writeF32(40, 1.0f);
    }
    return 0;
}

// SetViewport2 — stores D3DVIEWPORT2 struct (same storage as SetViewport)
static int __stdcall D3DViewport_SetViewport2(void* self, void* data) {
    if (!data || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    Guest* engine = Host::GetEngine();
    uint32_t addr = (uint32_t)(uintptr_t)self;
    if (int hr = ValidateViewportRect(addr, (uint32_t)(uintptr_t)data)) return hr;
    uint32_t dwSize = engine->Read32((uint32_t)(uintptr_t)data);
    auto& buf = s_viewportData[addr];
    buf.resize(dwSize);
    uint8_t* src = engine->GetPointer((uint32_t)(uintptr_t)data);
    if (src) std::memcpy(buf.data(), src, dwSize);
    s_viewportKind[addr] = 2;
    ApplyLegacyViewportToDevice(addr, false);
    return 0;
}

// --- IDirect3DViewport3 methods (slots 18-20) ---

static int __stdcall D3DViewport_SetBackgroundDepth2(void* self, void* surface) {
    return 0; // stub
}

static int __stdcall D3DViewport_GetBackgroundDepth2(void* self, void** surface, uint32_t* valid) {
    if (surface && Host::GetEngine())
        Host::GetEngine()->Write32((uint32_t)(uintptr_t)surface, 0);
    if (valid && Host::GetEngine())
        Host::GetEngine()->Write32((uint32_t)(uintptr_t)valid, 0);
    return 0;
}

// Clear2 — extended clear with color/z/stencil params; forward to D3D7 Clear if possible
// dvZ arrives as the raw 4 guest bytes: host stubs are called with integer-register
// arguments, so a `float` parameter would be read from XMM0 instead (garbage, usually
// 0.0 -> clearing depth to "nearest" hid every model in Revenant).
static int __stdcall D3DViewport_Clear2(void* self, uint32_t count, void* rects, uint32_t flags, uint32_t color, uint32_t depthBits, uint32_t stencil) {
    float depth;
    std::memcpy(&depth, &depthBits, sizeof(depth));
    LOG_INFO << "[D3DViewport] Clear2 count=" << count << " flags=0x" << std::hex << flags << std::dec
             << " z=" << depth << std::endl;
    return ViewportClear((uint32_t)(uintptr_t)self, count, (uint32_t)(uintptr_t)rects, flags, true, color, depth);
}

// --- Device viewport lists and the current viewport ---
static std::map<uint32_t, std::vector<uint32_t>> s_deviceViewports; // D3D7 device -> viewports, added order
static std::map<uint32_t, uint32_t> s_currentViewport;              // D3D7 device -> current viewport

static bool InDeviceList(uint32_t dev, uint32_t vp) {
    auto it = s_deviceViewports.find(dev);
    return it != s_deviceViewports.end() && std::find(it->second.begin(), it->second.end(), vp) != it->second.end();
}

int DeviceAddViewport(uint32_t dev, uint32_t vp) {
    if (!dev || !vp) return DDERR_INVALIDPARAMS;
    if (!InDeviceList(dev, vp)) s_deviceViewports[dev].push_back(vp);
    LinkViewportToDevice(vp, dev); // AddViewport's reference
    return D3D_OK;
}

int DeviceDeleteViewport(uint32_t dev, uint32_t vp, int deviceVersion) {
    if (!vp || !InDeviceList(dev, vp)) return DDERR_INVALIDPARAMS;
    auto& list = s_deviceViewports[dev];
    list.erase(std::find(list.begin(), list.end(), vp));
    auto cur = s_currentViewport.find(dev);
    if (cur != s_currentViewport.end() && cur->second == vp) {
        // Device3 drops SetCurrentViewport's reference; Device2 leaks it.
        s_currentViewport.erase(cur);
        if (deviceVersion >= 3) D3DViewport_Release((void*)(uintptr_t)vp);
    }
    UnlinkViewportFromDevice(vp); // AddViewport's reference
    return D3D_OK;
}

int DeviceNextViewport(uint32_t dev, uint32_t ref, uint32_t outAddr, uint32_t flags) {
    Guest* engine = Host::GetEngine();
    if (!engine || !outAddr) return DDERR_INVALIDPARAMS;
    engine->Write32(outAddr, 0);
    auto it = s_deviceViewports.find(dev);
    if (it == s_deviceViewports.end() || it->second.empty()) return D3D_OK;
    const auto& list = it->second;
    uint32_t next = 0;
    if (flags == 2) next = list.front();          // D3DNEXT_HEAD
    else if (flags == 4) next = list.back();      // D3DNEXT_TAIL
    else if (flags == 1) {                        // D3DNEXT_NEXT
        auto pos = std::find(list.begin(), list.end(), ref);
        if (pos == list.end()) return DDERR_INVALIDPARAMS;
        if (++pos != list.end()) next = *pos;
    } else {
        return DDERR_INVALIDPARAMS;
    }
    engine->Write32(outAddr, next);
    return D3D_OK;
}

int DeviceSetCurrentViewport(uint32_t dev, uint32_t vp) {
    // Only a viewport added to this device, never NULL.
    if (!vp || !InDeviceList(dev, vp)) return DDERR_INVALIDPARAMS;
    auto cur = s_currentViewport.find(dev);
    const uint32_t old = cur != s_currentViewport.end() ? cur->second : 0;
    if (old != vp) {
        D3DViewport_AddRef((void*)(uintptr_t)vp);
        s_currentViewport[dev] = vp;
        if (old) D3DViewport_Release((void*)(uintptr_t)old);
    }
    ApplyLegacyViewportToDevice(vp, true);
    return D3D_OK;
}

int DeviceGetCurrentViewport(uint32_t dev, uint32_t outAddr) {
    auto cur = s_currentViewport.find(dev);
    if (cur == s_currentViewport.end()) return D3DERR_NOCURRENTVIEWPORT; // out untouched
    Guest* engine = Host::GetEngine();
    if (!engine || !outAddr) return DDERR_INVALIDPARAMS;
    D3DViewport_AddRef((void*)(uintptr_t)cur->second);
    engine->Write32(outAddr, cur->second);
    return D3D_OK;
}

void DeviceReleaseViewports(uint32_t dev, int createdVersion) {
    auto cur = s_currentViewport.find(dev);
    if (cur != s_currentViewport.end()) {
        const uint32_t vp = cur->second;
        s_currentViewport.erase(cur);
        if (createdVersion >= 3) D3DViewport_Release((void*)(uintptr_t)vp);
    }
    auto it = s_deviceViewports.find(dev);
    if (it == s_deviceViewports.end()) return;
    const std::vector<uint32_t> list = it->second;
    s_deviceViewports.erase(it);
    for (uint32_t vp : list) UnlinkViewportFromDevice(vp);
}

void CreateIDirect3DViewport(uint32_t objAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;
    s_viewportRefs[objAddr] = 1;
    // IDirect3DViewport3 has 21 methods:
    //   0-2:  IUnknown
    //   3-15: IDirect3DViewport (13 methods)
    //   16-17: IDirect3DViewport2 (GetViewport2, SetViewport2)
    //   18-20: IDirect3DViewport3 (SetBackgroundDepth2, GetBackgroundDepth2, Clear2)
    uint32_t vtable = Host::AllocateGuest(21 * 4);
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3d_viewport", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };
    reg(0,  "QueryInterface",        D3DViewport_QueryInterface,        3);
    reg(1,  "AddRef",                D3DViewport_AddRef,                1);
    reg(2,  "Release",               D3DViewport_Release,               1);
    reg(3,  "Initialize",            D3DViewport_Initialize,            2);
    reg(4,  "GetViewport",           D3DViewport_GetViewport,           2);
    reg(5,  "SetViewport",           D3DViewport_SetViewport,           2);
    reg(6,  "TransformVertices",     D3DViewport_TransformVertices,     5);
    reg(7,  "LightElements",         D3DViewport_LightElements,         3);
    reg(8,  "SetBackground",         D3DViewport_SetBackground,         2);
    reg(9,  "GetBackground",         D3DViewport_GetBackground,         3);
    reg(10, "SetBackgroundDepth",    D3DViewport_SetBackgroundDepth,    2);
    reg(11, "GetBackgroundDepth",    D3DViewport_GetBackgroundDepth,    3);
    reg(12, "Clear",                 D3DViewport_Clear,                 4);
    reg(13, "AddLight",              D3DViewport_AddLight,              2);
    reg(14, "DeleteLight",           D3DViewport_DeleteLight,           2);
    reg(15, "NextLight",             D3DViewport_NextLight,             4);
    // IDirect3DViewport2
    reg(16, "GetViewport2",          D3DViewport_GetViewport2,          2);
    reg(17, "SetViewport2",          D3DViewport_SetViewport2,          2);
    // IDirect3DViewport3
    reg(18, "SetBackgroundDepth2",   D3DViewport_SetBackgroundDepth2,   2);
    reg(19, "GetBackgroundDepth2",   D3DViewport_GetBackgroundDepth2,   3);
    reg(20, "Clear2",                D3DViewport_Clear2,                7);
    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
