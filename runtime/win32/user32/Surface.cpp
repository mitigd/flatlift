/* GDI's pixel operations share the window manager's retained backing store.
 * Desktop owns clipping, resizing, child coverage, remote delivery and ROPs. */
#include "user32_internal.hpp"
namespace User32 {
bool SurfaceExists(uint32_t hwnd, bool nonClient) {
    return s_desktop && s_desktop->HasGdiAccum(hwnd, nonClient);
}
bool SurfaceSize(uint32_t hwnd, int& width, int& height, bool nonClient) {
    if (!s_desktop) return false;
    auto* win = s_desktop->GetWindow(hwnd);
    if (!win) return false;
    if (nonClient) { width = win->rect.w; height = win->rect.h; }
    else s_desktop->GetGuestClientSize(*win, width, height);
    return width > 0 && height > 0;
}
bool SurfaceCopy(uint32_t hwnd, std::vector<uint8_t>& pixels, int& width, int& height, bool nonClient) {
    return s_desktop && s_desktop->CopyGdiAccum(hwnd, pixels, width, height, nonClient);
}
void SurfaceBlit(uint32_t hwnd, const uint8_t* pixels, int x, int y, int w, int h, bool nonClient) {
    if (s_desktop) s_desktop->BlitToGdiAccum(hwnd, pixels, x, y, w, h, nonClient);
}
void SurfaceFill(uint32_t hwnd, int x, int y, int w, int h, uint32_t rgb, bool nonClient) {
    if (!s_desktop || w <= 0 || h <= 0) return;
    std::vector<uint8_t> pixels((size_t)w * h * 4);
    for (size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i] = rgb >> 16; pixels[i + 1] = rgb >> 8;
        pixels[i + 2] = rgb; pixels[i + 3] = 255;
    }
    SurfaceBlit(hwnd, pixels.data(), x, y, w, h, nonClient);
}
void SurfaceFillMask(uint32_t hwnd, const uint8_t* mask, int x, int y, int w, int h,
                     uint32_t rgb, bool nonClient) {
    if (s_desktop) s_desktop->FillMaskToGdiAccum(hwnd, mask, x, y, w, h, rgb, nonClient);
}
void SurfaceLine(uint32_t hwnd, int x1, int y1, int x2, int y2, uint32_t pen,
                 int rop2, bool skipLast, bool nonClient) {
    if (s_desktop) s_desktop->GdiDrawLineToWindow(hwnd, x1, y1, x2, y2, pen, rop2, skipLast, nonClient);
}
void SurfaceDropTextUnder(uint32_t hwnd, int x, int y, int w, int h, bool nonClient) {
    if (s_desktop) s_desktop->DropTextUnder(hwnd, x, y, w, h, nonClient);
}
bool WindowedClientOrigin(uint32_t hwnd, int& x, int& y) {
    auto* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win || win->parentHandle || win->fullscreen) return false;
    const auto nc = s_desktop->NonClientLayout(*win);
    x = win->rect.x + nc.client.left; y = win->rect.y + nc.client.top;
    return true;
}
}
