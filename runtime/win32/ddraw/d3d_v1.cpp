#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "d3d_internal.h"
#include "host.h"
#include "diagnostics/log.h"
#include <algorithm>
#include <cstring>
#include <vector>
#include "ddraw_errors.h"

namespace DDraw {

static int __stdcall D3D1_QueryInterface(void* self, void* riid, void** ppvObj) {
    return D3DQueryInterface(self, riid, ppvObj);
}

static uint32_t __stdcall D3D1_AddRef(void* self) {
    return Host::MyDD_AddRef(self);
}

static uint32_t __stdcall D3D1_Release(void* self) {
    return Host::MyDD_Release(self);
}

static int __stdcall D3D1_Initialize(void* self, void* riid) {
    LOG_INFO << "[D3D1] Initialize called" << std::endl;
    return 0; // D3D_OK
}

static int __stdcall D3D1_CreateLight(void* self, void** lplpDirect3DLight, void* pUnkOuter) {
    LOG_INFO << "[D3D1] CreateLight" << std::endl;
    if (!lplpDirect3DLight || !Host::GetEngine()) return 0x80004005;
    uint32_t obj = Host::AllocateGuest(4);
    CreateIDirect3DLight(obj);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDirect3DLight, obj);
    return 0;
}

static int __stdcall D3D1_CreateMaterial(void* self, void** lplpDirect3DMaterial, void* pUnkOuter) {
    LOG_INFO << "[D3D1] CreateMaterial" << std::endl;
    if (!lplpDirect3DMaterial || !Host::GetEngine()) return 0x80004005;
    uint32_t obj = Host::AllocateGuest(4);
    CreateIDirect3DMaterial(obj, 1);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDirect3DMaterial, obj);
    return 0;
}

static int __stdcall D3D1_CreateViewport(void* self, void** lplpDirect3DViewport, void* pUnkOuter) {
    LOG_INFO << "[D3D1] CreateViewport" << std::endl;
    if (!lplpDirect3DViewport || !Host::GetEngine()) return 0x80004005;
    uint32_t obj = Host::AllocateGuest(4);
    CreateIDirect3DViewport(obj);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)lplpDirect3DViewport, obj);
    return 0;
}

static int __stdcall D3D1_FindDevice(void* self, void* lpD3DFindDeviceSearch, void* lpD3DFindDeviceResult) {
    LOG_INFO << "[D3D1] FindDevice" << std::endl;
    return D3DInternal::FindDevice((uint32_t)(uintptr_t)lpD3DFindDeviceSearch, (uint32_t)(uintptr_t)lpD3DFindDeviceResult, 1);
}

struct LegacyTransformCaps { uint32_t dwSize, dwCaps; };
struct LegacyLightingCaps { uint32_t dwSize, dwCaps, dwLightingModel, dwNumLights; };
struct LegacyPrimCaps {
    uint32_t dwSize, dwMiscCaps, dwRasterCaps, dwZCmpCaps, dwSrcBlendCaps, dwDestBlendCaps;
    uint32_t dwAlphaCmpCaps, dwShadeCaps, dwTextureCaps, dwTextureFilterCaps, dwTextureBlendCaps, dwTextureAddressCaps;
    uint32_t dwStippleWidth, dwStippleHeight;
};
struct LegacyDeviceDesc {
    uint32_t dwSize, dwFlags, dcmColorModel, dwDevCaps;
    LegacyTransformCaps dtcTransformCaps;
    uint32_t bClipping;
    LegacyLightingCaps dlcLightingCaps;
    LegacyPrimCaps dpcLineCaps, dpcTriCaps;
    uint32_t dwDeviceRenderBitDepth, dwDeviceZBufferBitDepth, dwMaxBufferSize, dwMaxVertexCount;
    uint32_t dwMinTextureWidth, dwMinTextureHeight, dwMaxTextureWidth, dwMaxTextureHeight;
    uint32_t dwMinStippleWidth, dwMaxStippleWidth, dwMinStippleHeight, dwMaxStippleHeight;
};

