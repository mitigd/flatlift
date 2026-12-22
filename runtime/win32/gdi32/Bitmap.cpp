// Description: Bitmap creation, selection, deletion, and object query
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

// Largest host-side pixel buffer a DDB may allocate (8192x8192 at 32bpp).
static constexpr uint64_t kMaxHostBitmapBytes = 256ull << 20;

void* CreateCompatibleBitmap(void* hdc, int cx, int cy) {
    LOG_INFO << "[GDI32] CreateCompatibleBitmap(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ", cx=" << cx << ", cy=" << cy << ")" << std::endl;
    if (cx == 0 || cy == 0) {
        // Windows returns the default 1x1 stock bitmap for zero-dimension requests.
        return (void*)(uintptr_t)0x2FFF;
    }
    if (cx < 0 || cy < 0) return nullptr;
    // A bitmap compatible with a memory DC matches the bitmap selected in it:
    // monochrome while the DC still holds its stock 1x1 bitmap.
    {
        auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
        if (dcIt != s_deviceContexts.end() && dcIt->second.isMemDC && !dcIt->second.ddrawSurfaceAddr) {
            const uint32_t sel = dcIt->second.selectedBitmap;
            auto selIt = sel ? s_bitmaps.find(sel) : s_bitmaps.end();
            if (!sel || (selIt != s_bitmaps.end() && selIt->second.monochrome))
                return CreateBitmap(cx, cy, 1, 1, nullptr);
        }
    }
    if ((uint64_t)cx * (uint64_t)cy * 4 > kMaxHostBitmapBytes) { guest::set_last_error(8); return nullptr; } // ERROR_NOT_ENOUGH_MEMORY

    uint32_t handle = AllocBitmapHandle();
    if (!handle) { guest::set_last_error(8); return nullptr; }
    
    GdiBitmap bmp;
    bmp.handle = handle;
    bmp.width = cx;
    bmp.height = cy;

    // Keep host-side compatible bitmaps in internal 32bpp BGRA storage.
    bmp.bpp = 32;
    bmp.topDown = true; // host-side buffer is always stored top-down
    bmp.pixels.resize((size_t)cx * (size_t)cy * 4, 0);
    s_bitmaps[handle] = bmp;
    return (void*)(uintptr_t)handle;
}

using User32::FlDecodeRleBitmapIndices;

