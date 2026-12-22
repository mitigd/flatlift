// Graphics composition block: composite desktop overlays over the frame.
#include "user32_internal.hpp"
#include "../../presentation/VulkanPresenter.h"
extern VulkanPresenter g_vulkanPresenter;
namespace User32 {
void ComposeDesktopForVulkan(Desktop& desktop, SDL_Renderer* renderer) {
            if (DDraw::VulkanDirectDrawPresenting() &&
                g_vulkanPresenter.IsInitialized()) {
                auto tops = desktop.GetTopLevelWindows();
                // The DirectDraw window may be a child (the primary's clipper names
                // the game's view window inside a fullscreen container). Compare
                // top-level windows by its top-level ancestor: otherwise the
                // container itself counts as a window above the game and its
                // black client is composited over every frame.
                const uint32_t ddTarget = DDraw::CooperativeWindow();
                uint32_t ddHwnd = ddTarget;
                for (int depth = 0; depth < 32; ++depth) {
                    auto* w = desktop.GetWindow(ddHwnd);
                    if (!w || w->parentHandle == 0) break;
                    ddHwnd = w->parentHandle;
                }
                // The list is back-to-front: a window below the DDraw window is
                // hidden by it (3DMark's black GDI parent window), so only
                // windows above it may be composited over the game.
                {
                    auto it = std::find(tops.begin(), tops.end(), ddHwnd);
                    if (it != tops.end())
                        tops.erase(tops.begin(), it);
                }
                // GDI video and other child windows also need compositing over
                // the DirectDraw swapchain. Capture their parent through SDL.
                // The DirectDraw window itself is the game surface, not an overlay.
                bool haveChildOverlay = false;
                if (auto* gameWindow = desktop.GetWindow(ddHwnd);
                    gameWindow && gameWindow->visible) {
                    for (uint32_t childHandle : gameWindow->children) {
                        if (childHandle == ddTarget) continue;
                        auto* child = desktop.GetWindow(childHandle);
                        if (child && child->visible && !child->gdiAccum.empty() &&
                            child->rect.w > 0 && child->rect.h > 0) {
                            haveChildOverlay = true;
                            break;
                        }
                    }
                }
                // Each flip of an exclusive primary rewrites the whole screen, so a
                // window covering all of it cannot stay visible above a game that is
                // still flipping. A dialog-based front end that draws its pages
                // through DirectDraw would otherwise hide every frame under the
                // window's black fill. Smaller windows (message boxes) still show.
                const uint64_t lastFlip = DDraw::DDrawSurfaceInternal::GetLastPrimaryFlipTicks();
                const bool primaryFlipping = lastFlip != 0 && SDL_GetTicks() - lastFlip <= 250;
                auto coversFlippingScreen = [&](const VirtualWindow& vw) {
                    return primaryFlipping && DDraw::s_ddrawWidth > 0 && DDraw::s_ddrawHeight > 0 &&
                           vw.rect.x <= 0 && vw.rect.y <= 0 &&
                           vw.rect.x + vw.rect.w >= (int)DDraw::s_ddrawWidth &&
                           vw.rect.y + vw.rect.h >= (int)DDraw::s_ddrawHeight;
                };
                bool haveOverlay = haveChildOverlay;
                for (auto hwnd : tops) {
                    if (hwnd == ddHwnd) continue;
                    auto* vw = desktop.GetWindow(hwnd);
                    if (!vw || !vw->visible) continue;
                    if (vw->rect.w <= 0 || vw->rect.h <= 0) continue;
                    if (vw->rect.w < 50 || vw->rect.h < 20) continue;
                    if (coversFlippingScreen(*vw)) continue;
                    haveOverlay = true;
                    break;
                }
                if (haveOverlay) {
                    // Capture in physical desktop coordinates. SDL's logical
                    // viewport otherwise scales/letterboxes desktop.Render while
                    // SDL_RenderReadPixels reads unscaled physical pixels.
                    int savedLogicalW = 0, savedLogicalH = 0;
                    SDL_RendererLogicalPresentation savedMode = SDL_LOGICAL_PRESENTATION_DISABLED;
                    SDL_GetRenderLogicalPresentation(renderer, &savedLogicalW, &savedLogicalH, &savedMode);
                    if (savedLogicalW || savedLogicalH)
                        SDL_SetRenderLogicalPresentation(renderer, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
                    desktop.Render(renderer);
                    
                    // Get scale factor between virtual desktop and physical renderer output
                    int sdlW, sdlH;
                    SDL_GetCurrentRenderOutputSize(renderer, &sdlW, &sdlH);
                    float scaleX = 1.0f, scaleY = 1.0f;
                    if (desktop.GetScreenWidth() > 0 && desktop.GetScreenHeight() > 0) {
                        scaleX = (float)sdlW / (float)desktop.GetScreenWidth();
                        scaleY = (float)sdlH / (float)desktop.GetScreenHeight();
                    }
                    
                    bool capturedOverlay = false;
                    for (auto hwnd : tops) {
                        if (hwnd == ddHwnd && !haveChildOverlay) continue;
                        auto* vw = desktop.GetWindow(hwnd);
                        if (!vw || !vw->visible) continue;
                        if (vw->rect.w <= 0 || vw->rect.h <= 0) continue;
                        if (vw->rect.w < 50 || vw->rect.h < 20) continue;
                        if (hwnd != ddHwnd && coversFlippingScreen(*vw)) continue;

                        // Where the window is drawn, not its guest rect: a fullscreen
                        // window is scaled through displayOverride (Half-Life's 640x480
                        // Esc menu at 1280x960 was cut to its top-left quarter).
                        const SDL_Rect drawn = desktop.RenderedTopLevelRect(*vw);
                        SDL_Rect r = drawn;
                        if (r.x < 0) { r.w += r.x; r.x = 0; }
                        if (r.y < 0) { r.h += r.y; r.y = 0; }
                        if (r.x + r.w > sdlW) r.w = sdlW - r.x;
                        if (r.y + r.h > sdlH) r.h = sdlH - r.y;
                        if (r.w <= 0 || r.h <= 0) continue;
                        
                        std::vector<uint8_t> regionPixels((size_t)r.w * r.h * 4);
                        if (FlRenderReadPixels(renderer, &r,
                                SDL_PIXELFORMAT_BGRA32, regionPixels.data(), r.w * 4)) {
                            // BGRA32 = bytes B,G,R,A, matching the VK_FORMAT_B8G8R8A8
                            // image. Packed BGRA8888 is bytes A,R,G,B: black came out blue.
                            // Blit at physical position (scale virtual coords to swapchain)
                            const int32_t centeredDstX = std::max(0, std::min(sdlW - r.w,
                                (int32_t)((r.x + r.w * 0.5f) * scaleX - r.w * 0.5f)));
                            const int32_t centeredDstY = std::max(0, std::min(sdlH - r.h,
                                (int32_t)((r.y + r.h * 0.5f) * scaleY - r.h * 0.5f)));
                            g_vulkanPresenter.SetSdlDesktop(
                                regionPixels.data(), (uint32_t)r.w, (uint32_t)r.h, (uint32_t)r.w * 4,
                                hwnd == ddHwnd ? r.x - drawn.x : centeredDstX,
                                hwnd == ddHwnd ? r.y - drawn.y : centeredDstY,
                                hwnd == ddHwnd ? (uint32_t)drawn.w : 0,
                                hwnd == ddHwnd ? (uint32_t)drawn.h : 0);
                            capturedOverlay = true;
                        }
                        break;
                    }
                    if (!capturedOverlay)
                        g_vulkanPresenter.ClearSdlDesktop();
                    if (savedLogicalW || savedLogicalH)
                        SDL_SetRenderLogicalPresentation(renderer, savedLogicalW, savedLogicalH, savedMode);
                } else {
                    g_vulkanPresenter.ClearSdlDesktop();
                }
            } else if (g_vulkanPresenter.IsInitialized() && g_vulkanPresenter.HasSdlDesktop()) {
                g_vulkanPresenter.ClearSdlDesktop();
            }

}
}
