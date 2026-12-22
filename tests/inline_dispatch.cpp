#include "image.hpp"
#include <cassert>
#include <cstring>
#include <set>

static fl::Image make_image() {
    fl::Image image;
    image.base = image.entry = 0x400000;
    image.end = image.base + 0x200;
    image.mem.resize(0x200, 0xcc);
    image.code_ranges.push_back({image.base, image.end});
    // and eax,0xf0; add eax,0x400100; jmp eax
    const uint8_t code[] = {0x25, 0xf0, 0, 0, 0,
                            0x05, 0, 0x01, 0x40, 0, 0xff, 0xe0};
    memcpy(image.mem.data(), code, sizeof code);
    for (unsigned k = 0; k < 16; ++k) image.mem[0x100 + k * 16] = 0xc3;
    return image;
}

int main() {
    auto image = make_image();
    auto result = fl::analyze_image(image);
    const auto &targets = result.jump_tables.at(0x40000a);
    assert(targets.size() == 16);
    std::set<uint32_t> unique(targets.begin(), targets.end());
    for (unsigned k = 0; k < 16; ++k) assert(unique.count(0x400100 + k * 16));
    assert(result.insn_count == 19); // dispatch + every slot, with no data pointers

    // A partial-register write between mask and add invalidates the pattern.
    image = make_image();
    memmove(image.mem.data() + 7, image.mem.data() + 5, 7);
    image.mem[5] = 0xb0; image.mem[6] = 0; // mov al,0
    assert(fl::analyze_image(image).jump_tables.empty());

    // An unbounded mask must not scan the image as an instruction table.
    image = make_image();
    image.mem[2] = image.mem[3] = image.mem[4] = 0xff;
    assert(fl::analyze_image(image).jump_tables.empty());

    // Reject the table when even one possible destination lies outside code.
    image = make_image();
    image.code_ranges[0].hi = 0x4001f0;
    assert(fl::analyze_image(image).jump_tables.empty());
}
