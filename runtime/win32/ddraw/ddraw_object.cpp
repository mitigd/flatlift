#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#define NOMINMAX
#include <iostream>
#include <iomanip>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <cstring>
#include <SDL3/SDL.h>

#include "boundary.hpp"
#include <iostream>
#include "diagnostics/log.h"
#include "ddraw_interfaces.h"
#include "ddraw_internal.h"
#include "surface_main.h"
#include "d3d_internal.h"

#include <mutex>
#include <memory>
#include <map>

// Shared AddRef/Release — per-object refcounting
namespace {
std::map<uint32_t, uint32_t> s_refs;
std::mutex s_refMutex;
}

uint32_t DDraw::MyDD_AddRef(void* self) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    if (!addr) return 0;
    // Surfaces keep per-version counts on the surface itself.
    if (DDraw::DDrawSurfaceInternal::GetSurface(addr)) return DDraw::DDrawSurfaceInternal::SurfaceAddRef(addr);
    uint32_t ddRef = 0;
    if (DDraw::DirectDrawAddRef(addr, ddRef)) return ddRef;
    std::lock_guard<std::mutex> lock(s_refMutex);
    uint32_t ref = ++s_refs[addr];
    return ref;
}

uint32_t DDraw::MyDD_Release(void* self) {
    uint32_t addr = (uint32_t)(uintptr_t)self;
    if (!addr) return 0;
    if (DDraw::DDrawSurfaceInternal::GetSurface(addr)) return DDraw::DDrawSurfaceInternal::SurfaceRelease(addr);
    uint32_t ddRef = 0;
    if (DDraw::DirectDrawRelease(addr, ddRef)) return ddRef;
    uint32_t ref;
    {
        std::lock_guard<std::mutex> lock(s_refMutex);
        auto it = s_refs.find(addr);
        if (it == s_refs.end()) return 0;
        ref = --it->second;
        if (ref == 0) s_refs.erase(it);
    }
    return ref;
}

// These are now handled by versioned interface files (IDirectDraw_v1.cpp, etc.)
// and shared internal logic (DDrawInternal.cpp, DDrawSurfaceInternal.cpp).

struct MyGUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];

    bool operator==(const MyGUID& other) const {
        return memcmp(this, &other, sizeof(MyGUID)) == 0;
    }
};

static const MyGUID IID_IDirectDraw  = {0x6C14DB80, 0xA733, 0x11CE, {0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60}};
static const MyGUID IID_IDirectDraw2 = {0xB3A6F3E0, 0x2B43, 0x11CF, {0xA2, 0xDE, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56}};
static const MyGUID IID_IDirect3D    = {0x3BBA0080, 0x2421, 0x11CF, {0xA3, 0x1A, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56}};
static const MyGUID IID_IDirectDraw4 = {0x9c59509a, 0x39bd, 0x11d1, {0x8c, 0x4a, 0x00, 0xc0, 0x4f, 0xd9, 0x30, 0xc5}};
static const MyGUID IID_IDirectDraw7 = {0x15e65ec0, 0x3b9c, 0x11d2, {0xb9, 0x2f, 0x00, 0x60, 0x97, 0x97, 0xea, 0x5b}};
static const MyGUID IID_IDirect3D7   = {0xf5049e77, 0x4861, 0x11d2, {0xa4, 0x07, 0x00, 0xa0, 0xc9, 0x06, 0x29, 0xa8}};
static const MyGUID IID_IDirect3D5   = {0xb18b10e6, 0x3e44, 0x11d1, {0xa3, 0xa1, 0x00, 0xaa, 0x00, 0xb9, 0x33, 0x56}};



