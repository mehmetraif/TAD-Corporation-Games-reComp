// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/picture.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <utility>

namespace tad::editor {

namespace {

long distance(u32 a, u32 b) {
    const long dr = static_cast<long>((a >> 16) & 0xff) - static_cast<long>((b >> 16) & 0xff);
    const long dg = static_cast<long>((a >> 8) & 0xff) - static_cast<long>((b >> 8) & 0xff);
    const long db = static_cast<long>(a & 0xff) - static_cast<long>(b & 0xff);
    return dr * dr + dg * dg + db * db;
}

// The pens of one of a bank's colours: their colours in a picture, and the
// pen a pixel of a picture goes back to.
class Pens {
public:
    Pens(const GfxBank &bank, u32 colour, const PenColour &pen)
        : transparent_(bank.transparent), rgb_(static_cast<size_t>(1) << bank.layout.planes) {
        for (size_t p = 0; p < rgb_.size(); ++p) rgb_[p] = pen(bank, colour, static_cast<int>(p)) & 0xffffff;
    }

    u32 argb(u8 pen) const {
        if (pen == transparent_ || pen >= rgb_.size()) return 0;
        return 0xff000000u | rgb_[pen];
    }

    // The pen for pixel `px` where the tile has pen `now`.
    u8 pick(u32 px, u8 now) const {
        if ((px >> 24) < 128 && transparent_ >= 0) return static_cast<u8>(transparent_);
        const u32 c = px & 0xffffff;
        if (now != transparent_ && now < rgb_.size() && rgb_[now] == c) return now;
        int best = -1;
        long best_d = 0;
        for (size_t p = 0; p < rgb_.size(); ++p) {
            if (static_cast<int>(p) == transparent_) continue;
            const long d = distance(rgb_[p], c);
            if (best < 0 || d < best_d) best = static_cast<int>(p), best_d = d;
        }
        return best < 0 ? now : static_cast<u8>(best);
    }

private:
    int transparent_;
    std::vector<u32> rgb_;
};

// Tiles as a picture puts pens into them, written as one undo step. A tile
// pixel set twice keeps a pen that changes it over one that doesn't, and
// the first of two that change it.
class TileWriter {
public:
    explicit TileWriter(Document &doc) : doc_(doc) {}

    u8 now(int bank, u32 code, int offset) { return work(bank, code).before[static_cast<size_t>(offset)]; }

    void set(int bank, u32 code, int offset, u8 pen, PutResult &result) {
        Work &w = work(bank, code);
        const size_t i = static_cast<size_t>(offset);
        const bool change = pen != w.before[i];
        if (!w.state[i]) {
            w.after[i] = pen;
            w.state[i] = change ? 2 : 1;
        } else if (w.after[i] != pen && change) {
            if (w.state[i] == 1) {
                w.after[i] = pen;
                w.state[i] = 2;
            } else {
                ++result.clashes;
            }
        }
    }

    void write(PutResult &result) {
        doc_.begin_edit();
        for (auto &[key, w] : tiles_) {
            int changed = 0;
            for (size_t i = 0; i < w.before.size(); ++i) changed += w.before[i] != w.after[i];
            if (!changed) continue;
            doc_.write_tile(key.first, key.second, w.after.data());
            result.pixels += changed;
            ++result.tiles;
        }
        doc_.end_edit();
    }

private:
    struct Work {
        std::vector<u8> before, after, state;  // state: 0 not set, 1 set as it was, 2 changed
    };

    Work &work(int bank, u32 code) {
        auto [it, fresh] = tiles_.try_emplace({bank, code});
        if (fresh) {
            const size_t n = static_cast<size_t>(doc_.tile_w(bank)) * doc_.tile_h(bank);
            it->second.before.resize(n);
            doc_.read_tile(bank, code, it->second.before.data());
            it->second.after = it->second.before;
            it->second.state.assign(n, 0);
        }
        return it->second;
    }

