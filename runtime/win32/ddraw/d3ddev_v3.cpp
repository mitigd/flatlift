#include "ddraw_interfaces.h"
#include "d3d_internal.h"
#include "sphere_visibility.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "host.h"
#include "diagnostics/log.h"
#include <cstring>
#include <cstdlib>
#include "ddraw_errors.h"

namespace DDraw {

// --- IDirect3DDevice3 Implementation ---

static int __stdcall D3DDevice3_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DeviceQueryInterface(self, riid, ppvObj, 3);
}

static uint32_t __stdcall D3DDevice3_AddRef(void* self) {
    return DeviceAddRef(self, 3);
}

static uint32_t __stdcall D3DDevice3_Release(void* self) {
    return DeviceRelease(self, 3);
}

static int __stdcall D3DDevice3_AddViewport(void* self, void* viewport) {
    LOG_INFO << "[D3DDevice3] AddViewport viewport=0x" << std::hex << (uintptr_t)viewport << std::dec << std::endl;
    return DeviceAddViewport(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)viewport);
}

static int __stdcall D3DDevice3_DeleteViewport(void* self, void* viewport) {
    LOG_INFO << "[D3DDevice3] DeleteViewport viewport=0x" << std::hex << (uintptr_t)viewport << std::dec << std::endl;
    return DeviceDeleteViewport(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)viewport, 3);
}

static int __stdcall D3DDevice3_NextViewport(void* self, void* ref, void** viewport, uint32_t flags) {
    return DeviceNextViewport(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)ref, (uint32_t)(uintptr_t)viewport, flags);
}

static int __stdcall D3DDevice3_GetLightState(void* self, uint32_t state, uint32_t* value) {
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

static int __stdcall D3DDevice3_SetLightState(void* self, uint32_t state, uint32_t value) {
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

static int __stdcall D3DDevice3_SetClipStatus(void* self, void* clip_status) {
    return D3DInternal::SetClipStatus(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)clip_status);
}

static int __stdcall D3DDevice3_GetClipStatus(void* self, void* clip_status) {
    return D3DInternal::GetClipStatus(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)clip_status);
}

static int __stdcall D3DDevice3_DrawPrimitiveStrided(void* self, uint32_t primitiveType, uint32_t fvf, void* strided_data, uint32_t vertexCount, uint32_t flags) {
    return D3DInternal::DrawPrimitiveStrided(GetD3D7DeviceAddr(self), primitiveType, fvf,
                                             (uint32_t)(uintptr_t)strided_data, vertexCount, flags);
}

static int __stdcall D3DDevice3_DrawIndexedPrimitiveStrided(void* self, uint32_t primitiveType, uint32_t fvf, void* strided_data, uint32_t vertexCount, uint16_t* indices, uint32_t indexCount, uint32_t flags) {
    return D3DInternal::DrawIndexedPrimitiveStrided(GetD3D7DeviceAddr(self), primitiveType, fvf,
                                                    (uint32_t)(uintptr_t)strided_data, vertexCount,
                                                    (uint32_t)(uintptr_t)indices, indexCount, flags);
}

static int __stdcall D3DDevice3_SetCurrentViewport(void* self, void* pViewport) {
    return DeviceSetCurrentViewport(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)pViewport);
}

static int __stdcall D3DDevice3_GetCurrentViewport(void* self, void** ppViewport) {
    return DeviceGetCurrentViewport(GetD3D7DeviceAddr(self), (uint32_t)(uintptr_t)ppViewport);
}

static int __stdcall D3DDevice3_BeginScene(void* self) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        LOG_INFO << "[D3DDevice3] BeginScene → forwarding to D3D7 device 0x" << std::hex << d3d7Addr << std::dec << std::endl;
        return D3DInternal::BeginScene(d3d7Addr);
    }
    LOG_INFO << "[D3DDevice3] BeginScene (stub — no D3D7 device linked)" << std::endl;
    return 0; // D3D_OK
}

static int __stdcall D3DDevice3_EndScene(void* self) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        LOG_INFO << "[D3DDevice3] EndScene → forwarding to D3D7 device 0x" << std::hex << d3d7Addr << std::dec << std::endl;
        return D3DInternal::EndScene(d3d7Addr);
    }
    LOG_INFO << "[D3DDevice3] EndScene (stub — no D3D7 device linked)" << std::endl;
    return 0; // D3D_OK
}