// Blanket 0xFF caps also claim D3DPRASTERCAPS_ZBUFFERLESSHSR (PowerVR). Tomb Raider II
// then never creates a z-buffer and draws Lara against depth nothing clears.
static void ClearZBufferlessHsr(LegacyDeviceDesc* desc) {
    constexpr uint32_t kD3DPRASTERCAPS_ZBUFFERLESSHSR = 0x00008000;
    desc->dpcLineCaps.dwRasterCaps &= ~kD3DPRASTERCAPS_ZBUFFERLESSHSR;
    desc->dpcTriCaps.dwRasterCaps &= ~kD3DPRASTERCAPS_ZBUFFERLESSHSR;
}

static void FillLegacyDeviceDesc(LegacyDeviceDesc* desc, bool isHal, bool isHel, bool isRgb) {
    if (!desc) return;
    std::memset(desc, 0, sizeof(*desc));
    desc->dwSize = 252;  // D3DDEVICEDESC_V3 size (covers all versions)
    desc->dwFlags = isRgb ? 0 : 0x000007FF;
    desc->dcmColorModel = (isRgb || isHel) ? 0 : 2; // D3DCOLOR_RGB; Driver rejects anything else
    desc->dwDevCaps = 0x00000800 | 0x00000400 | 0x00000010 | 0x00000020 | 0x00000001 |
                      0x00001000 | 0x00000200 | 0x00000040 | 0x00000080;
    if (isHal) desc->dwDevCaps |= 0x00080000 | 0x00010000 | 0x00002000 | 0x00008000;
    if (isHel) desc->dwDevCaps &= ~(0x00010000 | 0x00002000 | 0x00008000);
    desc->dtcTransformCaps.dwSize = sizeof(LegacyTransformCaps);
    desc->dtcTransformCaps.dwCaps = 0x00000001;
    desc->bClipping = 1;
    desc->dlcLightingCaps.dwSize = sizeof(LegacyLightingCaps);
    desc->dlcLightingCaps.dwCaps = 0x00000007;
    desc->dlcLightingCaps.dwLightingModel = 0x00000001;
    desc->dlcLightingCaps.dwNumLights = 8;
    LegacyPrimCaps prim = {};
    prim.dwSize = sizeof(LegacyPrimCaps);
    prim.dwMiscCaps = 0x00000072;
    prim.dwRasterCaps = 0x003373B1;
    prim.dwZCmpCaps = 0x000000FF;
    prim.dwSrcBlendCaps = 0x00001FFF;
    prim.dwDestBlendCaps = 0x00001FFF;
    prim.dwAlphaCmpCaps = 0x000000FF;
    prim.dwShadeCaps = 0x000C528A;
    prim.dwTextureCaps = 0x0000001D;
    prim.dwTextureFilterCaps = 0x0703073F;
    prim.dwTextureBlendCaps = 0x000000FF;
    prim.dwTextureAddressCaps = 0x0000001F;
    prim.dwStippleWidth = 32;
    prim.dwStippleHeight = 32;
    if (isRgb) {
        prim.dwTextureCaps &= ~0x00000001;
        if (isHel) prim.dwTextureCaps |= 0x00000002;
    }
    desc->dpcLineCaps = prim;
    desc->dpcTriCaps = prim;
    desc->dwDeviceRenderBitDepth = 0x00000700;
    desc->dwDeviceZBufferBitDepth = 0x00000600;
    desc->dwMaxVertexCount = 0x0000FFFF;
    desc->dwMinTextureWidth = 1;
    desc->dwMinTextureHeight = 1;
    desc->dwMaxTextureWidth = 2048;
    desc->dwMaxTextureHeight = 2048;
    desc->dwMinStippleWidth = 1;
    desc->dwMaxStippleWidth = 32;
    desc->dwMinStippleHeight = 1;
    desc->dwMaxStippleHeight = 32;
}

