#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <algorithm>
#include <cmath>

namespace DepthConversion {
template<class T>
inline T FromNormalized(double value) {
    const double depth = std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 1.0;
    return (T)(depth * (double)std::numeric_limits<T>::max() + 0.5);
}

// Fixed-size loads keep the inner loop vectorizable, including unaligned input.
template<class T>
inline void ToFloat(const uint8_t* src, float* dst, size_t count) {
    constexpr double scale = 1.0 / (double)std::numeric_limits<T>::max();
    for (size_t i = 0; i < count; ++i) {
        T value;
        std::memcpy(&value, src + i * sizeof(T), sizeof(T));
        dst[i] = (float)((double)value * scale);
    }
}

template<class T>
inline void RowsToFloat(const uint8_t* src, float* dst, size_t width, size_t rows, size_t pitch) {
    if (pitch == width * sizeof(T)) {
        ToFloat<T>(src, dst, width * rows);
        return;
    }
    for (size_t y = 0; y < rows; ++y)
        ToFloat<T>(src + y * pitch, dst + y * width, width);
}
}