void* CreateDIBitmap(void* hdc, const void* pbmih, uint32_t flInit, const void* pjBits, const void* pbmi, uint32_t iUsage) {
    LOG_INFO << "[GDI32] CreateDIBitmap(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", flInit=0x" << flInit << std::dec << ")" << std::endl;
    if (!pbmih || iUsage > 2) return nullptr;

    const uint8_t* bmiBytes = (const uint8_t*)guest::ptr((uintptr_t)pbmih);
    if (!bmiBytes) return nullptr;
    
    int32_t width = *(int32_t*)(bmiBytes + 4);
    int32_t height = *(int32_t*)(bmiBytes + 8);
    uint16_t bpp = *(uint16_t*)(bmiBytes + 14);
    uint32_t headerSize = *(const uint32_t*)bmiBytes;
    uint32_t compression = headerSize >= 40 ? *(const uint32_t*)(bmiBytes + 16) : 0;
    uint32_t sizeImage = headerSize >= 40 ? *(const uint32_t*)(bmiBytes + 20) : 0;
    if (compression == 4 || compression == 5) return nullptr; // BI_JPEG / BI_PNG
    
    bool topDown = (height < 0);
    if (topDown) height = -height;
    if (width < 0) return nullptr;
    if (width == 0 || height == 0) return (void*)(uintptr_t)0x2FFF;

    uint32_t handle = AllocBitmapHandle();

    bool monoDdb = (hdc == nullptr);
    if (!monoDdb) {
        auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
        if (dcIt != s_deviceContexts.end() && dcIt->second.isMemDC && !dcIt->second.ddrawSurfaceAddr) {
            const uint32_t sel = dcIt->second.selectedBitmap;
            auto selIt = sel ? s_bitmaps.find(sel) : s_bitmaps.end();
            if (!sel || sel == 0x2FFF || (selIt != s_bitmaps.end() && selIt->second.monochrome))
                monoDdb = true;
        }
    }

    GdiBitmap bmp;
    bmp.handle = handle;
    bmp.width = width;
    bmp.height = height;
    const bool palettizedDdb = !monoDdb && (User32::display_mode().bpp == 8);
    bmp.monochrome = monoDdb;
    bmp.bpp = palettizedDdb ? 8 : 32;
    bmp.topDown = true; // host-side buffer is always stored top-down
    bmp.pixels.resize((size_t)width * height * (palettizedDdb ? 1 : 4), 0);

    if (flInit == 4 && pjBits) { // CBM_INIT = 4
        const uint8_t* srcBits = (const uint8_t*)guest::ptr((uintptr_t)pjBits);
        const uint8_t* bmiBytes2 = pbmi ? (const uint8_t*)guest::ptr((uintptr_t)pbmi) : nullptr;
        uint16_t srcBpp = bpp;
        uint32_t srcCompression = compression;
        uint32_t srcSizeImage = sizeImage;
        bool srcTopDown = topDown;
        if (bmiBytes2) {
            uint32_t hdr2 = *(const uint32_t*)bmiBytes2;
            if (hdr2 == 12) {
                srcBpp = *(const uint16_t*)(bmiBytes2 + 10);
                srcCompression = 0;
                srcSizeImage = 0;
                srcTopDown = false;
            } else if (hdr2 >= 40) {
                int32_t h2 = *(const int32_t*)(bmiBytes2 + 8);
                srcTopDown = (h2 < 0);
                srcBpp = *(const uint16_t*)(bmiBytes2 + 14);
                srcCompression = *(const uint32_t*)(bmiBytes2 + 16);
                srcSizeImage = *(const uint32_t*)(bmiBytes2 + 20);
            }
        }
        bpp = srcBpp;
        compression = srcCompression;
        sizeImage = srcSizeImage;
        topDown = srcTopDown;

        LOG_INFO << "[GDI32] CreateDIBitmap source width=" << width
                 << " height=" << height
                 << " srcBpp=" << bpp
                 << " topDown=" << topDown
                 << " iUsage=" << iUsage << std::endl;

        if (srcBits) {
             const uint32_t* colorTable = nullptr;
             if (bpp <= 8 && bmiBytes2) {
                 uint32_t bmiSize = *(const uint32_t*)bmiBytes2;
                 colorTable = (const uint32_t*)(bmiBytes2 + bmiSize);
                 
                 // Store color table in GdiBitmap for later use
                 int numColors = 1 << bpp;
                 if (iUsage == 1) {
                     // DIB_PAL_COLORS: WORD indices into the DC's selected palette
                     // (Director 4's 8-bit stage frames). Resolve to RGBQUAD values.
                     const uint16_t* indices = (const uint16_t*)colorTable;
                     auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
                     const uint32_t pal = dcIt != s_deviceContexts.end() ? dcIt->second.selectedPalette : 0;
                     bmp.colorTable.resize(numColors);
                     for (int i = 0; i < numColors; ++i) {
                         uint8_t r = 0, g = 0, b = 0;
                         if (!ResolvePaletteIndexToRgb((uint8_t)indices[i], pal, r, g, b))
                             r = g = b = (uint8_t)indices[i];
                         bmp.colorTable[i] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
                     }
                 } else {
                     bmp.colorTable.assign(colorTable, colorTable + numColors);
                 }
                 colorTable = bmp.colorTable.data();
                 if (numColors > 0) {
                     const uint32_t c0 = bmp.colorTable[0];
                     const uint32_t c1 = (numColors > 1) ? bmp.colorTable[1] : c0;
                     LOG_INFO << "[GDI32] CreateDIBitmap palette[0]=0x" << std::hex << c0
                              << " palette[1]=0x" << c1 << std::dec << std::endl;
                 }
             }

             uint32_t pal = 0;
             uint8_t indexMap[256] = {};
             if (palettizedDdb) {
                 auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
                 if (dcIt != s_deviceContexts.end()) pal = dcIt->second.selectedPalette;
                 if (pal == 0xF00F) pal = 0; // ResolveToNearestIndex falls back to last realized palette on 0
                 if (colorTable) {
                     const size_t nColors = std::min<size_t>(256, bmp.colorTable.size());
                     for (size_t i = 0; i < nColors; ++i) {
                         const uint32_t c = bmp.colorTable[i];
                         const uint32_t cr = ((c >> 16) & 0xFF) | (c & 0xFF00) | ((c & 0xFF) << 16);
                         indexMap[i] = ResolveToNearestIndex(cr, pal);
                     }
                 }
             }

             // BI_RLE8/BI_RLE4: InstallShield reads its billboard .bmp files and hands
             // the packed DIB straight to CreateDIBitmap.
             std::vector<uint8_t> rleIndices;
             bool rle = (compression == 1 && bpp == 8) || (compression == 2 && bpp == 4);
             if (rle) {
                 size_t rleSize = sizeImage ? sizeImage : (size_t)width * height * 2;
                 if (!FlDecodeRleBitmapIndices(srcBits, rleSize, width, height, compression, rleIndices)) {
                     LOG_INFO << "[GDI32] CreateDIBitmap RLE decode incomplete (compression=" << compression << ")" << std::endl;
                 }
                 rleIndices.resize((size_t)width * height, 0);
                 for (int y = 0; y < height; y++) {
                     if (palettizedDdb) {
                         uint8_t* dstRow = bmp.pixels.data() + (size_t)y * width;
                         for (int x = 0; x < width; x++) {
                             uint8_t idx = rleIndices[(size_t)y * width + x];
                             dstRow[x] = (colorTable && idx < bmp.colorTable.size()) ? indexMap[idx] : idx;
                         }
                     } else {
                         uint8_t* dstRow = bmp.pixels.data() + (size_t)y * width * 4;
                         for (int x = 0; x < width; x++) {
                             uint8_t idx = rleIndices[(size_t)y * width + x];
                             uint32_t color = (colorTable && idx < bmp.colorTable.size()) ? colorTable[idx] : (uint32_t)idx * 0x010101u;
                             dstRow[x*4+0] = color & 0xFF;
                             dstRow[x*4+1] = (color >> 8) & 0xFF;
                             dstRow[x*4+2] = (color >> 16) & 0xFF;
                             dstRow[x*4+3] = 255;
                         }
                     }
                 }
             }

             int srcPitch = ((width * bpp + 31) / 32) * 4;
             for (int y = 0; y < height && !rle; y++) {
                 int srcY = topDown ? y : (height - 1 - y);
                 const uint8_t* srcRow = srcBits + srcY * srcPitch;
                 if (palettizedDdb) {
                     uint8_t* dstRow = bmp.pixels.data() + (size_t)y * width;
                     for (int x = 0; x < width; x++) {
                         if (bpp == 24) {
                             uint8_t b = srcRow[x*3+0], g = srcRow[x*3+1], r = srcRow[x*3+2];
                             dstRow[x] = ResolveToNearestIndex(r | (g << 8) | (b << 16), pal);
                         } else if (bpp == 32) {
                             uint8_t b = srcRow[x*4+0], g = srcRow[x*4+1], r = srcRow[x*4+2];
                             dstRow[x] = ResolveToNearestIndex(r | (g << 8) | (b << 16), pal);
                         } else if (bpp == 8 || bpp == 4 || bpp == 1) {
                             uint8_t idx;
                             if (bpp == 8)      idx = srcRow[x];
                             else if (bpp == 4) idx = (x & 1) ? (srcRow[x >> 1] & 0x0F) : (srcRow[x >> 1] >> 4);
                             else               idx = (srcRow[x >> 3] >> (7 - (x & 7))) & 1;
                             dstRow[x] = (colorTable && idx < bmp.colorTable.size()) ? indexMap[idx] : idx;
                         }
                     }
                 } else {
                     uint8_t* dstRow = bmp.pixels.data() + (size_t)y * width * 4;
                     for (int x=0; x<width; x++) {
                         uint8_t r=0, g=0, b=0, a=255;
                         if (bpp == 24) {
                             b = srcRow[x*3+0]; g = srcRow[x*3+1]; r = srcRow[x*3+2];
                         } else if (bpp == 32) {
                             b = srcRow[x*4+0]; g = srcRow[x*4+1]; r = srcRow[x*4+2];
                         } else if (bpp == 8 || bpp == 4 || bpp == 1) {
                             uint8_t idx;
                             if (bpp == 8)      idx = srcRow[x];
                             else if (bpp == 4) idx = (x & 1) ? (srcRow[x >> 1] & 0x0F) : (srcRow[x >> 1] >> 4);
                             else               idx = (srcRow[x >> 3] >> (7 - (x & 7))) & 1;
                             if (colorTable && idx < bmp.colorTable.size()) {
                                 uint32_t color = colorTable[idx];
                                 b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
                             } else {
                                 r = g = b = idx; // Grayscale fallback
                             }
                         }
                         if (monoDdb) {
                             uint8_t v = ((int)r + (int)g + (int)b >= 384) ? 255 : 0;
                             r = g = b = v;
                         }
                         dstRow[x*4+0] = b; dstRow[x*4+1] = g; dstRow[x*4+2] = r; dstRow[x*4+3] = a;
                     }
                 }
             }
             if (palettizedDdb) {
                 // 8bpp DDB pixels hold DC palette indices, not DIB colorTable indices.
                 bmp.colorTable.clear();
             }

             if (!palettizedDdb && !bmp.pixels.empty()) {
                 const uint8_t* p0 = bmp.pixels.data();
                 const uint8_t* pmid = bmp.pixels.data() + ((((size_t)height / 2) * (size_t)width) + ((size_t)width / 2)) * 4;
                 LOG_INFO << "[GDI32] CreateDIBitmap samples tl(B,G,R)=("
                          << (int)p0[0] << "," << (int)p0[1] << "," << (int)p0[2]
                          << ") center(B,G,R)=("
                          << (int)pmid[0] << "," << (int)pmid[1] << "," << (int)pmid[2]
                          << ")" << std::endl;
             }
             if (bpp == 8 && !rle) {
                 // Two samples can't tell a black frame from a missing one.
                 size_t nonZero = 0, distinct = 0, counts[256] = {};
                 const int pitch8 = ((width * 8 + 31) / 32) * 4;
                 for (int y = 0; y < height; y++)
                     for (int x = 0; x < width; x++) ++counts[srcBits[(size_t)y * pitch8 + x]];
                 for (int i = 0; i < 256; i++) {
                     if (counts[i]) ++distinct;
                     if (i) nonZero += counts[i];
                 }
                 LOG_INFO << "[GDI32] CreateDIBitmap 8bpp source: nonzero=" << nonZero << "/"
                          << (size_t)width * height << " distinct=" << distinct
                          << " bits=0x" << std::hex << (uint32_t)(uintptr_t)pjBits << std::dec << std::endl;
             }
        }
    }
    
    s_bitmaps[handle] = bmp;
    return (void*)(uintptr_t)handle;
}

