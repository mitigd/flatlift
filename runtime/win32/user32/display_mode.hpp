/* Current display mode, shared by USER32 (ChangeDisplaySettings, metrics),
 * GDI32 (GetDeviceCaps, palettized-display behavior) and DirectDraw
 * (SetDisplayMode). The display mode holds width, height and bpp.
 *
 * As in the host constructor, the host sets the startup mode from
 * the desktop it creates (StartDisplayMode) before the guest runs; until then
 * the size is 0. ChangeDisplaySettings and SetDisplayMode change it later. */
#pragma once

namespace User32 {

struct DisplayMode {
    int width = 0;
    int height = 0;
    int bpp = 32;
};

inline DisplayMode& display_mode() {
    static DisplayMode mode;
    return mode;
}

/* Startup mode: the host desktop's size at 32 bpp (Constructor.cpp). */
inline void StartDisplayMode(int width, int height) {
    display_mode() = DisplayMode{width, height, 32};
}

} // namespace User32
