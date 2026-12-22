// Description: Device-independent bitmap operations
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

void* CreateDIBSection(void* hdc, const void* pbmi, uint32_t iUsage, void** ppvBits, void* hSection, uint32_t dwOffset) {
    LOG_INFO << "[GDI32] CreateDIBSection(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", iUsage=" << std::dec << iUsage << ")" << std::endl;
    return CreateDIBSectionAt(pbmi, iUsage, 0, ppvBits, (uint32_t)(uintptr_t)hdc);
}

// A DIB-section bitmap over guest memory: bitsAddr != 0 aliases existing bits
// (the Win16 DIB.DRV draws into the packed DIB its caller passed), 0 allocates.
void* CreateDIBSectionAt(const void* pbmi, uint32_t iUsage, uint32_t bitsAddrIn, void** ppvBits, uint32_t hdc) {
    if (ppvBits) guest::wr32((uintptr_t)ppvBits, 0);
    if (!pbmi || iUsage > 1) return nullptr;
    
    const uint8_t* bmiPtr = guest::ptr((uintptr_t)pbmi);
    if (!bmiPtr) return nullptr;
    
    uint32_t bmiHeaderSizeCheck = *(const uint32_t*)(bmiPtr + 0);
    const bool coreHeader = (bmiHeaderSizeCheck == 12);
    if (!coreHeader && bmiHeaderSizeCheck < 40) return nullptr;

    int32_t width = 0, height = 0;
    uint16_t planes = 0, bpp = 0;
    uint32_t compr = 0;
    if (coreHeader) {
        width = *(const uint16_t*)(bmiPtr + 4);
        height = *(const uint16_t*)(bmiPtr + 6);
        planes = *(const uint16_t*)(bmiPtr + 8);
        bpp = *(const uint16_t*)(bmiPtr + 10);
    } else {
        width = *(const int32_t*)(bmiPtr + 4);
        height = *(const int32_t*)(bmiPtr + 8);
        planes = *(const uint16_t*)(bmiPtr + 12);
        bpp = *(const uint16_t*)(bmiPtr + 14);
        compr = *(const uint32_t*)(bmiPtr + 16);
    }

    if (width <= 0 || height == 0) return nullptr;
    if (!IsDIBFormatSupported(bpp, compr)) return nullptr;
    if (planes == 0 || (planes != 1 && (uint32_t)planes * bpp > 16)) return nullptr;
    if (compr == 3) {
        if (iUsage == 1) return nullptr; // BI_BITFIELDS invalid with DIB_PAL_COLORS
        const uint8_t* m = bmiPtr + (bmiHeaderSizeCheck >= 52 ? 40 : bmiHeaderSizeCheck);
        if (*(const uint32_t*)(m + 0) == 0 || *(const uint32_t*)(m + 4) == 0 || *(const uint32_t*)(m + 8) == 0) {
            return nullptr;
        }
    }
    
    bool topDown = (height < 0);
    if (topDown) height = -height;

    // stride * height must fit in 32 bits (0x8001x0x8001x32, 1x0x40000001x32
    // and 0x40000001x1x32 all overflow and fail on Windows).
    const uint64_t pitch = ((uint64_t)width * bpp + 31) / 32 * 4;
    const uint64_t size64 = pitch * (uint64_t)height;
    if (size64 > 0x7fffffffull) { guest::set_last_error(8); return nullptr; } // ERROR_NOT_ENOUGH_MEMORY
    const uint32_t size = (uint32_t)size64;
    uint32_t bitsAddr = bitsAddrIn ? bitsAddrIn : nt_allocate_virtual(guest::ctx(), size ? size : 1);
    if (!bitsAddr) { guest::set_last_error(8); return nullptr; }

    uint32_t handle = AllocBitmapHandle();
    if (!handle) {
        if (!bitsAddrIn) nt_free_virtual(guest::ctx(), bitsAddr);
        guest::set_last_error(8);
        return nullptr;
    }
    
    GdiBitmap bmp;
    bmp.handle = handle;
    bmp.width = width;
    bmp.height = height;
    bmp.bpp = bpp;
    bmp.topDown = topDown;
    bmp.guestBitsVirtualAlloc = (bitsAddrIn == 0);
    // BI_BITFIELDS: the masks follow a BITMAPINFOHEADER as three DWORDs, or
    // sit in the header itself for BITMAPV4/V5 (offset 40).
    bmp.biCompression = compr;
    if (compr == 3) {
        const uint8_t* m = bmiPtr + (bmiHeaderSizeCheck >= 52 ? 40 : bmiHeaderSizeCheck);
        bmp.rMask = *(const uint32_t*)(m + 0);
        bmp.gMask = *(const uint32_t*)(m + 4);
        bmp.bMask = *(const uint32_t*)(m + 8);
    }

    // Seed the bitmap color table from BITMAPINFO for indexed formats.
    if (bpp <= 8) {
        const uint32_t bmiHeaderSize = bmiHeaderSizeCheck;
        const uint32_t biClrUsed = coreHeader ? 0 : *(const uint32_t*)(bmiPtr + 32);
        uint32_t colorCount = biClrUsed ? biClrUsed : (1u << bpp);
        if (colorCount > (1u << bpp)) colorCount = (1u << bpp);

        // The table always has 1 << bpp entries; those past biClrUsed are 0.
        // DIB_RGB_COLORS (0): table contains RGBQUAD (or RGBTRIPLE for BITMAPCOREHEADER).
        if (iUsage == 0 && colorCount > 0) {
            const uint8_t* tablePtr = bmiPtr + bmiHeaderSize;
            bmp.colorTable.assign(1u << bpp, 0);
            for (uint32_t i = 0; i < colorCount; ++i) {
                if (coreHeader) {
                    bmp.colorTable[i] = (uint32_t)tablePtr[i * 3 + 0] |
                                        ((uint32_t)tablePtr[i * 3 + 1] << 8) |
                                        ((uint32_t)tablePtr[i * 3 + 2] << 16);
                } else {
                    const uint32_t quad = *(const uint32_t*)(tablePtr + i * 4);
                    bmp.colorTable[i] = quad & 0x00FFFFFFu;
                }
            }
        } else if (iUsage == 1 && colorCount > 0 && bitsAddrIn) { // DIB_PAL_COLORS over DIB.DRV bits
            // Win16 DIB.DRV: indices follow the palette the app realizes later.
            const uint16_t* tablePtr = (const uint16_t*)(bmiPtr + bmiHeaderSize);
            bmp.palIndices.assign(tablePtr, tablePtr + colorCount);
        } else if (iUsage == 1 && colorCount > 0) { // DIB_PAL_COLORS
            // Windows resolves the indices once, through the palette selected
            // in the creating DC (DEFAULT_PALETTE if none), modulo its size.
            const uint16_t* tablePtr = (const uint16_t*)(bmiPtr + bmiHeaderSize);
            uint32_t pal = 0xF00F;
            auto dcIt = s_deviceContexts.find(hdc);
            if (dcIt != s_deviceContexts.end() && dcIt->second.selectedPalette) pal = dcIt->second.selectedPalette;
            auto palIt = s_palettes.find(pal);
            const bool usePal = palIt != s_palettes.end() && !palIt->second.entries.empty();
            bmp.colorTable.assign(1u << bpp, 0);
            for (uint32_t i = 0; i < colorCount; ++i) {
                const uint32_t c = usePal ? (palIt->second.entries[tablePtr[i] % palIt->second.entries.size()] & 0xFFFFFF)
                                          : ResolveColor(0x01000000u | (tablePtr[i] % 20u), 0xF00F);
                bmp.colorTable[i] = ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF); // COLORREF -> RGBQUAD
            }
        }
    }
    
    bmp.guestBitsAddr = bitsAddr;
    
    if (ppvBits) {
        guest::wr32((uintptr_t)ppvBits, bitsAddr);
    }
    
    s_bitmaps[handle] = bmp;
    return (void*)(uintptr_t)handle;
}

