// SPDX-License-Identifier: GPL-3.0-or-later
// Exzisus video: the two TC0010VCUs, as MAME's exzisus.cpp draws them (see
// NOTICE).
//
//   object (4 bytes): Y, number, X, attributes
//     number bit 7 clear: a 16x16 sprite, its 2x2 tiles at (number & 0x7f) * 8
//     number bit 7 set:   a 16x256 column, its 2x32 tiles at
//                         (number & 0x3f) * 128 + 0x400; bit 6 puts it 16
//                         pixels right of the previous column
//     attributes: bit 6 X bit 8, bits 0-3 colour
//   tile (2 bytes, little endian): CCTTTTTT TTTTTTTT (colour bits ORed in)
//   palette: three PROMs (R, G, B), 4 bits each through resistors
#include "boards/exzisus/exzisus.h"

#include "video/gfx.h"

namespace tad::exzisus {

namespace {

constexpr u8 kTransparent = 15;
constexpr u32 kObjects = 0x600;  // object list at the start of each chip's RAM

}  // namespace

u8 Video::prom_level(u8 v) {
    return static_cast<u8>(0x0e * (v & 1) + 0x1f * ((v >> 1) & 1) + 0x43 * ((v >> 2) & 1) + 0x8f * ((v >> 3) & 1));
}

void Video::decode(std::span<const u8> gfx0, std::span<const u8> gfx1, std::span<const u8> proms) {
    for (int j = 0; j < 2; ++j) {
        const std::span<const u8> src = j ? gfx1 : gfx0;
        const u32 half_bits = static_cast<u32>(src.size() / 2 * 8);
        layout_[j] = {
            8, 8, 4, {half_bits, half_bits + 4, 0, 4},
            {3, 2, 1, 0, 8 + 3, 8 + 2, 8 + 1, 8 + 0},
            {0 * 16, 1 * 16, 2 * 16, 3 * 16, 4 * 16, 5 * 16, 6 * 16, 7 * 16},
            16 * 8,
        };
        count_[j] = static_cast<u32>(src.size() / 2 * 8 / layout_[j].increment);
        gfx_[j] = gfx::decode(src, layout_[j], count_[j]);
    }
    for (u32 i = 0; i < 1024; ++i) {
        auto at = [&](u32 k) -> u8 { return k < proms.size() ? proms[k] : 0; };
        const u32 r = prom_level(at(i)), g = prom_level(at(i + 0x400)), b = prom_level(at(i + 0x800));
        palette_[i] = 0xff000000u | (r << 16) | (g << 8) | b;
    }
}

void Video::render(const std::array<u8, 0x2000> *vcu, bool flip, u32 hidden, u32 *out) const {
    for (int i = 0; i < kWidth * kHeight; ++i) out[i] = palette_[1023];

    for (int j = 0; j < 2; ++j) {
        const u8 *ram = vcu[j].data();
        auto vram = [&](u32 offs) { return ram[(kObjects + offs) & 0x1fff]; };
        int sx = 0;
        for (u32 offs = 0; offs < kObjects; offs += 4) {
            const u8 *obj = ram + offs;
            if (!(obj[0] | obj[1] | obj[2] | obj[3])) continue;
            const u8 num = obj[1], attr = obj[3];
            u32 gfx_offs;
            int height;
            if (!(num & 0x80)) {  // 16x16 sprite
                gfx_offs = (num & 0x7fu) << 3;
                height = 2;
                sx = obj[2] | ((attr & 0x40) << 2);
            } else {  // a column of the tilemap
                gfx_offs = ((num & 0x3fu) << 7) + 0x400;
                height = 32;
                if (num & 0x40)
                    sx += 16;
                else
                    sx = obj[2] | ((attr & 0x40) << 2);
            }
            if (hidden & (1u << (j * 2 + (height == 2 ? 1 : 0)))) continue;  // sx is kept for the next column
            const int sy = 256 - (height << 3) - obj[0];
            for (int xc = 0; xc < 2; ++xc) {
                u32 goffs = gfx_offs;
                for (int yc = 0; yc < height; ++yc, goffs += 2) {
                    const u32 code = ((vram(goffs + 1) << 8) | vram(goffs)) & 0x3fff;
                    const u32 color = (vram(goffs + 1) >> 6) | (attr & 0x0f);
                    int x = (sx + (xc << 3)) & 0xff;
                    int y = (sy + (yc << 3)) & 0xff;
                    if (flip) {
                        x = 248 - x;
                        y = 248 - y;
                    }
                    const u8 *tile = &gfx_[j][(code % count_[j]) * 64];
                    const u32 base = static_cast<u32>(j) * 256 + color * 16;
                    for (int py = 0; py < 8; ++py) {
                        const int dy = y + py;
                        if (dy < kFirstLine || dy >= kFirstLine + kHeight) continue;
                        const u8 *row = tile + (flip ? 7 - py : py) * 8;
                        u32 *dst = out + static_cast<size_t>(dy - kFirstLine) * kWidth;
                        for (int px = 0; px < 8; ++px) {
                            const int dx = x + px;
                            if (dx < 0 || dx >= kWidth) continue;
                            const u8 pen = row[flip ? 7 - px : px];
                            if (pen != kTransparent) dst[dx] = palette_[(base + pen) & 1023];
                        }
                    }
                }
                gfx_offs += static_cast<u32>(height) << 1;
            }
        }
    }
}

std::vector<GfxBank> Video::banks() const {
    std::vector<GfxBank> out;
    for (int j = 0; j < 2; ++j) {
        GfxBank b{j ? "VCU 1 tiles" : "VCU 0 tiles", j ? "bg1" : "bg0", layout_[j], 0, count_[j],
                  static_cast<u32>(j) * 256, 16, kTransparent};
        b.inverted = true;
        out.push_back(std::move(b));
    }
    return out;
}

}  // namespace tad::exzisus