// Device-dependent bitmap bits (CreateBitmap/SetBitmapBits/GetBitmapBits)
// pad each row to a WORD; colour bitmaps are stored here with packed rows
// (width * bytes per pixel, the pitch every blitter assumes). They only differ
// for odd byte widths: QuickTime's 151-wide 8bpp movie frames sheared one
// byte per row when copied flat.
static size_t DdbRowBytes(int width, int bpp) { return ((size_t)width * bpp + 15) / 16 * 2; }

// Guest DDB bits -> packed rows. Returns guest bytes consumed.
static size_t UnpackDdbRows(std::vector<uint8_t>& pixels, int width, int height, int bpp,
                            const uint8_t* src, size_t srcBytes) {
    const size_t packed = (size_t)width * bpp / 8, padded = DdbRowBytes(width, bpp);
    if (packed == padded || packed == 0) {
        const size_t n = std::min(srcBytes, pixels.size());
        std::memcpy(pixels.data(), src, n);
        return n;
    }
    size_t used = 0;
    for (int y = 0; y < height && used < srcBytes; ++y) {
        const size_t n = std::min(packed, srcBytes - used);
        std::memcpy(pixels.data() + (size_t)y * packed, src + used, n);
        used += std::min(padded, srcBytes - used);
    }
    return used;
}

// Packed rows -> guest DDB bits (pad bytes zeroed). Returns bytes written.
static size_t PackDdbRows(const std::vector<uint8_t>& pixels, int width, int height, int bpp,
                          uint8_t* dst, size_t dstBytes) {
    const size_t packed = (size_t)width * bpp / 8, padded = DdbRowBytes(width, bpp);
    if (packed == padded || packed == 0) {
        const size_t n = std::min(dstBytes, pixels.size());
        std::memcpy(dst, pixels.data(), n);
        return n;
    }
    size_t used = 0;
    for (int y = 0; y < height && used < dstBytes; ++y) {
        const size_t room = std::min(padded, dstBytes - used);
        const size_t n = std::min(packed, room);
        std::memcpy(dst + used, pixels.data() + (size_t)y * packed, n);
        if (room > n) std::memset(dst + used + n, 0, room - n);
        used += room;
    }
    return used;
}

