// SPDX-License-Identifier: GPL-3.0-or-later
// Writes a small demo "ROM set" for the Blood Bros. board: a 68000 program
// that copies a palette, the three tilemaps and a sprite list into place,
// and graphics drawn here, in code, for this project. It holds no game data.
// The editor's screenshots in docs/images are taken on it
// (scripts/editor-screenshots.sh). It goes in DIR/bloodbro, where the
// programs find it by the set's name: `--roms DIR`.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "boards/bloodbro/bloodbro.h"
#include "boards/inspect.h"
#include "synthetic.h"
#include "video/gfx.h"

using namespace tad;

namespace {

constexpr u8 kClear = 15;  // the transparent pen of the foreground, text and sprites
constexpr double kTau = 6.283185307179586;

u32 hash(u32 x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

u32 hash2(int x, int y, u32 salt = 0) { return hash(static_cast<u32>(x) * 73856093u ^ static_cast<u32>(y) * 19349663u ^ salt); }

// xBGR 4:4:4 from 0-15 levels.
u16 rgb(int r, int g, int b) { return static_cast<u16>(b << 8 | g << 4 | r); }

struct Image {
    int w, h;
    std::vector<u8> px;
    Image(int w_, int h_, u8 fill) : w(w_), h(h_), px(static_cast<size_t>(w_ * h_), fill) {}
    bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h; }
    u8 get(int x, int y) const { return inside(x, y) ? px[static_cast<size_t>(y * w + x)] : kClear; }
    void set(int x, int y, u8 pen) {
        if (inside(x, y)) px[static_cast<size_t>(y * w + x)] = pen;
    }
    void rect(int x0, int y0, int x1, int y1, u8 pen) {  // inclusive
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) set(x, y, pen);
    }
    // A 1-pixel outline around everything that isn't transparent, in the
    // transparent pixels next to it (4-neighbours).
    void outline(u8 pen, int x0 = 0, int y0 = 0, int x1 = -1, int y1 = -1) {
        if (x1 < 0) x1 = w - 1;
        if (y1 < 0) y1 = h - 1;
        std::vector<u8> out = px;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                if (get(x, y) != kClear) continue;
                const bool edge = (get(x - 1, y) != kClear && get(x - 1, y) != pen) ||
                                  (get(x + 1, y) != kClear && get(x + 1, y) != pen) ||
                                  (get(x, y - 1) != kClear && get(x, y - 1) != pen) ||
                                  (get(x, y + 1) != kClear && get(x, y + 1) != pen);
                if (edge) out[static_cast<size_t>(y * w + x)] = pen;
            }
        px = out;
    }
    // The 16x16 (or 8x8) tile at cell (cx, cy).
    std::vector<u8> tile(int cx, int cy, int size) const {
        std::vector<u8> t(static_cast<size_t>(size * size));
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) t[static_cast<size_t>(y * size + x)] = get(cx * size + x, cy * size + y);
        return t;
    }
};

// Cuts layers into tiles, sharing the ones that are the same.
struct Tiles {
    int size;
    std::vector<std::vector<u8>> list;
    std::map<std::string, u32> index;
    Tiles(int size_, bool blank_first) : size(size_) {
        if (blank_first) add(std::vector<u8>(static_cast<size_t>(size * size), kClear));
    }
    u32 add(const std::vector<u8> &t) {
        auto [it, fresh] = index.emplace(std::string(t.begin(), t.end()), static_cast<u32>(list.size()));
        if (fresh) list.push_back(t);
        return it->second;
    }
    // The layer's cells (code | colour << 12), row by row.
    std::vector<u16> cut(const Image &img, u16 colour) {
        std::vector<u16> cells;
        for (int cy = 0; cy < img.h / size; ++cy)
            for (int cx = 0; cx < img.w / size; ++cx)
                cells.push_back(static_cast<u16>(add(img.tile(cx, cy, size)) | colour << 12));
        return cells;
    }
};

// ---------------------------------------------------------------------------
// Background: an evening sky, stars, a moon and two rows of hills. 512x256,
// opaque, background colour 0.
// ---------------------------------------------------------------------------

