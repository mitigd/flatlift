#include "ddraw_interfaces.h"
#include "d3d_internal.h"
#include "sphere_visibility.h"
#include "surface_main.h"
#include "diagnostics/log.h"
#include "host.h"
#ifndef FL_STATIC_LIFT
#include <asmjit/asmjit.h>
#endif
#include <string>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <vector>
#include "ddraw_errors.h"

namespace DDraw {

// --- IDirect3DDevice7 Implementation ---

static int __stdcall D3DDevice7_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DeviceQueryInterface(self, riid, ppvObj, 7);
}

static uint32_t __stdcall D3DDevice7_AddRef(void* self) {
    return DeviceAddRef(self, 7);
}

static uint32_t __stdcall D3DDevice7_Release(void* self) {
    return DeviceRelease(self, 7);
}

static int __stdcall D3DDevice7_SetClipStatus(void* self, void* clip_status) {
    return D3DInternal::SetClipStatus((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)clip_status);
}

static int __stdcall D3DDevice7_GetClipStatus(void* self, void* clip_status) {
    return D3DInternal::GetClipStatus((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)clip_status);
}

static int __stdcall D3DDevice7_DrawPrimitiveStrided(void* self, uint32_t primitiveType, uint32_t fvf, void* strided_data, uint32_t vertexCount, uint32_t flags) {
    return D3DInternal::DrawPrimitiveStrided((uint32_t)(uintptr_t)self, primitiveType, fvf,
                                             (uint32_t)(uintptr_t)strided_data, vertexCount, flags);
}

static int __stdcall D3DDevice7_DrawIndexedPrimitiveStrided(void* self, uint32_t primitiveType, uint32_t fvf, void* strided_data, uint32_t vertexCount, uint16_t* indices, uint32_t indexCount, uint32_t flags) {
    return D3DInternal::DrawIndexedPrimitiveStrided((uint32_t)(uintptr_t)self, primitiveType, fvf,
                                                    (uint32_t)(uintptr_t)strided_data, vertexCount,
                                                    (uint32_t)(uintptr_t)indices, indexCount, flags);
}

// GetCaps returns D3DDEVICEDESC7 with valid capabilities
static int __stdcall D3DDevice7_GetCaps(void* self, void* lpD3DDevDesc) {
    Guest* engine = Host::GetEngine();
    if (!engine || !lpD3DDevDesc) return DDERR_INVALIDPARAMS;
    D3DDeviceState* state = D3DInternal::GetDeviceState((uint32_t)(uintptr_t)self);
    if (!state) return DDERR_INVALIDOBJECT;

    LOG_INFO << "[D3DDevice7] GetCaps lpDesc=0x" << std::hex << (uintptr_t)lpD3DDevDesc
             << " devCaps=0x" << state->deviceDevCaps << std::dec << std::endl;
    D3DInternal::WriteDeviceDesc7Caps((uint32_t)(uintptr_t)lpD3DDevDesc, false, state->deviceGuid, state->deviceDevCaps);
    return 0; // D3D_OK
}

static int __stdcall D3DDevice7_BeginScene(void* self) {
    return D3DInternal::BeginScene((uint32_t)(uintptr_t)self);
}

static int __stdcall D3DDevice7_EndScene(void* self) {
    return D3DInternal::EndScene((uint32_t)(uintptr_t)self);
}

// dvZ arrives as raw bits: host stubs get integer-register arguments, so a `float`
// parameter would be read from XMM0 instead of the guest's value.
static int __stdcall D3DDevice7_Clear(void* self, uint32_t count, void* rects, uint32_t flags, uint32_t color, uint32_t zBits, uint32_t stencil) {
    float z;
    std::memcpy(&z, &zBits, sizeof(z));
    return D3DInternal::Clear((uint32_t)(uintptr_t)self, count, (uint32_t)(uintptr_t)rects, flags, color, z, stencil);
}

static int __stdcall D3DDevice7_DrawPrimitive(void* self, uint32_t primitiveType, uint32_t fvf, void* vertices, uint32_t vertexCount, uint32_t flags) {
    return D3DInternal::DrawPrimitive((uint32_t)(uintptr_t)self, primitiveType, fvf, (uint32_t)(uintptr_t)vertices, vertexCount, flags);
}

static int __stdcall D3DDevice7_DrawIndexedPrimitive(void* self, uint32_t primitiveType, uint32_t fvf, void* vertices, uint32_t vertexCount, void* indices, uint32_t indexCount, uint32_t flags) {
    return D3DInternal::DrawIndexedPrimitive((uint32_t)(uintptr_t)self, primitiveType, fvf,
        (uint32_t)(uintptr_t)vertices, vertexCount, (uint32_t)(uintptr_t)indices, indexCount, flags);
}

static int __stdcall D3DDevice7_DrawPrimitiveVB(void* self, uint32_t primitiveType, void* vb, uint32_t startVertex, uint32_t vertexCount, uint32_t flags) {
    return D3DInternal::DrawPrimitiveVB((uint32_t)(uintptr_t)self, primitiveType, (uint32_t)(uintptr_t)vb, startVertex, vertexCount, flags);
}

static int __stdcall D3DDevice7_DrawIndexedPrimitiveVB(void* self, uint32_t primitiveType, void* vb, uint32_t startVertex, uint32_t vertexCount, void* indices, uint32_t indexCount, uint32_t flags) {
    return D3DInternal::DrawIndexedPrimitiveVB((uint32_t)(uintptr_t)self, primitiveType, (uint32_t)(uintptr_t)vb, startVertex, vertexCount, (uint32_t)(uintptr_t)indices, indexCount, flags);
}

static int __stdcall D3DDevice7_SetRenderTarget(void* self, void* surf, uint32_t flags) {
    return D3DInternal::SetRenderTarget((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)surf, flags);
}

static int __stdcall D3DDevice7_GetRenderTarget(void* self, void** surf) {
    return D3DInternal::GetRenderTarget((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)surf);
}

static int __stdcall D3DDevice7_EnumTextureFormats(void* self, void* callback, void* context) {
    return D3DInternal::EnumTextureFormats((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)callback, (uint32_t)(uintptr_t)context);
}

static int __stdcall D3DDevice7_SetTexture(void* self, uint32_t stage, void* surf) {
    return D3DInternal::SetTexture((uint32_t)(uintptr_t)self, stage, (uint32_t)(uintptr_t)surf);
}

static int __stdcall D3DDevice7_GetTexture(void* self, uint32_t stage, void** surf) {
    return D3DInternal::GetTexture((uint32_t)(uintptr_t)self, stage, (uint32_t)(uintptr_t)surf);
}

static int __stdcall D3DDevice7_SetTextureStageState(void* self, uint32_t stage, uint32_t stateType, uint32_t value) {
    return D3DInternal::SetTextureStageState((uint32_t)(uintptr_t)self, stage, stateType, value);
}

static int __stdcall D3DDevice7_GetTextureStageState(void* self, uint32_t stage, uint32_t stateType, uint32_t* value) {
    return D3DInternal::GetTextureStageState((uint32_t)(uintptr_t)self, stage, stateType, (uint32_t)(uintptr_t)value);
}

static int __stdcall D3DDevice7_GetDirect3D(void* self, void** d3d) {
    return D3DInternal::GetDirect3D((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)d3d, 7);
}

static int __stdcall D3DDevice7_SetClipPlane(void* self, uint32_t idx, float* plane) {
    return D3DInternal::SetClipPlane((uint32_t)(uintptr_t)self, idx, (uint32_t)(uintptr_t)plane);
}

static int __stdcall D3DDevice7_GetClipPlane(void* self, uint32_t idx, float* plane) {
    return D3DInternal::GetClipPlane((uint32_t)(uintptr_t)self, idx, (uint32_t)(uintptr_t)plane);
}

static int __stdcall D3DDevice7_BeginStateBlock(void* self) {
    return D3DInternal::BeginStateBlock((uint32_t)(uintptr_t)self);
}

static int __stdcall D3DDevice7_EndStateBlock(void* self, uint32_t* handle) {
    return D3DInternal::EndStateBlock((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)handle);
}

static int __stdcall D3DDevice7_CreateStateBlock(void* self, uint32_t type, uint32_t* handle) {
    return D3DInternal::CreateStateBlock((uint32_t)(uintptr_t)self, type, (uint32_t)(uintptr_t)handle);
}

static int __stdcall D3DDevice7_ApplyStateBlock(void* self, uint32_t handle) {
    return D3DInternal::ApplyStateBlock((uint32_t)(uintptr_t)self, handle);
}

static int __stdcall D3DDevice7_CaptureStateBlock(void* self, uint32_t handle) {
    return D3DInternal::CaptureStateBlock((uint32_t)(uintptr_t)self, handle);
}

static int __stdcall D3DDevice7_DeleteStateBlock(void* self, uint32_t handle) {
    return D3DInternal::DeleteStateBlock((uint32_t)(uintptr_t)self, handle);
}

// --- State tracking vtable stubs ---

static int __stdcall D3DDevice7_SetTransform(void* self, uint32_t stateType, void* matrix) {
    return D3DInternal::SetTransform((uint32_t)(uintptr_t)self, stateType, (uint32_t)(uintptr_t)matrix);
}

static int __stdcall D3DDevice7_GetTransform(void* self, uint32_t stateType, void* matrix) {
    return D3DInternal::GetTransform((uint32_t)(uintptr_t)self, stateType, (uint32_t)(uintptr_t)matrix);
}

static int __stdcall D3DDevice7_MultiplyTransform(void* self, uint32_t stateType, void* matrix) {
    return D3DInternal::MultiplyTransform((uint32_t)(uintptr_t)self, stateType, (uint32_t)(uintptr_t)matrix);
}

