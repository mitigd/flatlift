#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "surface_main.h"
#include "ddraw_internal.h"
#include "d3d_internal.h"
#include "boundary.hpp"
#include "diagnostics/log.h"
#include <iostream>
#include <cstring>
#include <cstdint>
#include <stdint.h>
#include "ddraw_errors.h"

namespace DDraw {

int DDrawSurfaceInternal::SetPalette(uint32_t guestSurfAddr, uint32_t guestPalAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) return 0x80004005;
    if (surface->ddVersion == 7 && (surface->ddsCaps2 & kDDSCAPS2_MIPMAPSUBLEVEL)) {
        return DDERR_NOTONMIPMAPSUBLEVEL;
    }
    if (guestPalAddr != 0 && surface->bpp > 8) {
        return DDERR_INVALIDPIXELFORMAT;
    }

    LOG_INFO << "[DDrawSurfaceInternal] SetPalette surf=0x" << std::hex << guestSurfAddr
              << " (" << (surface->isPrimary ? "PRIMARY" : "backbuffer") << ")"
              << " pal=0x" << guestPalAddr << std::dec << std::endl;

    // Detach old palette (refcounted — matches DDrawInternal::SetPalette pattern)
    if (surface->paletteAddr != 0 && surface->paletteAddr != guestPalAddr) {
        DDrawInternal::PaletteRelease(surface->paletteAddr);
    }

    // Attach new palette (NULL detach is valid)
    if (guestPalAddr != 0 && guestPalAddr != surface->paletteAddr) {
        DDrawInternal::PaletteAddRef(guestPalAddr);
    }

    surface->paletteAddr = guestPalAddr;

    // Many legacy 8-bit titles treat the DirectDraw palette as effectively
    // global and only attach it to the primary surface. Mirror that palette to
    // other unassigned 8-bit non-texture surfaces so GDI/GetDC rendering and
    // blits produce indices against the same palette table.
    if (guestPalAddr != 0 && surface->isPrimary) {
        constexpr uint32_t kDDSCAPS_TEXTURE = 0x00001000;
        for (auto& pair : s_surfaces) {
            auto& other = pair.second;
            if (pair.first == guestSurfAddr) continue;
            if (other.bpp != 8) continue;
            if (other.ddsCaps & kDDSCAPS_TEXTURE) continue;
            if (other.paletteAddr != 0) continue;
            // Propagate: also refcount the copy
            DDrawInternal::PaletteAddRef(guestPalAddr);
            other.paletteAddr = guestPalAddr;
            LOG_INFO << "[DDrawSurfaceInternal] SetPalette propagated pal=0x"
                     << std::hex << guestPalAddr << " to surf=0x" << pair.first
                     << std::dec << std::endl;
        }
    }
    return 0; // DD_OK
}
int DDrawSurfaceInternal::GetClipper(uint32_t guestSurfAddr, uint32_t& outClipperAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) return 0x80004005;
    outClipperAddr = surface->clipperAddr;
    LOG_INFO << "[DDrawSurfaceInternal] GetClipper surf=0x" << std::hex << guestSurfAddr
             << " clipper=0x" << outClipperAddr << std::dec << std::endl;
    if (!outClipperAddr) return DDERR_NOCLIPPERATTACHED;
    DDrawInternal::ClipperAddRef(outClipperAddr);  // COM: the caller releases it
    return DD_OK;
}

int DDrawSurfaceInternal::GetPalette(uint32_t guestSurfAddr, uint32_t& outPaletteAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) return 0x80004005;
    outPaletteAddr = surface->paletteAddr;
    LOG_INFO << "[DDrawSurfaceInternal] GetPalette surf=0x" << std::hex << guestSurfAddr
             << " pal=0x" << outPaletteAddr << std::dec << std::endl;
    if (!outPaletteAddr) return DDERR_NOPALETTEATTACHED;
    DDrawInternal::PaletteAddRef(outPaletteAddr);  // COM: the caller releases it
    return DD_OK;
}

int DDrawSurfaceInternal::GetColorKey(uint32_t guestSurfAddr, uint32_t dwFlags, void* lpDDColorKey) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface || !lpDDColorKey || !DDrawInternal::s_engine) return 0x80004005;

    LOG_INFO << "[DDrawSurfaceInternal] GetColorKey surf=0x" << std::hex << guestSurfAddr
             << " flags=0x" << dwFlags << std::dec << std::endl;

    // DDCKEY_SRCBLT = 0x8, DDCKEY_DESTBLT = 0x2
    constexpr uint32_t DDCKEY_SRCBLT = 0x8;
    constexpr uint32_t DDCKEY_DESTBLT = 0x2;
    bool wantSrcBlt = (dwFlags & DDCKEY_SRCBLT) != 0;
    bool wantDestBlt = (dwFlags & DDCKEY_DESTBLT) != 0;

    if (wantSrcBlt) {
        uint8_t* ptr = DDrawInternal::s_engine->GetPointer((uint32_t)(uintptr_t)lpDDColorKey);
        if (ptr) {
            *(uint32_t*)(ptr + 0) = surface->hasCKSrcBlt ? surface->ckSrcBltLow : 0;
            *(uint32_t*)(ptr + 4) = surface->hasCKSrcBlt ? surface->ckSrcBltHigh : 0;
        }
        return 0; // DD_OK
    }

    if (wantDestBlt) {
        uint8_t* ptr = DDrawInternal::s_engine->GetPointer((uint32_t)(uintptr_t)lpDDColorKey);
        if (ptr) {
            *(uint32_t*)(ptr + 0) = surface->hasCKDestBlt ? surface->ckDestBltLow : 0;
            *(uint32_t*)(ptr + 4) = surface->hasCKDestBlt ? surface->ckDestBltHigh : 0;
        }
        return 0; // DD_OK
    }

    // Default fallback: return success with zeroed key to avoid crash in games expecting success
    uint8_t* ptr = DDrawInternal::s_engine->GetPointer((uint32_t)(uintptr_t)lpDDColorKey);
    if (ptr) {
        *(uint32_t*)(ptr + 0) = 0;
        *(uint32_t*)(ptr + 4) = 0;
    }
    return 0; // DD_OK
}

