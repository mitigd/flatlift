#include "ddraw_interfaces.h"
#include "d3d_internal.h"
#include "ddraw_internal.h"
#include "host.h"
#include "diagnostics/log.h"
#include <cstring>

namespace DDraw {

// --- IDirect3D3 Implementation ---

static int __stdcall D3D3_QueryInterface(void* self, void* riid, void** ppvObj) {
    return D3DQueryInterface(self, riid, ppvObj);
}

static uint32_t __stdcall D3D3_AddRef(void* self) {
    return Host::MyDD_AddRef(self);
}

static uint32_t __stdcall D3D3_Release(void* self) {
    return Host::MyDD_Release(self);
}

static int __stdcall D3D3_EnumDevices(void* self, void* lpCallback, void* lpContext) {
    LOG_INFO << "[D3D3] EnumDevices" << std::endl;
    return D3DInternal::LegacyEnumDevices(3, (uint32_t)(uintptr_t)lpCallback, (uint32_t)(uintptr_t)lpContext);
}

static int __stdcall D3D3_CreateLight(void* self, void** ppLight, void* pUnk) {
    if (!ppLight || !Host::GetEngine()) return 0x80004005;
    uint32_t obj = Host::AllocateGuest(4);
    CreateIDirect3DLight(obj);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppLight, obj);
    return 0;
}

static int __stdcall D3D3_CreateMaterial(void* self, void** ppMat, void* pUnk) {
    if (!ppMat || !Host::GetEngine()) return 0x80004005;
    uint32_t obj = Host::AllocateGuest(4);
    CreateIDirect3DMaterial(obj, 3);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppMat, obj);
    return 0;
}

static int __stdcall D3D3_CreateViewport(void* self, void** ppVP, void* pUnk) {
    if (!ppVP || !Host::GetEngine()) return 0x80004005;
    uint32_t obj = Host::AllocateGuest(4);
    CreateIDirect3DViewport(obj);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppVP, obj);
    return 0;
}

static int __stdcall D3D3_FindDevice(void* self, void* pSearch, void* pResult) {
    LOG_INFO << "[D3D3] FindDevice" << std::endl;
    return D3DInternal::FindDevice((uint32_t)(uintptr_t)pSearch, (uint32_t)(uintptr_t)pResult, 3);
}

// IDirect3D3::CreateDevice(REFCLSID, LPDIRECTDRAWSURFACE4, LPDIRECT3DDEVICE3*, IUnknown*)
static int __stdcall D3D3_CreateDevice(void* self, void* rclsid, void* lpDDS, void** lplpDevice, void* pUnk) {
    LOG_INFO << "[D3D3] CreateDevice" << std::endl;
    Guest* engine = Host::GetEngine();
    if (!engine || !lplpDevice) return 0x80004005;

    // Create internal D3D7 device (real Vulkan resources + state tracking)
    uint32_t d3d7DevAddr = 0;
    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    int res = D3DInternal::CreateDevice((uint32_t)(uintptr_t)rclsid, (uint32_t)(uintptr_t)lpDDS, d3d7DevAddr, selfAddr, 3);
    if (res != 0 || d3d7DevAddr == 0) {
        LOG_INFO << "[D3D3] CreateDevice — D3D7 device creation failed, creating stub device" << std::endl;
        uint32_t devObj = Host::AllocateGuest(24);
        CreateIDirect3DDeviceV3(devObj, 0);
        engine->Write32((uint32_t)(uintptr_t)lplpDevice, devObj);
        return res;
    }

    // Set up D3D7 vtable on the internal device
    CreateIDirect3DDeviceV7(d3d7DevAddr);
    RegisterDeviceIdentity(d3d7DevAddr, 3, 0);

    // Create Device3 wrapper (24 bytes for vtable, D3D7 dev, viewport, clip status, etc.)
    uint32_t devObj = Host::AllocateGuest(24);
    CreateIDirect3DDeviceV3(devObj, d3d7DevAddr);
    engine->Write32((uint32_t)(uintptr_t)lplpDevice, devObj);

    LOG_INFO << "[D3D3] CreateDevice — Device3 at 0x" << std::hex << devObj << " linked to D3D7 at 0x" << d3d7DevAddr << std::dec << std::endl;
    return 0; // DD_OK
}