static int __stdcall D3DDevice7_SetViewport(void* self, void* viewport) {
    return D3DInternal::SetViewport((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)viewport);
}

static int __stdcall D3DDevice7_GetViewport(void* self, void* viewport) {
    return D3DInternal::GetViewport((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)viewport);
}

static int __stdcall D3DDevice7_SetMaterial(void* self, void* material) {
    return D3DInternal::SetMaterial((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)material);
}

static int __stdcall D3DDevice7_GetMaterial(void* self, void* material) {
    return D3DInternal::GetMaterial((uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)material);
}

static int __stdcall D3DDevice7_SetLight(void* self, uint32_t lightIndex, void* light) {
    return D3DInternal::SetLight((uint32_t)(uintptr_t)self, lightIndex, (uint32_t)(uintptr_t)light);
}

static int __stdcall D3DDevice7_GetLight(void* self, uint32_t lightIndex, void* light) {
    return D3DInternal::GetLight((uint32_t)(uintptr_t)self, lightIndex, (uint32_t)(uintptr_t)light);
}

static int __stdcall D3DDevice7_SetRenderState(void* self, uint32_t state, uint32_t value) {
    return D3DInternal::SetRenderState((uint32_t)(uintptr_t)self, state, value);
}

static int __stdcall D3DDevice7_GetRenderState(void* self, uint32_t state, uint32_t* value) {
    return D3DInternal::GetRenderState((uint32_t)(uintptr_t)self, state, (uint32_t)(uintptr_t)value);
}

static int __stdcall D3DDevice7_LightEnable(void* self, uint32_t lightIndex, uint32_t enable) {
    return D3DInternal::LightEnable((uint32_t)(uintptr_t)self, lightIndex, enable);
}

static int __stdcall D3DDevice7_GetLightEnable(void* self, uint32_t lightIndex, uint32_t* enable) {
    return D3DInternal::GetLightEnable((uint32_t)(uintptr_t)self, lightIndex, (uint32_t)(uintptr_t)enable);
}

// D3DDEVINFOID values (from d3dtypes.h)
#define D3DDEVINFOID_TEXTUREMANAGER    1
#define D3DDEVINFOID_D3DTEXTUREMANAGER 2
#define D3DDEVINFOID_TEXTURING         3

static int __stdcall D3DDevice7_GetInfo(void* self, uint32_t infoId, void* info, uint32_t infoSize) {
    LOG_INFO << "[D3DDevice7] GetInfo id=" << infoId << " size=" << infoSize << std::endl;
    
    switch (infoId) {
        case D3DDEVINFOID_TEXTUREMANAGER:
            LOG_INFO << "[D3DDevice7] GetInfo: D3DDEVINFOID_TEXTUREMANAGER" << std::endl;
            break;
        case D3DDEVINFOID_D3DTEXTUREMANAGER:
            LOG_INFO << "[D3DDevice7] GetInfo: D3DDEVINFOID_D3DTEXTUREMANAGER" << std::endl;
            break;
        case D3DDEVINFOID_TEXTURING:
            LOG_INFO << "[D3DDevice7] GetInfo: D3DDEVINFOID_TEXTURING" << std::endl;
            break;
        default:
            LOG_INFO << "[D3DDevice7] GetInfo: unknown infoId=" << infoId << " — returning DDERR_INVALIDPARAMS" << std::endl;
            return DDERR_INVALIDPARAMS;
    }
    
    // Per MSDN: retail builds return S_FALSE for all valid info IDs.
    // Only debug runtimes fill in the info struct.
    return 1; // S_FALSE
}

static int __stdcall D3DDevice7_ValidateDevice(void* self, uint32_t* passes) {
    D3DDeviceState* state = D3DInternal::GetDeviceState((uint32_t)(uintptr_t)self);
    if (!state) { if (passes && Host::GetEngine()) Host::GetEngine()->Write32((uint32_t)(uintptr_t)passes, 0); return DDERR_INVALIDOBJECT; }
    // Check minimum viable state: render target must be set, scene must be active
    if (!state->renderTargetAddr) { if (passes && Host::GetEngine()) Host::GetEngine()->Write32((uint32_t)(uintptr_t)passes, 0); return DDERR_INVALIDPARAMS; }
    // The cascade runs until the first stage whose colour op is D3DTOP_DISABLE; the
    // pipeline has three stages, and a bump stage needs a stage after it to perturb.
    int hr = 0;
    for (uint32_t stage = 0; stage < 8 && !hr; stage++) {
        const uint32_t* tss = state->textureStageState[stage];
        const uint32_t cop = tss[D3DTSS_COLOROP], aop = tss[D3DTSS_ALPHAOP];
        if (cop <= 1) break;
        if (stage >= 3) hr = D3DERR_TOOMANYOPERATIONS;
        else if ((cop == 22 || cop == 23) && stage == 2) hr = D3DERR_UNSUPPORTEDCOLOROPERATION;
        else if (aop == 22 || aop == 23) hr = D3DERR_UNSUPPORTEDALPHAOPERATION;
    }
    if (passes && Host::GetEngine()) Host::GetEngine()->Write32((uint32_t)(uintptr_t)passes, hr ? 0 : 1);
    return hr;
}

// D3DDevice7::PreLoad — texture upload hint
static int __stdcall D3DDevice7_PreLoad(void* self, void* texture) {
    if (!texture) return DDERR_INVALIDPARAMS;
    return 0;
}

// D3DDevice7::Load — surface copy
static int __stdcall D3DDevice7_Load(void* self, void* dstSurf, void* dstPoint, void* srcSurf, void* srcRect, uint32_t flags) {
    if (!dstSurf || !srcSurf) return DDERR_INVALIDPARAMS;

    uint32_t dstSurfAddr = (uint32_t)(uintptr_t)dstSurf;
    auto witDst = DDraw::DDrawSurfaceInternal::GetSurfaceWrappers().find(dstSurfAddr);
    if (witDst != DDraw::DDrawSurfaceInternal::GetSurfaceWrappers().end()) {
        dstSurfAddr = witDst->second;
    }

    uint32_t srcSurfAddr = (uint32_t)(uintptr_t)srcSurf;
    auto witSrc = DDraw::DDrawSurfaceInternal::GetSurfaceWrappers().find(srcSurfAddr);
    if (witSrc != DDraw::DDrawSurfaceInternal::GetSurfaceWrappers().end()) {
        srcSurfAddr = witSrc->second;
    }

    DDraw::InternalSurface* dst = DDraw::DDrawSurfaceInternal::GetSurface(dstSurfAddr);
    DDraw::InternalSurface* src = DDraw::DDrawSurfaceInternal::GetSurface(srcSurfAddr);
    if (!dst || !src) return DDERR_INVALIDPARAMS;

    Guest* engine = Host::GetEngine();
    if (!engine) return DDERR_INVALIDOBJECT;

    int32_t srcRectBuf[4] = {0, 0, (int32_t)src->width, (int32_t)src->height};
    if (srcRect) {
        uint8_t* sr = engine->GetPointer((uint32_t)(uintptr_t)srcRect);
        if (!sr) return DDERR_INVALIDPARAMS;
        memcpy(srcRectBuf, sr, sizeof(srcRectBuf));
    }
    // The source rect must be non-empty and inside the source (Windows; an
    // all-zero rect is invalid, unlike a NULL one).
    if (srcRectBuf[0] < 0 || srcRectBuf[1] < 0 || srcRectBuf[0] >= srcRectBuf[2] ||
        srcRectBuf[1] >= srcRectBuf[3] || srcRectBuf[2] > (int32_t)src->width ||
        srcRectBuf[3] > (int32_t)src->height)
        return DDERR_INVALIDPARAMS;

    int32_t dstX = 0, dstY = 0;
    if (dstPoint) {
        uint8_t* dp = engine->GetPointer((uint32_t)(uintptr_t)dstPoint);
        if (!dp) return DDERR_INVALIDPARAMS;
        dstX = *(int32_t*)(dp + 0);
        dstY = *(int32_t*)(dp + 4);
    }

    // The destination's mip levels must be a subset of the source's: its top
    // level matches some source level by size, and every level below it has a
    // source level of the same size (a plain texture counts as one level).
    // Sub-levels hang off backBufferAddr while mipMapCount > 1.
    auto nextLevel = [](uint32_t addr) -> uint32_t {
        DDraw::InternalSurface* s = DDraw::DDrawSurfaceInternal::GetSurface(addr);
        return (s && s->mipMapCount > 1) ? s->backBufferAddr : 0;
    };
    auto sameSize = [](uint32_t a, uint32_t b) {
        DDraw::InternalSurface* x = DDraw::DDrawSurfaceInternal::GetSurface(a);
        DDraw::InternalSurface* y = DDraw::DDrawSurfaceInternal::GetSurface(b);
        return x && y && x->width == y->width && x->height == y->height;
    };
    uint32_t srcTop = srcSurfAddr;
    int levelOffset = 0;
    while (srcTop && !sameSize(srcTop, dstSurfAddr)) {
        srcTop = nextLevel(srcTop);
        ++levelOffset;
    }
    if (!srcTop) return DDERR_INVALIDPARAMS;
    for (uint32_t s = srcTop, d = dstSurfAddr; d; s = nextLevel(s), d = nextLevel(d)) {
        if (!s || !sameSize(s, d)) return DDERR_INVALIDPARAMS;
    }

    // Rect and point at a level below: halved per level, the rect rounded out.
    auto halve = [](int32_t r[4], int32_t& x, int32_t& y) {
        r[0] /= 2; r[1] /= 2; r[2] = (r[2] + 1) / 2; r[3] = (r[3] + 1) / 2;
        x /= 2; y /= 2;
    };
    for (int i = 0; i < levelOffset; ++i) halve(srcRectBuf, dstX, dstY);
    if (dstX < 0 || dstY < 0 || dstX + (srcRectBuf[2] - srcRectBuf[0]) > (int32_t)dst->width ||
        dstY + (srcRectBuf[3] - srcRectBuf[1]) > (int32_t)dst->height)
        return DDERR_INVALIDPARAMS;

    // Blt reads its rects from guest memory, so stage them in a guest buffer
    // (host arrays read as garbage and Unreal's textures stayed empty).
    static uint32_t s_rectScratch = 0;
    if (!s_rectScratch) s_rectScratch = Host::AllocateGuest(32);
    if (!s_rectScratch) return DDERR_INVALIDPARAMS;

    // Copy every destination level from the source level of the same size
    // (Unreal fills the whole chain of a system-memory staging texture, then
    // Loads it once).
    if (src->hasCKSrcBlt) {
        dst->hasCKSrcBlt = true;
        dst->ckSrcBltLow = src->ckSrcBltLow;
        dst->ckSrcBltHigh = src->ckSrcBltHigh;
    }
    int hr = 0;
    int32_t r[4] = {srcRectBuf[0], srcRectBuf[1], srcRectBuf[2], srcRectBuf[3]};
    int32_t px = dstX, py = dstY;
    for (uint32_t s = srcTop, d = dstSurfAddr, level = 0; s && d; s = nextLevel(s), d = nextLevel(d), ++level) {
        if (level) halve(r, px, py);
        const int32_t w = std::max(1, r[2] - r[0]), h = std::max(1, r[3] - r[1]);
        int32_t rects[8] = {px, py, px + w, py + h, r[0], r[1], r[0] + w, r[1] + h};
        engine->WriteBlock(s_rectScratch, rects, sizeof(rects));
        int levelHr = DDraw::DDrawSurfaceInternal::Blt(d, (void*)(uintptr_t)s_rectScratch, s,
                                                       (void*)(uintptr_t)(s_rectScratch + 16),
                                                       0x01000000 /*DDBLT_WAIT*/, nullptr);
        if (level == 0) hr = levelHr;
    }
    return hr;
}