int DDrawSurfaceInternal::SetClipper(uint32_t guestSurfAddr, uint32_t guestClipperAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) return 0x80004005;

    // Detach old clipper
    if (surface->clipperAddr != 0 && surface->clipperAddr != guestClipperAddr) {
        DDrawInternal::ClipperRelease(surface->clipperAddr);
    }

    // Attach new clipper (NULL detach is valid)
    if (guestClipperAddr != 0 && guestClipperAddr != surface->clipperAddr) {
        DDrawInternal::ClipperAddRef(guestClipperAddr);
    }

    surface->clipperAddr = guestClipperAddr;
    LOG_INFO << "[DDrawSurfaceInternal] SetClipper surf=0x" << std::hex << guestSurfAddr
             << " clipper=0x" << guestClipperAddr << std::dec << std::endl;
    return 0; // DD_OK
}
int DDrawSurfaceInternal::GetSurfaceDesc(uint32_t guestSurfAddr, InternalSurfaceDesc& desc) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) {
        LOG_INFO << "[DDrawSurfaceInternal] GetSurfaceDesc FAILED: surface 0x" << std::hex << guestSurfAddr << " not found" << std::dec << std::endl;
        return 0x80004005;
    }
    LOG_INFO << "[DDrawSurfaceInternal] GetSurfaceDesc surf=0x" << std::hex << guestSurfAddr
             << " isPrimary=" << surface->isPrimary
             << " guestBuf=0x" << surface->guestBufferAddr << std::dec
             << " size=" << surface->width << "x" << surface->height
             << " bpp=" << surface->bpp << " pitch=" << surface->pitch << std::endl;

    std::memset(&desc, 0, sizeof(desc));
    desc.dwSize = sizeof(desc);
    desc.dwFlags = 0x0000100F; // CAPS | HEIGHT | WIDTH | PITCH | PIXELFORMAT
    desc.dwHeight = surface->height;
    desc.dwWidth = surface->width;
    desc.lPitch = surface->pitch;

    desc.ddpfPixelFormat.dwSize = sizeof(desc.ddpfPixelFormat);
    if (surface->ddsCaps & 0x00020000) { // DDSCAPS_ZBUFFER
        desc.ddpfPixelFormat.dwFlags = 0x00000400; // DDPF_ZBUFFER
        desc.ddpfPixelFormat.dwRGBBitCount = surface->bpp; // dwZBufferBitDepth
        desc.ddpfPixelFormat.dwRBitMask = surface->rBitMask; // dwStencilBitDepth
        desc.ddpfPixelFormat.dwGBitMask = surface->gBitMask ? surface->gBitMask
            : (surface->bpp == 16 ? 0x0000ffffu : (surface->bpp == 24 ? 0x00ffffffu : 0xffffffffu)); // dwZBitMask
        desc.ddpfPixelFormat.dwBBitMask = surface->bBitMask;
        desc.ddpfPixelFormat.dwRGBAlphaBitMask = 0;
    } else {
        if (surface->bpp == 8) {
            desc.ddpfPixelFormat.dwFlags = 0x0020 | 0x0040; // DDPF_PALETTEINDEXED8 | DDPF_RGB
            desc.ddpfPixelFormat.dwRGBBitCount = 8;
        } else {
            desc.ddpfPixelFormat.dwFlags = 0x40; // DDPF_RGB
            desc.ddpfPixelFormat.dwRGBBitCount = surface->bpp;
        }

        bool hasMasks = surface->rBitMask || surface->gBitMask || surface->bBitMask;
        if (surface->bpp == 16) {
            desc.ddpfPixelFormat.dwRBitMask = hasMasks ? surface->rBitMask : 0xF800;
            desc.ddpfPixelFormat.dwGBitMask = hasMasks ? surface->gBitMask : 0x07E0;
            desc.ddpfPixelFormat.dwBBitMask = hasMasks ? surface->bBitMask : 0x001F;
        } else if (surface->bpp == 24 || surface->bpp == 32) {
            desc.ddpfPixelFormat.dwRBitMask = hasMasks ? surface->rBitMask : 0x00FF0000;
            desc.ddpfPixelFormat.dwGBitMask = hasMasks ? surface->gBitMask : 0x0000FF00;
            desc.ddpfPixelFormat.dwBBitMask = hasMasks ? surface->bBitMask : 0x000000FF;
        }
        if (surface->aBitMask && (surface->bpp == 16 || surface->bpp == 32)) {
            desc.ddpfPixelFormat.dwFlags |= 0x00000001; // DDPF_ALPHAPIXELS
            desc.ddpfPixelFormat.dwRGBAlphaBitMask = surface->aBitMask;
        }
    }
    if (surface->bumpFormat) { // du/dv/luminance masks share the RGB mask fields
        desc.ddpfPixelFormat.dwFlags = surface->bumpFormat;
        desc.ddpfPixelFormat.dwRBitMask = surface->rBitMask;
        desc.ddpfPixelFormat.dwGBitMask = surface->gBitMask;
        desc.ddpfPixelFormat.dwBBitMask = surface->bBitMask;
        desc.ddpfPixelFormat.dwRGBAlphaBitMask = 0;
    }

    if (surface->yuvFourCC) {
        desc.ddpfPixelFormat = {};
        desc.ddpfPixelFormat.dwSize = sizeof(desc.ddpfPixelFormat);
        desc.ddpfPixelFormat.dwFlags = 0x00000004; // DDPF_FOURCC
        desc.ddpfPixelFormat.dwFourCC = surface->yuvFourCC;
    }
    if (surface->fourCC) {
        // Compressed: dwLinearSize in the lPitch slot, DDSD_LINEARSIZE instead of DDSD_PITCH.
        desc.dwFlags = (desc.dwFlags & ~0x00000008u) | 0x00080000u;
        // The caller's memory has no size the surface knows: ~0 (Windows).
        desc.lPitch = surface->userMemory ? -1 : (int32_t)DxtLinearSize(surface->fourCC, surface->width, surface->height);
        desc.ddpfPixelFormat = {};
        desc.ddpfPixelFormat.dwSize = sizeof(desc.ddpfPixelFormat);
        desc.ddpfPixelFormat.dwFlags = 0x00000004; // DDPF_FOURCC
        desc.ddpfPixelFormat.dwFourCC = surface->fourCC;
    }

    desc.ddsCaps = surface->ddsCaps; // Return stored surface caps
    desc.ddsCaps2 = surface->ddsCaps2;
    // dwMipMapCount shares the dwRefreshRate slot.
    if (surface->ddsCaps & 0x00400000) { // DDSCAPS_MIPMAP
        desc.dwRefreshRate = surface->mipMapCount ? surface->mipMapCount : 1;
        desc.dwFlags |= 0x00020000; // DDSD_MIPMAPCOUNT
    }
    // Complex flip chain roots report the number of back buffers in the chain.
    if ((surface->ddsCaps & 0x00000018) == 0x00000018 && !(surface->ddsCaps & 0x00000004)) { // DDSCAPS_COMPLEX | DDSCAPS_FLIP, not BACKBUFFER
        uint32_t bbCount = 0;
        uint32_t cur = surface->backBufferAddr;
        for (int guard = 0; cur && guard < 64; ++guard) {
            ++bbCount;
            InternalSurface* next = GetSurface(cur);
            if (!next || next == surface) break;
            cur = next->backBufferAddr;
        }
        if (bbCount > 0) {
            desc.dwBackBufferCount = bbCount;
            desc.dwFlags |= 0x00000020; // DDSD_BACKBUFFERCOUNT
        }
    }

    // Colour keys that are set.
    if (surface->hasCKSrcBlt) {
        desc.dwCKSrcBltLow = surface->ckSrcBltLow;
        desc.dwCKSrcBltHigh = surface->ckSrcBltHigh;
        desc.dwFlags |= 0x00010000; // DDSD_CKSRCBLT
    }
    if (surface->hasCKDestBlt) {
        desc.dwCKDestBltLow = surface->ckDestBltLow;
        desc.dwCKDestBltHigh = surface->ckDestBltHigh;
        desc.dwFlags |= 0x00004000; // DDSD_CKDESTBLT
    }

    return 0; // DD_OK
}
int DDrawSurfaceInternal::SetColorKey(uint32_t guestSurfAddr, uint32_t dwFlags, void* lpDDColorKey) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) return 0x80004005;

    LOG_INFO << "[DDrawSurfaceInternal] SetColorKey surf=0x" << std::hex << guestSurfAddr
             << " flags=0x" << dwFlags
             << " key=0x" << (uint32_t)(uintptr_t)lpDDColorKey
             << " bpp=" << std::dec << surface->bpp
             << " primary=" << surface->isPrimary
             << std::endl;

    // DDCKEY_SRCBLT = 0x00000008, DDCKEY_DESTBLT = 0x00000002
    constexpr uint32_t DDCKEY_SRCBLT = 0x00000008;
    constexpr uint32_t DDCKEY_DESTBLT = 0x00000002;
    bool isSrcBlt = (dwFlags & DDCKEY_SRCBLT) != 0;
    bool isDestBlt = (dwFlags & DDCKEY_DESTBLT) != 0;

    // DDCKEY_DESTBLT: store separate dest color key on the surface
    if (isDestBlt) {
        if (!lpDDColorKey) {
            surface->hasCKDestBlt = false;
            surface->ckDestBltLow = 0;
            surface->ckDestBltHigh = 0;
            LOG_INFO << "[DDrawSurfaceInternal] SetColorKey cleared DestBlt for 0x"
                     << std::hex << guestSurfAddr << std::dec << std::endl;
        } else if (s_engine) {
            uint8_t* val = s_engine->GetPointer((uint32_t)(uintptr_t)lpDDColorKey);
            if (val) {
                surface->ckDestBltLow = *(uint32_t*)(val + 0);
                surface->ckDestBltHigh = *(uint32_t*)(val + 4);
                surface->hasCKDestBlt = true;
                LOG_INFO << "[DDrawSurfaceInternal] SetColorKey (DestBlt) for 0x" << std::hex << guestSurfAddr
                          << ": Low=" << surface->ckDestBltLow << " High=" << surface->ckDestBltHigh << std::dec << std::endl;
            }
        }
    }

    // Some legacy 8-bit titles call SetColorKey with zero/unknown flags and
    // still expect the supplied key to act as a source-blit transparency key.
    if (!isSrcBlt && !isDestBlt && surface->bpp == 8 && lpDDColorKey != nullptr) {
        isSrcBlt = true;
        LOG_INFO << "[DDrawSurfaceInternal] SetColorKey treating zero/unknown flags as SrcBlt for 8bpp surface" << std::endl;
    }

    if (isSrcBlt) {
        if (!lpDDColorKey) {
            surface->hasCKSrcBlt = false;
            surface->ckSrcBltLow = 0;
            surface->ckSrcBltHigh = 0;
            LOG_INFO << "[DDrawSurfaceInternal] SetColorKey cleared SrcBlt for 0x"
                     << std::hex << guestSurfAddr << std::dec << std::endl;
        } else if (s_engine) {
            uint8_t* val = s_engine->GetPointer((uint32_t)(uintptr_t)lpDDColorKey);
            if (val) {
                surface->ckSrcBltLow = *(uint32_t*)(val + 0);
                surface->ckSrcBltHigh = *(uint32_t*)(val + 4);
                surface->hasCKSrcBlt = true;
                LOG_INFO << "[DDrawSurfaceInternal] SetColorKey (SrcBlt) for 0x" << std::hex << guestSurfAddr
                          << ": Low=" << surface->ckSrcBltLow << " High=" << surface->ckSrcBltHigh << std::dec << std::endl;
            }
        }
    } else {
        LOG_INFO << "[DDrawSurfaceInternal] SetColorKey ignored unsupported flags=0x"
                 << std::hex << dwFlags << std::dec << std::endl;
    }

    return 0; // DD_OK
}
int DDrawSurfaceInternal::GetDC(uint32_t guestSurfAddr, void** lphDC) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    InternalSurface* surface = GetSurface(guestSurfAddr);
    D3DInternal::OnRenderTargetAccess(guestSurfAddr);
    if (!surface) {
        if (lphDC && DDraw::Host::GetEngine()) DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lphDC, 0);
        return 0x80004005;
    }
    // Lost surface check
    if (surface->isLost) {
        LOG_INFO << "[DDrawSurfaceInternal] GetDC FAILED: surface is lost" << std::endl;
        if (lphDC && DDraw::Host::GetEngine()) DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lphDC, 0);
        return DDERR_SURFACELOST;
    }
    if (surface->activeDC != 0) {
        return DDERR_DCALREADYCREATED;
    }
    const bool unsupportedDC = surface->fourCC || surface->yuvFourCC || surface->bumpFormat ||
                               (surface->ddsCaps & 0x00020000 /*DDSCAPS_ZBUFFER*/) ||
                               (surface->bpp == 8 && (surface->rBitMask || surface->gBitMask || surface->bBitMask)) ||
                               (surface->bpp == 16 && surface->gBitMask == 0 && surface->bBitMask == 0);
    if (unsupportedDC) {
        if (lphDC && DDraw::Host::GetEngine()) DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lphDC, 0);
        return DDERR_CANTCREATEDC;
    }
    void* hdc = Gdi32::CreateDirectDrawSurfaceDC(guestSurfAddr, surface->lastDC);
    if (hdc) {
        surface->activeDC = (uint32_t)(uintptr_t)hdc;
        surface->lastDC = surface->activeDC;
    }
    if (lphDC && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)lphDC, (uint32_t)(uintptr_t)hdc);
    }
    LOG_INFO << "[DDrawSurfaceInternal] GetDC surf=0x" << std::hex << guestSurfAddr
             << " -> dc=0x" << (uint32_t)(uintptr_t)hdc << std::dec << std::endl;
    return hdc ? 0 : 0x80004005;
}

