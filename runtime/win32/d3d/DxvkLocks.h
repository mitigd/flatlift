#pragma once
#include "GuestCom.h"
#include <vector>

namespace DxvkBridge::Locks {
uint32_t LockSurface(Iface type, void* surf, uint32_t guestLockedRect, uint32_t guestRect, uint32_t flags);
uint32_t UnlockSurface(Iface type, void* surf);
uint32_t LockVolume(Iface type, void* vol, uint32_t guestLockedBox, uint32_t guestBox, uint32_t flags);
uint32_t UnlockVolume(Iface type, void* vol);
uint32_t LockBuffer(Iface type, uint32_t self, void* buf, uint32_t offset, uint32_t size, uint32_t guestData, uint32_t flags);
uint32_t UnlockBuffer(Iface type, uint32_t self, void* buf);
void MarkBufferDirty(void* buf);
void OnObjectDestroyed(void* host);
}
