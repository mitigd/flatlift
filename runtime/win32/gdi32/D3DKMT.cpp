// Description: D3DKMT display driver stubs (GDI32)
#include "gdi32.hpp"
#include "internal.hpp"
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>

namespace Gdi32 {

// ============================================================

int D3DKMTCloseAdapter(const void* pData) {
    LOG_INFO << "[GDI32] D3DKMTCloseAdapter" << std::endl;
    return 0;
}

static constexpr int kStatusInvalidParameter = (int)0xC000000D;

// D3DKMT_CREATEDCFROMMEMORY (32-bit): pMemory +0, Format +4, Width +8,
// Height +12, Pitch +16, hDeviceDc +20, pColorTable +24, hDc +28, hBitmap +32.
// Wraps the caller's memory in a top-down DIB section selected into a new
// memory DC. Rows are Pitch bytes apart; GetObject reports the DWORD stride.
int D3DKMTCreateDCFromMemory(void* pData) {
    LOG_INFO << "[GDI32] D3DKMTCreateDCFromMemory" << std::endl;
    if (!pData) return kStatusInvalidParameter;
    const uintptr_t d = (uintptr_t)pData;
    const uint32_t memory = guest::rd32(d + 0);
    const uint32_t format = guest::rd32(d + 4);
    const uint32_t width = guest::rd32(d + 8);
    const uint32_t height = guest::rd32(d + 12);
    const uint32_t pitch = guest::rd32(d + 16);
    const uint32_t deviceDc = guest::rd32(d + 20);
    const uint32_t colorTable = guest::rd32(d + 24);
    if (!memory) return kStatusInvalidParameter;

    struct FormatInfo { uint32_t format, bpp, compression, paletteSize, r, g, b; };
    static const FormatInfo kFormats[] = {
        { 20, 24, 0, 0,   0, 0, 0 },                  // D3DDDIFMT_R8G8B8
        { 21, 32, 0, 0,   0, 0, 0 },                  // D3DDDIFMT_A8R8G8B8
        { 22, 32, 0, 0,   0, 0, 0 },                  // D3DDDIFMT_X8R8G8B8
        { 23, 16, 3, 0,   0xF800, 0x07E0, 0x001F },   // D3DDDIFMT_R5G6B5
        { 24, 16, 3, 0,   0x7C00, 0x03E0, 0x001F },   // D3DDDIFMT_X1R5G5B5
        { 25, 16, 3, 0,   0x7C00, 0x03E0, 0x001F },   // D3DDDIFMT_A1R5G5B5
        { 26, 16, 3, 0,   0x0F00, 0x00F0, 0x000F },   // D3DDDIFMT_A4R4G4B4
        { 30, 16, 3, 0,   0x0F00, 0x00F0, 0x000F },   // D3DDDIFMT_X4R4G4B4
        { 41,  8, 0, 256, 0, 0, 0 },                  // D3DDDIFMT_P8
    };
    const FormatInfo* fmt = nullptr;
    for (const auto& f : kFormats) if (f.format == format) { fmt = &f; break; }
    if (!fmt) return kStatusInvalidParameter;

    const uint64_t stride = ((uint64_t)width * fmt->bpp + 31) / 32 * 4;
    if (!width || width > 0x7FFFFFFF / fmt->bpp || !pitch || pitch < stride || !height ||
        height > 0x7FFFFFFFu / pitch)
        return kStatusInvalidParameter;
    if (!deviceDc) return kStatusInvalidParameter;

    const uint32_t dc = (uint32_t)(uintptr_t)CreateCompatibleDC((void*)(uintptr_t)deviceDc);
    if (!dc) return kStatusInvalidParameter;
    const uint32_t handle = AllocBitmapHandle();
    if (!handle) { DeleteDC((void*)(uintptr_t)dc); return kStatusInvalidParameter; }

    GdiBitmap bmp;
    bmp.handle = handle;
    bmp.width = (int)width;
    bmp.height = (int)height;
    bmp.bpp = (int)fmt->bpp;
    bmp.topDown = true;
    bmp.guestBitsAddr = memory;
    bmp.guestPitch = pitch;
    bmp.fromD3DKMT = true;
    bmp.biCompression = fmt->compression;
    bmp.rMask = fmt->r; bmp.gMask = fmt->g; bmp.bMask = fmt->b;
    if (fmt->paletteSize) {
        bmp.colorTable.assign(fmt->paletteSize, 0);
        const uint8_t* pe = colorTable ? guest::ptr(colorTable) : nullptr;
        if (pe) {
            for (uint32_t i = 0; i < fmt->paletteSize; ++i) // PALETTEENTRY r,g,b,flags -> RGBQUAD
                bmp.colorTable[i] = (uint32_t)pe[i * 4 + 2] | ((uint32_t)pe[i * 4 + 1] << 8) |
                                    ((uint32_t)pe[i * 4 + 0] << 16);
        }
    }
    s_bitmaps[handle] = bmp;
    SelectObject((void*)(uintptr_t)dc, (void*)(uintptr_t)handle);

    guest::wr32(d + 28, dc);
    guest::wr32(d + 32, handle);
    return 0;
}

int D3DKMTCreateDevice(void* pData) {
    LOG_INFO << "[GDI32] D3DKMTCreateDevice" << std::endl;
    if (pData) {
        // struct _D3DKMT_CREATEDEVICE { union { D3DKMT_HANDLE hAdapter; void* pAdapter; }; ... D3DKMT_HANDLE hDevice; }
        // Set hDevice (usually at offset 8 or 12 depending on struct version, but 32-bit is offset 4 for pAdapter union, then flags...)
        // Actually, just returning success for now.
    }
    return 0; 
}

int D3DKMTCreateKeyedMutex2(void* pData) {
    LOG_INFO << "[GDI32] D3DKMTCreateKeyedMutex2" << std::endl;
    return 0;
}

int D3DKMTDestroyAllocation(const void* pData) {
    LOG_INFO << "[GDI32] D3DKMTDestroyAllocation" << std::endl;
    return 0;
}

// D3DKMT_DESTROYDCFROMMEMORY: hDc +0, hBitmap +4. Frees the DC and the DIB
// wrapper; the caller's memory is left alone.
int D3DKMTDestroyDCFromMemory(const void* pData) {
    LOG_INFO << "[GDI32] D3DKMTDestroyDCFromMemory" << std::endl;
    if (!pData) return kStatusInvalidParameter;
    const uint32_t dc = guest::rd32((uintptr_t)pData + 0);
    const uint32_t bitmap = guest::rd32((uintptr_t)pData + 4);
    auto bmpIt = s_bitmaps.find(bitmap);
    if (bmpIt == s_bitmaps.end() || !bmpIt->second.fromD3DKMT ||
        s_deviceContexts.find(dc) == s_deviceContexts.end())
        return kStatusInvalidParameter;
    DeleteDC((void*)(uintptr_t)dc);
    s_bitmaps.erase(bitmap);
    return 0;
}

int D3DKMTDestroyDevice(const void* pData) {
    LOG_INFO << "[GDI32] D3DKMTDestroyDevice" << std::endl;
    return 0;
}

int D3DKMTDestroyKeyedMutex(const void* pData) {
    LOG_INFO << "[GDI32] D3DKMTDestroyKeyedMutex" << std::endl;
    return 0;
}

int D3DKMTDestroySynchronizationObject(const void* pData) {
    LOG_INFO << "[GDI32] D3DKMTDestroySynchronizationObject" << std::endl;
    return 0;
}

int D3DKMTEscape(const void* pData) {
    LOG_INFO << "[GDI32] D3DKMTEscape" << std::endl;
    return 0;
}

int D3DKMTOpenAdapterFromLuid(void* pData) {
    LOG_INFO << "[GDI32] D3DKMTOpenAdapterFromLuid" << std::endl;
    if (pData) {
        // AdapterLuid (8 bytes), then hAdapter (4 bytes)
        guest::wr32((uintptr_t)pData + 8, 0x4001); // hAdapter
    }
    return 0; 
}

int D3DKMTOpenResource2(void* pData) {
    LOG_INFO << "[GDI32] D3DKMTOpenResource2" << std::endl;
    return 0;
}

int D3DKMTOpenResourceFromNtHandle(void* pData) {
    LOG_INFO << "[GDI32] D3DKMTOpenResourceFromNtHandle" << std::endl;
    return 0;
}

int D3DKMTOpenSyncObjectFromNtHandle(void* pData) {
    LOG_INFO << "[GDI32] D3DKMTOpenSyncObjectFromNtHandle" << std::endl;
    return 0;
}

int D3DKMTOpenSynchronizationObject(void* pData) {
    LOG_INFO << "[GDI32] D3DKMTOpenSynchronizationObject" << std::endl;
    return 0;
}

int D3DKMTQueryResourceInfo(void* pData) {
    LOG_INFO << "[GDI32] D3DKMTQueryResourceInfo" << std::endl;
    return 0;
}

int D3DKMTReleaseProcessVidPnSourceOwners(void* pData) { return -1073741823; }

int D3DKMTWaitForVerticalBlankEvent(void* pData) { return -1073741823; }

int D3DKMTQueryAdapterInfo(void* pData) { return -1073741823; }

int D3DKMTOpenAdapterFromHdc(void* pData) { return -1073741823; }

int D3DKMTSetGammaRamp(void* pData) { return -1073741823; }

} // namespace Gdi32
