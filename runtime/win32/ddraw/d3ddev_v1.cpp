#include "ddraw_interfaces.h"
#include "d3d_internal.h"
#include "ddraw_internal.h"
#include "host.h"
#include "diagnostics/log.h"
#include <cstring>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <map>
#include <vector>
#include "surface_main.h"
#include "ddraw_errors.h"

namespace DDraw {

// D3DDevice v1 wraps a D3D7 device (like Device2/3 pattern).
// The device object at objAddr+4 stores the D3D7 device address.

static uint32_t GetD3D7DevAddr(void* self) {
    Guest* engine = Host::GetEngine();
    if (!engine) return 0;
    return engine->Read32((uint32_t)(uintptr_t)self + 4);
}

static int __stdcall Dev1_QueryInterface(void* self, void* riid, void** ppvObj) {
    return DeviceQueryInterface(self, riid, ppvObj, 1);
}

static uint32_t __stdcall Dev1_AddRef(void* self) { return DeviceAddRef(self, 1); }
static uint32_t __stdcall Dev1_Release(void* self) { return DeviceRelease(self, 1); }
static int __stdcall Dev1_SwapTextureHandles(void* self, void* tex1, void* tex2) {
    return SwapLegacyTextureHandles((uint32_t)(uintptr_t)tex1, (uint32_t)(uintptr_t)tex2);
}

static int __stdcall Dev1_GetStats(void* self, void* stats) {
    if (stats && Host::GetEngine()) {
        uint32_t dwSize = Host::GetEngine()->Read32((uint32_t)(uintptr_t)stats);
        uint8_t* dst = Host::GetEngine()->GetPointer((uint32_t)(uintptr_t)stats);
        if (dst) std::memset(dst, 0, dwSize);
    }
    return 0;
}

static int __stdcall Dev1_AddViewport(void* self, void* viewport) {
    LOG_INFO << "[D3DDevice1] AddViewport viewport=0x" << std::hex << (uintptr_t)viewport << std::dec << std::endl;
    return DeviceAddViewport(GetD3D7DevAddr(self), (uint32_t)(uintptr_t)viewport);
}

static int __stdcall Dev1_DeleteViewport(void* self, void* viewport) {
    LOG_INFO << "[D3DDevice1] DeleteViewport viewport=0x" << std::hex << (uintptr_t)viewport << std::dec << std::endl;
    return DeviceDeleteViewport(GetD3D7DevAddr(self), (uint32_t)(uintptr_t)viewport, 1);
}

static int __stdcall Dev1_NextViewport(void* self, void* ref, void** viewport, uint32_t flags) {
    return DeviceNextViewport(GetD3D7DevAddr(self), (uint32_t)(uintptr_t)ref, (uint32_t)(uintptr_t)viewport, flags);
}

static int __stdcall Dev1_Initialize(void* self, void* d3d, void* guid, void* desc) {
    return 0;
}

// GetCaps — fill legacy D3DDEVICEDESC (v1 format, 252 bytes)
static int __stdcall Dev1_GetCaps(void* self, void* halDesc, void* helDesc) {
    return D3DInternal::WriteLegacyDeviceCaps((uint32_t)(uintptr_t)halDesc, (uint32_t)(uintptr_t)helDesc);
}

// BeginScene/EndScene → forward to D3D7
static int __stdcall Dev1_BeginScene(void* self) {
    uint32_t da = GetD3D7DevAddr(self);
    return da ? D3DInternal::BeginScene(da) : 0;
}

static int __stdcall Dev1_EndScene(void* self) {
    uint32_t da = GetD3D7DevAddr(self);
    return da ? D3DInternal::EndScene(da) : 0;
}

static int __stdcall Dev1_SetRenderState(void* self, uint32_t state, uint32_t value) {
    uint32_t da = GetD3D7DevAddr(self);
    return da ? D3DInternal::SetRenderState(da, state, value) : 0;
}

static int __stdcall Dev1_GetRenderState(void* self, uint32_t state, uint32_t* val) {
    uint32_t da = GetD3D7DevAddr(self);
    return da ? D3DInternal::GetRenderState(da, state, (uint32_t)(uintptr_t)val) : 0;
}

// SetTransform/GetTransform
static int __stdcall Dev1_SetTransform(void* self, uint32_t stateType, void* matrix) {
    uint32_t da = GetD3D7DevAddr(self);
    return da ? D3DInternal::SetTransform(da, stateType, (uint32_t)(uintptr_t)matrix) : 0;
}

static int __stdcall Dev1_GetTransform(void* self, uint32_t stateType, void* matrix) {
    uint32_t da = GetD3D7DevAddr(self);
    return da ? D3DInternal::GetTransform(da, stateType, (uint32_t)(uintptr_t)matrix) : 0;
}

// Execute buffer methods — stubbed (execute buffer is a separate object)
static int __stdcall Dev1_CreateExecuteBuffer(void* self, void* desc, void** buffer, void* outer) {
    LOG_INFO << "[D3DDevice1] CreateExecuteBuffer" << std::endl;
    CheckExecuteBuffers("CreateExecuteBuffer");
    if (!buffer || !Host::GetEngine()) return 0x80004005;
    // Object: vtable, data ptr, size, D3DEXECUTEDATA (48 bytes, incl. dsStatus) = 60 bytes.
    uint32_t obj = Host::AllocateGuest(60);
    // D3DEXECUTEBUFFERDESC: +0 dwSize, +4 dwFlags, +12 dwBufferSize (D3DDEB_BUFSIZE = 1).
    uint32_t bufSize = 0;
    if (desc) {
        uint32_t d = (uint32_t)(uintptr_t)desc;
        if (Host::GetEngine()->Read32(d + 4) & 1) bufSize = Host::GetEngine()->Read32(d + 12);
    }
    CreateIDirect3DExecuteBuffer(obj, bufSize);
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)buffer, obj);
    return 0;
}

static int __stdcall Dev1_Pick(void* self, void* buffer, void* viewport, uint32_t flags, void* rect) {
    LOG_INFO << "[D3DDevice1] Pick (stub)" << std::endl;
    return 0;
}

static int __stdcall Dev1_GetPickRecords(void* self, uint32_t* count, void* records) {
    if (count && Host::GetEngine()) Host::GetEngine()->Write32((uint32_t)(uintptr_t)count, 0);
    return 0;
}

static std::map<uint32_t, D3DMATRIX> s_matrices;
static uint32_t s_nextMatrixHandle = 1;

