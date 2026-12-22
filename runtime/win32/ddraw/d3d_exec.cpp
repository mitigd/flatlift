#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "host.h"
#include "diagnostics/log.h"
#include <cstring>
#include <map>
#include <mutex>
#include "ddraw_errors.h"

namespace DDraw {

// IDirect3DExecuteBuffer — 10-slot vtable.
// Guest layout: objAddr+0 = vtable, objAddr+4 = buffer data ptr, objAddr+8 = buffer size,
// objAddr+12 = D3DEXECUTEDATA (48 bytes; dsStatus at +36 is written by Execute).
// The execute buffer stores a guest-side data block that the game fills with D3D opcodes.

// Diagnostic: LEGO Island's d3drm crashed calling Lock through an execute buffer
// whose vtable pointer had been overwritten with instruction data (0x00010808).
// Remember every buffer's vtable and report the first call that sees one clobbered.
static std::mutex s_execGuardMutex;
static std::map<uint32_t, uint32_t> s_execVtables; // object -> vtable
void CheckExecuteBuffers(const char* where) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;
    static bool s_reported = false;
    std::lock_guard<std::mutex> lock(s_execGuardMutex);
    if (s_reported) return;
    for (const auto& [obj, vt] : s_execVtables) {
        const uint32_t now = engine->Read32(obj);
        if (now == vt) continue;
        s_reported = true;
        LOG_ERROR << "[D3DExecBuf] object 0x" << std::hex << obj << " vtable 0x" << vt << " overwritten with 0x"
                  << now << " (seen in " << where << "); data=0x" << engine->Read32(obj + 4) << " size=0x"
                  << engine->Read32(obj + 8) << std::dec << std::endl;
        // Which buffer's data region covers it?
        for (const auto& [o2, v2] : s_execVtables) {
            const uint32_t d = engine->Read32(o2 + 4), sz = engine->Read32(o2 + 8);
            if (obj + 4 > d - 0x10000 && obj < d + sz + 0x10000)
                LOG_ERROR << "[D3DExecBuf]   nearby buffer 0x" << std::hex << o2 << " data=0x" << d << "..0x" << (d + sz)
                          << std::dec << std::endl;
        }
        return;
    }
}

static int __stdcall ExecBuf_QueryInterface(void* self, void* riid, void** ppvObj) {
    if (ppvObj && Host::GetEngine())
        Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, (uint32_t)(uintptr_t)self);
    return 0;
}

static uint32_t __stdcall ExecBuf_AddRef(void* self) { return 2; }
static uint32_t __stdcall ExecBuf_Release(void* self) { return 1; }

// Initialize — per MSDN: always returns D3D_OK (already initialized at creation)
static int __stdcall ExecBuf_Initialize(void* self, void* device, void* desc) {
    return 0;
}

// Lock — returns the buffer data pointer to the game so it can fill it
static int __stdcall ExecBuf_Lock(void* self, void* desc) {
    CheckExecuteBuffers("Lock");
    Guest* engine = Host::GetEngine();
    if (!engine || !desc) return DDERR_INVALIDPARAMS;
    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    uint32_t dataPtr = engine->Read32(selfAddr + 4);
    uint32_t bufSize = engine->Read32(selfAddr + 8);

    // D3DEXECUTEBUFFERDESC layout:
    // +0  dwSize, +4 dwFlags, +8 dwCaps, +12 dwBufferSize, +16 lpData
    uint32_t dwSize = engine->Read32((uint32_t)(uintptr_t)desc);
    if (dwSize >= 20) {
        engine->Write32((uint32_t)(uintptr_t)desc + 12, bufSize);
        engine->Write32((uint32_t)(uintptr_t)desc + 16, dataPtr);
    }
    return 0;
}

// Unlock — no-op
static int __stdcall ExecBuf_Unlock(void* self) {
    CheckExecuteBuffers("Unlock");
    return 0;
}

