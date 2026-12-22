#include "../Win32Host.h"
#include <iostream>
#include <cstdint>
#include <cstring>
#include <SDL3/SDL.h>
#include "../../execution/UnicornEngine.h"
#include "../../Common/Log.h"

// IDirect3D7::EnumDevices Callback trap
static uint32_t D3D7EnumRet(uint32_t result) {
    LOG_INFO << "[D3D7] EnumDevices Callback returned " << result << std::endl;
    return 0; // S_OK
}

int __stdcall Win32Host::MyD3D7_EnumDevices(void* self, void* lpEnumDevicesCallback, void* lpContext) {
    if (!lpEnumDevicesCallback || !s_engine) return 0x80004005; // E_FAIL
    
    LOG_INFO << "[D3D7] IDirect3D7::EnumDevices: Reporting Primary HAL Device..." << std::endl;
    
    uint32_t nameAddr = AllocateGuest(32);
    uint32_t descAddr = AllocateGuest(64);
    uint32_t capsAddr = AllocateGuest(256);
    
    s_engine->WriteBlock(nameAddr, "Direct3D HAL", 13);
    s_engine->WriteBlock(descAddr, "Direct3D Hardware Acceleration", 31);
    s_engine->Write32(capsAddr + 0, 0xFFFFFFFF);
    
    // Use InvokeGuest instead of ChainExec — proper context save/restore.
    // Callback: 4 args, ret 0x10 = 20 bytes. InvokeGuest: 4 args + magic = 20 bytes.
    std::vector<uint32_t> callbackArgs = {
        descAddr, nameAddr, capsAddr, (uint32_t)(uintptr_t)lpContext
    };
    s_engine->InvokeGuest((uint32_t)(uintptr_t)lpEnumDevicesCallback, callbackArgs);
    
    return 0; // S_OK
}
