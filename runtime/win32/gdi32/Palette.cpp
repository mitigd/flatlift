// Description: Palette creation, selection, entries, animation, system palette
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

void* CreatePalette(const void* plpal) {
    LOG_INFO << "[GDI32] CreatePalette(plpal=0x" << std::hex << (uint32_t)(uintptr_t)plpal << std::dec << ")" << std::endl;
    if (!plpal) return 0;
    const uint8_t* ptr = (const uint8_t*)guest::ptr((uintptr_t)plpal);
    if (!ptr) return 0;
    
    // uint16_t version = *(uint16_t*)ptr;
    uint16_t numEntries = *(uint16_t*)(ptr + 2);
    
    uint32_t handle = s_nextPaletteHandle++;
    
    // Wrap around if we exceed the palette handle range (0x5000-0x6000)
    if (s_nextPaletteHandle >= 0x6000) {
        s_nextPaletteHandle = 0x5000;
    }
    
    GdiPalette pal;
    pal.handle = handle;
    
    const uint8_t* entries = ptr + 4;
    for (int i=0; i<numEntries; i++) {
        uint32_t pe = *(uint32_t*)(entries + i*4);
        pal.entries.push_back(pe);
        // Log first few entries for debugging
        if (i < 4) {
            uint8_t r = pe & 0xFF;
            uint8_t g = (pe >> 8) & 0xFF;
            uint8_t b = (pe >> 16) & 0xFF;
            LOG_INFO << "[GDI32] CreatePalette entry[" << i << "]: R=" << (int)r << " G=" << (int)g << " B=" << (int)b << std::endl;
        }
    }
    s_palettes[handle] = pal;
    s_lastCreatedGdiPalette = handle;  // Track for DirectDraw fallback
    LOG_INFO << "[GDI32] Created Palette 0x" << std::hex << handle << " with " << std::dec << numEntries << " entries" << std::endl;
    return (void*)(uintptr_t)handle;
}

void* SelectPalette(void* hdc, void* hPal, int bForceBkgd) {
    LOG_INFO << "[GDI32] SelectPalette(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", hPal=0x" << (uint32_t)(uintptr_t)hPal << std::dec << ", bForceBkgd=" << bForceBkgd << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    uint32_t palHandle = (uint32_t)(uintptr_t)hPal;
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return 0;
    
    uint32_t old = it->second.selectedPalette ? it->second.selectedPalette : 0xF00F; // DEFAULT_PALETTE
    it->second.selectedPalette = palHandle;
    LOG_INFO << "[GDI32] SelectPalette: DC=0x" << std::hex << dcHandle << " Pal=0x" << palHandle << " (Old=0x" << old << ")" << std::dec << std::endl;
    return (void*)(uintptr_t)old;
}

static bool BuildSystemPalette(uint8_t sysPal[256][4]);

uint32_t RealizePalette(void* hdc) {
    LOG_INFO << "[GDI32] RealizePalette(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = s_deviceContexts.find(dcHandle);
    if (it != s_deviceContexts.end() && it->second.selectedPalette != 0) {
        s_lastRealizedPalette = it->second.selectedPalette;
        LOG_INFO << "[GDI32] RealizePalette: Tracking 0x" << std::hex << s_lastRealizedPalette << " as last realized" << std::dec << std::endl;

        // On a palettized display a realization that changes the system palette is
        // announced to every top-level window with WM_PALETTECHANGED (wParam = the
        // window that caused it). Code that caches GetSystemPaletteEntries, such as
        // a video library mapping its frames to system indices, re-reads it then.
        const bool palettized = (User32::display_mode().bpp > 0 && User32::display_mode().bpp <= 8);
        static bool s_announcing = false;
        if (palettized && !s_announcing) {
            static uint8_t s_announced[256][4];
            static bool s_haveAnnounced = false;
            uint8_t sysPal[256][4];
            BuildSystemPalette(sysPal);
            if (!s_haveAnnounced || memcmp(sysPal, s_announced, sizeof(sysPal)) != 0) {
                memcpy(s_announced, sysPal, sizeof(sysPal));
                s_haveAnnounced = true;
                const uint32_t causer = it->second.targetWindow;
                LOG_INFO << "[GDI32] RealizePalette: system palette changed, WM_PALETTECHANGED from hwnd="
                         << causer << std::endl;
                s_announcing = true;
                User32::SendMessageA((void*)(uintptr_t)0xFFFF, 0x0311 /* WM_PALETTECHANGED */, causer, 0);
                s_announcing = false;
                // The handlers may have realized palettes of their own.
                it = s_deviceContexts.find(dcHandle);
                if (it == s_deviceContexts.end()) return 0;
            }
        }
        // Palette-based titles often depend on realization cadence even without explicit flips.
        if (DDraw::ShouldPresentDirectDrawNow(true)) {
            DDraw::RenderDirectDrawFrame();
        }
        auto palIt = s_palettes.find(s_lastRealizedPalette);
        if (palIt != s_palettes.end()) {
            return (uint32_t)std::min<size_t>(palIt->second.entries.size(), 236);
        }
        return 1;
    }
    return 0;
}