int D3DInternal::WriteLegacyDeviceCaps(uint32_t halDescAddr, uint32_t helDescAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine || !halDescAddr || !helDescAddr) return DDERR_INVALIDPARAMS;
    auto validSize = [&](uint32_t addr) {
        const uint32_t size = engine->Read32(addr);
        return size == 0xAC || size == 0xCC || size == 0xFC;
    };
    if (!validSize(halDescAddr) || !validSize(helDescAddr)) return DDERR_INVALIDPARAMS;
    bool forceMask = Host::GetInstance() &&
                     Host::GetInstance()->GetGameSettings().forceD3DEnumMask;
    auto write = [&](uint32_t addr, bool isHel) {
        if (!addr) return;
        auto* guestDesc = (uint8_t*)engine->GetPointer(addr);
        if (!guestDesc) return;
        // Copy only the caller's dwSize: Wipeout 2097 passes DX3-sized (0xAC) stack
        // locals, and the full DX5 layout overran into its return address.
        uint32_t callerSize;
        std::memcpy(&callerSize, guestDesc, sizeof(callerSize));
        bool knownSize = callerSize == 0xAC || callerSize == 0xCC || callerSize == 0xFC;
        LegacyDeviceDesc desc;
        if (forceMask) {
            std::memset(&desc, 0xFF, sizeof(desc));
            desc.dwSize = 252;
            desc.dcmColorModel = 2; // D3DCOLOR_RGB
            desc.dwDevCaps = 0x000FFFFF;
            ClearZBufferlessHsr(&desc);
        } else {
            // Blanket 0xFF caps also claim D3DPRASTERCAPS_ZBUFFERLESSHSR (PowerVR),
            // which V-Rally rejects as "not enough 3D capabilities".
            FillLegacyDeviceDesc(&desc, true, isHel, false);
        }
        if (knownSize) desc.dwSize = callerSize;
        size_t copySize = knownSize ? std::min<size_t>(callerSize, sizeof(desc)) : sizeof(desc);
        std::memcpy(guestDesc, &desc, copySize);
    };
    write(halDescAddr, false);
    write(helDescAddr, true);
    return DD_OK;
}

// --- IDirect3D/2/3 devices: EnumDevices and FindDevice --------------------
//
// What XP reports, per the ddraw1/2/4 tests (test_enum_devices_caps_callback,
// test_find_device): IDirect3D lists Ramp, RGB, HAL; IDirect3D2 adds MMX;
// IDirect3D3 lists RGB and HAL. Each version's D3DDEVICEDESC has its own size
// (172, 204, 252). A software device's HAL desc is empty (sizes only); the HAL
// device's HEL desc holds only its colour model/caps/transform/lighting/clip.

struct LegacyDeviceDescV3 {
    LegacyDeviceDesc base; // the 204-byte D3DDEVICEDESC_V2 part
    uint32_t dwMaxTextureRepeat, dwMaxTextureAspectRatio, dwMaxAnisotropy;
    float dvGuardBandLeft, dvGuardBandTop, dvGuardBandRight, dvGuardBandBottom, dvExtentsAdjust;
    uint32_t dwStencilCaps, dwFVFCaps, dwTextureOpCaps;
    uint16_t wMaxTextureBlendStages, wMaxSimultaneousTextures;
};
static_assert(sizeof(LegacyDeviceDesc) == 204, "D3DDEVICEDESC_V2 is 204 bytes");
static_assert(sizeof(LegacyDeviceDescV3) == 252, "D3DDEVICEDESC (V3) is 252 bytes");

enum class LegacyDevice { Ramp, Rgb, Hal, Mmx };

struct LegacyDeviceInfo {
    LegacyDevice kind;
    uint8_t guid[16];
    const char* description;
    const char* name;
};

static const LegacyDeviceInfo kLegacyDevices[] = {
    {LegacyDevice::Ramp, {0x20,0x6B,0x08,0xF2, 0x9F,0x25, 0xCF,0x11, 0xA3,0x1A,0x00,0xAA,0x00,0xB9,0x33,0x56},
     "Microsoft Direct3D Mono(Ramp) Software Emulation", "Ramp Emulation"},
    {LegacyDevice::Rgb,  {0x60,0x5C,0x66,0xA4, 0x73,0x26, 0xCF,0x11, 0xA3,0x1A,0x00,0xAA,0x00,0xB9,0x33,0x56},
     "Microsoft Direct3D RGB Software Emulation", "RGB Emulation"},
    {LegacyDevice::Hal,  {0xE0,0x3D,0xE6,0x84, 0xAA,0x46, 0xCF,0x11, 0x81,0x6F,0x00,0x00,0xC0,0x20,0x15,0x6E},
     "Microsoft Direct3D Hardware acceleration through Direct3D HAL", "Direct3D HAL"},
    {LegacyDevice::Mmx,  {0xA1,0x49,0x19,0x88, 0xF3,0xD6, 0xD0,0x11, 0x89,0xAB,0x00,0xA0,0xC9,0x05,0x41,0x29},
     "Microsoft Direct3D MMX Software Emulation", "MMX Emulation"},
};

