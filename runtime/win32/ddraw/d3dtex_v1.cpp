#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "host.h"
#include "diagnostics/log.h"
#include <iostream>
#include <map>
#include <mutex>
#include "ddraw_errors.h"

namespace DDraw {

// --- IDirect3DTexture v1 COM Implementation ---

static int __stdcall D3DTex1_QueryInterface(void* self, void* riid, void** ppvObj) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 0x80004005; // E_FAIL
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return Host::MyDDS_QueryInterface((void*)(uintptr_t)surfAddr, riid, ppvObj);
}

static uint32_t __stdcall D3DTex1_AddRef(void* self) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 1;
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return Host::MyDD_AddRef((void*)(uintptr_t)surfAddr);
}

static uint32_t __stdcall D3DTex1_Release(void* self) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 1;
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return Host::MyDD_Release((void*)(uintptr_t)surfAddr);
}

static int __stdcall D3DTex1_Initialize(void* self, void* lpD3DDevice, void* lpDDrawSurface) {
    LOG_INFO << "[D3DTex1] Initialize" << std::endl;
    return 0; // D3D_OK
}

// DX3 texture handles. A handle starts out as the texture's surface address;
// IDirect3DDevice::SwapTextureHandles exchanges two textures' handles, so a handle
// already baked into execute buffers then draws the other surface. d3drm reloads a
// texture (LEGO Island's minifig faces) by building a new surface and swapping it in.
static std::mutex s_texHandleMutex;
static std::map<uint32_t, uint32_t> s_texHandle;    // IDirect3DTexture -> handle
static std::map<uint32_t, uint32_t> s_handleSurface; // handle -> surface, when remapped

// Guest dword the inline SetRenderState(TEXTUREHANDLE) stub checks: non-zero once any
// handle has been remapped, after which handles are no longer the surface address
// and the host must resolve them.
static uint32_t s_remapFlagGuest = 0;
uint32_t LegacyTextureHandleRemapFlagAddr() {
    if (!s_remapFlagGuest && Host::GetEngine()) {
        s_remapFlagGuest = Host::AllocateGuest(4);
        if (s_remapFlagGuest) Host::GetEngine()->Write32(s_remapFlagGuest, 0);
    }
    return s_remapFlagGuest;
}

static uint32_t HandleOfTexture(uint32_t tex) {
    auto it = s_texHandle.find(tex);
    if (it != s_texHandle.end()) return it->second;
    Guest* engine = Host::GetEngine();
    return engine ? engine->Read32(tex + 4) : 0;
}

static uint32_t SurfaceOfHandleLocked(uint32_t handle) {
    auto it = s_handleSurface.find(handle);
    return it != s_handleSurface.end() ? it->second : handle;
}

uint32_t ResolveLegacyTextureHandle(uint32_t handle) {
    if (!handle) return 0;
    std::lock_guard<std::mutex> lock(s_texHandleMutex);
    return SurfaceOfHandleLocked(handle);
}

int SwapLegacyTextureHandles(uint32_t tex1, uint32_t tex2) {
    if (!tex1 || !tex2) return DDERR_INVALIDPARAMS;
    std::lock_guard<std::mutex> lock(s_texHandleMutex);
    if (uint32_t flag = LegacyTextureHandleRemapFlagAddr()) Host::GetEngine()->Write32(flag, 1);
    const uint32_t h1 = HandleOfTexture(tex1), h2 = HandleOfTexture(tex2);
    const uint32_t s1 = SurfaceOfHandleLocked(h1), s2 = SurfaceOfHandleLocked(h2);
    s_texHandle[tex1] = h2;
    s_texHandle[tex2] = h1;
    s_handleSurface[h2] = s1;
    s_handleSurface[h1] = s2;
    return 0;
}

static int __stdcall D3DTex1_GetHandle(void* self, void* lpD3DDevice, void* lpD3DTextureHandle) {
    Guest* engine = Host::GetEngine();
    if (!engine || !lpD3DTextureHandle) return 0x80004005; // E_FAIL
    uint32_t surfAddr;
    {
        std::lock_guard<std::mutex> lock(s_texHandleMutex);
        surfAddr = HandleOfTexture((uint32_t)(uintptr_t)self);
    }
    engine->Write32((uint32_t)(uintptr_t)lpD3DTextureHandle, surfAddr);
    LOG_INFO << "[D3DTex1] GetHandle returning surface 0x" << std::hex << surfAddr << " as texture handle" << std::dec << std::endl;
    return 0; // D3D_OK
}

static int __stdcall D3DTex1_PaletteChanged(void* self, uint32_t dwStart, uint32_t dwCount) {
    LOG_INFO << "[D3DTex1] PaletteChanged" << std::endl;
    return 0; // D3D_OK
}

static int __stdcall D3DTex1_Load(void* self, void* lpD3DTexture) {
    LOG_INFO << "[D3DTex1] Load self=" << self << " src=" << lpD3DTexture << std::endl;
    Guest* engine = Host::GetEngine();
    if (!engine || !self || !lpD3DTexture) return 0x80004005; // E_FAIL

    uint32_t dstSurfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    uint32_t srcSurfAddr = engine->Read32((uint32_t)(uintptr_t)lpD3DTexture + 4);

    return DDrawSurfaceInternal::LoadTexture(dstSurfAddr, srcSurfAddr);
}

static int __stdcall D3DTex1_Unload(void* self) {
    LOG_INFO << "[D3DTex1] Unload" << std::endl;
    return 0; // D3D_OK
}

void CreateIDirect3DTexture(uint32_t wrapperAddr, uint32_t ddsAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    LOG_INFO << "[D3D] Creating IDirect3DTexture v1 wrapper at 0x" << std::hex << wrapperAddr << " for surface 0x" << ddsAddr << std::dec << std::endl;

    uint32_t vtable = Host::AllocateGuest(8 * 4);
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3dtex_v1", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0, "QueryInterface", D3DTex1_QueryInterface, 3);
    reg(1, "AddRef",         D3DTex1_AddRef,         1);
    reg(2, "Release",        D3DTex1_Release,        1);
    reg(3, "Initialize",     D3DTex1_Initialize,     3);
    reg(4, "GetHandle",      D3DTex1_GetHandle,      3);
    reg(5, "PaletteChanged", D3DTex1_PaletteChanged, 3);
    reg(6, "Load",           D3DTex1_Load,           2);
    reg(7, "Unload",         D3DTex1_Unload,         1);

    engine->Write32(wrapperAddr, vtable);
    engine->Write32(wrapperAddr + 4, ddsAddr);
}

} // namespace DDraw