int DDrawSurfaceInternal::ReleaseDC(uint32_t guestSurfAddr, void* hDC) {
    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) return 0x80004005;
    if (surface->activeDC == 0 || (uint32_t)(uintptr_t)hDC != surface->activeDC) {
        return DDERR_NODC;
    }
    surface->activeDC = 0;
    Gdi32::DestroyDirectDrawSurfaceDC(hDC);
    surface->uniquenessValue++;
    LOG_INFO << "[DDrawSurfaceInternal] ReleaseDC surf=0x" << std::hex << guestSurfAddr
             << " dc=0x" << (uint32_t)(uintptr_t)hDC << std::dec << std::endl;
    return 0; // DD_OK
}

// The attached surface (no reference taken: the COM wrappers return the
// caller's version of it and AddRef that).
int DDrawSurfaceInternal::GetAttachedSurface(uint32_t self, uint32_t capsAddr, uint32_t& attachedAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());

    InternalSurface* surface = GetSurface(self);
    if (!surface) {
        LOG_INFO << "[DDrawSurfaceInternal] GetAttachedSurface: surface not found" << std::endl;
        return 0x80004005; // E_FAIL
    }
    if (surface->isLost) { // test_lost_device
        attachedAddr = 0;
        return DDERR_SURFACELOST;
    }

    uint32_t requestedCaps = 0;
    if (capsAddr != 0 && s_engine) {
        requestedCaps = s_engine->Read32(capsAddr);
    }

    // Cube map faces hang off the root (+X): asked for by their DDSCAPS2 face
    // bit (DDSCAPS2 has dwCaps2 after dwCaps; only cube roots read it).
    if (surface->cubeFaces[1] && capsAddr && s_engine) {
        const uint32_t caps2 = s_engine->Read32(capsAddr + 4);
        if (caps2 & kDDSCAPS2_CUBEMAP_ALLFACES) {
            attachedAddr = 0;
            for (int i = 1; i < 6; ++i) {
                if (caps2 & (kDDSCAPS2_CUBEMAP_POSITIVEX << i)) { attachedAddr = surface->cubeFaces[i]; break; }
            }
            if (!attachedAddr) return DDERR_NOTFOUND;
            return DD_OK;
        }
    }

    constexpr uint32_t kDDSCAPS_ZBUFFER = 0x00020000;
    if ((requestedCaps & kDDSCAPS_ZBUFFER) && surface->zBufferAddr != 0) {
        attachedAddr = surface->zBufferAddr;
        return 0; // DD_OK
    }

    // Check if this surface has a back buffer attached
    if (surface->backBufferAddr != 0) {
        InternalSurface* attachedSurface = GetSurface(surface->backBufferAddr);
        uint32_t attachedCaps = attachedSurface ? attachedSurface->ddsCaps : 0;
        LOG_INFO << "[DDrawSurfaceInternal] GetAttachedSurface self=0x" << std::hex << self
                  << " requestedCaps=0x" << requestedCaps
                  << " candidate=0x" << surface->backBufferAddr
                  << " candidateCaps=0x" << attachedCaps << std::dec << std::endl;
        if (attachedSurface && (requestedCaps == 0 || (attachedCaps & requestedCaps) == requestedCaps)) {
            attachedAddr = surface->backBufferAddr;
            LOG_INFO << "[DDrawSurfaceInternal] GetAttachedSurface: returning back buffer 0x"
                      << std::hex << attachedAddr << std::dec << std::endl;
            return 0; // DD_OK
        }

        LOG_INFO << "[DDrawSurfaceInternal] GetAttachedSurface: candidate caps mismatch" << std::endl;
        attachedAddr = 0;
        return DDERR_NOTFOUND;
    }

    if (requestedCaps == 0 && surface->zBufferAddr != 0) {
        attachedAddr = surface->zBufferAddr;
        return 0; // DD_OK
    }

    // The last back buffer of a flip chain is attached to the head buffer: the
    // chain is circular (ddraw tests, test_flip / test_surface_attachment).
    const uint32_t selfBase = surface->guestObjAddr;
    if (surface->isBackBuffer) {
        for (const auto& kv : s_surfaces) {
            if (!(kv.second.ddsCaps & 0x00000010) || kv.second.backBufferAddr == 0 || kv.second.isBackBuffer) continue; // chain head
            uint32_t addr = kv.second.backBufferAddr;
            for (int guard = 0; addr && guard < 64; ++guard) {
                InternalSurface* s2 = GetSurface(addr);
                if (!s2) break;
                if (addr == selfBase || s2 == surface) {
                    if (s2->backBufferAddr == 0 &&
                        (requestedCaps == 0 || (kv.second.ddsCaps & requestedCaps) == requestedCaps)) {
                        attachedAddr = kv.first;
                        return DD_OK;
                    }
                    break;
                }
                addr = s2->backBufferAddr;
            }
        }
    }

    // No attached surface found
    LOG_INFO << "[DDrawSurfaceInternal] GetAttachedSurface: no back buffer attached (requestedCaps=0x"
              << std::hex << requestedCaps << ")" << std::dec << std::endl;
    attachedAddr = 0;
    return DDERR_NOTFOUND;
}
namespace {

constexpr uint32_t kAttachCapsBackBuffer = 0x00000004;
constexpr uint32_t kAttachCapsFlip = 0x00000010;
constexpr uint32_t kAttachCapsFrontBuffer = 0x00000020;
constexpr uint32_t kAttachCapsTexture = 0x00001000;
constexpr uint32_t kAttachCapsSystemMemory = 0x00000800;
constexpr uint32_t kAttachCapsZBuffer = 0x00020000;
constexpr uint32_t kAttachCapsMipMap = 0x00400000;

uint32_t FindFlipPredecessor(uint32_t targetBase) {
    for (const auto& kv : DDrawSurfaceInternal::GetSurfaces()) {
        if (kv.second.backBufferAddr == targetBase) return kv.first;
    }
    return 0;
}

bool IsFlipAncestor(uint32_t candidateAncestor, uint32_t node) {
    uint32_t cur = candidateAncestor;
    for (int guard = 0; cur && guard < 64; ++guard) {
        InternalSurface* s = DDrawSurfaceInternal::GetSurface(cur);
        if (!s) break;
        if (s->backBufferAddr == node) return true;
        cur = s->backBufferAddr;
    }
    return false;
}

void UpdateFlipChainCaps(uint32_t anyNode) {
    uint32_t headAddr = anyNode;
    for (int guard = 0; guard < 64; ++guard) {
        uint32_t prev = FindFlipPredecessor(headAddr);
        if (!prev) break;
        headAddr = prev;
    }

    InternalSurface* head = DDrawSurfaceInternal::GetSurface(headAddr);
    if (!head) return;

    head->isBackBuffer = false;
    if (head->backBufferAddr == 0) {
        head->ddsCaps &= ~(kAttachCapsFlip | kAttachCapsFrontBuffer);
        if (!head->createdAsBackBuffer) head->ddsCaps &= ~kAttachCapsBackBuffer;
        return;
    }

    head->ddsCaps |= kAttachCapsFlip;
    if (!head->createdAsBackBuffer) head->ddsCaps |= kAttachCapsFrontBuffer;

    uint32_t cur = head->backBufferAddr;
    for (int idx = 0; cur && idx < 64; ++idx) {
        InternalSurface* s = DDrawSurfaceInternal::GetSurface(cur);
        if (!s) break;
        s->isBackBuffer = true;
        s->ddsCaps |= kAttachCapsFlip;
        if (idx == 0 && !(s->ddsCaps & kAttachCapsFrontBuffer)) {
            s->ddsCaps |= kAttachCapsBackBuffer;
        }
        cur = s->backBufferAddr;
    }
}

} // namespace

