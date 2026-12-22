#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
// IDirectDrawClipper Implementation
#include "boundary.hpp"
#include "ddraw_internal.h"
#include "surface_main.h"
#include <iostream>
#include <cstring>
#include <array>
#include <vector>
#include <algorithm>
#include "diagnostics/log.h"
#include "ddraw_errors.h"

// --- Local helpers ---

// Parse RGNDATA from guest memory and store RECTs in InternalClipper
// RGNDATA layout: RGNDATAHEADER (32 bytes) + RECT array
static bool ReadRgnDataIntoClipper(uint32_t rgnDataAddr, DDraw::InternalClipper& clipper) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!engine || !rgnDataAddr) return false;

    uint8_t* ptr = engine->GetPointer(rgnDataAddr);
    if (!ptr) return false;

    uint32_t dwSize = *(uint32_t*)(ptr + 0);
    uint32_t nCount = *(uint32_t*)(ptr + 8);

    if (nCount == 0) return true; // empty region

    uint32_t rectsToStore = nCount;
    if (rectsToStore > DDraw::InternalClipper::kMaxClipRects) {
        LOG_INFO << "[DDrawClipper] Warning: truncating " << nCount << " clip rects to "
                 << DDraw::InternalClipper::kMaxClipRects << std::endl;
        rectsToStore = DDraw::InternalClipper::kMaxClipRects;
    }

    // RGNDATAHEADER.dwSize includes header size. RECT array starts at offset dwSize.
    uint32_t rectDataOffset = (dwSize >= 32) ? dwSize : 32;
    uint8_t* rectData = ptr + rectDataOffset;

    for (uint32_t i = 0; i < rectsToStore; i++) {
        clipper.clipRects[i * 4 + 0] = *(int32_t*)(rectData + i * 16 + 0);
        clipper.clipRects[i * 4 + 1] = *(int32_t*)(rectData + i * 16 + 4);
        clipper.clipRects[i * 4 + 2] = *(int32_t*)(rectData + i * 16 + 8);
        clipper.clipRects[i * 4 + 3] = *(int32_t*)(rectData + i * 16 + 12);
    }

    clipper.clipRectCountActual = rectsToStore;
    clipper.clipListChanged = true;
    return true;
}

// --- IDirectDrawClipper Functions ---

static uint32_t MyClipper_QueryInterface(void* self, void* riid, void** ppv) { 
    return 0x80004002; // E_NOINTERFACE 
}

static uint32_t MyClipper_AddRef(void* self) { 
    uint32_t addr = (uint32_t)(uintptr_t)self;
    return DDraw::DDrawInternal::ClipperAddRef(addr);
}

static uint32_t MyClipper_Release(void* self) { 
    uint32_t addr = (uint32_t)(uintptr_t)self;
    LOG_INFO << "[DDrawClipper] Release clipper=0x" << std::hex << addr << std::dec << std::endl; 
    return DDraw::DDrawInternal::ClipperRelease(addr);
}

// The window's client area in screen coordinates (a window clipper's clip list).
static bool WindowClientOnScreen(uint32_t hwnd, int32_t rect[4]) {
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    static uint32_t scratch = 0;
    if (!engine) return false;
    if (!scratch) scratch = ::guest::alloc(16);
    if (!scratch || !User32::GetClientRect((void*)(uintptr_t)hwnd, (void*)(uintptr_t)scratch)) return false;
    User32::MapWindowPoints((void*)(uintptr_t)hwnd, nullptr, (void*)(uintptr_t)scratch, 2);
    for (int i = 0; i < 4; i++) rect[i] = (int32_t)engine->Read32(scratch + i * 4);
    return true;
}