static int __stdcall D3DDevice3_GetRenderState(void* self, uint32_t state, uint32_t* pValue) {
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

static int __stdcall D3DDevice3_SetRenderState(void* self, uint32_t state, uint32_t value) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        LOG_INFO << "[D3DDevice3] SetRenderState state=" << state << " value=" << value << " → D3D7" << std::endl;
        return D3DInternal::SetRenderState(d3d7Addr, state, value);
    }
    LOG_INFO << "[D3DDevice3] SetRenderState state=" << state << " value=" << value << " (stub)" << std::endl;
    return 0;
}

static int __stdcall D3DDevice3_DrawPrimitive(void* self, uint32_t primType, uint32_t fvf, void* vertices, uint32_t vertexCount, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        LOG_INFO << "[D3DDevice3] DrawPrimitive primType=" << primType << " fvf=0x" << std::hex << fvf << std::dec << " count=" << vertexCount << " → D3D7" << std::endl;
        return D3DInternal::DrawPrimitive(d3d7Addr, primType, fvf, (uint32_t)(uintptr_t)vertices, vertexCount, flags);
    }
    LOG_INFO << "[D3DDevice3] DrawPrimitive primType=" << primType << " count=" << vertexCount << " (stub)" << std::endl;
    return 0;
}

static int __stdcall D3DDevice3_DrawIndexedPrimitive(void* self, uint32_t primType, uint32_t fvf, void* vertices, uint32_t vertexCount, void* indices, uint32_t indexCount, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        LOG_INFO << "[D3DDevice3] DrawIndexedPrimitive primType=" << primType << " count=" << vertexCount << " idxCount=" << indexCount << " → D3D7" << std::endl;
        return D3DInternal::DrawIndexedPrimitive(d3d7Addr, primType, fvf, (uint32_t)(uintptr_t)vertices, vertexCount, (uint32_t)(uintptr_t)indices, indexCount, flags);
    }
    return 0;
}

static int __stdcall D3DDevice3_GetTexture(void* self, uint32_t stage, void** ppTexture) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    return d3d7Addr ? D3DInternal::GetTexture(d3d7Addr, stage, (uint32_t)(uintptr_t)ppTexture) : DDERR_INVALIDOBJECT;
}

static int __stdcall D3DDevice3_SetTexture(void* self, uint32_t stage, void* pTexture) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    // D3D6 passes an IDirect3DTexture2 wrapper (surface at +4), not the surface.
    uint32_t surfAddr = (uint32_t)(uintptr_t)pTexture;
    if (surfAddr && !DDrawSurfaceInternal::GetSurface(surfAddr) && Host::GetEngine())
        surfAddr = Host::GetEngine()->Read32(surfAddr + 4);
    return d3d7Addr ? D3DInternal::SetTexture(d3d7Addr, stage, surfAddr) : DDERR_INVALIDOBJECT;
}

static int __stdcall D3DDevice3_GetTextureStageState(void* self, uint32_t stage, uint32_t stateType, uint32_t* pValue) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    return d3d7Addr ? D3DInternal::GetTextureStageState(d3d7Addr, stage, stateType, (uint32_t)(uintptr_t)pValue) : DDERR_INVALIDOBJECT;
}

static int __stdcall D3DDevice3_SetTextureStageState(void* self, uint32_t stage, uint32_t stateType, uint32_t value) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    return d3d7Addr ? D3DInternal::SetTextureStageState(d3d7Addr, stage, stateType, value) : DDERR_INVALIDOBJECT;
}

static int __stdcall D3DDevice3_ValidateDevice(void* self, uint32_t* pPasses) {
    Guest* engine = Host::GetEngine();
    if (engine && pPasses)
        engine->Write32((uint32_t)(uintptr_t)pPasses, 1); // 1 pass
    return 0; // D3D_OK
}

static int __stdcall D3DDevice3_SetTransform(void* self, uint32_t stateType, void* matrix) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::SetTransform(d3d7Addr, stateType, (uint32_t)(uintptr_t)matrix);
    }
    return 0;
}

static int __stdcall D3DDevice3_GetTransform(void* self, uint32_t stateType, void* matrix) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::GetTransform(d3d7Addr, stateType, (uint32_t)(uintptr_t)matrix);
    }
    return 0;
}

static int __stdcall D3DDevice3_MultiplyTransform(void* self, uint32_t stateType, void* matrix) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::MultiplyTransform(d3d7Addr, stateType, (uint32_t)(uintptr_t)matrix);
    }
    return 0;
}

static int __stdcall D3DDevice3_SetRenderTarget(void* self, void* surf, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::SetRenderTarget(d3d7Addr, (uint32_t)(uintptr_t)surf, flags, 3);
    }
    return 0;
}