int DDrawSurfaceInternal::AddAttachedSurface(uint32_t self, uint32_t attached, int version) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());

    InternalSurface* surface = GetSurface(self);
    if (!surface) {
        LOG_INFO << "[DDrawSurfaceInternal] AddAttachedSurface: parent surface 0x" << std::hex << self << " not found" << std::dec << std::endl;
        return DDERR_INVALIDOBJECT;
    }

    InternalSurface* attachedSurface = GetSurface(attached);
    if (!attachedSurface) {
        LOG_INFO << "[DDrawSurfaceInternal] AddAttachedSurface: attached surface 0x" << std::hex << attached << " not found" << std::dec << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    const uint32_t selfBase = surface->guestObjAddr;
    const uint32_t attachedBase = attachedSurface->guestObjAddr;
    if (selfBase == attachedBase) return DDERR_CANNOTATTACHSURFACE;

    // DirectDraw 7 only permits attaching Z-buffers.
    if (version == 7 && !(attachedSurface->ddsCaps & kAttachCapsZBuffer)) {
        return DDERR_CANNOTATTACHSURFACE;
    }

    // A Z-buffer attached to a render target is not part of the flip chain.
    // Revenant (D3D mode) attaches its 16-bit Z-buffer to the back buffer; treating
    // it as a back buffer displayed depth values as colour and hid it from D3D.
    if (attachedSurface->ddsCaps & kAttachCapsZBuffer) {
        if (surface->zBufferAddr == attachedBase) {
            return (surface->zBufferIface == attached) ? DDERR_SURFACEALREADYATTACHED : DDERR_CANNOTATTACHSURFACE;
        }
        if (surface->zBufferAddr != 0 || (surface->ddsCaps & kAttachCapsZBuffer)) {
            return DDERR_CANNOTATTACHSURFACE;
        }
        if (surface->width != attachedSurface->width || surface->height != attachedSurface->height) {
            return DDERR_CANNOTATTACHSURFACE;
        }
        surface->zBufferAddr = attachedBase;
        surface->zBufferIface = attached;
        SurfaceAddRef(attached);
        LOG_INFO << "[DDrawSurfaceInternal] AddAttachedSurface: z-buffer 0x" << std::hex << attachedBase
                 << " attached to 0x" << selfBase << std::dec << std::endl;
        return DD_OK;
    }

    if (surface->width != attachedSurface->width || surface->height != attachedSurface->height) {
        return DDERR_CANNOTATTACHSURFACE;
    }
    if ((surface->ddsCaps & (kAttachCapsTexture | kAttachCapsMipMap | kAttachCapsZBuffer)) ||
        (attachedSurface->ddsCaps & (kAttachCapsTexture | kAttachCapsMipMap))) {
        return DDERR_CANNOTATTACHSURFACE;
    }
    if ((surface->ddsCaps & kAttachCapsSystemMemory) != (attachedSurface->ddsCaps & kAttachCapsSystemMemory)) {
        return DDERR_CANNOTATTACHSURFACE;
    }

    if (surface->backBufferAddr == attachedBase || attachedSurface->backBufferAddr == selfBase) {
        return DDERR_SURFACEALREADYATTACHED;
    }
    if (attachedSurface->backBufferAddr != 0 || attachedSurface->complexRoot != 0 || FindFlipPredecessor(attachedBase) != 0) {
        return DDERR_CANNOTATTACHSURFACE;
    }

    attachedSurface->backBufferAddr = surface->backBufferAddr;
    surface->backBufferAddr = attachedBase;
    attachedSurface->attachedBackBufferIface = attached;
    SurfaceAddRef(attached);
    UpdateFlipChainCaps(selfBase);

    LOG_INFO << "[DDrawSurfaceInternal] AddAttachedSurface: attached 0x" << std::hex << attachedBase
              << " to parent 0x" << selfBase
              << " attachedCaps=0x" << attachedSurface->ddsCaps << std::dec << std::endl;
    return DD_OK;
}
int DDrawSurfaceInternal::DeleteAttachedSurface(uint32_t self, uint32_t attached) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());

    InternalSurface* surface = GetSurface(self);
    if (!surface) {
        LOG_INFO << "[DDrawSurfaceInternal] DeleteAttachedSurface: parent surface 0x" << std::hex << self << " not found" << std::dec << std::endl;
        return DDERR_INVALIDOBJECT;
    }

    const uint32_t selfBase = surface->guestObjAddr;
    if (attached == 0) {
        bool detachedAny = false;
        if (surface->zBufferAddr != 0) {
            const uint32_t zIface = surface->zBufferIface;
            surface->zBufferAddr = 0;
            surface->zBufferIface = 0;
            if (zIface) SurfaceRelease(zIface);
            detachedAny = true;
        }
        if (surface->backBufferAddr != 0) {
            InternalSurface* attachedSurface = GetSurface(surface->backBufferAddr);
            if (attachedSurface && attachedSurface->complexRoot == 0) {
                const uint32_t attachedBase = attachedSurface->guestObjAddr;
                const uint32_t bIface = attachedSurface->attachedBackBufferIface;
                surface->backBufferAddr = attachedSurface->backBufferAddr;
                attachedSurface->backBufferAddr = 0;
                attachedSurface->attachedBackBufferIface = 0;
                UpdateFlipChainCaps(selfBase);
                UpdateFlipChainCaps(attachedBase);
                if (bIface) SurfaceRelease(bIface);
                detachedAny = true;
            }
        }
        return detachedAny ? DD_OK : DDERR_SURFACENOTATTACHED;
    }

    InternalSurface* attachedSurface = GetSurface(attached);
    if (!attachedSurface) {
        return DDERR_SURFACENOTATTACHED;
    }
    const uint32_t attachedBase = attachedSurface->guestObjAddr;
    if (selfBase == attachedBase) {
        return DDERR_SURFACENOTATTACHED;
    }

    if (surface->zBufferAddr == attachedBase) {
        if (surface->zBufferIface != attached) {
            return DDERR_SURFACENOTATTACHED;
        }
        surface->zBufferAddr = 0;
        surface->zBufferIface = 0;
        SurfaceRelease(attached);
        return DD_OK;
    }

    if (surface->backBufferAddr == attachedBase) {
        if (attachedSurface->complexRoot != 0) {
            return DDERR_CANNOTDETACHSURFACE;
        }
        if (attachedSurface->attachedBackBufferIface != attached) {
            return DDERR_SURFACENOTATTACHED;
        }
        const uint32_t next = attachedSurface->backBufferAddr;
        attachedSurface->backBufferAddr = 0;
        attachedSurface->attachedBackBufferIface = 0;
        surface->backBufferAddr = next;
        UpdateFlipChainCaps(selfBase);
        UpdateFlipChainCaps(attachedBase);
        SurfaceRelease(attached);
        LOG_INFO << "[DDrawSurfaceInternal] DeleteAttachedSurface: detached 0x" << std::hex
                 << attachedBase << " from parent 0x" << selfBase << std::dec << std::endl;
        return DD_OK;
    }

    if (attachedSurface->zBufferAddr == selfBase || IsFlipAncestor(attachedBase, selfBase)) {
        return DDERR_CANNOTDETACHSURFACE;
    }

    return DDERR_SURFACENOTATTACHED;
}