void* CreateBitmap(int nWidth, int nHeight, uint32_t nPlanes, uint32_t nBitCount, const void* lpBits) {
    LOG_INFO << "[GDI32] CreateBitmap(width=" << nWidth << ", height=" << nHeight << ", bpp=" << nBitCount << ")" << std::endl;
    // Windows limits DDB dimensions to 0x7ffffff, returns the stock 1x1
    // monochrome bitmap for a zero dimension, and takes |width|, |height|.
    if (nWidth > 0x7ffffff || nHeight > 0x7ffffff) { guest::set_last_error(87); return nullptr; } // ERROR_INVALID_PARAMETER
    if (nWidth == 0 || nHeight == 0) return (void*)(uintptr_t)0x2FFF;
    if (nWidth < 0) nWidth = -nWidth;
    if (nHeight < 0) nHeight = -nHeight;
    if (nWidth > 0x7ffffff || nHeight > 0x7ffffff) { guest::set_last_error(87); return nullptr; }
    // Only 1, 4, 8, 16, 24 and 32 bpp DDBs exist; others round up.
    if (nBitCount == 1) nBitCount = 1;
    else if (nBitCount <= 4) nBitCount = 4;
    else if (nBitCount <= 8) nBitCount = 8;
    else if (nBitCount <= 16) nBitCount = 16;
    else if (nBitCount <= 24) nBitCount = 24;
    else if (nBitCount <= 32) nBitCount = 32;
    else { guest::set_last_error(87); return nullptr; }
    // Guest stride * height must fit a LONG; host storage (BGRA for mono)
    // past the cap fails like XP's ERROR_NOT_ENOUGH_MEMORY instead of
    // stalling on a multi-GB allocation.
    const bool mono = (nBitCount == 1 && nPlanes == 1);
    const uint64_t ddbBytes = (uint64_t)DdbRowBytes(nWidth, (int)nBitCount) * (uint64_t)nHeight;
    const uint64_t hostBytes = mono ? (uint64_t)nWidth * nHeight * 4
                                    : (uint64_t)nWidth * nHeight * nBitCount / 8;
    if (ddbBytes > 0x7fffffffull) { guest::set_last_error(87); return nullptr; }
    if (hostBytes > kMaxHostBitmapBytes) { guest::set_last_error(8); return nullptr; } // ERROR_NOT_ENOUGH_MEMORY
    uint32_t handle = AllocBitmapHandle();
    if (!handle) { guest::set_last_error(8); return nullptr; }
    
    GdiBitmap bmp;
    bmp.handle = handle;
    bmp.width = nWidth;
    bmp.height = nHeight;
    bmp.bpp = nBitCount;
    bmp.topDown = true; // host-side buffer is always stored top-down
    if (mono) {
        // Monochrome bits are top-down with 16-bit aligned rows.  Expand to the
        // host's BGRA layout (1 -> white, 0 -> black) so blits read the right
        // pitch; sprite masks (width 72, 40, ...) are not multiples of 16.
        const uint8_t* src = lpBits ? guest::ptr((uintptr_t)lpBits) : nullptr;
        const size_t srcPitch = (size_t)((nWidth + 15) / 16) * 2;
        bmp.bpp = 32;
        bmp.monochrome = true;
        bmp.pixels.resize((size_t)nWidth * nHeight * 4);
        for (int y = 0; y < nHeight; y++) {
            const uint8_t* row = src ? src + y * srcPitch : nullptr;
            uint8_t* dst = bmp.pixels.data() + (size_t)y * nWidth * 4;
            for (int x = 0; x < nWidth; x++) {
                uint8_t v = row && ((row[x >> 3] >> (7 - (x & 7))) & 1) ? 255 : 0;
                dst[x*4+0] = dst[x*4+1] = dst[x*4+2] = v; dst[x*4+3] = 255;
            }
        }
        s_bitmaps[handle] = bmp;
        return (void*)(uintptr_t)handle;
    }
    bmp.ddbDepth = (int)nBitCount;
    bmp.pixels.resize((size_t)hostBytes, 0);
    if (lpBits) {
        const uint8_t* src = guest::ptr((uintptr_t)lpBits);
        if (src)
            UnpackDdbRows(bmp.pixels, nWidth, nHeight, (int)nBitCount, src,
                          DdbRowBytes(nWidth, (int)nBitCount) * (size_t)nHeight);
    }
    s_bitmaps[handle] = bmp;
    return (void*)(uintptr_t)handle;
}

void* CreateBitmapIndirect(const void* lpbm) {
    LOG_INFO << "[GDI32] CreateBitmapIndirect(lpbm=0x" << std::hex << (uint32_t)(uintptr_t)lpbm << std::dec << ")" << std::endl;
    if (!lpbm) return nullptr;
    
    uintptr_t bmPtr = (uintptr_t)lpbm;
    
    // Read BITMAP structure from guest memory
    // LONG   bmType;       // 0
    // LONG   bmWidth;      // 4
    // LONG   bmHeight;     // 8
    // LONG   bmWidthBytes; // 12
    // WORD   bmPlanes;     // 16
    // WORD   bmBitsPixel;  // 18
    // LPVOID bmBits;       // 20
    
    if (guest::rd32(bmPtr + 0) != 0) { guest::set_last_error(87); return nullptr; } // bmType must be 0
    int32_t width = (int32_t)guest::rd32(bmPtr + 4);
    int32_t height = (int32_t)guest::rd32(bmPtr + 8);
    // widthBytes at +12
    uint16_t planes = 1; 
    uint16_t bpp = 8;

    uint8_t* ptrPlanes = guest::ptr(bmPtr + 16);
    if (ptrPlanes) planes = *(uint16_t*)ptrPlanes;

    uint8_t* ptrBpp = guest::ptr(bmPtr + 18);
    if (ptrBpp) bpp = *(uint16_t*)ptrBpp;

    uint32_t bitsPtr = guest::rd32(bmPtr + 20);
    
    // Reuse CreateBitmap logic
    return CreateBitmap(width, height, planes, bpp, (void*)(uintptr_t)bitsPtr);
}