// SetExecuteData — stores the execute data describing buffer contents
// D3DEXECUTEDATA: +0 dwSize, +4 dwVertexOffset, +8 dwVertexCount,
// +12 dwInstructionOffset, +16 dwInstructionLength, +20 dwHVertexOffset
static int __stdcall ExecBuf_SetExecuteData(void* self, void* data) {
    CheckExecuteBuffers("SetExecuteData");
    Guest* engine = Host::GetEngine();
    if (!engine || !data) return DDERR_INVALIDPARAMS;
    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    // Store execute data in the object at offset 12 (after vtable+dataptr+size)
    uint32_t dwSize = engine->Read32((uint32_t)(uintptr_t)data);
    // sizeof(D3DEXECUTEDATA) is 48 (trailing D3DSTATUS); only the first 6 DWORDs are kept.
    if (dwSize < 24) return DDERR_INVALIDPARAMS;
    for (uint32_t i = 0; i < 6; i++) {
        uint32_t val = engine->Read32((uint32_t)(uintptr_t)data + i * 4);
        engine->Write32(selfAddr + 12 + i * 4, val);
    }
    return 0;
}

// GetExecuteData — returns stored data
static int __stdcall ExecBuf_GetExecuteData(void* self, void* data) {
    CheckExecuteBuffers("GetExecuteData");
    Guest* engine = Host::GetEngine();
    if (!engine || !data) return DDERR_INVALIDPARAMS;
    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    uint32_t dwSize = engine->Read32((uint32_t)(uintptr_t)data);
    if (dwSize < 24) return DDERR_INVALIDPARAMS;
    // Keep the caller's dwSize; fill the 5 fields after it.
    for (uint32_t i = 1; i < 6; i++) {
        uint32_t val = engine->Read32(selfAddr + 12 + i * 4);
        engine->Write32((uint32_t)(uintptr_t)data + i * 4, val);
    }
    // dsStatus (dwFlags, dwStatus, drExtent) as last written by Execute.
    if (dwSize >= 48) {
        for (uint32_t i = 6; i < 12; i++)
            engine->Write32((uint32_t)(uintptr_t)data + i * 4, engine->Read32(selfAddr + 12 + i * 4));
    }
    return 0;
}

// Validate — per MSDN: returns DDERR_UNSUPPORTED
static int __stdcall ExecBuf_Validate(void* self, uint32_t* offset, void* cb, void* ctx, uint32_t reserved) {
    return DDERR_UNSUPPORTED;
}

// Optimize — per MSDN: returns DDERR_UNSUPPORTED
static int __stdcall ExecBuf_Optimize(void* self, uint32_t reserved) {
    return DDERR_UNSUPPORTED;
}

void CreateIDirect3DExecuteBuffer(uint32_t objAddr, uint32_t bufSize) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    uint32_t vtable = Host::AllocateGuest(10 * 4);
    auto reg = [&](int idx, const char* name, auto fn, uint32_t args) {
        uint32_t ga = engine->RegisterStub("d3d_exec_buf", name, fn, args);
        engine->Write32(vtable + (idx * 4), ga);
    };

    reg(0, "QueryInterface", ExecBuf_QueryInterface, 3);
    reg(1, "AddRef",         ExecBuf_AddRef,         1);
    reg(2, "Release",        ExecBuf_Release,        1);
    reg(3, "Initialize",     ExecBuf_Initialize,     3);
    reg(4, "Lock",           ExecBuf_Lock,           2);
    reg(5, "Unlock",         ExecBuf_Unlock,         1);
    reg(6, "SetExecuteData", ExecBuf_SetExecuteData, 2);
    reg(7, "GetExecuteData", ExecBuf_GetExecuteData, 2);
    reg(8, "Validate",       ExecBuf_Validate,       5);
    reg(9, "Optimize",       ExecBuf_Optimize,       2);

    engine->Write32(objAddr, vtable);
    {
        std::lock_guard<std::mutex> lock(s_execGuardMutex);
        s_execVtables[objAddr] = vtable;
    }

    // Allocate the requested size (default 64KB when the desc gave none)
    if (bufSize == 0) bufSize = 65536;
    uint32_t bufPtr = Host::AllocateGuest(bufSize);
    engine->Write32(objAddr + 4, bufPtr);
    engine->Write32(objAddr + 8, bufSize);
}

} // namespace DDraw
