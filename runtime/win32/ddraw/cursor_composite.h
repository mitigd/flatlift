#include "boundary.hpp"
#include "diagnostics/PerfCounters.h"
using namespace User32;
#pragma once

#include "boundary.hpp"

namespace DDraw {

inline const Gdi32::GdiBitmap* CurrentCustomCursor() {
    if (!User32::IsCursorVisible()) return nullptr;
    const uint32_t handle = User32::GetCurrentCursorHandle();
    if (handle < 0x3000 || handle >= 0x5000) return nullptr;
    const auto* cursor = Gdi32::GetGdiBitmap(handle);
    if (!cursor || cursor->bpp != 32 || cursor->width <= 0 || cursor->height <= 0 ||
        cursor->pixels.size() < size_t(cursor->width) * cursor->height * 4) return nullptr;
    return cursor;
}

inline void CompositeCustomCursor(uint8_t* pixels, int width, int height,
                                  const Gdi32::GdiBitmap& cursor) {
    Desktop* desktop = User32::GetDesktop();
    if (!desktop) return;
    int x = desktop->GetMouseX(), y = desktop->GetMouseY();
    desktop->MapHostToGuest(x, y, x, y);
    x -= cursor.hotspotX;
    y -= cursor.hotspotY;
    for (int row = 0; row < cursor.height; ++row) {
        for (int col = 0; col < cursor.width; ++col) {
            const int dx = x + col, dy = y + row;
            if (dx < 0 || dy < 0 || dx >= width || dy >= height) continue;
            const uint8_t* src = cursor.pixels.data() + (size_t(row) * cursor.width + col) * 4;
            uint8_t* dst = pixels + (size_t(dy) * width + dx) * 4;
            const unsigned alpha = src[3];
            if (!alpha) continue;
            for (int channel = 0; channel < 3; ++channel)
                dst[channel] = (src[channel] * alpha + dst[channel] * (255 - alpha) + 127) / 255;
            dst[3] = 255;
        }
    }
}

} // namespace DDraw
