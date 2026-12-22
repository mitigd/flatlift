#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#include "ddraw_internal.h"
#include "ddraw_interfaces.h"
#include "boundary.hpp"
#if FL_HAS_WHPX
#include "../../execution/WhpxEngine.h"
#endif
#include "diagnostics/log.h"
#include "surface_main.h"
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <vector>

namespace DDraw {

namespace {
constexpr uint32_t kDDPCAPS_8BIT = 0x00000004;

bool UsesWin9xLogicalPalette(const InternalPalette& palette) {
    if ((palette.dwFlags & kDDPCAPS_8BIT) == 0) return false;
    // Only the per-game override uses the 236-entry logical layout: the
    // render path shifts pixel indices (+10) solely in that case.  A plain
    // 8-bit palette without DDPCAPS_ALLOW256 still exposes all 256 entries
    // in exclusive mode (Virtua Fighter 2 sets 10..252 and draws its HUD
    // font from 236+), so clamping it would leave those entries black.
    return User32::GetInstance() && User32::GetInstance()->GetGameSettings().forceWin9xLogicalPalette;
}

uint32_t PaletteSlotForApiIndex(const InternalPalette& palette, uint32_t apiIndex) {
    if (!UsesWin9xLogicalPalette(palette)) return apiIndex;
    // API index IS the palette slot in standard Win9x convention.
    // The render path already shifts pixel values (0-235 → slots 10-245).
    // No additional offset here — that would double-account.
    // Games using compact (start=0) convention can use forceWin9xLogicalPalette.
    return apiIndex;
}
}

static uint32_t PaletteHash(const InternalPalette& palette) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < 256; ++i) {
        h ^= palette.entries[i].peRed;   h *= 16777619u;
        h ^= palette.entries[i].peGreen; h *= 16777619u;
        h ^= palette.entries[i].peBlue;  h *= 16777619u;
        h ^= palette.entries[i].peFlags; h *= 16777619u;
    }
    return h;
}

static void LogPaletteSample(const char* tag, uint32_t palAddr, uint32_t base, uint32_t count, const InternalPalette& palette) {
    if (count == 0 || base >= 256) return;
    const uint32_t e0 = base;
    const uint32_t e1 = (base + 1 < 256) ? (base + 1) : e0;
    const uint32_t e2 = (base + 2 < 256) ? (base + 2) : e1;
    const auto& p0 = palette.entries[e0];
    const auto& p1 = palette.entries[e1];
    const auto& p2 = palette.entries[e2];
    LOG_INFO << "[DDPV1] " << tag << " pal=0x" << std::hex << palAddr << std::dec
             << " base=" << base << " count=" << count
             << " sample: [" << e0 << "]=" << (int)p0.peRed << "," << (int)p0.peGreen << "," << (int)p0.peBlue
             << " [" << e1 << "]=" << (int)p1.peRed << "," << (int)p1.peGreen << "," << (int)p1.peBlue
             << " [" << e2 << "]=" << (int)p2.peRed << "," << (int)p2.peGreen << "," << (int)p2.peBlue
             << std::endl;
}

// IDirectDrawPalette stubs
uint32_t DDPV1_QueryInterface(uint32_t self, uint32_t riid, uint32_t* ppvObj) {
    LOG_INFO << "[DDPV1] QueryInterface" << std::endl;
    return 0x80004002; // E_NOINTERFACE
}

uint32_t DDPV1_AddRef(uint32_t self) {
    LOG_INFO << "[DDPV1] AddRef pal=0x" << std::hex << self << std::dec << std::endl;
    return DDrawInternal::PaletteAddRef(self);
}

uint32_t DDPV1_Release(uint32_t self) {
    LOG_INFO << "[DDPV1] Release pal=0x" << std::hex << self << std::dec << std::endl;
    return DDrawInternal::PaletteRelease(self);
}

uint32_t DDPV1_GetCaps(uint32_t self, uint32_t* lpCaps) {
    LOG_INFO << "[DDPV1] GetCaps" << std::endl;
    return 0; // DD_OK
}

