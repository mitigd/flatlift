#pragma once
#include <cstdint>

namespace Gdi32::Font {

// Very basic 8x16 bitmap font (subset for ASCII 32-126)
// This is a common public domain BIOS/CGA font
extern const uint8_t g_font8x16[256][16];

}
