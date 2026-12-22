#pragma once
#include <cstdint>
#include <vector>
#include <mutex>
#include <map>
#include "ddraw_internal.h"
#include "ddraw_errors.h"

namespace DDraw {

// InternalSurface is defined in DDrawInternal.h


class DDrawSurfaceInternal {
public:
    static void Initialize(Guest* engine);
    
    // Surface Methods
    static int Lock(uint32_t guestSurfAddr, InternalSurfaceDesc& desc, uint32_t dwFlags, void* lpDestRect = nullptr);
    static int Unlock(uint32_t guestSurfAddr);
    static int Flip(uint32_t guestSurfAddr, uint32_t overrideAddr, uint32_t dwFlags);
    static int Blt(uint32_t guestDestSurfAddr, void* lpDestRect, uint32_t guestSrcSurfAddr, void* lpSrcRect, uint32_t dwFlags, void* lpDDBltFx);
    static int BltFast(uint32_t guestDestSurfAddr, uint32_t x, uint32_t y, uint32_t guestSrcSurfAddr, void* lpSrcRect, uint32_t dwFlags);
    static int LoadTexture(uint32_t guestDestSurfAddr, uint32_t guestSrcSurfAddr);
    static int SetPalette(uint32_t guestSurfAddr, uint32_t guestPalAddr);
    static int GetClipper(uint32_t guestSurfAddr, uint32_t& outClipperAddr);
    static int GetPalette(uint32_t guestSurfAddr, uint32_t& outPaletteAddr);
    static int GetColorKey(uint32_t guestSurfAddr, uint32_t dwFlags, void* lpDDColorKey);
    static int GetDC(uint32_t guestSurfAddr, void** lphDC);
    static int ReleaseDC(uint32_t guestSurfAddr, void* hDC);
    static int SetClipper(uint32_t guestSurfAddr, uint32_t guestClipperAddr);
    static int SetColorKey(uint32_t guestSurfAddr, uint32_t dwFlags, void* lpDDColorKey); // dwFlags, lpDDColorKey
    static int GetSurfaceDesc(uint32_t guestSurfAddr, InternalSurfaceDesc& desc);
    static int GetAttachedSurface(uint32_t self, uint32_t capsAddr, uint32_t& attachedAddr);
    static int AddAttachedSurface(uint32_t self, uint32_t attached, int version = 1);
    static int DeleteAttachedSurface(uint32_t self, uint32_t attached);
    static int DuplicateSurface(uint32_t srcSurfAddr, uint32_t& newSurfAddr);
    static int SetSurfaceDesc(uint32_t guestSurfAddr, uint32_t guestDescAddr, int version, uint32_t dwFlags = 0);
    static int EnumAttachedSurfaces(uint32_t self, uint32_t lpContext, uint32_t lpCallback, int version);
    // IDirectDraw*::EnumSurfaces on DirectDraw interface `ddraw`.
    static int EnumSurfaces(uint32_t ddraw, uint32_t dwFlags, uint32_t guestDescAddr, uint32_t lpContext, uint32_t lpCallback, int version);
    static int GetBltStatus(uint32_t guestSurfAddr, uint32_t dwFlags);
    static int GetFlipStatus(uint32_t guestSurfAddr, uint32_t dwFlags);
    static void Synchronize(uint32_t guestSurfAddr);

    // Lost surface management
    static int CheckLost(uint32_t guestSurfAddr);
    static int RestoreSurface(uint32_t guestSurfAddr);
    static void MarkAllVideoSurfacesLost();
    static void MarkAllSurfacesRestored();

    // Structure mapping helpers
    static void WriteSurfaceDescToGuest(uint32_t guestAddr, const InternalSurfaceDesc& desc, int version);
    // The COM entry points, with Windows' dwSize rules (ddraw tests
    // test_surface_desc_size). Lock: dwSize 108 or 124 on every interface
    // version (ignored for system-memory textures), that layout written,
    // dwSize kept. GetSurfaceDesc: exactly 108 (v1-3) or 124 (v4/7).
    // GetDisplayMode: 108 or 124, that many bytes written, dwSize set to the
    // interface's own size.
    static int LockToGuest(uint32_t self, void* lpDestRect, uint32_t descAddr, uint32_t dwFlags);
    static int GetSurfaceDescToGuest(uint32_t self, uint32_t descAddr, int version);
    static int GetDisplayModeToGuest(uint32_t descAddr, int version);
    static void ReadSurfaceDescFromGuest(uint32_t guestAddr, InternalSurfaceDesc& desc, int version);