static int __stdcall D3DDevice7_ComputeSphereVisibility(void* self, void* centers, void* radii, uint32_t numSpheres, uint32_t flags, uint32_t* results) {
    return ComputeSphereVisibility((uint32_t)(uintptr_t)self,
        (uint32_t)(uintptr_t)centers, (uint32_t)(uintptr_t)radii,
        numSpheres, (uint32_t)(uintptr_t)results);
}

// Native static lifts call the authoritative host methods registered below.
// Runtime-generated x86 is retained for the original VM path, not executed here.
#ifndef FL_STATIC_LIFT
// --- Inline (VM-exit-free) state setters ---
// Typing of the Dead issues ~700 state calls and ~500 ComputeSphereVisibility
// calls a frame; each trap costs a VM round trip (~4 us). These stubs run in
// the guest and store straight into the device's D3DGuestState block (address
// at this+24). Anything unusual jumps to the method's normal trap, whose host
// implementation stays authoritative. FL_D3D_INLINE=0 disables them.
namespace {
namespace ax = asmjit::x86;
namespace GL = D3DGuestLayout;

std::vector<uint8_t> AssembleStub(const std::function<void(ax::Assembler&, asmjit::Label&)>& body,
                                  uint32_t trapAddr) {
    asmjit::Environment env(asmjit::Arch::kX86);
    asmjit::CodeHolder code;
    if (code.init(env) != asmjit::kErrorOk) return {};
    ax::Assembler a(&code);
    asmjit::Label fallback = a.newLabel();
    body(a, fallback);
    a.bind(fallback);               // stack untouched: the trap sees the original call
    a.mov(ax::eax, trapAddr);
    a.jmp(ax::eax);
    if (code.flatten() != asmjit::kErrorOk || code.hasUnresolvedLinks()) return {};
    const asmjit::CodeBuffer& buf = code.textSection()->buffer();
    return std::vector<uint8_t>(buf.data(), buf.data() + buf.size());
}

// ecx = this->D3DGuestState (jumps to fallback when the device has none).
void LoadBlock(ax::Assembler& a, asmjit::Label& fallback) {
    a.mov(ax::ecx, ax::dword_ptr(ax::esp, 4));
    a.mov(ax::ecx, ax::dword_ptr(ax::ecx, GL::kDeviceStateOffset));
    a.test(ax::ecx, ax::ecx);
    a.jz(fallback);
}

// Bisecting switches (all default on; FL_D3D_INLINE=0 still turns everything off):
//   FL_D3D_SKIP=Name,Name  keep the host trap for those inline stubs (SetTransform,
//                          SetMaterial, SetRenderState, GetRenderState, DrawPrimitive,
//                          DrawPrimitiveVB, DrawIndexedPrimitive, DrawIndexedPrimitiveVB,
//                          ComputeSphereVisibility,
//                          SetTexture, GetTextureStageState, SetTextureStageState,
//                          LightEnable, VBLock). Legacy Device2/3 thunks to a skipped
//                          stub are skipped with it.
//   FL_D3D_TEXHANDLE=0     SetRenderState(TEXTUREHANDLE) goes to the host again.
//   FL_D3D_RING=0          no command ring (setters store to the block only).
//   FL_D3D_THUNKS=0        no Device2/Device3 forwarding thunks.
bool D3DSkipStub(const char* name) {
    static const std::string list = [] {
        const char* e = std::getenv("FL_D3D_SKIP");
        return std::string(",") + (e ? e : "") + ",";
    }();
    return list.find(std::string(",") + name + ",") != std::string::npos;
}

uint32_t s_ringPendingFlag = 0; // guest dword the recording stubs set (D3DInternal::RingPendingFlagAddr)
uint32_t s_handleRemapFlag = 0;  // guest dword: legacy texture handles remapped (d3dtex_v1.cpp)

// Record path helpers. ecx = block, ebx saved by the caller. ReserveRecord
// jumps to noRing when the device has no command ring, to full when the ring
// cannot take `len` more bytes (the trap then replays it and does the call on
// the host); otherwise ebx = guest address of the new record. Clobbers eax.
void ReserveRecord(ax::Assembler& a, uint32_t len, asmjit::Label& noRing, asmjit::Label& full) {
    a.cmp(ax::dword_ptr(ax::ecx, GL::kRingBase), 0);
    a.je(noRing);
    a.mov(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingWrite));
    a.lea(ax::eax, ax::ptr(ax::ebx, (int32_t)len));
    a.cmp(ax::eax, ax::dword_ptr(ax::ecx, GL::kRingSize));
    a.ja(full);
    a.add(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingBase));
}

// Publishes the record: the host replays only committed bytes.
void CommitRecord(ax::Assembler& a, uint32_t len) {
    a.add(ax::dword_ptr(ax::ecx, GL::kRingWrite), len);
    a.mov(ax::dword_ptr_abs(s_ringPendingFlag), 1);
}

// Shared shape of the setters once their arguments are validated:
//   push ebx (+extra); [record: store + append + commit] or [no ring: store];
//   pop; ret. `store(record)` emits the block write (and, with record, the
// record fields at [ebx]); args sit 4 bytes further up per saved register.
void EmitStoreOrRecord(ax::Assembler& a, asmjit::Label& fb, uint32_t len, uint16_t retBytes,
                       const std::function<void(bool record)>& store,
                       std::initializer_list<ax::Gp> extraSaved = {}) {
    asmjit::Label noRing = a.newLabel(), done = a.newLabel(), full = a.newLabel();
    std::vector<ax::Gp> saved{ax::ebx};
    saved.insert(saved.end(), extraSaved.begin(), extraSaved.end());
    auto popAll = [&] { for (auto it = saved.rbegin(); it != saved.rend(); ++it) a.pop(*it); };
    for (const ax::Gp& r : saved) a.push(r);
    ReserveRecord(a, len, noRing, full);
    store(true);
    CommitRecord(a, len);
    a.jmp(done);
    a.bind(noRing);
    store(false);
    a.bind(done);
    popAll();
    a.xor_(ax::eax, ax::eax);
    a.ret(retBytes);
    a.bind(full);
    popAll();
    a.jmp(fb);
}

