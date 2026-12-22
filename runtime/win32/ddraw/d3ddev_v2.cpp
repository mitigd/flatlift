#include "ddraw_interfaces.h"
#include "d3d_internal.h"
#include "ddraw_internal.h"
#include "host.h"
#include "diagnostics/log.h"
#include <cstring>
#include <cstdlib>
#include "ddraw_errors.h"

namespace DDraw {

// --- IDirect3DDevice2 Implementation ---

static int __stdcall D3DDevice2_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DeviceQueryInterface(self, riid, ppvObj, 2);
}

static uint32_t __stdcall D3DDevice2_AddRef(void* self) {
    return DeviceAddRef(self, 2);
}

static uint32_t __stdcall D3DDevice2_Release(void* self) {
    return DeviceRelease(self, 2);
}

static int __stdcall D3DDevice2_SwapTextureHandles(void* self, void* tex1, void* tex2) {
    return 0;
}

static int __stdcall D3DDevice2_GetStats(void* self, void* stats) {
    if (stats && Host::GetEngine()) {
        uint32_t dwSize = Host::GetEngine()->Read32((uint32_t)(uintptr_t)stats);
        uint8_t* dst = Host::GetEngine()->GetPointer((uint32_t)(uintptr_t)stats);
        if (dst) std::memset(dst, 0, dwSize);
    }
    return 0;
}

static int __stdcall D3DDevice2_AddViewport(void* self, void* viewport) {
    LOG_INFO << "[D3DDevice2] AddViewport viewport=0x" << std::hex << (uintptr_t)viewport << std::dec << std::endl;
    return DeviceAddViewport(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)viewport);
}

static int __stdcall D3DDevice2_DeleteViewport(void* self, void* viewport) {
    LOG_INFO << "[D3DDevice2] DeleteViewport viewport=0x" << std::hex << (uintptr_t)viewport << std::dec << std::endl;
    return DeviceDeleteViewport(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)viewport, 2);
}

static int __stdcall D3DDevice2_NextViewport(void* self, void* ref, void** viewport, uint32_t flags) {
    return DeviceNextViewport(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)ref, (uint32_t)(uintptr_t)viewport, flags);
}

static int __stdcall D3DDevice2_SetCurrentViewport(void* self, void* pViewport) {
    return DeviceSetCurrentViewport(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)pViewport);
}

static int __stdcall D3DDevice2_GetCurrentViewport(void* self, void** ppViewport) {
    return DeviceGetCurrentViewport(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)ppViewport);
}

static int __stdcall D3DDevice2_GetLightState(void* self, uint32_t state, uint32_t* value) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (!d3d7Addr || !value) return DDERR_INVALIDPARAMS;
    switch (state) {
        case 1: // D3DLIGHTSTATE_MATERIAL
            return D3DInternal::GetLegacyMaterial(d3d7Addr, (uint32_t)(uintptr_t)value);
        case 2: // D3DLIGHTSTATE_AMBIENT
            return D3DInternal::GetRenderState(d3d7Addr, 139/*D3DRENDERSTATE_AMBIENT*/, (uint32_t)(uintptr_t)value);
        case 4: // D3DLIGHTSTATE_FOGMODE
            return D3DInternal::GetRenderState(d3d7Addr, 140/*D3DRENDERSTATE_FOGVERTEXMODE*/, (uint32_t)(uintptr_t)value);
        case 5: // D3DLIGHTSTATE_FOGSTART
            return D3DInternal::GetRenderState(d3d7Addr, 36/*D3DRENDERSTATE_FOGSTART*/, (uint32_t)(uintptr_t)value);
        case 6: // D3DLIGHTSTATE_FOGEND
            return D3DInternal::GetRenderState(d3d7Addr, 37/*D3DRENDERSTATE_FOGEND*/, (uint32_t)(uintptr_t)value);
        case 7: // D3DLIGHTSTATE_FOGDENSITY
            return D3DInternal::GetRenderState(d3d7Addr, 38/*D3DRENDERSTATE_FOGDENSITY*/, (uint32_t)(uintptr_t)value);
        case 8: // D3DLIGHTSTATE_COLORVERTEX
            return D3DInternal::GetRenderState(d3d7Addr, 141/*D3DRENDERSTATE_COLORVERTEX*/, (uint32_t)(uintptr_t)value);
        default:
            break;
    }
    return 0;
}