static int __stdcall D3DDevice3_GetRenderTarget(void* self, void** surf) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::GetRenderTarget(d3d7Addr, (uint32_t)(uintptr_t)surf);
    }
    return 0;
}

static int __stdcall D3DDevice3_EnumTextureFormats(void* self, void* callback, void* context) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    return d3d7Addr ? D3DInternal::EnumTextureFormats(d3d7Addr, (uint32_t)(uintptr_t)callback, (uint32_t)(uintptr_t)context) : DDERR_INVALIDOBJECT;
}

static int __stdcall D3DDevice3_DrawPrimitiveVB(void* self, uint32_t primitiveType, void* vb, uint32_t startVertex, uint32_t vertexCount, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    return d3d7Addr ? D3DInternal::DrawPrimitiveVB(d3d7Addr, primitiveType, (uint32_t)(uintptr_t)vb, startVertex, vertexCount, flags) : DDERR_INVALIDOBJECT;
}

static int __stdcall D3DDevice3_DrawIndexedPrimitiveVB(void* self, uint32_t primitiveType, void* vb, void* indices, uint32_t indexCount, uint32_t flags) {
    // Device3 indexes the whole VB. Only Device7 supplies startVertex and
    // vertexCount on the stack; treating this call as Device7 shifts indices
    // into startVertex and reads unrelated stack words as pointers/counts.
    const uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    auto* engine = Host::GetEngine();
    if (!d3d7Addr || !engine || !vb) return DDERR_INVALIDPARAMS;
    const uint32_t vbAddr = (uint32_t)(uintptr_t)vb;
    const uint32_t vertexCount = engine->Read32(vbAddr + 20);
    return D3DInternal::DrawIndexedPrimitiveVB(d3d7Addr, primitiveType, vbAddr,
        0, vertexCount, (uint32_t)(uintptr_t)indices, indexCount, flags);
}

static int __stdcall D3DDevice3_ComputeSphereVisibility(void* self, void* centers, void* radii, uint32_t numSpheres, uint32_t flags, uint32_t* results) {
    return ComputeSphereVisibility(GetD3D7DeviceAddr(self),
        (uint32_t)(uintptr_t)centers, (uint32_t)(uintptr_t)radii,
        numSpheres, (uint32_t)(uintptr_t)results, true);
}

static int __stdcall D3DDevice3_GetStats(void* self, void* stats) {
    if (stats && Host::GetEngine()) {
        // D3DSTATS structure size
        uint32_t dwSize = Host::GetEngine()->Read32((uint32_t)(uintptr_t)stats);
        uint8_t* dst = Host::GetEngine()->GetPointer((uint32_t)(uintptr_t)stats);
        if (dst) std::memset(dst, 0, dwSize);
    }
    return 0;
}

static int __stdcall D3DDevice3_GetDirect3D(void* self, void** d3d) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::GetDirect3D(d3d7Addr, (uint32_t)(uintptr_t)d3d, 3);
    }
    return 0;
}

static int __stdcall D3DDevice3_GetCaps(void* self, void* halDesc, void* helDesc) {
    return D3DInternal::WriteLegacyDeviceCaps((uint32_t)(uintptr_t)halDesc, (uint32_t)(uintptr_t)helDesc);
}

// --- Immediate-Mode Legacy Path (Begin/Vertex/End) ---

static int __stdcall D3DDevice3_Begin(void* self, uint32_t primitiveType, uint32_t fvf, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::BeginImmediate(d3d7Addr, primitiveType, fvf, flags);
    }
    return 0;
}

static int __stdcall D3DDevice3_BeginIndexed(void* self, uint32_t primitiveType, uint32_t fvf,
                                               void* vertices, uint32_t vertexCount, uint32_t flags) {
    // Stub — Wine stubs BeginIndexed too
    LOG_INFO << "[D3DDevice3] BeginIndexed (stub)" << std::endl;
    return 0;
}

static int __stdcall D3DDevice3_Vertex(void* self, void* vertex) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::VertexImmediate(d3d7Addr, (uint32_t)(uintptr_t)vertex);
    }
    return 0;
}

static int __stdcall D3DDevice3_Index(void* self, uint16_t index) {
    return 0;
}

static int __stdcall D3DDevice3_End(void* self, uint32_t flags) {
    uint32_t d3d7Addr = GetD3D7DeviceAddr(self);
    if (d3d7Addr) {
        return D3DInternal::EndImmediate(d3d7Addr, flags);
    }
    return 0;
}