// SetRenderState(this, state, value)
void EmitSetRenderState(ax::Assembler& a, asmjit::Label& fb) {
    LoadBlock(a, fb);
    a.cmp(ax::dword_ptr(ax::ecx, GL::kRecording), 0);   // state blocks record on the host
    a.jne(fb);
    a.mov(ax::edx, ax::dword_ptr(ax::esp, 8));
    a.cmp(ax::edx, D3DRENDERSTATE_MAX);
    a.jae(fb);
    a.cmp(ax::edx, 152);                                // CLIPPLANEENABLE: sphere planes change
    a.je(fb);
    // DX3-5 sampling states (TEXTUREADDRESS, TEXTUREMAG/MIN, TEXTUREADDRESSU/V) also
    // set stage 0's texture stage states, which the host does.
    for (uint32_t legacyState : {3u, 17u, 18u, 44u, 45u}) {
        a.cmp(ax::edx, legacyState);
        a.je(fb);
    }
    asmjit::Label plain = a.newLabel();
    a.cmp(ax::edx, D3DRENDERSTATE_TEXTUREHANDLE);       // also binds stage 0
    a.jne(plain);
    // Legacy (D3D2/3) games bind a texture per draw this way: KQ8 makes ~800 a frame.
    // A handle is the surface address until SwapTextureHandles remaps one, so with
    // no remap this is a render state record plus a stage 0 texture record, exactly
    // what the host does; once any remap exists the host resolves it.
    static const bool texHandleOn = [] { const char* e = std::getenv("FL_D3D_TEXHANDLE"); return !(e && e[0] == '0'); }();
    if (s_handleRemapFlag && texHandleOn) {
        a.cmp(ax::dword_ptr_abs(s_handleRemapFlag), 0);
        a.jne(fb);
        EmitStoreOrRecord(a, fb, 24, 12, [&](bool record) {
            a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));     // state (TEXTUREHANDLE)
            a.mov(ax::eax, ax::dword_ptr(ax::esp, 16));     // handle = surface
            a.mov(ax::dword_ptr(ax::ecx, ax::edx, 2, GL::kRenderState), ax::eax);
            a.mov(ax::dword_ptr(ax::ecx, GL::kTextures), ax::eax);
            if (!record) return;
            a.mov(ax::dword_ptr(ax::ebx), GL::kOpRenderState);
            a.mov(ax::dword_ptr(ax::ebx, 4), ax::edx);
            a.mov(ax::dword_ptr(ax::ebx, 8), ax::eax);
            a.mov(ax::dword_ptr(ax::ebx, 12), GL::kOpTexture);
            a.mov(ax::dword_ptr(ax::ebx, 16), 0);
            a.mov(ax::dword_ptr(ax::ebx, 20), ax::eax);
        });
    } else {
        a.jmp(fb);
    }
    a.bind(plain);
    EmitStoreOrRecord(a, fb, 12, 12, [&](bool record) {
        a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));     // state
        a.mov(ax::eax, ax::dword_ptr(ax::esp, 16));     // value
        a.mov(ax::dword_ptr(ax::ecx, ax::edx, 2, GL::kRenderState), ax::eax);
        if (!record) return;
        a.mov(ax::dword_ptr(ax::ebx), GL::kOpRenderState);
        a.mov(ax::dword_ptr(ax::ebx, 4), ax::edx);
        a.mov(ax::dword_ptr(ax::ebx, 8), ax::eax);
    });
}

// SetTextureStageState(this, stage, type, value)
void EmitSetTextureStageState(ax::Assembler& a, asmjit::Label& fb) {
    LoadBlock(a, fb);
    a.cmp(ax::dword_ptr(ax::esp, 8), 8);
    a.jae(fb);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 12));
    a.cmp(ax::eax, D3DTSS_MAX);
    a.jae(fb);
    asmjit::Label address = a.newLabel();
    a.cmp(ax::eax, D3DTSS_ADDRESS);
    a.je(address);
    EmitStoreOrRecord(a, fb, 16, 16, [&](bool record) {
        a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));     // stage
        a.mov(ax::eax, ax::dword_ptr(ax::esp, 16));     // type
        if (record) {
            a.mov(ax::dword_ptr(ax::ebx), GL::kOpTextureStageState);
            a.mov(ax::dword_ptr(ax::ebx, 4), ax::edx);
            a.mov(ax::dword_ptr(ax::ebx, 8), ax::eax);
        }
        a.shl(ax::edx, 5);                              // stage * D3DTSS_MAX
        a.add(ax::edx, ax::eax);
        a.mov(ax::eax, ax::dword_ptr(ax::esp, 20));     // value
        a.mov(ax::dword_ptr(ax::ecx, ax::edx, 2, GL::kTextureStageState), ax::eax);
        if (record) a.mov(ax::dword_ptr(ax::ebx, 12), ax::eax);
    });
    // D3DTSS_ADDRESS also sets ADDRESSU and ADDRESSV, as the host and ring replay do
    // (Gabriel Knight 3 sets it with nearly every texture).
    a.bind(address);
    EmitStoreOrRecord(a, fb, 16, 16, [&](bool record) {
        a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));     // stage
        if (record) {
            a.mov(ax::dword_ptr(ax::ebx), GL::kOpTextureStageState);
            a.mov(ax::dword_ptr(ax::ebx, 4), ax::edx);
            a.mov(ax::dword_ptr(ax::ebx, 8), D3DTSS_ADDRESS);
        }
        a.shl(ax::edx, 7);                              // stage * D3DTSS_MAX * 4
        a.mov(ax::eax, ax::dword_ptr(ax::esp, 20));     // value
        a.mov(ax::dword_ptr(ax::ecx, ax::edx, 0, GL::kTextureStageState + D3DTSS_ADDRESS * 4), ax::eax);
        a.mov(ax::dword_ptr(ax::ecx, ax::edx, 0, GL::kTextureStageState + D3DTSS_ADDRESSU * 4), ax::eax);
        a.mov(ax::dword_ptr(ax::ecx, ax::edx, 0, GL::kTextureStageState + D3DTSS_ADDRESSV * 4), ax::eax);
        if (record) a.mov(ax::dword_ptr(ax::ebx, 12), ax::eax);
    });
}
static_assert(D3DTSS_MAX == 32, "SetTextureStageState stub shifts by 5");

// SetTexture(this, stage, surface)
void EmitSetTexture(ax::Assembler& a, asmjit::Label& fb) {
    LoadBlock(a, fb);
    a.cmp(ax::dword_ptr(ax::esp, 8), 8);
    a.jae(fb);
    EmitStoreOrRecord(a, fb, 12, 12, [&](bool record) {
        a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));     // stage
        a.mov(ax::eax, ax::dword_ptr(ax::esp, 16));     // surface
        a.mov(ax::dword_ptr(ax::ecx, ax::edx, 2, GL::kTextures), ax::eax);
        if (!record) return;
        a.mov(ax::dword_ptr(ax::ebx), GL::kOpTexture);
        a.mov(ax::dword_ptr(ax::ebx, 4), ax::edx);
        a.mov(ax::dword_ptr(ax::ebx, 8), ax::eax);
    });
}

// SetMaterial(this, D3DMATERIAL7*)
void EmitSetMaterial(ax::Assembler& a, asmjit::Label& fb) {
    LoadBlock(a, fb);
    a.cmp(ax::dword_ptr(ax::esp, 8), 0);
    a.je(fb);
    EmitStoreOrRecord(a, fb, 4 + 68, 8, [&](bool record) {
        a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));     // material
        for (int32_t k = 0; k < 68; k += 4) {
            a.mov(ax::eax, ax::dword_ptr(ax::edx, k));
            a.mov(ax::dword_ptr(ax::ecx, GL::kMaterial + k), ax::eax);
            if (record) a.mov(ax::dword_ptr(ax::ebx, 4 + k), ax::eax);
        }
        a.mov(ax::dword_ptr(ax::ecx, GL::kMaterialSet), 1);
        if (record) a.mov(ax::dword_ptr(ax::ebx), GL::kOpMaterial);
    });
}

// SetTransform(this, type, D3DMATRIX*)
void EmitSetTransform(ax::Assembler& a, asmjit::Label& fb) {
    LoadBlock(a, fb);
    a.cmp(ax::dword_ptr(ax::esp, 8), D3DTRANSFORMSTATE_MAX);
    a.jae(fb);
    a.cmp(ax::dword_ptr(ax::esp, 12), 0);
    a.je(fb);
    EmitStoreOrRecord(a, fb, 8 + 64, 12, [&](bool record) { // ebx, esi saved: args +8
        a.add(ax::dword_ptr(ax::ecx, GL::kGen), 1);    // cached sphere planes are stale
        a.mov(ax::edx, ax::dword_ptr(ax::esp, 16));     // type
        a.mov(ax::esi, ax::dword_ptr(ax::esp, 20));     // matrix
        if (record) {
            a.mov(ax::dword_ptr(ax::ebx), GL::kOpTransform);
            a.mov(ax::dword_ptr(ax::ebx, 4), ax::edx);
        }
        a.shl(ax::edx, 6);                              // type * sizeof(D3DMATRIX)
        for (int32_t k = 0; k < 64; k += 4) {
            a.mov(ax::eax, ax::dword_ptr(ax::esi, k));
            a.mov(ax::dword_ptr(ax::ecx, ax::edx, 0, GL::kTransforms + k), ax::eax);
            if (record) a.mov(ax::dword_ptr(ax::ebx, 8 + k), ax::eax);
        }
    }, {ax::esi});
}