void* SelectObject(void* hdc, void* hgdiobj) {
    LOG_INFO << "[GDI32] SelectObject(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", hgdiobj=0x" << (uint32_t)(uintptr_t)hgdiobj << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    uint32_t objHandle = (uint32_t)(uintptr_t)hgdiobj;
    
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) { guest::set_last_error(6); return (void*)0; } // ERROR_INVALID_HANDLE

    // Support restoring the default stock bitmap
    if (objHandle == 0x2FFF) {
        uint32_t oldBmp = it->second.selectedBitmap;
        it->second.selectedBitmap = 0;
        LOG_INFO << "[GDI32] SelectObject restore default stock bitmap dc=0x" << std::hex << dcHandle
                 << " old=0x" << oldBmp << std::dec << std::endl;
        return (void*)(uintptr_t)(oldBmp ? oldBmp : 0x2FFF);
    }
    
    // Handle Stock Objects (0xF000+)
    if (objHandle >= 0xF000) {
        uint32_t index = objHandle - 0xF000;
        if (index <= 5) { // Brushes
             uint32_t old = it->second.selectedBrush;
             it->second.selectedBrush = objHandle;
             return (void*)(uintptr_t)old;
        } else if (index <= 8) { // Pens
             uint32_t old = it->second.selectedPen;
             it->second.selectedPen = objHandle;
             return (void*)(uintptr_t)old;
        } else if (index >= 10 && index <= 17) { // Fonts and Palette
             if (index == 15) { // DEFAULT_PALETTE (15)
                 uint32_t old = it->second.selectedPalette;
                 it->second.selectedPalette = objHandle;
                 return (void*)(uintptr_t)old;
             } else {
                 uint32_t old = it->second.selectedFont;
                 it->second.selectedFont = objHandle;
                 return (void*)(uintptr_t)old;
             }
        }
        // Fallback for others
        return (void*)0; 
    }

    // Prefer actual object registries over handle-range guesses. Some guest
    // code persists raw GDI handles in properties, and stale/range-overlapping
    // values can otherwise be misclassified (for example a font as a bitmap).
    if (s_bitmaps.count(objHandle)) {
        // Bitmaps go only into memory DCs: not window/screen DCs (GetDC(0)
        // has no target window but is not a memory DC), CreateDC or ddraw DCs.
        // WinG DCs are memory DCs that don't set isMemDC.
        if (it->second.targetWindow != 0 || it->second.ddrawSurfaceAddr != 0 ||
            (!it->second.isMemDC && it->second.isDisplayDC)) {
            return (void*)0;
        }
        // A D3DKMTCreateDCFromMemory DC keeps its surface bitmap.
        if (auto cur = s_bitmaps.find(it->second.selectedBitmap);
            it->second.selectedBitmap && cur != s_bitmaps.end() && cur->second.fromD3DKMT &&
            objHandle != it->second.selectedBitmap) {
            return (void*)0;
        }
        if (int depth = s_bitmaps[objHandle].ddbDepth) {
            const int dcBpp = User32::display_mode().bpp > 0 ? User32::display_mode().bpp : 32;
            if (depth != dcBpp && !(dcBpp == 16 && depth == 15)) return (void*)0;
        }
        uint32_t oldBmp = it->second.selectedBitmap;
        it->second.selectedBitmap = objHandle;
        LOG_INFO << "[GDI32] SelectObject bitmap dc=0x" << std::hex << dcHandle
                 << " bitmap=0x" << objHandle
                 << " old=0x" << oldBmp
                 << " targetWindow=0x" << it->second.targetWindow
                 << " ddrawSurface=0x" << it->second.ddrawSurfaceAddr
                 << std::dec << std::endl;
        return (void*)(uintptr_t)(oldBmp ? oldBmp : 0x2FFF);
    } else if (s_palettes.count(objHandle)) {
        uint32_t oldPal = it->second.selectedPalette;
        it->second.selectedPalette = objHandle;
        return (void*)(uintptr_t)oldPal;
    } else if (s_fonts.count(objHandle)) {
        uint32_t oldFont = it->second.selectedFont;
        it->second.selectedFont = objHandle;
        return (void*)(uintptr_t)oldFont;
    } else if (s_brushes.count(objHandle)) {
        uint32_t oldBrush = it->second.selectedBrush;
        it->second.selectedBrush = objHandle;
        return (void*)(uintptr_t)oldBrush;
    } else if (s_pens.count(objHandle)) {
        uint32_t oldPen = it->second.selectedPen;
        it->second.selectedPen = objHandle;
        return (void*)(uintptr_t)oldPen;
    }

    // Fallback to legacy handle ranges for objects created before the
    // corresponding registry entry exists.
    if (objHandle >= 0x3000 && objHandle < 0x5000) {
        uint32_t oldBmp = it->second.selectedBitmap;
        it->second.selectedBitmap = objHandle;
        LOG_INFO << "[GDI32] SelectObject bitmap-range fallback dc=0x" << std::hex << dcHandle
                 << " bitmap=0x" << objHandle << " old=0x" << oldBmp << std::dec << std::endl;
        return (void*)(uintptr_t)(oldBmp ? oldBmp : 0x2FFF);
    } else if (objHandle >= 0x5000 && objHandle < 0x6000) {
        uint32_t oldPal = it->second.selectedPalette;
        it->second.selectedPalette = objHandle;
        return (void*)(uintptr_t)oldPal;
    } else if (objHandle >= 0x6000 && objHandle < 0x7000) {
        uint32_t oldFont = it->second.selectedFont;
        it->second.selectedFont = objHandle;
        return (void*)(uintptr_t)oldFont;
    } else if (objHandle >= 0x7000 && objHandle < 0x8000) {
        uint32_t oldBrush = it->second.selectedBrush;
        it->second.selectedBrush = objHandle;
        return (void*)(uintptr_t)oldBrush;
    } else if (objHandle >= 0x8000 && objHandle < 0x9000) {
        uint32_t oldPen = it->second.selectedPen;
        it->second.selectedPen = objHandle;
        return (void*)(uintptr_t)oldPen;
    }
    
    return (void*)0;
}

int DeleteObject(void* hgdiobj) {
    uint32_t handle = (uint32_t)(uintptr_t)hgdiobj;
    LOG_INFO << "[GDI32] DeleteObject(hgdiobj=0x" << std::hex << handle << std::dec << ")" << std::endl;
    if (handle >= 0x9000 && handle < 0xa000) {
        return DeleteGdiRegion(handle) ? 1 : 0;
    }
    
    if (handle >= 0xF000) {
        // Stock objects — no-op, return TRUE
        return 1;
    }
    
    // Unselect from all DCs that have this object selected
    for (auto& dc : s_deviceContexts) {
        GdiContext& ctx = dc.second;
        if (ctx.selectedBitmap == handle) ctx.selectedBitmap = 0;
        if (ctx.selectedBrush == handle) ctx.selectedBrush = 0xF000; // WHITE_BRUSH
        if (ctx.selectedPen == handle) ctx.selectedPen = 0xF007; // BLACK_PEN
        if (ctx.selectedFont == handle) ctx.selectedFont = 0xF00D; // SYSTEM_FONT
        if (ctx.selectedPalette == handle) ctx.selectedPalette = 0;
    }
    
    bool found = false;
    if (handle >= 0x2000 && handle < 0x6000) {
        auto bit = s_bitmaps.find(handle);
        if (bit != s_bitmaps.end() && bit->second.guestBitsVirtualAlloc && bit->second.guestBitsAddr) {
            nt_free_virtual(guest::ctx(), bit->second.guestBitsAddr);
        }
        found = (s_palettes.erase(handle) > 0) || (s_bitmaps.erase(handle) > 0);
    } else if (handle >= 0x6000 && handle < 0x7000) {
        found = s_fonts.erase(handle) > 0;
    } else if (handle >= 0x7000 && handle < 0x8000) {
        found = s_brushes.erase(handle) > 0;
    } else if (handle >= 0x8000 && handle < 0x9000) {
        found = s_pens.erase(handle) > 0;
    }
    return found ? 1 : 0;
}