int StretchDIBits(void* hdc, int xDest, int yDest, int DestWidth, int DestHeight,
    int xSrc, int ySrc, int SrcWidth, int SrcHeight, const void* lpBits, const void* lpbmi,
    uint32_t iUsage, uint32_t rop) {
    return StretchDIBitsInternal(hdc, xDest, yDest, DestWidth, DestHeight, xSrc, ySrc, SrcWidth, SrcHeight, lpBits, lpbmi, iUsage, rop, false, 0, 0);
}

int SetDIBitsToDevice(void* hdc, int xDest, int yDest, int w, int h, int xSrc, int ySrc, uint32_t StartScan, uint32_t cLines, const void* lpvBits, const void* lpbmi, uint32_t ColorUse) {
    return StretchDIBitsInternal(hdc, xDest, yDest, w, h, xSrc, ySrc, w, h, lpvBits, lpbmi, ColorUse, 0xCC0020, true, StartScan, cLines);
}

int SetDIBits(void* hdc, void* hbmp, uint32_t uStartScan, uint32_t cScanLines, const void* lpvBits, const void* lpbi, uint32_t uUsage) {
    uint32_t handle = (uint32_t)(uintptr_t)hbmp;
    LOG_INFO << "[GDI32] SetDIBits(hdc=0x" << std::hex << (uintptr_t)hdc << ", hbmp=0x" << handle << std::dec 
             << ", start=" << uStartScan << ", count=" << cScanLines << ")" << std::endl;

    auto it = s_bitmaps.find(handle);
    if (it == s_bitmaps.end()) return 0;
    GdiBitmap& bmp = it->second;

    if (!lpbi || !lpvBits) return 0;
    const uint8_t* bmiPtr = guest::ptr((uintptr_t)lpbi);
    const uint8_t* srcBits = guest::ptr((uintptr_t)lpvBits);
    if (!bmiPtr || !srcBits) return 0;

    uint32_t bmiSize = *(const uint32_t*)bmiPtr;
    bool coreHeader = (bmiSize == 12); // BITMAPCOREHEADER
    int32_t biWidth = 0;
    int32_t biHeight = 0;
    uint16_t biBitCount = 0;
    if (coreHeader) {
        biWidth = *(const uint16_t*)(bmiPtr + 4);
        biHeight = *(const uint16_t*)(bmiPtr + 6);
        biBitCount = *(const uint16_t*)(bmiPtr + 10);
    } else {
        biWidth = *(const int32_t*)(bmiPtr + 4);
        biHeight = *(const int32_t*)(bmiPtr + 8);
        biBitCount = *(const uint16_t*)(bmiPtr + 14);
    }
    uint32_t compr = 0, sizeImg = 0;
    if (!coreHeader && bmiSize >= 40) {
        uint16_t planes = *(const uint16_t*)(bmiPtr + 12);
        compr = *(const uint32_t*)(bmiPtr + 16);
        sizeImg = *(const uint32_t*)(bmiPtr + 20);
        bool rleOk = (sizeImg != 0) && ((biBitCount == 4 && compr == 2) || (biBitCount == 8 && compr == 1));
        if ((planes == 0 && !rleOk) || uUsage > 2 || (uUsage == 2 && !bmp.monochrome) || (!IsDIBFormatSupported(biBitCount, compr) && !rleOk)) return 0;
        if (compr == 3) {
            const uint8_t* m = bmiPtr + (bmiSize >= 52 ? 40 : bmiSize);
            if (*(const uint32_t*)(m + 0) == 0 || *(const uint32_t*)(m + 4) == 0 || *(const uint32_t*)(m + 8) == 0) return 0;
        }
    }
    bool biTopDown = (!coreHeader && biHeight < 0);
    if (biHeight < 0) biHeight = -biHeight;
    const bool isRle = (compr == 1 && biBitCount == 8) || (compr == 2 && biBitCount == 4);
    if (isRle && biTopDown) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }

    const uint8_t* colorTablePtr = nullptr;
    if (biBitCount <= 8) {
        colorTablePtr = bmiPtr + bmiSize;
    }

    if (bmp.height <= 0 || biWidth <= 0 || biHeight <= 0) return 0;
    if (isRle) {
        if (cScanLines == 0) return 0;
        uStartScan = 0;
    } else if (uStartScan >= (uint32_t)biHeight) {
        return 0;
    }
    uint32_t nLines = isRle ? (uint32_t)biHeight : cScanLines;

    int srcPitch = ((biWidth * biBitCount + 31) / 32) * 4;
    int dstPitch = (bmp.guestBitsAddr != 0) ? (int)bmp.DibPitch() : (bmp.width * 4);

    std::vector<uint8_t> rleIdx, rleValid;
    if (isRle) {
        if (DecodeRLE(srcBits, sizeImg, biWidth, biHeight, compr, rleIdx, rleValid)) {
            srcBits = rleIdx.data();
            biBitCount = 8;
            srcPitch = biWidth;
        }
    }

    const uint32_t clrUsed = (!coreHeader && bmiSize >= 40) ? *(const uint32_t*)(bmiPtr + 32) : 0;
    uint32_t dcPalette = 0;
    if (uUsage == 1) {
        auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
        if (dcIt != s_deviceContexts.end()) dcPalette = dcIt->second.selectedPalette;
    }

    auto decodePaletteIndex = [&](uint8_t idx, uint8_t& r, uint8_t& g, uint8_t& b) {
        if (clrUsed != 0 && (uint32_t)idx >= clrUsed) { r = g = b = 0; return; }
        if (!colorTablePtr) { r = g = b = idx; return; }
        if (uUsage == 1) {
            const uint16_t palIdx = *(const uint16_t*)(colorTablePtr + (size_t)idx * 2);
            if (!ResolveDibPalColor(palIdx, dcPalette, r, g, b)) {
                r = g = b = 0;
            }
        } else if (coreHeader) {
            const uint8_t* e = colorTablePtr + ((size_t)idx * 3);
            b = e[0]; g = e[1]; r = e[2];
        } else {
            const uint8_t* e = colorTablePtr + ((size_t)idx * 4);
            b = e[0]; g = e[1]; r = e[2];
        }
    };

    for (uint32_t i = 0; i < nLines; i++) {
        int bmpRow = (int)i + (int)uStartScan + bmp.height - biHeight;
        if (bmpRow < 0 || bmpRow >= bmp.height) continue;

        int sy = biTopDown ? (int)(nLines - 1 - i) : (int)i;
        const uint8_t* srcRow = srcBits + (size_t)sy * srcPitch;

        int dstY = (bmp.guestBitsAddr != 0)
            ? (bmp.topDown ? (bmp.height - 1 - bmpRow) : bmpRow)
            : (bmp.height - 1 - bmpRow);

        uint8_t* dstRow = nullptr;
        if (bmp.guestBitsAddr != 0) {
            dstRow = guest::ptr(bmp.guestBitsAddr + (size_t)dstY * dstPitch);
        } else if (!bmp.pixels.empty()) {
            dstRow = bmp.pixels.data() + (size_t)dstY * dstPitch;
        }
        if (!dstRow) continue;

        if (rleValid.empty() && bmp.guestBitsAddr != 0 && bmp.bpp <= 8 && biBitCount == bmp.bpp && !bmp.colorTable.empty() && biWidth == bmp.width) {
            size_t copyBytes = (size_t)((std::min(bmp.width, biWidth) * biBitCount + 7) / 8);
            std::memcpy(dstRow, srcRow, copyBytes);
            continue;
        }

        const int copyW = std::min(bmp.width, biWidth);
        for (int x = 0; x < copyW; x++) {
            if (!rleValid.empty() && !rleValid[(size_t)sy * biWidth + x]) continue;
            uint8_t r = 0, g = 0, b = 0, a = (bmp.guestBitsAddr != 0 && biBitCount != 32) ? 0 : 255;
            if (biBitCount == 32) {
                b = srcRow[x * 4 + 0]; g = srcRow[x * 4 + 1]; r = srcRow[x * 4 + 2]; a = srcRow[x * 4 + 3];
            } else if (biBitCount == 24) {
                b = srcRow[x * 3 + 0]; g = srcRow[x * 3 + 1]; r = srcRow[x * 3 + 2];
            } else if (biBitCount == 16) {
                uint16_t c16 = *(const uint16_t*)(srcRow + x * 2);
                r = (c16 >> 10) << 3; g = ((c16 >> 5) & 0x1F) << 3; b = (c16 & 0x1F) << 3;
            } else if (biBitCount == 8) {
                decodePaletteIndex(srcRow[x], r, g, b);
            } else if (biBitCount == 4) {
                uint8_t packed = srcRow[x >> 1];
                uint8_t idx = (x & 1) ? (packed & 0x0F) : (packed >> 4);
                decodePaletteIndex(idx, r, g, b);
            } else if (biBitCount == 1) {
                uint8_t packed = srcRow[x >> 3];
                uint8_t idx = (packed >> (7 - (x & 7))) & 1;
                decodePaletteIndex(idx, r, g, b);
            }

            if (bmp.guestBitsAddr == 0) {
                dstRow[x * 4 + 0] = b; dstRow[x * 4 + 1] = g; dstRow[x * 4 + 2] = r; dstRow[x * 4 + 3] = a;
            } else if (bmp.bpp == 32) {
                dstRow[x * 4 + 0] = b; dstRow[x * 4 + 1] = g; dstRow[x * 4 + 2] = r; dstRow[x * 4 + 3] = a;
            } else if (bmp.bpp == 24) {
                dstRow[x * 3 + 0] = b; dstRow[x * 3 + 1] = g; dstRow[x * 3 + 2] = r;
            } else if (bmp.bpp == 16) {
                *(uint16_t*)(dstRow + x * 2) = Encode16(r, g, b, bmp);
            } else if (bmp.bpp == 8) {
                uint32_t rgb = (b << 16) | (g << 8) | r;
                dstRow[x] = ResolveToNearestIndex(rgb, 0);
            } else if (bmp.bpp == 4) {
                uint32_t rgb = (b << 16) | (g << 8) | r;
                uint8_t idx = ResolveToNearestIndex(rgb, 0) & 0x0F;
                uint8_t shift = (x & 1) ? 0 : 4;
                dstRow[x >> 1] = (dstRow[x >> 1] & ~(0x0F << shift)) | (idx << shift);
            } else if (bmp.bpp == 1) {
                uint8_t bit = ((int)r + (int)g + (int)b >= 384) ? 1 : 0;
                uint8_t mask = 0x80 >> (x & 7);
                if (bit) dstRow[x >> 3] |= mask;
                else dstRow[x >> 3] &= ~mask;
            }
        }
    }

    return (int)nLines;
}

