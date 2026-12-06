// SPDX-License-Identifier: GPL-3.0-or-later
#include "video/gfx.h"

#include <algorithm>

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

void decode_tile(std::span<const u8> src, const Layout &l, u32 index, u8 *out) {
    const u64 bits = static_cast<u64>(src.size()) * 8;
    std::fill(out, out + l.width * l.height, 0);
    for (int p = 0; p < l.planes; ++p) {
        const u8 planebit = static_cast<u8>(1u << (l.planes - 1 - p));
        const u64 base = static_cast<u64>(index) * l.increment + l.plane[p];
        for (int y = 0; y < l.height; ++y) {
            for (int x = 0; x < l.width; ++x) {
                const u64 bitpos = base + l.y[y] + l.x[x];
                if (bitpos < bits && (src[bitpos >> 3] & (0x80u >> (bitpos & 7)))) out[y * l.width + x] |= planebit;
            }
        }
    }
}

void encode_tile(std::span<u8> dst, const Layout &l, u32 index, const u8 *pens) {
    const u64 bits = static_cast<u64>(dst.size()) * 8;
    for (int p = 0; p < l.planes; ++p) {
        const u8 planebit = static_cast<u8>(1u << (l.planes - 1 - p));
        const u64 base = static_cast<u64>(index) * l.increment + l.plane[p];
        for (int y = 0; y < l.height; ++y) {
            for (int x = 0; x < l.width; ++x) {
                const u64 bitpos = base + l.y[y] + l.x[x];
                if (bitpos >= bits) continue;
                const u8 mask = static_cast<u8>(0x80u >> (bitpos & 7));
                if (pens[y * l.width + x] & planebit) dst[bitpos >> 3] |= mask;
                else dst[bitpos >> 3] &= static_cast<u8>(~mask);
            }
        }
    }
}

}  // namespace tad::gfx