// GetClipList(lpRect, lpClipList, lpdwSize): the clip list as RGNDATA (RDH_RECTANGLES),
// optionally intersected with lpRect. A NULL lpClipList asks for the size.
static int MyClipper_GetClipList(void* self, void* pRect, void* pRgn, void* pSize) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalClipper* clipper = DDraw::DDrawInternal::GetClipper(addr);
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (!clipper || !engine) return DDERR_INVALIDPARAMS;
    if (!pSize) return DDERR_INVALIDPARAMS;

    LOG_INFO << "[DDrawClipper] GetClipList clipper=0x" << std::hex << addr
             << " rects=" << std::dec << clipper->clipRectCountActual << " hwnd=0x" << std::hex
             << clipper->hWnd << std::dec << std::endl;

    std::vector<std::array<int32_t, 4>> rects;
    if (clipper->hasHwnd) {
        // A window clipper clips to the window's client area on screen; a
        // destroyed window has none (E_FAIL, ddraw test_clipper_blt).
        std::array<int32_t, 4> r{};
        if (!User32::IsWindow((void*)(uintptr_t)clipper->hWnd) || !WindowClientOnScreen(clipper->hWnd, r.data()))
            return DDERR_GENERIC;
        if (r[0] < r[2] && r[1] < r[3]) rects.push_back(r);
    } else {
        if (clipper->clipRectCountActual == 0) return DDERR_NOCLIPLIST;
        for (uint32_t i = 0; i < clipper->clipRectCountActual; i++)
            rects.push_back({clipper->clipRects[i * 4 + 0], clipper->clipRects[i * 4 + 1],
                             clipper->clipRects[i * 4 + 2], clipper->clipRects[i * 4 + 3]});
    }
    if (pRect) {
        const uint8_t* rp = engine->GetPointer((uint32_t)(uintptr_t)pRect);
        if (!rp) return DDERR_INVALIDPARAMS;
        const int32_t* c = (const int32_t*)rp;
        std::vector<std::array<int32_t, 4>> clipped;
        for (const auto& r : rects) {
            std::array<int32_t, 4> o{std::max(r[0], c[0]), std::max(r[1], c[1]), std::min(r[2], c[2]), std::min(r[3], c[3])};
            if (o[0] < o[2] && o[1] < o[3]) clipped.push_back(o);
        }
        rects.swap(clipped);
    }

    const uint32_t needed = 32 + (uint32_t)rects.size() * 16; // RGNDATAHEADER + RECTs
    if (!pRgn) {
        engine->Write32((uint32_t)(uintptr_t)pSize, needed);
        return DD_OK;
    }
    if (engine->Read32((uint32_t)(uintptr_t)pSize) < needed) {
        engine->Write32((uint32_t)(uintptr_t)pSize, needed);
        return DDERR_REGIONTOOSMALL;
    }
    uint8_t* out = engine->GetPointer((uint32_t)(uintptr_t)pRgn);
    if (!out) return DDERR_INVALIDPARAMS;
    int32_t bound[4] = {0, 0, 0, 0};
    for (size_t i = 0; i < rects.size(); i++) {
        const auto& r = rects[i];
        if (i == 0) { for (int k = 0; k < 4; k++) bound[k] = r[k]; }
        else {
            bound[0] = std::min(bound[0], r[0]); bound[1] = std::min(bound[1], r[1]);
            bound[2] = std::max(bound[2], r[2]); bound[3] = std::max(bound[3], r[3]);
        }
        std::memcpy(out + 32 + i * 16, r.data(), 16);
    }
    *(uint32_t*)(out + 0) = 32;                            // dwSize
    *(uint32_t*)(out + 4) = 1;                             // iType = RDH_RECTANGLES
    *(uint32_t*)(out + 8) = (uint32_t)rects.size();        // nCount
    *(uint32_t*)(out + 12) = (uint32_t)rects.size() * 16;  // nRgnSize
    std::memcpy(out + 16, bound, 16);                      // rcBound
    clipper->clipListChanged = false;
    return DD_OK;
}

static int MyClipper_GetHWnd(void* self, void** phWnd) { 
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalClipper* clipper = DDraw::DDrawInternal::GetClipper(addr);
    if (!clipper) return 0x80004005;

    LOG_INFO << "[DDrawClipper] GetHWnd clipper=0x" << std::hex << addr
             << " hwnd=0x" << clipper->hWnd << std::dec << std::endl;

    if (!clipper->hasHwnd) return DDERR_NOCLIPLIST;
    if (phWnd && DDraw::Host::GetEngine()) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)phWnd, clipper->hWnd);
    }
    return 0; // DD_OK
}

static int MyClipper_Initialize(void* self, void* lpDD, uint32_t dwFlags) { 
    LOG_INFO << "[DDrawClipper] Initialize clipper=0x" << std::hex << (uint32_t)(uintptr_t)self << std::dec << std::endl;
    return 0; // DD_OK
}

