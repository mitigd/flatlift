// Guest-visible shadows for locked DXVK resources. Host Lock returns memory
// the 32-bit guest cannot address, so Lock copies into a guest shadow and
// Unlock copies guest changes back before unlocking the host resource.
#include "DxvkLocks.h"
#include "compat.hpp"
#include <algorithm>
#include <array>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace DxvkBridge::Locks {
namespace {

constexpr uint32_t kLockReadOnly = 0x10;
constexpr uint32_t kLockDiscard = 0x2000;

struct HostLockedRect { int32_t Pitch; void* pBits; };
struct HostLockedBox { int32_t RowPitch; int32_t SlicePitch; void* pBits; };
struct GuestRect { int32_t left, top, right, bottom; };
struct GuestBox { uint32_t Left, Top, Right, Bottom, Front, Back; };
struct ActiveLock {
    uint32_t guest;
    void* host;
    uint32_t size;
    uint32_t flags;
    bool pooled;
};
struct BufferShadow {
    uint32_t guest = 0;
    uint32_t size = 0;
    uint32_t wrapper = 0;
    bool dirty = false;
};

std::mutex g_mutex;
std::unordered_map<void*, std::vector<ActiveLock>> g_active;
std::unordered_map<void*, BufferShadow> g_buffers;

struct SlotCache {
    const char* name;
    std::array<int32_t, (size_t)Iface::Count> slots;
    explicit SlotCache(const char* n) : name(n) { slots.fill(-1); }
    uint32_t operator()(Iface t) {
        int32_t& s = slots[(size_t)t];
        if (s < 0) s = (int32_t)SlotOf(t, name);
        return (uint32_t)s;
    }
};
SlotCache g_lockRect("LockRect"), g_unlockRect("UnlockRect");
SlotCache g_lockBox("LockBox"), g_unlockBox("UnlockBox");
SlotCache g_lock("Lock"), g_unlock("Unlock");
SlotCache g_getDesc("GetDesc");

bool IsBlockCompressed(uint32_t format) {
    switch (format) {
    case 0x31545844: case 0x32545844: case 0x33545844: case 0x34545844: case 0x35545844:
    case 0x31495441: case 0x32495441:
        return true;
    default:
        return false;
    }
}
uint32_t BlockRows(uint32_t format, uint32_t height) {
    return IsBlockCompressed(format) ? (height + 3) / 4 : height;
}

void Push(void* key, const ActiveLock& lock) {
    std::lock_guard<std::mutex> guard(g_mutex);
    g_active[key].push_back(lock);
}
bool Pop(void* key, ActiveLock& out) {
    std::lock_guard<std::mutex> guard(g_mutex);
    auto it = g_active.find(key);
    if (it == g_active.end() || it->second.empty()) return false;
    out = it->second.back();
    it->second.pop_back();
    if (it->second.empty()) g_active.erase(it);
    return true;
}
void Finish(const ActiveLock& lock) {
    if (!(lock.flags & kLockReadOnly)) {
        if (uint8_t* dst = GuestPtr(lock.guest, lock.size))
            std::memcpy(lock.host, dst, lock.size);
    }
    if (lock.pooled) PoolFree(lock.guest);
}
uint32_t Shadow(void* key, void* hostBits, uint32_t size, uint32_t flags) {
    const uint32_t guest = PoolAlloc(std::max(size, 1u), false);
    if (!guest) return 0;
    if (!(flags & kLockDiscard)) {
        if (uint8_t* p = GuestPtr(guest, size)) std::memcpy(p, hostBits, size);
    }
    Push(key, { guest, hostBits, size, flags, true });
    return guest;
}

} // namespace

uint32_t LockSurface(Iface type, void* surf, uint32_t guestLockedRect, uint32_t guestRect, uint32_t flags) {
    if (!guestLockedRect) return kD3DERR_INVALIDCALL;
    const GuestRect* rect = (const GuestRect*)G(guestRect);
    HostLockedRect locked{};
    uint32_t hr = HostCall<uint32_t>(surf, g_lockRect(type), &locked, (const void*)rect, flags);
    if (hr != kS_OK) return hr;
    uint32_t desc[8] = {};
    HostCall<uint32_t>(surf, g_getDesc(type), (void*)desc);
    const uint32_t height = rect ? (uint32_t)(rect->bottom - rect->top) : desc[7];
    const uint32_t size = (uint32_t)locked.Pitch * BlockRows(desc[0], height);
    const uint32_t guest = Shadow(surf, locked.pBits, size, flags);
    if (!guest) {
        HostCall<uint32_t>(surf, g_unlockRect(type));
        return kE_OUTOFMEMORY;
    }
    WriteGuest32(guestLockedRect, (uint32_t)locked.Pitch);
    WriteGuest32(guestLockedRect + 4, guest);
    return kS_OK;
}

uint32_t UnlockSurface(Iface type, void* surf) {
    ActiveLock lock;
    if (Pop(surf, lock)) Finish(lock);
    return HostCall<uint32_t>(surf, g_unlockRect(type));
}