static int __stdcall D3DDevice2_SetLightState(void* self, uint32_t state, uint32_t value) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (!d3d7Addr) return DDERR_INVALIDOBJECT;
    switch (state) {
        case 1: // D3DLIGHTSTATE_MATERIAL (a material handle)
            return D3DInternal::SetLegacyMaterial(d3d7Addr, value);
        case 2: // D3DLIGHTSTATE_AMBIENT
            return D3DInternal::SetRenderState(d3d7Addr, 139/*D3DRENDERSTATE_AMBIENT*/, value);
        case 4: // D3DLIGHTSTATE_FOGMODE
            return D3DInternal::SetRenderState(d3d7Addr, 140/*D3DRENDERSTATE_FOGVERTEXMODE*/, value);
        case 5: // D3DLIGHTSTATE_FOGSTART
            return D3DInternal::SetRenderState(d3d7Addr, 36/*D3DRENDERSTATE_FOGSTART*/, value);
        case 6: // D3DLIGHTSTATE_FOGEND
            return D3DInternal::SetRenderState(d3d7Addr, 37/*D3DRENDERSTATE_FOGEND*/, value);
        case 7: // D3DLIGHTSTATE_FOGDENSITY
            return D3DInternal::SetRenderState(d3d7Addr, 38/*D3DRENDERSTATE_FOGDENSITY*/, value);
        case 8: // D3DLIGHTSTATE_COLORVERTEX
            return D3DInternal::SetRenderState(d3d7Addr, 141/*D3DRENDERSTATE_COLORVERTEX*/, value);
        default:
            break;
    }
    return 0;
}

static int __stdcall D3DDevice2_SetClipStatus(void* self, void* clip_status) {
    return D3DInternal::SetClipStatus(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)clip_status);
}

static int __stdcall D3DDevice2_GetClipStatus(void* self, void* clip_status) {
    return D3DInternal::GetClipStatus(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)clip_status);
}

static int __stdcall D3DDevice2_EnumTextureFormats(void* self, void* callback, void* context) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    return d3d7Addr ? D3DInternal::EnumTextureFormats(d3d7Addr, (uint32_t)(uintptr_t)callback, (uint32_t)(uintptr_t)context, true) : DDERR_INVALIDOBJECT;
}

static int __stdcall D3DDevice2_BeginScene(void* self) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        LOG_INFO << "[D3DDevice2] BeginScene → forwarding to D3D7 device 0x" << std::hex << d3d7Addr << std::dec << std::endl;
        return D3DInternal::BeginScene(d3d7Addr);
    }
    LOG_INFO << "[D3DDevice2] BeginScene (stub — no D3D7 device linked)" << std::endl;
    return 0; // D3D_OK
}

static int __stdcall D3DDevice2_EndScene(void* self) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        LOG_INFO << "[D3DDevice2] EndScene → forwarding to D3D7 device 0x" << std::hex << d3d7Addr << std::dec << std::endl;
        return D3DInternal::EndScene(d3d7Addr);
    }
    LOG_INFO << "[D3DDevice2] EndScene (stub — no D3D7 device linked)" << std::endl;
    return 0; // D3D_OK
}

static int __stdcall D3DDevice2_GetRenderState(void* self, uint32_t state, uint32_t* pValue) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::GetRenderState(d3d7Addr, state, (uint32_t)(uintptr_t)pValue);
    }
    // Fallback: return 0
    Guest* engine = Host::GetEngine();
    if (engine && pValue)
        engine->Write32((uint32_t)(uintptr_t)pValue, 0);
    return 0;
}

static int __stdcall D3DDevice2_SetRenderState(void* self, uint32_t state, uint32_t value) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        LOG_INFO << "[D3DDevice2] SetRenderState state=" << state << " value=" << value << " → D3D7" << std::endl;
        return D3DInternal::SetRenderState(d3d7Addr, state, value);
    }
    LOG_INFO << "[D3DDevice2] SetRenderState state=" << state << " value=" << value << " (stub)" << std::endl;
    return 0;
}

