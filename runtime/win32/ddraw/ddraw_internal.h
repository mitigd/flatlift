#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>
#include <mutex>
#include <map>
#include <memory>
#include <atomic>
#include <thread>
#include <condition_variable>

// Forward declarations
namespace DDraw { class Guest; }

namespace DDraw {
class Guest;

// DirectDraw's emulated video-memory report.
uint32_t GetReportedVideoMemory();
int FillEmulatedDeviceIdentifier(uint32_t guestAddress, bool version7);

// The DirectDraw object an interface (any IDirectDraw or IDirect3D version)
// belongs to, named by the interface it was created as; per-object state
// (cooperative level, surface parent) is keyed by it. Unknown: itself.
uint32_t DirectDrawRoot(uint32_t iface);
// Return the IDirect3D* interface of `d3dVersion` (1, 2, 3, or 7) on the same
// DirectDraw object as `iface`. Returns 0 if incompatible, or `iface` if unknown.
uint32_t Direct3DInterfaceFor(uint32_t iface, int d3dVersion);
// A new DirectDraw object (DirectDrawCreate/Ex), created as `version`, holding
// one reference. dx7: made by DirectDrawCreateEx as IDirectDraw7.
void RegisterDirectDraw(uint32_t iface, int version, bool dx7);
// AddRef/Release of a DirectDraw or IDirect3D interface (false if `iface` isn't one).
bool DirectDrawAddRef(uint32_t iface, uint32_t& ref);
bool DirectDrawRelease(uint32_t iface, uint32_t& ref);
// IDirectDraw4/7::GetSurfaceFromDC (ddraw_main.cpp).
int DirectDrawGetSurfaceFromDC(uint32_t ddraw, uint32_t hdc, uint32_t outAddr, int version);

// --- DirectDraw Structures (Internal High-Version) ---

struct InternalPixelFormat {
    uint32_t dwSize;
    uint32_t dwFlags;
    uint32_t dwFourCC;
    uint32_t dwRGBBitCount;
    uint32_t dwRBitMask;
    uint32_t dwGBitMask;
    uint32_t dwBBitMask;
    uint32_t dwRGBAlphaBitMask;
};

struct InternalPaletteEntry {
    uint8_t peRed;
    uint8_t peGreen;
    uint8_t peBlue;
    uint8_t peFlags;
};

struct InternalPalette {
    InternalPaletteEntry entries[256];
    uint32_t dwFlags;
    uint32_t guestObjAddr;
    uint32_t refCount = 1;
    uint32_t heldDDraw = 0; // IDirectDraw4/7 that created it: referenced until the palette goes
};

struct SurfaceSnapshot {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t presentationViewportWidth = 0;
    uint32_t presentationViewportHeight = 0;
    uint32_t bpp = 0;
    uint32_t pitch = 0;
    std::vector<uint8_t> pixels;
    // Borrowed pixels (guest memory) used instead of `pixels` when set. Only valid
    // for the duration of the PresentSnapshot call, which presents synchronously.
    const uint8_t* external = nullptr;
    uint32_t paletteAddr = 0;
    uint32_t rBitMask = 0;
    uint32_t gBitMask = 0;
    uint32_t bBitMask = 0;
};

struct InternalClipper {
    uint32_t guestObjAddr = 0;
    uint32_t hWnd = 0;
    bool hasHwnd = false;
    bool clipListChanged = false;
    uint32_t clipRectCount = 0;
    // Store clip rects inline (max 64 rects, enough for most games)
    static constexpr uint32_t kMaxClipRects = 64;
    int32_t clipRects[kMaxClipRects * 4] = {}; // [left, top, right, bottom] pairs
    uint32_t clipRectCountActual = 0;
    uint32_t refCount = 1;
};

struct InternalSurface {
    int hostId = 0;           // Stable host-side ID for diagnostics
    uint32_t guestObjAddr = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bpp = 0;
    uint32_t pitch = 0;
    std::vector<uint8_t> pixels;
    std::vector<uint8_t> rgbaCachedPixels; // Buffer for pixel conversion (e.g. 8bpp/16bpp -> RGBA32)
    uint32_t guestBufferAddr = 0;
    // Bytes reserved at guestBufferAddr by AllocSurfaceBuffer (0: not ours to recycle).
    uint32_t guestBufferBytes = 0;
    bool isBackBuffer = false;
    bool isPrimary = false;
    std::atomic<bool> locked = false;
    bool wasLocked = false;
    bool lockReadOnly = false;
    int32_t lockX = 0, lockY = 0, lockW = 0, lockH = 0;
    bool isComplete = true;
    bool isLost = false; // Surface lost (mode change, resource reclaim)
    uint32_t paletteAddr = 0;
    uint32_t clipperAddr = 0; // Associated clipper
    uint32_t backBufferAddr = 0; // Address of attached back buffer (for flip chains) or next mip level
    uint32_t zBufferAddr = 0; // Attached DDSCAPS_ZBUFFER surface (AddAttachedSurface)
    uint32_t zBufferIface = 0; // Exact interface pointer passed to AddAttachedSurface for Z-buffer
    uint32_t attachedBackBufferIface = 0; // Exact interface pointer if explicitly attached to a flip chain
    bool createdAsBackBuffer = false; // Created with DDSCAPS_BACKBUFFER (preserved on detach)
    uint32_t mipMapCount = 0; // Levels from this surface down (mip chains only; 0 otherwise)
    uint32_t ddsCaps = 0; // Surface capabilities (DDSCAPS_3DDEVICE = 0x2000, etc.)
    uint32_t rBitMask = 0;
    uint32_t gBitMask = 0;
    uint32_t bBitMask = 0;
    uint32_t aBitMask = 0; // Non-zero only for DDPF_ALPHAPIXELS formats
    // DDPF_BUMPDUDV (| DDPF_BUMPLUMINANCE) for a bump-map texture; then r/g/bBitMask
    // hold the du, dv and luminance masks (the DDPIXELFORMAT unions).
    uint32_t bumpFormat = 0;
    // DXT1-5 FOURCC for a compressed texture (0 otherwise). Its blocks fill the start of
    // the guest buffer; bpp/pitch stay at the 16bpp layout that sizes that buffer.
    uint32_t fourCC = 0;
    // YUV FOURCC (YUY2, UYVY: packed, 16bpp storage; YV12, NV12: planar, 8bpp
    // luma pitch, the chroma planes after pitch*height). 0 otherwise.
    uint32_t yuvFourCC = 0;
    bool userMemory = false; // DDSD_LPSURFACE: the pixels live in the caller's buffer
    uint32_t ddsCaps2 = 0;  // DDSCAPS2.dwCaps2 the surface was created with (v4/v7)
    int ddVersion = 0;      // DirectDraw interface version that created it (1, 2, 4, 7)
    // Cube map root (the +X face): the other faces by index (DDSCAPS2_CUBEMAP_
    // POSITIVEX << i; [0] unused). Each face carries its own mip chain.
    uint32_t cubeFaces[6] = {};
    // COM identity and lifetime (surface_main.cpp, SurfaceAddRef/Release). The
    // base object is the interface of the creation version (IDirectDraw and
    // IDirectDraw2 make IDirectDrawSurface, 4 makes 4, 7 makes 7); other
    // versions are the cached wrapperVn. One count per version (index = 1, 2,
    // 3, 4, 7), IUnknown sharing version 1's, gamma control its own. A
    // standalone surface or complex root is released when all reach 0, with
    // everything created along with it (complexRoot names that root).
    uint32_t refs[8] = {};
    uint32_t gammaRefs = 0;
    bool released = false;
    uint32_t complexRoot = 0;
    bool refsInitialized = false; // SetCreationVersion ran: the set is recorded
    uint32_t heldDDraw = 0;       // IDirectDraw4/7 the surface holds a reference on (released with it)
    uint32_t gammaIface = 0;       // cached IDirectDrawGammaControl
    uint32_t texture1Iface = 0;    // cached IDirect3DTexture (count shared with the base)
    uint32_t texture2Iface = 0;    // cached IDirect3DTexture2
    uint32_t device1Iface = 0;     // its DX3 device (QueryInterface with a device GUID), part of it
    // Optional active viewport in a larger primary surface. Used by
    // title-specific shared GDI/DDraw presentation compatibility.
    uint32_t presentationViewportWidth = 0;
    uint32_t presentationViewportHeight = 0;
    
