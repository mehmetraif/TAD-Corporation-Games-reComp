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

#include "video/gfx.h"

namespace tad::cabal {

namespace {

using gfx::Layout;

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
    char_count_ = tile_count_ = sprite_count_ = 0;
    chars_ = gfx::decode(chars, kTextLayout, char_count_);
    tiles_ = gfx::decode(tiles, kTileLayout, tile_count_);
    sprites_ = gfx::decode(sprites, kSpriteLayout, sprite_count_);
}

// The lines are drawn a tile at a time, whole tiles across the screen.
static_assert(Video::kWidth % 16 == 0);

void Video::render(const State &s, u32 *out) const {
    constexpr int kTop = kFirstLine, kBottom = kFirstLine + kHeight;  // screen lines [16, 240)
    std::vector<u16> pens(static_cast<size_t>(kWidth) * kHeight);
    auto pen_at = [&](int x, int y) -> u16 & { return pens[static_cast<size_t>(y - kTop) * kWidth + x]; };

    // Background: 16x16 tiles of 16x16 pixels, drawn opaque (black when hidden).
    constexpr u16 kBlack = 0xffff;
    if (s.hidden & 1) std::fill(pens.begin(), pens.end(), kBlack);
    for (int y = kTop; y < kBottom && !(s.hidden & 1); ++y) {
        // A tile at a time: its code and colour once, then its pixels on the line.
        const int my = s.flip ? 255 - y : y;
        u16 *line = &pen_at(0, y);
        for (int col = 0; col < kWidth / 16; ++col) {
            const u16 tile = s.bg_vram[(my >> 4) * 16 + (s.flip ? 15 - col : col)];
            const u32 code = (tile & 0xfffu) % tile_count_;
            const u8 *src = &tiles_[code * 256 + (my & 15) * 16];
            const u16 base = static_cast<u16>(kBgColorBase + (tile >> 12) * 16);
            for (int k = 0; k < 16; ++k) line[col * 16 + k] = static_cast<u16>(base + src[s.flip ? 15 - k : k]);
        }
    }

    // Sprites: the first entry is drawn last, on top. Pen 15 is transparent.
    for (int i = 255; i >= 0 && !(s.hidden & 2); --i) {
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
    for (int y = kTop; y < kBottom && !(s.hidden & 4); ++y) {
        const int my = s.flip ? 255 - y : y;
        u16 *line = &pen_at(0, y);
        for (int col = 0; col < kWidth / 8; ++col) {
            const u16 tile = s.text_vram[(my >> 3) * 32 + (s.flip ? 31 - col : col)];
            const u32 code = (tile & 0x3ffu) % char_count_;
            const u8 *src = &chars_[code * 64 + (my & 7) * 8];
            const u16 base = static_cast<u16>(kTextColorBase + (tile >> 10) * 4);
            for (int k = 0; k < 8; ++k) {
                const u8 pen = src[s.flip ? 7 - k : k];
                if (pen != 3) line[col * 8 + k] = static_cast<u16>(base + pen);
            }
        }
    }

    // Palette: xBGR 4:4:4 to XRGB8888.
    std::array<u32, 1024> rgb;
    for (int i = 0; i < 1024; ++i) rgb[i] = gfx::xbgr444(s.palette[i]);
    for (size_t i = 0; i < pens.size(); ++i) out[i] = pens[i] == kBlack ? 0xff000000u : rgb[pens[i] & 1023];
}

std::vector<GfxBank> Video::banks() const {
    return {
        {"Text", "chars", kTextLayout, 0, char_count_, kTextColorBase, 64, 3},
        {"Background tiles", "tiles", kTileLayout, 0, tile_count_, kBgColorBase, 16, -1},
        {"Sprites", "sprites", kSpriteLayout, 0, sprite_count_, kSpriteColorBase, 16, 15},
    };
}

bool Video::decode_tile(int bank, u32 code, std::span<const u8> region) {
    const std::vector<GfxBank> all = banks();
    std::vector<u8> *const pens[] = {&chars_, &tiles_, &sprites_};
    if (bank < 0 || static_cast<size_t>(bank) >= all.size() || code >= all[static_cast<size_t>(bank)].count) return false;
    const GfxBank &b = all[static_cast<size_t>(bank)];
    const size_t area = static_cast<size_t>(b.layout.width) * b.layout.height, at = (b.first + code) * area;
    std::vector<u8> &into = *pens[bank];
    if (at + area > into.size()) return false;
    gfx::decode_tile(region, b.layout, b.first + code, into.data() + at);
    return true;
}

}  // namespace tad::cabal
