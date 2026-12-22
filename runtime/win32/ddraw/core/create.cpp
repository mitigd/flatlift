#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include <iostream>
#include <cstring>
#include <mutex>
#include <map>
#include <cstdint>
#include <algorithm>

#include "ddraw_internal.h"
#include "diagnostics/log.h"
#include "surface_main.h"
#include "boundary.hpp"
#include "helhal.h"
#include <SDL3/SDL.h>
#include "ddraw_errors.h"

namespace DDraw {

// The DirectDraw interface inside a CreateSurface call (see DoCreateSurface's
// exclusive-mode check). Thread-local: HAL/HEL dispatch sits in between.
static thread_local uint32_t t_creatingDDraw = 0;

int DDrawInternal::CreateSurface(const InternalSurfaceDesc& desc, uint32_t& guestObjAddr, uint32_t ddraw) {
    struct Creator {
        uint32_t saved;
        explicit Creator(uint32_t dd) : saved(t_creatingDDraw) { t_creatingDDraw = dd; }
        ~Creator() { t_creatingDDraw = saved; }
    } creator(ddraw);
    // Legacy game grace path: empty desc (dwFlags==0) → default primary surface
    InternalSurfaceDesc mutableDesc = desc;
    constexpr uint32_t kDDSD_CAPS = 0x00000001;
    constexpr uint32_t kDDSD_HEIGHT = 0x00000002;
    constexpr uint32_t kDDSD_WIDTH = 0x00000004;
    constexpr uint32_t kDDSCAPS_OFFSCREENPLAIN = 0x00000040;
    if (!(mutableDesc.dwFlags & kDDSD_CAPS)) {
        auto inheritPrimarySize = [&]() {
            if (mutableDesc.ddsCaps & kDDSCAPS_PRIMARYSURFACE) {
                const uint32_t defW = DDraw::Host::GetInitialScreenWidth() > 0 ? (uint32_t)DDraw::Host::GetInitialScreenWidth() : 640;
                const uint32_t defH = DDraw::Host::GetInitialScreenHeight() > 0 ? (uint32_t)DDraw::Host::GetInitialScreenHeight() : 480;
                mutableDesc.dwWidth = DDraw::s_ddrawWidth ? DDraw::s_ddrawWidth : defW;
                mutableDesc.dwHeight = DDraw::s_ddrawHeight ? DDraw::s_ddrawHeight : defH;
            }
        };
        if (mutableDesc.dwFlags == 0 && mutableDesc.dwSize >= 108) {
            // Empty legacy primary desc (or primary with DDSD_CAPS omitted):
            // synthesize caps if unset and inherit size from current display mode.
            mutableDesc.dwFlags |= kDDSD_CAPS;
            if (mutableDesc.ddsCaps == 0) {
                mutableDesc.ddsCaps = kDDSCAPS_PRIMARYSURFACE;
            }
            inheritPrimarySize();
            LOG_INFO << "[DDrawInternal] CreateSurface: empty desc -> caps=0x" << std::hex << mutableDesc.ddsCaps
                      << std::dec << " " << mutableDesc.dwWidth << "x" << mutableDesc.dwHeight << std::endl;
        } else if ((mutableDesc.dwFlags & (kDDSD_WIDTH | kDDSD_HEIGHT)) == (kDDSD_WIDTH | kDDSD_HEIGHT)) {
            // Some legacy DDraw v1 titles (and dsurface no_ddsd_caps_test) omit DDSD_CAPS.
            // Preserve caller-supplied ddsCaps if non-zero (e.g. invalid caps combo); default to OFFSCREENPLAIN if 0.
            mutableDesc.dwFlags |= kDDSD_CAPS;
            if (mutableDesc.ddsCaps == 0) {
                mutableDesc.ddsCaps = kDDSCAPS_OFFSCREENPLAIN;
            }
            LOG_INFO << "[DDrawInternal] CreateSurface: width/height only desc -> caps=0x" << std::hex
                      << mutableDesc.ddsCaps << std::dec << " " << mutableDesc.dwWidth << "x" << mutableDesc.dwHeight << std::endl;
        } else if (mutableDesc.ddsCaps != 0 && mutableDesc.dwSize >= 108) {
            // Some titles (e.g. Rogue Spear) set ddsCaps and flags such as
            // DDSD_BACKBUFFERCOUNT while omitting DDSD_CAPS from dwFlags.
            mutableDesc.dwFlags |= kDDSD_CAPS;
            inheritPrimarySize();
            LOG_INFO << "[DDrawInternal] CreateSurface: caps without DDSD_CAPS (dwFlags=0x" << std::hex
                      << desc.dwFlags << " caps=0x" << mutableDesc.ddsCaps << std::dec << ")" << std::endl;
        }
    }

    // A mipmap texture given only DDSD_MIPMAPCOUNT gets a square chain ending at
    // 1x1, i.e. 2^(count-1) on a side. Dinosaur World probes texture formats this
    // way and Releases an uninitialised pointer if the create fails.
    constexpr uint32_t kDDSD_MIPMAPCOUNT = 0x00020000;
    constexpr uint32_t kDDSCAPS_TEXTURE = 0x00001000;
    constexpr uint32_t kDDSCAPS_MIPMAP = 0x00400000;
    if ((mutableDesc.dwFlags & kDDSD_CAPS) && (mutableDesc.dwFlags & kDDSD_MIPMAPCOUNT) &&
        !(mutableDesc.dwFlags & (kDDSD_WIDTH | kDDSD_HEIGHT)) &&
        (mutableDesc.ddsCaps & (kDDSCAPS_TEXTURE | kDDSCAPS_MIPMAP)) == (kDDSCAPS_TEXTURE | kDDSCAPS_MIPMAP) &&
        mutableDesc.dwRefreshRate >= 1 && mutableDesc.dwRefreshRate <= 16) { // dwMipMapCount
        mutableDesc.dwWidth = mutableDesc.dwHeight = 1u << (mutableDesc.dwRefreshRate - 1);
        mutableDesc.dwFlags |= kDDSD_WIDTH | kDDSD_HEIGHT;
        LOG_INFO << "[DDrawInternal] CreateSurface: mipmap count " << mutableDesc.dwRefreshRate
                  << " without size -> " << mutableDesc.dwWidth << "x" << mutableDesc.dwHeight << std::endl;
    }

    if (g_dispatch.hal.CreateSurface) {
        int res = g_dispatch.hal.CreateSurface(mutableDesc, guestObjAddr);
        if (res != DDHAL_DRIVER_NOTHANDLED) return res;
    }
    if (g_dispatch.hel.CreateSurface) {
        return g_dispatch.hel.CreateSurface(mutableDesc, guestObjAddr);
    }
    return DoCreateSurface(mutableDesc, guestObjAddr);
}

int DDrawInternal::DoCreateSurface(const InternalSurfaceDesc& desc, uint32_t& guestObjAddr) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    LOG_INFO << "[DDrawInternal] CreateSurface" << std::endl;
    LOG_INFO << "[DDrawInternal] CreateSurface desc: dwFlags=0x" << std::hex << desc.dwFlags
             << " w=" << std::dec << desc.dwWidth << " h=" << desc.dwHeight
             << " pitch=" << desc.lPitch << " bpp=" << desc.ddpfPixelFormat.dwRGBBitCount
             << " caps=0x" << std::hex << desc.ddsCaps
             << " backBufCount=" << std::dec << desc.dwBackBufferCount << std::endl;