// DrawPrimitive(this, primType, fvf, vertices, count, flags): appends the draw
// and a copy of its vertices (the game may reuse its buffer right away). Only
// FVFs the host has already drawn (gs->fvfCache) are recorded; anything else,
// or no ring / not in a scene / ring full, traps.
void EmitDrawPrimitive(ax::Assembler& a, asmjit::Label& fb) {
    asmjit::Label have = a.newLabel(), full = a.newLabel();
    LoadBlock(a, fb);
    a.cmp(ax::dword_ptr(ax::ecx, GL::kDrawEnabled), 0);
    a.je(fb);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 20));         // count
    a.test(ax::eax, ax::eax);
    a.jz(fb);
    a.cmp(ax::eax, 0x10000);
    a.ja(fb);
    a.cmp(ax::dword_ptr(ax::esp, 16), 0);               // vertices
    a.je(fb);
    a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));         // fvf
    asmjit::Label hits[4];
    for (int i = 0; i < 4; i++) {
        hits[i] = a.newLabel();
        a.cmp(ax::edx, ax::dword_ptr(ax::ecx, GL::kFvfCache + i * 8));
        a.je(hits[i]);
    }
    a.jmp(fb);
    for (int i = 0; i < 4; i++) {
        a.bind(hits[i]);
        a.mov(ax::edx, ax::dword_ptr(ax::ecx, GL::kFvfCache + i * 8 + 4));
        a.jmp(have);
    }
    a.bind(have);
    a.imul(ax::edx, ax::eax);                           // vertex bytes (stride * count, < 16 MB)
    a.push(ax::ebx);
    a.push(ax::esi);
    a.push(ax::edi);                                    // args +12: primType [esp+20], fvf [esp+24],
                                                        // vertices [esp+28], count [esp+32]
    a.mov(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingWrite));
    a.lea(ax::eax, ax::ptr(ax::ebx, ax::edx, 0, 20));
    a.cmp(ax::eax, ax::dword_ptr(ax::ecx, GL::kRingSize));
    a.ja(full);
    a.add(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingBase));
    a.mov(ax::dword_ptr(ax::ebx), GL::kOpDraw);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 36));         // flags
    a.shl(ax::eax, 8);
    a.or_(ax::eax, ax::dword_ptr(ax::esp, 20));         // | primType
    a.mov(ax::dword_ptr(ax::ebx, 4), ax::eax);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 24));
    a.mov(ax::dword_ptr(ax::ebx, 8), ax::eax);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 32));
    a.mov(ax::dword_ptr(ax::ebx, 12), ax::eax);
    a.mov(ax::dword_ptr(ax::ebx, 16), ax::edx);
    a.lea(ax::edi, ax::ptr(ax::ebx, 20));
    a.mov(ax::esi, ax::dword_ptr(ax::esp, 28));
    a.mov(ax::eax, ax::ecx);                            // keep the block; rep movsd counts in ecx
    a.mov(ax::ecx, ax::edx);
    a.shr(ax::ecx, 2);                                  // strides are multiples of 4
    a.db(0xF3);                                         // rep movsd
    a.db(0xA5);
    a.mov(ax::ecx, ax::eax);
    a.add(ax::edx, 20);
    a.add(ax::dword_ptr(ax::ecx, GL::kRingWrite), ax::edx); // commit
    a.mov(ax::dword_ptr_abs(s_ringPendingFlag), 1);
    a.pop(ax::edi);
    a.pop(ax::esi);
    a.pop(ax::ebx);
    a.xor_(ax::eax, ax::eax);
    a.ret(24);
    a.bind(full);
    a.pop(ax::edi);
    a.pop(ax::esi);
    a.pop(ax::ebx);
    a.jmp(fb);
}

// DrawPrimitiveVB(this, primType, vb, startVertex, count, flags): the host call
// is DrawPrimitive on vb's buffer (+4) at startVertex with vb's FVF (+16), so
// this records the same kOpDraw record from there. Unreal locks, fills and
// draws one small vertex buffer per surface, ~1,700 times a frame.
void EmitDrawPrimitiveVB(ax::Assembler& a, asmjit::Label& fb) {
    asmjit::Label have = a.newLabel(), full = a.newLabel();
    LoadBlock(a, fb);
    a.cmp(ax::dword_ptr(ax::ecx, GL::kDrawEnabled), 0);
    a.je(fb);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 20));         // count
    a.test(ax::eax, ax::eax);
    a.jz(fb);
    a.cmp(ax::eax, 0x10000);
    a.ja(fb);
    a.cmp(ax::dword_ptr(ax::esp, 16), 0x100000);        // startVertex: keep start * stride small
    a.ja(fb);
    a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));         // vb
    a.test(ax::edx, ax::edx);
    a.jz(fb);
    a.cmp(ax::dword_ptr(ax::edx, 4), 0);                // vb buffer
    a.je(fb);
    a.mov(ax::edx, ax::dword_ptr(ax::edx, 16));         // vb fvf
    asmjit::Label hits[4];
    for (int i = 0; i < 4; i++) {
        hits[i] = a.newLabel();
        a.cmp(ax::edx, ax::dword_ptr(ax::ecx, GL::kFvfCache + i * 8));
        a.je(hits[i]);
    }
    a.jmp(fb);
    for (int i = 0; i < 4; i++) {
        a.bind(hits[i]);
        a.mov(ax::edx, ax::dword_ptr(ax::ecx, GL::kFvfCache + i * 8 + 4));
        a.jmp(have);
    }
    a.bind(have);                                       // edx = stride, eax = count
    a.push(ax::ebx);
    a.push(ax::esi);
    a.push(ax::edi);                                    // args +12: primType [esp+20], vb [esp+24],
                                                        // start [esp+28], count [esp+32]
    a.mov(ax::edi, ax::dword_ptr(ax::esp, 24));         // vb
    a.mov(ax::esi, ax::dword_ptr(ax::esp, 28));
    a.imul(ax::esi, ax::edx);
    a.add(ax::esi, ax::dword_ptr(ax::edi, 4));          // source vertices
    a.imul(ax::edx, ax::eax);                           // vertex bytes (< 16 MB)
    a.mov(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingWrite));
    a.lea(ax::eax, ax::ptr(ax::ebx, ax::edx, 0, 20));
    a.cmp(ax::eax, ax::dword_ptr(ax::ecx, GL::kRingSize));
    a.ja(full);
    a.add(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingBase));
    a.mov(ax::dword_ptr(ax::ebx), GL::kOpDraw);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 36));         // flags
    a.shl(ax::eax, 8);
    a.or_(ax::eax, ax::dword_ptr(ax::esp, 20));         // | primType
    a.mov(ax::dword_ptr(ax::ebx, 4), ax::eax);
    a.mov(ax::eax, ax::dword_ptr(ax::edi, 16));
    a.mov(ax::dword_ptr(ax::ebx, 8), ax::eax);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 32));
    a.mov(ax::dword_ptr(ax::ebx, 12), ax::eax);
    a.mov(ax::dword_ptr(ax::ebx, 16), ax::edx);
    a.lea(ax::edi, ax::ptr(ax::ebx, 20));
    a.mov(ax::eax, ax::ecx);                            // keep the block; rep movsd counts in ecx
    a.mov(ax::ecx, ax::edx);
    a.shr(ax::ecx, 2);                                  // strides are multiples of 4
    a.db(0xF3);                                         // rep movsd
    a.db(0xA5);
    a.mov(ax::ecx, ax::eax);
    a.add(ax::edx, 20);
    a.add(ax::dword_ptr(ax::ecx, GL::kRingWrite), ax::edx); // commit
    a.mov(ax::dword_ptr_abs(s_ringPendingFlag), 1);
    a.pop(ax::edi);
    a.pop(ax::esi);
    a.pop(ax::ebx);
    a.xor_(ax::eax, ax::eax);
    a.ret(24);
    a.bind(full);
    a.pop(ax::edi);
    a.pop(ax::esi);
    a.pop(ax::ebx);
    a.jmp(fb);
}