static int GetObjectImpl(void* h, int c, void* pv, bool isWide) {
    uint32_t handle = (uint32_t)(uintptr_t)h;
    if (handle == 0) return 0;

    // 1. Fonts (and stock fonts): the LOGFONT as created. A short buffer
    // gets the first `c` bytes.
    LogFontW lf;
    if (GetFontLogFont(handle, lf)) {
        const int full = isWide ? 92 : 60;
        if (!pv) return full;
        if (c <= 0) return 0;
        const int n = c < full ? c : full;
        uint8_t tmp[92] = {};
        memcpy(tmp + 0, &lf.height, 4); memcpy(tmp + 4, &lf.width, 4);
        memcpy(tmp + 8, &lf.escapement, 4); memcpy(tmp + 12, &lf.orientation, 4);
        memcpy(tmp + 16, &lf.weight, 4);
        tmp[20] = lf.italic; tmp[21] = lf.underline; tmp[22] = lf.strikeOut; tmp[23] = lf.charSet;
        tmp[24] = lf.outPrecision; tmp[25] = lf.clipPrecision; tmp[26] = lf.quality; tmp[27] = lf.pitchAndFamily;
        for (size_t i = 0; i < lf.faceName.size() && i < 31; ++i) {
            if (isWide) { tmp[28 + i * 2] = (uint8_t)lf.faceName[i]; tmp[29 + i * 2] = (uint8_t)(lf.faceName[i] >> 8); }
            else tmp[28 + i] = (uint8_t)(lf.faceName[i] < 0x100 ? lf.faceName[i] : '?');
        }
        uint8_t* ptr = guest::ptr((uintptr_t)pv);
        if (!ptr) return 0;
        memcpy(ptr, tmp, (size_t)n);
        return n;
    }

    // 2. Bitmaps (and stock DEFAULT_BITMAP 0xF015)
    auto bmpIt = s_bitmaps.find(handle);
    if (bmpIt != s_bitmaps.end() || handle == 0xF015 || handle == 0x2FFF) {
        int32_t w = 1, h_px = 1, bpp = 1;
        bool mono = true, isDIB = false, isDDrawDIB = false, isD3DKMT = false;
        uint32_t clrUsed = 0;
        uint32_t guestBits = 0, biComp = 0, rMask = 0, gMask = 0, bMask = 0;
        if (bmpIt != s_bitmaps.end()) {
            const auto& b = bmpIt->second;
            w = b.width;
            h_px = (int32_t)b.height;
            bpp = b.bpp;
            mono = b.monochrome;
            isDIB = (b.guestBitsAddr != 0) || b.isDDrawDIB;
            isDDrawDIB = b.isDDrawDIB;
            guestBits = b.guestBitsAddr;
            biComp = b.biCompression;
            rMask = b.rMask; gMask = b.gMask; bMask = b.bMask;
            isD3DKMT = b.fromD3DKMT;
            // A regular 16bpp BI_RGB DIB section exposes its implicit 555
            // masks as BI_BITFIELDS; D3DKMT surfaces retain their format.
            if (isDIB && bpp == 16 && biComp == 0 && !isD3DKMT) {
                biComp = 3;
                rMask = 0x7C00; gMask = 0x03E0; bMask = 0x001F;
            }
            if (b.guestBitsAddr && b.bpp <= 8) clrUsed = (uint32_t)(b.colorTable.empty() ? b.palIndices.size() : b.colorTable.size());
        }
        if (!pv) return 24;
        if (c < 24) return 0;
        uint8_t* ptr = guest::ptr((uintptr_t)pv);
        if (!ptr) return 0;
        int copySz = (c >= 84 && isDIB) ? 84 : 24;
        memset(ptr, 0, copySz);
        *(int32_t*)(ptr + 0) = 0; // bmType
        *(int32_t*)(ptr + 4) = w;
        *(int32_t*)(ptr + 8) = h_px;
        // DDB rows are WORD-aligned, DIB section rows DWORD-aligned.
        *(int32_t*)(ptr + 12) = mono ? ((w + 15) / 16) * 2
                              : isDIB ? ((w * bpp + 31) / 32) * 4 : ((w * bpp + 15) / 16) * 2;
        *(uint16_t*)(ptr + 16) = 1;
        *(uint16_t*)(ptr + 18) = mono ? 1 : (uint16_t)bpp;
        *(uint32_t*)(ptr + 20) = guestBits;
        if (copySz == 84) {
            *(uint32_t*)(ptr + 24) = 40;
            *(int32_t*)(ptr + 28) = w;
            *(int32_t*)(ptr + 32) = h_px;
            *(uint16_t*)(ptr + 36) = 1;
            *(uint16_t*)(ptr + 38) = (uint16_t)bpp;
            *(uint32_t*)(ptr + 40) = biComp;
            *(uint32_t*)(ptr + 44) = (isDDrawDIB || isD3DKMT) ? 0u : (uint32_t)(((w * bpp + 31) / 32) * 4 * h_px);
            *(uint32_t*)(ptr + 56) = clrUsed; // biClrUsed
            *(uint32_t*)(ptr + 60) = isD3DKMT ? clrUsed : 0u; // biClrImportant
            if (biComp == 3) {
                *(uint32_t*)(ptr + 64) = rMask;
                *(uint32_t*)(ptr + 68) = gMask;
                *(uint32_t*)(ptr + 72) = bMask;
            }
        }
        return copySz;
    }

    // 3. Brushes (and stock brushes 0xF000..0xF005, 0xF012)
    {
        bool isBrush = false;
        uint32_t lbStyle = 0, lbColor = 0, lbHatch = 0;
        auto brIt = s_brushes.find(handle);
        if (brIt != s_brushes.end()) {
            isBrush = true;
            lbStyle = (uint32_t)brIt->second.style;
            lbColor = brIt->second.color;
            lbHatch = brIt->second.hatch;
        } else if (handle >= 0xF000 && handle <= 0xF005) {
            isBrush = true;
            static const uint32_t stockColors[6] = {
                0x00FFFFFF, 0x00C0C0C0, 0x00808080, 0x00404040, 0x00000000, 0x00000000
            };
            lbStyle = (handle == 0xF005) ? 1u : 0u;
            lbColor = stockColors[handle - 0xF000];
        } else if (handle == 0xF012) {
            isBrush = true;
            lbStyle = 0;
            lbColor = 0x00FFFFFF;
        }
        if (isBrush) {
            if (!pv) return 12;
            if (c < 12) return 0;
            uint8_t* ptr = guest::ptr((uintptr_t)pv);
            if (!ptr) return 0;
            *(uint32_t*)(ptr + 0) = lbStyle;
            *(uint32_t*)(ptr + 4) = lbColor;
            *(uint32_t*)(ptr + 8) = lbHatch;
            return 12;
        }
    }

    // 4. Pens (and stock pens 0xF006..0xF008, 0xF013)
    {
        bool isPen = false, isExt = false;
        uint32_t penStyle = 0, penWidth = 0, penColor = 0, brushStyle = 0, hatch = 0;
        const std::vector<uint32_t>* styleEntries = nullptr;
        auto penIt = s_pens.find(handle);
        if (penIt != s_pens.end()) {
            isPen = true;
            isExt = penIt->second.isExt;
            penStyle = (uint32_t)penIt->second.style;
            penWidth = (uint32_t)penIt->second.width;
            penColor = penIt->second.color;
            brushStyle = penIt->second.brushStyle;
            hatch = penIt->second.hatch;
            styleEntries = &penIt->second.styleEntries;
        } else if (handle >= 0xF006 && handle <= 0xF008) {
            isPen = true;
            penStyle = (handle == 0xF008) ? 5u : 0u;
            penWidth = 1u;
            penColor = (handle == 0xF006) ? 0x00FFFFFFu : 0x00000000u;
            if (handle == 0xF008 && pv && c == 28) {
                uint8_t* ptr = guest::ptr((uintptr_t)pv);
                if (!ptr) return 0;
                memset(ptr, 0, 28);
                *(uint32_t*)(ptr + 0) = 5u; // PS_NULL
                return 28;
            }
        } else if (handle == 0xF013) {
            isPen = true;
            penStyle = 0; penWidth = 1; penColor = 0;
        }
        if (isPen) {
            if (isExt) {
                uint32_t nEntries = styleEntries ? (uint32_t)styleEntries->size() : 0u;
                int needed = (int)(24 + nEntries * 4);
                if (!pv) return needed;
                if (c < needed) return 0;
                uint8_t* ptr = guest::ptr((uintptr_t)pv);
                if (!ptr) return 0;
                *(uint32_t*)(ptr + 0) = penStyle;
                *(uint32_t*)(ptr + 4) = penWidth;
                *(uint32_t*)(ptr + 8) = brushStyle;
                *(uint32_t*)(ptr + 12) = penColor;
                *(uint32_t*)(ptr + 16) = hatch;
                *(uint32_t*)(ptr + 20) = nEntries;
                for (uint32_t i = 0; i < nEntries; ++i) {
                    *(uint32_t*)(ptr + 24 + i * 4) = (*styleEntries)[i];
                }
                return needed;
            } else {
                if (!pv) return 16;
                if (c < 16) return 0;
                uint8_t* ptr = guest::ptr((uintptr_t)pv);
                if (!ptr) return 0;
                *(uint32_t*)(ptr + 0) = penStyle;
                *(int32_t*)(ptr + 4) = (int32_t)penWidth;
                *(int32_t*)(ptr + 8) = 0;
                *(uint32_t*)(ptr + 12) = penColor;
                return 16;
            }
        }
    }

    // 5. Palettes (and DEFAULT_PALETTE 0xF00F)
    {
        auto palIt = s_palettes.find(handle);
        if (palIt != s_palettes.end() || handle == 0xF00F) {
            if (!pv) return 2;
            if (c < 2) return 0;
            uint8_t* ptr = guest::ptr((uintptr_t)pv);
            if (!ptr) return 0;
            uint16_t count = (handle == 0xF00F) ? 20u : (uint16_t)palIt->second.entries.size();
            *(uint16_t*)ptr = count;
            return 2;
        }
    }

    return 0;
}

