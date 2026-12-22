#pragma once
#include <cstdint>
#include <memory>
#include <vector>
namespace FlMenu {
struct Frame {
    int width = 0, height = 0;
    uint64_t serial = 0;
    std::vector<uint8_t> pixels;
};
// Immutable snapshot; drawing and SDL_ttf stay on the SDL thread.
std::shared_ptr<const Frame> Snapshot();
}