// DrawIndexedPrimitiveVB(this, primType, vb, startVertex, vertexCount, indices,
// indexCount, flags): records kOpDrawIndexed with a copy of the vertex range
// [start, start + vertexCount) of vb's buffer and of the 16-bit indices.
void EmitDrawIndexedPrimitiveVB(ax::Assembler& a, asmjit::Label& fb) {
    asmjit::Label have = a.newLabel(), full = a.newLabel();
    LoadBlock(a, fb);
    a.cmp(ax::dword_ptr(ax::ecx, GL::kDrawEnabled), 0);
    a.je(fb);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 20));         // vertexCount
    a.test(ax::eax, ax::eax);
    a.jz(fb);
    a.cmp(ax::eax, 0x10000);
    a.ja(fb);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 28));         // indexCount
    a.test(ax::eax, ax::eax);
    a.jz(fb);
    a.cmp(ax::eax, 0x10000);
    a.ja(fb);
    a.cmp(ax::dword_ptr(ax::esp, 24), 0);               // indices
    a.je(fb);
    a.cmp(ax::dword_ptr(ax::esp, 16), 0x100000);        // startVertex: keep start * stride small
    a.ja(fb);
    a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));         // vb
    a.test(ax::edx, ax::edx);
    a.jz(fb);
    a.cmp(ax::dword_ptr(ax::edx, 4), 0);                // vb buffer
    a.je(fb);
    a.mov(ax::edx, ax::dword_ptr(ax::edx, 16));         // vb fvf
    asmjit::Label hits[4];
    for (int i = 0; i < 4; i++) {
        hits[i] = a.newLabel();
        a.cmp(ax::edx, ax::dword_ptr(ax::ecx, GL::kFvfCache + i * 8));
        a.je(hits[i]);
    }
    a.jmp(fb);
    for (int i = 0; i < 4; i++) {
        a.bind(hits[i]);
        a.mov(ax::edx, ax::dword_ptr(ax::ecx, GL::kFvfCache + i * 8 + 4));
        a.jmp(have);
    }
    a.bind(have);                                       // edx = stride
    a.push(ax::ebx);
    a.push(ax::esi);
    a.push(ax::edi);                                    // args +12: primType [esp+20], vb [esp+24],
                                                        // start [esp+28], vcount [esp+32],
                                                        // indices [esp+36], icount [esp+40]
    // Games pass a vertexCount that does not always cover the largest index (the host
    // never checked), so copy max(vertexCount, maxIndex + 1) vertices.
    asmjit::Label scan = a.newLabel(), fullExtra = a.newLabel();
    a.mov(ax::esi, ax::dword_ptr(ax::esp, 36));
    a.mov(ax::edi, ax::dword_ptr(ax::esp, 40));
    a.xor_(ax::ebx, ax::ebx);
    a.bind(scan);
    a.movzx(ax::eax, ax::word_ptr(ax::esi));
    a.cmp(ax::eax, ax::ebx);
    a.cmova(ax::ebx, ax::eax);
    a.add(ax::esi, 2);
    a.dec(ax::edi);
    a.jnz(scan);
    a.inc(ax::ebx);
    a.cmp(ax::ebx, ax::dword_ptr(ax::esp, 32));
    a.cmovb(ax::ebx, ax::dword_ptr(ax::esp, 32));       // ebx = vertices to copy
    a.mov(ax::edi, ax::dword_ptr(ax::esp, 24));         // vb
    a.mov(ax::esi, ax::dword_ptr(ax::esp, 28));
    a.imul(ax::esi, ax::edx);
    a.add(ax::esi, ax::dword_ptr(ax::edi, 4));          // source vertices
    a.imul(ax::edx, ax::ebx);                           // vertex bytes (< 16 MB)
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 40));
    a.add(ax::eax, ax::eax);
    a.add(ax::eax, 3);
    a.and_(ax::eax, -4);                                // index bytes, padded to 4
    a.push(ax::ebx);                                    // vertices to copy; args +16 from here
    a.mov(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingWrite));
    a.add(ax::ebx, ax::edx);
    a.add(ax::ebx, ax::eax);
    a.add(ax::ebx, 28);
    a.cmp(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingSize));
    a.ja(fullExtra);
    a.mov(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingWrite));
    a.add(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingBase));
    a.mov(ax::dword_ptr(ax::ebx), GL::kOpDrawIndexed);
    a.mov(ax::dword_ptr(ax::ebx, 20), ax::edx);         // vertex bytes
    a.mov(ax::dword_ptr(ax::ebx, 24), ax::eax);         // index bytes
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 48));         // flags
    a.shl(ax::eax, 8);
    a.or_(ax::eax, ax::dword_ptr(ax::esp, 24));
    a.mov(ax::dword_ptr(ax::ebx, 4), ax::eax);          // primType | flags << 8
    a.mov(ax::eax, ax::dword_ptr(ax::edi, 16));
    a.mov(ax::dword_ptr(ax::ebx, 8), ax::eax);          // fvf
    a.pop(ax::eax);                                     // args +12 again
    a.mov(ax::dword_ptr(ax::ebx, 12), ax::eax);         // vertices copied
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 40));
    a.mov(ax::dword_ptr(ax::ebx, 16), ax::eax);         // indexCount
    a.lea(ax::edi, ax::ptr(ax::ebx, 28));
    a.push(ax::ecx);                                    // keep the block; rep movsd counts in ecx
    a.mov(ax::ecx, ax::edx);
    a.shr(ax::ecx, 2);                                  // strides are multiples of 4
    a.db(0xF3);                                         // rep movsd
    a.db(0xA5);
    a.mov(ax::esi, ax::dword_ptr(ax::esp, 40));         // indices (one more push)
    a.mov(ax::ecx, ax::dword_ptr(ax::ebx, 16));         // exactly indexCount words: the
    a.db(0x66);                                         // padding is not read from the game
    a.db(0xF3);                                         // rep movsw
    a.db(0xA5);
    a.pop(ax::ecx);
    a.add(ax::edx, ax::dword_ptr(ax::ebx, 24));
    a.add(ax::edx, 28);
    a.add(ax::dword_ptr(ax::ecx, GL::kRingWrite), ax::edx); // commit
    a.mov(ax::dword_ptr_abs(s_ringPendingFlag), 1);
    a.pop(ax::edi);
    a.pop(ax::esi);
    a.pop(ax::ebx);
    a.xor_(ax::eax, ax::eax);
    a.ret(32);
    a.bind(fullExtra);
    a.add(ax::esp, 4);
    a.bind(full);
    a.pop(ax::edi);
    a.pop(ax::esi);
    a.pop(ax::ebx);
    a.jmp(fb);
}

// DrawIndexedPrimitive(this, primType, fvf, vertices, vertexCount, indices,
// indexCount, flags): the same kOpDrawIndexed record as DrawIndexedPrimitiveVB,
// copied from the caller's vertex and index arrays. Gabriel Knight 3 makes ~900
// of these a frame through IDirect3DDevice3 (thunked here).
void EmitDrawIndexedPrimitive(ax::Assembler& a, asmjit::Label& fb) {
    asmjit::Label have = a.newLabel(), full = a.newLabel();
    LoadBlock(a, fb);
    a.cmp(ax::dword_ptr(ax::ecx, GL::kDrawEnabled), 0);
    a.je(fb);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 20));         // vertexCount
    a.test(ax::eax, ax::eax);
    a.jz(fb);
    a.cmp(ax::eax, 0x10000);
    a.ja(fb);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 28));         // indexCount
    a.test(ax::eax, ax::eax);
    a.jz(fb);
    a.cmp(ax::eax, 0x10000);
    a.ja(fb);
    a.cmp(ax::dword_ptr(ax::esp, 24), 0);               // indices
    a.je(fb);
    a.cmp(ax::dword_ptr(ax::esp, 16), 0);               // vertices
    a.je(fb);
    a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));         // fvf
    asmjit::Label hits[4];
    for (int i = 0; i < 4; i++) {
        hits[i] = a.newLabel();
        a.cmp(ax::edx, ax::dword_ptr(ax::ecx, GL::kFvfCache + i * 8));
        a.je(hits[i]);
    }
    a.jmp(fb);
    for (int i = 0; i < 4; i++) {
        a.bind(hits[i]);
        a.mov(ax::edx, ax::dword_ptr(ax::ecx, GL::kFvfCache + i * 8 + 4));
        a.jmp(have);
    }
    a.bind(have);                                       // edx = stride
    a.push(ax::ebx);
    a.push(ax::esi);
    a.push(ax::edi);                                    // args +12: primType [esp+20], fvf [esp+24],
                                                        // vertices [esp+28], vcount [esp+32],
                                                        // indices [esp+36], icount [esp+40], flags [esp+44]
    // As DrawIndexedPrimitiveVB: copy max(vertexCount, maxIndex + 1) vertices.
    asmjit::Label scan = a.newLabel(), fullExtra = a.newLabel();
    a.mov(ax::esi, ax::dword_ptr(ax::esp, 36));
    a.mov(ax::edi, ax::dword_ptr(ax::esp, 40));
    a.xor_(ax::ebx, ax::ebx);
    a.bind(scan);
    a.movzx(ax::eax, ax::word_ptr(ax::esi));
    a.cmp(ax::eax, ax::ebx);
    a.cmova(ax::ebx, ax::eax);
    a.add(ax::esi, 2);
    a.dec(ax::edi);
    a.jnz(scan);
    a.inc(ax::ebx);
    a.cmp(ax::ebx, ax::dword_ptr(ax::esp, 32));
    a.cmovb(ax::ebx, ax::dword_ptr(ax::esp, 32));       // ebx = vertices to copy
    a.mov(ax::esi, ax::dword_ptr(ax::esp, 28));         // source vertices
    a.imul(ax::edx, ax::ebx);                           // vertex bytes (< 16 MB)
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 40));
    a.add(ax::eax, ax::eax);
    a.add(ax::eax, 3);
    a.and_(ax::eax, -4);                                // index bytes, padded to 4
    a.push(ax::ebx);                                    // vertices to copy; args +16 from here
    a.mov(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingWrite));
    a.add(ax::ebx, ax::edx);
    a.add(ax::ebx, ax::eax);
    a.add(ax::ebx, 28);
    a.cmp(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingSize));
    a.ja(fullExtra);
    a.mov(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingWrite));
    a.add(ax::ebx, ax::dword_ptr(ax::ecx, GL::kRingBase));
    a.mov(ax::dword_ptr(ax::ebx), GL::kOpDrawIndexed);
    a.mov(ax::dword_ptr(ax::ebx, 20), ax::edx);         // vertex bytes
    a.mov(ax::dword_ptr(ax::ebx, 24), ax::eax);         // index bytes
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 48));         // flags
    a.shl(ax::eax, 8);
    a.or_(ax::eax, ax::dword_ptr(ax::esp, 24));
    a.mov(ax::dword_ptr(ax::ebx, 4), ax::eax);          // primType | flags << 8
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 28));
    a.mov(ax::dword_ptr(ax::ebx, 8), ax::eax);          // fvf
    a.pop(ax::eax);                                     // args +12 again
    a.mov(ax::dword_ptr(ax::ebx, 12), ax::eax);         // vertices copied
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 40));
    a.mov(ax::dword_ptr(ax::ebx, 16), ax::eax);         // indexCount
    a.lea(ax::edi, ax::ptr(ax::ebx, 28));
    a.push(ax::ecx);                                    // keep the block; rep movs counts in ecx
    a.mov(ax::ecx, ax::edx);
    a.shr(ax::ecx, 2);                                  // strides are multiples of 4
    a.db(0xF3);                                         // rep movsd
    a.db(0xA5);
    a.mov(ax::esi, ax::dword_ptr(ax::esp, 40));         // indices (one more push)
    a.mov(ax::ecx, ax::dword_ptr(ax::ebx, 16));         // exactly indexCount words
    a.db(0x66);
    a.db(0xF3);                                         // rep movsw
    a.db(0xA5);
    a.pop(ax::ecx);
    a.add(ax::edx, ax::dword_ptr(ax::ebx, 24));
    a.add(ax::edx, 28);
    a.add(ax::dword_ptr(ax::ecx, GL::kRingWrite), ax::edx); // commit
    a.mov(ax::dword_ptr_abs(s_ringPendingFlag), 1);
    a.pop(ax::edi);
    a.pop(ax::esi);
    a.pop(ax::ebx);
    a.xor_(ax::eax, ax::eax);
    a.ret(32);
    a.bind(fullExtra);
    a.add(ax::esp, 4);
    a.bind(full);
    a.pop(ax::edi);
    a.pop(ax::esi);
    a.pop(ax::ebx);
    a.jmp(fb);
}