static const MyGUID IID_IDirectDrawSurface  = {0x6C14DB81, 0xA733, 0x11CE, {0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60}};
static const MyGUID IID_IDirectDrawSurface2 = {0x57805885, 0x6EEC, 0x11CF, {0x94, 0x41, 0xA8, 0x23, 0x03, 0xC1, 0x0E, 0x27}};
static const MyGUID IID_IDirectDrawSurface3 = {0xDA044E00, 0x69B2, 0x11D0, {0xA1, 0xD5, 0x00, 0xAA, 0x00, 0xB8, 0xDF, 0xBB}};
static const MyGUID IID_IDirectDrawSurface4 = {0x0B2B8630, 0xAD35, 0x11D0, {0x8E, 0xA6, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B}};
static const MyGUID IID_IDirectDrawSurface7 = {0x06675a80, 0x3b9b, 0x11d2, {0xb9, 0x2f, 0x00, 0x60, 0x97, 0x97, 0xea, 0x5b}};
// Wait, user's log had {BB223240-E72B-11D0-A9B4-00AA00C0993E} for D3D7? 
// Let's use the one from the log just in case.
static const MyGUID IID_IDirect3D2    = {0x6AAE1EC1, 0x662A, 0x11D0, {0x88, 0x9D, 0x00, 0xAA, 0x00, 0xBB, 0xB7, 0x6A}};
static const MyGUID IID_IDirect3D3    = {0xBB223240, 0xE72B, 0x11D0, {0xA9, 0xB4, 0x00, 0xAA, 0x00, 0xC0, 0x99, 0x3E}};
static const MyGUID IID_IDirectDrawGammaControl = {0x69C11C3E, 0xB46B, 0x11D1, {0xAD, 0x7A, 0x00, 0xC0, 0x4F, 0xC2, 0x9B, 0x4E}}; 
// IDirectDrawColorControl (not GammaControl)
static const MyGUID IID_IDirectDrawColorControl = {0x4B9F0EE0, 0x0D7E, 0x11D0, {0x9B, 0x06, 0x00, 0xA0, 0xC9, 0x03, 0xA3, 0xB8}};
static const MyGUID IID_IUnknown = {0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static const MyGUID IID_IDirect3DTexture  = {0x2CDCD9E0, 0x25A0, 0x11CF, {0xA3, 0x1A, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56}};
static const MyGUID IID_IDirect3DTexture2 = {0x93281502, 0x8CF8, 0x11D0, {0x89, 0xAB, 0x00, 0xA0, 0xC9, 0x05, 0x41, 0x29}};

// D3D v1 creates its device by QueryInterface on the render surface with one of these.
static const MyGUID IID_IDirect3DRGBDevice  = {0xA4665C60, 0x2673, 0x11CF, {0xA3, 0x1A, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56}};
static const MyGUID IID_IDirect3DHALDevice  = {0x84E63DE0, 0x46AA, 0x11CF, {0x81, 0x6F, 0x00, 0x00, 0xC0, 0x20, 0x15, 0x6E}};
static const MyGUID IID_IDirect3DRampDevice = {0xF2086B20, 0x259F, 0x11CF, {0xA3, 0x1A, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56}};
static const MyGUID IID_IDirect3DMMXDevice  = {0x881949A1, 0xD6F3, 0x11D0, {0x89, 0xAB, 0x00, 0xA0, 0xC9, 0x05, 0x41, 0x29}};

// Last IDirect3D (v1) handed out, so a surface-QI device can answer GetDirect3D.
static uint32_t s_lastDirect3DV1 = 0;

// The IDirect3D (v1) of each DirectDraw interface, made on first use. Windows has
// one per DirectDraw object: QI(IID_IDirect3D) returns it, and a device created
// by QI on one of its surfaces reports it from GetDirect3D. (Keyed by interface
// address: the HLE's DirectDraw versions are separate objects for now.)
static std::map<uint32_t, uint32_t> s_direct3DV1ByDDraw;

// --- DirectDraw object identity and lifetime ---
// One record per DirectDraw object: its interface per version (made once by QI,
// then the same pointer every time), a reference count per version, and its
// IDirect3D interfaces, which count on a DirectDraw version (LinkedDDVersion).
// The object is released when every count reaches 0.
namespace {
struct DDrawObject {
    uint32_t root = 0;        // the interface it was created as
    int rootVersion = 1;
    uint32_t iface[8] = {};   // IDirectDraw by version 1, 2, 4, 7
    uint32_t refs[8] = {};
    uint32_t d3d[8] = {};     // IDirect3D by version 1, 2, 3, 7
    bool dx7 = false;         // DirectDrawCreateEx(IDirectDraw7): no IDirect3D 1-3
    bool released = false;
};
struct IfaceInfo {
    std::shared_ptr<DDrawObject> obj;
    int ddVersion = 1;        // the count this interface uses
    bool d3d = false;
};
std::map<uint32_t, IfaceInfo> s_ddIfaces;
std::recursive_mutex s_ddMutex;

// The DirectDraw count an IDirect3D uses: an IDirectDraw7 object's IDirect3D7
// is IDirectDraw7's; an older object's IDirect3D 1-3 are all IDirectDraw's
// (refcount.c test_iface_refcnt / test_d3d_ifaces).
int LinkedDDVersion(int d3dVersion) { return d3dVersion == 7 ? 7 : 1; }

IfaceInfo* LookupDD(uint32_t iface) {
    auto it = s_ddIfaces.find(iface);
    return it == s_ddIfaces.end() ? nullptr : &it->second;
}

uint32_t DDInterface(const std::shared_ptr<DDrawObject>& obj, int v) {
    if (!obj->iface[v]) {
        const uint32_t iface = ::guest::alloc(4);
        switch (v) {
        case 1: DDraw::CreateIDirectDrawV1(iface); break;
        case 2: DDraw::CreateIDirectDrawV2(iface); break;
        case 4: DDraw::CreateIDirectDrawV4(iface); break;
        default: DDraw::CreateIDirectDrawV7(iface); break;
        }
        obj->iface[v] = iface;
        s_ddIfaces[iface] = IfaceInfo{obj, v, false};
    }
    return obj->iface[v];
}

uint32_t D3DInterface(const std::shared_ptr<DDrawObject>& obj, int v) {
    if (!obj->d3d[v]) {
        const uint32_t iface = ::guest::alloc(4);
        switch (v) {
        case 1: DDraw::CreateIDirect3DV1(iface); break;
        case 2: DDraw::CreateIDirect3DV2(iface); break;
        case 3: DDraw::CreateIDirect3DV3(iface); break;
        default: DDraw::CreateIDirect3DV7(iface); break;
        }
        obj->d3d[v] = iface;
        s_ddIfaces[iface] = IfaceInfo{obj, LinkedDDVersion(v), true};
    }
    return obj->d3d[v];
}

// The last reference went. An exclusive-mode owner gives the display back.
void ReleaseDirectDrawObject(DDrawObject& obj) {
    obj.released = true;
    const int64_t level = DDraw::DDrawInternal::CooperativeLevelOf(obj.root);
    LOG_INFO << "[DDraw] DirectDraw object 0x" << std::hex << obj.root << std::dec << " released" << std::endl;
    if (level >= 0 && (level & 0x10)) DDraw::DDrawInternal::RestoreDisplayMode(); // DDSCL_EXCLUSIVE
    DDraw::DDrawInternal::ForgetCooperativeLevel(obj.root);
}
} // namespace

void DDraw::RegisterDirectDraw(uint32_t iface, int version, bool dx7) {
    std::lock_guard<std::recursive_mutex> lock(s_ddMutex);
    auto obj = std::make_shared<DDrawObject>();
    obj->root = iface;
    obj->rootVersion = version;
    obj->iface[version] = iface;
    obj->refs[version] = 1;
    obj->dx7 = dx7;
    s_ddIfaces[iface] = IfaceInfo{obj, version, false};
}

uint32_t DDraw::DirectDrawRoot(uint32_t iface) {
    std::lock_guard<std::recursive_mutex> lock(s_ddMutex);
    IfaceInfo* info = LookupDD(iface);
    return info ? info->obj->root : iface;
}

uint32_t DDraw::Direct3DInterfaceFor(uint32_t iface, int d3dVersion) {
    std::lock_guard<std::recursive_mutex> lock(s_ddMutex);
    IfaceInfo* info = LookupDD(iface);
    if (!info) return iface;
    if (info->obj->dx7 != (d3dVersion == 7)) return 0;
    return D3DInterface(info->obj, d3dVersion);
}

bool DDraw::DirectDrawAddRef(uint32_t iface, uint32_t& ref) {
    std::lock_guard<std::recursive_mutex> lock(s_ddMutex);
    IfaceInfo* info = LookupDD(iface);
    if (!info) return false;
    ref = ++info->obj->refs[info->ddVersion];
    return true;
}

bool DDraw::DirectDrawRelease(uint32_t iface, uint32_t& ref) {
    std::shared_ptr<DDrawObject> dead;
    {
        std::lock_guard<std::recursive_mutex> lock(s_ddMutex);
        IfaceInfo* info = LookupDD(iface);
        if (!info) return false;
        uint32_t& count = info->obj->refs[info->ddVersion];
        if (count == 0) {
            LOG_INFO << "[DDraw] Release of DirectDraw interface 0x" << std::hex << iface << std::dec
                     << " with no references" << std::endl;
            ref = 0;
            return true;
        }
        ref = --count;
        bool all = true;
        for (uint32_t r : info->obj->refs) if (r) all = false;
        if (all && !info->obj->released) dead = info->obj;
    }
    if (dead) ReleaseDirectDrawObject(*dead);
    return true;
}

static uint32_t Direct3DV1For(uint32_t ddraw) {
    std::lock_guard<std::recursive_mutex> lock(s_ddMutex);
    IfaceInfo* info = LookupDD(ddraw);
    if (!info) {
        DDraw::RegisterDirectDraw(ddraw, 1, false);
        info = LookupDD(ddraw);
    }
    return D3DInterface(info->obj, 1);
}

static std::string GUIDToString(const void* guid) {
    if (!guid) return "NULL";
    uint32_t* p = (uint32_t*)guid;
    char buf[64];
    sprintf(buf, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", 
        p[0], ((uint16_t*)p)[2], ((uint16_t*)p)[3], 
        ((uint8_t*)p)[8], ((uint8_t*)p)[9], ((uint8_t*)p)[10], ((uint8_t*)p)[11],
        ((uint8_t*)p)[12], ((uint8_t*)p)[13], ((uint8_t*)p)[14], ((uint8_t*)p)[15]);
    return buf;
}

// --- Surface QueryInterface Implementation ---
// Surfaces should only support surface-related interfaces, not DirectDraw or ColorControl interfaces
int DDraw::MyDDS_QueryInterface(void* self, void* riid, void** ppvObj) {
    if (!DDraw::Host::GetEngine() || !riid || !ppvObj) return 0x80070057; // E_INVALIDARG
    
    uint8_t* guidPtr = DDraw::Host::GetEngine()->GetPointer((uint64_t)(uintptr_t)riid);
    std::string guidStr = GUIDToString(guidPtr);
    
    uint32_t ppvObjAddr = (uint32_t)(uintptr_t)ppvObj;
    uint32_t initialVal = 0xDEADBEEF;
    if (DDraw::Host::GetEngine() && DDraw::Host::GetEngine()->IsValidRead(ppvObjAddr)) {
        initialVal = DDraw::Host::GetEngine()->Read32(ppvObjAddr);
    }
    uint32_t retAddr = DDraw::Host::GetEngine() ? DDraw::Host::GetEngine()->GetCurrentReturnAddress() : 0;
    LOG_INFO << "[DDrawSurface] IDirectDrawSurface::QueryInterface requesting " << guidStr 
             << " self=" << self 
             << " riid=" << riid 
             << " ppvObj=0x" << std::hex << ppvObjAddr 
             << " initialVal=0x" << initialVal 
             << " retAddr=0x" << retAddr << std::dec << std::endl;
             
    if (DDraw::Host::GetEngine() && retAddr != 0) {
        LOG_INFO << "  [DDrawSurface] Guest code around retAddr 0x" << std::hex << retAddr << ":" << std::dec << std::endl;
        std::string hexDump = "";
        for (int i = -16; i < 32; i++) {
            uint8_t* ptr = DDraw::Host::GetEngine()->GetPointer(retAddr + i);
            if (ptr) {
                char buf[8];
                if (i == 0) {
                    sprintf(buf, "->%02X ", *ptr);
                } else {
                    sprintf(buf, "%02X ", *ptr);
                }
                hexDump += buf;
            }
        }
        LOG_INFO << "  [DDrawSurface] " << hexDump << std::endl;
    }
    
    if (!guidPtr) return 0x80070057; // E_INVALIDARG
    MyGUID* requested = (MyGUID*)guidPtr;
    uint32_t selfAddr = (uint32_t)(uintptr_t)self;
    auto wit = DDraw::DDrawSurfaceInternal::GetSurfaceWrappers().find(selfAddr);
    if (wit != DDraw::DDrawSurfaceInternal::GetSurfaceWrappers().end()) {
        selfAddr = wit->second;
    }
    DDraw::InternalSurface* surf = DDraw::DDrawSurfaceInternal::GetSurface(selfAddr);
    if (!surf) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, 0);
        return 0x80004002; // E_NOINTERFACE
    }
    // Surfaces from IDirectDraw7 answer unknown IIDs with E_NOINTERFACE and have
    // no Direct3D texture or device interfaces; older ones answer E_INVALIDARG.
    const bool dd7 = DDraw::DDrawSurfaceInternal::BaseVersion(*surf) == 7;
    auto give = [&](uint32_t iface) {
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, iface);
        return 0; // S_OK
    };

    // Each version is one interface pointer with its own count; IUnknown is version 1's.
    int version = 0;
    if (*requested == IID_IDirectDrawSurface || *requested == IID_IUnknown) version = 1;
    else if (*requested == IID_IDirectDrawSurface2) version = 2;
    else if (*requested == IID_IDirectDrawSurface3) version = 3;
    else if (*requested == IID_IDirectDrawSurface4) version = 4;
    else if (*requested == IID_IDirectDrawSurface7) version = 7;
    if (version) {
        const uint32_t iface = DDraw::DDrawSurfaceInternal::InterfaceFor(selfAddr, version);
        DDraw::DDrawSurfaceInternal::SurfaceAddRef(iface);
        return give(iface);
    }

    // Texture interfaces share the base (creation version) count.
    if (!dd7 && (*requested == IID_IDirect3DTexture || *requested == IID_IDirect3DTexture2)) {
        const bool v2 = *requested == IID_IDirect3DTexture2;
        uint32_t& cached = v2 ? surf->texture2Iface : surf->texture1Iface;
        if (!cached) {
            cached = ::guest::alloc(8);
            if (v2) DDraw::CreateIDirect3DTexture2(cached, selfAddr);
            else DDraw::CreateIDirect3DTexture(cached, selfAddr);
        }
        DDraw::DDrawSurfaceInternal::SurfaceAddRef(selfAddr);
        return give(cached);
    }

    if (*requested == IID_IDirectDrawGammaControl) {
        // DX6+ exposes gamma control on surfaces (primary). DMA's dmavideo.dll
        // ignores the HRESULT and calls through *ppv, so a NULL here crashed.
        if (!surf->gammaIface) {
            surf->gammaIface = ::guest::alloc(8);
            DDraw::CreateIDirectDrawGammaControl(surf->gammaIface, selfAddr);
        }
        DDraw::DDrawSurfaceInternal::GammaAddRef(selfAddr);
        return give(surf->gammaIface);
    }

    if (dd7 || *requested == IID_IDirectDrawColorControl) {
        LOG_INFO << "  [DDrawSurface] Interface not supported for surface: " << guidStr << std::endl;
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, 0);
        return 0x80004002; // E_NOINTERFACE
    }

    if (*requested == IID_IDirect3DHALDevice || *requested == IID_IDirect3DRGBDevice ||
        *requested == IID_IDirect3DRampDevice || *requested == IID_IDirect3DMMXDevice) {
        // The surface's DX3 device is part of it: one per surface, counted on
        // its IDirectDrawSurface (ddraw1 device_qi).
        if (surf->device1Iface) {
            DDraw::DDrawSurfaceInternal::SurfaceAddRef(DDraw::DDrawSurfaceInternal::InterfaceFor(selfAddr, 1));
            return give(surf->device1Iface);
        }
        LOG_INFO << "  [DDrawSurface] Creating IDirect3DDevice v1 for " << guidStr << std::endl;
        uint32_t d3d7DevAddr = 0;
        const uint32_t parentD3D = (surf && surf->parentDDAddr) ? Direct3DV1For(surf->parentDDAddr) : s_lastDirect3DV1;
        int res = DDraw::D3DInternal::CreateDevice((uint32_t)(uintptr_t)riid, (uint32_t)(uintptr_t)self,
                                            d3d7DevAddr, parentD3D, 1);
        if (res != 0 || d3d7DevAddr == 0) {
            LOG_INFO << "  [DDrawSurface] D3D device creation failed hr=0x" << std::hex << res << std::dec << std::endl;
            DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, 0);
            return res ? res : 0x80004005;
        }
        DDraw::CreateIDirect3DDeviceV7(d3d7DevAddr);
        uint32_t devObj = ::guest::alloc(24);
        DDraw::CreateIDirect3DDeviceV1(devObj, d3d7DevAddr);
        DDraw::RegisterDeviceIdentity(d3d7DevAddr, 1, selfAddr);
        if (DDraw::InternalSurface* s2 = DDraw::DDrawSurfaceInternal::GetSurface(selfAddr)) s2->device1Iface = devObj;
        DDraw::DDrawSurfaceInternal::SurfaceAddRef(DDraw::DDrawSurfaceInternal::InterfaceFor(selfAddr, 1));
        return give(devObj);
    }

    // Pre-DirectDraw 7 surfaces reject other IIDs with E_INVALIDARG (Windows).
    LOG_INFO << "  [DDrawSurface] Interface not supported for surface: " << guidStr << std::endl;
    DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, 0);
    return 0x80070057; // E_INVALIDARG
}