int DDrawSurfaceInternal::DuplicateSurface(uint32_t srcSurfAddr, uint32_t& newSurfAddr) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());

    InternalSurface* src = GetSurface(srcSurfAddr);
    if (!src) {
        LOG_INFO << "[DDrawSurfaceInternal] DuplicateSurface: source 0x" << std::hex << srcSurfAddr << " not found" << std::dec << std::endl;
        return 0x80004005;
    }

    // Allocate guest memory for the new surface's pixel buffer
    uint32_t bufSize = (uint32_t)src->pitch * src->height;
    uint32_t newGuestBuf = ::guest::alloc(bufSize + 4096);
    if (!newGuestBuf) {
        LOG_INFO << "[DDrawSurfaceInternal] DuplicateSurface: alloc failed" << std::endl;
        return 0x80004005;
    }

    // Copy pixel data from source to new buffer
    uint8_t* srcPtr = s_engine ? s_engine->GetPointer(src->guestBufferAddr) : nullptr;
    uint8_t* dstPtr = s_engine ? s_engine->GetPointer(newGuestBuf) : nullptr;
    if (srcPtr && dstPtr) {
        std::memcpy(dstPtr, srcPtr, bufSize);
    }

    // Build the new surface
    InternalSurface dup;
    dup.width = src->width;
    dup.height = src->height;
    dup.bpp = src->bpp;
    dup.pitch = src->pitch;
    dup.guestBufferAddr = newGuestBuf;
    dup.ddsCaps = src->ddsCaps;
    dup.rBitMask = src->rBitMask;
    dup.gBitMask = src->gBitMask;
    dup.bBitMask = src->bBitMask;
    dup.aBitMask = src->aBitMask;
    dup.hasCKSrcBlt = src->hasCKSrcBlt;
    dup.ckSrcBltLow = src->ckSrcBltLow;
    dup.ckSrcBltHigh = src->ckSrcBltHigh;
    dup.hasCKDestBlt = src->hasCKDestBlt;
    dup.ckDestBltLow = src->ckDestBltLow;
    dup.ckDestBltHigh = src->ckDestBltHigh;
    dup.isPrimary = false;
    dup.isBackBuffer = false;

    // Allocate guest object address and register
    uint32_t dupObjAddr = ::guest::alloc(4);
    RegisterSurface(dupObjAddr, dup);

    newSurfAddr = dupObjAddr;
    LOG_INFO << "[DDrawSurfaceInternal] DuplicateSurface: src=0x" << std::hex << srcSurfAddr
             << " -> dup=0x" << dupObjAddr << std::dec
             << " " << dup.width << "x" << dup.height << "@" << dup.bpp
             << " buf=0x" << newGuestBuf << std::endl;
    return 0; // DD_OK
}