int GetObjectA(void* h, int c, void* pv) {
    LOG_INFO << "[GDI32] GetObjectA(h=0x" << std::hex << (uint32_t)(uintptr_t)h << std::dec << ", c=" << c << ")" << std::endl;
    return GetObjectImpl(h, c, pv, false);
}

int GetObjectW(void* h, int c, void* pv) {
    LOG_INFO << "[GDI32] GetObjectW(h=0x" << std::hex << (uint32_t)(uintptr_t)h << std::dec << ", c=" << c << ")" << std::endl;
    return GetObjectImpl(h, c, pv, true);
}

int32_t GetBitmapBits(void* hbmp, int32_t cb, void* lpvBits) {
    uint32_t handle = (uint32_t)(uintptr_t)hbmp;
    LOG_INFO << "[GDI32] GetBitmapBits(hbmp=0x" << std::hex << handle << std::dec << ", cb=" << cb << ")" << std::endl;

    auto it = s_bitmaps.find(handle);
    if (it == s_bitmaps.end()) {
        LOG_INFO << "[GDI32] GetBitmapBits: unknown bitmap handle" << std::endl;
        return 0;
    }

    const GdiBitmap& bmp = it->second;
    const int32_t totalBytes = (int32_t)(((size_t)bmp.width * (bmp.monochrome ? 1 : bmp.bpp) + 15) / 16 * 2 * (size_t)bmp.height);
    if (!lpvBits) return totalBytes;
    // A negative count reads the whole bitmap; zero reads nothing.
    if (cb < 0 || cb > totalBytes) cb = totalBytes;
    if (cb == 0)
        return 0;

    uint8_t* dest = guest::ptr((uintptr_t)lpvBits);
    if (!dest) return 0;

    // DIBSection bitmaps store pixels in guest memory, not in bmp.pixels
    if (!bmp.pixels.empty()) {
        if (bmp.monochrome) {
            // Host bitmaps use BGRA storage, but GetBitmapBits exposes packed
            // monochrome rows aligned to WORDs (including partial reads).
            const size_t pitch = ((size_t)bmp.width + 15) / 16 * 2;
            const size_t copyBytes = std::min<size_t>((size_t)cb, pitch * bmp.height);
            for (size_t i = 0; i < copyBytes; ++i) {
                const size_t y = i / pitch, firstX = (i % pitch) * 8;
                uint8_t packed = 0;
                for (size_t bit = 0; bit < 8 && firstX + bit < (size_t)bmp.width; ++bit) {
                    const uint8_t* pixel = bmp.pixels.data() + (y * bmp.width + firstX + bit) * 4;
                    if (pixel[0] || pixel[1] || pixel[2]) packed |= 0x80 >> bit;
                }
                dest[i] = packed;
            }
            return (int32_t)copyBytes;
        }
        return (int32_t)PackDdbRows(bmp.pixels, bmp.width, bmp.height, bmp.bpp, dest, (size_t)cb);
    } else if (bmp.guestBitsAddr != 0) {
        uint32_t pitch = (int)bmp.DibPitch();
        uint32_t size = pitch * bmp.height;
        int32_t available = (int32_t)size;
        int32_t copyBytes = (cb < available) ? cb : available;
        uint8_t* src = guest::ptr(bmp.guestBitsAddr);
        if (!src) return 0;

        if (!bmp.topDown) {
            // Bottom-up DIB: GetBitmapBits returns top-down order, so flip rows
            int32_t rowsCopied = copyBytes / (int32_t)pitch;
            int32_t remainder = copyBytes % (int32_t)pitch;
            for (int32_t row = 0; row < rowsCopied; row++) {
                int32_t srcRow = bmp.height - 1 - row;
                std::memcpy(dest + row * pitch, src + srcRow * pitch, pitch);
            }
            if (remainder > 0 && rowsCopied < bmp.height) {
                int32_t srcRow = bmp.height - 1 - rowsCopied;
                std::memcpy(dest + rowsCopied * pitch, src + srcRow * pitch, remainder);
            }
        } else {
            std::memcpy(dest, src, copyBytes);
        }
        return copyBytes;
    }

    return 0;
}

