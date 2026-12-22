// Declarations of the shared host state the USER32 sources define. Originally
// generated from the original host's member declarations; now maintained by hand.
#pragma once

namespace DDraw {

// win32/win32host/Core.h
bool WaitForFlipSlot();
void InitializeDirectDrawRendering(int width, int height, int bpp);
void ShutdownDirectDrawRendering();
void ReconfigureDeferredPresent();
bool ShouldPresentDirectDrawNow(bool isFlipEvent);
bool PresentDirectDrawPixels(uint32_t targetHwnd, const uint8_t* bgraPixels, uint32_t width, uint32_t height, uint32_t pitch, bool isUpdate = true);
void RenderDirectDrawFrame();
bool VulkanDirectDrawPresenting();
uint32_t PrimaryClipperHwnd();

// win32/win32host/DDraw.h
uint32_t EnsureDirectDrawWindow();
void RetireFallbackDirectDrawWindow(uint32_t boundHwnd);
void SetDesktopFullscreen(uint32_t windowHandle, bool fullscreen);
uint32_t DirectDrawSurfaceOfDC(uint32_t hdc);
int MyDirectDrawCreate(void* lpGUID, void** lplpDD, void* pUnkOuter);
int MyDirectDrawCreateEx(void* lpGUID, void** lplpDD, const void* iid, void* pUnkOuter);
int MyDD_QueryInterface(void* self, void* riid, void** ppvObj);
int MyDDS_QueryInterface(void* self, void* riid, void** ppvObj);
uint32_t MyDD_AddRef(void* self);
uint32_t MyDD_Release(void* self);
int MyDD_CreateSurface(void* self, void* lpDDSurfaceDesc, void** lplpDDSurface, void* pUnkOuter);
int MyDD_CreateClipper(void* self, uint32_t dwFlags, void** lplpDDClipper, void* pUnkOuter);
int MyDDGamma_GetGammaRamp(void* self, uint32_t dwFlags, void* lpRamp);
int MyDDGamma_SetGammaRamp(void* self, uint32_t dwFlags, void* lpRamp);
int MyDirectDrawEnumerateA(void* lpCallback, void* lpContext);
int MyDirectDrawEnumerateW(void* lpCallback, void* lpContext);
int MyDirectDrawEnumerateExA(void* lpCallback, void* lpContext, uint32_t dwFlags);
int MyDirectDrawEnumerateExW(void* lpCallback, void* lpContext, uint32_t dwFlags);
int MyDirectDrawCreateClipper(uint32_t dwFlags, void** lplpDDClipper, void* pUnkOuter);
int MyDD_GetSurfaceFromDC(void* hdc, void** lplpDDSurface, void* lpDeviceDC);
void MyDD_AcquireThreadLock();
void MyDD_ReleaseThreadLock();
int MyDD_D3DParseUnknownCommand(void* lpCmd, void** lpRetCmd);

} // namespace User32
