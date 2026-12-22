#pragma once
#include <cstdint>
#include <vector>
#include <stdint.h>
#include "abi.h"

class IExecutionEngine;

namespace DDraw {
class Guest;

// --- VTable Indices ---
enum DDrawVTableIndices {
    IDD_QueryInterface = 0,
    IDD_AddRef = 1,
    IDD_Release = 2,
    IDD_CreateClipper = 4,
    IDD_CreatePalette = 5,
    IDD_CreateSurface = 6,
    IDD_EnumDisplayModes = 8,
    IDD_GetCaps = 11,
    IDD_GetDisplayMode = 12,
    IDD_RestoreDisplayMode = 19,
    IDD_SetCooperativeLevel = 20,
    IDD_SetDisplayMode = 21,
    IDD_GetAvailableVidMem = 23,
    IDD_GetDeviceIdentifier = 27,
};

enum DDrawSurfaceVTableIndices {
    IDDS_QueryInterface = 0,
    IDDS_AddRef = 1,
    IDDS_Release = 2,
    IDDS_Blt = 5,
    IDDS_BltFast = 7,
    IDDS_Flip = 11,
    IDDS_GetPixelFormat = 21,
    IDDS_GetSurfaceDesc = 22,
    IDDS_Lock = 25,
    IDDS_SetClipper = 28,
    IDDS_SetPalette = 31,
    IDDS_Unlock = 32,
};

enum DDrawPaletteVTableIndices {
    IDDP_QueryInterface = 0,
    IDDP_AddRef = 1,
    IDDP_Release = 2,
    IDDP_GetCaps = 3,
    IDDP_GetEntries = 4,
    IDDP_Initialize = 5,
    IDDP_SetEntries = 6,
};

enum D3D7VTableIndices {
    ID3D7_EnumDevices = 3,  // after IUnknown (0-2)
};

// --- DirectDraw Factory Functions ---
void CreateIDirectDrawV1(uint32_t objAddr);
int __stdcall DDV1_CreateSurface(void* self, void* lpDDSurfaceDesc, void** lplpDDSurface, void* pUnkOuter);
void CreateIDirectDrawV2(uint32_t objAddr);
void CreateIDirectDrawV4(uint32_t objAddr);
void CreateIDirectDrawV7(uint32_t objAddr);
// IDirectDraw*::Initialize for every version. DD_OK for objects made through
// CoCreateInstance(CLSID_DirectDraw), DDERR_ALREADYINITIALIZED otherwise.
int __stdcall DD_Initialize(void* self, void* lpGUID);
void MarkDirectDrawComCreated(uint32_t obj);

// --- DirectDrawSurface Factory Functions ---
void CreateIDirectDrawSurfaceV1(uint32_t objAddr);
void CreateIDirectDrawSurfaceV2(uint32_t objAddr);
void CreateIDirectDrawSurfaceV3(uint32_t objAddr);
void CreateIDirectDrawSurfaceV4(uint32_t objAddr);
void CreateIDirectDrawSurfaceV7(uint32_t objAddr);

// --- Direct3D Factory Functions ---
void CreateIDirect3DV1(uint32_t objAddr);
void CreateIDirect3DV2(uint32_t objAddr);
void CreateIDirect3DV3(uint32_t objAddr);
void CreateIDirect3DV7(uint32_t objAddr);

// --- Direct3DDevice Factory Functions ---
void CreateIDirect3DDeviceV1(uint32_t objAddr);
void CreateIDirect3DDeviceV2(uint32_t objAddr, uint32_t d3d7DeviceAddr = 0);
void CreateIDirect3DDeviceV3(uint32_t objAddr, uint32_t d3d7DeviceAddr = 0);
void CreateIDirect3DDeviceV7(uint32_t objAddr);
uint32_t D3D7InlineStubAddr(int slot);

// --- Direct3DVertexBuffer Factory Functions ---
void CreateIDirect3DVertexBuffer7(uint32_t objAddr, uint32_t size, uint32_t caps, uint32_t fvf, uint32_t numVertices);
void InstallInlineVertexBufferStubs(Guest* engine, uint32_t vtable);
// After creation: version 1 (IDirect3D3) or 7, and the IDirect3D it references.
void RegisterVertexBuffer(uint32_t vb, int version, uint32_t d3d);

// --- Direct3D Texture Factory Functions ---
void CreateIDirect3DTexture(uint32_t objAddr, uint32_t surfAddr);
void CreateIDirect3DTexture2(uint32_t objAddr, uint32_t surfAddr);
uint32_t D3DTexture2Vtable(); // the vtable every IDirect3DTexture2 wrapper shares
void CreateIDirect3DTexture3(uint32_t objAddr, uint32_t surfAddr);
void CreateIDirect3DTexture7(uint32_t objAddr, uint32_t surfAddr);

// --- DirectDraw Gamma Control ---
void CreateIDirectDrawGammaControl(uint32_t objAddr, uint32_t surfAddr);

// --- Direct3D Supplementary Objects ---
void CreateIDirect3DLight(uint32_t objAddr);
uint32_t D3DLightAddRef(uint32_t objAddr);
uint32_t D3DLightRelease(uint32_t objAddr);
void CreateIDirect3DMaterial(uint32_t objAddr, int version);
void CreateIDirect3DViewport(uint32_t objAddr);
// Legacy (DX3-6) viewport helpers: the viewport clears through the device it was added to.
void LinkViewportToDevice(uint32_t viewportAddr, uint32_t d3d7DeviceAddr);
void UnlinkViewportFromDevice(uint32_t viewportAddr);
uint32_t ViewportDevice(uint32_t viewportAddr); // the D3D7 device it was added to, or 0
void ApplyLegacyViewportToDevice(uint32_t viewportAddr, bool makeCurrent);
// A device's viewport list and current viewport (d3d_viewport.cpp), keyed by the
// D3D7 core; deviceVersion is the IDirect3DDevice version making the call.
int DeviceAddViewport(uint32_t d3d7Device, uint32_t viewport);
int DeviceDeleteViewport(uint32_t d3d7Device, uint32_t viewport, int deviceVersion);
int DeviceNextViewport(uint32_t d3d7Device, uint32_t ref, uint32_t outAddr, uint32_t flags);
int DeviceSetCurrentViewport(uint32_t d3d7Device, uint32_t viewport);
int DeviceGetCurrentViewport(uint32_t d3d7Device, uint32_t outAddr);
// The device's last reference went: its viewports leave it (Device3 also drops
// the current viewport's reference; Device2 leaks it, as Windows does).
void DeviceReleaseViewports(uint32_t d3d7Device, int createdVersion);
bool GetMaterialDiffuseColor(uint32_t materialHandle, uint32_t& argb);
// Read-only views used by IDirect3DDevice::Execute (host copies of the structs).
bool GetMaterialData(uint32_t materialHandle, std::vector<uint8_t>& out);
bool GetLightData(uint32_t lightAddr, std::vector<uint8_t>& out);
// kind: 1 = D3DVIEWPORT, 2 = D3DVIEWPORT2
bool GetLegacyViewportData(uint32_t viewportAddr, std::vector<uint8_t>& out, int& kind);
std::vector<uint32_t> GetViewportLights(uint32_t viewportAddr);
int LegacyTransformVertices(uint32_t viewportAddr, uint32_t count, uint32_t data, uint32_t flags, uint32_t offscreenPtr);
void CreateIDirect3DDeviceV1(uint32_t objAddr, uint32_t d3d7DeviceAddr = 0);
void CreateIDirect3DExecuteBuffer(uint32_t objAddr, uint32_t bufSize = 0);
void CheckExecuteBuffers(const char* where); // diagnostic
// DX3 texture handles (d3dtex_v1.cpp): handle -> surface after SwapTextureHandles.
uint32_t ResolveLegacyTextureHandle(uint32_t handle);
uint32_t LegacyTextureHandleRemapFlagAddr();
int SwapLegacyTextureHandles(uint32_t tex1, uint32_t tex2);

} // namespace DDraw
