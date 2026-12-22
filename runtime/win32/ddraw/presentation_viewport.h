#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace DDraw {

inline bool HasPresentationViewport(uint32_t width, uint32_t height,
                                    uint32_t viewportWidth, uint32_t viewportHeight) {
    return viewportWidth > 0 && viewportHeight > 0 &&
           viewportWidth <= width && viewportHeight <= height;
}

inline void ScalePresentationViewport(const uint8_t* source, uint32_t width, uint32_t height,
                                      uint32_t sourcePitch, uint32_t viewportWidth,
                                      uint32_t viewportHeight, std::vector<uint8_t>& output) {
    output.resize((size_t)width * height * 4);
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t sourceY = (uint32_t)(((uint64_t)y * viewportHeight) / height);
        const uint8_t* sourceRow = source + (size_t)sourceY * sourcePitch;
        uint8_t* outputRow = output.data() + (size_t)y * width * 4;
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t sourceX = (uint32_t)(((uint64_t)x * viewportWidth) / width);
            std::memcpy(outputRow + (size_t)x * 4, sourceRow + (size_t)sourceX * 4, 4);
        }
    }
}

} // namespace DDraw