    Document &doc_;
    std::map<std::pair<int, u32>, Work> tiles_;
};

bool same_size(const Picture &p, int w, int h, std::string &error) {
    if (p.w == w && p.h == h && p.px.size() == static_cast<size_t>(w) * h) return true;
    error = "the picture is " + std::to_string(p.w) + "x" + std::to_string(p.h) + "; it has to be " +
            std::to_string(w) + "x" + std::to_string(h);
    return false;
}

bool bank_ok(const Document &doc, int bank) { return bank >= 0 && bank < static_cast<int>(doc.banks().size()); }

// Sprites put together: for each pixel of their box, the sprite that shows
// it (its pen not transparent there) and the first over it.
struct Spot {
    int sprite = -1;
    u32 code = 0;
    int offset = 0;  // in the tile
};
struct Composite {
    int x = 0, y = 0, w = 0, h = 0;
    std::vector<Spot> shown, over;
    std::vector<u8> pen;  // shown's
};

constexpr int kMaxSide = 2048;

bool compose(const Document &doc, const std::vector<SpriteInfo> &sprites, Composite &out, std::string &error) {
    bool any = false;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for (const SpriteInfo &s : sprites) {
        if (!bank_ok(doc, s.bank) || s.tiles.size() != static_cast<size_t>(s.w * s.h)) continue;
        const int w = s.w * doc.tile_w(s.bank), h = s.h * doc.tile_h(s.bank);
        x0 = any ? std::min(x0, s.x) : s.x;
        y0 = any ? std::min(y0, s.y) : s.y;
        x1 = any ? std::max(x1, s.x + w) : s.x + w;
        y1 = any ? std::max(y1, s.y + h) : s.y + h;
        any = true;
    }
    if (!any) {
        error = "no sprites";
        return false;
    }
    if (x1 - x0 > kMaxSide || y1 - y0 > kMaxSide) {
        error = "the sprites spread over " + std::to_string(x1 - x0) + "x" + std::to_string(y1 - y0) + " pixels";
        return false;
    }
    out = {x0, y0, x1 - x0, y1 - y0, {}, {}, {}};
    const size_t n = static_cast<size_t>(out.w) * out.h;
    out.shown.assign(n, {});
    out.over.assign(n, {});
    out.pen.assign(n, 0);
    std::vector<u8> pens;
    for (size_t k = 0; k < sprites.size(); ++k) {
        const SpriteInfo &s = sprites[k];
        if (!bank_ok(doc, s.bank) || s.tiles.size() != static_cast<size_t>(s.w * s.h)) continue;
        const int tw = doc.tile_w(s.bank), th = doc.tile_h(s.bank);
        const int transparent = doc.banks()[static_cast<size_t>(s.bank)].transparent;
        pens.resize(static_cast<size_t>(tw) * th);
        for (int r = 0; r < s.h; ++r)
            for (int c = 0; c < s.w; ++c) {
                const u32 code = s.tiles[static_cast<size_t>(r * s.w + c)];
                doc.read_tile(s.bank, code, pens.data());
                const int pc = s.flip_x ? s.w - 1 - c : c, pr = s.flip_y ? s.h - 1 - r : r;
                for (int ty = 0; ty < th; ++ty)
                    for (int tx = 0; tx < tw; ++tx) {
                        const int x = s.x - x0 + pc * tw + (s.flip_x ? tw - 1 - tx : tx);
                        const int y = s.y - y0 + pr * th + (s.flip_y ? th - 1 - ty : ty);
                        const size_t i = static_cast<size_t>(y) * out.w + x;
                        const Spot spot{static_cast<int>(k), code, ty * tw + tx};
                        if (out.over[i].sprite < 0) out.over[i] = spot;
                        const u8 pen = pens[static_cast<size_t>(spot.offset)];
                        if (out.shown[i].sprite < 0 && pen != transparent) {
                            out.shown[i] = spot;
                            out.pen[i] = pen;
                        }
                    }
            }
    }
    return true;
}

// Pens for each sprite's bank and colour.
class SpritePens {
public:
    SpritePens(const Document &doc, const std::vector<SpriteInfo> &sprites, const PenColour &pen) {
        for (const SpriteInfo &s : sprites) {
            if (!bank_ok(doc, s.bank)) {
                pens_.push_back(nullptr);
                continue;
            }
            auto [it, fresh] = cache_.try_emplace({s.bank, s.colour});
            if (fresh) it->second = std::make_unique<Pens>(doc.banks()[static_cast<size_t>(s.bank)], s.colour, pen);
            pens_.push_back(it->second.get());
        }
    }
    const Pens &operator[](int sprite) const { return *pens_[static_cast<size_t>(sprite)]; }

private:
    std::map<std::pair<int, u32>, std::unique_ptr<Pens>> cache_;
    std::vector<const Pens *> pens_;
};

}  // namespace

// ---------------------------------------------------------------------------
// Blocks and sheets
// ---------------------------------------------------------------------------

Picture block_picture(const Document &doc, const Block &block, const PenColour &pen) {
    Picture p;
    if (!bank_ok(doc, block.bank)) return p;
    const Pens pens(doc.banks()[static_cast<size_t>(block.bank)], block.colour, pen);
    const std::vector<u8> pixels = doc.read_block(block);
    p.w = block.w * doc.tile_w(block.bank);
    p.h = block.h * doc.tile_h(block.bank);
    p.px.resize(pixels.size());
    for (size_t i = 0; i < pixels.size(); ++i) p.px[i] = pens.argb(pixels[i]);
    return p;
}

bool put_block_picture(Document &doc, const Block &block, const Picture &picture, const PenColour &pen,
                       PutResult &result, std::string &error) {
    result = {};
    if (!bank_ok(doc, block.bank) || block.tiles.size() != static_cast<size_t>(block.w * block.h)) {
        error = "no block open";
        return false;
    }
    const int tw = doc.tile_w(block.bank), th = doc.tile_h(block.bank);
    if (!same_size(picture, block.w * tw, block.h * th, error)) return false;
    const Pens pens(doc.banks()[static_cast<size_t>(block.bank)], block.colour, pen);
    TileWriter tiles(doc);
    for (int y = 0; y < picture.h; ++y)
        for (int x = 0; x < picture.w; ++x) {
            const u32 code = block.tiles[static_cast<size_t>((y / th) * block.w + x / tw)];
            const int offset = (y % th) * tw + x % tw;
            tiles.set(block.bank, code, offset,
                      pens.pick(picture.px[static_cast<size_t>(y) * picture.w + x], tiles.now(block.bank, code, offset)),
                      result);
        }
    tiles.write(result);
    return true;
}

namespace {

// Where a sheet's tiles are: cells of cells.w x cells.h tiles, per_row to a
// row. The tile (counted from the first) at a pixel, and its offset.
struct SheetLayout {
    int tw, th, per_row;
    SheetCells cells;
    u32 count;
    int cell_w() const { return cells.w * tw; }
    int cell_h() const { return cells.h * th; }
    u32 cell_tiles() const { return static_cast<u32>(cells.w * cells.h); }
    int width() const { return per_row * cell_w(); }
    int height() const {
        const u32 n = (count + cell_tiles() - 1) / cell_tiles();
        return static_cast<int>((n + static_cast<u32>(per_row) - 1) / static_cast<u32>(per_row)) * cell_h();
    }
    // False: no tile there.
    bool at(int x, int y, u32 &tile, int &offset) const {
        const u32 cell = static_cast<u32>((y / cell_h()) * per_row + x / cell_w());
        const int bx = (x % cell_w()) / tw, by = (y % cell_h()) / th;
        const size_t place = static_cast<size_t>(by * cells.w + bx);
        tile = cell * cell_tiles() +
               static_cast<u32>(place < cells.order.size() ? cells.order[place]
                                : cells.columns           ? bx * cells.h + by
                                                          : by * cells.w + bx);
        offset = (y % th) * tw + x % tw;
        return tile < count;
    }
};

bool layout_ok(const Document &doc, int bank, u32 count, int per_row, const SheetCells &cells) {
    return bank_ok(doc, bank) && per_row > 0 && count && cells.w > 0 && cells.h > 0;
}

}  // namespace

Picture sheet_picture(const Document &doc, int bank, u32 first, u32 count, int per_row, u32 colour,
                      const PenColour &pen, const SheetCells &cells) {
    Picture p;
    if (!layout_ok(doc, bank, count, per_row, cells)) return p;
    const SheetLayout l{doc.tile_w(bank), doc.tile_h(bank), per_row, cells, count};
    p.w = l.width();
    p.h = l.height();
    p.px.assign(static_cast<size_t>(p.w) * p.h, 0);
    const Pens pens(doc.banks()[static_cast<size_t>(bank)], colour, pen);
    std::vector<u8> tile(static_cast<size_t>(l.tw) * l.th);
    u32 read = UINT32_MAX;
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x) {
            u32 i = 0;
            int offset = 0;
            if (!l.at(x, y, i, offset)) continue;
            if (i != read) doc.read_tile(bank, first + (read = i), tile.data());
            p.px[static_cast<size_t>(y) * p.w + x] = pens.argb(tile[static_cast<size_t>(offset)]);
        }
    return p;
}