// Matrix handle methods
static int __stdcall Dev1_CreateMatrix(void* self, uint32_t* handle) {
    if (!handle || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    uint32_t h = s_nextMatrixHandle++;
    s_matrices[h] = D3DMATRIX(); // identity
    Host::GetEngine()->Write32((uint32_t)(uintptr_t)handle, h);
    return 0;
}

static int __stdcall Dev1_SetMatrix(void* self, uint32_t handle, void* matrix) {
    if (!matrix || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    float* src = (float*)Host::GetEngine()->GetPointer((uint32_t)(uintptr_t)matrix);
    if (!src) return DDERR_INVALIDPARAMS;
    std::memcpy(&s_matrices[handle], src, 64);
    return 0;
}

static int __stdcall Dev1_GetMatrix(void* self, uint32_t handle, void* matrix) {
    if (!matrix || !Host::GetEngine()) return DDERR_INVALIDPARAMS;
    float* dst = (float*)Host::GetEngine()->GetPointer((uint32_t)(uintptr_t)matrix);
    if (!dst) return DDERR_INVALIDPARAMS;
    auto it = s_matrices.find(handle);
    if (it != s_matrices.end()) {
        std::memcpy(dst, &it->second, 64);
    } else {
        std::memset(dst, 0, 64);
    }
    return 0;
}

static int __stdcall Dev1_DeleteMatrix(void* self, uint32_t handle) {
    s_matrices.erase(handle);
    return 0;
}

// --- Execute buffers (DX3) ---
// The buffer holds 32-byte vertices plus a D3DINSTRUCTION stream. PROCESSVERTICES
// turns source vertices into screen-space TL vertices (on the CPU, like the DX3
// runtime did), and TRIANGLE/LINE/POINT draw from that TL array through the D3D7
// device as D3DFVF_TLVERTEX. State ops map onto the D3D7 device's state.

namespace {

struct Dev1ExecState {
    uint32_t world = 0, view = 0, proj = 0;   // matrix handles (0 = identity)
    uint32_t material = 0;                     // D3DLIGHTSTATE_MATERIAL handle
    uint32_t ambient = 0;                      // D3DLIGHTSTATE_AMBIENT
    uint32_t scratch = 0, scratchSize = 0;     // guest memory for draw calls
};

struct TLVertex { float sx, sy, sz, rhw; uint32_t color, specular; float tu, tv; };
static_assert(sizeof(TLVertex) == 32, "D3DTLVERTEX size");

std::map<uint32_t, Dev1ExecState> s_execState;
uint32_t s_lastExecDevice = 0;   // device whose transform state IDirect3DViewport::TransformVertices uses

const float* MatrixOrIdentity(uint32_t h) {
    static const D3DMATRIX identity;
    auto it = s_matrices.find(h);
    return it != s_matrices.end() ? &it->second.m[0][0] : &identity.m[0][0];
}

// Row-vector convention: out = a * b
void MatMul(float* out, const float* a, const float* b) {
    float t[16];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            t[r * 4 + c] = a[r * 4 + 0] * b[0 * 4 + c] + a[r * 4 + 1] * b[1 * 4 + c] +
                           a[r * 4 + 2] * b[2 * 4 + c] + a[r * 4 + 3] * b[3 * 4 + c];
    std::memcpy(out, t, sizeof(t));
}

float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

uint32_t PackColor(float r, float g, float b, float a) {
    return ((uint32_t)(Clamp01(a) * 255.0f + 0.5f) << 24) | ((uint32_t)(Clamp01(r) * 255.0f + 0.5f) << 16) |
           ((uint32_t)(Clamp01(g) * 255.0f + 0.5f) << 8) | (uint32_t)(Clamp01(b) * 255.0f + 0.5f);
}

// Screen mapping for the viewport passed to Execute.
struct ViewportMap {
    int kind = 0;
    float x = 0, y = 0, w = 640, h = 480;
    float scaleX = 320, scaleY = 240;                       // D3DVIEWPORT
    float clipX = -1, clipY = 1, clipW = 2, clipH = 2;      // D3DVIEWPORT2
    float minZ = 0, maxZ = 1;

    void Project(float x4, float y4, float z4, float w4, TLVertex& out) const {
        float rhw = (w4 != 0.0f) ? 1.0f / w4 : 1.0f;
        float nx = x4 * rhw, ny = y4 * rhw, nz = z4 * rhw;
        if (kind == 2) {
            out.sx = x + (nx - clipX) * w / clipW;
            out.sy = y + (clipY - ny) * h / clipH;
        } else {
            out.sx = nx * scaleX + x + w * 0.5f;
            out.sy = -ny * scaleY + y + h * 0.5f;
        }
        out.sz = minZ + nz * (maxZ - minZ);
        out.rhw = rhw;
    }
};

ViewportMap ReadViewportMap(uint32_t viewport) {
    ViewportMap m;
    std::vector<uint8_t> data;
    int kind = 0;
    if (!GetLegacyViewportData(viewport, data, kind) || data.size() < 44) return m;
    auto u32 = [&](size_t o) { uint32_t v; std::memcpy(&v, data.data() + o, 4); return v; };
    auto f32 = [&](size_t o) { float v; std::memcpy(&v, data.data() + o, 4); return v; };
    m.kind = kind;
    m.x = (float)u32(4); m.y = (float)u32(8); m.w = (float)u32(12); m.h = (float)u32(16);
    if (kind == 2) {
        m.clipX = f32(20); m.clipY = f32(24); m.clipW = f32(28); m.clipH = f32(32);
        if (m.clipW == 0.0f) m.clipW = 2.0f;
        if (m.clipH == 0.0f) m.clipH = 2.0f;
    } else {
        m.scaleX = f32(20); m.scaleY = f32(24);
    }
    m.minZ = f32(36); m.maxZ = f32(40);
    if (m.maxZ <= m.minZ) { m.minZ = 0.0f; m.maxZ = 1.0f; }
    return m;
}

// DX3 lighting for D3DVERTEX: material ambient/diffuse/emissive against the ambient
// light state plus the viewport's directional, point and spot lights (no specular).
struct LightSetup {
    bool haveMaterial = false;
    float diffuse[4] = {1, 1, 1, 1}, ambient[4] = {0, 0, 0, 0}, emissive[4] = {0, 0, 0, 0};
    float ambientLight[3] = {0, 0, 0};
    // Specular (D3DRENDERSTATE_SPECULARENABLE): Blinn highlights toward the eye,
    // always a local viewer before D3D7; power 0 has none.
    bool specular = false;
    float matSpecular[3] = {0, 0, 0}, power = 0.0f, eye[3] = {0, 0, 0};
    struct L { uint32_t type; float color[3]; float pos[3]; float dir[3]; float range; float att[3]; bool spec;
                float falloff, cosHalfTheta, cosHalfPhi; };
    std::vector<L> lights;
};

LightSetup BuildLights(const Dev1ExecState& st, uint32_t viewport, bool specularEnable) {
    LightSetup ls;
    std::vector<uint8_t> mat;
    auto f = [](const std::vector<uint8_t>& b, size_t o) { float v = 0; if (o + 4 <= b.size()) std::memcpy(&v, b.data() + o, 4); return v; };
    // D3DMATERIAL: dwSize, diffuse(4), ambient(20), specular(36), emissive(52), power(68)
    if (st.material && GetMaterialData(st.material, mat) && mat.size() >= 68) {
        ls.haveMaterial = true;
        for (int i = 0; i < 4; i++) {
            ls.diffuse[i] = f(mat, 4 + i * 4);
            ls.ambient[i] = f(mat, 20 + i * 4);
            ls.emissive[i] = f(mat, 52 + i * 4);
        }
        for (int i = 0; i < 3; i++) ls.matSpecular[i] = f(mat, 36 + i * 4);
        ls.power = f(mat, 68);
    }
    ls.specular = specularEnable && ls.haveMaterial && ls.power != 0.0f;
    if (ls.specular) {
        // View matrix rows are the camera axes: the eye is -t * R^T.
        const float* v = MatrixOrIdentity(st.view);
        for (int c = 0; c < 3; c++)
            ls.eye[c] = -(v[12] * v[c * 4 + 0] + v[13] * v[c * 4 + 1] + v[14] * v[c * 4 + 2]);
    }
    ls.ambientLight[0] = ((st.ambient >> 16) & 0xFF) / 255.0f;
    ls.ambientLight[1] = ((st.ambient >> 8) & 0xFF) / 255.0f;
    ls.ambientLight[2] = (st.ambient & 0xFF) / 255.0f;
    for (uint32_t la : GetViewportLights(viewport)) {
        std::vector<uint8_t> d;
        if (!GetLightData(la, d) || d.size() < 64) continue;
        uint32_t type; std::memcpy(&type, d.data() + 4, 4);
        // D3DLIGHT2 (80 bytes) carries dwFlags at +76, after dvTheta/dvPhi; D3DLIGHT_ACTIVE = 1.
        uint32_t fl = 1;
        if (d.size() >= 80) {
            std::memcpy(&fl, d.data() + 76, 4);
            if (!(fl & 1)) continue;
        }
        LightSetup::L l{};
        l.type = type;
        l.spec = !(fl & 2); // D3DLIGHT_NO_SPECULAR
        for (int i = 0; i < 3; i++) {
            l.color[i] = f(d, 8 + i * 4);
            l.pos[i] = f(d, 24 + i * 4);
            l.dir[i] = f(d, 36 + i * 4);
        }
        l.range = f(d, 48);
        for (int i = 0; i < 3; i++) l.att[i] = f(d, 56 + i * 4);
        // D3DLIGHT: dvFalloff(52), dvTheta(68), dvPhi(72) shape a spot light's cone.
        l.falloff = f(d, 52);
        l.cosHalfTheta = std::cos(f(d, 68) * 0.5f);
        l.cosHalfPhi = std::cos(f(d, 72) * 0.5f);
        const float dl = std::sqrt(l.dir[0] * l.dir[0] + l.dir[1] * l.dir[1] + l.dir[2] * l.dir[2]);
        if (dl > 0.0f) for (float& c : l.dir) c /= dl;
        ls.lights.push_back(l);
    }
    return ls;
}

uint32_t LightVertex(const LightSetup& ls, const float* world, const float* v, uint32_t* specularOut) {
    // World-space position and normal (normal by the upper 3x3).
    float p[3], n[3];
    for (int c = 0; c < 3; c++) {
        p[c] = v[0] * world[0 * 4 + c] + v[1] * world[1 * 4 + c] + v[2] * world[2 * 4 + c] + world[3 * 4 + c];
        n[c] = v[3] * world[0 * 4 + c] + v[4] * world[1 * 4 + c] + v[5] * world[2 * 4 + c];
    }
    float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (nl > 0.0f) { n[0] /= nl; n[1] /= nl; n[2] /= nl; }

    float acc[3] = {0, 0, 0}, spec[3] = {0, 0, 0};
    float V[3] = {ls.eye[0] - p[0], ls.eye[1] - p[1], ls.eye[2] - p[2]};
    const float vl = std::sqrt(V[0] * V[0] + V[1] * V[1] + V[2] * V[2]);
    if (vl > 0.0f) { V[0] /= vl; V[1] /= vl; V[2] /= vl; }
    for (const auto& l : ls.lights) {
        float ldir[3], att = 1.0f;
        if (l.type == 3) { // D3DLIGHT_DIRECTIONAL
            ldir[0] = -l.dir[0]; ldir[1] = -l.dir[1]; ldir[2] = -l.dir[2];
        } else if (l.type == 4) { // D3DLIGHT_PARALLELPOINT: from its position toward the origin
            ldir[0] = l.pos[0]; ldir[1] = l.pos[1]; ldir[2] = l.pos[2];
        } else { // point / spot
            ldir[0] = l.pos[0] - p[0]; ldir[1] = l.pos[1] - p[1]; ldir[2] = l.pos[2] - p[2];
            float dist = std::sqrt(ldir[0] * ldir[0] + ldir[1] * ldir[1] + ldir[2] * ldir[2]);
            if (l.range > 0.0f && dist > l.range) continue;
            // DX3-6 attenuation: att0 + att1*d' + att2*d'^2, d' = (range - d) / range.
            const float dp = l.range > 0.0f ? (l.range - dist) / l.range : 0.0f;
            att = l.att[0] + l.att[1] * dp + l.att[2] * dp * dp;
            if (l.type == 2 && dist > 0.0f) { // D3DLIGHT_SPOT: outside phi dark, theta..phi falls off
                const float rho = -(ldir[0] * l.dir[0] + ldir[1] * l.dir[1] + ldir[2] * l.dir[2]) / dist;
                if (rho <= l.cosHalfPhi) continue;
                if (rho < l.cosHalfTheta) {
                    const float span = l.cosHalfTheta - l.cosHalfPhi;
                    const float t = span > 0.0f ? (rho - l.cosHalfPhi) / span : 1.0f;
                    att *= (l.falloff == 1.0f) ? t : std::pow(t, l.falloff);
                }
            }
        }
        float len = std::sqrt(ldir[0] * ldir[0] + ldir[1] * ldir[1] + ldir[2] * ldir[2]);
        if (len <= 0.0f) continue;
        float ndotl = (n[0] * ldir[0] + n[1] * ldir[1] + n[2] * ldir[2]) / len;
        if (ndotl <= 0.0f) continue;
        for (int i = 0; i < 3; i++) acc[i] += l.color[i] * ndotl * att;
        if (ls.specular && l.spec) {
            float h[3] = {ldir[0] / len + V[0], ldir[1] / len + V[1], ldir[2] / len + V[2]};
            const float hl = std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]);
            const float ndoth = hl > 0.0f ? std::max(0.0f, (n[0] * h[0] + n[1] * h[1] + n[2] * h[2]) / hl) : 0.0f;
            const float k = att * std::pow(ndoth, ls.power);
            for (int i = 0; i < 3; i++) spec[i] += k * l.color[i] * ls.matSpecular[i];
        }
    }
    if (specularOut) *specularOut = (PackColor(spec[0], spec[1], spec[2], 1.0f) & 0x00FFFFFFu) | 0xFF000000u;
    float out[3];
    for (int i = 0; i < 3; i++)
        out[i] = ls.emissive[i] + ls.ambient[i] * ls.ambientLight[i] + ls.diffuse[i] * acc[i];
    if (!ls.haveMaterial && ls.lights.empty()) out[0] = out[1] = out[2] = 1.0f;
    return PackColor(out[0], out[1], out[2], ls.haveMaterial ? ls.diffuse[3] : 1.0f);
}

uint32_t EnsureScratch(Dev1ExecState& st, uint32_t bytes) {
    if (bytes > st.scratchSize) {
        uint32_t size = st.scratchSize ? st.scratchSize : 65536;
        while (size < bytes) size *= 2;
        st.scratch = Host::AllocateGuest(size, true); // guest heap has no free; grows rarely
        st.scratchSize = size;
    }
    return st.scratch;
}

} // namespace