    if (!s_engine) return 0x80004005;

    // Sanity check dimensions — reject impossible sizes to prevent host crashes
    uint32_t w = (desc.dwFlags & 0x00000004) ? desc.dwWidth : 640;
    uint32_t h = (desc.dwFlags & 0x00000002) ? desc.dwHeight : 480;
    if (w > 65535 || h > 65535 || w == 0 || h == 0) {
        LOG_ERROR << "[DDrawInternal] CreateSurface FAILED: bogus dimensions " << w << "x" << h << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // 1. SetCooperativeLevel must have been called first (ReactOS: DDRAWILCL_SETCOOPCALLED check)
    if (!g_coopCalled) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: SetCooperativeLevel not called yet" << std::endl;
        return DDERR_NOCOOPERATIVELEVELSET;
    }
    // 2. DDSD_CAPS flag required (ReactOS: dwFlags & DDSD_CAPS)
    constexpr uint32_t kDDSD_CAPS = 0x00000001;
    if (!(desc.dwFlags & kDDSD_CAPS)) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: DDSD_CAPS flag not set" << std::endl;
        return DDERR_INVALIDPARAMS;
    }
    // 3. dwSize must be valid (>= minimum struct size for v1)
    if (desc.dwSize < 108) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: dwSize too small (" << desc.dwSize << " < 108)" << std::endl;
        return DDERR_INVALIDPARAMS;
    }
    // 4. SYSTEMMEMORY and VIDEOMEMORY cannot both be set (ReactOS: DDERR_INVALIDCAPS)
    constexpr uint32_t kDDSCAPS_SYSTEMMEMORY = 0x00000800;
    if ((desc.ddsCaps & kDDSCAPS_SYSTEMMEMORY) && (desc.ddsCaps & kDDSCAPS_VIDEOMEMORY)) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: both SYSTEMMEMORY and VIDEOMEMORY caps" << std::endl;
        return DDERR_INVALIDCAPS;
    }
    constexpr uint32_t kDDSCAPS_OVERLAY = 0x00000080;
    if (desc.ddsCaps & kDDSCAPS_OVERLAY) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: overlay surfaces not supported (DDERR_NOOVERLAYHW)" << std::endl;
        return DDERR_NOOVERLAYHW;
    }
    // 5. Non-primary surface requires width AND height (ReactOS check)
    bool isPrimarySurf = (desc.ddsCaps & kDDSCAPS_PRIMARYSURFACE) != 0;
    bool hasWidth = (desc.dwFlags & 0x00000004) != 0;
    bool hasHeight = (desc.dwFlags & 0x00000002) != 0;
    if (!isPrimarySurf && (!hasWidth || !hasHeight)) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: non-primary surface without width/height" << std::endl;
        return DDERR_INVALIDPARAMS;
    }
    // 6. Primary surface must NOT have explicit width or height (ReactOS check)
    if (isPrimarySurf && (hasWidth || hasHeight)) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: primary surface with explicit width/height" << std::endl;
        return DDERR_INVALIDPARAMS;
    }
    // 7-9. Flip chains and primaries, as Wine's ddraw_surface_create checks them
    // (its tests pass on Windows). dwCaps2 isn't read here, so the cube map and
    // texture-manage rules are not applied yet.
    constexpr uint32_t kDDSCAPS_FLIP = 0x00000010;
    constexpr uint32_t kDDSCAPS_COMPLEX = 0x00000008;
    constexpr uint32_t kDDSD_BACKBUFFERCOUNT = 0x00000020;
    constexpr uint32_t kDDSD_MIPMAPCOUNT = 0x00020000;
    constexpr uint32_t kDDSCAPS_TEXTURE_ = 0x00001000;
    if ((desc.dwFlags & kDDSD_MIPMAPCOUNT) && !(desc.ddsCaps & kDDSCAPS_COMPLEX)) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: DDSD_MIPMAPCOUNT without COMPLEX" << std::endl;
        return DDERR_INVALIDCAPS;
    }
    // A complex surface is a flip chain, a mip chain or a cube map; COMPLEX on
    // anything else is DDERR_INVALIDCAPS (test_mipmap tests 1 and 4).
    if ((desc.ddsCaps & kDDSCAPS_COMPLEX) && !(desc.ddsCaps & (kDDSCAPS_FLIP | 0x00400000 /* MIPMAP */)) &&
        !(desc.ddsCaps2 & kDDSCAPS2_CUBEMAP)) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: COMPLEX without FLIP, MIPMAP or CUBEMAP" << std::endl;
        return DDERR_INVALIDCAPS;
    }
    if (desc.ddsCaps & kDDSCAPS_FLIP) {
        if (!(desc.dwFlags & kDDSD_BACKBUFFERCOUNT) || !desc.dwBackBufferCount) {
            LOG_INFO << "[DDrawInternal] CreateSurface FAILED: FLIP without back buffers" << std::endl;
            return DDERR_INVALIDCAPS;
        }
        if (!(desc.ddsCaps & kDDSCAPS_COMPLEX)) {
            LOG_INFO << "[DDrawInternal] CreateSurface FAILED: FLIP requires COMPLEX" << std::endl;
            return DDERR_INVALIDCAPS;
        }
    } else if (desc.dwFlags & kDDSD_BACKBUFFERCOUNT) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: back buffer count on a non-flippable surface" << std::endl;
        return DDERR_INVALIDCAPS;
    }
    if (desc.ddsCaps & kDDSCAPS_PRIMARYSURFACE) {
        if (desc.ddsCaps & kDDSCAPS_TEXTURE_) {
            LOG_INFO << "[DDrawInternal] CreateSurface FAILED: primary with TEXTURE" << std::endl;
            return DDERR_INVALIDCAPS;
        }
        if ((desc.ddsCaps & kDDSCAPS_COMPLEX) && !(desc.ddsCaps & kDDSCAPS_FLIP)) {
            LOG_INFO << "[DDrawInternal] CreateSurface FAILED: complex primary without FLIP" << std::endl;
            return DDERR_INVALIDCAPS;
        }
        // Wine checks the creating object's own level; a second DirectDraw object in
        // DDSCL_NORMAL doesn't take exclusive mode from the first (test_cross_device_blt).
        const int64_t level = t_creatingDDraw ? CooperativeLevelOf(t_creatingDDraw) : -1;
        const bool exclusive = level >= 0 ? (level & 0x10) != 0 /* DDSCL_EXCLUSIVE */ : g_exclusiveOwner != 0;
        if ((desc.ddsCaps & kDDSCAPS_FLIP) && !exclusive) {
            LOG_INFO << "[DDrawInternal] CreateSurface FAILED: flippable primary without DDSCL_EXCLUSIVE" << std::endl;
            return DDERR_NOEXCLUSIVEMODE;
        }
    }
    // Cube map validation: CUBEMAP requires at least one face; faces require CUBEMAP.
    if (desc.ddsCaps2 & kDDSCAPS2_CUBEMAP) {
        if (!(desc.ddsCaps2 & kDDSCAPS2_CUBEMAP_ALLFACES)) {
            LOG_INFO << "[DDrawInternal] CreateSurface FAILED: CUBEMAP without faces" << std::endl;
            return DDERR_INVALIDPARAMS;
        }
    } else if (desc.ddsCaps2 & kDDSCAPS2_CUBEMAP_ALLFACES) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: CUBEMAP faces without CUBEMAP" << std::endl;
        return DDERR_INVALIDCAPS;
    }
    // DDSCAPS_BACKBUFFER on its own is allowed (d3d.c BackBuffer3DCreateSurfaceTest).
    // 10. Unsupported surface types → DDERR_INVALIDSURFACETYPE
    // Common unsupported types: MIPMAP (0x400000) without texture
    constexpr uint32_t kDDSCAPS_TEXTURE = 0x00001000;
    constexpr uint32_t kDDSCAPS_MIPMAP = 0x00400000;
    // NOTE: DDSCAPS_3DDEVICE without TEXTURE is valid for D3D7 render targets
    constexpr uint32_t kDDSCAPS_ALLOCONLOAD = 0x04000000;
    if ((desc.ddsCaps & (kDDSCAPS_MIPMAP | kDDSCAPS_ALLOCONLOAD)) && !(desc.ddsCaps & kDDSCAPS_TEXTURE)) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: MIPMAP/ALLOCONLOAD requires TEXTURE cap" << std::endl;
        return DDERR_INVALIDCAPS;
    }

    // Allocate the surface object (just vtable pointer for now)
    guestObjAddr = ::guest::alloc(4);

    // Track the surface using the InternalSurface structure
    InternalSurface surface{};
    surface.guestObjAddr = guestObjAddr;
    const uint32_t defW = DDraw::Host::GetInitialScreenWidth() > 0 ? (uint32_t)DDraw::Host::GetInitialScreenWidth() : 640;
    const uint32_t defH = DDraw::Host::GetInitialScreenHeight() > 0 ? (uint32_t)DDraw::Host::GetInitialScreenHeight() : 480;
    surface.width = (desc.dwFlags & 0x00000004) ? desc.dwWidth : (DDraw::s_ddrawWidth ? DDraw::s_ddrawWidth : defW);
    surface.height = (desc.dwFlags & 0x00000002) ? desc.dwHeight : (DDraw::s_ddrawHeight ? DDraw::s_ddrawHeight : defH);
    
    // Seed BPP just-in-time if still 0
    if (s_bpp == 0) {
        if (User32::GetInstance()) {
            const auto& settings = User32::GetInstance()->GetGameSettings();
            if (settings.force256Color) s_bpp = 8;
            else if (settings.force16BitColor) s_bpp = 16;
            else s_bpp = 32;
        } else {
            s_bpp = 32;
        }
    }

    // Check for primary surface
    surface.isPrimary = false;
    if (desc.dwFlags & 0x00000001) { // DDSD_CAPS
        surface.isPrimary = (desc.ddsCaps & kDDSCAPS_PRIMARYSURFACE) != 0;
    }

    // Pixel Format: inherit from guest if specified, else from current display mode.
    // ReactOS: primary surfaces inherit vmiData.ddpfDisplay; non-primary use guest desc.
    constexpr uint32_t kDDSCAPS_ZBUFFER = 0x00020000;
    constexpr uint32_t kDDSD_ZBUFFERBITDEPTH = 0x00000040;
    constexpr uint32_t kDDPF_ZBUFFER = 0x00000400;
    bool guestSetPixelFormat = (desc.dwFlags & 0x00001000) != 0; // DDSD_PIXELFORMAT
    if (desc.ddsCaps & kDDSCAPS_ZBUFFER) {
        if (guestSetPixelFormat) {
            if (!(desc.ddpfPixelFormat.dwFlags & kDDPF_ZBUFFER) ||
                (desc.ddpfPixelFormat.dwRGBBitCount != 16 &&
                 desc.ddpfPixelFormat.dwRGBBitCount != 24 &&
                 desc.ddpfPixelFormat.dwRGBBitCount != 32)) {
                LOG_INFO << "[DDrawInternal] CreateSurface FAILED: invalid z-buffer pixel format flags=0x"
                         << std::hex << desc.ddpfPixelFormat.dwFlags << std::dec
                         << " bpp=" << desc.ddpfPixelFormat.dwRGBBitCount << std::endl;
                return DDERR_INVALIDPIXELFORMAT;
            }
            surface.bpp = desc.ddpfPixelFormat.dwRGBBitCount;
            surface.rBitMask = desc.ddpfPixelFormat.dwRBitMask; // dwStencilBitDepth
            surface.gBitMask = desc.ddpfPixelFormat.dwGBitMask ? desc.ddpfPixelFormat.dwGBitMask
                : (surface.bpp == 16 ? 0x0000ffffu : (surface.bpp == 24 ? 0x00ffffffu : 0xffffffffu)); // dwZBitMask
            surface.bBitMask = desc.ddpfPixelFormat.dwBBitMask;
        } else if (desc.dwFlags & kDDSD_ZBUFFERBITDEPTH) {
            uint32_t zbpp = desc.dwRefreshRate; // union with dwZBufferBitDepth
            if (zbpp != 16 && zbpp != 24 && zbpp != 32) {
                LOG_INFO << "[DDrawInternal] CreateSurface FAILED: unsupported dwZBufferBitDepth=" << zbpp << std::endl;
                return DDERR_INVALIDPIXELFORMAT;
            }
            surface.bpp = zbpp;
            surface.rBitMask = 0;
            surface.gBitMask = (zbpp == 16) ? 0x0000ffffu : (zbpp == 24) ? 0x00ffffffu : 0xffffffffu;
            surface.bBitMask = 0;
        } else {
            surface.bpp = 16;
            surface.gBitMask = 0x0000ffffu;
        }
    } else if (!guestSetPixelFormat) {
        // Surface without a pixel format (primary, or an offscreen/plain surface the
        // game created with only CAPS|WIDTH|HEIGHT): real DirectDraw gives it the
        // display mode's format and masks. The Sims builds its 32bpp surfaces this
        // way and reads the masks back via GetPixelFormat to convert its art.
        // Same depth GetDisplayMode reports, so a per-game force16bit/force256
        // applied after Initialize reaches the surfaces too.
        surface.bpp = StorageBppForMode(CurrentDisplayBpp());
        surface.rBitMask = 0;
        surface.gBitMask = 0;
        surface.bBitMask = 0;
        if (surface.bpp == 16) {
            bool use555 = User32::GetInstance() && User32::GetInstance()->GetGameSettings().forceRGB555;
            surface.rBitMask = use555 ? 0x7C00 : 0xF800;
            surface.gBitMask = use555 ? 0x03E0 : 0x07E0;
            surface.bBitMask = 0x001F;
        } else if (surface.bpp == 32) {
            surface.rBitMask = 0x00FF0000;
            surface.gBitMask = 0x0000FF00;
            surface.bBitMask = 0x000000FF;
        }
        LOG_INFO << "[DDrawInternal] " << (isPrimarySurf ? "Primary" : "Offscreen") << " surface: pixel format inherited from display mode ("
                  << surface.bpp << "bpp)" << std::endl;
    } else {
        // Use pixel format from guest descriptor
        surface.bpp = desc.ddpfPixelFormat.dwRGBBitCount ? desc.ddpfPixelFormat.dwRGBBitCount : s_bpp;
        surface.bpp = StorageBppForMode(surface.bpp);
        surface.rBitMask = desc.ddpfPixelFormat.dwRBitMask;
        surface.gBitMask = desc.ddpfPixelFormat.dwGBitMask;
        surface.bBitMask = desc.ddpfPixelFormat.dwBBitMask;
        if (guestSetPixelFormat && (desc.ddpfPixelFormat.dwFlags & 0x00000001)) // DDPF_ALPHAPIXELS
            surface.aBitMask = desc.ddpfPixelFormat.dwRGBAlphaBitMask;
        surface.bumpFormat = desc.ddpfPixelFormat.dwFlags & 0x000C0000; // DDPF_BUMPDUDV | BUMPLUMINANCE
        if (!(surface.bumpFormat & 0x00080000)) surface.bumpFormat = 0;
        // DDPF_FOURCC DXTn: the bit count is 0, so give it a fixed 16bpp layout whose
        // buffer holds the blocks (The Watchmaker loads all of its .dds art this way).
        if ((desc.ddpfPixelFormat.dwFlags & 0x00000004) && IsDxtFourCC(desc.ddpfPixelFormat.dwFourCC)) {
            surface.fourCC = desc.ddpfPixelFormat.dwFourCC;
            surface.bpp = 16;
            surface.rBitMask = surface.gBitMask = surface.bBitMask = surface.aBitMask = 0;
        }
        if ((desc.ddpfPixelFormat.dwFlags & 0x00000004) && IsYuvFourCC(desc.ddpfPixelFormat.dwFourCC)) {
            surface.yuvFourCC = desc.ddpfPixelFormat.dwFourCC;
            surface.bpp = IsPlanarYuv(surface.yuvFourCC) ? 8 : 16;
            surface.rBitMask = surface.gBitMask = surface.bBitMask = surface.aBitMask = 0;
        }
    }

    // Fallback if BPP is still 0
    if (surface.bpp == 0) {
        surface.bpp = 8;
        LOG_INFO << "[DDrawInternal] Warning: Surface BPP was 0, falling back to 8" << std::endl;
    }

    // Auto-seed masks for 16bpp if still zero (guest set bpp but not masks)
    if (surface.bpp == 16 && !surface.fourCC && !surface.yuvFourCC && surface.rBitMask == 0 && surface.gBitMask == 0 && surface.bBitMask == 0) {
        bool use555 = User32::GetInstance() && User32::GetInstance()->GetGameSettings().forceRGB555;
        surface.rBitMask = use555 ? 0x7C00 : 0xF800;
        surface.gBitMask = use555 ? 0x03E0 : 0x07E0;
        surface.bBitMask = 0x001F;
        LOG_INFO << "[DDrawInternal] Auto-seeded 16bpp masks R=0x" << std::hex << surface.rBitMask
                 << " G=0x" << surface.gBitMask << " B=0x" << surface.bBitMask << std::dec << std::endl;
    }

    // DXT surfaces are whole 4x4 blocks (Windows; ddraw4/7 test_block_formats_creation).
    if (surface.fourCC && ((surface.width & 3) || (surface.height & 3))) {
        LOG_INFO << "[DDrawInternal] CreateSurface FAILED: DXT size not a multiple of 4" << std::endl;
        return DDERR_INVALIDPARAMS;
    }

    // DDSD_LPSURFACE: the caller's memory (system memory only). A block format
    // needs DDSD_LINEARSIZE alone, at least its blocks' size; others DDSD_PITCH,
    // at least a row and a multiple of 4 (Windows; Wine's ddraw_surface_create).
    constexpr uint32_t kDDSD_PITCH = 0x8, kDDSD_LPSURFACE = 0x800, kDDSD_LINEARSIZE = 0x80000;
    const bool userMemory = (desc.dwFlags & kDDSD_LPSURFACE) != 0;
    uint32_t userPitch = 0;
    if (userMemory) {
        if (desc.ddsCaps & kDDSCAPS_VIDEOMEMORY) return DDERR_INVALIDCAPS;
        if (!desc.lpSurface) return DDERR_INVALIDPARAMS;
        if (surface.fourCC) {
            if ((desc.dwFlags & (kDDSD_LINEARSIZE | kDDSD_PITCH)) != kDDSD_LINEARSIZE ||
                (uint32_t)desc.lPitch < DxtLinearSize(surface.fourCC, surface.width, surface.height))
                return DDERR_INVALIDPARAMS;
        } else {
            const uint32_t minPitch = surface.width * BytesPerPixelForBpp(surface.bpp);
            if (!(desc.dwFlags & kDDSD_PITCH) || (desc.dwFlags & kDDSD_LINEARSIZE) ||
                (uint32_t)desc.lPitch < minPitch || (desc.lPitch & 3))
                return DDERR_INVALIDPARAMS;
            userPitch = (uint32_t)desc.lPitch;
        }
    }

    const uint32_t rowBytes = ((desc.ddsCaps & kDDSCAPS_ZBUFFER) && surface.bpp == 24)
                                  ? 4u
                                  : BytesPerPixelForBpp(surface.bpp);
    surface.pitch = (!surface.fourCC && !surface.yuvFourCC)
                        ? ((surface.width * rowBytes + 7u) & ~7u)
                        : (surface.width * rowBytes);
    size_t bufferSize = (size_t)surface.pitch * surface.height;
    if (surface.fourCC) bufferSize = std::max<size_t>(bufferSize, DxtLinearSize(surface.fourCC, surface.width, surface.height));
    if (IsPlanarYuv(surface.yuvFourCC)) bufferSize = bufferSize + bufferSize / 2 + surface.pitch; // + chroma planes
    
    if (userMemory) {
        surface.userMemory = true;
        surface.guestBufferAddr = desc.lpSurface;
        if (userPitch) surface.pitch = userPitch;
    } else if (const uint32_t shared = surface.isPrimary
                   ? DDrawSurfaceInternal::LivePrimaryBufferFor(surface.width, surface.height, surface.bpp, surface.pitch)
                   : 0) {
        // Every primary surface is the one screen: a second DirectDraw object's
        // primary shows, and locks, the same pixels as the first one's. The
        // buffer stays the first primary's (guestBufferBytes 0: not this one's).
        surface.guestBufferBytes = 0;
        surface.guestBufferAddr = shared;
        LOG_INFO << "[DDrawInternal] Primary shares the live primary's screen buffer 0x" << std::hex << shared << std::dec << std::endl;
    } else {
        surface.guestBufferBytes = (uint32_t)bufferSize + 4096;
        surface.guestBufferAddr = DDrawSurfaceInternal::AllocSurfaceBuffer(surface.guestBufferBytes);
    }
    
    // Log the surface format so we can debug Allegro's format check
    LOG_INFO << "[DDrawInternal] Surface format: bpp=" << surface.bpp 
              << " pitch=" << surface.pitch 
              << " guestBuf=0x" << std::hex << surface.guestBufferAddr
              << " masks=0x" << surface.rBitMask
              << "/0x" << surface.gBitMask
              << "/0x" << surface.bBitMask << std::dec << std::endl;
    surface.isBackBuffer = false;
    surface.createdAsBackBuffer = (desc.ddsCaps & kDDSCAPS_BACKBUFFER) != 0;
    surface.locked = false;
    surface.paletteAddr = 0;
    surface.backBufferAddr = 0; // No back buffer by default
    surface.ddsCaps = desc.ddsCaps; // Store surface capabilities
    surface.ddsCaps2 = desc.ddsCaps2;
    constexpr uint32_t kDDSCAPS_VISIBLE = 0x00008000;
    constexpr uint32_t kDDSCAPS_FRONTBUFFER = 0x00000020;
    if (surface.isPrimary) surface.ddsCaps |= kDDSCAPS_VISIBLE;          // the primary is what's on screen
    if (desc.ddsCaps & 0x00000010) surface.ddsCaps |= kDDSCAPS_FRONTBUFFER; // front of a flip chain (DDSCAPS_FLIP)
    
    // Primary and default surfaces report video memory caps unless SYSTEMMEMORY
    // or a managed texture (TEXTUREMANAGE / D3DTEXTUREMANAGE) is requested.
    constexpr uint32_t kDDSCAPS2_MANAGED = 0x00000010 | 0x00020000;
    if ((desc.ddsCaps2 & kDDSCAPS2_MANAGED) && !(desc.ddsCaps & kDDSCAPS_VIDEOMEMORY)) {
        surface.ddsCaps |= kDDSCAPS_SYSTEMMEMORY;
    } else if (!(desc.ddsCaps & kDDSCAPS_SYSTEMMEMORY)) {
        surface.ddsCaps |= (kDDSCAPS_VIDEOMEMORY | kDDSCAPS_LOCALVIDMEM);
    }

    // Init Color Key if provided (DDSD_CKSRCBLT = 0x00010000)
    if (desc.dwFlags & 0x00010000) {
        surface.hasCKSrcBlt = true;
        surface.ckSrcBltLow = desc.dwCKSrcBltLow;
        surface.ckSrcBltHigh = desc.dwCKSrcBltHigh;
        LOG_INFO << "[DDrawInternal] CreateSurface with CKSRCBLT: Low=" 
                  << surface.ckSrcBltLow << " High=" << surface.ckSrcBltHigh << std::endl;
    } else {
        surface.hasCKSrcBlt = false;
        surface.ckSrcBltLow = 0;
        surface.ckSrcBltHigh = 0;
    }

    // A complex mipmap texture is a chain of levels, each half the size of the
    // one above. DDSD_MIPMAPCOUNT fixes the length (dwMipMapCount shares the
    // dwRefreshRate slot); without it the chain runs down to 1x1.
    bool buildMipChain = (desc.ddsCaps & kDDSCAPS_MIPMAP) && (desc.ddsCaps & kDDSCAPS_COMPLEX) &&
                         !surface.isPrimary && !(desc.dwFlags & 0x00000020); // not a flip chain
    if (buildMipChain) {
        uint32_t fullChain = 1;
        for (uint32_t mw = surface.width, mh = surface.height; mw > 1 || mh > 1; ++fullChain) {
            mw = std::max<uint32_t>(1, mw / 2);
            mh = std::max<uint32_t>(1, mh / 2);
        }
        uint32_t requested = (desc.dwFlags & kDDSD_MIPMAPCOUNT) ? desc.dwRefreshRate : 0;
        if (requested > fullChain) {
            LOG_INFO << "[DDrawInternal] CreateSurface FAILED: dwMipMapCount " << requested
                     << " exceeds " << fullChain << " levels for " << surface.width << "x" << surface.height << std::endl;
            return DDERR_INVALIDPARAMS;
        }
        surface.mipMapCount = requested ? requested : fullChain;
    }

    DDrawSurfaceInternal::RegisterSurface(guestObjAddr, surface);

    // Some titles never call IDirectDraw::SetDisplayMode and implicitly rely on
    // the primary surface dimensions as the active display mode.
    if (surface.isPrimary && surface.width > 0 && surface.height > 0) {
        if (DDraw::s_ddrawWidth != (uint32_t)surface.width || 
            DDraw::s_ddrawHeight != (uint32_t)surface.height ||
            DDraw::s_ddrawBackend == DDraw::RenderBackend::None) {
            LOG_INFO << "[DDrawInternal] Primary surface size " << surface.width << "x" << surface.height
                     << " detected (backend=" << (int)DDraw::s_ddrawBackend << "); applying as active display mode" << std::endl;
            DDraw::InitializeDirectDrawRendering(surface.width, surface.height, StorageBppForMode(surface.bpp));
        }
    }

    LOG_INFO << "[DDrawInternal] Created " << (surface.isPrimary ? "Primary " : "") 
              << "surface " << surface.width << "x" << surface.height << "@" << surface.bpp 
              << " pitch=" << surface.pitch
              << " guestObj=0x" << std::hex << guestObjAddr << " guestBuf=0x" << surface.guestBufferAddr 
              << std::dec << std::endl;

    // Check if we need to create back buffers (for page flipping)
    if (desc.dwFlags & 0x00000020) { // DDSD_BACKBUFFERCOUNT
        uint32_t backBufferCount = desc.dwBackBufferCount;
        LOG_INFO << "[DDrawInternal] Creating " << backBufferCount << " back buffer(s)..." << std::endl;
        
        uint32_t prevSurfaceAddr = guestObjAddr;
        
        for (uint32_t i = 0; i < backBufferCount; i++) {
            // Allocate guest object for back buffer
            uint32_t backBufferObjAddr = ::guest::alloc(4);
            
            // Create back buffer surface with same properties as primary
            InternalSurface backBuffer{};
            backBuffer.guestObjAddr = backBufferObjAddr;
            backBuffer.width = surface.width;
            backBuffer.height = surface.height;
            backBuffer.bpp = surface.bpp;
            backBuffer.pitch = surface.pitch;
            // Same pixel format as the front buffer. Without the RGB masks a
            // 16bpp back buffer looked like a non-RGB format to GetDC
            // (DDERR_CANTCREATEDC), and games drawing GDI text on their D3D
            // render target lost it (Le Chess's menu labels).
            backBuffer.rBitMask = surface.rBitMask;
            backBuffer.gBitMask = surface.gBitMask;
            backBuffer.bBitMask = surface.bBitMask;
            backBuffer.aBitMask = surface.aBitMask;
            backBuffer.guestBufferBytes = (uint32_t)bufferSize + 4096;
            backBuffer.guestBufferAddr = DDrawSurfaceInternal::AllocSurfaceBuffer(backBuffer.guestBufferBytes);
            backBuffer.isBackBuffer = true;
            backBuffer.isPrimary = false;
            backBuffer.locked = false;
            backBuffer.paletteAddr = 0;
            backBuffer.backBufferAddr = 0; // Last buffer points to null
            backBuffer.isComplete = true;
            backBuffer.ddsCaps = surface.ddsCaps;
            backBuffer.ddsCaps &= ~(kDDSCAPS_PRIMARYSURFACE | kDDSCAPS_VISIBLE | kDDSCAPS_FRONTBUFFER);
            backBuffer.ddsCaps |= kDDSCAPS_BACKBUFFER;
            if ((surface.ddsCaps & kDDSCAPS_FLIP) != 0) {
                backBuffer.ddsCaps |= kDDSCAPS_FLIP;
            }
            if ((surface.ddsCaps & kDDSCAPS_COMPLEX) != 0) {
                backBuffer.ddsCaps |= kDDSCAPS_COMPLEX;
            }
            
            // Link previous surface to this back buffer
            DDrawSurfaceInternal::SetBackBuffer(prevSurfaceAddr, backBufferObjAddr);
            
            DDrawSurfaceInternal::RegisterSurface(backBufferObjAddr, backBuffer);
            
            LOG_INFO << "[DDrawInternal] Created back buffer " << (i+1) << " guestObj=0x" << std::hex 
                      << backBufferObjAddr << " guestBuf=0x" << backBuffer.guestBufferAddr
                      << " caps=0x" << backBuffer.ddsCaps << std::dec << std::endl;
            
            prevSurfaceAddr = backBufferObjAddr;
        }
    }

    // Sub-levels hang off backBufferAddr, so GetAttachedSurface(DDSCAPS_MIPMAP)
    // walks down the chain and CreateSurface wires a vtable onto each level.
    auto buildMips = [&](uint32_t topAddr, const InternalSurface& top) {
        if (!buildMipChain || top.mipMapCount <= 1) return;
        uint32_t prevLevelAddr = topAddr;
        uint32_t levelW = top.width;
        uint32_t levelH = top.height;
        for (uint32_t level = 1; level < top.mipMapCount; level++) {
            levelW = std::max<uint32_t>(1, levelW / 2);
            levelH = std::max<uint32_t>(1, levelH / 2);

            InternalSurface mip{};
            mip.guestObjAddr = ::guest::alloc(4);
            mip.width = levelW;
            mip.height = levelH;
            mip.bpp = top.bpp;
            mip.pitch = levelW * BytesPerPixelForBpp(top.bpp);
            size_t mipSize = (size_t)mip.pitch * levelH;
            if (top.fourCC) mipSize = std::max<size_t>(mipSize, DxtLinearSize(top.fourCC, levelW, levelH));
            mip.guestBufferBytes = (uint32_t)mipSize + 4096;
            mip.guestBufferAddr = DDrawSurfaceInternal::AllocSurfaceBuffer(mip.guestBufferBytes);
            mip.rBitMask = top.rBitMask;
            mip.gBitMask = top.gBitMask;
            mip.bBitMask = top.bBitMask;
            mip.aBitMask = top.aBitMask;
            mip.bumpFormat = top.bumpFormat;
            mip.fourCC = top.fourCC;
            mip.ddsCaps = top.ddsCaps;
            mip.ddsCaps2 = top.ddsCaps2 | kDDSCAPS2_MIPMAPSUBLEVEL;
            mip.hasCKSrcBlt = top.hasCKSrcBlt;
            mip.ckSrcBltLow = top.ckSrcBltLow;
            mip.ckSrcBltHigh = top.ckSrcBltHigh;
            mip.mipMapCount = top.mipMapCount - level;

            DDrawSurfaceInternal::RegisterSurface(mip.guestObjAddr, mip);
            DDrawSurfaceInternal::SetBackBuffer(prevLevelAddr, mip.guestObjAddr);
            prevLevelAddr = mip.guestObjAddr;
        }
        LOG_INFO << "[DDrawInternal] Created mip chain of " << top.mipMapCount << " levels under 0x"
                 << std::hex << topAddr << std::dec << std::endl;
    };

    // A cube map is six faces of the same size and format: this surface is +X,
    // the others are attached to it (GetAttachedSurface by DDSCAPS2_CUBEMAP_*).
    const bool cube = (desc.ddsCaps2 & kDDSCAPS2_CUBEMAP) != 0;
    if (cube) {
        surface.ddsCaps2 = (desc.ddsCaps2 & ~kDDSCAPS2_CUBEMAP_ALLFACES) | kDDSCAPS2_CUBEMAP_POSITIVEX;
        if (InternalSurface* root = DDrawSurfaceInternal::GetSurface(guestObjAddr)) root->ddsCaps2 = surface.ddsCaps2;
    }
    buildMips(guestObjAddr, surface);
    if (cube) {
        uint32_t faces[6] = {};
        for (int i = 1; i < 6; ++i) {
            InternalSurface face = surface;
            face.guestObjAddr = ::guest::alloc(4);
            face.guestBufferBytes = (uint32_t)bufferSize + 4096;
            face.guestBufferAddr = DDrawSurfaceInternal::AllocSurfaceBuffer(face.guestBufferBytes);
            face.backBufferAddr = 0;
            face.ddsCaps2 = (desc.ddsCaps2 & ~kDDSCAPS2_CUBEMAP_ALLFACES) | (kDDSCAPS2_CUBEMAP_POSITIVEX << i);
            DDrawSurfaceInternal::RegisterSurface(face.guestObjAddr, face);
            buildMips(face.guestObjAddr, face);
            faces[i] = face.guestObjAddr;
        }
        if (InternalSurface* root = DDrawSurfaceInternal::GetSurface(guestObjAddr))
            std::copy(std::begin(faces), std::end(faces), std::begin(root->cubeFaces));
        LOG_INFO << "[DDrawInternal] Created cube map faces under 0x" << std::hex << guestObjAddr << std::dec << std::endl;
    }

    return 0; // DD_OK
}

