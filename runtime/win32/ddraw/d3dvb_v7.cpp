#include "ddraw_interfaces.h"
#include "d3d_internal.h"
#include "host.h"
#include "diagnostics/log.h"
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include "ddraw_errors.h"

namespace DDraw {

// Each vertex buffer's interface version (1: IDirect3D3, 7: IDirect3D7) and
// the IDirect3D that made it, which it holds a reference on until its last
// Release (Windows; ddraw tests test_vb_refcount).
namespace {
struct VBInfo { int version; uint32_t d3d; };
std::map<uint32_t, VBInfo> s_vbInfo;
std::mutex s_vbMutex;
}

void RegisterVertexBuffer(uint32_t vb, int version, uint32_t d3d) {
    {
        std::lock_guard<std::mutex> lock(s_vbMutex);
        s_vbInfo[vb] = {version, d3d};
    }
    Host::MyDD_AddRef((void*)(uintptr_t)vb);   // the creator's reference
    if (d3d) Host::MyDD_AddRef((void*)(uintptr_t)d3d);
}

// IDirect3DVertexBuffer(7) Methods
static int __stdcall VB7_QueryInterface(void* self, void* riid, void** ppvObj) {
    Guest* engine = Host::GetEngine();
    if (!engine || !ppvObj) return DDERR_INVALIDPARAMS;
    const uint32_t vb = (uint32_t)(uintptr_t)self;
    const uint8_t* g = riid ? engine->GetPointer((uint32_t)(uintptr_t)riid) : nullptr;
    int version = 7;
    {
        std::lock_guard<std::mutex> lock(s_vbMutex);
        auto it = s_vbInfo.find(vb);
        if (it != s_vbInfo.end()) version = it->second.version;
    }
    static const uint8_t kIUnknown[16] = {0,0,0,0, 0,0, 0,0, 0xC0,0,0,0,0,0,0,0x46};
    static const uint8_t kVB1[16] = {0x55,0x35,0x50,0x7a, 0x83,0x4a, 0xd1,0x11, 0xa5,0xdb,0x00,0xa0,0xc9,0x03,0x67,0xf8};
    static const uint8_t kVB7[16] = {0x7d,0x9e,0x04,0xf5, 0x61,0x48, 0xd2,0x11, 0xa4,0x07,0x00,0xa0,0xc9,0x06,0x29,0xa8};
    const bool ok = g && (!memcmp(g, kIUnknown, 16) || !memcmp(g, version == 7 ? kVB7 : kVB1, 16));
    engine->Write32((uint32_t)(uintptr_t)ppvObj, ok ? vb : 0);
    if (!ok) return 0x80004002; // E_NOINTERFACE
    Host::MyDD_AddRef(self);
    return D3D_OK;
}

static uint32_t __stdcall VB7_AddRef(void* self) {
    return Host::MyDD_AddRef(self);
}

static uint32_t __stdcall VB7_Release(void* self) {
    const uint32_t vb = (uint32_t)(uintptr_t)self;
    const uint32_t ref = Host::MyDD_Release(self);
    if (ref == 0) {
        uint32_t d3d = 0;
        {
            std::lock_guard<std::mutex> lock(s_vbMutex);
            auto it = s_vbInfo.find(vb);
            if (it != s_vbInfo.end()) { d3d = it->second.d3d; s_vbInfo.erase(it); }
        }
        if (d3d) Host::MyDD_Release((void*)(uintptr_t)d3d);
    }
    return ref;
}

static int __stdcall VB7_Lock(void* self, uint32_t flags, void** lplpData, uint32_t* lpSize) {
    // self is the pointer to the guest object (vtable pointer is at self)
    // We stored the vertex data pointer at self + 4 (see CreateIDirect3DVertexBuffer7)
    // and size at self + 8
    
    Guest* engine = Host::GetEngine();
    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    uint32_t dataPtr = engine->Read32(selfAddr + 4);
    uint32_t size = engine->Read32(selfAddr + 8);
    
    LOG_INFO << "[D3DVB7] Lock flags=" << flags << " data=" << std::hex << dataPtr << " size=" << std::dec << size << std::endl;
    
    if (lplpData) {
        engine->Write32((uint32_t)(uintptr_t)lplpData, dataPtr);
    }
    
    // lpSize is undocumented/optional in some calls but nice to have? 
    // Actually D3D7 Lock signature is: Lock(DWORD dwFlags, LPVOID *lplpData, LPDWORD lpdwSize)
    if (lpSize) {
        engine->Write32((uint32_t)(uintptr_t)lpSize, size);
    }
    
    return 0; // D3D_OK
}

static int __stdcall VB7_Unlock(void* self) {
    LOG_INFO << "[D3DVB7] Unlock" << std::endl;
    return 0; // D3D_OK
}

// --- Matrix/Vertex helpers for ProcessVertices ---

// 4x4 matrix multiply: out = a * b
static void MatrixMultiply(float* out, const float* a, const float* b) {
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            float sum = 0;
            for (int k = 0; k < 4; k++) sum += a[i*4+k] * b[k*4+j];
            out[i*4+j] = sum;
        }
    }
}

