// SPDX-License-Identifier: GPL-3.0-or-later
// Blood Bros. video: three tilemaps and the SEI0210's sprites. Layouts,
// colour bases, sprite format and priorities as documented in MAME's
// bloodbro.cpp and sei021x_sei0220_spr.cpp (see NOTICE).
//
//   palette  0-255: sprites, 1024-1279: background, 1280-1535: foreground,
//            1792-2047: text (16 colours of 16 each); xBGR 4:4:4
//   sprites  word 0: DYXP--WW WHHHCCCC  (disable, flip Y/X, priority,
//                                        width-1, height-1, colour)
//            word 1: ---TTTTT TTTTTTTT  (native mode: BBTTTTTT TTTTTTTT, B a
//                                        palette bank, sprite_bank())
//            word 2: -------X XXXXXXXX
//            word 3: -------Y YYYYYYYY
#include "boards/bloodbro/bloodbro.h"
#include "boards/bloodbro/bloodbro_game.h"

#include <algorithm>
#include <array>

#include "video/gfx.h"

namespace tad::bloodbro {

namespace {

// Tiles and sprites: 16x16, 4 bits per pixel, 128 bytes each.
constexpr gfx::Layout kTileLayout = {
    16, 16, 4, {8, 12, 0, 4},
    {3, 2, 1, 0, 16 + 3, 16 + 2, 16 + 1, 16 + 0, 32 * 16 + 3, 32 * 16 + 2, 32 * 16 + 1, 32 * 16 + 0, 32 * 16 + 16 + 3,
     32 * 16 + 16 + 2, 32 * 16 + 16 + 1, 32 * 16 + 16 + 0},
    {0 * 16, 2 * 16, 4 * 16, 6 * 16, 8 * 16, 10 * 16, 12 * 16, 14 * 16, 16 * 16, 18 * 16, 20 * 16, 22 * 16, 24 * 16,
     26 * 16, 28 * 16, 30 * 16},
    128 * 8,
};

constexpr u32 kSpriteColorBase = 0x00 * 16;
constexpr u32 kBgColorBase = 0x40 * 16;
constexpr u32 kFgColorBase = 0x50 * 16;
constexpr u32 kTextColorBase = 0x70 * 16;
constexpr u32 kFgTileBase = 0x1000;
constexpr u16 kBlack = 2048;  // a pen past the palette: nothing drawn
constexpr u8 kTransparent = 15;

// Pixel priorities, as in MAME's priority bitmap: background 0, foreground
// 1, sprite 31. A sprite with its priority bit is hidden by the foreground;
// every sprite is hidden by the sprites before it in the list.
constexpr u8 kPriFg = 1, kPriSprite = 31;

}  // namespace

void Video::decode(std::span<const u8> chars, std::span<const u8> tiles, std::span<const u8> sprites) {
    // Characters: planes 0-1 in the first half of the ROMs, 2-3 in the second.
    const u32 half_bits = static_cast<u32>(chars.size() / 2 * 8);
    char_layout_ = {
        8, 8, 4, {0, 4, half_bits, half_bits + 4},
        {3, 2, 1, 0, 8 + 3, 8 + 2, 8 + 1, 8 + 0},
        {0 * 16, 1 * 16, 2 * 16, 3 * 16, 4 * 16, 5 * 16, 6 * 16, 7 * 16},
        16 * 8,
    };
    char_count_ = static_cast<u32>(chars.size() / 2 * 8 / char_layout_.increment);
    tile_count_ = sprite_count_ = 0;
    chars_ = gfx::decode(chars, char_layout_, char_count_);
    tiles_ = gfx::decode(tiles, kTileLayout, tile_count_);
    sprites_ = gfx::decode(sprites, kTileLayout, sprite_count_);
}

// The lines are drawn a tile at a time, whole tiles across the screen.
static_assert(Video::kWidth % 16 == 0);

void Video::render(const State &s, u32 *out) const {
    std::array<u32, 2049> rgb;
    for (int i = 0; i < 2048; ++i) rgb[i] = gfx::xbgr444(s.palette[i]);
    rgb[kBlack] = 0xff000000u;

    // The sprites that reach a visible line, in the list's order, with what
    // a line needs of each worked out once.
    struct Sprite {
        int sx, sy, sizex, sizey;
        u32 code, pmask;
        u16 pen_base;
        bool flipx, flipy;
    };
    std::array<Sprite, 512> list;
    int listed = 0;
    if (!(s.layer_disable & 0x10)) {
        for (int i = 0; i < 512; ++i) {
            const u16 *w = s.spriteram + i * 4;
            if (w[0] & 0x8000) continue;
            Sprite p;
            p.flipy = w[0] & 0x4000, p.flipx = w[0] & 0x2000;
            p.pmask = ((w[0] & 0x0800) ? 0x02u : 0u) | 0x80000000u;
            p.sizex = ((w[0] >> 7) & 7) + 1, p.sizey = ((w[0] >> 4) & 7) + 1;
            const u32 color = sprite_bank(w[1], sprite_count_) * 16 + (w[0] & 15);
            p.pen_base = static_cast<u16>(kSpriteColorBase + color * 16);
            p.code = sprite_tile(w[1], sprite_count_);
            p.sx = w[2] & 0x1ff, p.sy = w[3] & 0x1ff;
            if (p.sx >= 0x180) p.sx -= 0x200;
            if (p.sy >= 0x180) p.sy -= 0x200;
            if (p.sy >= kFirstLine + kHeight || p.sy + 16 * p.sizey <= kFirstLine) continue;
            list[static_cast<size_t>(listed++)] = p;
        }
    }

    std::array<u16, kWidth> pens;
    std::array<u8, kWidth> pri;
    for (int y = kFirstLine; y < kFirstLine + kHeight; ++y) {
        pens.fill(kBlack);
        pri.fill(0);

        // A tile at a time: its code and colour once, then its pixels on the line.
        auto draw_layer = [&](const u16 *vram, u32 tile_base, u32 color_base, u16 sx, u16 sy, bool opaque) {
            const int ty = (y + sy) & 255;
            const u16 *row = vram + (ty >> 4) * 32;
            for (int x = 0; x < kWidth;) {
                const int tx = (x + sx) & 511;
                const int n = std::min(16 - (tx & 15), kWidth - x);
                const u16 tile = row[tx >> 4];
                const u32 code = (tile_base + (tile & 0xfffu)) % tile_count_;
                const u8 *src = &tiles_[code * 256 + (ty & 15) * 16 + (tx & 15)];
                const u16 base = static_cast<u16>(color_base + (tile >> 12) * 16);
                if (opaque) {
                    for (int k = 0; k < n; ++k) pens[x + k] = static_cast<u16>(base + src[k]);
                } else {
                    for (int k = 0; k < n; ++k) {
                        if (src[k] == kTransparent) continue;
                        pens[x + k] = static_cast<u16>(base + src[k]);
                        pri[x + k] = kPriFg;
                    }
                }
                x += n;
            }
        };
        if (!(s.layer_disable & 0x01)) draw_layer(s.bg_vram, 0, kBgColorBase, s.scroll[0], s.scroll[1], true);
        if (!(s.layer_disable & 0x02))
            draw_layer(s.fg_vram, kFgTileBase, kFgColorBase, s.scroll[2], s.scroll[3], false);

        for (int i = 0; i < listed; ++i) {
            const Sprite &p = list[static_cast<size_t>(i)];
            const int r = y - p.sy;
            if (r < 0 || r >= 16 * p.sizey) continue;
            const int block = r >> 4;  // which tile row of the sprite, on screen
            const int ay = p.flipy ? p.sizey - 1 - block : block;
            const int srow = p.flipy ? 15 - (r & 15) : (r & 15);
            for (int ax = 0; ax < p.sizex; ++ax) {
                // Tiles run down each column, then across.
                const u32 tile = (p.code + static_cast<u32>(ax * p.sizey + ay)) % sprite_count_;
                const int left = p.flipx ? p.sx + 16 * (p.sizex - ax - 1) : p.sx + 16 * ax;
                if (left <= -16 || left >= kWidth) continue;
                const u8 *src = &sprites_[tile * 256 + srow * 16];
                const int from = left < 0 ? -left : 0, to = left + 16 > kWidth ? kWidth - left : 16;
                for (int px = from; px < to; ++px) {
                    const int dx = left + px;
                    const u8 pen = src[p.flipx ? 15 - px : px];
                    if (pen == kTransparent) continue;
                    if (!((1u << pri[dx]) & p.pmask)) pens[dx] = static_cast<u16>(p.pen_base + pen);
                    pri[dx] = kPriSprite;
                }
            }
        }

        if (!(s.layer_disable & 0x08)) {
            const u16 *row = s.text_vram + (y >> 3) * 32;
            for (int col = 0; col < kWidth / 8; ++col) {
                const u16 tile = row[col];
                const u32 code = (tile & 0xfffu) % char_count_;
                const u8 *src = &chars_[code * 64 + (y & 7) * 8];
                const u16 base = static_cast<u16>(kTextColorBase + (tile >> 12) * 16);
                for (int k = 0; k < 8; ++k)
                    if (src[k] != kTransparent) pens[col * 8 + k] = static_cast<u16>(base + src[k]);
            }
        }

        u32 *dst = out + static_cast<size_t>(y - kFirstLine) * kWidth;
        for (int x = 0; x < kWidth; ++x) dst[x] = rgb[pens[x]];
    }
}

std::vector<GfxBank> Video::banks() const {
    const u32 bg = std::min(tile_count_, kFgTileBase), fg = tile_count_ > kFgTileBase ? tile_count_ - kFgTileBase : 0;
    return {
        {"Text", "txtiles", char_layout_, 0, char_count_, kTextColorBase, 16, kTransparent},
        {"Background tiles", "bgtiles", kTileLayout, 0, bg, kBgColorBase, 16, -1},
        {"Foreground tiles", "bgtiles", kTileLayout, kFgTileBase, fg, kFgColorBase, 16, kTransparent},
        {"Sprites", "sprites", kTileLayout, 0, sprite_count_, kSpriteColorBase, 16, kTransparent},
    };
}

bool Video::decode_tile(int bank, u32 code, std::span<const u8> region) {
    const std::vector<GfxBank> all = banks();
    std::vector<u8> *const pens[] = {&chars_, &tiles_, &tiles_, &sprites_};
    if (bank < 0 || static_cast<size_t>(bank) >= all.size() || code >= all[static_cast<size_t>(bank)].count) return false;
    const GfxBank &b = all[static_cast<size_t>(bank)];
    const size_t area = static_cast<size_t>(b.layout.width) * b.layout.height, at = (b.first + code) * area;
    std::vector<u8> &into = *pens[bank];
    if (at + area > into.size()) return false;
    gfx::decode_tile(region, b.layout, b.first + code, into.data() + at);
    return true;
}

}  // namespace tad::bloodbro
