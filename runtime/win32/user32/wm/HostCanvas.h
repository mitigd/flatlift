// The desktop's SDL software renderer, kept off the host window.
//
// The renderer is bound to a 1x1 surface and draws into a target texture the
// size of the window in pixels, so SDL never needs a window framebuffer (native
// Wayland has none) and Vulkan stays the only thing presenting to the window.
// Only the target is recreated on resize; textures made on the renderer live on.
// SDL3 maps pointer coordinates only for a renderer that owns its window, so
// the window <-> logical mapping SDL2 did for us is done here.
#pragma once
#include <SDL3/SDL.h>

namespace User32 {

class HostCanvas {
public:
    bool Create(SDL_Window* window);
    void Destroy();
    SDL_Renderer* Renderer() const { return m_renderer; }

    // Match the window's pixel size (recreating the target if it changed) and
    // make the target current. Call before drawing each frame.
    void Sync();
    // Make the target current again, e.g. after drawing into another texture.
    void Bind();
    // Letterboxed logical size, as SDL2's SDL_RenderSetLogicalSize.
    void SetLogicalSize(int w, int h);

    // Window coordinates (points) <-> logical render coordinates.
    void WindowToRender(float wx, float wy, float& rx, float& ry) const;
    void RenderToWindow(float rx, float ry, float& wx, float& wy) const;
    // Mouse motion/button/wheel positions to logical space; relative counts stay physical.
    void ConvertEvent(SDL_Event& event) const;

    // Software fallback when Vulkan is unavailable: copy the target to the window.
    void PresentToWindow();

private:
    void RecreateTarget(int w, int h);
    void ApplyView();

    SDL_Window* m_window = nullptr;
    SDL_Surface* m_base = nullptr;
    SDL_Renderer* m_renderer = nullptr;
    SDL_Texture* m_target = nullptr;
    int m_pixelW = 0, m_pixelH = 0;
    int m_logicalW = 0, m_logicalH = 0;
    SDL_FRect m_dst{};       // logical area within the target, in pixels
    float m_dpiX = 1, m_dpiY = 1;
};

HostCanvas& GetHostCanvas();

}  // namespace User32
