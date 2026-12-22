#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "host.h"
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>
#include <algorithm>
#include "ddraw_errors.h"

namespace DDraw {

static std::map<uint32_t, std::vector<uint8_t>> s_materialData;
static std::map<uint32_t, uint32_t> s_materialRefs;

static uint32_t __stdcall D3DMaterial_AddRef(void* self) {
    return ++s_materialRefs[(uint32_t)(uintptr_t)self];
}

static int __stdcall D3DMaterial_QueryInterface(void* self, void* riid, void** ppvObj) {
    if (ppvObj && Host::GetEngine()) {
        Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, (uint32_t)(uintptr_t)self);
        D3DMaterial_AddRef(self);
    }
    return 0;
}

static uint32_t __stdcall D3DMaterial_Release(void* self) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    auto it = s_materialRefs.find(addr);
    if (it != s_materialRefs.end() && it->second > 1) return --it->second;
    s_materialRefs.erase(addr);
    s_materialData.erase(addr);
    return 0;
}

static int __stdcall D3DMaterial_Initialize(void* self, void* d3d) {
    return DDERR_ALREADYINITIALIZED;
}

static int __stdcall D3DMaterial_SetMaterial(void* self, void* data) {
    if (!data || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    Guest* engine = Host::GetEngine();
    uint32_t dwSize = engine->Read32((uint32_t)(uintptr_t)data);
    uint32_t addr = (uint32_t)(uintptr_t)self;
    auto& buf = s_materialData[addr];
    buf.resize(dwSize);
    uint8_t* src = engine->GetPointer((uint32_t)(uintptr_t)data);
    if (src) std::memcpy(buf.data(), src, dwSize);
    return 0;
}

static int __stdcall D3DMaterial_GetMaterial(void* self, void* data) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    auto it = s_materialData.find(addr);
    if (it == s_materialData.end() || !data || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    Guest* engine = Host::GetEngine();
    uint32_t reqSize = engine->Read32((uint32_t)(uintptr_t)data);
    uint32_t copySize = (uint32_t)it->second.size();
    if (copySize > reqSize) copySize = reqSize;
    uint8_t* dst = engine->GetPointer((uint32_t)(uintptr_t)data);
    if (dst) std::memcpy(dst, it->second.data(), copySize);
    return 0;
}

// Material handles are the material object's address (see GetHandle).
// D3DMATERIAL: dwSize, then the diffuse D3DCOLORVALUE (r,g,b,a floats).
bool GetMaterialDiffuseColor(uint32_t materialHandle, uint32_t& argb) {
    auto it = s_materialData.find(materialHandle);
    if (it == s_materialData.end() || it->second.size() < 20) return false;
    float c[4];
    std::memcpy(c, it->second.data() + 4, sizeof(c));
    auto to8 = [](float v) { return (uint32_t)(std::min(1.0f, std::max(0.0f, v)) * 255.0f + 0.5f); };
    argb = (to8(c[3]) << 24) | (to8(c[0]) << 16) | (to8(c[1]) << 8) | to8(c[2]);
    return true;
}

bool GetMaterialData(uint32_t materialHandle, std::vector<uint8_t>& out) {
    auto it = s_materialData.find(materialHandle);
    if (it == s_materialData.end()) return false;
    out = it->second;
    return true;
}

static int __stdcall D3DMaterial_GetHandle(void* self, void* device, void* handle) {
    if (handle && Host::GetEngine())
        Host::GetEngine()->Write32((uint32_t)(uintptr_t)handle, (uint32_t)(uintptr_t)self);
    return 0;
}

static int __stdcall D3DMaterial_Reserve(void* self) { return DDERR_UNSUPPORTED; /* DDERR_UNSUPPORTED */ }

static int __stdcall D3DMaterial_Unreserve(void* self) { return DDERR_UNSUPPORTED; }

// IDirect3DMaterial (from IDirect3D::CreateMaterial) has Initialize at slot 3 and
// Reserve/Unreserve at the end.  IDirect3DMaterial2/3 (from IDirect3D2/3) drop
// all three, so SetMaterial moves to slot 3.  Revenant (IDirect3D3) calls slot 3
// as SetMaterial and aborts with "DirectX Error" if it lands on Initialize.
void CreateIDirect3DMaterial(uint32_t objAddr, int version) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;
    s_materialRefs[objAddr] = 1;
    const bool legacy = version < 2;
    uint32_t vtable = Host::AllocateGuest((legacy ? 9 : 6) * 4);
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3d_material", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };
    reg(0, "QueryInterface", D3DMaterial_QueryInterface, 3);
    reg(1, "AddRef",         D3DMaterial_AddRef,         1);
    reg(2, "Release",        D3DMaterial_Release,        1);
    int slot = 3;
    if (legacy) reg(slot++, "Initialize", D3DMaterial_Initialize, 2);
    reg(slot++, "SetMaterial", D3DMaterial_SetMaterial, 2);
    reg(slot++, "GetMaterial", D3DMaterial_GetMaterial, 2);
    reg(slot++, "GetHandle",   D3DMaterial_GetHandle,   3);
    if (legacy) {
        reg(slot++, "Reserve",   D3DMaterial_Reserve,   1);
        reg(slot++, "Unreserve", D3DMaterial_Unreserve, 1);
    }
    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