// Device3's state setters and DrawPrimitive take the same arguments as the D3D7
// device's, so they only swap `this` for the linked D3D7 device (this+4) and jump to
// its inline stub (see InstallDevice2Thunks): no VM exit, and draws reach the command
// ring. A device without a D3D7 link keeps its trap. Phantom Menace makes ~8,500
// DrawPrimitive calls a second through this vtable; Gabriel Knight 3 ~900
// DrawIndexedPrimitive and SetTexture calls a frame.
#ifndef FL_STATIC_LIFT
static void InstallDevice3Thunks(Guest* engine, uint32_t vtable) {
    if (const char* e = std::getenv("FL_D3D_THUNKS"); e && e[0] == '0') return; // bisecting switch
    struct Thunk { int slot, v7Slot; const char* name; uint32_t argBytes; };
    static const Thunk kThunks[] = {
        {22, 20, "SetRenderState", 12},
        {25, 11, "SetTransform", 12},
        {28, 25, "DrawPrimitive", 24},
        {29, 26, "DrawIndexedPrimitive", 32},
        {40, 37, "SetTextureStageState", 16},
    };
    for (const Thunk& t : kThunks) {
        const uint32_t v7 = D3D7InlineStubAddr(t.v7Slot);
        if (!v7) continue;
        const uint32_t trap = engine->Read32(vtable + t.slot * 4);
        std::vector<uint8_t> code = {
            0x8B, 0x44, 0x24, 0x04,             // 00: mov eax, [esp+4]      ; Device3
            0x8B, 0x40, 0x04,                   // 04: mov eax, [eax+4]      ; D3D7 device
            0x85, 0xC0,                         // 07: test eax, eax
            0x74, 0x0B,                         // 09: jz trap
            0x89, 0x44, 0x24, 0x04,             // 0b: mov [esp+4], eax
            0xB8, 0, 0, 0, 0,                   // 0f: mov eax, v7 stub
            0xFF, 0xE0,                         // 14: jmp eax
            0xB8, 0, 0, 0, 0,                   // 16: trap: mov eax, Device3 trap
            0xFF, 0xE0,                         // 1b: jmp eax
        };
        std::memcpy(&code[0x10], &v7, 4);
        std::memcpy(&code[0x17], &trap, 4);
        if (uint32_t addr = engine->RegisterInlineStub("d3ddev_v3", t.name, code, t.argBytes))
            engine->Write32(vtable + t.slot * 4, addr);
    }

    // SetTexture takes an IDirect3DTexture2 wrapper; the D3D7 stub takes the surface
    // at its +4. Anything that is not one of our wrappers (or no D3D7 link) traps,
    // and the host resolves it as before.
    const uint32_t v7SetTexture = D3D7InlineStubAddr(35);
    const uint32_t tex2Vtable = D3DTexture2Vtable();
    if (v7SetTexture && tex2Vtable) {
        const uint32_t trap = engine->Read32(vtable + 38 * 4);
        std::vector<uint8_t> code = {
            0x8B, 0x44, 0x24, 0x04,             // 00: mov eax, [esp+4]      ; Device3
            0x8B, 0x40, 0x04,                   // 04: mov eax, [eax+4]      ; D3D7 device
            0x85, 0xC0,                         // 07: test eax, eax
            0x74, 0x22,                         // 09: jz trap
            0x8B, 0x54, 0x24, 0x0C,             // 0b: mov edx, [esp+12]     ; texture
            0x85, 0xD2,                         // 0f: test edx, edx
            0x74, 0x0F,                         // 11: jz go                 ; null unbinds
            0x81, 0x3A, 0, 0, 0, 0,             // 13: cmp dword [edx], Texture2 vtable
            0x75, 0x12,                         // 19: jne trap
            0x8B, 0x52, 0x04,                   // 1b: mov edx, [edx+4]      ; surface
            0x89, 0x54, 0x24, 0x0C,             // 1e: mov [esp+12], edx
            0x89, 0x44, 0x24, 0x04,             // 22: go: mov [esp+4], eax
            0xB8, 0, 0, 0, 0,                   // 26: mov eax, v7 stub
            0xFF, 0xE0,                         // 2b: jmp eax
            0xB8, 0, 0, 0, 0,                   // 2d: trap: mov eax, Device3 trap
            0xFF, 0xE0,                         // 32: jmp eax
        };
        std::memcpy(&code[0x15], &tex2Vtable, 4);
        std::memcpy(&code[0x27], &v7SetTexture, 4);
        std::memcpy(&code[0x2e], &trap, 4);
        if (uint32_t addr = engine->RegisterInlineStub("d3ddev_v3", "SetTexture", code, 12))
            engine->Write32(vtable + 38 * 4, addr);
    }
}