// The devices an IDirect3D version lists, in enumeration order.
static std::vector<const LegacyDeviceInfo*> LegacyDeviceList(int d3dVersion) {
    std::vector<const LegacyDeviceInfo*> list;
    auto add = [&](LegacyDevice k) {
        for (const auto& d : kLegacyDevices) if (d.kind == k) list.push_back(&d);
    };
    if (d3dVersion >= 3) {
        add(LegacyDevice::Rgb); add(LegacyDevice::Hal);
    } else {
        add(LegacyDevice::Ramp); add(LegacyDevice::Rgb); add(LegacyDevice::Hal);
        if (d3dVersion == 2) add(LegacyDevice::Mmx);
    }
    return list;
}

static uint32_t LegacyDescSize(int d3dVersion) {
    return d3dVersion <= 1 ? 172u : (d3dVersion == 2 ? 204u : 252u);
}

// An empty desc: only the size fields.
static void EmptyLegacyDesc(LegacyDeviceDescV3& d, uint32_t size) {
    std::memset(&d, 0, sizeof(d));
    d.base.dwSize = size;
    d.base.dtcTransformCaps.dwSize = sizeof(LegacyTransformCaps);
    d.base.dlcLightingCaps.dwSize = sizeof(LegacyLightingCaps);
    d.base.dpcLineCaps.dwSize = sizeof(LegacyPrimCaps);
    d.base.dpcTriCaps.dwSize = sizeof(LegacyPrimCaps);
}

static void FillV3Extension(LegacyDeviceDescV3& d) {
    d.dwMaxTextureRepeat = 8192;
    d.dwMaxTextureAspectRatio = 8192;
    d.dwMaxAnisotropy = 16;
    d.dvGuardBandLeft = -32768.0f;
    d.dvGuardBandTop = -32768.0f;
    d.dvGuardBandRight = 32768.0f;
    d.dvGuardBandBottom = 32768.0f;
    d.dvExtentsAdjust = 0.0f;
    d.dwStencilCaps = 0x000000FF;
    d.dwFVFCaps = 8;
    d.dwTextureOpCaps = 0x00FFFFFF;
    d.wMaxTextureBlendStages = 3; // d3d7_simple.frag runs stages 0-2
    d.wMaxSimultaneousTextures = 3;
}

