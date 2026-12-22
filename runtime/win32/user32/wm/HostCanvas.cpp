#include "HostCanvas.h"
#include <algorithm>
#include <cstdio>

namespace User32 {

HostCanvas& GetHostCanvas() {
    static HostCanvas canvas;
    return canvas;
}

bool HostCanvas::Create(SDL_Window* window) {
    m_window = window;
    m_base = SDL_CreateSurface(1, 1, SDL_PIXELFORMAT_ARGB8888);
    m_renderer = m_base ? SDL_CreateSoftwareRenderer(m_base) : nullptr;
    if (!m_renderer) {
        if (m_base) SDL_DestroySurface(m_base);
        m_base = nullptr;
        return false;
    }
    SDL_SetDefaultTextureScaleMode(m_renderer, SDL_SCALEMODE_NEAREST);  // SDL2 RENDER_SCALE_QUALITY=0
    Sync();
    return m_target != nullptr;
}

void HostCanvas::Destroy() {
    if (m_target) SDL_DestroyTexture(m_target);
    if (m_renderer) SDL_DestroyRenderer(m_renderer);
    if (m_base) SDL_DestroySurface(m_base);
    m_target = nullptr;
    m_renderer = nullptr;
    m_base = nullptr;
    m_window = nullptr;
}

void HostCanvas::Sync() {
    if (!m_renderer || !m_window) return;
    int pw = 0, ph = 0, ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(m_window, &pw, &ph);
    SDL_GetWindowSize(m_window, &ww, &wh);
    pw = std::max(pw, 1);
    ph = std::max(ph, 1);
    m_dpiX = ww > 0 ? (float)pw / (float)ww : 1.0f;
    m_dpiY = wh > 0 ? (float)ph / (float)wh : 1.0f;
    if (!m_target || pw != m_pixelW || ph != m_pixelH) RecreateTarget(pw, ph);
    else Bind();
}

void HostCanvas::Bind() {
    if (m_renderer && m_target && SDL_GetRenderTarget(m_renderer) != m_target)
        SDL_SetRenderTarget(m_renderer, m_target);
}

void HostCanvas::RecreateTarget(int w, int h) {
    SDL_Texture* target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_ARGB8888,
                                            SDL_TEXTUREACCESS_TARGET, w, h);
    if (!target) {
        fprintf(stderr, "flatlift: desktop canvas %dx%d failed: %s\n", w, h, SDL_GetError());
        Bind();
        return;
    }
    SDL_SetRenderTarget(m_renderer, target);
    if (m_target) SDL_DestroyTexture(m_target);
    m_target = target;
    m_pixelW = w;
    m_pixelH = h;
    ApplyView();  // view state belongs to each target
}

void HostCanvas::SetLogicalSize(int w, int h) {
    m_logicalW = w > 0 && h > 0 ? w : 0;
    m_logicalH = w > 0 && h > 0 ? h : 0;
    if (!m_renderer) return;
    Bind();
    ApplyView();
}

void HostCanvas::ApplyView() {
    if (m_logicalW > 0) {
        SDL_SetRenderLogicalPresentation(m_renderer, m_logicalW, m_logicalH, SDL_LOGICAL_PRESENTATION_LETTERBOX);
        SDL_GetRenderLogicalPresentationRect(m_renderer, &m_dst);
    } else {
        SDL_SetRenderLogicalPresentation(m_renderer, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
        m_dst = {0, 0, (float)m_pixelW, (float)m_pixelH};
    }
}

void HostCanvas::WindowToRender(float wx, float wy, float& rx, float& ry) const {
    rx = wx * m_dpiX;
    ry = wy * m_dpiY;
    if (m_logicalW > 0 && m_dst.w > 0 && m_dst.h > 0) {
        rx = (rx - m_dst.x) * (float)m_logicalW / m_dst.w;
        ry = (ry - m_dst.y) * (float)m_logicalH / m_dst.h;
    }
}

void HostCanvas::RenderToWindow(float rx, float ry, float& wx, float& wy) const {
    if (m_logicalW > 0 && m_logicalH > 0) {
        rx = m_dst.x + rx * m_dst.w / (float)m_logicalW;
        ry = m_dst.y + ry * m_dst.h / (float)m_logicalH;
    }
    wx = rx / m_dpiX;
    wy = ry / m_dpiY;
}

void HostCanvas::ConvertEvent(SDL_Event& e) const {
    const SDL_WindowID id = m_window ? SDL_GetWindowID(m_window) : 0;
    switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION:
        if (e.motion.windowID == id) WindowToRender(e.motion.x, e.motion.y, e.motion.x, e.motion.y);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e.button.windowID == id) WindowToRender(e.button.x, e.button.y, e.button.x, e.button.y);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (e.wheel.windowID == id) WindowToRender(e.wheel.mouse_x, e.wheel.mouse_y, e.wheel.mouse_x, e.wheel.mouse_y);
        break;
    default:
        break;
    }
}

void HostCanvas::PresentToWindow() {
    if (!m_renderer || !m_target || !m_window) return;
    Bind();
    // Read the whole target, letterbox bars included, not just the logical area.
    SDL_SetRenderLogicalPresentation(m_renderer, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
    SDL_Surface* frame = SDL_RenderReadPixels(m_renderer, nullptr);
    ApplyView();
    if (!frame) return;
    // Only reached without Vulkan, so SDL may back the window surface with a GPU renderer.
    SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "1");
    if (SDL_Surface* screen = SDL_GetWindowSurface(m_window)) {
        SDL_BlitSurfaceScaled(frame, nullptr, screen, nullptr, SDL_SCALEMODE_NEAREST);
        SDL_UpdateWindowSurface(m_window);
    }
    SDL_DestroySurface(frame);
}

}  // namespace User32