// SetSurfaceDesc points a system memory surface at the caller's memory and may
// change its size, pitch and format with it; everything else is refused, in
// Windows' order (ddraw2/4/7 test_set_surface_desc).
int DDrawSurfaceInternal::SetSurfaceDesc(uint32_t guestSurfAddr, uint32_t guestDescAddr, int version, uint32_t dwFlags) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());

    InternalSurface* surface = GetSurface(guestSurfAddr);
    if (!surface) {
        LOG_INFO << "[DDrawSurfaceInternal] SetSurfaceDesc: surface 0x" << std::hex << guestSurfAddr << " not found" << std::dec << std::endl;
        return 0x80004005;
    }
    if (!guestDescAddr || !s_engine || dwFlags) return DDERR_INVALIDPARAMS;

    constexpr uint32_t kCaps = 0x1, kHeight = 0x2, kWidth = 0x4, kPitch = 0x8, kLpSurface = 0x800, kPixelFormat = 0x1000;
    // Only system memory surfaces, not the primary nor managed textures.
    if (!(surface->ddsCaps & 0x00000800u) || (surface->ddsCaps & 0x00000200u) ||
        (surface->ddsCaps2 & (0x00000010u | 0x00020000u)))
        return DDERR_INVALIDSURFACETYPE;

    const uint32_t rawFlags = s_engine->Read32(guestDescAddr + 4);
    InternalSurfaceDesc newDesc{};
    ReadSurfaceDescFromGuest(guestDescAddr, newDesc, version);
    LOG_INFO << "[DDrawSurfaceInternal] SetSurfaceDesc surf=0x" << std::hex << guestSurfAddr
             << " flags=0x" << rawFlags << std::dec << std::endl;

    if (rawFlags & ~(kCaps | kHeight | kWidth | kPitch | kLpSurface | kPixelFormat)) return DDERR_INVALIDPARAMS;
    const uint32_t lpSurface = s_engine->Read32(guestDescAddr + 36);
    if (!(rawFlags & kLpSurface) || !lpSurface) return DDERR_INVALIDPARAMS;
    // Caps of 0 are accepted and ignored (DDSCAPS2 too).
    if ((rawFlags & kCaps) && s_engine->Read32(guestDescAddr + 104 /* ddsCaps.dwCaps */)) return DDERR_INVALIDCAPS;
    // Width and pitch only together, both non-zero, the pitch DWORD-aligned.
    const uint32_t width = s_engine->Read32(guestDescAddr + 12);
    const int32_t pitch = (int32_t)s_engine->Read32(guestDescAddr + 16);
    const uint32_t height = s_engine->Read32(guestDescAddr + 8);
    if (!!(rawFlags & kWidth) != !!(rawFlags & kPitch)) return DDERR_INVALIDPARAMS;
    if ((rawFlags & kWidth) && (!width || pitch <= 0 || (pitch & 3))) return DDERR_INVALIDPARAMS;
    if ((rawFlags & kHeight) && !height) return DDERR_INVALIDPARAMS;
    uint32_t bpp = surface->bpp;
    if (rawFlags & kPixelFormat) {
        const auto& pf = newDesc.ddpfPixelFormat;
        if (!(pf.dwFlags & 0x40 /*DDPF_RGB*/) && !(pf.dwFlags & 0x20 /*PALETTEINDEXED8*/)) return DDERR_INVALIDPIXELFORMAT;
        bpp = (pf.dwFlags & 0x20) ? 8u : pf.dwRGBBitCount;
        if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return DDERR_INVALIDPIXELFORMAT;
    }

    if (rawFlags & kWidth) { surface->width = width; surface->pitch = (uint32_t)pitch; }
    if (rawFlags & kHeight) surface->height = height;
    if (rawFlags & kPixelFormat) {
        const auto& pf = newDesc.ddpfPixelFormat;
        surface->bpp = bpp;
        surface->rBitMask = (pf.dwFlags & 0x40) ? pf.dwRBitMask : 0;
        surface->gBitMask = (pf.dwFlags & 0x40) ? pf.dwGBitMask : 0;
        surface->bBitMask = (pf.dwFlags & 0x40) ? pf.dwBBitMask : 0;
        surface->aBitMask = (pf.dwFlags & 0x01) ? pf.dwRGBAlphaBitMask : 0;
        if (!(rawFlags & kWidth)) surface->pitch = (surface->width * BytesPerPixelForBpp(bpp) + 3) & ~3u;
    }
    // The surface now uses the caller's memory. NHL 99's Thrash driver points a
    // system-memory surface at its own texels, then Loads it into the device texture.
    surface->guestBufferAddr = lpSurface;
    surface->userMemory = true;
    if (surface->pixels.size() < (size_t)surface->pitch * surface->height)
        surface->pixels.resize((size_t)surface->pitch * surface->height);
    surface->rgbaCachedPixels.clear();
    surface->uniquenessValue++;

    LOG_INFO << "[DDrawSurfaceInternal] SetSurfaceDesc: " << surface->width << "x" << surface->height
             << "@" << surface->bpp << " pitch=" << surface->pitch << std::endl;
    return DD_OK;
}