uint32_t DDPV1_GetEntries(uint32_t self, uint32_t dwFlags, uint32_t dwBase, uint32_t dwNumEntries, uint32_t lpEntries) {
    LOG_INFO << "[DDPV1] GetEntries pal=0x" << std::hex << self << std::dec
             << " flags=0x" << std::hex << dwFlags << std::dec
             << " base=" << dwBase << " count=" << dwNumEntries
             << " out=0x" << std::hex << lpEntries << std::dec << std::endl;

    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine || !lpEntries) return 0x80004005; // E_FAIL
    if (dwBase >= 256 || dwNumEntries == 0) return 0;

    InternalPalette palette;
    if (!DDrawInternal::GetPalette(self, palette)) {
        LOG_INFO << "[DDPV1] GetEntries: palette 0x" << std::hex << self << std::dec << " not found" << std::endl;
        return 0x80004005;
    }

    uint8_t* outPtr = engine->GetPointer(lpEntries);
    if (!outPtr) return 0x80004005;

    const uint32_t logicalEntries = UsesWin9xLogicalPalette(palette) ? 236u : 256u;
    if (dwBase >= logicalEntries) return 0;
    const uint32_t safeCount = (dwBase + dwNumEntries > logicalEntries) ? (logicalEntries - dwBase) : dwNumEntries;
    for (uint32_t i = 0; i < safeCount; ++i) {
        const auto& e = palette.entries[PaletteSlotForApiIndex(palette, dwBase + i)];
        uint8_t* dst = outPtr + i * 4;
        dst[0] = e.peRed;
        dst[1] = e.peGreen;
        dst[2] = e.peBlue;
        dst[3] = e.peFlags;
    }

#if LOGGING_ENABLED
    const uint32_t ph = PaletteHash(palette);
    LOG_INFO << "[DDPV1] GetEntries base=" << dwBase << " count=" << safeCount
             << " hash=0x" << std::hex << ph << std::dec << std::endl;
    LogPaletteSample("GetEntriesSnapshot", self, dwBase, safeCount, palette);
#endif
    return 0; // DD_OK
}

uint32_t DDPV1_Initialize(uint32_t self, uint32_t lpDD, uint32_t dwFlags) {
    LOG_INFO << "[DDPV1] Initialize" << std::endl;
    return 0; // DD_OK
}