int GetDIBits(void* hdc, void* hbmp, uint32_t uStartScan, uint32_t cScanLines, void* lpvBits, void* lpbi, uint32_t uUsage) {
    uint32_t handle = (uint32_t)(uintptr_t)hbmp;
    LOG_INFO << "[GDI32] GetDIBits(hdc=0x" << std::hex << (uintptr_t)hdc << ", hbmp=0x" << handle << std::dec 
             << ", start=" << uStartScan << ", count=" << cScanLines << ")" << std::endl;

    if (s_deviceContexts.find((uint32_t)(uintptr_t)hdc) == s_deviceContexts.end()) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    auto it = s_bitmaps.find(handle);
    if (it == s_bitmaps.end()) return 0;
    const GdiBitmap& bmp = it->second;

    if (!lpbi || uUsage > 1) return 0;
    uint8_t* bmiPtr = guest::ptr((uintptr_t)lpbi);
    if (!bmiPtr) return 0;

    uint32_t bmiSizeHdr = *(const uint32_t*)bmiPtr;
    const bool hdrCore = (bmiSizeHdr == 12);
    uint16_t reqPlanes = hdrCore ? *(const uint16_t*)(bmiPtr + 8)
                                 : (bmiSizeHdr >= 16) ? *(const uint16_t*)(bmiPtr + 12) : 1;
    uint16_t reqBpp    = hdrCore ? *(const uint16_t*)(bmiPtr + 10)
                                 : (bmiSizeHdr >= 16) ? *(const uint16_t*)(bmiPtr + 14) : 0;
    uint32_t reqCompr  = (!hdrCore && bmiSizeHdr >= 40) ? *(const uint32_t*)(bmiPtr + 16) : 0;

    auto fillColorTable = [&](uint16_t bppOut) {
        if (bmiSizeHdr >= 40) {
            *(uint32_t*)(bmiPtr + 32) = 0; // biClrUsed = 0
        }
        if (bppOut > 8 || uUsage > 1) return;
        const uint32_t nEntries = 1u << bppOut;
        if (uUsage == 1) {
            uint16_t* out16 = (uint16_t*)(bmiPtr + bmiSizeHdr);
            for (uint32_t i = 0; i < nEntries; ++i) {
                out16[i] = (uint16_t)i;
            }
            return;
        }
        auto getDefaultQuad = [&](uint32_t i) -> uint32_t {
            if (bmp.bpp <= 8 && !bmp.colorTable.empty()) {
                return (i < bmp.colorTable.size()) ? bmp.colorTable[i] : 0;
            }
            if (bppOut == 1) return (i == 1) ? 0x00FFFFFF : 0;
            if (bppOut == 4) {
                static const uint32_t kVga16[16] = {
                    0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0x808080,
                    0xC0C0C0, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF
                };
                return (i < 16) ? kVga16[i] : 0;
            }
            static const uint32_t kSys20[20] = {
                0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0,
                0xC0DCC0, 0xA6CAF0, 0xFFFBF0, 0xA0A0A4, 0x808080, 0xFF0000, 0x00FF00, 0xFFFF00,
                0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF
            };
            if (i < 10) return kSys20[i];
            if (i >= 246 && i < 256) return kSys20[i - 236];
            // Entries 10..245: the 3-3-2 colour cube (red bits 0-2, green 3-5, blue 6-7).
            if (i < 256) return ((i & 0x07u) << 21) | ((i & 0x38u) << 10) | (i & 0xC0u);
            return 0;
        };
        if (bmiSizeHdr == 12) {
            uint8_t* out = bmiPtr + bmiSizeHdr;
            for (uint32_t i = 0; i < nEntries; ++i) {
                uint32_t q = getDefaultQuad(i);
                out[i * 3 + 0] = (uint8_t)(q & 0xFF);
                out[i * 3 + 1] = (uint8_t)((q >> 8) & 0xFF);
                out[i * 3 + 2] = (uint8_t)((q >> 16) & 0xFF);
            }
            return;
        }
        uint32_t* out = (uint32_t*)(bmiPtr + bmiSizeHdr);
        for (uint32_t i = 0; i < nEntries; ++i) {
            out[i] = getDefaultQuad(i);
        }
    };

    const uint16_t nativeBpp = bmp.monochrome ? 1 : bmp.bpp;
    const int32_t nativeHeight = (bmp.guestBitsAddr != 0 && bmp.topDown) ? -bmp.height : bmp.height;
    auto writeNativeFormat = [&]() {
        if (hdrCore) {
            *(uint16_t*)(bmiPtr + 4) = (uint16_t)bmp.width;
            *(uint16_t*)(bmiPtr + 6) = (uint16_t)bmp.height;
            *(uint16_t*)(bmiPtr + 8) = 1;
            *(uint16_t*)(bmiPtr + 10) = nativeBpp;
        } else {
            *(int32_t*)(bmiPtr + 4) = bmp.width;
            *(int32_t*)(bmiPtr + 8) = nativeHeight;
            *(uint16_t*)(bmiPtr + 12) = 1; // Planes
            *(uint16_t*)(bmiPtr + 14) = nativeBpp;
            if (bmiSizeHdr >= 40) {
                *(uint32_t*)(bmiPtr + 16) = bmp.biCompression;
                *(uint32_t*)(bmiPtr + 20) = (uint32_t)(((bmp.width * nativeBpp + 31) / 32) * 4 * bmp.height);
            }
        }
        fillColorTable(nativeBpp);
    };

    if (cScanLines == 0) {
        bool ok = IsDIBFormatSupported(reqBpp, reqCompr) ||
                  (reqBpp == 0 && reqCompr != 4 && reqCompr != 5) ||
                  (reqBpp == 4 && reqCompr == 2) || (reqBpp == 8 && reqCompr == 1);
        if (!ok) return 0;
        if (reqBpp == 0) {
            writeNativeFormat();
        } else {
            fillColorTable(reqBpp);
        }
        return 1;
    }

    // Fill BITMAPINFO if requested
    if (lpvBits == nullptr) {
        // bpp == 0 queries the bitmap's own format, whatever biCompression
        // says (BI_JPEG/BI_PNG only fail when lpvBits is given).
        if (reqBpp == 0) {
            writeNativeFormat();
            return 1;
        }
        // RLE4/RLE8 headers are accepted without bits (planes unchecked).
        if ((reqBpp == 4 && reqCompr == 2) || (reqBpp == 8 && reqCompr == 1)) {
            fillColorTable(reqBpp);
            return 1;
        }
        if (reqPlanes == 0 || !IsDIBFormatSupported(reqBpp, reqCompr)) return 0;
        if (bmiSizeHdr >= 40) {
            *(uint32_t*)(bmiPtr + 20) = (uint32_t)(((bmp.width * reqBpp + 31) / 32) * 4 * bmp.height);
        }
        fillColorTable(reqBpp);
        return 1;
    }

    if (reqPlanes == 0 || !IsDIBFormatSupported(reqBpp, reqCompr)) return 0;

    uint8_t* destBits = guest::ptr((uintptr_t)lpvBits);
    if (!destBits) return 0;

    uint32_t bmiSize = *(const uint32_t*)bmiPtr;
    bool coreHeader = (bmiSize == 12); // BITMAPCOREHEADER uses WORD width/height and RGBTRIPLE palette entries
    int32_t biWidth = 0;
    int32_t biHeight = 0;
    uint16_t biBitCount = 0;
    if (coreHeader) {
        biWidth = *(const uint16_t*)(bmiPtr + 4);
        biHeight = *(const uint16_t*)(bmiPtr + 6);
        biBitCount = *(const uint16_t*)(bmiPtr + 10);
    } else {
        biWidth = *(const int32_t*)(bmiPtr + 4);
        biHeight = *(const int32_t*)(bmiPtr + 8);
        biBitCount = *(const uint16_t*)(bmiPtr + 14);
    }
    if (!coreHeader && bmiSize >= 40) {
        uint16_t planes = *(const uint16_t*)(bmiPtr + 12);
        uint32_t compr = *(const uint32_t*)(bmiPtr + 16);
        uint32_t sizeImg = *(const uint32_t*)(bmiPtr + 20);
        bool rleOk = (sizeImg != 0) && ((biBitCount == 4 && compr == 2) || (biBitCount == 8 && compr == 1));
        if ((planes == 0 && !rleOk) || uUsage > 2 || (uUsage == 2 && !bmp.monochrome) || (!IsDIBFormatSupported(biBitCount, compr) && !rleOk)) return 0;
    }
    bool biTopDown = (!coreHeader && biHeight < 0);
    if (biHeight < 0) biHeight = -biHeight;

    fillColorTable(biBitCount);
    if (!coreHeader && bmiSize >= 40 && reqCompr == 3 && (biBitCount == 16 || biBitCount == 32)) {
        uint32_t* m = (uint32_t*)(bmiPtr + (bmiSize >= 52 ? 40 : bmiSize));
        if (bmp.biCompression == 3) {
            m[0] = bmp.rMask;
            m[1] = bmp.gMask;
            m[2] = bmp.bMask;
        } else if (biBitCount == 16) {
            m[0] = 0x7C00; m[1] = 0x03E0; m[2] = 0x001F;
        } else {
            m[0] = 0xFF0000; m[1] = 0x00FF00; m[2] = 0x0000FF;
        }
    }

    int dstPitch = ((biWidth * biBitCount + 31) / 32) * 4;
    int srcPitch = (bmp.guestBitsAddr != 0) ? (int)bmp.DibPitch() : (bmp.width * 4);
    if (!coreHeader && bmiSize >= 40) {
        uint32_t compr = *(const uint32_t*)(bmiPtr + 16);
        if (compr == 0 || compr == 3) {
            *(uint32_t*)(bmiPtr + 20) = (uint32_t)(dstPitch * biHeight);
        }
    }
    if (biWidth <= 0 || biHeight <= 0 || uStartScan >= (uint32_t)biHeight) return (biWidth <= 0) ? 0 : 1;

    uint32_t nLines = std::min(cScanLines, (uint32_t)biHeight - uStartScan);
    int copied = 0;

    for (uint32_t i = 0; i < nLines; i++) {
        int biRow = (int)(uStartScan + i);
        int bmpRow = biRow - (biHeight - bmp.height);
        int dstY = biTopDown ? (int)(nLines - 1 - i) : (int)i;
        uint8_t* dstRow = destBits + (size_t)dstY * dstPitch;

        if (bmpRow < 0 || bmpRow >= bmp.height) {
            std::memset(dstRow, 0, dstPitch);
            continue;
        }
        copied++;

        int srcY = (bmp.guestBitsAddr != 0)
            ? (bmp.topDown ? (bmp.height - 1 - bmpRow) : bmpRow)
            : (bmp.height - 1 - bmpRow);

        const uint8_t* srcRow = nullptr;
        if (bmp.guestBitsAddr != 0) {
            srcRow = guest::ptr(bmp.guestBitsAddr + (size_t)srcY * srcPitch);
        } else if (!bmp.pixels.empty()) {
            srcRow = bmp.pixels.data() + (size_t)srcY * srcPitch;
        }
        if (!srcRow) continue;

        if (bmp.guestBitsAddr != 0 && bmp.bpp <= 8 && biBitCount == bmp.bpp && !bmp.colorTable.empty()) {
            size_t copyBytes = (size_t)((std::min(bmp.width, biWidth) * biBitCount + 7) / 8);
            std::memcpy(dstRow, srcRow, copyBytes);
            continue;
        }

        if (biBitCount <= 8) std::memset(dstRow, 0, dstPitch);
        const int copyW = std::min(bmp.width, biWidth);
        for (int x = 0; x < copyW; x++) {
            uint8_t r = 0, g = 0, b = 0, a = 255;
            if (bmp.guestBitsAddr == 0) {
                b = srcRow[x * 4 + 0]; g = srcRow[x * 4 + 1]; r = srcRow[x * 4 + 2];
                a = (bmp.ddbDepth == 32) ? srcRow[x * 4 + 3] : 0;
            } else if (bmp.bpp == 32) {
                b = srcRow[x * 4 + 0]; g = srcRow[x * 4 + 1]; r = srcRow[x * 4 + 2]; a = srcRow[x * 4 + 3];
            } else if (bmp.bpp == 24) {
                b = srcRow[x * 3 + 0]; g = srcRow[x * 3 + 1]; r = srcRow[x * 3 + 2];
            } else if (bmp.bpp == 16) {
                uint16_t c16 = *(const uint16_t*)(srcRow + x * 2);
                r = (c16 >> 10) << 3; g = ((c16 >> 5) & 0x1F) << 3; b = (c16 & 0x1F) << 3;
            } else if (bmp.bpp == 8 || bmp.bpp == 4 || bmp.bpp == 1) {
                uint8_t idx = 0;
                if (bmp.bpp == 8) idx = srcRow[x];
                else if (bmp.bpp == 4) idx = (x & 1) ? (srcRow[x >> 1] & 0x0F) : (srcRow[x >> 1] >> 4);
                else idx = (srcRow[x >> 3] >> (7 - (x & 7))) & 1;
                uint32_t c = (idx < bmp.colorTable.size()) ? bmp.colorTable[idx] : (bmp.monochrome && idx ? 0x00FFFFFF : 0);
                b = c & 0xFF; g = (c >> 8) & 0xFF; r = (c >> 16) & 0xFF;
            }

            if (biBitCount == 32) {
                dstRow[x * 4 + 0] = b; dstRow[x * 4 + 1] = g; dstRow[x * 4 + 2] = r; dstRow[x * 4 + 3] = a;
            } else if (biBitCount == 24) {
                dstRow[x * 3 + 0] = b; dstRow[x * 3 + 1] = g; dstRow[x * 3 + 2] = r;
            } else if (biBitCount == 16) {
                uint16_t c16 = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
                *(uint16_t*)(dstRow + x * 2) = c16;
            } else if (biBitCount == 8) {
                uint32_t rgb = (b << 16) | (g << 8) | r;
                dstRow[x] = ResolveToNearestIndex(rgb, 0);
            } else if (biBitCount == 4) {
                uint32_t rgb = (b << 16) | (g << 8) | r;
                uint8_t idx = ResolveToNearestIndex(rgb, 0) & 0x0F;
                if (x & 1) dstRow[x >> 1] |= idx;
                else dstRow[x >> 1] |= (idx << 4);
            } else if (biBitCount == 1) {
                uint8_t bit = ((int)r + (int)g + (int)b >= 384) ? 1 : 0;
                if (bit) dstRow[x >> 3] |= (0x80 >> (x & 7));
            }
        }
    }

    return copied;
}