static int MyClipper_IsClipListChanged(void* self, void* pChanged) { 
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalClipper* clipper = DDraw::DDrawInternal::GetClipper(addr);
    if (!clipper) return 0x80004005;

    if (pChanged && DDraw::Host::GetEngine()) {
        uint32_t val = clipper->clipListChanged ? 1u : 0u;
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)pChanged, val);
    }
    return 0; // DD_OK
}

static int MyClipper_SetClipList(void* self, void* pRgn, uint32_t dwFlags) { 
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalClipper* clipper = DDraw::DDrawInternal::GetClipper(addr);
    if (!clipper) return 0x80004005;

    LOG_INFO << "[DDrawClipper] SetClipList clipper=0x" << std::hex << addr
             << " rgn=0x" << (uint32_t)(uintptr_t)pRgn
             << " flags=0x" << dwFlags << std::dec << std::endl;

    if (dwFlags & ~0x1) {
        return DDERR_INVALIDPARAMS;
    }
    // A window clipper's list is the window's; it can't be set (test_clipper_blt).
    if (clipper->hasHwnd) return DDERR_CLIPPERISUSINGHWND;

    if (pRgn == nullptr) {
        // NULL region means clear the clip list
        clipper->clipRectCountActual = 0;
        clipper->clipListChanged = true;
        return 0; // DD_OK
    }

    if (!ReadRgnDataIntoClipper((uint32_t)(uintptr_t)pRgn, *clipper)) {
        return 0x80004005;
    }

    return 0; // DD_OK
}

static int MyClipper_SetHWnd(void* self, uint32_t dwFlags, void* hWnd) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    DDraw::InternalClipper* clipper = DDraw::DDrawInternal::GetClipper(addr);
    if (!clipper) return 0x80004005;

    LOG_INFO << "[DDrawClipper] SetHWnd clipper=0x" << std::hex << addr
             << " hwnd=0x" << (uint32_t)(uintptr_t)hWnd << std::dec << std::endl;

    clipper->hWnd = (uint32_t)(uintptr_t)hWnd;
    clipper->hasHwnd = (hWnd != nullptr);
    clipper->clipListChanged = true;
    return 0; // DD_OK
}

// --- CreateClipper: Creates IDirectDrawClipper object ---
int DDraw::MyDD_CreateClipper(void* self, uint32_t dwFlags, void** lplpDDClipper, void* pUnkOuter) {
    LOG_INFO << "[DDraw] IDirectDraw::CreateClipper" << std::endl;
    
    if (!lplpDDClipper || !DDraw::Host::GetEngine()) return 0x80004005;
    
    // Allocate clipper object
    uint32_t clipperObj = ::guest::alloc(4);
    uint32_t vtable = ::guest::alloc(9 * 4);
    
    auto regClip = [&](int index, const char* name, auto func, int argCount) {
        uint32_t addr = DDraw::Host::GetEngine()->RegisterStub("ddclipper_obj", name, func, argCount);
        DDraw::Host::GetEngine()->Write32(vtable + (index * 4), addr);
    };
    
    regClip(0, "QueryInterface", MyClipper_QueryInterface, 3);
    regClip(1, "AddRef", MyClipper_AddRef, 1);
    regClip(2, "Release", MyClipper_Release, 1);
    regClip(3, "GetClipList", MyClipper_GetClipList, 4);
    regClip(4, "GetHWnd", MyClipper_GetHWnd, 2);
    regClip(5, "Initialize", MyClipper_Initialize, 3);
    regClip(6, "IsClipListChanged", MyClipper_IsClipListChanged, 2);
    regClip(7, "SetClipList", MyClipper_SetClipList, 3);
    regClip(8, "SetHWnd", MyClipper_SetHWnd, 3);
    
    DDraw::Host::GetEngine()->Write32(clipperObj, vtable);
    
    // Register clipper in our state
    DDraw::InternalClipper clipper;
    clipper.guestObjAddr = clipperObj;
    clipper.hWnd = 0;
    clipper.hasHwnd = false;
    clipper.clipListChanged = false;
    clipper.clipRectCountActual = 0;
    clipper.refCount = 1;
    DDraw::DDrawInternal::RegisterClipper(clipperObj, clipper);
    
    if (lplpDDClipper) {
        *lplpDDClipper = (void*)(uintptr_t)clipperObj;
    }
    
    LOG_INFO << "[DDraw] Created clipper at 0x" << std::hex << clipperObj << std::dec << std::endl;
    return 0; // DD_OK
}
