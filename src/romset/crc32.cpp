// SPDX-License-Identifier: GPL-3.0-or-later
#include "romset/crc32.h"

#include <array>

namespace tad::romset {

namespace {
const std::array<u32, 256> &table() {
    static const std::array<u32, 256> t = [] {
        std::array<u32, 256> out{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
            out[i] = c;
        }
        return out;
    }();
    return t;
}
}  // namespace

u32 crc32(std::span<const u8> data, u32 crc) {
    const auto &t = table();
    crc = ~crc;
    for (u8 b : data) crc = t[(crc ^ b) & 0xff] ^ (crc >> 8);
    return ~crc;
}

}  // namespace tad::romset
