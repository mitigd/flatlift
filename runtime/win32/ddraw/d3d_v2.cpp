#include "ddraw_interfaces.h"
#include "d3d_internal.h"
#include "ddraw_internal.h"
#include "host.h"
#include "diagnostics/log.h"
#include <cstring>

namespace DDraw {

// --- IDirect3D2 Implementation ---

static int __stdcall D3D2_QueryInterface(void* self, void* riid, void** ppvObj) {
    return D3DQueryInterface(self, riid, ppvObj);
}

static uint32_t __stdcall D3D2_AddRef(void* self) {
    return Host::MyDD_AddRef(self);
}

static uint32_t __stdcall D3D2_Release(void* self) {
    return Host::MyDD_Release(self);
}

static int __stdcall D3D2_EnumDevices(void* self, void* lpCallback, void* lpContext) {
    LOG_INFO << "[D3D2] EnumDevices" << std::endl;
    return D3DInternal::LegacyEnumDevices(2, (uint32_t)(uintptr_t)lpCallback, (uint32_t)(uintptr_t)lpContext);
}

static int __stdcall D3D2_CreateLight(void* self, void** ppLight, void* pUnk) {
    if (!ppLight || !Host::GetEngine()) return 0x80004005;
    uint32_t obj = Host::AllocateGuest(4);
    CreateIDirect3DLight(obj);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppLight, obj);
    return 0;
}

static int __stdcall D3D2_CreateMaterial(void* self, void** ppMat, void* pUnk) {
    if (!ppMat || !Host::GetEngine()) return 0x80004005;
    uint32_t obj = Host::AllocateGuest(4);
    CreateIDirect3DMaterial(obj, 2);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppMat, obj);
    return 0;
}

static int __stdcall D3D2_CreateViewport(void* self, void** ppVP, void* pUnk) {
    if (!ppVP || !Host::GetEngine()) return 0x80004005;
    uint32_t obj = Host::AllocateGuest(4);
    CreateIDirect3DViewport(obj);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppVP, obj);
    return 0;
}

static int __stdcall D3D2_FindDevice(void* self, void* pSearch, void* pResult) {
    LOG_INFO << "[D3D2] FindDevice" << std::endl;
    return D3DInternal::FindDevice((uint32_t)(uintptr_t)pSearch, (uint32_t)(uintptr_t)pResult, 2);
}

// IDirect3D2::CreateDevice(REFCLSID, LPDIRECTDRAWSURFACE, LPDIRECT3DDEVICE2*)
static int __stdcall D3D2_CreateDevice(void* self, void* rclsid, void* lpDDS, void** lplpDevice) {
    LOG_INFO << "[D3D2] CreateDevice" << std::endl;
    Guest* engine = Host::GetEngine();
    if (!engine || !lplpDevice) return 0x80004005;

    // Create internal D3D7 device (real Vulkan resources + state tracking)
    uint32_t d3d7DevAddr = 0;
    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    int res = D3DInternal::CreateDevice((uint32_t)(uintptr_t)rclsid, (uint32_t)(uintptr_t)lpDDS, d3d7DevAddr, selfAddr, 2);
    if (res != 0 || d3d7DevAddr == 0) {
        LOG_INFO << "[D3D2] CreateDevice — D3D7 device creation failed, creating stub device" << std::endl;
        // Fallback: create stub device without D3D7 link
        uint32_t devObj = Host::AllocateGuest(24);
        CreateIDirect3DDeviceV2(devObj, 0);
        engine->Write32((uint32_t)(uintptr_t)lplpDevice, devObj);
        return res;
    }

    // Set up D3D7 vtable on the device
    CreateIDirect3DDeviceV7(d3d7DevAddr);
    RegisterDeviceIdentity(d3d7DevAddr, 2, 0);

    // Create Device2 wrapper (24 bytes for vtable, D3D7 dev, viewport, clip status, etc.)
    uint32_t devObj = Host::AllocateGuest(24);
    CreateIDirect3DDeviceV2(devObj, d3d7DevAddr);
    engine->Write32((uint32_t)(uintptr_t)lplpDevice, devObj);

    LOG_INFO << "[D3D2] CreateDevice — Device2 at 0x" << std::hex << devObj << " linked to D3D7 at 0x" << d3d7DevAddr << std::dec << std::endl;
    return 0; // DD_OK
}

// IDirect3D2 vtable — 9 methods (DirectX 5 SDK)
void CreateIDirect3DV2(uint32_t objAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    LOG_INFO << "[D3D] Creating IDirect3D2 at 0x" << std::hex << objAddr << std::dec << std::endl;

    uint32_t vtable = Host::AllocateGuest(9 * 4);

    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3d_v2", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0, "QueryInterface", D3D2_QueryInterface, 3);
    reg(1, "AddRef",         D3D2_AddRef,         1);
    reg(2, "Release",        D3D2_Release,        1);
    reg(3, "EnumDevices",    D3D2_EnumDevices,    3);
    reg(4, "CreateLight",    D3D2_CreateLight,    3);
    reg(5, "CreateMaterial", D3D2_CreateMaterial, 3);
    reg(6, "CreateViewport", D3D2_CreateViewport, 3);
    reg(7, "FindDevice",     D3D2_FindDevice,     3);
    reg(8, "CreateDevice",   D3D2_CreateDevice,   4);

    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