static void BuildLegacyDescs(LegacyDevice kind, int d3dVersion, LegacyDeviceDescV3& hal, LegacyDeviceDescV3& hel) {
    const uint32_t size = LegacyDescSize(d3dVersion);
    EmptyLegacyDesc(hal, size);
    EmptyLegacyDesc(hel, size);
    if (Host::GetInstance() && Host::GetInstance()->GetGameSettings().forceD3DEnumMask) {
        // Per-game override: every caps bit set, so the game's checks accept any device.
        for (LegacyDeviceDescV3* d : {&hal, &hel}) {
            std::memset(d, 0xFF, sizeof(*d));
            d->base.dwSize = size;
            d->base.dcmColorModel = 2; // D3DCOLOR_RGB
            d->base.dwDevCaps = 0x000FFFFF;
            ClearZBufferlessHsr(&d->base);
        }
        hel.base.dwDevCaps &= ~(0x00010000u | 0x00020000u | 0x00080000u | 0x00002000u | 0x00008000u);
        return;
    }
    if (kind == LegacyDevice::Hal) {
        FillLegacyDeviceDesc(&hal.base, true, false, false);
        hal.base.dwSize = size;
        FillV3Extension(hal);
        // The HAL device's HEL desc: COLORMODEL|DEVCAPS|TRANSFORMCAPS|LIGHTINGCAPS|BCLIPPING,
        // colour model 0, FLOATTLVERTEX, no lights, no primitive caps.
        hel.base.dwFlags = 0x0000001F;
        hel.base.dwDevCaps = 0x00000001; // D3DDEVCAPS_FLOATTLVERTEX
        hel.base.dtcTransformCaps.dwCaps = 0x00000001; // D3DTRANSFORMCAPS_CLIP
        hel.base.bClipping = 1;
        hel.base.dlcLightingCaps.dwCaps = 0x0000000F; // POINT|SPOT|DIRECTIONAL|PARALLELPOINT
        hel.base.dlcLightingCaps.dwLightingModel = 0x00000001; // D3DLIGHTINGMODEL_RGB
        hel.base.dwMaxVertexCount = hal.base.dwMaxVertexCount;
        return;
    }
    // Software devices: everything in the HEL desc.
    FillLegacyDeviceDesc(&hel.base, false, true, true);
    hel.base.dwSize = size;
    // COLORMODEL|DEVCAPS|TRANSFORMCAPS|LIGHTINGCAPS|BCLIPPING|TRICAPS|RENDERBITDEPTH|
    // ZBUFFERBITDEPTH|MAXBUFFERSIZE|MAXVERTEXCOUNT, and LINECAPS from IDirect3D3.
    hel.base.dwFlags = d3dVersion >= 3 ? 0x000007FF : 0x000007DF;
    // FLOATTLVERTEX|EXECUTESYSTEMMEMORY|TLVERTEXSYSTEMMEMORY|TEXTURESYSTEMMEMORY|DRAWPRIMTLVERTEX,
    // plus SORTINCREASINGZ|SORTEXACT before IDirect3D3.
    hel.base.dwDevCaps = d3dVersion >= 3 ? 0x00000551 : 0x0000055B;
    hel.base.dcmColorModel = kind == LegacyDevice::Ramp ? 1u /*D3DCOLOR_MONO*/ : 2u /*D3DCOLOR_RGB*/;
    if (kind == LegacyDevice::Ramp) hel.base.dlcLightingCaps.dwLightingModel = 0x00000002; // D3DLIGHTINGMODEL_MONO
    for (LegacyPrimCaps* p : {&hel.base.dpcLineCaps, &hel.base.dpcTriCaps})
        p->dwTextureCaps |= 0x00000003; // D3DPTEXTURECAPS_PERSPECTIVE | POW2
    if (d3dVersion >= 3) FillV3Extension(hel);
}

// Writes a desc into a guest slot of slotSize bytes; dwSize stays the version's.
static void WriteLegacyDesc(Guest* engine, uint32_t addr, const LegacyDeviceDescV3& d, uint32_t slotSize) {
    const uint32_t n = std::min<uint32_t>(slotSize, d.base.dwSize);
    engine->WriteBlock(addr, &d, n);
}

int D3DInternal::LegacyEnumDevices(int d3dVersion, uint32_t callbackAddr, uint32_t contextAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return DDERR_GENERIC;
    if (!callbackAddr) return DDERR_INVALIDPARAMS;
    const auto list = LegacyDeviceList(d3dVersion);
    // Guest buffers per device, kept across calls (callbacks may hold the strings).
    struct Slot { uint32_t guid = 0, desc = 0, name = 0, hal = 0, hel = 0; };
    static Slot slots[4];
    for (const LegacyDeviceInfo* dev : list) {
        Slot& slot = slots[dev - kLegacyDevices];
        if (!slot.guid) {
            slot.guid = Host::AllocateGuest(16);
            slot.desc = Host::AllocateGuest(128);
            slot.name = Host::AllocateGuest(64);
            slot.hal = Host::AllocateGuest(sizeof(LegacyDeviceDescV3));
            slot.hel = Host::AllocateGuest(sizeof(LegacyDeviceDescV3));
        }
        engine->WriteBlock(slot.guid, dev->guid, 16);
        engine->WriteBlock(slot.desc, dev->description, (uint32_t)std::strlen(dev->description) + 1);
        engine->WriteBlock(slot.name, dev->name, (uint32_t)std::strlen(dev->name) + 1);
        LegacyDeviceDescV3 hal, hel;
        BuildLegacyDescs(dev->kind, d3dVersion, hal, hel);
        WriteLegacyDesc(engine, slot.hal, hal, sizeof(LegacyDeviceDescV3));
        WriteLegacyDesc(engine, slot.hel, hel, sizeof(LegacyDeviceDescV3));
        // LPD3DENUMDEVICESCALLBACK(GUID*, description, name, HAL desc, HEL desc, context)
        std::vector<uint32_t> args = {slot.guid, slot.desc, slot.name, slot.hal, slot.hel, contextAddr};
        const uint32_t ret = engine->InvokeGuest(callbackAddr, args);
        LOG_INFO << "[D3D" << d3dVersion << "] EnumDevices callback for " << dev->name
                 << " returned 0x" << std::hex << ret << std::dec << std::endl;
        if (ret == 0) break; // DDENUMRET_CANCEL
    }
    return DD_OK;
}