bool put_sheet_picture(Document &doc, int bank, u32 first, u32 count, int per_row, u32 colour,
                       const Picture &picture, const PenColour &pen, PutResult &result, std::string &error,
                       const SheetCells &cells) {
    result = {};
    if (!layout_ok(doc, bank, count, per_row, cells)) {
        error = "no tiles";
        return false;
    }
    const SheetLayout l{doc.tile_w(bank), doc.tile_h(bank), per_row, cells, count};
    if (!same_size(picture, l.width(), l.height(), error)) return false;
    const Pens pens(doc.banks()[static_cast<size_t>(bank)], colour, pen);
    TileWriter tiles(doc);
    for (int y = 0; y < picture.h; ++y)
        for (int x = 0; x < picture.w; ++x) {
            const u32 px = picture.px[static_cast<size_t>(y) * picture.w + x];
            u32 i = 0;
            int offset = 0;
            if (!l.at(x, y, i, offset)) {
                result.outside += (px >> 24) >= 128;
                continue;
            }
            tiles.set(bank, first + i, offset, pens.pick(px, tiles.now(bank, first + i, offset)), result);
        }
    tiles.write(result);
    return true;
}

// ---------------------------------------------------------------------------
// Sprites
// ---------------------------------------------------------------------------

PlayBox play_box(const Document &doc, const std::vector<LookFrame> &play) {
    // Where the pixels that show are: a cell or sprite all of the
    // transparent pen takes no room.
    const PenColour opaque = [](const GfxBank &, u32, int) { return 0xff000000u; };
    int x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
    for (const LookFrame &f : play) {
        const SpritesPicture p = sprites_picture(doc, f.sprites, opaque);
        for (int j = 0; j < p.picture.h; ++j)
            for (int i = 0; i < p.picture.w; ++i)
                if (p.picture.px[static_cast<size_t>(j) * static_cast<size_t>(p.picture.w) + static_cast<size_t>(i)] >> 24) {
                    x0 = std::min(x0, p.x + i), y0 = std::min(y0, p.y + j);
                    x1 = std::max(x1, p.x + i + 1), y1 = std::max(y1, p.y + j + 1);
                }
    }
    if (x1 <= x0 || y1 <= y0) return {};
    return {x0, y0, x1 - x0, y1 - y0};
}