uint32_t LockVolume(Iface type, void* vol, uint32_t guestLockedBox, uint32_t guestBox, uint32_t flags) {
    if (!guestLockedBox) return kD3DERR_INVALIDCALL;
    const GuestBox* box = (const GuestBox*)G(guestBox);
    HostLockedBox locked{};
    uint32_t hr = HostCall<uint32_t>(vol, g_lockBox(type), &locked, (const void*)box, flags);
    if (hr != kS_OK) return hr;
    uint32_t desc[8] = {};
    HostCall<uint32_t>(vol, g_getDesc(type), (void*)desc);
    const uint32_t* dims = IsD3D8(type) ? &desc[5] : &desc[4];
    const uint32_t height = box ? box->Bottom - box->Top : dims[1];
    const uint32_t depth = box ? box->Back - box->Front : dims[2];
    const uint32_t size = depth == 0 ? 0 :
        (depth - 1) * (uint32_t)locked.SlicePitch + BlockRows(desc[0], height) * (uint32_t)locked.RowPitch;
    const uint32_t guest = Shadow(vol, locked.pBits, size, flags);
    if (!guest) {
        HostCall<uint32_t>(vol, g_unlockBox(type));
        return kE_OUTOFMEMORY;
    }
    WriteGuest32(guestLockedBox, (uint32_t)locked.RowPitch);
    WriteGuest32(guestLockedBox + 4, (uint32_t)locked.SlicePitch);
    WriteGuest32(guestLockedBox + 8, guest);
    return kS_OK;
}

uint32_t UnlockVolume(Iface type, void* vol) {
    ActiveLock lock;
    if (Pop(vol, lock)) Finish(lock);
    return HostCall<uint32_t>(vol, g_unlockBox(type));
}

uint32_t LockBuffer(Iface type, uint32_t self, void* buf, uint32_t offset, uint32_t size, uint32_t guestData, uint32_t flags) {
    if (!guestData) return kD3DERR_INVALIDCALL;
    BufferShadow shadow;
    {
        std::lock_guard<std::mutex> guard(g_mutex);
        auto it = g_buffers.find(buf);
        if (it != g_buffers.end()) shadow = it->second;
    }
    if (!shadow.guest) {
        uint32_t desc[6] = {};
        HostCall<uint32_t>(buf, g_getDesc(type), (void*)desc);
        shadow.size = desc[4];
        shadow.guest = PoolAlloc(std::max(shadow.size, 1u), true);
        if (!shadow.guest) return kE_OUTOFMEMORY;
        shadow.wrapper = self;
        std::lock_guard<std::mutex> guard(g_mutex);
        g_buffers[buf] = shadow;
    }
    void* hostData = nullptr;
    uint32_t hr = HostCall<uint32_t>(buf, g_lock(type), offset, size, &hostData, flags);
    if (hr != kS_OK || !hostData) {
        WriteGuest32(guestData, 0);
        return hr != kS_OK ? hr : kD3DERR_INVALIDCALL;
    }
    offset = std::min(offset, shadow.size);
    uint32_t length = size ? size : shadow.size - offset;
    length = std::min(length, shadow.size - offset);
    const uint32_t guest = shadow.guest + offset;
    if (shadow.dirty && !(flags & kLockDiscard)) {
        if (uint8_t* p = GuestPtr(guest, length)) std::memcpy(p, hostData, length);
        if (offset == 0 && length == shadow.size) {
            std::lock_guard<std::mutex> guard(g_mutex);
            g_buffers[buf].dirty = false;
        }
    }
    WriteGuest32(self + kWrapperShadowSize, shadow.size);
    WriteGuest32(self + kWrapperShadow, shadow.guest);
    {
        std::lock_guard<std::mutex> guard(g_mutex);
        g_buffers[buf].wrapper = self;
    }
    Push(buf, { guest, hostData, length, flags, false });
    WriteGuest32(guestData, guest);
    return kS_OK;
}

uint32_t UnlockBuffer(Iface type, uint32_t self, void* buf) {
    (void)self;
    ActiveLock lock;
    if (Pop(buf, lock)) Finish(lock);
    return HostCall<uint32_t>(buf, g_unlock(type));
}

void MarkBufferDirty(void* buf) {
    std::lock_guard<std::mutex> guard(g_mutex);
    auto it = g_buffers.find(buf);
    if (it == g_buffers.end()) return;
    it->second.dirty = true;
    if (it->second.wrapper) WriteGuest32(it->second.wrapper + kWrapperShadow, 0);
}

void OnObjectDestroyed(void* host) {
    std::vector<uint32_t> blocks;
    {
        std::lock_guard<std::mutex> guard(g_mutex);
        auto buffer = g_buffers.find(host);
        if (buffer != g_buffers.end()) {
            blocks.push_back(buffer->second.guest);
            g_buffers.erase(buffer);
        }
        auto active = g_active.find(host);
        if (active != g_active.end()) {
            for (const ActiveLock& lock : active->second)
                if (lock.pooled) blocks.push_back(lock.guest);
            g_active.erase(active);
        }
    }
    for (uint32_t block : blocks) PoolFree(block);
}

} // namespace DxvkBridge::Locks
