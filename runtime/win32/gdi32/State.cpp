/* GDI32 object tables and handle counters. */
#include "gdi32.hpp"
#include "internal.hpp"

namespace Gdi32 {

std::unordered_map<uint32_t, GdiContext> s_deviceContexts;
std::unordered_map<uint32_t, GdiBrush> s_brushes;
std::unordered_map<uint32_t, GdiPen> s_pens;
std::unordered_map<uint32_t, GdiBitmap> s_bitmaps;
std::unordered_map<uint32_t, GdiPalette> s_palettes;
std::unordered_map<uint32_t, GdiFont> s_fonts;
uint32_t s_nextDCHandle = 0x2000;
uint32_t s_nextBrushHandle = 0x7000;
uint32_t s_nextFontHandle = 0x6000;
uint32_t s_nextPenHandle = 0x8000;
uint32_t s_nextBitmapHandle = 0x3000;
uint32_t s_nextPaletteHandle = 0x5000;
uint32_t s_lastRealizedPalette = 0;
uint32_t s_lastCreatedGdiPalette = 0;

} // namespace Gdi32