uint32_t GetDIBColorTable(void* hdc, uint32_t iStart, uint32_t cEntries, void* prgbq) {
    LOG_INFO << "[GDI32] GetDIBColorTable(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", iStart=" << std::dec << iStart << ", cEntries=" << cEntries << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it != s_deviceContexts.end() && it->second.selectedBitmap != 0 && prgbq) {
        auto bmpIt = s_bitmaps.find(it->second.selectedBitmap);
        if (bmpIt != s_bitmaps.end()) {
            GdiBitmap& bmp = bmpIt->second;
            if (bmp.bpp <= 8 && iStart < bmp.colorTable.size()) {
                uint32_t count = std::min(cEntries, (uint32_t)bmp.colorTable.size() - iStart);
                uint32_t* dst = (uint32_t*)guest::ptr((uintptr_t)prgbq);
                if (dst) {
                    for (uint32_t i = 0; i < count; i++) {
                        dst[i] = bmp.colorTable[iStart + i];
                    }
                    return count;
                }
            }
        }
    }
    return 0;
}

int SetDIBColorTable(void* hdc, uint32_t iStart, uint32_t cEntries, const void* prgbq) {
    LOG_INFO << "[GDI32] SetDIBColorTable(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", iStart=" << std::dec << iStart << ", cEntries=" << cEntries << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it != s_deviceContexts.end() && it->second.selectedBitmap != 0 && prgbq) {
        auto bmpIt = s_bitmaps.find(it->second.selectedBitmap);
        if (bmpIt != s_bitmaps.end()) {
            GdiBitmap& bmp = bmpIt->second;
            if (bmp.bpp <= 8) { // Only for 8bpp or less
                if (bmp.colorTable.size() < iStart + cEntries) {
                    bmp.colorTable.resize(iStart + cEntries);
                }
                const uint32_t* src = (const uint32_t*)guest::ptr((uintptr_t)prgbq);
                if (src) {
                    for (uint32_t i = 0; i < cEntries; i++) {
                        bmp.colorTable[iStart + i] = src[i] & 0x00FFFFFFu;
                    }

                    // A DIB's colour table is independent of logical palettes.
                    return cEntries;
                }
            }
        }
    }
    return 0;
}