Image background() {
    Image img(512, 256, 0);
    const int top = 16, bottom = 176;  // the sky's gradient, pens 0-7
    static const int bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    auto wave = [](int x, double k, double phase) { return std::sin(x * kTau * k / 512.0 + phase); };
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x) {
            const double t = std::clamp((y - top) * 8.0 / (bottom - top), 0.0, 7.999);
            int pen = static_cast<int>(t);
            if (pen < 7 && t - pen > (bayer[(y & 3) * 4 + (x & 3)] + 0.5) / 16.0) ++pen;
            img.set(x, y, static_cast<u8>(pen));
        }
    // Stars, thinning out towards the horizon.
    for (int i = 0; i < 140; ++i) {
        const int x = static_cast<int>(hash(i * 2u + 1) % 512), y = 18 + static_cast<int>(hash(i * 2u + 2) % 110);
        if (hash(i + 999u) % 128 < static_cast<u32>(y - 18)) continue;
        const bool big = hash(i + 77u) % 6 == 0;
        img.set(x, y, big ? 11 : (hash(i + 5u) & 1 ? 11 : 12));
        if (big) {
            img.set(x - 1, y, 12);
            img.set(x + 1, y, 12);
            img.set(x, y - 1, 12);
            img.set(x, y + 1, 12);
        }
    }
    // The moon, with a few craters.
    const double mx = 196, my = 50, mr = 12.5;
    for (int y = 30; y < 72; ++y)
        for (int x = 176; x < 218; ++x) {
            const double dx = x + 0.5 - mx, dy = y + 0.5 - my, d = std::sqrt(dx * dx + dy * dy);
            if (d > mr) continue;
            u8 pen = 13;
            if (dx + dy > mr * 0.9) pen = 14;
            static const std::array<double, 3> craters[] = {{191, 46, 3.2}, {200, 55, 2.4}, {199, 43, 1.6}};
            for (const auto &[cx, cy, cr] : craters)
                if ((x + 0.5 - cx) * (x + 0.5 - cx) + (y + 0.5 - cy) * (y + 0.5 - cy) < cr * cr) pen = 14;
            img.set(x, y, pen);
        }
    // Far mountains (8), near hills (9) and their dark feet (10).
    for (int x = 0; x < img.w; ++x) {
        const double far = 148 + 20 * wave(x, 3, 0.5) + 9 * wave(x, 7, 1.3) + 3 * wave(x, 19, 0.2);
        const double near = 186 + 12 * wave(x, 2, 2.1) + 6 * wave(x, 9, 0.7) + 2 * wave(x, 23, 1.9);
        for (int y = 0; y < img.h; ++y) {
            if (y >= near + 18) img.set(x, y, 10);
            else if (y >= near) img.set(x, y, 9);
            else if (y >= far) img.set(x, y, (y < far + 3 && hash2(x, y, 7) % 3 == 0) ? 15 : 8);
        }
    }
    return img;
}

const u16 kBgPalette[16] = {
    rgb(1, 1, 3),   rgb(1, 1, 5),  rgb(2, 1, 6),   rgb(4, 1, 7),   rgb(6, 2, 8),   rgb(9, 3, 8),
    rgb(12, 5, 7),  rgb(15, 8, 5), rgb(4, 2, 7),   rgb(2, 1, 4),   rgb(1, 0, 2),   rgb(15, 15, 13),
    rgb(9, 9, 12),  rgb(15, 14, 10), rgb(11, 10, 8), rgb(6, 3, 9),
};

// ---------------------------------------------------------------------------
// Foreground: grass and earth with a pit, a stone platform and bushes.
// 512x256, foreground colour 0.
// ---------------------------------------------------------------------------