uint32_t SetPaletteEntries(void* hpal, uint32_t iStart, uint32_t cEntries, const void* pppe) {
    LOG_INFO << "[GDI32] SetPaletteEntries(hpal=0x" << std::hex << (uint32_t)(uintptr_t)hpal << std::dec << ", iStart=" << iStart << ", cEntries=" << cEntries << ")" << std::endl;
    uint32_t palHandle = (uint32_t)(uintptr_t)hpal;
    auto it = s_palettes.find(palHandle);
    if (it == s_palettes.end()) return 0;
    
    if (!pppe) return 0;
    
    const uint8_t* entries = (const uint8_t*)guest::ptr((uintptr_t)pppe);
    if (!entries) return 0;
    
    // Resize palette if needed
    if (iStart + cEntries > it->second.entries.size()) {
        it->second.entries.resize(iStart + cEntries, 0);
    }
    
    // Copy palette entries (each entry is 4 bytes: R, G, B, Flags)
    for (uint32_t i = 0; i < cEntries; i++) {
        uint32_t entry = *(uint32_t*)(entries + i * 4);
        it->second.entries[iStart + i] = entry;
    }

    // Make palette updates visible immediately for 8bpp DirectDraw front buffers.
    if (DDraw::ShouldPresentDirectDrawNow(true)) {
        DDraw::RenderDirectDrawFrame();
    }
    
    return cEntries; // Return number of entries set
}

static void GetDefaultPalette20(uint8_t out[20][3]) {
    static const uint8_t def20[20][3] = {
        {0x00,0x00,0x00}, {0x80,0x00,0x00}, {0x00,0x80,0x00}, {0x80,0x80,0x00}, {0x00,0x00,0x80},
        {0x80,0x00,0x80}, {0x00,0x80,0x80}, {0xC0,0xC0,0xC0}, {0xC0,0xDC,0xC0}, {0xA6,0xCA,0xF0},
        {0xFF,0xFB,0xF0}, {0xA0,0xA0,0xA4}, {0x80,0x80,0x80}, {0xFF,0x00,0x00}, {0x00,0xFF,0x00},
        {0xFF,0xFF,0x00}, {0x00,0x00,0xFF}, {0xFF,0x00,0xFF}, {0x00,0xFF,0xFF}, {0xFF,0xFF,0xFF}
    };
    memcpy(out, def20, sizeof(def20));
}

uint32_t GetPaletteEntries(void* hPal, uint32_t iStartIndex, uint32_t nEntries, void* pppe) {
    uint32_t handle = (uint32_t)(uintptr_t)hPal;
    LOG_INFO << "[GDI32] GetPaletteEntries(hPal=0x" << std::hex << handle << ", iStartIndex=" << std::dec << iStartIndex << ", nEntries=" << nEntries << ")" << std::endl;

    if (handle == 0xF00F) { // DEFAULT_PALETTE
        if (!pppe) return 20;
        if (iStartIndex >= 20) return 0;
        uint32_t count = std::min(nEntries, 20u - iStartIndex);
        {
            uint8_t* ptr = guest::ptr((uintptr_t)pppe);
            if (ptr) {
                uint8_t def20[20][3];
                GetDefaultPalette20(def20);
                for (uint32_t i = 0; i < count; i++) {
                    ptr[i * 4 + 0] = def20[iStartIndex + i][0];
                    ptr[i * 4 + 1] = def20[iStartIndex + i][1];
                    ptr[i * 4 + 2] = def20[iStartIndex + i][2];
                    ptr[i * 4 + 3] = 0;
                }
            }
        }
        return count;
    }

    if (s_palettes.find(handle) == s_palettes.end()) return 0;
    
    const GdiPalette& pal = s_palettes[handle];
    if (!pppe) return (uint32_t)pal.entries.size();
    if (iStartIndex >= pal.entries.size()) return 0;
    
    uint32_t count = nEntries;
    if (iStartIndex + count > pal.entries.size()) {
        count = (uint32_t)pal.entries.size() - iStartIndex;
    }
    
    {
        uint8_t* ptr = guest::ptr((uintptr_t)pppe);
        if (ptr) {
            for (uint32_t i = 0; i < count; i++) {
                uint32_t entry = pal.entries[iStartIndex + i];
                ptr[i * 4 + 0] = (entry >> 0) & 0xFF;  // R
                ptr[i * 4 + 1] = (entry >> 8) & 0xFF;  // G
                ptr[i * 4 + 2] = (entry >> 16) & 0xFF; // B
                ptr[i * 4 + 3] = (entry >> 24) & 0xFF; // peFlags
            }
        }
    }
    
    return count;
}

