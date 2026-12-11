// SPDX-License-Identifier: GPL-3.0-or-later
#include "video/gfx.h"

#include <algorithm>

namespace tad::gfx {

std::vector<u8> decode(std::span<const u8> src, const Layout &l, u32 &count) {
    if (count == 0) count = static_cast<u32>(src.size() * 8 / l.increment);
    const int area = l.width * l.height;
    std::vector<u8> out(static_cast<size_t>(count) * area, 0);
    const u64 bits = static_cast<u64>(src.size()) * 8;
    // Where each pixel's bits are in a tile (the byte from the tile's first,
    // and the shift), worked out once: the same for every tile whose bits
    // start on a byte and are all in the data. The others bit by bit.
    struct Bit {
        u32 byte;
        u8 shift;
    };
    std::vector<Bit> where(static_cast<size_t>(l.planes) * area);
    u64 last = 0;
    for (int y = 0; y < l.height; ++y)
        for (int x = 0; x < l.width; ++x)
            for (int p = 0; p < l.planes; ++p) {
                const u64 bit = static_cast<u64>(l.plane[p]) + l.y[y] + l.x[x];
                last = std::max(last, bit);
                where[static_cast<size_t>((y * l.width + x) * l.planes + p)] = {static_cast<u32>(bit >> 3),
                                                                                static_cast<u8>(7 - (bit & 7))};
            }
    const bool on_bytes = l.increment % 8 == 0;
    for (u32 code = 0; code < count; ++code) {
        u8 *dst = &out[static_cast<size_t>(code) * area];
        const u64 base = static_cast<u64>(code) * l.increment;
        if (on_bytes && base + last < bits) {
            const u8 *tile = src.data() + (base >> 3);
            const Bit *w = where.data();
            for (int i = 0; i < area; ++i) {
                unsigned pen = 0;
                for (int p = 0; p < l.planes; ++p, ++w) pen = (pen << 1) | ((tile[w->byte] >> w->shift) & 1u);
                dst[i] = static_cast<u8>(pen);
            }
            continue;
        }
        for (int p = 0; p < l.planes; ++p) {
            const u8 planebit = static_cast<u8>(1u << (l.planes - 1 - p));
            const u64 plane = base + l.plane[p];
            for (int y = 0; y < l.height; ++y) {
                for (int x = 0; x < l.width; ++x) {
                    const u64 bitpos = plane + l.y[y] + l.x[x];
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