// Unlike IDirect3D7, IDirect3D3 includes the outer IUnknown argument.
static int __stdcall D3D3_CreateVertexBuffer(void* self, void* lpVBDesc, void** lplpD3DVB, uint32_t dwFlags, void* pUnk) {
    LOG_INFO << "[D3D3] CreateVertexBuffer" << std::endl;
    Guest* engine = Host::GetEngine();
    if (!engine || !lplpD3DVB) return 0x80004005;
    if (pUnk) return 0x80040110; // CLASS_E_NOAGGREGATION
    uint32_t vbObj = 0;
    int res = D3DInternal::CreateVertexBuffer((uint32_t)(uintptr_t)lpVBDesc, vbObj);
    if (res == 0) {
        RegisterVertexBuffer(vbObj, 1, (uint32_t)(uintptr_t)self);
        engine->Write32((uint32_t)(uintptr_t)lplpD3DVB, vbObj);
    }
    return res;
}

static int __stdcall D3D3_EnumZBufferFormats(void* self, void* riidDevice, void* lpCallback, void* lpContext) {
    LOG_DEBUG << "[D3D3] EnumZBufferFormats" << std::endl;
    if (!lpCallback || !Host::GetEngine()) return 0;

    Guest* engine = Host::GetEngine();
    uint32_t cbAddr = (uint32_t)(uintptr_t)lpCallback;
    uint32_t ctxAddr = (uint32_t)(uintptr_t)lpContext;
    uint32_t pfAddr = Host::AllocateGuest(32);

    auto writePF = [&](uint32_t depth, uint32_t zMask) {
        engine->Write32(pfAddr + 0, 32);    // dwSize
        engine->Write32(pfAddr + 4, 0x00000400); // DDPF_ZBUFFER only (titles compare == 0x400)
        engine->Write32(pfAddr + 8, 0);     // dwFourCC
        engine->Write32(pfAddr + 12, depth);// dwZBufferBitDepth
        engine->Write32(pfAddr + 16, 0);    // dwStencilBitDepth
        engine->Write32(pfAddr + 20, zMask);// dwZBitMask
        engine->Write32(pfAddr + 24, 0);
        engine->Write32(pfAddr + 28, zMask);// dwRGBZBitMask
    };

    struct ZFmt { uint32_t depth; uint32_t zMask; };
    ZFmt fmts[] = { {16, 0x0000FFFF}, {24, 0x00FFFFFF}, {32, 0xFFFFFFFF} };
    for (const auto& f : fmts) {
        writePF(f.depth, f.zMask);
        std::vector<uint32_t> args = { pfAddr, ctxAddr };
        if (engine->InvokeGuest(cbAddr, args) == 0) break; // DDENUMRET_CANCEL
    }
    return 0;
}

static int __stdcall D3D3_EvictManagedTextures(void* self) {
    return 0;
}

// IDirect3D3 vtable — 12 methods (DirectX 6 SDK)
void CreateIDirect3DV3(uint32_t objAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    LOG_INFO << "[D3D] Creating IDirect3D3 at 0x" << std::hex << objAddr << std::dec << std::endl;

    uint32_t vtable = Host::AllocateGuest(12 * 4);

    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3d_v3", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0,  "QueryInterface",       D3D3_QueryInterface,       3);
    reg(1,  "AddRef",               D3D3_AddRef,               1);
    reg(2,  "Release",              D3D3_Release,              1);
    reg(3,  "EnumDevices",          D3D3_EnumDevices,          3);
    reg(4,  "CreateLight",          D3D3_CreateLight,          3);
    reg(5,  "CreateMaterial",       D3D3_CreateMaterial,       3);
    reg(6,  "CreateViewport",       D3D3_CreateViewport,       3);
    reg(7,  "FindDevice",           D3D3_FindDevice,           3);
    reg(8,  "CreateDevice",         D3D3_CreateDevice,         5);
    reg(9,  "CreateVertexBuffer",   D3D3_CreateVertexBuffer,   5);
    reg(10, "EnumZBufferFormats",   D3D3_EnumZBufferFormats,   4);
    reg(11, "EvictManagedTextures", D3D3_EvictManagedTextures, 1);

    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