Picture play_picture(const Document &doc, const std::vector<SpriteInfo> &sprites, const PlayBox &box,
                     const PenColour &pen) {
    Picture out;
    if (box.w <= 0 || box.h <= 0) return out;
    out.w = box.w;
    out.h = box.h;
    out.px.assign(static_cast<size_t>(box.w) * static_cast<size_t>(box.h), 0);
    const SpritesPicture p = sprites_picture(doc, sprites, pen);
    for (int j = 0; j < p.picture.h; ++j) {
        const int y = p.y - box.y + j;
        if (y < 0 || y >= box.h) continue;
        for (int i = 0; i < p.picture.w; ++i) {
            const int x = p.x - box.x + i;
            const u32 c = p.picture.px[static_cast<size_t>(j) * static_cast<size_t>(p.picture.w) + static_cast<size_t>(i)];
            if (x >= 0 && x < box.w && (c >> 24)) out.px[static_cast<size_t>(y) * static_cast<size_t>(box.w) + static_cast<size_t>(x)] = c;
        }
    }
    return out;
}

std::vector<PlayFrame> play_frames(const Document &doc, const std::vector<LookFrame> &play, const PenColour &pen,
                                   double rate) {
    std::vector<PlayFrame> out;
    const PlayBox box = play_box(doc, play);
    if (box.w <= 0 || rate <= 0) return out;
    long total = 0;
    for (const LookFrame &f : play) total += std::max(f.frames, 1);
    // Every 50th of a second, the picture the game shows then.
    const long ticks = std::max(1L, static_cast<long>(static_cast<double>(total) / rate * 50.0));
    size_t at = 0, shown = SIZE_MAX;
    long start = 0;
    for (long k = 0; k < ticks; ++k) {
        const long frame = static_cast<long>(static_cast<double>(k) * rate / 50.0);
        while (at + 1 < play.size() && start + std::max(play[at].frames, 1) <= frame) start += std::max(play[at++].frames, 1);
        if (at == shown && !out.empty()) {
            out.back().delay += 2;
            continue;
        }
        shown = at;
        out.push_back({play_picture(doc, play[at].sprites, box, pen), 2});
    }
    return out;
}