uint32_t DDPV1_SetEntries(uint32_t self, uint32_t dwFlags, uint32_t dwStartingEntry, uint32_t dwCount, uint32_t lpEntries) {
    LOG_INFO << "[DDPV1] SetEntries pal=0x" << std::hex << self << std::dec
             << " flags=0x" << std::hex << dwFlags << std::dec
             << " start=" << dwStartingEntry << " count=" << dwCount
             << " entries=0x" << std::hex << lpEntries << std::dec << std::endl;
    
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine || !lpEntries) return 0x80004005; // E_FAIL
    std::lock_guard<std::recursive_mutex> paletteLock(DDrawInternal::GetMutex());
    
    if (dwStartingEntry >= 256 || dwCount == 0) {
        return 0; // DD_OK
    }

    // Read palette entries from guest memory
    uint8_t* guestPtr = engine->GetPointer(lpEntries);
    if (!guestPtr) return 0x80004005;
    
    // Update the internal palette
    uint32_t guestPaletteAddr = self; // The self pointer is the palette object address
    InternalPalette palette;
    if (DDrawInternal::GetPalette(guestPaletteAddr, palette)) {
        const uint32_t logicalEntries = UsesWin9xLogicalPalette(palette) ? 236u : 256u;
        if (dwStartingEntry >= logicalEntries) {
            return 0;
        }
        const uint32_t safeCount = (dwStartingEntry + dwCount > logicalEntries) ? (logicalEntries - dwStartingEntry) : dwCount;
        bool changed = false;

        LOG_INFO << "[DDPV1] SetEntriesUpdating palette 0x" << std::hex << guestPaletteAddr << std::dec
                  << " start=" << dwStartingEntry << " count=" << safeCount << std::endl;
        const bool lockEndpoints = !UsesWin9xLogicalPalette(palette) &&
                                   (palette.dwFlags & 0x00000004u) && !(palette.dwFlags & 0x00000040u);
        for (uint32_t i = 0; i < safeCount; i++) {
            const uint32_t idx = dwStartingEntry + i;
            if (lockEndpoints && (idx == 0 || idx == 255)) {
                continue;
            }
            uint8_t* entryPtr = guestPtr + (i * 4);
            auto& dst = palette.entries[PaletteSlotForApiIndex(palette, idx)];
            // PALETTEENTRY layout: { peRed, peGreen, peBlue, peFlags } — byte[0]=R, byte[1]=G, byte[2]=B
            const uint8_t r = entryPtr[0];
            const uint8_t g = entryPtr[1];
            const uint8_t b = entryPtr[2];
            const uint8_t f = entryPtr[3]; // Preserve guest peFlags
            if (dst.peRed != r || dst.peGreen != g || dst.peBlue != b || dst.peFlags != f) {
                dst.peRed = r;
                dst.peGreen = g;
                dst.peBlue = b;
                dst.peFlags = f; // Preserve guest flags (PC_RESERVED, PC_NOCOLLAPSE, etc.)
                changed = true;
            }
            // Sync DDraw palette entry to the WHPX VGA DAC when that backend is
            // available.  The portable engines do not expose a host DAC.
#if FL_HAS_WHPX
            if (auto* whpx = dynamic_cast<WhpxEngine*>(engine)) {
                whpx->SetDacPaletteEntry((uint8_t)(dwStartingEntry + i), r, g, b);
            }
#endif

#if LOGGING_ENABLED
            if (i < 4) {
                 LOG_INFO << "[DDPV1]   Entry[" << (dwStartingEntry + i) << "]: R=" 
                           << (int)r << " G=" << (int)g 
                           << " B=" << (int)b << std::endl;
            }
#endif
        }

        // Many titles spam SetEntries with identical data; avoid cascading work.
        if (!changed) {
            return 0; // DD_OK
        }

        DDrawInternal::UpdatePalette(guestPaletteAddr, palette);
#if LOGGING_ENABLED
        const uint32_t ph = PaletteHash(palette);
        LOG_INFO << "[DDPV1] SetEntriesUpdating hash=0x" << std::hex << ph << std::dec << std::endl;
        LogPaletteSample("SetEntriesApplied", guestPaletteAddr, dwStartingEntry, dwCount, palette);

        // Dump the palette once when it first reaches near-full brightness,
        // so we see the actual loaded colors rather than a faint fade step.
        static bool s_fullBrightDumped = false;
        if (!s_fullBrightDumped) {
            uint8_t maxVal = 0;
            for (uint32_t ci = 0; ci < 256; ++ci) {
                const auto& me = palette.entries[ci];
                if (me.peRed   > maxVal) maxVal = me.peRed;
                if (me.peGreen > maxVal) maxVal = me.peGreen;
                if (me.peBlue  > maxVal) maxVal = me.peBlue;
            }
            if (maxVal > 200) {
                s_fullBrightDumped = true;
                LOG_INFO << "[DDPV1] FULL-BRIGHT palette hash=0x" << std::hex << ph << std::dec
                          << " maxVal=" << (int)maxVal << " full dump:" << std::endl;
                for (int ci = 0; ci < 256; ++ci) {
                    const auto& ce = palette.entries[ci];
                    if (ce.peRed || ce.peGreen || ce.peBlue) {
                        LOG_INFO << "[DDPV1]  [" << ci << "] R=" << (int)ce.peRed
                                  << " G=" << (int)ce.peGreen << " B=" << (int)ce.peBlue << std::endl;
                    }
                }
            }
        }
#endif

        // Mark all surfaces using this palette as dirty so they re-render with new colors.
        // Then immediately trigger a present (same pattern as Blt/Flip) so the palette change
        // is visible on THIS frame rather than waiting for the next Blt.  The mutex lock is
        // scoped so it is released before RenderDirectDrawFrame tries to acquire it.
        bool hasPrimary = false;
        for (auto& pair : DDrawSurfaceInternal::GetSurfaces()) {
            if (pair.second.paletteAddr == guestPaletteAddr) {
                pair.second.MarkDirty();
                if (pair.second.isPrimary) hasPrimary = true;
            }
        }
        // Authorise the palette-driven present through the game-override
        // central gate (presentOnPeekMessage/GetMessage).  Palette changes
        // must present immediately so screen transitions (fades) show each
        // palette step without stale-color flashes.
        if (hasPrimary && DDraw::ShouldPresentDirectDrawNow(false)) {
            User32::s_presentAllowedByGameOverride = true;
            DDraw::RenderDirectDrawFrame();
            User32::s_presentAllowedByGameOverride = false;
        }
    } else {
        LOG_INFO << "[DDPV1] SetEntries: FAILED to find palette 0x" << std::hex << guestPaletteAddr << std::dec << std::endl;
    }
    
    return 0; // DD_OK
}

