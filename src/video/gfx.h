// SPDX-License-Identifier: GPL-3.0-or-later
// Tile graphics decoding (planar ROM data to one byte per pixel) and palette
// formats shared by the boards.
#pragma once

#include <array>
#include <span>
#include <vector>

#include "common/types.h"

namespace tad::gfx {

// A tile layout in the notation of MAME's gfx_layout: offsets in bits, counted
// from the most significant bit of the data's first byte. The first plane
// gives the pixel's most significant bit.
struct Layout {
    int width, height, planes;
    std::array<u32, 4> plane;
    std::array<u32, 16> x, y;
    u32 increment;  // bits per tile
};

// Decodes `count` tiles (all that fit, when 0) into width*height bytes each.
std::vector<u8> decode(std::span<const u8> src, const Layout &layout, u32 &count);

// One tile, `index`, to width*height pens in `out`.
void decode_tile(std::span<const u8> src, const Layout &layout, u32 index, u8 *out);
// The reverse: writes width*height pens (their low `planes` bits) as tile
// `index` of `dst`, leaving every other bit as it was.
void encode_tile(std::span<u8> dst, const Layout &layout, u32 index, const u8 *pens);

// xBGR 4:4:4 (red in the low nibble) to XRGB8888.
inline u32 xbgr444(u16 w) {
    const u32 r = (w & 15) * 17, g = ((w >> 4) & 15) * 17, b = ((w >> 8) & 15) * 17;
    return 0xff000000u | (r << 16) | (g << 8) | b;
}

}  // namespace tad::gfx
