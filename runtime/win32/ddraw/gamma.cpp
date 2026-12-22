#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include <iostream>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <array>
#include "ddraw_interfaces.h"
#include "surface_main.h"
#include "boundary.hpp"
#include "diagnostics/log.h"

// DDGAMMARAMP: red[256], green[256], blue[256] WORDs.
using GammaRamp = std::array<uint16_t, 256 * 3>;
static std::unordered_map<uint32_t, GammaRamp> s_gammaRamps; // surface -> ramp

static GammaRamp& RampForSurface(uint32_t surfAddr) {
    auto it = s_gammaRamps.find(surfAddr);
    if (it != s_gammaRamps.end()) return it->second;
    GammaRamp ramp;
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < 256; ++i)
            ramp[c * 256 + i] = (uint16_t)(i * 257); // identity
    return s_gammaRamps.emplace(surfAddr, ramp).first->second;
}

int DDraw::MyDDGamma_GetGammaRamp(void* self, uint32_t dwFlags, void* lpRamp) {
    LOG_INFO << "[DDraw] IDirectDrawGammaControl::GetGammaRamp" << std::endl;
    if (!DDraw::Host::GetEngine() || !self || !lpRamp) return 0x80070057; // DDERR_INVALIDPARAMS
    uint32_t surfAddr = DDraw::Host::GetEngine()->Read32((uint32_t)(uintptr_t)self + 4);
    const GammaRamp& ramp = RampForSurface(surfAddr);
    DDraw::Host::GetEngine()->WriteBlock((uint32_t)(uintptr_t)lpRamp, ramp.data(), sizeof(ramp));
    return 0; // DD_OK
}

int DDraw::MyDDGamma_SetGammaRamp(void* self, uint32_t dwFlags, void* lpRamp) {
    LOG_INFO << "[DDraw] IDirectDrawGammaControl::SetGammaRamp" << std::endl;
    if (!DDraw::Host::GetEngine() || !self || !lpRamp) return 0x80070057; // DDERR_INVALIDPARAMS
    uint32_t surfAddr = DDraw::Host::GetEngine()->Read32((uint32_t)(uintptr_t)self + 4);
    uint8_t* src = DDraw::Host::GetEngine()->GetPointer((uint32_t)(uintptr_t)lpRamp);
    if (!src) return 0x80070057;
    // Stored for GetGammaRamp round-trips; not applied to presentation yet.
    memcpy(RampForSurface(surfAddr).data(), src, sizeof(GammaRamp));
    return 0; // DD_OK
}

namespace DDraw {

static int Gamma_QueryInterface(void* self, void* riid, void** ppvObj) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return 0x80004005; // E_FAIL
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return DDraw::MyDDS_QueryInterface((void*)(uintptr_t)surfAddr, riid, ppvObj);
}

static uint32_t Gamma_AddRef(void* self) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return 1;
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return DDrawSurfaceInternal::GammaAddRef(surfAddr); // its own count (Windows)
}

static uint32_t Gamma_Release(void* self) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return 1;
    uint32_t surfAddr = engine->Read32((uint32_t)(uintptr_t)self + 4);
    return DDrawSurfaceInternal::GammaRelease(surfAddr);
}

void CreateIDirectDrawGammaControl(uint32_t wrapperAddr, uint32_t surfAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    static uint32_t s_vtable = 0;
    if (!s_vtable) {
        s_vtable = ::guest::alloc(5 * 4);
        auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
            engine->Write32(s_vtable + idx * 4, engine->RegisterStub("ddgamma", name, hostStub, args));
        };
        reg(0, "QueryInterface", Gamma_QueryInterface, 3);
        reg(1, "AddRef",         Gamma_AddRef,         1);
        reg(2, "Release",        Gamma_Release,        1);
        reg(3, "GetGammaRamp",   DDraw::MyDDGamma_GetGammaRamp, 3);
        reg(4, "SetGammaRamp",   DDraw::MyDDGamma_SetGammaRamp, 3);
    }

    engine->Write32(wrapperAddr, s_vtable);
    engine->Write32(wrapperAddr + 4, surfAddr);
}

} // namespace DDraw