// D3DVERTEXTYPE → FVF mapping (Device2 uses D3DVERTEXTYPE, Device3+ use FVF)
static uint32_t VertexTypeToFVF(uint32_t vertexType) {
    switch (vertexType) {
        case 1:  return 0x00000112; // D3DVT_VERTEX: XYZ | NORMAL | TEX1
        case 2:  return 0x000001E2; // D3DVT_LVERTEX: XYZ | RESERVED1 | DIFFUSE | SPECULAR | TEX1
        case 3:  return 0x000001C4; // D3DVT_TLVERTEX: XYZRHW | DIFFUSE | SPECULAR | TEX1
        default: return 0x00000112; // fallback to VERTEX
    }
}

static int __stdcall D3DDevice2_DrawPrimitive(void* self, uint32_t primType, uint32_t vertexType, void* vertices, uint32_t vertexCount, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        uint32_t fvf = VertexTypeToFVF(vertexType);
        LOG_INFO << "[D3DDevice2] DrawPrimitive primType=" << primType << " vertexType=" << vertexType << " fvf=0x" << std::hex << fvf << std::dec << " count=" << vertexCount << " → D3D7" << std::endl;
        return D3DInternal::DrawPrimitive(d3d7Addr, primType, fvf, (uint32_t)(uintptr_t)vertices, vertexCount, flags);
    }
    LOG_INFO << "[D3DDevice2] DrawPrimitive primType=" << primType << " count=" << vertexCount << " (stub)" << std::endl;
    return 0;
}

static int __stdcall D3DDevice2_DrawIndexedPrimitive(void* self, uint32_t primType, uint32_t vertexType, void* vertices, uint32_t vertexCount, void* indices, uint32_t indexCount, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        uint32_t fvf = VertexTypeToFVF(vertexType);
        LOG_INFO << "[D3DDevice2] DrawIndexedPrimitive primType=" << primType << " count=" << vertexCount << " idxCount=" << indexCount << " → D3D7" << std::endl;
        return D3DInternal::DrawIndexedPrimitive(d3d7Addr, primType, fvf, (uint32_t)(uintptr_t)vertices, vertexCount, (uint32_t)(uintptr_t)indices, indexCount, flags);
    }
    return 0;
}

static int __stdcall D3DDevice2_SetTransform(void* self, uint32_t stateType, void* matrix) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::SetTransform(d3d7Addr, stateType, (uint32_t)(uintptr_t)matrix);
    }
    return 0;
}

static int __stdcall D3DDevice2_GetTransform(void* self, uint32_t stateType, void* matrix) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::GetTransform(d3d7Addr, stateType, (uint32_t)(uintptr_t)matrix);
    }
    return 0;
}

static int __stdcall D3DDevice2_MultiplyTransform(void* self, uint32_t stateType, void* matrix) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::MultiplyTransform(d3d7Addr, stateType, (uint32_t)(uintptr_t)matrix);
    }
    return 0;
}

static int __stdcall D3DDevice2_SetRenderTarget(void* self, void* surf, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::SetRenderTarget(d3d7Addr, (uint32_t)(uintptr_t)surf, flags, 2);
    }
    return 0;
}

static int __stdcall D3DDevice2_GetRenderTarget(void* self, void** surf) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::GetRenderTarget(d3d7Addr, (uint32_t)(uintptr_t)surf);
    }
    return 0;
}

static int __stdcall D3DDevice2_GetDirect3D(void* self, void** d3d) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::GetDirect3D(d3d7Addr, (uint32_t)(uintptr_t)d3d, 2);
    }
    return 0;
}

static int __stdcall D3DDevice2_GetCaps(void* self, void* halDesc, void* helDesc) {
    return D3DInternal::WriteLegacyDeviceCaps((uint32_t)(uintptr_t)halDesc, (uint32_t)(uintptr_t)helDesc);
}

// --- Immediate-Mode Legacy Path (Begin/Vertex/End) ---

static int __stdcall D3DDevice2_Begin(void* self, uint32_t primitiveType, uint32_t vertexType, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        uint32_t fvf = VertexTypeToFVF(vertexType);
        return D3DInternal::BeginImmediate(d3d7Addr, primitiveType, fvf, flags);
    }
    return 0;
}

