#pragma once
#include <cstdint>

namespace DxvkHost {
enum class Api { D3D8, D3D9 };

void* GetProc(Api api, const char* name);
void BeginInstanceCreation();
void EndInstanceCreation();
bool IsInstalled(Api api);

void* HostWindow();
void BeginDevice(uint32_t width, uint32_t height);
void AbortDevice();
void DeviceCreated(void* hostDevice);
void OnDeviceDestroyed(void* hostDevice);
void OnModeChange(uint32_t width, uint32_t height);
}
