// SPDX-License-Identifier: GPL-3.0-or-later
// The Blood Bros. program's sprite frames and animation lists, to edit.
// A frame is a list of pieces of 4 words each: dx, dy, attribute (bit 12:
// the last), tile. Two tables of longs point at them: frames 0-8ff and
// 1000-13ff (found by the code that reads them, find_frame_tables()). An
// animation list is frame numbers up to a 0 (it stops on its last) or a
// negative word (it goes back that many bytes from after it), as the
// stepper (01a460 in bloodbroja) reads them; the lists sit one after
// another, as the debug code's walk through them (001b50) has them, up to
// the debug viewer's table of a colour for each (003d0a). Nothing here
// comes from the ROMs.
#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <optional>

#include "boards/bloodbro/bloodbro_game.h"

namespace tad::bloodbro {

namespace {

constexpr u32 kMainFrames = 0x900, kAltFrames = 0x400, kAlt = 0x1000;
constexpr u16 kLastPiece = 0x1000;
constexpr size_t kMostPieces = 64;
constexpr int kAny = -1;

u16 word(std::span<const u8> p, u32 a) { return u64{a} + 1 < p.size() ? static_cast<u16>(p[a] << 8 | p[a + 1]) : 0; }
u32 lng(std::span<const u8> p, u32 a) { return static_cast<u32>(word(p, a)) << 16 | word(p, a + 2); }
void put_word(std::vector<u8> &r, u32 a, u16 v) {
    r[a] = static_cast<u8>(v >> 8);
    r[a + 1] = static_cast<u8>(v);
}
void put_long(std::vector<u8> &r, u32 a, u32 v) {
    put_word(r, a, static_cast<u16>(v >> 16));
    put_word(r, a + 2, static_cast<u16>(v));
}

std::optional<u32> find(std::span<const u8> p, std::initializer_list<int> words) {
    for (u32 a = 0; a + 2 * words.size() <= p.size(); a += 2) {
        u32 at = a;
        bool ok = true;
        for (int w : words) {
            if (w != kAny && word(p, at) != w) {
                ok = false;
                break;
            }
            at += 2;
        }
        if (ok) return a;
    }
    return std::nullopt;
}

// The table long that points at frame `number`'s pieces; 0: no such frame.
u32 entry_of(const FrameTables &t, u32 number) {
    if (number < kMainFrames) return t.main ? t.main + 4 * number : 0;
    if (number >= kAlt && number < kAlt + kAltFrames) return t.alt ? t.alt + 4 * (number - kAlt) : 0;
    return 0;
}

// The pieces at `record`, and the bytes they take.
std::vector<FramePiece> decode(std::span<const u8> p, u32 record, u32 &bytes, u32 tiles) {
    std::vector<FramePiece> out;
    bytes = 0;
    for (size_t n = 0; n < kMostPieces && record + bytes + 8 <= p.size(); ++n) {
        const u32 at = record + bytes;
        const u16 a = word(p, at + 4), tile = word(p, at + 6);
        bytes += 8;
        FramePiece f;
        f.dx = static_cast<s16>(word(p, at));
        f.dy = static_cast<s16>(word(p, at + 2));
        f.flip_y = a & 0x4000;
        f.flip_x = a & 0x2000;
        f.behind = a & 0x0800;
        f.w = ((a >> 7) & 7) + 1;
        f.h = ((a >> 4) & 7) + 1;
        f.colour = a & 15;
        f.attr_bits = a & 0x8400;
        // A tile past the PCB's (native mode), else its 13 bits (sprite_code()).
        f.tile = sprite_code(tile, tiles);
        f.tile_bits = f.tile == tile ? 0 : tile & 0xe000;
        // The first with tile 0 draws nothing (as frame_sprites() has it).
        if (f.tile || n) out.push_back(f);
        if (a & kLastPiece) break;
    }
    return out;
}

std::vector<u8> encode(const std::vector<FramePiece> &pieces) {
    std::vector<u8> out;
    const auto put = [&](u16 v) {
        out.push_back(static_cast<u8>(v >> 8));
        out.push_back(static_cast<u8>(v));
    };
    if (pieces.empty()) {  // nothing: one piece of tile 0, the last
        for (u16 v : std::initializer_list<u16>{0, 0, kLastPiece, 0}) put(v);
        return out;
    }
    for (size_t i = 0; i < pieces.size(); ++i) {
        const FramePiece &f = pieces[i];
        u16 a = static_cast<u16>(f.attr_bits & 0x8400);
        a |= f.flip_y ? 0x4000 : 0;
        a |= f.flip_x ? 0x2000 : 0;
        a |= f.behind ? 0x0800 : 0;
        a |= static_cast<u16>(((f.w - 1) & 7) << 7 | ((f.h - 1) & 7) << 4 | (f.colour & 15));
        if (i + 1 == pieces.size()) a |= kLastPiece;
        put(static_cast<u16>(f.dx));
        put(static_cast<u16>(f.dy));
        put(a);
        put(f.tile >= kPcbSpriteTiles ? static_cast<u16>(f.tile) : static_cast<u16>((f.tile & 0x1fff) | (f.tile_bits & 0xe000)));
    }
    return out;
}

// The animation lists: from after the debug walk's next-list routine
//   movea.l $14(a0),a3; tst.w (a3)+; beq; bpl; tst.w (a3); beq; move.l a3,$14(a0); rts
// to the debug viewer's colour table
//   move.w $4c(a0),d0; lsl.w #1,d0; lea table,a1; move.w (a1,d0.w),d1
struct Region {
    u32 from = 0, to = 0;  // to: the colour table
};
std::optional<Region> list_region(std::span<const u8> p) {
    const std::optional<u32> next = find(p, {0x2668, 0x0014, 0x4a5b, 0x6702, 0x6afa, 0x4a53, 0x67f6, 0x214b, 0x0014, 0x4e75});
    const std::optional<u32> colours = find(p, {0x3028, 0x004c, 0xe348, 0x43f9, kAny, kAny, 0x3231, 0x0000});
    if (!next || !colours) return std::nullopt;
    Region r;
    r.from = *next + 20;
    while (u64{r.from} + 2 <= p.size() && word(p, r.from) == 0) r.from += 2;
    r.to = lng(p, *colours + 8);
    if (r.to <= r.from || r.to > p.size()) return std::nullopt;
    return r;
}

struct List {
    AnimationList list;
    u32 end = 0;  // its end word
};
std::vector<List> lists(std::span<const u8> p, const Region &r) {
    std::vector<List> out;
    std::vector<u32> frames;
    u32 start = r.from;
    for (u32 a = r.from; a + 2 <= r.to; a += 2) {
        const u16 w = word(p, a);
        if (w && !(w & 0x8000)) {
            if (frames.empty()) start = a;
            frames.push_back(w);
            continue;
        }
        if (frames.empty()) continue;  // empty: the walk passes it
        List l;
        l.list.address = start;
        l.list.frames = frames;
        l.end = a;
        if (w & 0x8000) {
            const u32 to = a + 2 + static_cast<u32>(static_cast<s32>(static_cast<s16>(w)));
            if (to >= start && to < a && !((to - start) & 1)) l.list.loop = static_cast<int>((to - start) / 2);
            else {
                l.list.loop = -2;
                l.list.loop_to = to;
            }
        }
        const size_t n = out.size();
        l.list.colour = r.to + 2 * n + 2 <= p.size() ? word(p, r.to + 2 * static_cast<u32>(n)) & 15 : 0;
        out.push_back(std::move(l));
        frames.clear();
    }
    return out;
}

bool frame_number(u32 f) { return f && (f < kMainFrames || (f >= kAlt && f < kAlt + kAltFrames)); }

}  // namespace

std::vector<SpriteFrame> sprite_frames(std::span<const u8> program, u32 tiles) {
    const FrameTables t = find_frame_tables(program);
    std::vector<SpriteFrame> out;
    if (!t.main) return out;
    std::map<u32, int> users;
    const auto add = [&](u32 number) {
        const u32 entry = entry_of(t, number);
        if (!entry) return;
        SpriteFrame f;
        f.number = number;
        f.entry = entry;
        f.record = lng(program, entry);
        if (u64{f.record} + 8 > program.size()) return;
        f.pieces = decode(program, f.record, f.bytes, tiles);
        ++users[f.record];
        out.push_back(std::move(f));
    };
    for (u32 n = 0; n < kMainFrames; ++n) add(n);
    if (t.alt)
        for (u32 n = kAlt; n < kAlt + kAltFrames; ++n) add(n);
    for (SpriteFrame &f : out) f.shared = users[f.record];
    return out;
}

bool edit_frame(std::span<const u8> program, u32 number, const std::vector<FramePiece> &pieces, u32 free_from, u32 tiles,
                ScriptWrites &out, std::string &error) {
    const FrameTables t = find_frame_tables(program);
    const u32 entry = entry_of(t, number);
    if (!entry) {
        error = "No such frame.";
        return false;
    }
    if (pieces.size() > kMostPieces) {
        error = "A frame takes up to 64 pieces.";
        return false;
    }
    for (const FramePiece &f : pieces)
        if (f.w < 1 || f.w > 8 || f.h < 1 || f.h > 8 || f.tile >= std::max(tiles, kPcbSpriteTiles) || f.colour < 0 ||
            f.colour > 15 || f.dx < -32768 || f.dx > 32767 || f.dy < -32768 || f.dy > 32767) {
            char m[160];
            std::snprintf(m, sizeof m, "A piece is 1 to 8 tiles each way, its tile below %x%s and its colour 0 to 15.",
                          std::max(tiles, kPcbSpriteTiles), tiles > kPcbSpriteTiles ? "" : " (4000 in native mode)");
            error = m;
            return false;
        }
    const std::vector<SpriteFrame> all = sprite_frames(program, tiles);
    const auto it = std::find_if(all.begin(), all.end(), [&](const SpriteFrame &f) { return f.number == number; });
    if (it == all.end()) {
        error = "No such frame.";
        return false;
    }
    const std::vector<u8> bytes = encode(pieces);
    std::vector<u8> rom(program.begin(), program.end());
    const bool own = it->shared == 1, in_free = it->record >= free_from;
    if (own && bytes.size() <= it->bytes) {
        std::copy(bytes.begin(), bytes.end(), rom.begin() + it->record);
        if (in_free) std::fill(rom.begin() + it->record + bytes.size(), rom.begin() + it->record + it->bytes, 0xff);
    } else {
        // A copy of its own in free space (its old one given back, if it was there).
        if (own && in_free) std::fill(rom.begin() + it->record, rom.begin() + it->record + it->bytes, 0xff);
        const std::optional<u32> at = free_place(rom, free_from, bytes.size());
        if (!at) {
            error = "There's no free space left in the program ROM for it.";
            return false;
        }
        std::copy(bytes.begin(), bytes.end(), rom.begin() + *at);
        put_long(rom, entry, *at);
    }
    changes(program, rom, out);
    return true;
}

std::vector<AnimationList> animations(std::span<const u8> program) {
    std::vector<AnimationList> out;
    const std::optional<Region> r = list_region(program);
    if (!r) return out;
    for (List &l : lists(program, *r)) out.push_back(std::move(l.list));
    return out;
}

bool edit_animation(std::span<const u8> program, int index, const std::vector<u32> &frames, int loop, ScriptWrites &out,
                    std::string &error) {
    const std::optional<Region> r = list_region(program);
    const std::vector<List> all = r ? lists(program, *r) : std::vector<List>{};
    if (index < 0 || index >= static_cast<int>(all.size())) {
        error = "No such animation.";
        return false;
    }
    const List &l = all[static_cast<size_t>(index)];
    const size_t n = l.list.frames.size();
    if (frames.empty() || frames.size() > n) {
        error = frames.empty() ? "An animation has a frame at least."
                               : "An animation can't grow: the lists sit one after another, and not every place that "
                                 "points at them is known.";
        return false;
    }
    for (u32 f : frames)
        if (!frame_number(f)) {
            char why[96];
            std::snprintf(why, sizeof why, "%x isn't a frame: they are 1-8ff and 1000-13ff.", f);
            error = why;
            return false;
        }
    if (loop < -2 || loop >= static_cast<int>(frames.size()) || (loop == -2 && !l.list.loop_to)) {
        error = "It goes back to one of its own frames, or stops.";
        return false;
    }
    const u32 end = l.list.address + 2 * static_cast<u32>(frames.size());
    // Shorter: nothing may point into what it gives up.
    if (frames.size() < n)
        for (u32 a = 0; u64{a} + 4 <= program.size(); a += 2) {
            const u32 v = lng(program, a);
            if (v > end && v <= l.end && !(v & 1)) {
                char why[128];
                std::snprintf(why, sizeof why, "%05x points into its end (%05x): it keeps its length.", a, v);
                error = why;
                return false;
            }
        }
    std::vector<u8> rom(program.begin(), program.end());
    for (size_t i = 0; i < frames.size(); ++i) put_word(rom, l.list.address + 2 * static_cast<u32>(i), static_cast<u16>(frames[i]));
    u16 last = 0;
    if (loop >= 0) last = static_cast<u16>(static_cast<s32>(l.list.address + 2 * static_cast<u32>(loop)) - static_cast<s32>(end + 2));
    if (loop == -2) {
        const s32 back = static_cast<s32>(l.list.loop_to) - static_cast<s32>(end + 2);
        if (back < -32768 || back >= 0) {
            error = "Where it goes back to is too far from its new end.";
            return false;
        }
        last = static_cast<u16>(back);
    }
    put_word(rom, end, last);
    for (u32 a = end + 2; a <= l.end; a += 2) put_word(rom, a, 0);  // the walk passes zeros
    changes(program, rom, out);
    return true;
}

}  // namespace tad::bloodbro