static int __stdcall D3DDevice2_BeginIndexed(void* self, uint32_t primitiveType, uint32_t vertexType,
                                               void* vertices, uint32_t vertexCount, uint32_t flags) {
    // Stub — Wine stubs BeginIndexed too (indexed immediate mode not implemented)
    LOG_INFO << "[D3DDevice2] BeginIndexed (stub)" << std::endl;
    return 0;
}

static int __stdcall D3DDevice2_Vertex(void* self, void* vertex) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::VertexImmediate(d3d7Addr, (uint32_t)(uintptr_t)vertex);
    }
    return 0;
}

static int __stdcall D3DDevice2_Index(void* self, uint16_t index) {
    // Stub — Wine stubs Index too
    return 0;
}

static int __stdcall D3DDevice2_End(void* self, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::EndImmediate(d3d7Addr, flags);
    }
    return 0;
}

// SetRenderState and DrawPrimitive only forward to the linked D3D7 device, which
// has inline stubs (and the command ring). These thunks swap `this` for the D3D7
// device at this+4 and jump there, so Device2 games skip the VM exit too; King's
// Quest 8 makes ~4,000 of these calls a frame. DrawPrimitive also rewrites the
// D3DVERTEXTYPE argument to its FVF, as VertexTypeToFVF does. A device without a
// D3D7 link (the CreateDevice fallback) keeps its trap.
#ifndef FL_STATIC_LIFT
static void InstallDevice2Thunks(Guest* engine, uint32_t vtable) {
    if (const char* e = std::getenv("FL_D3D_THUNKS"); e && e[0] == '0') return; // bisecting switch
    struct Thunk { int slot, v7Slot; std::vector<uint8_t> code; size_t v7Off, trapOff; uint32_t argBytes; };
    Thunk thunks[] = {
        {23, 20, {
            0x8B, 0x44, 0x24, 0x04,             // 00: mov eax, [esp+4]      ; Device2
            0x8B, 0x40, 0x04,                   // 04: mov eax, [eax+4]      ; D3D7 device
            0x85, 0xC0,                         // 07: test eax, eax
            0x74, 0x0B,                         // 09: jz trap
            0x89, 0x44, 0x24, 0x04,             // 0b: mov [esp+4], eax
            0xB8, 0, 0, 0, 0,                   // 0f: mov eax, v7 SetRenderState
            0xFF, 0xE0,                         // 14: jmp eax
            0xB8, 0, 0, 0, 0,                   // 16: trap: mov eax, Device2 trap
            0xFF, 0xE0,                         // 1b: jmp eax
        }, 0x10, 0x17, 12},
        {29, 25, {
            0x8B, 0x44, 0x24, 0x04,             // 00: mov eax, [esp+4]      ; Device2
            0x8B, 0x40, 0x04,                   // 04: mov eax, [eax+4]      ; D3D7 device
            0x85, 0xC0,                         // 07: test eax, eax
            0x74, 0x2C,                         // 09: jz trap
            0x89, 0x44, 0x24, 0x04,             // 0b: mov [esp+4], eax
            0x8B, 0x54, 0x24, 0x0C,             // 0f: mov edx, [esp+12]     ; D3DVERTEXTYPE
            0xB8, 0xE2, 0x01, 0x00, 0x00,       // 13: mov eax, 0x1E2        ; LVERTEX
            0x83, 0xFA, 0x02,                   // 18: cmp edx, 2
            0x74, 0x0F,                         // 1b: je set
            0xB8, 0xC4, 0x01, 0x00, 0x00,       // 1d: mov eax, 0x1C4        ; TLVERTEX
            0x83, 0xFA, 0x03,                   // 22: cmp edx, 3
            0x74, 0x05,                         // 25: je set
            0xB8, 0x12, 0x01, 0x00, 0x00,       // 27: mov eax, 0x112        ; VERTEX, anything else
            0x89, 0x44, 0x24, 0x0C,             // 2c: set: mov [esp+12], eax
            0xB8, 0, 0, 0, 0,                   // 30: mov eax, v7 DrawPrimitive
            0xFF, 0xE0,                         // 35: jmp eax
            0xB8, 0, 0, 0, 0,                   // 37: trap: mov eax, Device2 trap
            0xFF, 0xE0,                         // 3c: jmp eax
        }, 0x31, 0x38, 24},
    };
    for (Thunk& t : thunks) {
        const uint32_t v7 = D3D7InlineStubAddr(t.v7Slot);
        if (!v7) continue;
        const uint32_t trap = engine->Read32(vtable + t.slot * 4);
        std::memcpy(&t.code[t.v7Off], &v7, 4);
        std::memcpy(&t.code[t.trapOff], &trap, 4);
        if (uint32_t addr = engine->RegisterInlineStub("d3ddev_v2", t.slot == 23 ? "SetRenderState" : "DrawPrimitive",
                                                       t.code, t.argBytes))
            engine->Write32(vtable + t.slot * 4, addr);
    }
}

