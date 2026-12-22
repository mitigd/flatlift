#include "ddraw_interfaces.h"
#include "d3d_internal.h"
#include "ddraw_internal.h"
#include "host.h"
#include "diagnostics/log.h"
#include <cstring>
#include <vector>

namespace DDraw {

// --- v7 D3D Stubs ---

static int __stdcall D3D7_QueryInterface(void* self, void* riid, void** ppvObj) {
    LOG_INFO << "[D3D7] QueryInterface" << std::endl;
    return Host::MyDD_QueryInterface(self, riid, ppvObj);
}

static uint32_t __stdcall D3D7_AddRef(void* self) {
    LOG_INFO << "[D3D7] AddRef" << std::endl;
    return Host::MyDD_AddRef(self);
}

static uint32_t __stdcall D3D7_Release(void* self) {
    LOG_INFO << "[D3D7] Release" << std::endl;
    return Host::MyDD_Release(self);
}

static int __stdcall D3D7_EnumDevices(void* self, void* lpEnumDevicesCallback, void* lpContext) {
    LOG_INFO << "[D3D7] EnumDevices" << std::endl;
    return D3DInternal::EnumDevices((uint32_t)(uintptr_t)lpEnumDevicesCallback, (uint32_t)(uintptr_t)lpContext);
}

static int __stdcall D3D7_CreateDevice(void* self, void* refiid, void* lpDDS, void** lplpD3DDevice) {
    LOG_INFO << "[D3D7] CreateDevice" << std::endl;
    uint32_t guestDeviceAddr = 0;
    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    int res = D3DInternal::CreateDevice((uint32_t)(uintptr_t)refiid, (uint32_t)(uintptr_t)lpDDS, guestDeviceAddr, selfAddr);
    
    Guest* engine = Host::GetEngine();
    
    if (res == 0) {
        CreateIDirect3DDeviceV7(guestDeviceAddr);
        RegisterDeviceIdentity(guestDeviceAddr, 7, 0);
        
        if (engine) {
            // Write device address to the game's output parameter if provided.
            if (lplpD3DDevice) {
                engine->Write32((uint32_t)(uintptr_t)lplpD3DDevice, guestDeviceAddr);
            }
            
            const auto& gs = Host::GetInstance()->GetGameSettings();
            if (gs.writeD3D7DeviceToGlobal && gs.writeD3D7DeviceToGlobalAddr) {
                uint32_t addr = gs.writeD3D7DeviceToGlobalAddr;
                uint8_t* ptr = engine->GetPointer(addr);
                if (ptr) {
                    uint32_t oldVal = *(uint32_t*)ptr;
                    *(uint32_t*)ptr = guestDeviceAddr;
                    LOG_INFO << "[D3D7] CreateDevice: wrote device 0x" << std::hex << guestDeviceAddr
                             << " to [0x" << addr << "] (was 0x" << oldVal << ")" << std::dec << std::endl;
                } else {
                    LOG_ERROR << "[D3D7] CreateDevice: GetPointer(0x" << std::hex << addr << ") FAILED!" << std::dec << std::endl;
                }
            }
        }
    }
    return res;
}

static int __stdcall D3D7_EnumZBufferFormats(void* self, void* riidDevice, void* lpCallback, void* lpContext) {
    LOG_DEBUG << "[D3D7] EnumZBufferFormats" << std::endl;
    if (!lpCallback || !Host::GetEngine()) return 0;

    Guest* engine = Host::GetEngine();
    uint32_t callbackAddr = (uint32_t)(uintptr_t)lpCallback;
    uint32_t contextAddr = (uint32_t)(uintptr_t)lpContext;

    // Allocate guest memory for the DDPIXELFORMAT struct (32 bytes)
    uint32_t pfAddr = Host::AllocateGuest(32);

    // Write z-buffer pixel format to guest memory
    // DDPIXELFORMAT layout (32 bytes):
    //   +0  dwSize
    //   +4  dwFlags
    //   +8  dwFourCC
    //   +12 dwZBufferBitDepth (union w/ dwRGBBitCount)
    //   +16 dwStencilBitDepth (union w/ dwRBitMask)
    //   +20 dwZBitMask        (union w/ dwGBitMask)
    //   +24 (dwBBitMask / unused for z)
    //   +28 dwRGBZBitMask     (union w/ dwRGBAlphaBitMask)
    auto writePF = [&](uint32_t flags, uint32_t depth, uint32_t zMask) {
        engine->Write32(pfAddr + 0, 32);         // dwSize
        engine->Write32(pfAddr + 4, flags);       // dwFlags
        engine->Write32(pfAddr + 8, 0);            // dwFourCC
        engine->Write32(pfAddr + 12, depth);      // dwZBufferBitDepth
        engine->Write32(pfAddr + 16, 0);           // dwStencilBitDepth (no stencil)
        engine->Write32(pfAddr + 20, zMask);       // dwZBitMask
        engine->Write32(pfAddr + 24, 0);
        engine->Write32(pfAddr + 28, 0);           // dwRGBZBitMask
    };

    // DDPF_ZBUFFER only: real drivers/Wine report 0x400, and titles such as
    // Project IGI compare dwFlags == 0x400 exactly (DDPF_ZPIXELS rejects all).
    constexpr uint32_t DDPF_ZBUFFER = 0x00000400;
    uint32_t zFlags = DDPF_ZBUFFER;

    // Report common z-buffer formats: D16, D32, D24X8
    struct ZFmt { uint32_t depth; uint32_t zMask; };
    ZFmt fmts[] = {
        {16, 0x0000FFFF},
        {24, 0x00FFFFFF},
        {32, 0xFFFFFFFF},
    };

    for (const auto& f : fmts) {
        writePF(zFlags, f.depth, f.zMask);
        LOG_DEBUG << "[D3D7] EnumZBufferFormats calling callback 0x" << std::hex << callbackAddr << std::dec
                  << " zDepth=" << f.depth << std::endl;
        std::vector<uint32_t> args = { pfAddr, contextAddr };
        uint32_t ret = engine->InvokeGuest(callbackAddr, args);
        LOG_DEBUG << "[D3D7] EnumZBufferFormats callback returned 0x" << std::hex << ret << std::dec << std::endl;
        if (ret == 0) break; // DDENUMRET_CANCEL
    }

    return 0; // S_OK
}

static int __stdcall D3D7_EvictManagedTextures(void* self) {
    LOG_DEBUG << "[D3D7] EvictManagedTextures" << std::endl;
    return 0; // S_OK - no-op
}

static int __stdcall D3D7_CreateVertexBuffer(void* self, void* lpD3DVertBufDesc, void** lplpD3DVertBuf, uint32_t dwFlags) {
    LOG_INFO << "[D3D7] CreateVertexBuffer" << std::endl;
    // D3D7 CreateVertexBuffer signature: (LPD3DVERTEXBUFFERDESC, LPDIRECT3DVERTEXBUFFER7*, DWORD)
    // self is 'this' pointer
    
    // Note: Parameter order in stdcall on stack: dwFlags, lplpD3DVertBuf, lpD3DVertBufDesc, self
    // But our callback receives them as arguments.
    // Wait, D3D7::CreateVertexBuffer is:
    // HRESULT CreateVertexBuffer( LPD3DVERTEXBUFFERDESC lpD3DVertBufDesc, LPDIRECT3DVERTEXBUFFER7 *lplpD3DVertBuf, DWORD dwFlags );
    // That is 3 arguments + this = 4 total arguments pushed to stack.
    
    uint32_t guestVBAddr = 0;
    int res = D3DInternal::CreateVertexBuffer((uint32_t)(uintptr_t)lpD3DVertBufDesc, guestVBAddr);
    if (res == 0) RegisterVertexBuffer(guestVBAddr, 7, (uint32_t)(uintptr_t)self);
    if (res == 0 && lplpD3DVertBuf) {
        Guest* engine = Host::GetEngine();
        if (engine) engine->Write32((uint32_t)(uintptr_t)lplpD3DVertBuf, guestVBAddr);
    }
    return res;
}

// Factory
void CreateIDirect3DV7(uint32_t objAddr) {
    Guest* engine = Host::GetEngine();
    if (!engine) return;

    uint32_t vtable = Host::AllocateGuest(12 * 4); // IDirect3D7 has ~10-12 methods
    
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("d3d_v7", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(0, "QueryInterface", D3D7_QueryInterface, 3);
    reg(1, "AddRef", D3D7_AddRef, 1);
    reg(2, "Release", D3D7_Release, 1);
    reg(3, "EnumDevices", D3D7_EnumDevices, 3);
    reg(4, "CreateDevice", D3D7_CreateDevice, 4);
    reg(5, "CreateVertexBuffer", D3D7_CreateVertexBuffer, 4);     
    reg(6, "EnumZBufferFormats", D3D7_EnumZBufferFormats, 4);
    reg(7, "EvictManagedTextures", D3D7_EvictManagedTextures, 1);
    
    engine->Write32(objAddr, vtable);
    
    LOG_INFO << "[D3D] Created IDirect3D7 vtable at 0x" << std::hex << vtable << std::dec << std::endl;
}

// CreateIDirect3DDeviceV7 implementation moved to IDirect3DDevice_v7.cpp

} // namespace DDraw