// Transform 4-component row vector: out = v * m (D3D matrices are row-major, row-vector)
static void VecTransform(float* out, const float* m, const float* v) {
    for (int j = 0; j < 4; j++) {
        out[j] = v[0]*m[j] + v[1]*m[4+j] + v[2]*m[8+j] + v[3]*m[12+j];
    }
}

// Read source vertex attribute at byte offset, copy to dest buffer
static void CopyAttribute(uint8_t* dst, uint8_t* src, uint32_t srcFVF, uint32_t dstFVF, uint32_t& srcOff, uint32_t& dstOff) {
    // Copy what we can — both FVFs should match for attribs after position
    // Position handling: XYZ (src, 12 bytes) → XYZRHW (dst, 16 bytes, written by caller)
    // For XYZ-only: skip 12 bytes in src for position
    if (srcFVF & 0x002) srcOff += 12; // XYZ
    else if (srcFVF & 0x004) srcOff += 16; // XYZRHW

    // For dest, position is always RHW (16 bytes) — written by caller
    dstOff += 16; // XYZRHW

    // Normal (D3DFVF_NORMAL = 0x010)
    if (srcFVF & 0x010) {
        *(float*)(dst + dstOff) = *(float*)(src + srcOff);
        *(float*)(dst + dstOff + 4) = *(float*)(src + srcOff + 4);
        *(float*)(dst + dstOff + 8) = *(float*)(src + srcOff + 8);
        srcOff += 12;
    }
    if (dstFVF & 0x010) dstOff += 12;

    // Diffuse (D3DFVF_DIFFUSE = 0x040)
    if (srcFVF & 0x040) {
        *(uint32_t*)(dst + dstOff) = *(uint32_t*)(src + srcOff);
        srcOff += 4;
    }
    if (dstFVF & 0x040) dstOff += 4;

    // Specular (D3DFVF_SPECULAR = 0x080)
    if (srcFVF & 0x080) {
        *(uint32_t*)(dst + dstOff) = *(uint32_t*)(src + srcOff);
        srcOff += 4;
    }
    if (dstFVF & 0x080) dstOff += 4;

    // Tex coords (D3DFVF_TEXCOUNT_MASK = 0xf00)
    int srcTexCount = (srcFVF >> 8) & 0xf;
    int dstTexCount = (dstFVF >> 8) & 0xf;
    int texCopy = (srcTexCount < dstTexCount) ? srcTexCount : dstTexCount;
    for (int t = 0; t < texCopy; t++) {
        *(float*)(dst + dstOff) = *(float*)(src + srcOff);
        *(float*)(dst + dstOff + 4) = *(float*)(src + srcOff + 4);
        srcOff += 8;
        dstOff += 8;
    }
}

