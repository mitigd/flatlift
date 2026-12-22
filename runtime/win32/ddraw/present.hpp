/* DirectDraw presentation, as USER32 and GDI32 see it (implemented in render.cpp). */
#pragma once
#include <cstdint>

class VulkanPresenter;
namespace DDraw {

/* DirectDraw backend record and display dimensions.
 * Definitions and presentation operations come from its render.cpp port. */
enum class RenderBackend {
    None,
    SDL_Renderer_2D,
    Native_Vulkan_2D,
    DXVK_Vulkan_3D
};
extern uint32_t s_ddrawWidth, s_ddrawHeight;
extern RenderBackend s_ddrawBackend;
bool VulkanDirectDrawPresenting();
void ReconfigureDeferredPresent();
void NotifyActivationChanged(uint32_t hwnd);

/* Window given to SetCooperativeLevel; 0 without one. */
uint32_t& CooperativeWindow();
/* Initialize DirectDraw subsystems on the guest thread (State.cpp). */
void Startup(uint32_t width, uint32_t height);
/* Stops rendering background threads and closes the presenter. */
void ShutdownDirectDrawRendering();
/* Whether a GDI write to the primary surface (or a palette change, with
 * isFlipEvent) should present now rather than wait for the next flip. */
bool ShouldPresentDirectDrawNow(bool isFlipEvent);
/* Presents the primary surface to the cooperative window. */
void RenderDirectDrawFrame();

} // namespace DDraw