void RefreshIndexedWindows(uint32_t palette); // gdi32/Helpers.cpp

uint32_t AnimatePalette(void* hPal, uint32_t iStartIndex, uint32_t nEntries, const void* pppe) {
    uint32_t handle = (uint32_t)(uintptr_t)hPal;
    LOG_INFO << "[GDI32] AnimatePalette(hPal=0x" << std::hex << handle << ", iStartIndex=" << std::dec << iStartIndex << ", nEntries=" << nEntries << ")" << std::endl;
    
    if (s_palettes.find(handle) == s_palettes.end()) return 0;
    
    GdiPalette& pal = s_palettes[handle];
    
    if (pppe) {
        const uint8_t* ptr = guest::ptr((uintptr_t)pppe);
        if (ptr) {
            for (uint32_t i = 0; i < nEntries; i++) {
                if (iStartIndex + i >= pal.entries.size()) pal.entries.resize(iStartIndex + i + 1);
                
                uint8_t r = ptr[i * 4 + 0];
                uint8_t g = ptr[i * 4 + 1];
                uint8_t b = ptr[i * 4 + 2];
                // Keep peFlags: realization reads PC_RESERVED/PC_NOCOLLAPSE.
                // Every entry animates: EarthSiege 2's DBSIM animates a palette
                // with no PC_RESERVED entries at all and relies on it.
                uint32_t& entry = pal.entries[iStartIndex + i];
                entry = (entry & 0xFF000000u) | (b << 16) | (g << 8) | r;
            }
            s_lastRealizedPalette = handle;
        }
    }

    {
        auto pit = s_palettes.find(handle);
        if (pit != s_palettes.end() && pit->second.entries.size() > 235) {
            const auto& e = pit->second.entries;
            LOG_INFO << "[GDI32] AnimatePalette result: [0]=0x" << std::hex << (e[0] & 0xFFFFFF)
                     << " [1]=0x" << (e[1] & 0xFFFFFF) << " [10]=0x" << (e[10] & 0xFFFFFF)
                     << " [235]=0x" << (e[235] & 0xFFFFFF)
                     << " flags[0,1,10,235]=" << (e[0] >> 24) << "," << (e[1] >> 24) << ","
                     << (e[10] >> 24) << "," << (e[235] >> 24) << std::dec << std::endl;
        }
    }

    // Recolour pixels already drawn through this palette (see Helpers.cpp).
    RefreshIndexedWindows(handle);
    
    return nEntries;
}

uint32_t GetSystemPaletteUse(void* hdc) {
    LOG_INFO << "[GDI32] GetSystemPaletteUse(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    return 1; // SYSPAL_STATIC
}

uint32_t SetSystemPaletteUse(void* hdc, uint32_t uUsage) {
    LOG_INFO << "[GDI32] SetSystemPaletteUse(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc 
              << ", uUsage=" << std::dec << uUsage << ")" << std::endl;
    return 1; // Return previous usage: SYSPAL_STATIC
}

