/* Window pixel layers shared by USER32 and GDI32.
 *
 * Every window owns a client layer and a whole-window layer (GetWindowDC,
 * origin at the window's top-left). Pixels are top-down BGRA with a pitch of
 * width * 4. USER32 sizes the layers with the window and presents them; GDI32
 * draws into them through window DCs. Coordinates are device pixels of the
 * layer; drawing is clipped to it. */
#pragma once
#include <cstdint>
#include <vector>

namespace User32 {


/* True when the window has a layer of non-zero size. */
bool SurfaceExists(uint32_t hwnd, bool nonClient = false);
bool SurfaceSize(uint32_t hwnd, int& width, int& height, bool nonClient = false);

/* Copy of the layer's pixels; false when the window has no layer. */
bool SurfaceCopy(uint32_t hwnd, std::vector<uint8_t>& bgra, int& width, int& height, bool nonClient = false);

/* Writes a top-down BGRA block (pitch w * 4). */
void SurfaceBlit(uint32_t hwnd, const uint8_t* bgra, int x, int y, int w, int h, bool nonClient = false);
/* Fills a rectangle with a COLORREF-ordered RGB value (0x00bbggrr). */
void SurfaceFill(uint32_t hwnd, int x, int y, int w, int h, uint32_t rgb, bool nonClient = false);
/* Paints rgb wherever mask (w * h bytes, top-down) is non-zero. */
void SurfaceFillMask(uint32_t hwnd, const uint8_t* mask, int x, int y, int w, int h,
                     uint32_t rgb, bool nonClient = false);
/* One-pixel line in 0x00RRGGBB combined with the layer through a SetROP2 code;
 * skipLast leaves out the end point, as LineTo does. */
void SurfaceLine(uint32_t hwnd, int x1, int y1, int x2, int y2, uint32_t pen,
                 int rop2 = 13, bool skipLast = false, bool nonClient = false);

void SurfaceDropTextUnder(uint32_t hwnd, int x, int y, int w, int h, bool nonClient = false);

} // namespace User32