// The surfaces attached directly to this one: the next flip-chain buffer or
// mip level, a z-buffer, and a cube root's other faces. Each is passed as the
// caller's interface version, AddRef'd (the callback releases it).
int DDrawSurfaceInternal::EnumAttachedSurfaces(uint32_t self, uint32_t lpContext, uint32_t lpCallback, int version) {
    std::vector<uint32_t> attached;
    {
        std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
        InternalSurface* surface = GetSurface(self);
        if (!surface || !s_engine) return DDERR_INVALIDOBJECT;
        if (!lpCallback) return DDERR_INVALIDPARAMS;
        for (int i = 5; i >= 1; --i)
            if (surface->cubeFaces[i]) attached.push_back(surface->cubeFaces[i]);
        if (surface->backBufferAddr) attached.push_back(surface->backBufferAddr);
        if (surface->zBufferAddr) attached.push_back(surface->zBufferAddr);
    }
    const uint32_t descSize = (version >= 4) ? 124 : 108;
    const uint32_t tmpDesc = ::guest::alloc(descSize);
    for (uint32_t addr : attached) {
        InternalSurfaceDesc desc{};
        if (GetSurfaceDesc(addr, desc) != DD_OK) continue;
        WriteSurfaceDescToGuest(tmpDesc, desc, version >= 4 ? 4 : 1);
        const uint32_t iface = InterfaceFor(addr, version);
        SurfaceAddRef(iface);
        if (s_engine->InvokeGuest(lpCallback, {iface, tmpDesc, lpContext}) == 0) break; // DDENUMRET_CANCEL
    }
    return DD_OK;
}
int DDrawSurfaceInternal::EnumSurfaces(uint32_t ddraw, uint32_t dwFlags, uint32_t guestDescAddr, uint32_t lpContext, uint32_t lpCallback, int version) {
    std::lock_guard<std::recursive_mutex> lock(DDrawInternal::GetMutex());
    if (!s_engine || !lpCallback) return DDERR_INVALIDPARAMS;

    constexpr uint32_t kALL = 0x1, kMATCH = 0x2, kNOMATCH = 0x4, kCANBECREATED = 0x8, kDOESEXIST = 0x10;
    const uint32_t matchFlags = dwFlags & (kALL | kMATCH | kNOMATCH);
    const uint32_t descSize = (version >= 4) ? 124 : 108;

    InternalSurfaceDesc matchDesc{};
    std::memset(&matchDesc, 0, sizeof(matchDesc));
    if (guestDescAddr) ReadSurfaceDescFromGuest(guestDescAddr, matchDesc, version);

    // Surfaces that could be created: needs MATCH (alone) and a description.
    // The callback gets a NULL surface and the description filled in.
    if (dwFlags & kCANBECREATED) {
        if (matchFlags != kMATCH || !guestDescAddr) return DDERR_INVALIDPARAMS;
        // TODO: without DDSD_WIDTH/HEIGHT Windows reports one surface per
        // display mode; only the explicit size is reported for now.
        if ((matchDesc.dwFlags & 0x6) != 0x6) return DD_OK;
        InternalSurfaceDesc mode{};
        std::memset(&mode, 0, sizeof(mode));
        DDrawInternal::GetDisplayMode(mode);
        InternalSurfaceDesc desc = matchDesc;
        desc.dwSize = descSize;
        desc.dwFlags |= 0x1 | 0x2 | 0x4 | 0x8 | 0x1000; // CAPS|HEIGHT|WIDTH|PITCH|PIXELFORMAT
        if (!(matchDesc.dwFlags & 0x1000)) desc.ddpfPixelFormat = mode.ddpfPixelFormat;
        desc.lPitch = (int32_t)(desc.dwWidth * BytesPerPixelForBpp(desc.ddpfPixelFormat.dwRGBBitCount));
        const uint32_t tmpGuestDesc = ::guest::alloc(descSize);
        WriteSurfaceDescToGuest(tmpGuestDesc, desc, version);
        s_engine->InvokeGuest(lpCallback, {0u, tmpGuestDesc, lpContext});
        return DD_OK;
    }

    if (!(dwFlags & kDOESEXIST)) return DDERR_INVALIDPARAMS;

    // Only this DirectDraw object's surfaces. The callback owns a reference to
    // each surface it is given.
    auto matches = [&](const InternalSurface& surf) {
        if ((matchDesc.dwFlags & 0x4) && matchDesc.dwWidth != surf.width) return false;
        if ((matchDesc.dwFlags & 0x2) && matchDesc.dwHeight != surf.height) return false;
        if ((matchDesc.dwFlags & 0x1000) && matchDesc.ddpfPixelFormat.dwRGBBitCount &&
            matchDesc.ddpfPixelFormat.dwRGBBitCount != surf.bpp) return false;
        if ((matchDesc.dwFlags & 0x1) && (surf.ddsCaps & matchDesc.ddsCaps) != matchDesc.ddsCaps) return false;
        return true;
    };
    std::vector<uint32_t> list;
    for (const auto& pair : GetSurfaces()) {
        if (pair.second.released) continue;
        if (ddraw && DirectDrawRoot(pair.second.parentDDAddr) != DirectDrawRoot(ddraw)) continue;
        if (guestDescAddr && !(matchFlags & kALL) && matches(pair.second) == ((matchFlags & kNOMATCH) != 0)) continue;
        list.push_back(pair.first);
    }
    LOG_INFO << "[DDrawSurfaceInternal] EnumSurfaces ddraw=0x" << std::hex << ddraw << " flags=0x" << dwFlags
             << std::dec << " count=" << list.size() << std::endl;

    const uint32_t tmpGuestDesc = ::guest::alloc(descSize);
    for (uint32_t addr : list) {
        InternalSurfaceDesc desc{};
        std::memset(&desc, 0, sizeof(desc));
        if (GetSurfaceDesc(addr, desc) != DD_OK) continue;
        desc.dwSize = descSize;
        WriteSurfaceDescToGuest(tmpGuestDesc, desc, version);
        // The caller's surface version (IDirectDraw/2 enumerate IDirectDrawSurface).
        const uint32_t iface = InterfaceFor(addr, version >= 7 ? 7 : version >= 4 ? 4 : 1);
        SurfaceAddRef(iface);
        if (s_engine->InvokeGuest(lpCallback, {iface, tmpGuestDesc, lpContext}) == 0) break; // DDENUMRET_CANCEL
    }
    return DD_OK;
}

int DDrawSurfaceInternal::GetBltStatus(uint32_t guestSurfAddr, uint32_t dwFlags) {
    DDrawInternal::ServiceHostEvents();
    // Current implementation is synchronous, so blit is always finished/ready.
    // DD_OK = 0
    return 0;
}
int DDrawSurfaceInternal::GetFlipStatus(uint32_t guestSurfAddr, uint32_t dwFlags) {
    DDrawInternal::ServiceHostEvents();
    // Current implementation is synchronous, so flip is always finished/ready.
    // DD_OK = 0
    return 0;
}
int DDrawSurfaceInternal::LockToGuest(uint32_t self, void* lpDestRect, uint32_t descAddr, uint32_t dwFlags) {
    if (!s_engine || !descAddr || !s_engine->GetPointer(descAddr)) return DDERR_INVALIDPARAMS;
    const uint32_t size = s_engine->Read32(descAddr);
    InternalSurface* surf = GetSurface(self);
    // DirectDraw 7 only: textures outside video memory (system memory or
    // managed) take any dwSize.
    constexpr uint32_t kTEXTURE = 0x00001000;
    constexpr uint32_t kManaged = 0x00000010 | 0x00020000; // DDSCAPS2_(D3D)TEXTUREMANAGE
    const bool ignoreSize = surf && surf->ddVersion == 7 && (surf->ddsCaps & kTEXTURE) &&
                            (!(surf->ddsCaps & kDDSCAPS_VIDEOMEMORY) || (surf->ddsCaps2 & kManaged));
    if (size != 108 && size != 124 && !ignoreSize) return DDERR_INVALIDPARAMS;
    InternalSurfaceDesc desc{};
    const int res = Lock(self, desc, dwFlags, lpDestRect);
    if (res != DD_OK) {
        s_engine->Write32(descAddr + 36, 0); // lpSurface = NULL on failure
        return res;
    }
    // Arabian Nights locks an IDirectDrawSurface4 with dwSize=108: writing 124
    // bytes zeroed what it keeps right after the desc.
    WriteSurfaceDescToGuest(descAddr, desc, size >= 124 ? 4 : 1);
    s_engine->Write32(descAddr, size);
    return DD_OK;
}