Image foreground() {
    Image img(512, 256, kClear);
    const int ground = 208, pit0 = 120, pit1 = 151;
    for (int x = 0; x < img.w; ++x) {
        if (x >= pit0 && x <= pit1) continue;
        const int grass = 5 + static_cast<int>(hash(x * 3u) % 3);
        for (int y = ground; y < img.h; ++y) {
            u8 pen;
            if (y == ground) pen = 3;
            else if (y < ground + grass - 1) pen = 2;
            else if (y < ground + grass) pen = 1;
            else {
                const u32 r = hash2(x, y, 1) % 100;
                pen = r < 8 ? 4 : r < 12 ? 6 : 5;
                if (y < ground + grass + 2 && hash2(x, y, 2) % 2) pen = 4;  // shade under the grass
            }
            img.set(x, y, pen);
        }
        // Blades above the edge.
        const u32 b = hash(x * 7u + 3) % 9;
        if (b < 3) img.set(x, ground - 1, 2);
        if (b == 0) img.set(x, ground - 2, 3);
    }
    // Stones in the earth.
    for (int i = 0; i < 26; ++i) {
        const int cx = static_cast<int>(hash(i * 5u + 11) % 512), cy = ground + 14 + static_cast<int>(hash(i * 5u + 12) % 28);
        if (cx >= pit0 - 4 && cx <= pit1 + 4) continue;
        const int rx = 3 + static_cast<int>(hash(i * 5u + 13) % 3), ry = 2 + static_cast<int>(hash(i * 5u + 14) % 2);
        for (int y = -ry; y <= ry; ++y)
            for (int x = -rx; x <= rx; ++x) {
                const double e = (x * x) / double(rx * rx) + (y * y) / double(ry * ry);
                if (e > 1.0) continue;
                img.set(cx + x, cy + y, e > 0.6 ? (y > 0 ? 7 : 8) : (x < 0 && y < 0 ? 9 : 8));
            }
    }
    // The pit's walls.
    for (int y = ground; y < img.h; ++y) {
        img.set(pit0 - 1, y, y == ground ? 3 : 0);
        img.set(pit1 + 1, y, y == ground ? 3 : 0);
    }
    // A floating stone platform: two rows of bricks.
    const int px0 = 160, px1 = 223, py0 = 144, py1 = 159;
    for (int y = py0; y <= py1; ++y)
        for (int x = px0; x <= px1; ++x) {
            const int row = (y - py0) / 8, by = (y - py0) % 8;
            const int bx = (x - px0 + (row ? 8 : 0)) % 16;
            u8 pen = 8;
            if (by == 7 || bx == 15) pen = 7;
            else if (by == 0 || bx == 0) pen = 9;
            else if (hash2(x, y, 3) % 11 == 0) pen = 7;
            img.set(x, y, pen);
        }
    for (int x = px0; x <= px1; ++x)  // moss on top
        if (hash(x * 13u) % 3) img.set(x, py0 - 1, hash(x * 17u) % 2 ? 2 : 3);
    img.outline(0, px0 - 2, py0 - 3, px1 + 2, py1 + 2);
    // Bushes: clusters of circles.
    auto bush = [&](int bx, int count) {
        for (int i = 0; i < count; ++i) {
            const double cx = bx + i * 9 + (hash(bx + i) % 3), cy = ground - 6 - (i % 2) * 3, r = 7 + (i % 2);
            for (int y = static_cast<int>(cy - r); y <= cy + r; ++y)
                for (int x = static_cast<int>(cx - r); x <= cx + r; ++x) {
                    const double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
                    if (dx * dx + dy * dy > r * r || y >= ground) continue;
                    const double lit = -(dx + dy) / r;
                    img.set(x, y, lit > 0.7 ? 3 : lit < -0.5 ? 1 : 2);
                }
        }
        for (int i = 0; i < count * 2; ++i)
            img.set(bx + static_cast<int>(hash(bx * 31u + i) % (count * 9)), ground - 4 - static_cast<int>(hash(bx * 37u + i) % 9),
                    i % 3 ? 11 : 10);
        img.outline(0, bx - 10, ground - 20, bx + count * 9 + 10, ground - 1);
    };
    bush(8, 3);
    bush(248, 2);
    bush(330, 4);
    return img;
}

const u16 kFgPalette[16] = {
    rgb(1, 1, 2),  rgb(1, 6, 2),   rgb(3, 10, 3), rgb(8, 13, 4), rgb(5, 3, 1),  rgb(8, 5, 2),
    rgb(11, 7, 3), rgb(4, 4, 6),   rgb(7, 7, 9),  rgb(11, 11, 12), rgb(14, 3, 3), rgb(15, 13, 3),
    0,             0,              0,             0,
};