// --- IDirect3DVertexBuffer7::ProcessVertices ---
//
// Processes untransformed vertices into a transformed vertex buffer.
// VertexOp flags: D3DVOP_TRANSFORM (required), D3DVOP_LIGHT, D3DVOP_CLIP
//
static int __stdcall VB7_ProcessVertices(void* self, uint32_t op, uint32_t destIndex, uint32_t count, void* srcBuffer, uint32_t srcIndex, void* device, uint32_t flags) {
    LOG_INFO << "[D3DVB7] ProcessVertices op=" << op << " destIdx=" << destIndex << " count=" << count
             << " srcIdx=" << srcIndex << " flags=" << flags << std::endl;

    // D3DVOP_TRANSFORM is required
    const uint32_t D3DVOP_TRANSFORM = 1;
    if (!(op & D3DVOP_TRANSFORM)) {
        LOG_INFO << "[D3DVB7] ProcessVertices: D3DVOP_TRANSFORM not set — returning DDERR_INVALIDPARAMS" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    Guest* engine = Host::GetEngine();
    if (!engine) return 0x80004005;

    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    uint32_t srcAddr = (uint32_t)(uintptr_t)srcBuffer;
    uint32_t deviceAddr = (uint32_t)(uintptr_t)device;
    // IDirect3DVertexBuffer (from IDirect3D3) is given an IDirect3DDevice3, a view
    // whose D3D7 core sits at self+4 (ddraw4 test_specular_lighting).
    if (deviceAddr && !D3DInternal::GetDeviceState(deviceAddr)) {
        const uint32_t core = GetD3D7DeviceAddr(device);
        if (core && D3DInternal::GetDeviceState(core)) deviceAddr = core;
    }

    // Read dest VB metadata (self)
    uint32_t dstDataPtr = engine->Read32(selfAddr + 4);
    uint32_t dstSize = engine->Read32(selfAddr + 8);
    uint32_t dstCaps = engine->Read32(selfAddr + 12); // unused
    uint32_t dstFVF = engine->Read32(selfAddr + 16);
    uint32_t dstNumVerts = engine->Read32(selfAddr + 20);

    // Read src VB metadata
    uint32_t srcDataPtr = engine->Read32(srcAddr + 4);
    uint32_t srcSize = engine->Read32(srcAddr + 8);
    uint32_t srcFVF = engine->Read32(srcAddr + 16);
    uint32_t srcNumVerts = engine->Read32(srcAddr + 20);

    LOG_INFO << "[D3DVB7] ProcessVertices srcFVF=0x" << std::hex << srcFVF
             << " dstFVF=0x" << dstFVF << std::dec
             << " srcData=0x" << std::hex << srcDataPtr << " dstData=0x" << dstDataPtr << std::dec << std::endl;

    // Get vertex strides
    uint32_t srcStride = GetVertexSize(srcFVF);
    uint32_t dstStride = GetVertexSize(dstFVF);

    // Bounds check
    if (srcIndex + count > srcNumVerts || destIndex + count > dstNumVerts) {
        LOG_INFO << "[D3DVB7] ProcessVertices: vertex range out of bounds" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // Get device state and transforms
    D3DDeviceState* state = D3DInternal::GetDeviceState(deviceAddr);
    if (!state) {
        LOG_INFO << "[D3DVB7] ProcessVertices: no device state" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // Compute combined WVP matrix = World * View * Projection
    // D3DTRANSFORMSTATE_WORLD = 1, D3DTRANSFORMSTATE_VIEW = 2, D3DTRANSFORMSTATE_PROJECTION = 3
    float wvp[16];
    float wv[16];
    const float* world = (const float*)&state->transforms[1];
    const float* view = (const float*)&state->transforms[2];
    const float* proj = (const float*)&state->transforms[3];
    MatrixMultiply(wv, world, view);
    MatrixMultiply(wvp, wv, proj);

    // Get viewport for screen transform
    float vpX = (float)state->viewport.dwX;
    float vpY = (float)state->viewport.dwY;
    float vpW = (float)state->viewport.dwWidth;
    float vpH = (float)state->viewport.dwHeight;
    float vpMinZ = state->viewport.dvMinZ;
    float vpMaxZ = state->viewport.dvMaxZ;
    if (vpW < 1) vpW = 640.0f;
    if (vpH < 1) vpH = 480.0f;

    bool doLight = (op & 0x400) != 0; // D3DVOP_LIGHT = 1 << 10 (it was read as 2)
    bool doClip = (op & 4) != 0;  // D3DVOP_CLIP = 4
    if (doClip) LOG_INFO << "[D3DVB7] ProcessVertices: D3DVOP_CLIP requested but not yet implemented" << std::endl;

    // Transform and D3DVOP_LIGHT for D3DFVF_XYZ sources: on the GPU (d3d7_process.comp),
    // with the CPU as fallback (D3DInternal::ProcessVertices).
    std::vector<D3DInternal::ProcessedVertex> processed;
    bool lit = false;
    const uint8_t* srcBase = engine->GetPointer(srcDataPtr + srcIndex * srcStride);
    const bool haveProcessed = !(srcFVF & 0x004) && srcBase &&
        D3DInternal::ProcessVertices(deviceAddr, srcFVF, srcBase, srcStride, count, doLight, processed, lit) &&
        processed.size() == count;

    // Get guest pointer for reading/writing vertex data
    // Process each vertex
    for (uint32_t i = 0; i < count; i++) {
        uint32_t srcOff = i * srcStride;  // byte offset within src data for this vertex
        uint32_t dstOff = i * dstStride;  // byte offset within dst data for this vertex

        // Calculate absolute guest addresses
        uint32_t srcVertexAddr = srcDataPtr + (srcIndex + i) * srcStride;
        uint32_t dstVertexAddr = dstDataPtr + (destIndex + i) * dstStride;

        uint8_t* srcVertex = engine->GetPointer(srcVertexAddr);
        uint8_t* dstVertex = engine->GetPointer(dstVertexAddr);
        if (!srcVertex || !dstVertex) continue;

        // --- Read source position (XYZ, 3 floats) ---
        float x = *(float*)(srcVertex + 0);
        float y = *(float*)(srcVertex + 4);
        float z = *(float*)(srcVertex + 8);
        float w = 1.0f;

        // Handle pre-transformed (XYZRHW) source — just copy through
        if (srcFVF & 0x004) {
            // Source is already in screen-space, copy position as-is
            *(float*)(dstVertex + 0) = *(float*)(srcVertex + 0);
            *(float*)(dstVertex + 4) = *(float*)(srcVertex + 4);
            *(float*)(dstVertex + 8) = *(float*)(srcVertex + 8);
            *(float*)(dstVertex + 12) = *(float*)(srcVertex + 12);
            // Position field consumed: 16 bytes
            uint32_t sOff = 16;
            uint32_t dOff = 16;
            // Copy remaining attributes
            CopyAttribute(dstVertex, srcVertex, srcFVF, dstFVF, sOff, dOff);
            continue;
        }

        if (haveProcessed) {
            const D3DInternal::ProcessedVertex& pv = processed[i];
            *(float*)(dstVertex + 0) = pv.x;
            *(float*)(dstVertex + 4) = pv.y;
            *(float*)(dstVertex + 8) = pv.z;
            *(float*)(dstVertex + 12) = pv.rhw;
        } else {
        // --- Transform by WVP (world * view * projection) ---
        float in[4] = { x, y, z, 1.0f };
        float out[4];
        VecTransform(out, wvp, in);

        // --- Perspective divide ---
        float invW = (out[3] != 0.0f) ? (1.0f / out[3]) : 1.0f;
        float ndcX = out[0] * invW;
        float ndcY = out[1] * invW;
        float ndcZ = out[2] * invW;

        // --- Viewport transform (NDC [-1,1] → screen pixels) ---
        // Note: D3D viewport Y is inverted (top-left origin)
        float screenX = vpX + vpW * (ndcX + 1.0f) * 0.5f;
        float screenY = vpY + vpH * (-ndcY + 1.0f) * 0.5f; // negate Y for top-left origin
        // D3D7 projection already maps clip z to [0,1] (not GL's [-1,1]).
        float screenZ = vpMinZ + (vpMaxZ - vpMinZ) * ndcZ;

        // --- Write transformed (TL) vertex ---
        *(float*)(dstVertex + 0) = screenX;
        *(float*)(dstVertex + 4) = screenY;
        *(float*)(dstVertex + 8) = screenZ;
        *(float*)(dstVertex + 12) = invW; // RHW
        }

        // --- Copy remaining attributes ---
        uint32_t sAttribOff = 12;  // skipped XYZ (3 floats)
        uint32_t dAttribOff = 16;  // wrote XYZRHW (4 floats)
        // D3DFVF_RESERVED1: D3DLVERTEX's dwReserved sits between position and colour.
        if (srcFVF & 0x020) sAttribOff += 4;
        if (dstFVF & 0x020) dAttribOff += 4;

        // Normal
        if (srcFVF & 0x010) {
            if (dstFVF & 0x010) {
                *(float*)(dstVertex + dAttribOff) = *(float*)(srcVertex + sAttribOff);
                *(float*)(dstVertex + dAttribOff + 4) = *(float*)(srcVertex + sAttribOff + 4);
                *(float*)(dstVertex + dAttribOff + 8) = *(float*)(srcVertex + sAttribOff + 8);
            }
            sAttribOff += 12;
            if (dstFVF & 0x010) dAttribOff += 12;
        }

        // Diffuse
        if (srcFVF & 0x040) {
            if (dstFVF & 0x040) {
                *(uint32_t*)(dstVertex + dAttribOff) = *(uint32_t*)(srcVertex + sAttribOff);
            }
            sAttribOff += 4;
            if (dstFVF & 0x040) dAttribOff += 4;
        }

        // Specular
        if (srcFVF & 0x080) {
            if (dstFVF & 0x080) {
                *(uint32_t*)(dstVertex + dAttribOff) = *(uint32_t*)(srcVertex + sAttribOff);
            }
            sAttribOff += 4;
            if (dstFVF & 0x080) dAttribOff += 4;
        }

        // Texture coordinates
        int srcTexCount = (srcFVF >> 8) & 0xf;
        int dstTexCount = (dstFVF >> 8) & 0xf;
        int texCopy = (srcTexCount < dstTexCount) ? srcTexCount : dstTexCount;
        for (int t = 0; t < texCopy; t++) {
            if (dstFVF & (0x100 << t)) { // this stage has tex coords
                *(float*)(dstVertex + dAttribOff) = *(float*)(srcVertex + sAttribOff);
                *(float*)(dstVertex + dAttribOff + 4) = *(float*)(srcVertex + sAttribOff + 4);
            }
            sAttribOff += 8;
            dAttribOff += 8;
        }

        // D3DVOP_LIGHT: the lit colours replace the copied ones (the destination's
        // diffuse and specular follow XYZRHW and an optional dwReserved).
        if (lit) {
            uint32_t colorOff = 16 + ((dstFVF & 0x020) ? 4 : 0);
            if (dstFVF & 0x040) { *(uint32_t*)(dstVertex + colorOff) = processed[i].diffuse; colorOff += 4; }
            if (dstFVF & 0x080) *(uint32_t*)(dstVertex + colorOff) = processed[i].specular;
        }
    }

    LOG_INFO << "[D3DVB7] ProcessVertices completed — " << count << " vertices processed" << std::endl;
    return 0; // D3D_OK
}

static int __stdcall VB7_Optimize(void* self, void* device, uint32_t flags) {
    LOG_INFO << "[D3DVB7] Optimize (Stub)" << std::endl;
    return 0; // D3D_OK
}

static int __stdcall VB7_GetVertexBufferDesc(void* self, void* lpDesc) {
    Guest* engine = Host::GetEngine();
    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    if (!engine || !lpDesc) return DDERR_INVALIDPARAMS;
    uint32_t caps = engine->Read32(selfAddr + 12);
    uint32_t fvf = engine->Read32(selfAddr + 16);
    uint32_t numVerts = engine->Read32(selfAddr + 20);
    uint8_t* desc = engine->GetPointer((uint32_t)(uintptr_t)lpDesc);
    if (!desc) return DDERR_INVALIDPARAMS;
    *(uint32_t*)(desc + 4) = caps;
    *(uint32_t*)(desc + 8) = fvf;
    *(uint32_t*)(desc + 12) = numVerts;
    return 0;
}

// Factory
void CreateIDirect3DVertexBuffer7(uint32_t objAddr, uint32_t size, uint32_t caps, uint32_t fvf, uint32_t numVertices) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    LOG_INFO << "[D3D] Creating IDirect3DVertexBuffer7 at 0x" << std::hex << objAddr 
              << " Size=" << std::dec << size << " FVF=" << std::hex << fvf << std::dec << std::endl;

    // Allocate vtable
    uint32_t vtable = Host::AllocateGuest(16 * 4); // ~10 methods
    
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3dvb7", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    // IUnknown
    reg(0, "QueryInterface", VB7_QueryInterface, 3);
    reg(1, "AddRef", VB7_AddRef, 1);
    reg(2, "Release", VB7_Release, 1);
    
    // IDirect3DVertexBuffer7
    reg(3, "Lock", VB7_Lock, 4);                        // 3+this
    reg(4, "Unlock", VB7_Unlock, 1);
    reg(5, "ProcessVertices", VB7_ProcessVertices, 8);  // 7+this
    reg(6, "GetVertexBufferDesc", VB7_GetVertexBufferDesc, 2);
    reg(7, "Optimize", VB7_Optimize, 3);                // 2+this
#ifndef FL_STATIC_LIFT
    InstallInlineVertexBufferStubs(engine, vtable);
#endif
    
    engine->Write32(objAddr, vtable); // Vtable pointer
    
    // Allocate buffer memory
    uint32_t bufferPtr = Host::AllocateGuest(size > 0 ? size : (numVertices * 32)); // Fallback size if 0? D3D7 usually explicitly gives size in desc.
    
    // Store metadata in the object itself (after vtable pointer)
    // +0: vtable
    // +4: buffer pointer
    // +8: size
    // +12: caps
    // +16: fvf
    // +20: numVertices
    engine->Write32(objAddr + 4, bufferPtr);
    engine->Write32(objAddr + 8, size);
    engine->Write32(objAddr + 12, caps);
    engine->Write32(objAddr + 16, fvf);
    engine->Write32(objAddr + 20, numVertices);
}

} // namespace DDraw
