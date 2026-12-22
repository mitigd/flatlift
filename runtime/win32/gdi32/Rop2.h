#pragma once
#include <cstdint>

namespace Gdi32 {

// GDI binary raster operations (SetROP2). R2_* codes run 1..16; code-1 is a
// 4-bit truth table indexed by (pen bit << 1) | dest bit, applied bitwise.
// R2_COPYPEN (13) yields the pen, R2_NOT (6) inverts the destination, and
// R2_XORPEN (7) xors them.
constexpr int kR2CopyPen = 13;

inline uint32_t ApplyRop2(int rop2, uint32_t pen, uint32_t dst) {
    const unsigned t = (unsigned)(rop2 - 1) & 0xF;
    uint32_t out = 0;
    if (t & 1) out |= ~pen & ~dst;
    if (t & 2) out |= ~pen & dst;
    if (t & 4) out |= pen & ~dst;
    if (t & 8) out |= pen & dst;
    return out;
}

inline uint8_t ApplyRop2(int rop2, uint8_t pen, uint8_t dst) {
    return (uint8_t)ApplyRop2(rop2, (uint32_t)pen, (uint32_t)dst);
}

} // namespace Gdi32