    // Color Key (Source)
    bool hasCKSrcBlt = false;
    uint32_t ckSrcBltLow = 0;
    uint32_t ckSrcBltHigh = 0;
    // Color Key (Destination)
    bool hasCKDestBlt = false;
    uint32_t ckDestBltLow = 0;
    uint32_t ckDestBltHigh = 0;

    // Parent DirectDraw object address (for GetDDInterface)
    uint32_t parentDDAddr = 0;
    uint32_t activeDC = 0;
    uint32_t lastDC = 0;

    // Private data store (SetPrivateData/GetPrivateData/FreePrivateData), keyed
    // by the full 16-byte GUID. With DDSPD_IUNKNOWNPOINTER, data holds the guest
    // interface pointer, which the surface holds a reference on.
    struct PrivateDataEntry {
        std::vector<uint8_t> data;
        bool iunknown = false;
    };
    std::map<std::string, PrivateDataEntry> privateData;

    // v4/v7 surface properties
    uint32_t uniquenessValue = 0;  // Incremented on each modification
    uint32_t priority = 0;         // Texture priority (0=default)
    uint32_t LOD = 0;              // LOD bias

    // COM version wrappers cached per surface
    uint32_t wrapperV1 = 0;
    uint32_t wrapperV2 = 0;
    uint32_t wrapperV3 = 0;
    uint32_t wrapperV4 = 0;
    uint32_t wrapperV7 = 0;

