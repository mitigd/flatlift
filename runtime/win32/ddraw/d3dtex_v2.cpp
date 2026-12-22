#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "host.h"
#include "diagnostics/log.h"
#include <iostream>

namespace DDraw {

// --- IDirect3DTexture v2 COM Implementation ---

static int __stdcall D3DTex2_QueryInterface(void* self, void* riid, void** ppvObj) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 0x80004005; // E_FAIL
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return Host::MyDDS_QueryInterface((void*)(uintptr_t)surfAddr, riid, ppvObj);
}

static uint32_t __stdcall D3DTex2_AddRef(void* self) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 1;
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return Host::MyDD_AddRef((void*)(uintptr_t)surfAddr);
}

static uint32_t __stdcall D3DTex2_Release(void* self) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 1;
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return Host::MyDD_Release((void*)(uintptr_t)surfAddr);
}

static int __stdcall D3DTex2_GetHandle(void* self, void* lpD3DDevice2, void* lpD3DTextureHandle) {
    Guest* engine = Host::GetEngine();
    if (!engine || !lpD3DTextureHandle) return 0x80004005; // E_FAIL
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    engine->Write32((uint32_t)(uintptr_t)lpD3DTextureHandle, surfAddr);
    LOG_INFO << "[D3DTex2] GetHandle returning surface 0x" << std::hex << surfAddr << " as texture handle" << std::dec << std::endl;
    return 0; // D3D_OK
}

static int __stdcall D3DTex2_PaletteChanged(void* self, uint32_t dwStart, uint32_t dwCount) {
    LOG_INFO << "[D3DTex2] PaletteChanged" << std::endl;
    return 0; // D3D_OK
}

static int __stdcall D3DTex2_Load(void* self, void* lpD3DTexture2) {
    LOG_INFO << "[D3DTex2] Load self=" << self << " src=" << lpD3DTexture2 << std::endl;
    Guest* engine = Host::GetEngine();
    if (!engine || !self || !lpD3DTexture2) return 0x80004005; // E_FAIL

    uint32_t dstSurfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    uint32_t srcSurfAddr = engine->Read32((uint32_t)(uintptr_t)lpD3DTexture2 + 4);

    return DDrawSurfaceInternal::LoadTexture(dstSurfAddr, srcSurfAddr);
}

// One shared vtable: the methods are stateless (surface lives at +4), and
// registering per wrapper leaked 6 trap slots for every texture QI. The Device3
// SetTexture thunk recognises a wrapper by it.
uint32_t D3DTexture2Vtable() {
    Guest* engine = Host::GetEngine();
    if (!engine) return 0;
    static uint32_t vtable = 0;
    if (!vtable) {
        vtable = Host::AllocateGuest(6 * 4);
        auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
            uint32_t guestAddr = engine->RegisterStub("d3dtex_v2", name, hostStub, args);
            engine->Write32(vtable + (idx * 4), guestAddr);
        };

        reg(0, "QueryInterface", D3DTex2_QueryInterface, 3);
        reg(1, "AddRef",         D3DTex2_AddRef,         1);
        reg(2, "Release",        D3DTex2_Release,        1);
        reg(3, "GetHandle",      D3DTex2_GetHandle,      3);
        reg(4, "PaletteChanged", D3DTex2_PaletteChanged, 3);
        reg(5, "Load",           D3DTex2_Load,           2);
    }
    return vtable;
}

void CreateIDirect3DTexture2(uint32_t wrapperAddr, uint32_t ddsAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    LOG_INFO << "[D3D] Creating IDirect3DTexture v2 wrapper at 0x" << std::hex << wrapperAddr << " for surface 0x" << ddsAddr << std::dec << std::endl;

    const uint32_t vtable = D3DTexture2Vtable();
    engine->Write32(wrapperAddr, vtable);
    engine->Write32(wrapperAddr + 4, ddsAddr);
}

} // namespace DDraw