// ---------------------------------------------------------------------------
// Sprites
// ---------------------------------------------------------------------------

// Shades a filled circle or ellipse lit from the top left.
u8 shade(double dx, double dy, double r, u8 dark, u8 mid, u8 light) {
    const double lit = -(dx + dy) / r;
    return lit > 0.55 ? light : lit < -0.45 ? dark : mid;
}

// A little robot with a blaster, facing right: 32x32, sprite colour 0.
Image hero() {
    Image img(32, 32, kClear);
    // Helmet.
    for (int y = 2; y < 18; ++y)
        for (int x = 8; x < 24; ++x) {
            const double dx = x + 0.5 - 15.5, dy = y + 0.5 - 10;
            if (dx * dx + dy * dy <= 7.5 * 7.5) img.set(x, y, shade(dx, dy, 7.5, 1, 2, 3));
        }
    // Visor.
    for (int y = 8; y <= 11; ++y)
        for (int x = 15; x <= 23; ++x)
            if (img.get(x, y) != kClear) img.set(x, y, (y == 8 && x >= 17 && x <= 20) ? 5 : 4);
    // Antenna.
    img.rect(12, 1, 12, 3, 10);
    img.rect(11, 0, 12, 1, 6);
    // Scarf, blowing back.
    img.rect(10, 16, 21, 17, 6);
    img.rect(10, 18, 21, 18, 7);
    for (int x = 3; x <= 9; ++x) {
        const int y0 = 16 + (10 - x) / 3, y1 = 18 + (10 - x) / 2 - (x % 3 == 0);
        img.rect(x, y0, x, y1 - 1, 6);
        img.set(x, y1, 7);
    }
    // Body, belt and chest light.
    img.rect(10, 19, 21, 24, 2);
    img.rect(10, 19, 11, 23, 3);
    img.rect(20, 19, 21, 23, 1);
    img.rect(15, 20, 16, 21, 12);
    img.rect(10, 24, 21, 24, 10);
    // Arm and blaster.
    img.rect(18, 20, 22, 22, 2);
    img.rect(18, 22, 22, 22, 1);
    img.rect(23, 19, 29, 22, 10);
    img.rect(23, 19, 29, 19, 11);
    img.rect(25, 23, 26, 24, 10);
    img.rect(30, 20, 30, 21, 12);
    // Legs and boots.
    img.rect(11, 25, 14, 27, 1);
    img.rect(17, 25, 20, 27, 2);
    img.rect(10, 28, 15, 30, 8);
    img.rect(10, 28, 15, 28, 9);
    img.rect(17, 28, 22, 30, 8);
    img.rect(17, 28, 22, 28, 9);
    img.outline(0);
    return img;
}

const u16 kHeroPalette[16] = {
    rgb(1, 1, 2),  rgb(2, 4, 9),   rgb(4, 7, 13),  rgb(9, 12, 15), rgb(1, 10, 12), rgb(11, 15, 15),
    rgb(14, 3, 3), rgb(8, 1, 2),   rgb(6, 3, 2),   rgb(9, 6, 3),   rgb(7, 7, 8),   rgb(12, 12, 13),
    rgb(15, 14, 6), 0,             0,              0,
};

// A slime looking left: 16x16, sprite colour 1.
Image slime() {
    Image img(16, 16, kClear);
    for (int y = 3; y <= 14; ++y)
        for (int x = 0; x < 16; ++x) {
            const double dx = (x + 0.5 - 8) / 7.0, dy = (y + 0.5 - 11) / 8.0;
            if (dx * dx + dy * dy <= 1.0) img.set(x, y, y == 14 ? 1 : shade(dx * 7, dy * 7, 7, 1, 2, 3));
        }
    img.rect(4, 6, 5, 7, 4);
    img.rect(6, 9, 7, 10, 5);
    img.rect(10, 9, 11, 10, 5);
    img.set(6, 10, 6);
    img.set(10, 10, 6);
    img.rect(8, 12, 9, 12, 7);
    img.outline(0);
    return img;
}