#endif
// IDirect3DDevice2 vtable — 33 methods (DirectX 5 SDK)
void CreateIDirect3DDeviceV2(uint32_t objAddr, uint32_t d3d7DeviceAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    LOG_INFO << "[D3D] Creating IDirect3DDevice2 at 0x" << std::hex << objAddr << " linked D3D7=0x" << d3d7DeviceAddr << std::dec << std::endl;

    // Store linked D3D7 device address at self+4
    engine->Write32(objAddr + 4, d3d7DeviceAddr);
    // Initialize active viewport address at self+8 to 0
    engine->Write32(objAddr + 8, 0);
    // Initialize clip status at self+12 to 0
    engine->Write32(objAddr + 12, 0);

    uint32_t vtable = Host::AllocateGuest(33 * 4);

    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3ddev_v2", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0,  "QueryInterface",       D3DDevice2_QueryInterface,       3);
    reg(1,  "AddRef",               D3DDevice2_AddRef,               1);
    reg(2,  "Release",              D3DDevice2_Release,              1);
    reg(3,  "GetCaps",              D3DDevice2_GetCaps,              3);
    reg(4,  "SwapTextureHandles",   D3DDevice2_SwapTextureHandles,   3);
    reg(5,  "GetStats",             D3DDevice2_GetStats,             2);
    reg(6,  "AddViewport",          D3DDevice2_AddViewport,          2);
    reg(7,  "DeleteViewport",       D3DDevice2_DeleteViewport,       2);
    reg(8,  "NextViewport",         D3DDevice2_NextViewport,         4);
    reg(9,  "EnumTextureFormats",   D3DDevice2_EnumTextureFormats,   3);
    reg(10, "BeginScene",           D3DDevice2_BeginScene,           1);
    reg(11, "EndScene",             D3DDevice2_EndScene,             1);
    reg(12, "GetDirect3D",          D3DDevice2_GetDirect3D,          2);
    reg(13, "SetCurrentViewport",   D3DDevice2_SetCurrentViewport,   2);
    reg(14, "GetCurrentViewport",   D3DDevice2_GetCurrentViewport,   2);
    reg(15, "SetRenderTarget",      D3DDevice2_SetRenderTarget,      3);
    reg(16, "GetRenderTarget",      D3DDevice2_GetRenderTarget,      2);
    reg(17, "Begin",                D3DDevice2_Begin,                4);
    reg(18, "BeginIndexed",         D3DDevice2_BeginIndexed,         6);
    reg(19, "Vertex",               D3DDevice2_Vertex,               2);
    reg(20, "Index",                D3DDevice2_Index,                2);
    reg(21, "End",                  D3DDevice2_End,                  2);
    reg(22, "GetRenderState",       D3DDevice2_GetRenderState,       3);
    reg(23, "SetRenderState",       D3DDevice2_SetRenderState,       3);
    reg(24, "GetLightState",        D3DDevice2_GetLightState,        3);
    reg(25, "SetLightState",        D3DDevice2_SetLightState,        3);
    reg(26, "SetTransform",         D3DDevice2_SetTransform,         3);
    reg(27, "GetTransform",         D3DDevice2_GetTransform,         3);
    reg(28, "MultiplyTransform",    D3DDevice2_MultiplyTransform,    3);
    reg(29, "DrawPrimitive",        D3DDevice2_DrawPrimitive,        6);
    reg(30, "DrawIndexedPrimitive", D3DDevice2_DrawIndexedPrimitive, 8);
    reg(31, "SetClipStatus",        D3DDevice2_SetClipStatus,        2);
    reg(32, "GetClipStatus",        D3DDevice2_GetClipStatus,        2);

#ifndef FL_STATIC_LIFT
    InstallDevice2Thunks(engine, vtable);
#endif
    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
