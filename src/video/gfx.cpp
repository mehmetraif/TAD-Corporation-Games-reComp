// SPDX-License-Identifier: GPL-3.0-or-later
#include "video/gfx.h"

namespace tad::gfx {

std::vector<u8> decode(std::span<const u8> src, const Layout &l, u32 &count) {
    if (count == 0) count = static_cast<u32>(src.size() * 8 / l.increment);
    const int area = l.width * l.height;
    std::vector<u8> out(static_cast<size_t>(count) * area, 0);
    const u64 bits = static_cast<u64>(src.size()) * 8;
    for (u32 code = 0; code < count; ++code) {
        u8 *dst = &out[static_cast<size_t>(code) * area];
        for (int p = 0; p < l.planes; ++p) {
            const u8 planebit = static_cast<u8>(1u << (l.planes - 1 - p));
            const u64 base = static_cast<u64>(code) * l.increment + l.plane[p];
            for (int y = 0; y < l.height; ++y) {
                for (int x = 0; x < l.width; ++x) {
                    const u64 bitpos = base + l.y[y] + l.x[x];
                    if (bitpos < bits && (src[bitpos >> 3] & (0x80u >> (bitpos & 7)))) dst[y * l.width + x] |= planebit;
                }
            }
        }
    }
    return out;
}

}  // namespace tad::gfx