    // Helpers
    static uint32_t GetPrimarySurface();
    // Returns the bytes consumed by registered surfaces that match the supplied
    // DDSCAPS mask. A zero mask represents the entire DirectDraw heap.
    static uint64_t GetVideoMemoryUsage(uint32_t requestedCaps);
    static uint32_t GetLastTouchedSurface() { return s_lastTouchedSurface; }
    // SDL tick of the last successful Flip on a primary flip chain (0 = never).
    static uint64_t GetLastPrimaryFlipTicks() { return s_lastPrimaryFlipTicks; }
    static const void* GetSurfaceRegistryAddress() { return &s_surfaces; }
    static InternalSurface* GetSurface(uint32_t addr);
    // Record the DirectDraw interface that created a surface (and its flip
    // chain), for GetDDInterface and a device's IDirect3D.
    static void SetParent(uint32_t surface, uint32_t ddraw);
    // Record the DirectDraw version that created a surface (and its chain).
    static void SetCreationVersion(uint32_t surface, int version);
    // Every surface one CreateSurface made (flip/mip chain, cube faces), root first.
    static std::vector<uint32_t> CreatedTogether(uint32_t root);

    // COM identity and lifetime (see InternalSurface::refs).
    // The version the base object is the interface of (1, 4 or 7).
    static int BaseVersion(const InternalSurface& s);
    // The interface pointer of `version` for this surface (base or wrapper,
    // made on first use); 0 if no such surface.
    static uint32_t InterfaceFor(uint32_t surfAddr, int version);
    // AddRef/Release through any surface interface pointer.
    static uint32_t SurfaceAddRef(uint32_t iface);
    static uint32_t SurfaceRelease(uint32_t iface);
    static uint32_t GammaAddRef(uint32_t surfAddr);
    static uint32_t GammaRelease(uint32_t surfAddr);
    // Released (all counts 0, or its root's are); hidden from EnumSurfaces etc.
    static bool IsReleased(uint32_t surfAddr);
    // IDirectDraw*::GetGDISurface: the primary made through this DirectDraw
    // interface (else any primary), AddRef'd; DDERR_NOTFOUND without one.
    static int GetGDISurface(uint32_t ddraw, uint32_t outAddr);

    // IDirectDrawSurface4/7 Set/Get/FreePrivateData (dds_v7.cpp), and the
    // release of stored interfaces when the surface's last reference goes.
    static int SetPrivateData(uint32_t self, uint32_t guid, uint32_t data, uint32_t size, uint32_t flags);
    static int GetPrivateData(uint32_t self, uint32_t guid, uint32_t data, uint32_t sizePtr);
    static int FreePrivateData(uint32_t self, uint32_t guid);
    static void ReleasePrivateData(uint32_t self);
    static void RegisterSurface(uint32_t guestAddr, const InternalSurface& surface);
    // Guest memory for a surface's pixels, zeroed: a released surface's buffer once
    // it has been released long enough, else new guest heap.
    static uint32_t AllocSurfaceBuffer(uint32_t bytes);
    static void SetBackBuffer(uint32_t surfaceAddr, uint32_t backBufferAddr);
    static std::map<uint32_t, InternalSurface>& GetSurfaces() { return s_surfaces; }
    static std::map<uint32_t, uint32_t>& GetSurfaceWrappers() { return s_surfaceWrappers; }
    // The screen buffer of a live primary with this geometry, or 0.
    static uint32_t LivePrimaryBufferFor(uint32_t width, uint32_t height, uint32_t bpp, uint32_t pitch);
    // Takes the dirty mark of a primary and of every live primary sharing its
    // screen buffer; true when any was dirty.
    static bool ClaimPrimaryDirty(uint32_t primaryAddr);

private:
    static Guest* s_engine;
    static std::map<uint32_t, InternalSurface> s_surfaces;
    static std::map<uint32_t, uint32_t> s_surfaceWrappers;
    static uint32_t s_primarySurface;
    static uint32_t s_lastTouchedSurface;
    static uint64_t s_lastPrimaryFlipTicks;
};


} // namespace DDraw