// --- IDirectDraw Implementation ---

// Direct3D objects forward QueryInterface to the DirectDraw one, whose
// IID_IDirectDraw branch answers with `self` after stamping a DirectDraw vtable on
// it. On a D3D object that turned IDirect3D into IDirectDraw, so d3drm's next
// CreateViewport (slot 7) landed on DuplicateSurface. Give D3D callers their own
// DirectDraw view instead.
// Direct3D objects answer QueryInterface for their DirectDraw object, whose
// record knows every interface of it (a QI'd IDirectDraw is that object's, not
// the IDirect3D re-stamped: d3drm's next CreateViewport then hit DuplicateSurface).
int DDraw::D3DQueryInterface(void* self, void* riid, void** ppvObj) {
    return DDraw::MyDD_QueryInterface(self, riid, ppvObj);
}

int DDraw::MyDD_QueryInterface(void* self, void* riid, void** ppvObj) {
    if (!DDraw::Host::GetEngine() || !riid || !ppvObj) return 0x80004005; // E_FAIL
    
    uint8_t* guidPtr = DDraw::Host::GetEngine()->GetPointer((uint64_t)(uintptr_t)riid);
    std::string guidStr = GUIDToString(guidPtr);
    
    LOG_INFO << "[DDraw] IDirectDraw::QueryInterface requesting " << guidStr << std::endl;
    
    if (!guidPtr) return 0x80070057; // E_INVALIDARG
    MyGUID* requested = (MyGUID*)guidPtr;
    const uint32_t selfAddr = (uint32_t)(uintptr_t)self;

    std::shared_ptr<DDrawObject> obj;
    {
        std::lock_guard<std::recursive_mutex> lock(s_ddMutex);
        if (!LookupDD(selfAddr)) DDraw::RegisterDirectDraw(selfAddr, 1, false); // made outside the factories
        obj = LookupDD(selfAddr)->obj;
    }
    auto give = [&](uint32_t iface, int countVersion) {
        {
            std::lock_guard<std::recursive_mutex> lock(s_ddMutex);
            ++obj->refs[countVersion];
        }
        DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, iface);
        return 0; // S_OK
    };

    // IDirectDraw versions: one pointer each, its own count. IUnknown is the
    // interface the object was created as.
    int ddv = 0;
    if (*requested == IID_IDirectDraw) ddv = 1;
    else if (*requested == IID_IDirectDraw2) ddv = 2;
    else if (*requested == IID_IDirectDraw4) ddv = 4;
    else if (*requested == IID_IDirectDraw7) ddv = 7;
    else if (*requested == IID_IUnknown) ddv = obj->rootVersion;
    if (ddv) {
        uint32_t iface;
        {
            std::lock_guard<std::recursive_mutex> lock(s_ddMutex);
            iface = DDInterface(obj, ddv);
        }
        return give(iface, ddv);
    }

    // IDirect3D versions: one each, counted on the DirectDraw version they pair
    // with. An IDirectDraw7 object (DirectDrawCreateEx) has only IDirect3D7.
    int d3dv = 0;
    if (*requested == IID_IDirect3D) d3dv = 1;
    else if (*requested == IID_IDirect3D2 || *requested == IID_IDirect3D5) d3dv = 2;
    else if (*requested == IID_IDirect3D3) d3dv = 3;
    else if (*requested == IID_IDirect3D7) d3dv = 7;
    if (d3dv) {
        // IDirectDraw7 objects have only IDirect3D7; older objects never have it.
        if (obj->dx7 != (d3dv == 7)) {
            DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, 0);
            return 0x80004002; // E_NOINTERFACE
        }
        uint32_t iface;
        {
            std::lock_guard<std::recursive_mutex> lock(s_ddMutex);
            iface = D3DInterface(obj, d3dv);
        }
        if (d3dv == 1) s_lastDirect3DV1 = iface;
        return give(iface, LinkedDDVersion(d3dv));
    }

    // Surface IIDs are NOT valid on a DirectDraw object.
    // QueryInterface for IDirectDrawSurface* from IDirectDraw
    // must return E_NOINTERFACE. Surface QI is handled by
    // IDirectDrawSurface::QueryInterface (MyDDS_QueryInterface) only.
    if (*requested == IID_IDirectDrawSurface ||
        *requested == IID_IDirectDrawSurface2 ||
        *requested == IID_IDirectDrawSurface3 ||
        *requested == IID_IDirectDrawSurface4 ||
        *requested == IID_IDirectDrawSurface7 ||
        *requested == IID_IDirectDrawColorControl ||
        *requested == IID_IDirectDrawGammaControl) {
        LOG_INFO << "  [DDraw] Surface/ColorControl/GammaControl IID not valid from IDirectDraw: " << guidStr << std::endl;
        if (ppvObj && DDraw::Host::GetEngine()) DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, 0);
        return 0x80004002; // E_NOINTERFACE
    }

    // For others, return failure. Returning self is dangerous!
    // 0x80004002 = E_NOINTERFACE
    LOG_INFO << "  [DDraw] Interface not supported: " << guidStr << std::endl;
    DDraw::Host::GetEngine()->Write32((uint32_t)(uintptr_t)ppvObj, 0);
    return 0x80004002; 
}

int DDraw::MyDD_CreateSurface(void* self, void* lpDDSurfaceDesc, void** lplpDDSurface, void* pUnkOuter) {
    // This legacy fallback now delegates to the v1 interface logic
    return DDraw::DDV1_CreateSurface(self, lpDDSurfaceDesc, lplpDDSurface, pUnkOuter);
}