void* CreateDIBPatternBrush(void* hDIB, uint32_t iUsage) {
    LOG_INFO << "[GDI32] CreateDIBPatternBrush(hDIB=0x" << std::hex << (uint32_t)(uintptr_t)hDIB << ", iUsage=0x" << iUsage << std::dec << ")" << std::endl;
    if (!hDIB || iUsage > 2) return nullptr;
    void* locked = (void*)(uintptr_t)guest::call_export("kernel32.dll", "GlobalLock", {(uint32_t)(uintptr_t)hDIB});
    if (!locked) return nullptr;
    guest::call_export("kernel32.dll", "GlobalUnlock", {(uint32_t)(uintptr_t)hDIB});
    {
        const uint8_t* p = guest::ptr((uintptr_t)locked);
        if (!p) return nullptr;
        uint32_t biSize = *(const uint32_t*)(p + 0);
        if (biSize >= 40) {
            uint32_t comp = *(const uint32_t*)(p + 16);
            if (comp == 1 || comp == 2) return nullptr; // BI_RLE8 / BI_RLE4 invalid
        }
    }
    uint32_t brushHandle = s_nextBrushHandle++;
    if (s_nextBrushHandle >= 0x8000) s_nextBrushHandle = 0x7000;

    GdiBrush brush;
    brush.handle = brushHandle;
    brush.type = (int)iUsage;
    brush.style = 5; // BS_DIBPATTERN
    brush.color = 0;
    brush.hatch = (uint32_t)(uintptr_t)locked;
    brush.dibHandle = brush.hatch;
    s_brushes[brushHandle] = brush;
    return (void*)(uintptr_t)brushHandle;
}