// GetRenderState(this, state, value*): the block mirrors the API-visible state.
void EmitGetRenderState(ax::Assembler& a, asmjit::Label& fb) {
    LoadBlock(a, fb);
    a.mov(ax::edx, ax::dword_ptr(ax::esp, 8));
    a.cmp(ax::edx, D3DRENDERSTATE_MAX);
    a.jae(fb);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 12));
    a.test(ax::eax, ax::eax);
    a.jz(fb);
    a.mov(ax::edx, ax::dword_ptr(ax::ecx, ax::edx, 2, GL::kRenderState));
    a.mov(ax::dword_ptr(ax::eax), ax::edx);
    a.xor_(ax::eax, ax::eax);
    a.ret(12);
}

// GetTextureStageState(this, stage, type, value*)
void EmitGetTextureStageState(ax::Assembler& a, asmjit::Label& fb) {
    LoadBlock(a, fb);
    a.mov(ax::edx, ax::dword_ptr(ax::esp, 8));
    a.cmp(ax::edx, 8);
    a.jae(fb);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 12));
    a.cmp(ax::eax, D3DTSS_MAX);
    a.jae(fb);
    a.shl(ax::edx, 5);                                  // stage * D3DTSS_MAX
    a.add(ax::edx, ax::eax);
    a.mov(ax::eax, ax::dword_ptr(ax::esp, 16));
    a.test(ax::eax, ax::eax);
    a.jz(fb);
    a.mov(ax::edx, ax::dword_ptr(ax::ecx, ax::edx, 2, GL::kTextureStageState));
    a.mov(ax::dword_ptr(ax::eax), ax::edx);
    a.xor_(ax::eax, ax::eax);
    a.ret(16);
}

// ComputeSphereVisibility(this, centers, radii, count, flags, results): the
// SphereFrustum::Classify loop (non-legacy D3DSTATUS bits) over the planes the
// host cached in the block. A stale cache or null array traps to the host.
void EmitComputeSphereVisibility(ax::Assembler& a, asmjit::Label& fb) {
    asmjit::Label done = a.newLabel(), loop = a.newLabel();
    LoadBlock(a, fb);
    a.mov(ax::eax, ax::dword_ptr(ax::ecx, GL::kGen));
    a.cmp(ax::eax, ax::dword_ptr(ax::ecx, GL::kPlanesGen));
    a.jne(fb);
    a.cmp(ax::dword_ptr(ax::esp, 16), 0);               // count
    a.je(done);
    a.cmp(ax::dword_ptr(ax::esp, 8), 0);                // centers
    a.je(fb);
    a.cmp(ax::dword_ptr(ax::esp, 12), 0);               // radii
    a.je(fb);
    a.cmp(ax::dword_ptr(ax::esp, 24), 0);               // results
    a.je(fb);
    a.push(ax::ebx);
    a.push(ax::esi);
    a.push(ax::edi);
    a.push(ax::ebp);
    a.mov(ax::ebp, ax::ecx);                            // block
    a.mov(ax::esi, ax::dword_ptr(ax::esp, 24));         // centers (args +16 after pushes)
    a.mov(ax::edi, ax::dword_ptr(ax::esp, 28));         // radii
    a.mov(ax::ecx, ax::dword_ptr(ax::esp, 32));         // count
    a.mov(ax::edx, ax::dword_ptr(ax::esp, 40));         // results
    a.bind(loop);
    a.xor_(ax::ebx, ax::ebx);
    for (uint32_t i = 0; i < 12; i++) {
        const int32_t p = (int32_t)(GL::kPlanes + i * 32);
        asmjit::Label next = a.newLabel(), zeroExtent = a.newLabel(), haveExtent = a.newLabel();
        asmjit::Label notInside = a.newLabel(), intersects = a.newLabel(), outside = a.newLabel();
        a.test(ax::dword_ptr(ax::ebp, GL::kPlaneMask), 1u << i);
        a.jz(next);
        // distance = p.xyz . center + p.w (double planes, float center)
        a.fld(ax::qword_ptr(ax::ebp, p));
        a.fmul(ax::dword_ptr(ax::esi, 0));
        a.fld(ax::qword_ptr(ax::ebp, p + 8));
        a.fmul(ax::dword_ptr(ax::esi, 4));
        a.faddp();
        a.fld(ax::qword_ptr(ax::ebp, p + 16));
        a.fmul(ax::dword_ptr(ax::esi, 8));
        a.faddp();
        a.fadd(ax::qword_ptr(ax::ebp, p + 24));          // st0 = d
        a.test(ax::dword_ptr(ax::ebp, GL::kPlaneAtInfinity), 1u << i);
        a.jnz(zeroExtent);
        a.fld(ax::dword_ptr(ax::edi, 0));               // extent = radius
        a.jmp(haveExtent);
        a.bind(zeroExtent);
        a.fldz();
        a.bind(haveExtent);                             // st0 = e, st1 = d
        a.fld(ax::st1);
        a.fabs();
        a.fcomip(ax::st1);                              // |d| vs e; pops -> st0 = e, st1 = d
        a.jp(notInside);                                // NaN: not intersecting
        a.jb(intersects);                               // |d| < e
        a.bind(notInside);
        a.fchs();                                       // st0 = -e
        a.fcomip(ax::st1);                              // -e vs d; pops -> st0 = d
        a.fstp(ax::st0);                                // x87 empty (flags kept)
        a.ja(outside);                                  // d < -e
        a.jmp(next);
        a.bind(intersects);
        a.fstp(ax::st0);
        a.fstp(ax::st0);
        a.or_(ax::ebx, 1u << i);
        a.jmp(next);
        a.bind(outside);
        a.or_(ax::ebx, (1u << i) | (0x1000u << i));
        a.bind(next);
    }
    a.mov(ax::dword_ptr(ax::edx), ax::ebx);
    a.add(ax::esi, 12);
    a.add(ax::edi, 4);
    a.add(ax::edx, 4);
    a.dec(ax::ecx);
    a.jnz(loop);
    a.pop(ax::ebp);
    a.pop(ax::edi);
    a.pop(ax::esi);
    a.pop(ax::ebx);
    a.bind(done);
    a.xor_(ax::eax, ax::eax);
    a.ret(24);
}

// Shared by every device (the block address comes from `this`); built once
// per engine from the first device's trap addresses.
static uint32_t s_inlineAddr[49] = {};

void InstallInlineStateStubs(Guest* engine, uint32_t vtable) {
    static const bool enabled = [] {
        const char* v = std::getenv("FL_D3D_INLINE");
        return !(v && v[0] == '0');
    }();
    if (!enabled || !engine) return;
    struct Stub {
        int slot;
        const char* name;
        void (*emit)(ax::Assembler&, asmjit::Label&);
        uint32_t argBytes;
    };
    static const Stub kStubs[] = {
        {11, "SetTransform", EmitSetTransform, 12},
        {16, "SetMaterial", EmitSetMaterial, 8},
        {20, "SetRenderState", EmitSetRenderState, 12},
        {21, "GetRenderState", EmitGetRenderState, 12},
        {25, "DrawPrimitive", EmitDrawPrimitive, 24},
        {31, "DrawPrimitiveVB", EmitDrawPrimitiveVB, 24},
        {26, "DrawIndexedPrimitive", EmitDrawIndexedPrimitive, 32},
        {32, "DrawIndexedPrimitiveVB", EmitDrawIndexedPrimitiveVB, 32},
        {33, "ComputeSphereVisibility", EmitComputeSphereVisibility, 24},
        {35, "SetTexture", EmitSetTexture, 12},
        {36, "GetTextureStageState", EmitGetTextureStageState, 16},
        {37, "SetTextureStageState", EmitSetTextureStageState, 16},
    };
    static Guest* s_builtFor = nullptr;
    if (s_builtFor != engine) {
        s_builtFor = engine;
        s_ringPendingFlag = D3DInternal::RingPendingFlagAddr(); // baked into the recording stubs
        s_handleRemapFlag = LegacyTextureHandleRemapFlagAddr();    // baked into SetRenderState
        std::fill(std::begin(s_inlineAddr), std::end(s_inlineAddr), 0u);
        for (const Stub& st : kStubs) {
            if (D3DSkipStub(st.name)) {
                LOG_INFO << "[D3DDevice7] inline " << st.name << " skipped (FL_D3D_SKIP)" << std::endl;
                continue;
            }
            const uint32_t trap = engine->Read32(vtable + st.slot * 4);
            std::vector<uint8_t> code = AssembleStub(st.emit, trap);
            if (code.empty()) {
                LOG_ERROR << "[D3DDevice7] inline " << st.name << " failed to assemble; keeping the trap" << std::endl;
                continue;
            }
            s_inlineAddr[st.slot] = engine->RegisterInlineStub("d3ddev_v7", st.name, code, st.argBytes);
        }
    }
    for (const Stub& st : kStubs)
        if (s_inlineAddr[st.slot]) engine->Write32(vtable + st.slot * 4, s_inlineAddr[st.slot]);
}

// Lock(this, flags, lplpData, lpSize): the buffer (+4) and size (+8) never change.
void EmitVBLock(ax::Assembler& a, asmjit::Label&) {
    asmjit::Label noSize = a.newLabel(), noData = a.newLabel();
    a.mov(ax::ecx, ax::dword_ptr(ax::esp, 4));
    a.mov(ax::edx, ax::dword_ptr(ax::esp, 12));
    a.test(ax::edx, ax::edx);
    a.jz(noData);
    a.mov(ax::eax, ax::dword_ptr(ax::ecx, 4));
    a.mov(ax::dword_ptr(ax::edx), ax::eax);
    a.bind(noData);
    a.mov(ax::edx, ax::dword_ptr(ax::esp, 16));
    a.test(ax::edx, ax::edx);
    a.jz(noSize);
    a.mov(ax::eax, ax::dword_ptr(ax::ecx, 8));
    a.mov(ax::dword_ptr(ax::edx), ax::eax);
    a.bind(noSize);
    a.xor_(ax::eax, ax::eax);
    a.ret(16);
}