// The palettized display's system palette, as Win9x lays it out: 0..9 and
// 246..255 the static colours, 10..245 the realized logical palette (or the
// 6x6x6 cube before any is realized). Returns whether a realized palette was used.
static bool BuildSystemPalette(uint8_t sysPal[256][4]) {
    memset(sysPal, 0, 256 * 4);
    const uint8_t static10[10][3] = {
        {0x00,0x00,0x00}, {0x80,0x00,0x00}, {0x00,0x80,0x00}, {0x80,0x80,0x00}, {0x00,0x00,0x80},
        {0x80,0x00,0x80}, {0x00,0x80,0x80}, {0xC0,0xC0,0xC0}, {0xC0,0xDC,0xC0}, {0xA6,0xCA,0xF0}
    };
    for (int i = 0; i < 10; ++i) {
        sysPal[i][0] = static10[i][0];
        sysPal[i][1] = static10[i][1];
        sysPal[i][2] = static10[i][2];
    }
    static const uint8_t levels[6] = {0x00, 0x33, 0x66, 0x99, 0xCC, 0xFF};
    int idx = 10;
    for (int r = 0; r < 6; ++r) {
        for (int g = 0; g < 6; ++g) {
            for (int b = 0; b < 6; ++b) {
                if (idx > 245) break;
                sysPal[idx][0] = levels[r];
                sysPal[idx][1] = levels[g];
                sysPal[idx][2] = levels[b];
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
        sysPal[out][0] = staticTail[i][0];
        sysPal[out][1] = staticTail[i][1];
        sysPal[out][2] = staticTail[i][2];
    }

    // The realized logical palette owns slots 10..245, as RealizePalette lays
    // it out on an 8bpp display. WinG-style renderers (EarthSiege 2's DBSIM)
    // read this back into their DIB colour table every frame, so returning the
    // fixed cube instead scrambled every colour.
    auto palIt = s_lastRealizedPalette ? s_palettes.find(s_lastRealizedPalette) : s_palettes.end();
    if (palIt != s_palettes.end()) {
        static uint32_t s_loggedFlagsFor = 0;
        if (s_loggedFlagsFor != palIt->first) {
            s_loggedFlagsFor = palIt->first;
            int reserved = 0, nocollapse = 0, explicitF = 0, plain = 0;
            for (uint32_t pe : palIt->second.entries) {
                const uint8_t f = (uint8_t)(pe >> 24);
                if (f & 0x02) explicitF++; else if (f & 0x01) reserved++; else if (f & 0x04) nocollapse++; else plain++;
            }
            LOG_INFO << "[GDI32] Realized palette 0x" << std::hex << palIt->first << std::dec
                     << " flags: reserved=" << reserved << " nocollapse=" << nocollapse
                     << " explicit=" << explicitF << " plain=" << plain << std::endl;
        }
        auto rgbOf = [&](int slot) { return (uint32_t)sysPal[slot][0] | ((uint32_t)sysPal[slot][1] << 8) | ((uint32_t)sysPal[slot][2] << 16); };
        std::vector<int> used;  // slots holding a colour an unflagged entry may reuse
        for (int i = 0; i < 10; ++i) { used.push_back(i); used.push_back(246 + i); }
        int nextFree = 10;
        const auto& logical = palIt->second.entries;
        if (logical.size() >= 256) {
            // A full palette realizes as an identity palette: slot i shows entry
            // i. WinG-style renderers index the read-back palette directly, and
            // collapsing DBSIM's duplicate (unflagged) blacks shifted every
            // later colour, speckling the view with the static tail colours.
            for (int i = 10; i <= 245; ++i) {
                const uint32_t rgb = logical[i] & 0x00FFFFFFu;
                sysPal[i][0] = (uint8_t)(rgb & 0xFF);
                sysPal[i][1] = (uint8_t)((rgb >> 8) & 0xFF);
                sysPal[i][2] = (uint8_t)((rgb >> 16) & 0xFF);
            }
            nextFree = 246;  // Skip the partial-palette layout below.
        }
        for (uint32_t pe : logical) {
            if (nextFree > 245) break;
            const uint32_t rgb = pe & 0x00FFFFFFu;
            const uint8_t flags = (uint8_t)(pe >> 24);
            if (flags & 0x02) continue;  // PC_EXPLICIT: names an existing system slot
            if (!(flags & (0x01 | 0x04))) {  // neither PC_RESERVED nor PC_NOCOLLAPSE: may collapse
                bool matched = false;
                for (int slot : used) {
                    if (rgbOf(slot) == rgb) { matched = true; break; }
                }
                if (matched) continue;
            }
            if (nextFree > 245) break;
            sysPal[nextFree][0] = (uint8_t)(rgb & 0xFF);
            sysPal[nextFree][1] = (uint8_t)((rgb >> 8) & 0xFF);
            sysPal[nextFree][2] = (uint8_t)((rgb >> 16) & 0xFF);
            used.push_back(nextFree++);
        }
    }
    return palIt != s_palettes.end();
}

uint32_t GetSystemPaletteEntries(void* hdc, uint32_t iStartIndex, uint32_t nEntries, void* lppe) {
    LOG_INFO << "[GDI32] GetSystemPaletteEntries(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << ", iStart=" << std::dec << iStartIndex << ", nEntries=" << nEntries << ")" << std::endl;
    
    if (!lppe) return 256;
    if (iStartIndex >= 256 || nEntries == 0) return 0;

    uint8_t* entries = guest::ptr((uintptr_t)lppe);
    if (!entries) return 0;

    const uint32_t numToFill = std::min(nEntries, 256u - iStartIndex);

    const bool isPalettized = (User32::display_mode().bpp > 0 && User32::display_mode().bpp <= 8);
    if (!isPalettized) {
        uint8_t def20[20][3];
        GetDefaultPalette20(def20);
        uint8_t sysPal[256][4] = {};
        for (int i = 0; i < 10; ++i) {
            sysPal[i][0] = def20[i][0];
            sysPal[i][1] = def20[i][1];
            sysPal[i][2] = def20[i][2];
            sysPal[246 + i][0] = def20[10 + i][0];
            sysPal[246 + i][1] = def20[10 + i][1];
            sysPal[246 + i][2] = def20[10 + i][2];
        }
        for (uint32_t i = 0; i < numToFill; ++i) {
            const uint32_t src = iStartIndex + i;
            entries[i * 4 + 0] = sysPal[src][0];
            entries[i * 4 + 1] = sysPal[src][1];
            entries[i * 4 + 2] = sysPal[src][2];
            entries[i * 4 + 3] = 0;
        }
        return 0; // Non-palettized device: fills static entries and returns 0
    }

    uint8_t sysPal[256][4];
    const bool realized = BuildSystemPalette(sysPal);

    for (uint32_t i = 0; i < numToFill; ++i) {
        const uint32_t src = iStartIndex + i;
        entries[i * 4 + 0] = sysPal[src][0];
        entries[i * 4 + 1] = sysPal[src][1];
        entries[i * 4 + 2] = sysPal[src][2];
        entries[i * 4 + 3] = 0;
    }
    LOG_INFO << "[GDI32] GetSystemPaletteEntries: static colours + "
             << (realized ? "realized palette" : "default cube") << std::endl;
    return numToFill;
}

int ResizePalette(void* hpal, uint32_t n) {
    LOG_INFO << "[GDI32] ResizePalette(hpal=0x" << std::hex << (uint32_t)(uintptr_t)hpal << std::dec << ", n=" << n << ")" << std::endl;
    if (n == 0) return 0;
    uint32_t handle = (uint32_t)(uintptr_t)hpal;
    auto it = s_palettes.find(handle);
    if (it != s_palettes.end()) {
        it->second.entries.resize(n, 0); // pad with black if growing
        return 1;
    }
    return 0;
}

uint32_t GetNearestPaletteIndex(void* hpal, uint32_t crColor) {
    LOG_INFO << "[GDI32] GetNearestPaletteIndex(hpal=0x" << std::hex << (uint32_t)(uintptr_t)hpal << ", color=0x" << crColor << std::dec << ")" << std::endl;
    uint32_t h = (uint32_t)(uintptr_t)hpal;
    auto it = s_palettes.find(h);
    if (it == s_palettes.end()) return 0;

    uint8_t r = crColor & 0xFF;
    uint8_t g = (crColor >> 8) & 0xFF;
    uint8_t b = (crColor >> 16) & 0xFF;

    int minDistance = 1000000;
    uint32_t bestIndex = 0;

    for (size_t i = 0; i < it->second.entries.size(); i++) {
        uint32_t pe = it->second.entries[i];
        int dr = r - (pe & 0xFF);
        int dg = g - ((pe >> 8) & 0xFF);
        int db = b - ((pe >> 16) & 0xFF);
        int dist = dr*dr + dg*dg + db*db;
        if (dist < minDistance) {
            minDistance = dist;
            bestIndex = (uint32_t)i;
            if (dist == 0) break;
        }
    }
    return bestIndex;
}

int UpdateColors(void* hdc) {
    LOG_INFO << "[GDI32] UpdateColors(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    return 1; // TRUE
}

} // namespace Gdi32