void* CreateDIBPatternBrushPt(const void* lpPackedDIB, uint32_t iUsage) {
    LOG_INFO << "[GDI32] CreateDIBPatternBrushPt(ptr=0x" << std::hex << (uint32_t)(uintptr_t)lpPackedDIB
             << ", iUsage=0x" << iUsage << std::dec << ")" << std::endl;
    if (!lpPackedDIB || iUsage > 2) return nullptr;
    {
        const uint8_t* p = guest::ptr((uintptr_t)lpPackedDIB);
        if (!p) return nullptr;
        uint32_t biSize = *(const uint32_t*)(p + 0);
        if (biSize >= 40) {
            uint32_t comp = *(const uint32_t*)(p + 16);
            if (comp == 1 || comp == 2) return nullptr; // BI_RLE8 / BI_RLE4 invalid
        }
    }
    uint32_t brushHandle = s_nextBrushHandle++;
    if (s_nextBrushHandle >= 0x8000) s_nextBrushHandle = 0x7000;

    GdiBrush brush;
    brush.handle = brushHandle;
    brush.type = (int)iUsage;
    brush.style = 5; // BS_DIBPATTERN
    brush.color = 0;
    brush.hatch = (uint32_t)(uintptr_t)lpPackedDIB;
    brush.dibHandle = brush.hatch;
    s_brushes[brushHandle] = brush;
    return (void*)(uintptr_t)brushHandle;
}

} // namespace Gdi32
