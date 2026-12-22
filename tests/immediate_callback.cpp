#include "image.hpp"
#include <cassert>
#include <cstring>

int main() {
    fl::Image image;
    image.base = image.entry = 0x400000;
    image.end = image.base + 64;
    image.mem.resize(64, 0xcc);
    image.code_ranges.push_back({image.base, image.end});
    /* push callback; mov eax, another_callback; cmp eax, constant; push outside_code; ret */
    const uint8_t caller[] = {0x68, 0x20, 0x00, 0x40, 0x00,
                              0xb8, 0x30, 0x00, 0x40, 0x00,
                              0x3d, 0x25, 0x00, 0x40, 0x00,
                              0x68, 0x00, 0x00, 0x50, 0x00, 0xc3};
    memcpy(image.mem.data(), caller, sizeof caller);
    image.mem[0x20] = image.mem[0x30] = 0xc3;
    assert(image.addr_taken.empty());
    auto result = fl::analyze_image(image);
    assert(result.funcs.count(image.entry));
    assert(result.funcs.at(0x400020) == fl::SeedKind::Data);
    assert(result.funcs.at(0x400030) == fl::SeedKind::Data);
    assert(!result.funcs.count(0x500000));
    assert(!result.funcs.count(0x400025));
}
