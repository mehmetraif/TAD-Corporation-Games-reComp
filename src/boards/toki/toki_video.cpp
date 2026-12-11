// SPDX-License-Identifier: GPL-3.0-or-later
// Toki video: three tilemaps and the sprites. Layouts, scroll register bits
// and the sprite format as documented in MAME's toki.cpp (see NOTICE).
//
//   palette  0-255: sprites, 256-511: text, 512-767: background,
//            768-1023: foreground (16 colours of 16 each); xBGR 4:4:4
//   tiles    cccctttt tttttttt (colour, tile); pen 15 is transparent
//   sprites  word 0: -------F XXXXYYYY  (flip X, X and Y offsets in 16s)
//            word 1: cccctttt tttttttt
//            word 2: T------X XXXXXXXX  (tile bit 12, X)
//            word 3: -------Y YYYYYYYY
#include "boards/toki/toki.h"

#include <algorithm>

#include "video/gfx.h"

namespace tad::toki {

namespace {

constexpr gfx::Layout kTileLayout = {
    16, 16, 4, {8, 12, 0, 4},
    {3, 2, 1, 0, 16 + 3, 16 + 2, 16 + 1, 16 + 0, 64 * 8 + 3, 64 * 8 + 2, 64 * 8 + 1, 64 * 8 + 0, 64 * 8 + 16 + 3,
     64 * 8 + 16 + 2, 64 * 8 + 16 + 1, 64 * 8 + 16 + 0},
    {0 * 32, 1 * 32, 2 * 32, 3 * 32, 4 * 32, 5 * 32, 6 * 32, 7 * 32, 8 * 32, 9 * 32, 10 * 32, 11 * 32, 12 * 32, 13 * 32,
     14 * 32, 15 * 32},
    128 * 8,
};

constexpr u32 kSpriteColorBase = 0;
constexpr u32 kTextColorBase = 16 * 16;
constexpr u32 kBgColorBase = 32 * 16;
constexpr u32 kFgColorBase = 48 * 16;
constexpr u8 kTransparent = 15;

// Scroll values from the CRTC words: 9 bits, with the low bit rotated.
int scroll_x(const u16 *s, int hi, int lo) {
    return ((s[lo] & 0x7f) << 1) | ((s[lo] & 0x80) >> 7) | ((s[hi] & 0x10) << 4);
}

}  // namespace

void Video::decode(std::span<const u8> chars, std::span<const u8> sprites, std::span<const u8> bg,
                   std::span<const u8> fg) {
    // Characters: the two halves of the region hold planes 0-1 and 2-3.
    const u32 half_bits = static_cast<u32>(chars.size() / 2 * 8);
    char_layout_ = {
        8, 8, 4, {half_bits, half_bits + 4, 0, 4},
        {3, 2, 1, 0, 8 + 3, 8 + 2, 8 + 1, 8 + 0},
        {0 * 16, 1 * 16, 2 * 16, 3 * 16, 4 * 16, 5 * 16, 6 * 16, 7 * 16},
        16 * 8,
    };
    char_count_ = static_cast<u32>(chars.size() / 2 * 8 / char_layout_.increment);
    sprite_count_ = bg_count_ = fg_count_ = 0;
    chars_ = gfx::decode(chars, char_layout_, char_count_);
    sprites_ = gfx::decode(sprites, kTileLayout, sprite_count_);
    bg_ = gfx::decode(bg, kTileLayout, bg_count_);
    fg_ = gfx::decode(fg, kTileLayout, fg_count_);
}

// The lines are drawn a tile at a time, whole tiles across the screen.
static_assert(Video::kWidth % 16 == 0);

void Video::draw_line(const State &s, int y, u16 *line) const {
    const bool flip = (s.scroll[0x28] & 0x8000) == 0;
    const int sy = flip ? 255 - y : y;  // the line in unflipped screen space

    auto draw_layer = [&](const u16 *vram, const std::vector<u8> &gfx, u32 count, u32 color_base, int sx, int sy0,
                          bool opaque) {
        const int ty = (sy + sy0) & 511;
        const u16 *row = vram + (ty >> 4) * 32;
        // A tile at a time: its code and colour once, then its pixels on the line
        // (flipped: from the tile's right end down).
        for (int x = 0; x < kWidth;) {
            const int tx = ((flip ? 255 - x : x) + sx) & 511;
            const int n = std::min(flip ? (tx & 15) + 1 : 16 - (tx & 15), kWidth - x);
            const u16 tile = row[tx >> 4];
            const u32 code = (tile & 0xfffu) % count;
            const u8 *src = &gfx[code * 256 + (ty & 15) * 16 + (tx & 15)];
            const u16 base = static_cast<u16>(color_base + (tile >> 12) * 16);
            for (int k = 0; k < n; ++k) {
                const u8 pen = flip ? src[-k] : src[k];
                if (opaque || pen != kTransparent) line[x + k] = static_cast<u16>(base + pen);
            }
            x += n;
        }
    };

    const int bg_x = scroll_x(s.scroll, 0x05, 0x06), bg_y = scroll_x(s.scroll, 0x0d, 0x0e);
    const int fg_x = scroll_x(s.scroll, 0x15, 0x16), fg_y = scroll_x(s.scroll, 0x1d, 0x1e);
    // The layer in front, and the one behind it (drawn opaque, or black
    // where the editor hides it).
    const bool bg_back = s.scroll[0x28] & 0x100;
    const bool back_hidden = (s.hidden & (bg_back ? 1u : 2u)) != 0;
    if (back_hidden) std::fill(line, line + kWidth, kBlack);
    if (bg_back) {
        if (!back_hidden) draw_layer(s.bg_vram, bg_, bg_count_, kBgColorBase, bg_x, bg_y, true);
        if (!(s.hidden & 2)) draw_layer(s.fg_vram, fg_, fg_count_, kFgColorBase, fg_x, fg_y, false);
    } else {
        if (!back_hidden) draw_layer(s.fg_vram, fg_, fg_count_, kFgColorBase, fg_x, fg_y, true);
        if (!(s.hidden & 1)) draw_layer(s.bg_vram, bg_, bg_count_, kBgColorBase, bg_x, bg_y, false);
    }

    // Sprites: the list is drawn from its end, so the first entry is on top.
    for (int offs = 0x400 - 4; offs >= 0 && !(s.hidden & 4); offs -= 4) {
        const u16 *w = s.sprites + offs;
        if (w[2] == 0xf000 || w[0] == 0xffff) continue;
        int x = (w[2] + (w[0] & 0xf0)) & 0x1ff;
        if (x > 256) x -= 512;
        int top = (w[3] + ((w[0] & 0xf) << 4)) & 0x1ff;
        if (top > 256) top -= 512;
        bool flipx = w[0] & 0x100;
        bool flipy = false;
        if (flip) {
            x = 240 - x;
            top = 240 - top;
            flipx = !flipx;
            flipy = true;
        }
        const int row = y - top;
        if (row < 0 || row >= 16) continue;
        const u32 code = ((w[1] & 0xfffu) + ((w[2] & 0x8000u) >> 3)) % sprite_count_;
        const u32 color = w[1] >> 12;
        const u8 *src = &sprites_[code * 256 + (flipy ? 15 - row : row) * 16];
        for (int px = 0; px < 16; ++px) {
            const int dx = x + px;
            if (dx < 0 || dx >= kWidth) continue;
            const u8 pen = src[flipx ? 15 - px : px];
            if (pen != kTransparent) line[dx] = static_cast<u16>(kSpriteColorBase + color * 16 + pen);
        }
    }

    // Text: not scrolled.
    const u16 *row = s.text_vram + (sy >> 3) * 32;
    for (int col = 0; col < kWidth / 8 && !(s.hidden & 8); ++col) {
        const u16 tile = row[flip ? 31 - col : col];
        const u32 code = (tile & 0xfffu) % char_count_;
        const u8 *src = &chars_[code * 64 + (sy & 7) * 8];
        const u16 base = static_cast<u16>(kTextColorBase + (tile >> 12) * 16);
        for (int k = 0; k < 8; ++k) {
            const u8 pen = src[flip ? 7 - k : k];
            if (pen != kTransparent) line[col * 8 + k] = static_cast<u16>(base + pen);
        }
    }
}

std::vector<GfxBank> Video::banks() const {
    return {
        {"Sprites", "sprites", kTileLayout, 0, sprite_count_, kSpriteColorBase, 16, kTransparent},
        {"Text", "chars", char_layout_, 0, char_count_, kTextColorBase, 16, kTransparent},
        {"Background tiles", "bgtiles", kTileLayout, 0, bg_count_, kBgColorBase, 16, kTransparent},
        {"Foreground tiles", "fgtiles", kTileLayout, 0, fg_count_, kFgColorBase, 16, kTransparent},
    };
}

bool Video::decode_tile(int bank, u32 code, std::span<const u8> region) {
    const std::vector<GfxBank> all = banks();
    std::vector<u8> *const pens[] = {&sprites_, &chars_, &bg_, &fg_};
    if (bank < 0 || static_cast<size_t>(bank) >= all.size() || code >= all[static_cast<size_t>(bank)].count) return false;
    const GfxBank &b = all[static_cast<size_t>(bank)];
    const size_t area = static_cast<size_t>(b.layout.width) * b.layout.height, at = (b.first + code) * area;
    std::vector<u8> &into = *pens[bank];
    if (at + area > into.size()) return false;
    gfx::decode_tile(region, b.layout, b.first + code, into.data() + at);
    return true;
}

}  // namespace tad::toki