#endif
// IDirect3DDevice3 vtable — 42 methods (DirectX 6 SDK)
void CreateIDirect3DDeviceV3(uint32_t objAddr, uint32_t d3d7DeviceAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    LOG_INFO << "[D3D] Creating IDirect3DDevice3 at 0x" << std::hex << objAddr << " linked D3D7=0x" << d3d7DeviceAddr << std::dec << std::endl;

    // Store linked D3D7 device address at self+4
    engine->Write32(objAddr + 4, d3d7DeviceAddr);
    // Initialize active viewport address at self+8 to 0
    engine->Write32(objAddr + 8, 0);

    uint32_t vtable = Host::AllocateGuest(42 * 4);

    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3ddev_v3", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0,  "QueryInterface",       D3DDevice3_QueryInterface,       3);
    reg(1,  "AddRef",               D3DDevice3_AddRef,               1);
    reg(2,  "Release",              D3DDevice3_Release,              1);
    reg(3,  "GetCaps",              D3DDevice3_GetCaps,              3);
    reg(4,  "GetStats",             D3DDevice3_GetStats,             2);
    reg(5,  "AddViewport",          D3DDevice3_AddViewport,          2);
    reg(6,  "DeleteViewport",       D3DDevice3_DeleteViewport,       2);
    reg(7,  "NextViewport",         D3DDevice3_NextViewport,         4);
    reg(8,  "EnumTextureFormats",   D3DDevice3_EnumTextureFormats,   3);
    reg(9,  "BeginScene",           D3DDevice3_BeginScene,           1);
    reg(10, "EndScene",             D3DDevice3_EndScene,             1);
    reg(11, "GetDirect3D",          D3DDevice3_GetDirect3D,          2);
    reg(12, "SetCurrentViewport",   D3DDevice3_SetCurrentViewport,   2);
    reg(13, "GetCurrentViewport",   D3DDevice3_GetCurrentViewport,   2);
    reg(14, "SetRenderTarget",      D3DDevice3_SetRenderTarget,      3);
    reg(15, "GetRenderTarget",      D3DDevice3_GetRenderTarget,      2);
    reg(16, "Begin",                D3DDevice3_Begin,                4);
    reg(17, "BeginIndexed",         D3DDevice3_BeginIndexed,         6);
    reg(18, "Vertex",               D3DDevice3_Vertex,               2);
    reg(19, "Index",                D3DDevice3_Index,                2);
    reg(20, "End",                  D3DDevice3_End,                  2);
    reg(21, "GetRenderState",       D3DDevice3_GetRenderState,       3);
    reg(22, "SetRenderState",       D3DDevice3_SetRenderState,       3);
    reg(23, "GetLightState",        D3DDevice3_GetLightState,        3);
    reg(24, "SetLightState",        D3DDevice3_SetLightState,        3);
    reg(25, "SetTransform",         D3DDevice3_SetTransform,         3);
    reg(26, "GetTransform",         D3DDevice3_GetTransform,         3);
    reg(27, "MultiplyTransform",    D3DDevice3_MultiplyTransform,    3);
    reg(28, "DrawPrimitive",        D3DDevice3_DrawPrimitive,        6);
    reg(29, "DrawIndexedPrimitive", D3DDevice3_DrawIndexedPrimitive, 8);
    reg(30, "SetClipStatus",        D3DDevice3_SetClipStatus,        2);
    reg(31, "GetClipStatus",        D3DDevice3_GetClipStatus,        2);
    reg(32, "DrawPrimitiveStrided", D3DDevice3_DrawPrimitiveStrided, 6);
    reg(33, "DrawIndexedPrimitiveStrided", D3DDevice3_DrawIndexedPrimitiveStrided, 8);
    reg(34, "DrawPrimitiveVB",      D3DDevice3_DrawPrimitiveVB,      6);
    reg(35, "DrawIndexedPrimitiveVB", D3DDevice3_DrawIndexedPrimitiveVB, 6);
    reg(36, "ComputeSphereVisibility", D3DDevice3_ComputeSphereVisibility, 6);
    reg(37, "GetTexture",           D3DDevice3_GetTexture,           3);
    reg(38, "SetTexture",           D3DDevice3_SetTexture,           3);
    reg(39, "GetTextureStageState", D3DDevice3_GetTextureStageState, 4);
    reg(40, "SetTextureStageState", D3DDevice3_SetTextureStageState, 4);
    reg(41, "ValidateDevice",       D3DDevice3_ValidateDevice,       2);

#ifndef FL_STATIC_LIFT
    InstallDevice3Thunks(engine, vtable);
#endif
    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
