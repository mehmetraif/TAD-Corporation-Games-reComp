// SPDX-License-Identifier: GPL-3.0-or-later
// Cabal video: tile decoding and the three layers. Layouts and sprite format
// as documented in MAME's cabal.cpp (see NOTICE).
//
//   palette  0-255: text (64 colours of 4), 256-511: sprites (16 of 16),
//            512-767: background (16 of 16); xBGR 4:4:4 words
//   sprites  word 0: -------E YYYYYYYY   (E: enable)
//            word 1: ----??TT TTTTTTTT   (tile)
//            word 2: -CCCCF-X XXXXXXXX   (colour, flip X, X)
#include "boards/cabal/cabal.h"

#include <array>

namespace tad::cabal {

namespace {

struct Layout {
    int width, height, planes;
    std::array<u32, 4> plane;
    std::array<u32, 16> x, y;
    u32 increment;  // bits per element
};

// Bit offsets count from the most significant bit of the first byte; the
// first plane gives the pixel's most significant bit.
std::vector<u8> decode_layout(std::span<const u8> src, const Layout &l, u32 &count) {
    count = static_cast<u32>(src.size() * 8 / l.increment);
    const int area = l.width * l.height;
    std::vector<u8> out(static_cast<size_t>(count) * area, 0);
    for (u32 code = 0; code < count; ++code) {
        u8 *dst = &out[static_cast<size_t>(code) * area];
        for (int p = 0; p < l.planes; ++p) {
            const u8 planebit = static_cast<u8>(1u << (l.planes - 1 - p));
            const u32 base = code * l.increment + l.plane[p];
            for (int y = 0; y < l.height; ++y) {
                for (int x = 0; x < l.width; ++x) {
                    const u32 bitpos = base + l.y[y] + l.x[x];
                    if (src[bitpos >> 3] & (0x80u >> (bitpos & 7))) dst[y * l.width + x] |= planebit;
                }
            }
        }
    }
    return out;
}

constexpr Layout kTextLayout = {
    8, 8, 2, {0, 4, 0, 0},
    {3, 2, 1, 0, 8 + 3, 8 + 2, 8 + 1, 8 + 0},
    {0 * 16, 1 * 16, 2 * 16, 3 * 16, 4 * 16, 5 * 16, 6 * 16, 7 * 16},
    16 * 8,
};

constexpr Layout kTileLayout = {
    16, 16, 4, {8, 12, 0, 4},
    {3, 2, 1, 0, 16 + 3, 16 + 2, 16 + 1, 16 + 0, 32 * 16 + 3, 32 * 16 + 2, 32 * 16 + 1, 32 * 16 + 0, 33 * 16 + 3,
     33 * 16 + 2, 33 * 16 + 1, 33 * 16 + 0},
    {0 * 32, 1 * 32, 2 * 32, 3 * 32, 4 * 32, 5 * 32, 6 * 32, 7 * 32, 8 * 32, 9 * 32, 10 * 32, 11 * 32, 12 * 32, 13 * 32,
     14 * 32, 15 * 32},
    64 * 16,
};

constexpr Layout kSpriteLayout = {
    16, 16, 4, {8, 12, 0, 4},
    {3, 2, 1, 0, 16 + 3, 16 + 2, 16 + 1, 16 + 0, 32 + 3, 32 + 2, 32 + 1, 32 + 0, 48 + 3, 48 + 2, 48 + 1, 48 + 0},
    {30 * 32, 28 * 32, 26 * 32, 24 * 32, 22 * 32, 20 * 32, 18 * 32, 16 * 32, 14 * 32, 12 * 32, 10 * 32, 8 * 32, 6 * 32,
     4 * 32, 2 * 32, 0 * 32},
    64 * 16,
};

constexpr u32 kTextColorBase = 0;
constexpr u32 kSpriteColorBase = 16 * 16;
constexpr u32 kBgColorBase = 32 * 16;

}  // namespace

void Video::decode(std::span<const u8> chars, std::span<const u8> tiles, std::span<const u8> sprites) {
    chars_ = decode_layout(chars, kTextLayout, char_count_);
    tiles_ = decode_layout(tiles, kTileLayout, tile_count_);
    sprites_ = decode_layout(sprites, kSpriteLayout, sprite_count_);
}

void Video::render(const State &s, u32 *out) const {
    constexpr int kTop = kFirstLine, kBottom = kFirstLine + kHeight;  // screen lines [16, 240)
    std::vector<u16> pens(static_cast<size_t>(kWidth) * kHeight);
    auto pen_at = [&](int x, int y) -> u16 & { return pens[static_cast<size_t>(y - kTop) * kWidth + x]; };

    // Background: 16x16 tiles of 16x16 pixels, drawn opaque.
    for (int y = kTop; y < kBottom; ++y) {
        const int my = s.flip ? 255 - y : y;
        for (int x = 0; x < kWidth; ++x) {
            const int mx = s.flip ? 255 - x : x;
            const u16 tile = s.bg_vram[(my >> 4) * 16 + (mx >> 4)];
            const u32 code = (tile & 0xfffu) % tile_count_;
            const u8 pen = tiles_[code * 256 + (my & 15) * 16 + (mx & 15)];
            pen_at(x, y) = static_cast<u16>(kBgColorBase + (tile >> 12) * 16 + pen);
        }
    }

    // Sprites: the first entry is drawn last, on top. Pen 15 is transparent.
    for (int i = 255; i >= 0; --i) {
        const u16 *spr = s.spriteram + i * 4;
        if (!(spr[0] & 0x100)) continue;
        const u32 code = (spr[1] & 0xfffu) % sprite_count_;
        const u32 color = (spr[2] & 0x7800) >> 11;
        int sy = spr[0] & 0xff;
        int sx = spr[2] & 0x1ff;
        bool flipx = spr[2] & 0x0400;
        bool flipy = false;
        if (sx > 256) sx -= 512;
        if (s.flip) {
            sx = 240 - sx;
            sy = 240 - sy;
            flipx = !flipx;
            flipy = !flipy;
        }
        const u8 *gfx = &sprites_[code * 256];
        for (int py = 0; py < 16; ++py) {
            const int y = sy + py;
            if (y < kTop || y >= kBottom) continue;
            const int srow = flipy ? 15 - py : py;
            for (int px = 0; px < 16; ++px) {
                const int x = sx + px;
                if (x < 0 || x >= kWidth) continue;
                const u8 pen = gfx[srow * 16 + (flipx ? 15 - px : px)];
                if (pen != 15) pen_at(x, y) = static_cast<u16>(kSpriteColorBase + color * 16 + pen);
            }
        }
    }

    // Text: 32x32 tiles of 8x8 pixels; pen 3 is transparent.
    for (int y = kTop; y < kBottom; ++y) {
        const int my = s.flip ? 255 - y : y;
        for (int x = 0; x < kWidth; ++x) {
            const int mx = s.flip ? 255 - x : x;
            const u16 tile = s.text_vram[(my >> 3) * 32 + (mx >> 3)];
            const u32 code = (tile & 0x3ffu) % char_count_;
            const u8 pen = chars_[code * 64 + (my & 7) * 8 + (mx & 7)];
            if (pen != 3) pen_at(x, y) = static_cast<u16>(kTextColorBase + (tile >> 10) * 4 + pen);
        }
    }

    // Palette: xBGR 4:4:4 to XRGB8888.
    std::array<u32, 1024> rgb;
    for (int i = 0; i < 1024; ++i) {
        const u16 w = s.palette[i];
        const u32 r = (w & 15) * 17, g = ((w >> 4) & 15) * 17, b = ((w >> 8) & 15) * 17;
        rgb[i] = 0xff000000u | (r << 16) | (g << 8) | b;
    }
    for (size_t i = 0; i < pens.size(); ++i) out[i] = rgb[pens[i] & 1023];
}

}  // namespace tad::cabal