int D3DInternal::FindDevice(uint32_t searchAddr, uint32_t resultAddr, int d3dVersion) {
    Guest* engine = Host::GetEngine();
    if (!engine || !searchAddr || !resultAddr) return DDERR_INVALIDPARAMS;
    // D3DFINDDEVICESEARCH: dwSize, dwFlags, bHardware, dcmColorModel, guid (+16), dwCaps, dpcPrimCaps.
    constexpr uint32_t kSearchSize = 92;
    const uint32_t searchSize = engine->Read32(searchAddr);
    const uint32_t resultSize = engine->Read32(resultAddr);
    // D3DFINDDEVICERESULT holds two descs of the caller's SDK: DX3, DX5 or DX6 sizes.
    if (searchSize != kSearchSize || (resultSize != 20 + 2 * 172 && resultSize != 20 + 2 * 204 &&
                                      resultSize != 20 + 2 * 252)) {
        return DDERR_INVALIDPARAMS;
    }
    const uint32_t flags = engine->Read32(searchAddr + 4);
    const bool hardware = engine->Read32(searchAddr + 8) != 0;
    uint8_t guid[16];
    const uint8_t* guidPtr = engine->GetPointer(searchAddr + 16);
    if (!guidPtr) return DDERR_INVALIDPARAMS;
    std::memcpy(guid, guidPtr, 16);
    const auto list = LegacyDeviceList(d3dVersion);
    const LegacyDeviceInfo* found = nullptr;
    if (flags & 0x00000002) { // D3DFDS_GUID
        for (const LegacyDeviceInfo* d : list)
            if (std::memcmp(d->guid, guid, 16) == 0) found = d;
        if (!found) return DDERR_NOTFOUND;
    } else {
        // D3DFDS_HARDWARE picks the HAL or a software device; the colour model
        // and caps criteria are ignored (test_find_device).
        const bool wantHal = !(flags & 0x00000004) || hardware;
        for (const LegacyDeviceInfo* d : list)
            if ((d->kind == LegacyDevice::Hal) == wantHal && (!found || d->kind == LegacyDevice::Rgb)) found = d;
    }
    if (!found) return DDERR_NOTFOUND;
    LegacyDeviceDescV3 hal, hel;
    BuildLegacyDescs(found->kind, d3dVersion, hal, hel);
    const uint32_t slot = (resultSize - 20) / 2;
    engine->WriteBlock(resultAddr + 4, found->guid, 16);
    WriteLegacyDesc(engine, resultAddr + 20, hal, slot);
    WriteLegacyDesc(engine, resultAddr + 20 + slot, hel, slot);
    LOG_INFO << "[D3D" << d3dVersion << "] FindDevice matched " << found->name << std::endl;
    return D3D_OK;
}

static int __stdcall D3D1_EnumDevices(void* self, void* lpEnumDevicesCallback, void* lpContext) {
    LOG_INFO << "[D3D1] EnumDevices called" << std::endl;
    return D3DInternal::LegacyEnumDevices(1, (uint32_t)(uintptr_t)lpEnumDevicesCallback, (uint32_t)(uintptr_t)lpContext);
}

// Factory
void CreateIDirect3DV1(uint32_t objAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    uint32_t vtable = Host::AllocateGuest(9 * 4); // IDirect3D has 9 methods
    
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3d_v1", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0, "QueryInterface", D3D1_QueryInterface, 3);
    reg(1, "AddRef", D3D1_AddRef, 1);
    reg(2, "Release", D3D1_Release, 1);
    reg(3, "Initialize", D3D1_Initialize, 2);
    reg(4, "EnumDevices", D3D1_EnumDevices, 3);
    reg(5, "CreateLight", D3D1_CreateLight, 3);
    reg(6, "CreateMaterial", D3D1_CreateMaterial, 3);
    reg(7, "CreateViewport", D3D1_CreateViewport, 3);
    reg(8, "FindDevice", D3D1_FindDevice, 3);
    
    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
