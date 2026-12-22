/* USER32 operations other host DLLs call directly. Guest addresses travel as
 * their 32-bit values (HWND, pointer-typed parameters), as in the guest ABI. */
#pragma once
#include <cstdint>
#include "../windefs.hpp"
#include <cstddef>
#include <vector>

namespace User32 {

int ReleaseDC(HWND hWnd, void* hDC);
int SendMessageA(void* hWnd, uint32_t Msg, uint32_t wParam, int32_t lParam);
int ClientToScreen(void* hWnd, void* lpPoint);

/* For a windowed top-level window (not fullscreen): the screen position of its
 * client area's top-left corner. False for child and fullscreen windows. */
bool WindowedClientOrigin(uint32_t hwnd, int& x, int& y);

/* Palette indices of a BI_RLE4/BI_RLE8 bitmap (Resources.cpp). */
bool FlDecodeRleBitmapIndices(const uint8_t* src, size_t srcSize, int width, int height,
                              uint32_t compression, std::vector<uint8_t>& out);

} // namespace User32