    // Deferred Present
    std::atomic<bool> isDirty = false;
    std::atomic<bool> everDirty = false;
    void MarkDirty() {
        isDirty.store(true, std::memory_order_relaxed);
        everDirty.store(true, std::memory_order_relaxed);
    }

    InternalSurface() = default;
    InternalSurface(const InternalSurface& other) {
        *this = other;
    }
    InternalSurface& operator=(const InternalSurface& other) {
        if (this != &other) {
            guestObjAddr = other.guestObjAddr;
            width = other.width;
            height = other.height;
            bpp = other.bpp;
            pitch = other.pitch;
            pixels = other.pixels;
            rgbaCachedPixels = other.rgbaCachedPixels;
            guestBufferAddr = other.guestBufferAddr;
            guestBufferBytes = other.guestBufferBytes;
            isBackBuffer = other.isBackBuffer;
            isPrimary = other.isPrimary;
            locked.store(other.locked.load(std::memory_order_relaxed), std::memory_order_relaxed);
            wasLocked = other.wasLocked;
            lockReadOnly = other.lockReadOnly;
            lockX = other.lockX; lockY = other.lockY;
            lockW = other.lockW; lockH = other.lockH;
            isComplete = other.isComplete;
            paletteAddr = other.paletteAddr;
            backBufferAddr = other.backBufferAddr;
            zBufferAddr = other.zBufferAddr;
            zBufferIface = other.zBufferIface;
            attachedBackBufferIface = other.attachedBackBufferIface;
            createdAsBackBuffer = other.createdAsBackBuffer;
            mipMapCount = other.mipMapCount;
            ddsCaps = other.ddsCaps;
            rBitMask = other.rBitMask;
            gBitMask = other.gBitMask;
            bBitMask = other.bBitMask;
            aBitMask = other.aBitMask;
            bumpFormat = other.bumpFormat;
            fourCC = other.fourCC;
            yuvFourCC = other.yuvFourCC;
            userMemory = other.userMemory;
            ddsCaps2 = other.ddsCaps2;
            ddVersion = other.ddVersion;
            std::copy(std::begin(other.cubeFaces), std::end(other.cubeFaces), std::begin(cubeFaces));
            std::copy(std::begin(other.refs), std::end(other.refs), std::begin(refs));
            gammaRefs = other.gammaRefs;
            released = other.released;
            complexRoot = other.complexRoot;
            refsInitialized = other.refsInitialized;
            heldDDraw = other.heldDDraw;
            gammaIface = other.gammaIface;
            texture1Iface = other.texture1Iface;
            texture2Iface = other.texture2Iface;
            device1Iface = other.device1Iface;
            hostId = other.hostId;
            hasCKSrcBlt = other.hasCKSrcBlt;
            ckSrcBltLow = other.ckSrcBltLow;
            ckSrcBltHigh = other.ckSrcBltHigh;
            hasCKDestBlt = other.hasCKDestBlt;
            ckDestBltLow = other.ckDestBltLow;
            ckDestBltHigh = other.ckDestBltHigh;
            isDirty.store(other.isDirty.load());
            everDirty.store(other.everDirty.load());
            wrapperV1 = other.wrapperV1;
            wrapperV2 = other.wrapperV2;
            wrapperV3 = other.wrapperV3;
            wrapperV4 = other.wrapperV4;
            wrapperV7 = other.wrapperV7;
        }
        return *this;
    }
};

struct InternalSurfaceDesc {
    uint32_t dwSize;
    uint32_t dwFlags;
    uint32_t dwHeight;
    uint32_t dwWidth;
    int32_t  lPitch;
    uint32_t dwBackBufferCount;
    uint32_t dwRefreshRate;
    uint32_t dwAlphaBitMask;
    uint32_t dwReserved;
    uint32_t lpSurface;
    uint32_t dwCKDestOverlayLow;
    uint32_t dwCKDestOverlayHigh;
    uint32_t dwCKDestBltLow;
    uint32_t dwCKDestBltHigh;
    uint32_t dwCKSrcOverlayLow;
    uint32_t dwCKSrcOverlayHigh;
    uint32_t dwCKSrcBltLow;
    uint32_t dwCKSrcBltHigh;
    InternalPixelFormat ddpfPixelFormat;
    uint32_t ddsCaps; // Simplified caps for internal use
    uint32_t dwTextureStage;
    uint32_t ddsCaps2; // DDSCAPS2.dwCaps2 (DDSURFACEDESC2 only)
};

// --- Shared state (extern — defined in core/ddraw_internal.cpp, used across core/ files) ---
extern bool g_coopCalled;
extern uint32_t g_lastCoopHwnd;
extern uint32_t g_lastCoopFlags;
extern bool g_lastCoopFullscreen;

extern uint32_t g_exclusiveOwner; // hwnd owning exclusive mode (0 = none)
// The exclusive-mode window lost the foreground: its video memory surfaces are
// lost and Restore fails with DDERR_WRONGMODE until it is active again.
extern bool g_exclusiveAppInactive;
// user32 calls this when a window becomes the active/foreground window.
void NotifyActivationChanged(uint32_t hwnd);
// The game left exclusive mode with SetCooperativeLevel(NULL, DDSCL_NORMAL): DirectDraw
// has no window until it names one again, so presentation must not adopt another.
extern bool g_ddrawDetached;

// --- Shared DDRAW constants & helpers (inline: safe in unity builds) ---
constexpr uint32_t kDDPCAPS_8BIT = 0x00000004;
constexpr uint32_t kDDPCAPS_ALLOW256 = 0x00000040;
constexpr uint32_t kDDSCAPS_BACKBUFFER = 0x00000004;
constexpr uint32_t kDDSCAPS_COMPLEX = 0x00000008;
constexpr uint32_t kDDSCAPS_FLIP = 0x00000010;
constexpr uint32_t kDDSCAPS_PRIMARYSURFACE = 0x00000200;
constexpr uint32_t kDDSCAPS_SYSTEMMEMORY = 0x00000800;
constexpr uint32_t kDDSCAPS_LOCALVIDMEM = 0x10000000;
constexpr uint32_t kDDSCAPS_VIDEOMEMORY = 0x00004000;
constexpr uint32_t kDDSCAPS2_CUBEMAP = 0x00000200;
constexpr uint32_t kDDSCAPS2_CUBEMAP_POSITIVEX = 0x00000400;
constexpr uint32_t kDDSCAPS2_CUBEMAP_ALLFACES = 0x0000FC00;
constexpr uint32_t kDDSCAPS2_MIPMAPSUBLEVEL = 0x00010000;

inline uint32_t StorageBppForMode(uint32_t bpp) { return bpp == 15 ? 16 : bpp; }
inline uint32_t BytesPerPixelForBpp(uint32_t bpp) {
    uint32_t sbpp = StorageBppForMode(bpp);
    return sbpp >= 8 ? sbpp / 8 : 1;
}
// DXT1-5 FOURCC codes ('DXTn'); anything else is not a supported compressed format.
inline bool IsDxtFourCC(uint32_t fourCC) {
    return fourCC >= 0x31545844 && fourCC <= 0x35545844 && (fourCC & 0x00FFFFFF) == 0x00545844;
}
constexpr uint32_t kFourCC_YUY2 = 0x32595559, kFourCC_UYVY = 0x59565955,
                   kFourCC_YV12 = 0x32315659, kFourCC_NV12 = 0x3231564E;
inline bool IsYuvFourCC(uint32_t f) {
    return f == kFourCC_YUY2 || f == kFourCC_UYVY || f == kFourCC_YV12 || f == kFourCC_NV12;
}
inline bool IsPlanarYuv(uint32_t f) { return f == kFourCC_YV12 || f == kFourCC_NV12; }
// Compressed surfaces report dwLinearSize (in the lPitch slot): 4x4 blocks of 8 bytes
// (DXT1) or 16 bytes (DXT2-5).
inline uint32_t DxtLinearSize(uint32_t fourCC, uint32_t width, uint32_t height) {
    const uint32_t blockBytes = fourCC == 0x31545844 ? 8 : 16;
    return std::max<uint32_t>(1, (width + 3) / 4) * std::max<uint32_t>(1, (height + 3) / 4) * blockBytes;
}
// --- end shared constants ---
// --- Palette helpers (inline: used in multiple TUs) ---
inline void SeedWin9xLogicalPalette(InternalPalette& palette) {
    for (auto& e : palette.entries) {
        e.peRed = 0;
        e.peGreen = 0;
        e.peBlue = 0;
        e.peFlags = 0;
    }

    const uint8_t static10[10][3] = {
        {0x00,0x00,0x00}, {0x80,0x00,0x00}, {0x00,0x80,0x00}, {0x80,0x80,0x00}, {0x00,0x00,0x80},
        {0x80,0x00,0x80}, {0x00,0x80,0x80}, {0xC0,0xC0,0xC0}, {0xC0,0xDC,0xC0}, {0xA6,0xCA,0xF0}
    };
    for (int i = 0; i < 10; ++i) {
        palette.entries[i].peRed = static10[i][0];
        palette.entries[i].peGreen = static10[i][1];
        palette.entries[i].peBlue = static10[i][2];
    }

    static const uint8_t levels[6] = {0x00, 0x33, 0x66, 0x99, 0xCC, 0xFF};
    int idx = 10;
    for (int r = 0; r < 6; ++r) {
        for (int g = 0; g < 6; ++g) {
            for (int b = 0; b < 6; ++b) {
                if (idx > 245) break;
                palette.entries[idx].peRed = levels[r];
                palette.entries[idx].peGreen = levels[g];
                palette.entries[idx].peBlue = levels[b];
                ++idx;
            }
        }
    }

    const uint8_t staticTail[10][3] = {
        {0xFF,0xFB,0xF0}, {0xA0,0xA0,0xA4}, {0x80,0x80,0x80}, {0xFF,0x00,0x00}, {0x00,0xFF,0x00},
        {0xFF,0xFF,0x00}, {0x00,0x00,0xFF}, {0xFF,0x00,0xFF}, {0x00,0xFF,0xFF}, {0xFF,0xFF,0xFF}
    };
    for (int i = 0; i < 10; ++i) {
        const int out = 246 + i;
        palette.entries[out].peRed = staticTail[i][0];
        palette.entries[out].peGreen = staticTail[i][1];
        palette.entries[out].peBlue = staticTail[i][2];
    }
}

inline bool IsAllZeroPalette(const InternalPalette& palette) {
    for (const auto& e : palette.entries) {
        if (e.peRed != 0 || e.peGreen != 0 || e.peBlue != 0 || e.peFlags != 0) {
            return false;
        }
    }
    return true;
}


// --- Internal Logic Wrapper ---

class DDrawInternal {
public:
    static void Initialize(Guest* engine);
    static void ServiceHostEvents();
    