// IDirect3DViewport::TransformVertices. The DX3 runtime transformed with the
// device's current WORLD/VIEW/PROJECTION handles (bound by Execute state ops) and
// reported which frustum planes every vertex fell outside of. d3drm culls whole
// objects on that result, so an "everything is off-screen" answer draws nothing.
// D3DTRANSFORMDATA: dwSize, lpIn, dwInSize, lpOut, dwOutSize, lpHOut, dwClip,
// dwClipIntersections, dwClipUnions, drExtent (x1,y1,x2,y2).
int LegacyTransformVertices(uint32_t viewport, uint32_t count, uint32_t data, uint32_t flags, uint32_t offscreenPtr) {
    Guest* engine = Host::GetEngine();
    if (!engine || !data) return DDERR_INVALIDPARAMS;
    const uint32_t kClipped = 1, kUnclipped = 2;
    if (!(flags & (kClipped | kUnclipped))) return DDERR_INVALIDPARAMS;

    const uint32_t dwSize = engine->Read32(data + 0);
    const uint32_t lpIn = engine->Read32(data + 4), inSize = engine->Read32(data + 8);
    const uint32_t lpOut = engine->Read32(data + 12), outSize = engine->Read32(data + 16);
    const uint32_t lpHOut = engine->Read32(data + 20);
    // D3DTRANSFORMDATA is 52 bytes, exactly.
    if (dwSize != 52) return DDERR_INVALIDPARAMS;
    // Strides as small as x,y,z are valid: an engine testing bounding boxes asks for
    // screen x/y/z only (dwOutSize 12) and gets as much of the D3DTLVERTEX as fits.
    if (count && (inSize < 12 || outSize < 12)) return DDERR_INVALIDPARAMS;

    // The matrices of the device the viewport belongs to: a DX3 device's
    // execute-buffer handles, or a Device2/3's SetTransform state.
    float wvp[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const uint32_t vpDevice = ViewportDevice(viewport);
    D3DDeviceState* devState = vpDevice && DeviceCreatedVersion(vpDevice) != 1
                             ? D3DInternal::GetDeviceState(vpDevice) : nullptr;
    auto st = s_execState.find(s_lastExecDevice);
    if (devState && devState->transforms) {
        float wv[16];
        MatMul(wv, &devState->transforms[D3DTRANSFORMSTATE_WORLD].m[0][0],
               &devState->transforms[D3DTRANSFORMSTATE_VIEW].m[0][0]);
        MatMul(wvp, wv, &devState->transforms[D3DTRANSFORMSTATE_PROJECTION].m[0][0]);
    } else if (st != s_execState.end()) {
        float wv[16];
        MatMul(wv, MatrixOrIdentity(st->second.world), MatrixOrIdentity(st->second.view));
        MatMul(wvp, wv, MatrixOrIdentity(st->second.proj));
    }
    const ViewportMap vmap = ReadViewportMap(viewport);

    const uint32_t kLeft = 1, kRight = 2, kTop = 4, kBottom = 8, kFront = 0x10, kBack = 0x20;
    // dwOffscreen is the AND of the vertices' clip flags when clipping (all
    // bits for no vertices), and 0 for D3DTRANSFORM_UNCLIPPED.
    uint32_t inter = ~0u, uni = 0;
    float ex1 = 1e30f, ey1 = 1e30f, ex2 = -1e30f, ey2 = -1e30f;
    const uint32_t copyBytes = std::min({16u, inSize > 16 ? inSize - 16 : 0u, outSize > 16 ? outSize - 16 : 0u});
    const uint32_t tlBytes = std::min(16u, outSize);  // sx, sy, sz, rhw: what fits
    const float xMin = (vmap.kind == 2) ? vmap.clipX : -((vmap.scaleX != 0.0f) ? (vmap.w * 0.5f / vmap.scaleX) : 1.0f);
    const float xMax = (vmap.kind == 2) ? (vmap.clipX + vmap.clipW) : -xMin;
    const float yMax = (vmap.kind == 2) ? vmap.clipY : ((vmap.scaleY != 0.0f) ? (vmap.h * 0.5f / vmap.scaleY) : 1.0f);
    const float yMin = (vmap.kind == 2) ? (vmap.clipY - vmap.clipH) : -yMax;
    for (uint32_t i = 0; i < count; i++) {
        const float* in = (const float*)engine->GetPointer(lpIn + i * inSize);
        uint8_t* out = engine->GetPointer(lpOut + i * outSize);
        if (!in || !out) continue;
        float v[4];
        for (int c = 0; c < 4; c++)
            v[c] = in[0] * wvp[0 * 4 + c] + in[1] * wvp[1 * 4 + c] + in[2] * wvp[2 * 4 + c] + wvp[3 * 4 + c];
        uint32_t cf = 0;
        if (v[0] < xMin * v[3]) cf |= kLeft;
        if (v[0] > xMax * v[3]) cf |= kRight;
        if (v[1] > yMax * v[3]) cf |= kTop;
        if (v[1] < yMin * v[3]) cf |= kBottom;
        // D3DVIEWPORT2 data clips z to [minZ, maxZ]; D3DVIEWPORT data to [0, 1].
        const float zMin = (vmap.kind == 2) ? vmap.minZ : 0.0f, zMax = (vmap.kind == 2) ? vmap.maxZ : 1.0f;
        if (v[2] < zMin * v[3]) cf |= kFront;
        if (v[2] > zMax * v[3]) cf |= kBack;
        inter &= cf;
        uni |= cf;

        TLVertex tlv{};
        if (v[3] > 0.0f) {
            vmap.Project(v[0], v[1], v[2], v[3], tlv);
            tlv.sz = (v[2] / v[3] - zMin) / (zMax - zMin);
        } else { tlv.sx = tlv.sy = 0.0f; tlv.sz = 0.0f; tlv.rhw = 0.0f; }
        std::memcpy(out, &tlv.sx, tlBytes);
        if (copyBytes) std::memcpy(out + 16, (const uint8_t*)in + 16, copyBytes);
        if (v[3] > 0.0f && std::isfinite(tlv.sx) && std::isfinite(tlv.sy)) {
            ex1 = std::min(ex1, tlv.sx); ey1 = std::min(ey1, tlv.sy);
            ex2 = std::max(ex2, tlv.sx); ey2 = std::max(ey2, tlv.sy);
        }
        if ((flags & kClipped) && lpHOut) {
            uint8_t* h = engine->GetPointer(lpHOut + i * 16);
            if (h) { std::memcpy(h, &cf, 4); std::memcpy(h + 4, v, 12); }
        }
    }
    if (!(flags & kClipped)) inter = 0;
    if (offscreenPtr) engine->Write32(offscreenPtr, inter);
    engine->Write32(data + 28, inter);
    engine->Write32(data + 32, uni);
    if (ex1 <= ex2) {
        ex1 = std::clamp(ex1, vmap.x, vmap.x + vmap.w); ex2 = std::clamp(ex2, vmap.x, vmap.x + vmap.w);
        ey1 = std::clamp(ey1, vmap.y, vmap.y + vmap.h); ey2 = std::clamp(ey2, vmap.y, vmap.y + vmap.h);
        engine->Write32(data + 36, (uint32_t)(int32_t)std::floor(ex1));
        engine->Write32(data + 40, (uint32_t)(int32_t)std::floor(ey1));
        engine->Write32(data + 44, (uint32_t)(int32_t)std::ceil(ex2));
        engine->Write32(data + 48, (uint32_t)(int32_t)std::ceil(ey2));
    }
    return 0;
}

static int __stdcall Dev1_Execute(void* self, void* buffer, void* viewport, uint32_t flags) {
    Guest* engine = Host::GetEngine();
    uint32_t da = GetD3D7DevAddr(self);
    uint32_t eb = (uint32_t)(uintptr_t)buffer;
    uint32_t vp = (uint32_t)(uintptr_t)viewport;
    CheckExecuteBuffers("Execute");
    if (!engine || !da || !eb) return DDERR_INVALIDPARAMS;

    // Execute buffer object: +4 data ptr, +8 size, +12 D3DEXECUTEDATA
    // (dwSize, dwVertexOffset, dwVertexCount, dwInstructionOffset, dwInstructionLength, dwHVertexOffset)
    uint32_t data = engine->Read32(eb + 4);
    uint32_t size = engine->Read32(eb + 8);
    uint32_t vtxOff = engine->Read32(eb + 16);
    uint32_t vtxCount = engine->Read32(eb + 20);
    uint32_t insOff = engine->Read32(eb + 24);
    uint32_t insLen = engine->Read32(eb + 28);
    if (!data || insOff >= size) return DDERR_INVALIDPARAMS;
    if (insOff + insLen > size) insLen = size - insOff;
    const uint8_t* base = engine->GetPointer(data);
    if (!base) return DDERR_INVALIDPARAMS;

    Dev1ExecState& st = s_execState[(uint32_t)(uintptr_t)self];
    s_lastExecDevice = (uint32_t)(uintptr_t)self;
    if (vp) {
        LinkViewportToDevice(vp, da);
        ApplyLegacyViewportToDevice(vp, true);
    }
    const ViewportMap vmap = ReadViewportMap(vp);

    std::vector<TLVertex> tl(vtxCount);
    // Per vertex: never filled (triangles using it are dropped), drawable as is, or
    // transformed in front of the near plane (z < 0 in clip space). Vertices the game
    // hands over already transformed (COPY) are drawn whatever their RHW, as DX3 did.
    enum : uint8_t { kUnfilled, kDrawable, kNearClip };
    std::vector<uint8_t> vstate(vtxCount, kUnfilled);
    std::vector<std::array<float, 4>> clipPos(vtxCount);
    // tl beyond baseCount holds vertices made by near-plane clipping; dropped on flush.
    size_t baseCount = tl.size();
    std::vector<uint16_t> tris, lines;
    uint32_t status = 0;
    static int s_logBudget = 8;
    const bool log = s_logBudget > 0;
    // Geometry diagnostics: the first few Executes that carry vertices.
    static int s_geoLogBudget = 6;
    const bool geoLog = vtxCount > 0 && s_geoLogBudget > 0;
    if (geoLog) --s_geoLogBudget;
    std::string opTrace;
    uint32_t geoTris = 0, geoDropUnfilled = 0, geoNearClip = 0;
    if (log) {
        --s_logBudget;
        LOG_INFO << "[D3DDevice1] Execute vtx=" << vtxCount << " ins=" << insLen << " vp=0x" << std::hex << vp
                 << " vpKind=" << std::dec << vmap.kind << std::endl;
    }

    float exMinX = 1e30f, exMinY = 1e30f, exMaxX = -1e30f, exMaxY = -1e30f;   // drawn screen extent
    const uint32_t kTLFVF = 0x1C4; // XYZRHW | DIFFUSE | SPECULAR | TEX1
    auto drawIndexed = [&](uint32_t primType, std::vector<uint16_t>& idx) {
        if (idx.empty() || tl.empty()) { idx.clear(); return; }
        uint32_t vBytes = (uint32_t)(tl.size() * sizeof(TLVertex));
        uint32_t iBytes = (uint32_t)(idx.size() * 2);
        for (uint16_t k : idx) {
            if (k >= tl.size() || !std::isfinite(tl[k].sx) || !std::isfinite(tl[k].sy)) continue;
            exMinX = std::min(exMinX, tl[k].sx); exMaxX = std::max(exMaxX, tl[k].sx);
            exMinY = std::min(exMinY, tl[k].sy); exMaxY = std::max(exMaxY, tl[k].sy);
        }
        uint32_t mem = EnsureScratch(st, vBytes + iBytes);
        engine->WriteBlock(mem, tl.data(), vBytes);
        engine->WriteBlock(mem + vBytes, idx.data(), iBytes);
        D3DInternal::DrawIndexedPrimitive(da, primType, kTLFVF, mem, (uint32_t)tl.size(), mem + vBytes,
                                          (uint32_t)idx.size(), 0);
        idx.clear();
    };
    auto flush = [&]() {
        drawIndexed(4 /*D3DPT_TRIANGLELIST*/, tris);
        drawIndexed(2 /*D3DPT_LINELIST*/, lines);
        tl.resize(baseCount);
    };

    // DX3 clipped transformed triangles against the frustum. Without a near-plane
    // clip, triangles reaching behind the camera had to be dropped whole: Wipeout
    // XL's track floor vanished under the ship. Clip in homogeneous space against
    // z >= 0 and fan the result out of new TL vertices.
    struct ClipVert { float p[4]; float col[4], spec[4]; float tu, tv; };
    auto unpack = [](uint32_t c, float* out) {
        for (int i = 0; i < 4; i++) out[i] = (float)((c >> (24 - i * 8)) & 0xFF);
    };
    auto pack = [](const float* in) {
        uint32_t c = 0;
        for (int i = 0; i < 4; i++) c |= (uint32_t)std::lround(std::clamp(in[i], 0.0f, 255.0f)) << (24 - i * 8);
        return c;
    };
    auto clipTriangle = [&](uint16_t a, uint16_t b, uint16_t c) {
        ClipVert in[3];
        const uint16_t idx[3] = {a, b, c};
        for (int k = 0; k < 3; k++) {
            const TLVertex& v = tl[idx[k]];
            std::memcpy(in[k].p, clipPos[idx[k]].data(), sizeof(in[k].p));
            unpack(v.color, in[k].col);
            unpack(v.specular, in[k].spec);
            in[k].tu = v.tu;
            in[k].tv = v.tv;
        }
        ClipVert out[4];
        int n = 0;
        for (int k = 0; k < 3; k++) {
            const ClipVert& cur = in[k];
            const ClipVert& nxt = in[(k + 1) % 3];
            const float dc = cur.p[2], dn = nxt.p[2];
            if (dc >= 0.0f) out[n++] = cur;
            if ((dc >= 0.0f) != (dn >= 0.0f)) {
                const float t = dc / (dc - dn);
                ClipVert& m = out[n++];
                for (int i = 0; i < 4; i++) {
                    m.p[i] = cur.p[i] + (nxt.p[i] - cur.p[i]) * t;
                    m.col[i] = cur.col[i] + (nxt.col[i] - cur.col[i]) * t;
                    m.spec[i] = cur.spec[i] + (nxt.spec[i] - cur.spec[i]) * t;
                }
                m.tu = cur.tu + (nxt.tu - cur.tu) * t;
                m.tv = cur.tv + (nxt.tv - cur.tv) * t;
            }
        }
        if (n < 3 || tl.size() + n > 0xFFFF) return;
        for (int k = 0; k < n; k++)
            if (!(out[k].p[3] > 0.0f)) return;
        const uint16_t first = (uint16_t)tl.size();
        for (int k = 0; k < n; k++) {
            TLVertex v;
            vmap.Project(out[k].p[0], out[k].p[1], out[k].p[2], out[k].p[3], v);
            v.color = pack(out[k].col);
            v.specular = pack(out[k].spec);
            v.tu = out[k].tu;
            v.tv = out[k].tv;
            tl.push_back(v);
        }
        for (int k = 1; k + 1 < n; k++) {
            tris.push_back(first);
            tris.push_back((uint16_t)(first + k));
            tris.push_back((uint16_t)(first + k + 1));
        }
    };

    uint32_t pc = insOff;
    const uint32_t end = insOff + insLen;
    bool done = false;
    while (!done && pc + 4 <= end) {
        const uint8_t* ins = base + pc;
        uint8_t op = ins[0];
        uint8_t esz = ins[1];
        uint16_t count;
        std::memcpy(&count, ins + 2, 2);
        uint32_t bodyStart = pc + 4;
        uint32_t next = bodyStart + (uint32_t)esz * count;
        if (next > end) break;
        auto rd32 = [&](uint32_t off) { uint32_t v; std::memcpy(&v, base + off, 4); return v; };
        auto rd16 = [&](uint32_t off) { uint16_t v; std::memcpy(&v, base + off, 2); return v; };
        if (geoLog) opTrace += std::to_string(op) + "x" + std::to_string(count) + " ";

        switch (op) {
        case 1: // D3DOP_POINT: D3DPOINT { WORD wCount, wFirst }
            flush();
            for (uint32_t i = 0; i < count; i++) {
                uint16_t n = rd16(bodyStart + i * esz), first = rd16(bodyStart + i * esz + 2);
                std::vector<uint16_t> idx;
                for (uint32_t k = 0; k < n && first + k < tl.size(); k++) idx.push_back((uint16_t)(first + k));
                drawIndexed(1 /*D3DPT_POINTLIST*/, idx);
            }
            break;
        case 2: // D3DOP_LINE: D3DLINE { WORD v1, v2 }
            for (uint32_t i = 0; i < count; i++) {
                uint16_t a = rd16(bodyStart + i * esz), b = rd16(bodyStart + i * esz + 2);
                if (a < tl.size() && b < tl.size()) { lines.push_back(a); lines.push_back(b); }
            }
            break;
        case 3: // D3DOP_TRIANGLE: D3DTRIANGLE { WORD v1, v2, v3, wFlags }
            for (uint32_t i = 0; i < count; i++) {
                uint32_t o = bodyStart + i * esz;
                uint16_t a = rd16(o), b = rd16(o + 2), c = rd16(o + 4);
                if (a >= baseCount || b >= baseCount || c >= baseCount ||
                    vstate[a] == kUnfilled || vstate[b] == kUnfilled || vstate[c] == kUnfilled) {
                    ++geoDropUnfilled;
                    continue;
                }
                if (vstate[a] == kNearClip || vstate[b] == kNearClip || vstate[c] == kNearClip) {
                    ++geoNearClip;
                    clipTriangle(a, b, c);
                } else {
                    ++geoTris;
                    tris.push_back(a); tris.push_back(b); tris.push_back(c);
                }
            }
            break;
        case 4: // D3DOP_MATRIXLOAD: { hDest, hSrc }
            for (uint32_t i = 0; i < count; i++) {
                uint32_t dst = rd32(bodyStart + i * esz), src = rd32(bodyStart + i * esz + 4);
                std::memcpy(&s_matrices[dst], MatrixOrIdentity(src), 64);
            }
            break;
        case 5: // D3DOP_MATRIXMULTIPLY: { hDest, hSrc1, hSrc2 } dest = src1 * src2
            for (uint32_t i = 0; i < count; i++) {
                uint32_t o = bodyStart + i * esz;
                uint32_t dst = rd32(o), a = rd32(o + 4), b = rd32(o + 8);
                float out[16];
                MatMul(out, MatrixOrIdentity(a), MatrixOrIdentity(b));
                std::memcpy(&s_matrices[dst], out, 64);
            }
            break;
        case 6: // D3DOP_STATETRANSFORM: D3DSTATE { type, matrix handle }
            flush();
            for (uint32_t i = 0; i < count; i++) {
                uint32_t type = rd32(bodyStart + i * esz), h = rd32(bodyStart + i * esz + 4);
                if (type == 1) st.world = h;
                else if (type == 2) st.view = h;
                else if (type == 3) st.proj = h;
            }
            break;
        case 7: // D3DOP_STATELIGHT
            flush();
            for (uint32_t i = 0; i < count; i++) {
                uint32_t type = rd32(bodyStart + i * esz), val = rd32(bodyStart + i * esz + 4);
                switch (type) {
                case 1: st.material = val; break;                                    // MATERIAL
                case 2: st.ambient = val; D3DInternal::SetRenderState(da, 139, val); break; // AMBIENT
                case 4: D3DInternal::SetRenderState(da, 140, val); break;             // FOGMODE
                case 5: D3DInternal::SetRenderState(da, 36, val); break;              // FOGSTART
                case 6: D3DInternal::SetRenderState(da, 37, val); break;              // FOGEND
                case 7: D3DInternal::SetRenderState(da, 38, val); break;              // FOGDENSITY
                default: break;
                }
            }
            break;
        case 8: // D3DOP_STATERENDER: DX3 render state numbers match D3D7's
            flush();
            for (uint32_t i = 0; i < count; i++)
                D3DInternal::SetRenderState(da, rd32(bodyStart + i * esz), rd32(bodyStart + i * esz + 4));
            break;
        case 9: { // D3DOP_PROCESSVERTICES: { dwFlags, wStart, wDest, dwCount, dwReserved }
            flush();
            float wv[16], wvp[16];
            MatMul(wv, MatrixOrIdentity(st.world), MatrixOrIdentity(st.view));
            MatMul(wvp, wv, MatrixOrIdentity(st.proj));
            const float* world = MatrixOrIdentity(st.world);
            for (uint32_t i = 0; i < count; i++) {
                uint32_t o = bodyStart + i * esz;
                uint32_t pflags = rd32(o);
                uint32_t start = rd16(o + 4), dest = rd16(o + 6), n = rd32(o + 8);
                uint32_t opKind = pflags & 7;
                if (dest + n > tl.size()) {
                    tl.resize(dest + n);
                    vstate.resize(dest + n, kUnfilled);
                    clipPos.resize(dest + n);
                    baseCount = tl.size();
                }
                LightSetup ls;
                if (opKind == 0) {
                    const D3DDeviceState* ds = D3DInternal::GetDeviceState(da);
                    ls = BuildLights(st, vp, ds && ds->renderstate[29] /* D3DRENDERSTATE_SPECULARENABLE */);
                }
                if (geoLog) {
                    char b[160];
                    std::snprintf(b, sizeof(b), "[pv flags=0x%x start=%u dest=%u n=%u w=%u v=%u p=%u] ",
                                  pflags, start, dest, n, st.world, st.view, st.proj);
                    opTrace += b;
                }
                for (uint32_t k = 0; k < n; k++) {
                    uint32_t srcIdx = start + k;
                    if (srcIdx >= vtxCount || vtxOff + (srcIdx + 1) * 32 > size) break;
                    const uint8_t* sv = base + vtxOff + srcIdx * 32;
                    TLVertex& out = tl[dest + k];
                    if (opKind == 2) { // COPY: already D3DTLVERTEX
                        std::memcpy(&out, sv, 32);
                        vstate[dest + k] = kDrawable;
                        continue;
                    }
                    float v[8];
                    std::memcpy(v, sv, 32);
                    float x = v[0], y = v[1], z = v[2];
                    float cx = x * wvp[0] + y * wvp[4] + z * wvp[8] + wvp[12];
                    float cy = x * wvp[1] + y * wvp[5] + z * wvp[9] + wvp[13];
                    float cz = x * wvp[2] + y * wvp[6] + z * wvp[10] + wvp[14];
                    float cw = x * wvp[3] + y * wvp[7] + z * wvp[11] + wvp[15];
                    vmap.Project(cx, cy, cz, cw, out);
                    clipPos[dest + k] = {cx, cy, cz, cw};
                    vstate[dest + k] = (cz < 0.0f || cw <= 0.0f) ? kNearClip : kDrawable;
                    // D3DSTATUS: CLIPUNION bits are the D3DCLIP_* flags, CLIPINTERSECTION
                    // the same flags << 12. SETSTATUS seeds the intersection with all
                    // bits and d3drm branches to EXIT while it says every vertex is
                    // outside one plane, so without this every object was skipped.
                    uint32_t cf = 0;
                    if (cx < -cw) cf |= 0x01;  // LEFT
                    if (cx > cw) cf |= 0x02;   // RIGHT
                    if (cy > cw) cf |= 0x04;   // TOP
                    if (cy < -cw) cf |= 0x08;  // BOTTOM
                    if (cz < 0.0f) cf |= 0x10; // FRONT
                    if (cz > cw) cf |= 0x20;   // BACK
                    status |= cf;
                    status &= ~(((~cf) & 0xFFFu) << 12);
                    if (cf == 0) status &= ~0x01000000u; // D3DSTATUS_ZNOTVISIBLE
                    if (opKind == 1) { // TRANSFORM: D3DLVERTEX {x,y,z,res,color,specular,tu,tv}
                        std::memcpy(&out.color, sv + 16, 4);
                        std::memcpy(&out.specular, sv + 20, 4);
                    } else if (!(pflags & 0x10)) { // TRANSFORMLIGHT: D3DVERTEX {x,y,z,nx,ny,nz,tu,tv}
                        out.color = LightVertex(ls, world, v, &out.specular);
                    }
                    out.tu = v[6];
                    out.tv = v[7];
                }
            }
            break;
        }
        case 10: // D3DOP_TEXTURELOAD: { hDestTexture, hSrcTexture } (handles are surfaces)
            flush();
            for (uint32_t i = 0; i < count; i++)
                DDrawSurfaceInternal::LoadTexture(ResolveLegacyTextureHandle(rd32(bodyStart + i * esz)),
                                                  ResolveLegacyTextureHandle(rd32(bodyStart + i * esz + 4)));
            break;
        case 11: // D3DOP_EXIT
            done = true;
            break;
        case 12: { // D3DOP_BRANCHFORWARD: D3DBRANCH { dwMask, dwValue, bNegate, dwOffset }
            bool branched = false;
            for (uint32_t i = 0; i < count && !branched; i++) {
                uint32_t o = bodyStart + i * esz;
                uint32_t mask = rd32(o), value = rd32(o + 4), negate = rd32(o + 8), offset = rd32(o + 12);
                bool match = (status & mask) == value;
                if (geoLog) {
                    char b[120];
                    std::snprintf(b, sizeof(b), "[br mask=0x%x val=0x%x neg=%u off=%u st=0x%x] ", mask, value, negate, offset, status);
                    opTrace += b;
                }
                if (negate ? !match : match) {
                    branched = true;
                    if (offset == 0) done = true;
                    else next = pc + offset; // relative to this instruction
                }
            }
            break;
        }
        case 13: // D3DOP_SPAN: not used by DX3 HAL games we run
            if (log) LOG_INFO << "[D3DDevice1] Execute: SPAN ignored" << std::endl;
            break;
        case 14: // D3DOP_SETSTATUS: D3DSTATUS { dwFlags, dwStatus, drExtent }
            if (count) status = rd32(bodyStart + (count - 1) * esz + 4);
            break;
        default:
            if (log) LOG_INFO << "[D3DDevice1] Execute: unknown opcode " << (int)op << std::endl;
            done = true;
            break;
        }
        if (next <= pc) break; // malformed stream; never loop
        pc = next;
    }
    flush();

    if (geoLog) {
        LOG_INFO << "[D3DDevice1] ExecGeo vtx=" << vtxCount << " ops: " << opTrace << std::endl;
        LOG_INFO << "[D3DDevice1] ExecGeo tris=" << geoTris << " nearClip=" << geoNearClip
                 << " dropUnfilled=" << geoDropUnfilled << " extent=" << exMinX << "," << exMinY << "-"
                 << exMaxX << "," << exMaxY << " vmap=" << vmap.x << "," << vmap.y << " " << vmap.w << "x" << vmap.h
                 << " scale=" << vmap.scaleX << "," << vmap.scaleY << " z=" << vmap.minZ << ".." << vmap.maxZ << std::endl;
        for (size_t i = 0; i < std::min<size_t>(tl.size(), 3); i++)
            LOG_INFO << "[D3DDevice1] ExecGeo tl[" << i << "] " << tl[i].sx << "," << tl[i].sy << "," << tl[i].sz
                     << " rhw=" << tl[i].rhw << " clip=" << clipPos[i][0] << "," << clipPos[i][1] << ","
                     << clipPos[i][2] << "," << clipPos[i][3] << " st=" << (int)vstate[i] << std::endl;
        for (uint32_t h : {st.world, st.view, st.proj}) {
            const float* m = MatrixOrIdentity(h);
            LOG_INFO << "[D3DDevice1] ExecGeo mat " << h << ": " << m[0] << " " << m[5] << " " << m[10] << " " << m[11]
                     << " | " << m[12] << " " << m[13] << " " << m[14] << " " << m[15] << std::endl;
        }
    }

    // D3DEXECUTEDATA.dsStatus (object +36): dwFlags, dwStatus, drExtent. d3drm reads
    // the extent back through GetExecuteData to build its dirty rectangle, so it must
    // be defined even when nothing was drawn (then: the whole viewport).
    float x1 = vmap.x, y1 = vmap.y, x2 = vmap.x + vmap.w, y2 = vmap.y + vmap.h;
    if (exMinX <= exMaxX && exMinY <= exMaxY) {
        // DX3 clipped to the viewport before reporting; d3drm shifts these into
        // 16.16 fixed point for its dirty-rect list, so off-screen vertex positions
        // (or NaN) must not leak out.
        x1 = std::clamp(exMinX, vmap.x, vmap.x + vmap.w);
        x2 = std::clamp(exMaxX, vmap.x, vmap.x + vmap.w);
        y1 = std::clamp(exMinY, vmap.y, vmap.y + vmap.h);
        y2 = std::clamp(exMaxY, vmap.y, vmap.y + vmap.h);
    }
    engine->Write32(eb + 36, 0);
    engine->Write32(eb + 40, status);
    engine->Write32(eb + 44, (uint32_t)(int32_t)std::floor(x1));
    engine->Write32(eb + 48, (uint32_t)(int32_t)std::floor(y1));
    engine->Write32(eb + 52, (uint32_t)(int32_t)std::ceil(x2));
    engine->Write32(eb + 56, (uint32_t)(int32_t)std::ceil(y2));
    return 0;
}

static int __stdcall Dev1_EnumTextureFormats(void* self, void* callback, void* context) {
    uint32_t da = GetD3D7DevAddr(self);
    return da ? D3DInternal::EnumTextureFormats(da, (uint32_t)(uintptr_t)callback, (uint32_t)(uintptr_t)context, true) : DDERR_INVALIDOBJECT;
}

static int __stdcall Dev1_GetDirect3D(void* self, void** d3d) {
    uint32_t da = GetD3D7DevAddr(self);
    return da ? D3DInternal::GetDirect3D(da, (uint32_t)(uintptr_t)d3d, 1) : DDERR_INVALIDOBJECT;
}

void CreateIDirect3DDeviceV1(uint32_t objAddr, uint32_t d3d7DeviceAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    LOG_INFO << "[D3D] Creating IDirect3DDevice v1 at 0x" << std::hex << objAddr
             << " linked D3D7=0x" << d3d7DeviceAddr << std::dec << std::endl;

    engine->Write32(objAddr + 4, d3d7DeviceAddr);
    // Version 1 devices start with color keying on (Wine does the same): execute
    // buffer titles rely on the texture's source key without ever enabling it.
    if (d3d7DeviceAddr) D3DInternal::SetRenderState(d3d7DeviceAddr, D3DRENDERSTATE_COLORKEYENABLE, 1);

    // IDirect3DDevice has 22 methods (0-21)
    uint32_t vtable = Host::AllocateGuest(22 * 4);
    auto reg = [&](int idx, const char* name, auto fn, uint32_t args) {
        uint32_t ga = engine->RegisterStub("d3ddev_v1", name, fn, args);
        engine->Write32(vtable + (idx * 4), ga);
    };

    // Slot order from d3d.h IDirect3DDevice (DX3).
    reg(0,  "QueryInterface",     Dev1_QueryInterface,      3);
    reg(1,  "AddRef",             Dev1_AddRef,              1);
    reg(2,  "Release",            Dev1_Release,             1);
    reg(3,  "Initialize",         Dev1_Initialize,          4);
    reg(4,  "GetCaps",            Dev1_GetCaps,             3);
    reg(5,  "SwapTextureHandles", Dev1_SwapTextureHandles,  3);
    reg(6,  "CreateExecuteBuffer",Dev1_CreateExecuteBuffer, 4);
    reg(7,  "GetStats",           Dev1_GetStats,            2);
    reg(8,  "Execute",            Dev1_Execute,             4);
    reg(9,  "AddViewport",        Dev1_AddViewport,         2);
    reg(10, "DeleteViewport",     Dev1_DeleteViewport,      2);
    reg(11, "NextViewport",       Dev1_NextViewport,        4);
    reg(12, "Pick",               Dev1_Pick,                5);
    reg(13, "GetPickRecords",     Dev1_GetPickRecords,      3);
    reg(14, "EnumTextureFormats", Dev1_EnumTextureFormats,  3);
    reg(15, "CreateMatrix",       Dev1_CreateMatrix,        2);
    reg(16, "SetMatrix",          Dev1_SetMatrix,           3);
    reg(17, "GetMatrix",          Dev1_GetMatrix,           3);
    reg(18, "DeleteMatrix",       Dev1_DeleteMatrix,        2);
    reg(19, "BeginScene",         Dev1_BeginScene,          1);
    reg(20, "EndScene",           Dev1_EndScene,            1);
    reg(21, "GetDirect3D",        Dev1_GetDirect3D,         2);

    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
