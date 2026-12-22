#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "host.h"
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>
#include "ddraw_errors.h"

namespace DDraw {

static std::map<uint32_t, std::vector<uint8_t>> s_lightData;
static std::map<uint32_t, uint32_t> s_lightRefs;

uint32_t D3DLightAddRef(uint32_t addr) {
    return ++s_lightRefs[addr];
}

uint32_t D3DLightRelease(uint32_t addr) {
    auto it = s_lightRefs.find(addr);
    if (it != s_lightRefs.end() && it->second > 1) return --it->second;
    s_lightRefs.erase(addr);
    s_lightData.erase(addr);
    return 0;
}

static int __stdcall D3DLight_QueryInterface(void* self, void* riid, void** ppvObj) {
    if (ppvObj && Host::GetEngine()) {
        uint32_t addr = (uint32_t)(uintptr_t)self;
        Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, addr);
        D3DLightAddRef(addr);
    }
    return 0; // S_OK
}

static uint32_t __stdcall D3DLight_AddRef(void* self) {
    return D3DLightAddRef((uint32_t)(uintptr_t)self);
}

static uint32_t __stdcall D3DLight_Release(void* self) {
    return D3DLightRelease((uint32_t)(uintptr_t)self);
}

static int __stdcall D3DLight_Initialize(void* self, void* d3d) {
    return DDERR_ALREADYINITIALIZED; // DDERR_ALREADYINITIALIZED per MSDN
}

static int __stdcall D3DLight_SetLight(void* self, void* data) {
    if (!data || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    Guest* engine = Host::GetEngine();
    uint32_t dwSize = engine->Read32((uint32_t)(uintptr_t)data);
    uint32_t dltType = engine->Read32((uint32_t)(uintptr_t)data + 4);
    if (dltType == 0 || dltType > 5) return DDERR_INVALIDPARAMS;
    uint32_t addr = (uint32_t)(uintptr_t)self;
    auto& buf = s_lightData[addr];
    buf.resize(dwSize);
    uint8_t* src = engine->GetPointer((uint32_t)(uintptr_t)data);
    if (src) std::memcpy(buf.data(), src, dwSize);
    return 0; // D3D_OK
}

static int __stdcall D3DLight_GetLight(void* self, void* data) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    auto it = s_lightData.find(addr);
    if (it == s_lightData.end() || !data || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    Guest* engine = Host::GetEngine();
    uint32_t reqSize = engine->Read32((uint32_t)(uintptr_t)data); // dwSize field
    uint32_t copySize = (uint32_t)it->second.size();
    if (copySize > reqSize) copySize = reqSize;
    uint8_t* dst = engine->GetPointer((uint32_t)(uintptr_t)data);
    if (dst) std::memcpy(dst, it->second.data(), copySize);
    return 0; // D3D_OK
}

bool GetLightData(uint32_t lightAddr, std::vector<uint8_t>& out) {
    auto it = s_lightData.find(lightAddr);
    if (it == s_lightData.end()) return false;
    out = it->second;
    return true;
}

void CreateIDirect3DLight(uint32_t objAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;
    s_lightRefs[objAddr] = 1;
    uint32_t vtable = Host::AllocateGuest(6 * 4);
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3d_light", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };
    reg(0, "QueryInterface", D3DLight_QueryInterface, 3);
    reg(1, "AddRef",         D3DLight_AddRef,         1);
    reg(2, "Release",        D3DLight_Release,        1);
    reg(3, "Initialize",     D3DLight_Initialize,     2);
    reg(4, "SetLight",       D3DLight_SetLight,       2);
    reg(5, "GetLight",       D3DLight_GetLight,       2);
    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