    // DirectDraw Methods — public entry points (route through dispatch)
    static int SetCooperativeLevel(uint32_t hWnd, uint32_t dwFlags);
    // SetCooperativeLevel through one DirectDraw interface; remembers that
    // object's flags (the display state itself stays global).
    static int SetCooperativeLevelFor(uint32_t ddraw, uint32_t hWnd, uint32_t dwFlags, int ddVersion = 7);
    // That object's last successful flags, or -1 if it never set one.
    static int64_t CooperativeLevelOf(uint32_t ddraw);
    // The object was released: drop its level (and exclusive ownership).
    static void ForgetCooperativeLevel(uint32_t ddraw);
    static int SetDisplayMode(uint32_t width, uint32_t height, uint32_t bpp, uint32_t refreshRate, uint32_t flags);
    static int RestoreDisplayMode();
    static int GetDisplayMode(InternalSurfaceDesc& desc);
    // Depth of the current display mode as the guest sees it (GetDisplayMode,
    // and surfaces created without a pixel format).
    static uint32_t CurrentDisplayBpp();
    static int GetMonitorFrequency(uint32_t lpdwFreq);
    static int GetVerticalBlankStatus(uint32_t lpbIsInVB);
    static int WaitForVerticalBlank(uint32_t dwFlags, uint32_t hEvent);
    // ddraw: the DirectDraw interface creating it (0 if unknown), for checks
    // that depend on that object's own cooperative level.
    static int CreateSurface(const InternalSurfaceDesc& desc, uint32_t& guestObjAddr, uint32_t ddraw = 0);
    static int CreatePalette(uint32_t dwFlags, uint32_t colorArrayAddr, uint32_t& guestObjAddr);
    // IDirectDraw*::CreatePalette: Windows' checks (no aggregation, a cooperative
    // level set on this object), and a palette from IDirectDraw4/7 holds a
    // reference on that interface (refcount.c).
    // IDirectDraw*::GetFourCCCodes: the FOURCC formats CreateSurface implements.
    static int GetFourCCCodes(uint32_t countAddr, uint32_t codesAddr);
    static int CreatePaletteFor(uint32_t ddraw, int version, uint32_t dwFlags, uint32_t colorArrayAddr,
                                uint32_t outAddr, uint32_t outer);
    static int CreateClipper(uint32_t dwFlags, uint32_t& guestObjAddr);
    static int SetPalette(uint32_t guestSurfAddr, uint32_t guestPalAddr);
    static int EnumDisplayModes(uint32_t dwFlags, uint32_t guestDescAddr, uint32_t lpContext, uint32_t lpCallback, int version);