const u16 kSlimePalette[16] = {
    rgb(0, 2, 1), rgb(1, 7, 3), rgb(3, 11, 4), rgb(8, 15, 6), rgb(14, 15, 13), rgb(15, 15, 15), rgb(1, 1, 2),
    rgb(4, 1, 2), 0,             0,             0,             0,              0,               0,
    0,            0,
};

// A gem: 16x16, sprite colour 2.
Image gem() {
    Image img(16, 16, kClear);
    for (int y = 1; y <= 14; ++y)
        for (int x = 1; x <= 14; ++x) {
            const double dx = x + 0.5 - 8, dy = y + 0.5 - 6.5;
            const bool in = y <= 5 ? std::abs(dx) <= 3.5 + (y - 1) * 0.75 : std::abs(dx) <= 6.5 - (y - 5) * 0.75;
            if (!in) continue;
            u8 pen = y <= 5 ? (dx < 0 ? 3 : 2) : (dx < -1 ? 2 : dx < 2 ? 1 : 5);
            if (y == 5) pen = 3;
            img.set(x, y, pen);
            (void)dy;
        }
    img.set(5, 3, 4);
    img.set(6, 2, 4);
    img.set(6, 3, 4);
    img.outline(0);
    return img;
}

const u16 kGemPalette[16] = {
    rgb(1, 1, 3), rgb(7, 1, 8), rgb(11, 3, 12), rgb(15, 8, 15), rgb(15, 15, 15), rgb(4, 0, 6), 0, 0,
    0,            0,            0,              0,              0,               0,            0, 0,
};

// ---------------------------------------------------------------------------
// Text: a 5x7 font for the letters the demo uses, with a drop shadow.
// ---------------------------------------------------------------------------

struct Glyph {
    char c;
    const char *rows[7];
};