void* CreateDiscardableBitmap(void* hdc, int cx, int cy) {
    // ReactOS: just calls CreateCompatibleBitmap(hdc, cx, cy)
    return CreateCompatibleBitmap(hdc, cx, cy);
}

int32_t SetBitmapBits(void* hbmp, int32_t cb, const void* lpvBits) {
    uint32_t handle = (uint32_t)(uintptr_t)hbmp;
    LOG_INFO << "[GDI32] SetBitmapBits(hbmp=0x" << std::hex << handle << std::dec << ", cb=" << cb << ")" << std::endl;

    auto it = s_bitmaps.find(handle);
    if (it == s_bitmaps.end() || !lpvBits || cb <= 0)
        return 0;

    const uint8_t* src = guest::ptr((uintptr_t)lpvBits);
    if (!src) return 0;

    GdiBitmap& bmp = it->second;
    if (bmp.monochrome) {
        const size_t pitch = ((size_t)bmp.width + 15) / 16 * 2;
        const size_t copyBytes = std::min<size_t>((size_t)cb, pitch * bmp.height);
        for (size_t i = 0; i < copyBytes; ++i) {
            const size_t y = i / pitch, firstX = (i % pitch) * 8;
            for (size_t bit = 0; bit < 8 && firstX + bit < (size_t)bmp.width; ++bit) {
                uint8_t* pixel = bmp.pixels.data() + (y * bmp.width + firstX + bit) * 4;
                pixel[0] = pixel[1] = pixel[2] = (src[i] & (0x80 >> bit)) ? 255 : 0;
                pixel[3] = 255;
            }
        }
        return (int32_t)copyBytes;
    }
    const int32_t consumed = (int32_t)UnpackDdbRows(bmp.pixels, bmp.width, bmp.height, bmp.bpp, src, (size_t)cb);
    // Diagnostics below scan the packed pixels that were written.
    int32_t copyBytes = std::min<int32_t>(consumed, (int32_t)bmp.pixels.size());
    static int s_nonZeroLogCount = 0;
    if (copyBytes >= 10000 && s_nonZeroLogCount < 10) {
        int nonZero = 0;
        uint8_t nzB = 0, nzG = 0, nzR = 0;
        for (int32_t i = 0; i + 3 < copyBytes; i += 4) {
            if (bmp.pixels[i] || bmp.pixels[i + 1] || bmp.pixels[i + 2]) {
                if (nonZero == 0) {
                    nzB = bmp.pixels[i];
                    nzG = bmp.pixels[i + 1];
                    nzR = bmp.pixels[i + 2];
                }
                nonZero++;
            }
        }
        LOG_INFO << "[GDI32] SetBitmapBits pixelCheck hbmp=0x" << std::hex << handle << std::dec
                 << " nonZero=" << nonZero << "/" << (copyBytes / 4)
                 << " firstNZ=(" << (int)nzB << "," << (int)nzG << "," << (int)nzR << ")" << std::endl;
        s_nonZeroLogCount++;
    }
    // Periodic content check: distinct byte values + checksum tell a decoder
    // that never writes (uniform fill) apart from a compositing problem.
    static uint32_t s_contentCheckCalls = 0;
    if (copyBytes >= 10000 && (s_contentCheckCalls++ % 15) == 0) {
        bool seen[256] = {};
        int distinct = 0;
        uint32_t sum = 0;
        for (int32_t i = 0; i < copyBytes; ++i) {
            const uint8_t v = bmp.pixels[i];
            if (!seen[v]) { seen[v] = true; ++distinct; }
            sum = sum * 31u + v;
        }
        LOG_INFO << "[GDI32] SetBitmapBits contentCheck hbmp=0x" << std::hex << handle << std::dec
                 << " " << bmp.width << "x" << bmp.height << " bpp=" << bmp.bpp
                 << " cb=" << copyBytes << " distinctBytes=" << distinct
                 << " hash=0x" << std::hex << sum << std::dec
                 << " mid=" << (int)bmp.pixels[copyBytes / 2] << std::endl;
    }
    return consumed;
}

} // namespace Gdi32
