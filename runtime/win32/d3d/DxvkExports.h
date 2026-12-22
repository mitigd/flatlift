#pragma once
// Guest-visible d3d8.dll / d3d9.dll exports, backed by host DXVK.
#include <cstdint>

namespace DxvkBridge {

uint32_t __stdcall GuestDirect3DCreate9(uint32_t sdkVersion);
uint32_t __stdcall GuestDirect3DCreate9Ex(uint32_t sdkVersion, uint32_t ppD3D);
uint32_t __stdcall GuestDirect3DCreate8(uint32_t sdkVersion);

// D3DPERF_* markers (PIX). Many D3D9 games import them; they do nothing
// without a profiler attached.
uint32_t __stdcall GuestD3DPERF_BeginEvent(uint32_t color, uint32_t name);
uint32_t __stdcall GuestD3DPERF_EndEvent();
uint32_t __stdcall GuestD3DPERF_SetMarker(uint32_t color, uint32_t name);
uint32_t __stdcall GuestD3DPERF_SetRegion(uint32_t color, uint32_t name);
uint32_t __stdcall GuestD3DPERF_QueryRepeatFrame();
uint32_t __stdcall GuestD3DPERF_SetOptions(uint32_t options);
uint32_t __stdcall GuestD3DPERF_GetStatus();

// d3d8.dll: turns off the debug runtime's output.
uint32_t __stdcall GuestDebugSetMute();

// d3d8.dll ValidateVertexShader / ValidatePixelShader (undocumented, used by the
// D3DX8 shader assembler). They check the version token and always return a
// heap-allocated message string through `errors`; assemblers build their error
// buffer from it, so a missing export leaves that buffer NULL.
uint32_t __stdcall GuestValidateVertexShader(uint32_t code, uint32_t declaration, uint32_t caps,
                                             uint32_t returnError, uint32_t errors);
uint32_t __stdcall GuestValidatePixelShader(uint32_t code, uint32_t caps, uint32_t returnError,
                                            uint32_t errors);

} // namespace DxvkBridge