SpritesPicture sprites_picture(const Document &doc, const std::vector<SpriteInfo> &sprites, const PenColour &pen) {
    SpritesPicture out;
    Composite c;
    std::string error;
    if (!compose(doc, sprites, c, error)) return out;
    const SpritePens pens(doc, sprites, pen);
    out.x = c.x;
    out.y = c.y;
    out.picture.w = c.w;
    out.picture.h = c.h;
    out.picture.px.assign(c.shown.size(), 0);
    for (size_t i = 0; i < c.shown.size(); ++i)
        if (c.shown[i].sprite >= 0) out.picture.px[i] = pens[c.shown[i].sprite].argb(c.pen[i]);
    return out;
}

bool put_sprites_picture(Document &doc, const std::vector<SpriteInfo> &sprites, const Picture &picture,
                         const PenColour &pen, PutResult &result, std::string &error) {
    result = {};
    Composite c;
    if (!compose(doc, sprites, c, error)) return false;
    if (!same_size(picture, c.w, c.h, error)) return false;
    const SpritePens pens(doc, sprites, pen);
    TileWriter tiles(doc);
    for (size_t i = 0; i < c.shown.size(); ++i) {
        const Spot &at = c.shown[i].sprite >= 0 ? c.shown[i] : c.over[i];
        if (at.sprite < 0) {
            result.outside += (picture.px[i] >> 24) >= 128;
            continue;
        }
        const int bank = sprites[static_cast<size_t>(at.sprite)].bank;
        tiles.set(bank, at.code, at.offset, pens[at.sprite].pick(picture.px[i], tiles.now(bank, at.code, at.offset)),
                  result);
    }
    tiles.write(result);
    return true;
}

// ---------------------------------------------------------------------------
// The palette
// ---------------------------------------------------------------------------

Picture palette_picture(const std::vector<u32> &palette, int cell) {
    Picture p;
    cell = std::max(cell, 1);
    const int rows = static_cast<int>((palette.size() + 15) / 16);
    p.w = 16 * cell;
    p.h = rows * cell;
    p.px.assign(static_cast<size_t>(p.w) * p.h, 0);
    for (size_t i = 0; i < palette.size(); ++i) {
        const int cx = static_cast<int>(i % 16) * cell, cy = static_cast<int>(i / 16) * cell;
        for (int y = 0; y < cell; ++y)
            for (int x = 0; x < cell; ++x) p.px[static_cast<size_t>(cy + y) * p.w + cx + x] = 0xff000000u | (palette[i] & 0xffffff);
    }
    return p;
}