// Unlock(this): nothing to do, the host reads the buffer at draw time.
void EmitVBUnlock(ax::Assembler& a, asmjit::Label&) {
    a.xor_(ax::eax, ax::eax);
    a.ret(4);
}
} // namespace

// Inline stub address for a D3D7 vtable slot (0 if none), for the legacy
// devices' forwarding thunks.
uint32_t D3D7InlineStubAddr(int slot) {
    return slot >= 0 && slot < 49 ? s_inlineAddr[slot] : 0;
}

// IDirect3DVertexBuffer7 Lock/Unlock run in the guest: Unreal locks and unlocks
// a vertex buffer around every draw, two VM round trips each for no host work.
void InstallInlineVertexBufferStubs(Guest* engine, uint32_t vtable) {
    static const bool enabled = [] {
        const char* v = std::getenv("FL_D3D_INLINE");
        return !(v && v[0] == '0');
    }();
    if (!enabled || !engine) return;
    static Guest* s_builtFor = nullptr;
    static uint32_t s_lock = 0, s_unlock = 0;
    if (s_builtFor != engine) {
        s_builtFor = engine;
        std::vector<uint8_t> lock = AssembleStub(EmitVBLock, engine->Read32(vtable + 3 * 4));
        std::vector<uint8_t> unlock = AssembleStub(EmitVBUnlock, engine->Read32(vtable + 4 * 4));
        if (!D3DSkipStub("VBLock")) {
            s_lock = lock.empty() ? 0 : engine->RegisterInlineStub("d3dvb7", "Lock", lock, 16);
            s_unlock = unlock.empty() ? 0 : engine->RegisterInlineStub("d3dvb7", "Unlock", unlock, 4);
        }
    }
    if (s_lock) engine->Write32(vtable + 3 * 4, s_lock);
    if (s_unlock) engine->Write32(vtable + 4 * 4, s_unlock);
}

#endif
void CreateIDirect3DDeviceV7(uint32_t objAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;
    
    LOG_INFO << "[D3D] Creating IDirect3DDevice7 object at 0x" << std::hex << objAddr << std::dec << std::endl;

    // IDirect3DDevice7 has 49 methods (slots 0-48)
    uint32_t vtable = Host::AllocateGuest(49 * 4); 
    
    uint32_t setRenderStateGuestAddr = 0;
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3ddev_v7", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
        if (idx == 20) {
            setRenderStateGuestAddr = guestAddr;
        }
    };
    
    // Initialize clip status at self + 12 to 0
    engine->Write32(objAddr + 12, 0);

    // IUnknown (0-2)
    reg(0, "QueryInterface", D3DDevice7_QueryInterface, 3);
    reg(1, "AddRef", D3DDevice7_AddRef, 1);
    reg(2, "Release", D3DDevice7_Release, 1);
    
    // IDirect3DDevice7 Methods — layout verified against Wine device.c:6557
    
    // D3DDevice7 methods: game pushes `this` on stack as extra arg.
    // reg() argCount must be N+1 (fn args + this) for correct cleanup.
    reg(3,  "GetCaps",              D3DDevice7_GetCaps, 2);     // 1+this
    reg(4,  "EnumTextureFormats",    D3DDevice7_EnumTextureFormats, 3); // 2+this
    reg(5,  "BeginScene",           D3DDevice7_BeginScene, 1);  // 0+this
    reg(6,  "EndScene",             D3DDevice7_EndScene, 1);    // 0+this
    reg(7,  "GetDirect3D",          D3DDevice7_GetDirect3D, 2); // 1+this
    reg(8,  "SetRenderTarget",       D3DDevice7_SetRenderTarget, 3);  // 2+this
    reg(9,  "GetRenderTarget",       D3DDevice7_GetRenderTarget, 2);  // 1+this
    reg(10, "Clear",                D3DDevice7_Clear, 7);       // 6+this
    reg(11, "SetTransform",          D3DDevice7_SetTransform, 3);     // 2+this
    reg(12, "GetTransform",          D3DDevice7_GetTransform, 3);     // 2+this
    reg(13, "SetViewport",           D3DDevice7_SetViewport, 2);      // 1+this
    reg(14, "MultiplyTransform",     D3DDevice7_MultiplyTransform, 3); // 2+this
    reg(15, "GetViewport",           D3DDevice7_GetViewport, 2);      // 1+this
    reg(16, "SetMaterial",           D3DDevice7_SetMaterial, 2);      // 1+this
    reg(17, "GetMaterial",           D3DDevice7_GetMaterial, 2);      // 1+this
    reg(18, "SetLight",             D3DDevice7_SetLight, 3);          // 2+this
    reg(19, "GetLight",             D3DDevice7_GetLight, 3);          // 2+this
    reg(20, "SetRenderState",        D3DDevice7_SetRenderState, 3);   // 2+this
    reg(21, "GetRenderState",        D3DDevice7_GetRenderState, 3);   // 2+this
    reg(22, "BeginStateBlock",       D3DDevice7_BeginStateBlock, 1);  // 0+this
    reg(23, "EndStateBlock",         D3DDevice7_EndStateBlock, 2);    // 1+this
    reg(24, "PreLoad",              D3DDevice7_PreLoad,             2);
    reg(25, "DrawPrimitive",         D3DDevice7_DrawPrimitive, 6);    // 5+this
    reg(26, "DrawIndexedPrimitive",  D3DDevice7_DrawIndexedPrimitive, 8); // 7+this
    reg(27, "SetClipStatus",         D3DDevice7_SetClipStatus, 2);            // 1+this
    reg(28, "GetClipStatus",         D3DDevice7_GetClipStatus, 2);            // 1+this
    reg(29, "DrawPrimitiveStrided",  D3DDevice7_DrawPrimitiveStrided, 6);            // 5+this
    reg(30, "DrawIndexedPrimitiveStrided", D3DDevice7_DrawIndexedPrimitiveStrided, 8);      // 7+this
    reg(31, "DrawPrimitiveVB",       D3DDevice7_DrawPrimitiveVB, 6); // 5+this
    reg(32, "DrawIndexedPrimitiveVB",D3DDevice7_DrawIndexedPrimitiveVB, 8); // 7+this
    reg(33, "ComputeSphereVisibility", D3DDevice7_ComputeSphereVisibility, 6); // 5+this
    reg(34, "GetTexture",           D3DDevice7_GetTexture, 3);       // 2+this
    reg(35, "SetTexture",           D3DDevice7_SetTexture, 3);       // 2+this
    reg(36, "GetTextureStageState",  D3DDevice7_GetTextureStageState, 4); // 3+this
    reg(37, "SetTextureStageState",  D3DDevice7_SetTextureStageState, 4); // 3+this
    reg(38, "ValidateDevice",        D3DDevice7_ValidateDevice, 2);  // 1+this
    reg(39, "ApplyStateBlock",       D3DDevice7_ApplyStateBlock, 2); // 1+this
    reg(40, "CaptureStateBlock",     D3DDevice7_CaptureStateBlock, 2); // 1+this
    reg(41, "DeleteStateBlock",      D3DDevice7_DeleteStateBlock, 2); // 1+this
    reg(42, "CreateStateBlock",      D3DDevice7_CreateStateBlock, 3); // 2+this
    reg(43, "Load",                 D3DDevice7_Load,                6);
    reg(44, "LightEnable",          D3DDevice7_LightEnable, 3);      // 2+this
    reg(45, "GetLightEnable",        D3DDevice7_GetLightEnable, 3);  // 2+this
    reg(46, "SetClipPlane",          D3DDevice7_SetClipPlane, 3);    // 2+this
    reg(47, "GetClipPlane",          D3DDevice7_GetClipPlane, 3);    // 2+this
    reg(48, "GetInfo",              D3DDevice7_GetInfo, 4);          // 3+this

    // Write vtable address to device object via host pointer for direct memory access
    uint8_t* objPtr = engine->GetPointer(objAddr);
    uint8_t* vtPtr = engine->GetPointer(vtable + 20*4);
    if (objPtr && vtPtr) {
        // Read old values
        uint32_t oldObjVal = *(uint32_t*)objPtr;
        uint32_t oldVtVal  = *(uint32_t*)vtPtr;
        
        // Write vtable pointer to device object
        *(uint32_t*)objPtr = vtable;
        
        // Verify vtable entry for SetRenderState (slot 20, offset 0x50)
        // It should match setRenderStateGuestAddr.
        uint32_t newVtVal = *(uint32_t*)vtPtr;
        
        LOG_INFO << "[D3D] D3DDevice7 obj@0x" << std::hex << objAddr
                 << " vtable@0x" << vtable
                 << " slot20=0x" << newVtVal
                 << " (obj was 0x" << oldObjVal << " vt20 was 0x" << oldVtVal << ")"
                 << std::dec << std::endl;
        
        if (newVtVal != setRenderStateGuestAddr) {
            LOG_ERROR << "[D3D] D3DDevice7 vtable slot20 WRONG! Expected 0x" << std::hex << setRenderStateGuestAddr << " but got 0x" << newVtVal << std::dec << std::endl;
        }
    } else {
        LOG_ERROR << "[D3D] D3DDevice7 GetPointer FAILED for obj=" << std::hex << objAddr
                  << " or vt=" << (vtable + 20*4) << std::dec << std::endl;
    }

#ifndef FL_STATIC_LIFT
    InstallInlineStateStubs(engine, vtable);
#endif
}

} // namespace DDraw