int DDrawInternal::GetFourCCCodes(uint32_t countAddr, uint32_t codesAddr) {
    // The FOURCC surfaces CreateSurface implements: DXT1-5 (block-compressed
    // textures) and YUY2, UYVY, YV12, NV12 (YUV, converted by Blt).
    static const uint32_t kCodes[] = {0x31545844, 0x32545844, 0x33545844, 0x34545844, 0x35545844,
                                      kFourCC_YUY2, kFourCC_UYVY, kFourCC_YV12, kFourCC_NV12};
    const uint32_t n = sizeof(kCodes) / sizeof(kCodes[0]);
    if (!s_engine || !countAddr) return DDERR_INVALIDPARAMS;
    if (codesAddr) {
        const uint32_t room = std::min(s_engine->Read32(countAddr), n);
        for (uint32_t i = 0; i < room; ++i) s_engine->Write32(codesAddr + i * 4, kCodes[i]);
    }
    s_engine->Write32(countAddr, n);
    return DD_OK;
}

int DDrawInternal::CreatePaletteFor(uint32_t ddraw, int version, uint32_t dwFlags, uint32_t colorArrayAddr,
                                    uint32_t outAddr, uint32_t outer) {
    if (outer) return 0x80040110; // CLASS_E_NOAGGREGATION, checked first
    if (CooperativeLevelOf(ddraw) < 0) return DDERR_NOCOOPERATIVELEVELSET;
    if (!outAddr || !s_engine) return DDERR_INVALIDPARAMS;
    uint32_t guestAddr = 0;
    const int res = CreatePalette(dwFlags, colorArrayAddr, guestAddr);
    if (res != DD_OK) return res;
    if (version >= 4) {
        std::lock_guard<std::recursive_mutex> lock(s_mutex);
        auto it = s_palettes.find(guestAddr);
        if (it != s_palettes.end()) {
            it->second.heldDDraw = ddraw;
            DDraw::MyDD_AddRef((void*)(uintptr_t)ddraw);
        }
    }
    s_engine->Write32(outAddr, guestAddr);
    return DD_OK;
}