bool palette_from_picture(const Picture &picture, size_t pens, std::vector<u32> &colours, std::string &error) {
    const int rows = static_cast<int>((pens + 15) / 16);
    const int cell = picture.w / 16;
    if (picture.w <= 0 || picture.w % 16 || picture.h != rows * cell ||
        picture.px.size() != static_cast<size_t>(picture.w) * picture.h) {
        error = "the picture is " + std::to_string(picture.w) + "x" + std::to_string(picture.h) + "; a palette of " +
                std::to_string(pens) + " pens is 16x" + std::to_string(rows) + " squares of any size (" +
                std::to_string(16 * 8) + "x" + std::to_string(rows * 8) + " as written)";
        return false;
    }
    colours.resize(pens);
    for (size_t i = 0; i < pens; ++i) {
        const int x = static_cast<int>(i % 16) * cell + cell / 2, y = static_cast<int>(i / 16) * cell + cell / 2;
        colours[i] = picture.px[static_cast<size_t>(y) * picture.w + x] & 0xffffff;
    }
    return true;
}

std::string palette_gpl(const std::vector<u32> &palette, const std::string &name) {
    std::string out = "GIMP Palette\nName: " + name + "\nColumns: 16\n#\n";
    char line[64];
    for (size_t i = 0; i < palette.size(); ++i) {
        std::snprintf(line, sizeof line, "%3u %3u %3u\tpen %zu\n", (palette[i] >> 16) & 0xff, (palette[i] >> 8) & 0xff,
                      palette[i] & 0xff, i);
        out += line;
    }
    return out;
}

bool palette_from_gpl(const std::string &text, std::vector<u32> &colours, std::string &error) {
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line) || line.rfind("GIMP Palette", 0) != 0) {
        error = "not a GIMP palette (its first line isn't \"GIMP Palette\")";
        return false;
    }
    colours.clear();
    int number = 1;
    while (std::getline(in, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos || line[start] == '#' || line.rfind("Name:", 0) == 0 ||
            line.rfind("Columns:", 0) == 0)
            continue;
        unsigned r = 0, g = 0, b = 0;
        if (std::sscanf(line.c_str() + start, "%u %u %u", &r, &g, &b) != 3 || r > 255 || g > 255 || b > 255) {
            error = "line " + std::to_string(number) + " isn't a colour: " + line;
            return false;
        }
        colours.push_back(r << 16 | g << 8 | b);
    }
    if (colours.empty()) {
        error = "no colours in it";
        return false;
    }
    return true;
}