int DDrawSurfaceInternal::GetSurfaceDescToGuest(uint32_t self, uint32_t descAddr, int version) {
    if (!s_engine || !descAddr || !s_engine->GetPointer(descAddr)) return DDERR_INVALIDPARAMS;
    if (s_engine->Read32(descAddr) != (version >= 4 ? 124u : 108u)) return DDERR_INVALIDPARAMS;
    InternalSurfaceDesc desc{};
    const int res = GetSurfaceDesc(self, desc);
    if (res == DD_OK) WriteSurfaceDescToGuest(descAddr, desc, version);
    return res;
}

int DDrawSurfaceInternal::GetDisplayModeToGuest(uint32_t descAddr, int version) {
    if (!s_engine || !descAddr || !s_engine->GetPointer(descAddr)) return DDERR_INVALIDPARAMS;
    const uint32_t size = s_engine->Read32(descAddr);
    if (size != 108 && size != 124) return DDERR_INVALIDPARAMS;
    InternalSurfaceDesc desc{};
    const int res = DDrawInternal::GetDisplayMode(desc);
    if (res != DD_OK) return res;
    WriteSurfaceDescToGuest(descAddr, desc, size >= 124 ? 4 : 1);
    s_engine->Write32(descAddr, version >= 4 ? 124 : 108);
    return DD_OK;
}

void DDrawSurfaceInternal::WriteSurfaceDescToGuest(uint32_t guestAddr, const InternalSurfaceDesc& desc, int version) {
    if (!s_engine || !guestAddr) return;
    uint8_t* ptr = s_engine->GetPointer(guestAddr);
    if (!ptr) return;

    uint32_t structSize = (version >= 4) ? 124 : 108;
    std::memset(ptr, 0, structSize);

    auto write32 = [&](uint32_t offset, uint32_t val) {
        *(uint32_t*)(ptr + offset) = val;
    };

    uint32_t outFlags = desc.dwFlags;
    uint32_t outUnion24 = desc.dwRefreshRate;
    if (desc.ddsCaps & 0x00020000) { // DDSCAPS_ZBUFFER
        if (version < 4) {
            outFlags = (outFlags & ~0x00001000u) | 0x00000040u; // -DDSD_PIXELFORMAT +DDSD_ZBUFFERBITDEPTH
            outUnion24 = desc.ddpfPixelFormat.dwRGBBitCount;
        } else {
            outFlags = (outFlags & ~0x00000040u) | 0x00001000u; // -DDSD_ZBUFFERBITDEPTH +DDSD_PIXELFORMAT
            outUnion24 = (desc.ddsCaps & 0x00400000) ? desc.dwRefreshRate : 0;
        }
    }

    write32(0, structSize);
    write32(4, outFlags);
    write32(8, desc.dwHeight);
    write32(12, desc.dwWidth);
    write32(16, desc.lPitch);
    write32(20, desc.dwBackBufferCount);
    write32(24, outUnion24);

    // lpSurface is at offset 36 (0x24) in ALL DDSURFACEDESC/DDSURFACEDESC2 versions.
    // Verified against Wine's include/ddraw.h: offset 0x24 = 36 decimal.
    write32(36, desc.lpSurface);

    // Colour keys (ddckCKDestBlt at 48, ddckCKSrcBlt at 64)
    if (desc.dwFlags & 0x00004000) { // DDSD_CKDESTBLT
        write32(48, desc.dwCKDestBltLow);
        write32(52, desc.dwCKDestBltHigh);
    }
    if (desc.dwFlags & 0x00010000) { // DDSD_CKSRCBLT
        write32(64, desc.dwCKSrcBltLow);
        write32(68, desc.dwCKSrcBltHigh);
    }

    // Pixel Format at 72
    DDrawInternal::MapPixelFormatToGuest(guestAddr + 72, desc.ddpfPixelFormat);

    // Caps at 104
    if (version >= 4) {
        // DDSCAPS2 is 16 bytes
        write32(104, desc.ddsCaps); // dwCaps
        write32(108, desc.ddsCaps2); // dwCaps2
    } else {
        // DDSCAPS is 4 bytes
        write32(104, desc.ddsCaps);
    }
}
void DDrawSurfaceInternal::ReadSurfaceDescFromGuest(uint32_t guestAddr, InternalSurfaceDesc& desc, int version) {
    if (!s_engine || !guestAddr) return;
    uint8_t* ptr = s_engine->GetPointer(guestAddr);
    if (!ptr) return;

    auto read32 = [&](uint32_t offset) -> uint32_t {
        return *(uint32_t*)(ptr + offset);
    };

    std::memset(&desc, 0, sizeof(desc));
    desc.dwSize = read32(0);
    desc.dwFlags = read32(4);

    if (desc.dwFlags & 0x00000002) desc.dwHeight = read32(8); // DDSD_HEIGHT
    if (desc.dwFlags & 0x00000004) desc.dwWidth = read32(12); // DDSD_WIDTH
    if (desc.dwFlags & 0x00000008) desc.lPitch = (int32_t)read32(16); // DDSD_PITCH
    if (desc.dwFlags & 0x00000020) desc.dwBackBufferCount = read32(20); // DDSD_BACKBUFFERCOUNT
    // dwRefreshRate shares its union slot with dwMipMapCount and dwZBufferBitDepth.
    if (desc.dwFlags & (0x00040000 | 0x00020000 | 0x00000040)) desc.dwRefreshRate = read32(24); // DDSD_REFRESHRATE | DDSD_MIPMAPCOUNT | DDSD_ZBUFFERBITDEPTH

    // lpSurface is at offset 36 in ALL versions (Wine: offset 0x24 = 36).
    if (desc.dwFlags & 0x00000800) desc.lpSurface = read32(36); // DDSD_LPSURFACE

    if (desc.dwFlags & 0x00010000) { // DDSD_CKSRCBLT
        desc.dwCKSrcBltLow = read32(64);
        desc.dwCKSrcBltHigh = read32(68);
    }

    if (desc.dwFlags & 0x00001000) { // DDSD_PIXELFORMAT
        uint8_t* pfPtr = ptr + 72;
        desc.ddpfPixelFormat.dwSize = *(uint32_t*)(pfPtr + 0);
        desc.ddpfPixelFormat.dwFlags = *(uint32_t*)(pfPtr + 4);
        desc.ddpfPixelFormat.dwFourCC = *(uint32_t*)(pfPtr + 8);
        desc.ddpfPixelFormat.dwRGBBitCount = *(uint32_t*)(pfPtr + 12);
        desc.ddpfPixelFormat.dwRBitMask = *(uint32_t*)(pfPtr + 16);
        desc.ddpfPixelFormat.dwGBitMask = *(uint32_t*)(pfPtr + 20);
        desc.ddpfPixelFormat.dwBBitMask = *(uint32_t*)(pfPtr + 24);
        desc.ddpfPixelFormat.dwRGBAlphaBitMask = *(uint32_t*)(pfPtr + 28);
    }

    desc.ddsCaps = read32(104);
    if (version >= 4) desc.ddsCaps2 = read32(108);
}

} // namespace DDraw