    // Internal implementations (called by HEL)
    static int DoCreateSurface(const InternalSurfaceDesc& desc, uint32_t& guestObjAddr);
    static int DoCreatePalette(uint32_t dwFlags, uint32_t colorArrayAddr, uint32_t& guestObjAddr);
    static int DoSetDisplayMode(uint32_t width, uint32_t height, uint32_t bpp, uint32_t refreshRate, uint32_t flags);
    static int DoWaitForVerticalBlank(uint32_t dwFlags, uint32_t hEvent);
    
    // Palette management
    static void RegisterPalette(uint32_t guestAddr, const InternalPalette& palette);
    static bool GetPalette(uint32_t guestAddr, InternalPalette& palette);
    static bool GetAnyPalette(InternalPalette& palette);
    static void UpdatePalette(uint32_t guestAddr, const InternalPalette& palette);
    static uint32_t PaletteAddRef(uint32_t guestAddr);
    static uint32_t PaletteRelease(uint32_t guestAddr);

    // Clipper management
    static void RegisterClipper(uint32_t guestAddr, const InternalClipper& clipper);
    static InternalClipper* GetClipper(uint32_t guestAddr);
    static uint32_t ClipperAddRef(uint32_t guestAddr);
    static uint32_t ClipperRelease(uint32_t guestAddr);
    
    // Structure mapping helpers
    static void MapPixelFormatToGuest(uint32_t guestAddr, const InternalPixelFormat& pf);
    static void FillCaps(uint32_t guestAddr, uint32_t size);

    // Global state accessors (careful with threading)
    static std::recursive_mutex& GetMutex();
    static uint32_t GetHwnd();
    
    // Deferred Present
    static void StartDeferredPresentThread();
    static void StopDeferredPresentThread();
    static void PresentSnapshot(const SurfaceSnapshot& snapshot);

    // Engine access for DirectDraw interface implementations
    static Guest* s_engine;
    
private:
    static std::recursive_mutex s_mutex;
    static uint32_t s_hwnd;
    static uint32_t s_bpp;
    static uint32_t s_prevModeWidth;
    static uint32_t s_prevModeHeight;
    static uint32_t s_prevModeBpp;
    static bool s_hasSavedMode;
    static std::map<uint32_t, InternalPalette> s_palettes;
    static std::map<uint32_t, InternalClipper> s_clippers;

    // Deferred Present threading
    static std::unique_ptr<std::thread> s_flushThread;
    static std::atomic<bool> s_stopFlushThread;
};

} // namespace DDraw