bool put_palette(Document &doc, const std::vector<u32> &colours, PaletteResult &result, std::string &error) {
    result = {};
    const Inspect &ins = doc.inspect();
    const PaletteSource src = ins.palette_source();
    const std::vector<u32> now = ins.palette();
    if (src.kind == PaletteSource::Kind::None) {
        error = "this board's palette can't be changed in its ROMs";
        return false;
    }
    if (colours.size() > now.size()) {
        error = std::to_string(colours.size()) + " colours; the palette has " + std::to_string(now.size()) + " pens";
        return false;
    }
    const std::span<const u8> rom = doc.region(src.region);
    if (rom.empty()) {
        error = "the set has no region " + src.region;
        return false;
    }

    if (src.kind == PaletteSource::Kind::Proms) {
        auto level = [&](u32 v) {
            int best = 0;
            for (int i = 1; i < 16; ++i)
                if (std::abs(src.levels[i] - static_cast<int>(v)) < std::abs(src.levels[best] - static_cast<int>(v))) best = i;
            return static_cast<u8>(best);
        };
        doc.begin_edit();
        for (size_t i = 0; i < colours.size(); ++i) {
            const u32 at[3] = {static_cast<u32>(i), static_cast<u32>(i) + src.green, static_cast<u32>(i) + src.blue};
            const u8 want[3] = {level((colours[i] >> 16) & 0xff), level((colours[i] >> 8) & 0xff), level(colours[i] & 0xff)};
            bool change = false, held = true;
            for (int c = 0; c < 3; ++c) {
                held &= at[c] < rom.size() && doc.rom_file_holds(src.region, at[c]);
                change |= at[c] < rom.size() && (rom[at[c]] & 15) != want[c];
            }
            if (!change) continue;
            ++result.pens;
            if (!held) {
                result.missed.push_back(static_cast<int>(i));
                continue;
            }
            for (int c = 0; c < 3; ++c) {
                const u8 byte = static_cast<u8>((rom[at[c]] & 0xf0) | want[c]);
                if (byte != rom[at[c]]) {
                    doc.write_bytes(src.region, at[c], std::span<const u8>(&byte, 1));
                    ++result.places;
                }
            }
            ++result.written;
        }
        doc.end_edit();
        return true;
    }

    // Program: the pens' words, then where the program has them.
    const std::vector<u16> words = ins.palette_words();
    std::vector<u16> wanted(words);
    auto bits = [](u32 v) { return static_cast<u16>(((v & 0xff) + 8) / 17); };
    std::map<size_t, std::vector<size_t>> rows;  // row -> its pens that change
    for (size_t i = 0; i < colours.size() && i < words.size(); ++i) {
        const u32 c = colours[i];
        wanted[i] = static_cast<u16>((words[i] & 0xf000) | bits(c >> 16) | bits(c >> 8) << 4 | bits(c) << 8);
        if (wanted[i] != words[i]) rows[i / 16].push_back(i);
    }
    doc.begin_edit();
    for (const auto &[row, pens] : rows) {
        result.pens += static_cast<int>(pens.size());
        const size_t first = row * 16;
        if (first + 16 > words.size()) {
            result.missed.insert(result.missed.end(), pens.begin(), pens.end());
            continue;
        }
        // The row as a table: only a row of a few colours or more, which
        // can't turn up by chance.
        std::vector<u8> old_row(32), new_row(32);
        std::set<u16> distinct;
        for (size_t k = 0; k < 16; ++k) {
            old_row[2 * k] = static_cast<u8>(words[first + k] >> 8);
            old_row[2 * k + 1] = static_cast<u8>(words[first + k]);
            new_row[2 * k] = static_cast<u8>(wanted[first + k] >> 8);
            new_row[2 * k + 1] = static_cast<u8>(wanted[first + k]);
            distinct.insert(words[first + k]);
        }
        std::vector<size_t> tables;
        if (distinct.size() >= 3)
            for (size_t a = 0; a + 32 <= rom.size(); a += 2)
                if (!std::memcmp(&rom[a], old_row.data(), 32) && doc.rom_file_holds(src.region, static_cast<u32>(a)) &&
                    doc.rom_file_holds(src.region, static_cast<u32>(a + 31)))
                    tables.push_back(a);
        if (!tables.empty()) {
            for (size_t a : tables) doc.write_bytes(src.region, static_cast<u32>(a), new_row);
            result.places += static_cast<int>(tables.size());
            result.written += static_cast<int>(pens.size());
            continue;
        }
        // Each pen as `move.w #colour, address.l` (33fc, the word, the address).
        for (size_t i : pens) {
            const u32 address = src.address + static_cast<u32>(i) * 2;
            const u8 op[8] = {0x33, 0xfc, static_cast<u8>(words[i] >> 8), static_cast<u8>(words[i]),
                              static_cast<u8>(address >> 24), static_cast<u8>(address >> 16),
                              static_cast<u8>(address >> 8), static_cast<u8>(address)};
            int found = 0;
            for (size_t a = 0; a + 8 <= rom.size(); a += 2) {
                if (std::memcmp(&rom[a], op, 8) || !doc.rom_file_holds(src.region, static_cast<u32>(a + 2))) continue;
                const u8 imm[2] = {static_cast<u8>(wanted[i] >> 8), static_cast<u8>(wanted[i])};
                doc.write_bytes(src.region, static_cast<u32>(a + 2), imm);
                ++found;
            }
            if (found) {
                result.places += found;
                ++result.written;
            } else {
                result.missed.push_back(static_cast<int>(i));
            }
        }
    }
    doc.end_edit();
    return true;
}

}  // namespace tad::editor