int DDrawInternal::CreatePalette(uint32_t dwFlags, uint32_t colorArrayAddr, uint32_t& guestObjAddr) {
    if (g_dispatch.hal.CreatePalette) {
        int res = g_dispatch.hal.CreatePalette(dwFlags, colorArrayAddr, guestObjAddr);
        if (res != DDHAL_DRIVER_NOTHANDLED) return res;
    }
    if (g_dispatch.hel.CreatePalette) {
        return g_dispatch.hel.CreatePalette(dwFlags, colorArrayAddr, guestObjAddr);
    }
    return DoCreatePalette(dwFlags, colorArrayAddr, guestObjAddr);
}

int DDrawInternal::DoCreatePalette(uint32_t dwFlags, uint32_t colorArrayAddr, uint32_t& guestObjAddr) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    LOG_INFO << "[DDrawInternal] CreatePalette flags=0x" << std::hex << dwFlags << std::dec << std::endl;
    
    if (!s_engine) return 0x80004005;
    
    guestObjAddr = ::guest::alloc(8); // vtable, then the reference count (inline AddRef/Release)
    s_engine->Write32(guestObjAddr + 4, 1);
    
    // Create the DirectDrawPalette VTable using versioned creation function
    extern void CreateIDirectDrawPaletteV1(uint32_t objAddr);
    CreateIDirectDrawPaletteV1(guestObjAddr);
    
    InternalPalette palette;
    palette.dwFlags = dwFlags;
    palette.guestObjAddr = guestObjAddr;
    
    if (colorArrayAddr) {
        uint8_t* guestPal = s_engine->GetPointer(colorArrayAddr);
        if (guestPal) {
            std::memcpy(palette.entries, guestPal, 256 * 4);
        }
    }

    if (IsAllZeroPalette(palette)) {
        LOG_INFO << "[DDrawInternal] CreatePalette received all-zero init table; seeding Win9x logical palette" << std::endl;
        SeedWin9xLogicalPalette(palette);
    } else if ((dwFlags & 0x00000004u) && !(dwFlags & 0x00000040u)) { // DDPCAPS_8BIT without DDPCAPS_ALLOW256
        palette.entries[0] = {0, 0, 0, 0};
        palette.entries[255] = {255, 255, 255, 0};
    }
    
    s_palettes[guestObjAddr] = palette;
    return 0; // DD_OK
}
int DDrawInternal::CreateClipper(uint32_t dwFlags, uint32_t& guestObjAddr) {
    void* tempPtr = nullptr;
    int res = DDraw::MyDD_CreateClipper(nullptr, dwFlags, &tempPtr, nullptr);
    if (res == 0) {
        guestObjAddr = (uint32_t)(uintptr_t)tempPtr;
    }
    return res;
}
int DDrawInternal::SetPalette(uint32_t guestSurfAddr, uint32_t guestPalAddr) {
    std::lock_guard<std::recursive_mutex> lock(s_mutex);
    InternalSurface* surface = DDrawSurfaceInternal::GetSurface(guestSurfAddr);
    if (!surface) return 0x80004005;

    LOG_INFO << "[DDrawInternal] SetPalette surf=0x" << std::hex << guestSurfAddr 
              << " pal=0x" << guestPalAddr << std::dec << std::endl;

    // Detach old palette
    if (surface->paletteAddr != 0 && surface->paletteAddr != guestPalAddr) {
        PaletteRelease(surface->paletteAddr);
    }

    // Attach new palette (NULL detach is valid)
    if (guestPalAddr != 0 && guestPalAddr != surface->paletteAddr) {
        PaletteAddRef(guestPalAddr);
    }

    surface->paletteAddr = guestPalAddr;
    return 0; // DD_OK
}

} // namespace DDraw
