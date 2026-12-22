#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "host.h"
#include "diagnostics/log.h"
#include <iostream>

namespace DDraw {

// --- IDirect3DTexture v7 COM Implementation ---

static int __stdcall D3DTex7_QueryInterface(void* self, void* riid, void** ppvObj) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 0x80004005; // E_FAIL
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return Host::MyDDS_QueryInterface((void*)(uintptr_t)surfAddr, riid, ppvObj);
}

static uint32_t __stdcall D3DTex7_AddRef(void* self) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 1;
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return Host::MyDD_AddRef((void*)(uintptr_t)surfAddr);
}

static uint32_t __stdcall D3DTex7_Release(void* self) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 1;
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return Host::MyDD_Release((void*)(uintptr_t)surfAddr);
}

static int __stdcall D3DTex7_GetHandle(void* self, void* lpD3DDevice7, void* lpD3DTextureHandle) {
    Guest* engine = Host::GetEngine();
    if (!engine || !lpD3DTextureHandle) return 0x80004005; // E_FAIL
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    engine->Write32((uint32_t)(uintptr_t)lpD3DTextureHandle, surfAddr);
    LOG_INFO << "[D3DTex7] GetHandle returning surface 0x" << std::hex << surfAddr << " as texture handle" << std::dec << std::endl;
    return 0; // D3D_OK
}

void CreateIDirect3DTexture7(uint32_t wrapperAddr, uint32_t ddsAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    LOG_INFO << "[D3D] Creating IDirect3DTexture v7 wrapper at 0x" << std::hex << wrapperAddr << " for surface 0x" << ddsAddr << std::dec << std::endl;

    uint32_t vtable = Host::AllocateGuest(4 * 4);
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3dtex_v7", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0, "QueryInterface", D3DTex7_QueryInterface, 3);
    reg(1, "AddRef",         D3DTex7_AddRef,         1);
    reg(2, "Release",        D3DTex7_Release,        1);
    reg(3, "GetHandle",      D3DTex7_GetHandle,      3);

    engine->Write32(wrapperAddr, vtable);
    engine->Write32(wrapperAddr + 4, ddsAddr);
}

} // namespace DDraw