const Glyph kFont[] = {
    {'A', {" ### ", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"}},
    {'D', {"#### ", "#   #", "#   #", "#   #", "#   #", "#   #", "#### "}},
    {'E', {"#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#####"}},
    {'G', {" ####", "#    ", "#    ", "#  ##", "#   #", "#   #", " ####"}},
    {'H', {"#   #", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"}},
    {'I', {"#####", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "#####"}},
    {'M', {"#   #", "## ##", "# # #", "# # #", "#   #", "#   #", "#   #"}},
    {'O', {" ### ", "#   #", "#   #", "#   #", "#   #", "#   #", " ### "}},
    {'P', {"#### ", "#   #", "#   #", "#### ", "#    ", "#    ", "#    "}},
    {'S', {" ####", "#    ", "#    ", " ### ", "    #", "    #", "#### "}},
    {'T', {"#####", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  "}},
    {'U', {"#   #", "#   #", "#   #", "#   #", "#   #", "#   #", " ### "}},
    {'0', {" ### ", "#   #", "#  ##", "# # #", "##  #", "#   #", " ### "}},
    {'1', {"  #  ", " ##  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### "}},
    {'2', {" ### ", "#   #", "    #", "   # ", "  #  ", " #   ", "#####"}},
    {'4', {"   # ", "  ## ", " # # ", "#  # ", "#####", "   # ", "   # "}},
    {'5', {"#####", "#    ", "#### ", "    #", "    #", "#   #", " ### "}},
};

std::vector<u8> glyph_tile(const Glyph &g) {
    Image img(8, 8, kClear);
    for (int pass = 0; pass < 2; ++pass)
        for (int y = 0; y < 7; ++y)
            for (int x = 0; x < 5; ++x)
                if (g.rows[y][x] == '#') img.set(x + 1 + (pass ? 0 : 1), y + (pass ? 0 : 1), pass ? 1 : 2);
    return img.px;
}

const u16 kTextPalettes[3][2] = {
    {rgb(15, 15, 15), rgb(2, 2, 4)},   // white
    {rgb(15, 13, 3), rgb(5, 3, 0)},    // yellow
    {rgb(5, 14, 15), rgb(1, 3, 6)},    // cyan
};

// ---------------------------------------------------------------------------
// The set
// ---------------------------------------------------------------------------

struct Program {
    std::vector<u8> rom = std::vector<u8>(0x80000, 0xff);
    u32 table = 0x1000;
    // A block of words for the copy loop: destination, count - 1, the words.
    void block(u32 dest, const std::vector<u16> &words) {
        synthetic::put16(rom, table, {static_cast<u16>(dest >> 16), static_cast<u16>(dest),
                                      static_cast<u16>(words.size() - 1)});
        table += 6;
        for (u16 w : words) {
            synthetic::put16(rom, table, {w});
            table += 2;
        }
    }
};

bool make_set(const std::string &dir) {
    romset::LoadedSet set;
    set.def = &bloodbro::kSetBloodbro;
    Program prog;
    synthetic::put16(prog.rom, 0x000, {0x0008, 0xa000, 0x0000, 0x0400});  // SSP 0x8a000, PC 0x400
    synthetic::put16(prog.rom, 0x070, {0x0000, 0x0600});                    // level 4 autovector
    synthetic::put16(prog.rom, 0x400, {
        0x46fc, 0x2000,          // move.w #$2000,sr
        0x41f9, 0x0000, 0x1000,  // lea $1000,a0
        0x2018,                  // next: move.l (a0)+,d0     destination, 0 at the end
        0x670c,                  //       beq.s done
        0x2240,                  //       movea.l d0,a1
        0x3218,                  //       move.w (a0)+,d1     count - 1
        0x32d8,                  // copy: move.w (a0)+,(a1)+
        0x51c9, 0xfffc,          //       dbra d1,copy
        0x60f0,                  //       bra.s next
        0x60fe,                  // done: bra.s *
    });
    synthetic::put16(prog.rom, 0x600, {0x5279, 0x0008, 0x0000, 0x4e73});  // addq.w #1,($80000).l; rte

    // Graphics regions, blank (pen 15) to start with.
    set.regions["maincpu"] = {};
    std::vector<u8> sound(0x10000, 0xff);
    synthetic::put8(sound, 0, {0xf3, 0x18, 0xfe});  // di; jr $
    set.regions["audiocpu"] = sound;
    set.regions["txtiles"] = std::vector<u8>(0x20000, 0xff);
    set.regions["bgtiles"] = std::vector<u8>(0x100000, 0xff);
    set.regions["sprites"] = std::vector<u8>(0x100000, 0xff);
    set.regions["oki"] = std::vector<u8>(0x40000, 0x00);
    set.regions["proms"] = std::vector<u8>(0x100, 0x00);
    set.regions["maincpu"] = prog.rom;

    // The board's own layouts, to write the tiles with.
    std::vector<GfxBank> banks;
    {
        romset::LoadedSet copy = set;
        std::string error;
        auto game = bloodbro::create(copy, error);
        if (!game || !game->inspect()) {
            std::fprintf(stderr, "demo set: %s\n", error.c_str());
            return false;
        }
        banks = game->inspect()->gfx_banks();
    }
    auto bank = [&](const char *name) -> const GfxBank & {
        for (const GfxBank &b : banks)
            if (b.name == name) return b;
        std::fprintf(stderr, "demo set: no bank %s\n", name);
        std::exit(1);
    };
    auto write = [&](const GfxBank &b, const std::vector<std::vector<u8>> &tiles) {
        std::vector<u8> &region = set.regions[b.region];
        for (size_t i = 0; i < tiles.size(); ++i)
            gfx::encode_tile(region, b.layout, b.first + static_cast<u32>(i), tiles[i].data());
    };

    Tiles bg_tiles(16, false), fg_tiles(16, true), chars(8, true);
    const std::vector<u16> bg_cells = bg_tiles.cut(background(), 0);
    const std::vector<u16> fg_cells = fg_tiles.cut(foreground(), 0);

    // Text: the characters in order of use, char 0 blank.
    std::vector<u16> text(32 * 32, 0);
    std::map<char, u32> codes;
    auto print = [&](int x, int y, const char *s, u16 colour) {
        for (; *s; ++s, ++x) {
            if (*s == ' ') continue;
            if (!codes.count(*s)) {
                const Glyph *g = nullptr;
                for (const Glyph &f : kFont)
                    if (f.c == *s) g = &f;
                if (!g) {
                    std::fprintf(stderr, "demo set: no glyph for %c\n", *s);
                    std::exit(1);
                }
                codes[*s] = chars.add(glyph_tile(*g));
            }
            text[static_cast<size_t>(y * 32 + x)] = static_cast<u16>(codes[*s] | colour << 12);
        }
    };
    print(2, 3, "1UP", 1);
    print(2, 4, "004200", 0);
    print(12, 3, "STAGE 1", 0);
    print(24, 3, "HI", 2);
    print(24, 4, "050000", 0);
    print(10, 28, "TADEDIT DEMO", 1);

    // Sprite tiles: 0 blank, the robot's 2x2 (going down columns, as the
    // SEI0210 reads them), the slime, the gem.
    std::vector<std::vector<u8>> sprite_tiles = {std::vector<u8>(256, kClear)};
    const Image robot = hero();
    for (int cx = 0; cx < 2; ++cx)
        for (int cy = 0; cy < 2; ++cy) sprite_tiles.push_back(robot.tile(cx, cy, 16));
    sprite_tiles.push_back(slime().px);
    sprite_tiles.push_back(gem().px);

    write(bank("Background tiles"), bg_tiles.list);
    write(bank("Foreground tiles"), fg_tiles.list);
    write(bank("Text"), chars.list);
    write(bank("Sprites"), sprite_tiles);
    std::printf("tiles: %zu background, %zu foreground, %zu characters, %zu sprite\n", bg_tiles.list.size(),
                fg_tiles.list.size(), chars.list.size(), sprite_tiles.size());

    // Sprites: word 0 DYXP--WW WHHHCCCC, then code, x, y; the rest disabled.
    std::vector<u16> sprites;
    auto sprite = [&](u16 attr, u16 code, int x, int y) {
        sprites.insert(sprites.end(), {attr, code, static_cast<u16>(x & 0x1ff), static_cast<u16>(y & 0x1ff)});
    };
    sprite(0x0090, 1, 40, 176);   // the robot, 2x2, colour 0
    sprite(0x0001, 5, 184, 128);  // slimes, colour 1
    sprite(0x0001, 5, 232, 192);
    sprite(0x0002, 6, 168, 110);  // gems, colour 2
    sprite(0x0002, 6, 192, 104);
    sprite(0x0002, 6, 128, 150);
    sprite(0x0002, 6, 88, 168);
    while (sprites.size() < 512 * 4) sprites.insert(sprites.end(), {0x8000, 0, 0, 0});

    // Palette: sprites 0-255, background 1024, foreground 1280, text 1792.
    std::vector<u16> palette(2048, 0);
    std::copy_n(kHeroPalette, 16, palette.begin() + 0);
    std::copy_n(kSlimePalette, 16, palette.begin() + 16);
    std::copy_n(kGemPalette, 16, palette.begin() + 32);
    std::copy_n(kBgPalette, 16, palette.begin() + 1024);
    std::copy_n(kFgPalette, 16, palette.begin() + 1280);
    for (int c = 0; c < 3; ++c) {
        palette[static_cast<size_t>(1792 + c * 16 + 1)] = kTextPalettes[c][0];
        palette[static_cast<size_t>(1792 + c * 16 + 2)] = kTextPalettes[c][1];
    }

    prog.block(0x8e800, palette);
    prog.block(0x8c000, bg_cells);
    prog.block(0x8d000, fg_cells);
    prog.block(0x8d800, text);
    prog.block(0x8b000, sprites);
    synthetic::put16(prog.rom, prog.table, {0, 0});
    set.regions["maincpu"] = prog.rom;
    return synthetic::write_set(set, std::filesystem::path(dir) / set.def->name);
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 3 || std::strcmp(argv[1], "--write-set") != 0) {
        std::fprintf(stderr, "usage: %s --write-set DIR\n", argv[0]);
        return 2;
    }
    const bool ok = make_set(argv[2]);
    std::printf("%s %s\n", ok ? "wrote" : "couldn't write", argv[2]);
    return ok ? 0 : 1;
}