void CreateIDirectDrawPaletteV1(uint32_t objAddr) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine) return;

    uint32_t vtable = ::guest::alloc(7 * 4);
    
    auto reg = [&](int idx, const char* name, auto hostStub, uint32_t args) {
        uint32_t guestAddr = engine->RegisterStub("ddpal_v1", name, hostStub, args);
        engine->Write32(vtable + (idx * 4), guestAddr);
    };

    reg(IDDP_QueryInterface, "QueryInterface", DDPV1_QueryInterface, 3);
    reg(IDDP_AddRef, "AddRef", DDPV1_AddRef, 1);
    reg(IDDP_Release, "Release", DDPV1_Release, 1);
    reg(IDDP_GetCaps, "GetCaps", DDPV1_GetCaps, 2);
    reg(IDDP_GetEntries, "GetEntries", DDPV1_GetEntries, 5);
    reg(IDDP_Initialize, "Initialize", DDPV1_Initialize, 3);
    reg(IDDP_SetEntries, "SetEntries", DDPV1_SetEntries, 5);
    
    // AddRef/Release run in the guest on the count at palette+4. Release at 1 (or
    // 0) jumps to the host stub, which frees the palette.
    #ifndef FL_STATIC_LIFT
    static const bool inlineEnabled = [] { const char* e = std::getenv("FL_INLINE_PALETTE"); return !(e && e[0] == '0'); }();
    static DDraw::Guest* s_builtFor = nullptr;
    static uint32_t s_addRef = 0, s_release = 0;
    if (inlineEnabled && s_builtFor != engine) {
        s_builtFor = engine;
        const uint32_t trapAddRef = engine->Read32(vtable + IDDP_AddRef * 4);
        const uint32_t trapRelease = engine->Read32(vtable + IDDP_Release * 4);
        const std::vector<uint8_t> addRef = {
            0x8B, 0x4C, 0x24, 0x04,             // mov ecx, [esp+4]
            0x8B, 0x41, 0x04,                   // mov eax, [ecx+4]
            0x40,                               // inc eax
            0x89, 0x41, 0x04,                   // mov [ecx+4], eax
            0xC2, 0x04, 0x00,                   // ret 4
        };
        std::vector<uint8_t> release = {
            0x8B, 0x4C, 0x24, 0x04,             // 00: mov ecx, [esp+4]
            0x8B, 0x41, 0x04,                   // 04: mov eax, [ecx+4]
            0x83, 0xF8, 0x01,                   // 07: cmp eax, 1
            0x76, 0x07,                         // 0a: jbe host
            0x48,                               // 0c: dec eax
            0x89, 0x41, 0x04,                   // 0d: mov [ecx+4], eax
            0xC2, 0x04, 0x00,                   // 10: ret 4
            0xB8, 0, 0, 0, 0,                   // 13: host: mov eax, Release trap
            0xFF, 0xE0,                         // 18: jmp eax
        };
        std::memcpy(&release[0x14], &trapRelease, 4);
        (void)trapAddRef;
        s_addRef = engine->RegisterInlineStub("ddpal_v1", "AddRef", addRef, 4);
        s_release = engine->RegisterInlineStub("ddpal_v1", "Release", release, 4);
    }
    if (s_addRef) engine->Write32(vtable + IDDP_AddRef * 4, s_addRef);
    if (s_release) engine->Write32(vtable + IDDP_Release * 4, s_release);

    #endif
    engine->Write32(objAddr, vtable);
}

} // namespace DDraw
