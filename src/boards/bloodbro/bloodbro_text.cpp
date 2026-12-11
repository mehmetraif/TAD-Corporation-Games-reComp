// SPDX-License-Identifier: GPL-3.0-or-later
// The Blood Bros. program's texts: the strings its text printer prints, and
// the fonts of the text bank. The printer (004e9c in bloodbroja) is found
// by its code; each call to it has the string's address loaded into a0 just
// before (and, mostly, where it goes on screen into a1). Nothing here comes
// from the ROMs.
#include <algorithm>
#include <array>
#include <map>
#include <optional>

#include "boards/bloodbro/bloodbro_game.h"

namespace tad::bloodbro {

namespace {

// move.b (a0)+,d0; cmpi.b #$ff,d0; beq end; cmpi.b #$f,d0; bls colour;
// move.w d0,(a1)+; bra; colour: lsl.w #4,d0; lsl.w #8,d0; bra; end: rts
constexpr std::array<u8, 26> kPrinter = {0x10, 0x18, 0x0c, 0x00, 0x00, 0xff, 0x67, 0x10, 0x0c, 0x00, 0x00, 0x0f, 0x63,
                                         0x04, 0x32, 0xc0, 0x60, 0xee, 0xe9, 0x48, 0xe1, 0x48, 0x60, 0xe8, 0x4e, 0x75};
constexpr u8 kEnd = 0xff;
constexpr u32 kTextRam = 0x8d800, kTextRamEnd = 0x8e000;
constexpr u32 kRowBytes = 0x40;  // 32 characters a row
constexpr size_t kLongest = 2048;
// How far before a call its pointers are looked for.
constexpr u32 kReach = 32;

u16 word(std::span<const u8> p, u32 a) { return u64{a} + 1 < p.size() ? static_cast<u16>(p[a] << 8 | p[a + 1]) : 0; }
u32 lng(std::span<const u8> p, u32 a) { return static_cast<u32>(word(p, a)) << 16 | word(p, a + 2); }

std::optional<u32> printer(std::span<const u8> p) {
    for (auto it = p.begin(); (it = std::search(it, p.end(), kPrinter.begin(), kPrinter.end())) != p.end(); ++it)
        if (!((it - p.begin()) & 1)) return static_cast<u32>(it - p.begin());
    return std::nullopt;
}

// The instruction at `a` calls `target`: its length, else 0.
int calls(std::span<const u8> p, u32 a, u32 target) {
    const u16 op = word(p, a);
    if (op == 0x4eb9 && lng(p, a + 2) == target) return 6;                  // jsr abs.l
    if (op == 0x4eb8 && target < 0x8000 && word(p, a + 2) == target) return 4;  // jsr abs.w
    if (op == 0x6100 && a + 2 + static_cast<u32>(static_cast<s16>(word(p, a + 2))) == target) return 4;  // bsr.w
    if ((op & 0xff00) == 0x6100 && (op & 0xff) && a + 2 + static_cast<u32>(static_cast<s8>(op & 0xff)) == target)
        return 2;  // bsr.b
    return 0;
}

// A string at `a`: colours and characters (20-7e, a0-fe) to an end mark.
std::optional<std::vector<u8>> string_at(std::span<const u8> p, u32 a) {
    std::vector<u8> s;
    bool letters = false;
    for (u32 i = a; i < p.size() && s.size() < kLongest; ++i) {
        const u8 b = p[i];
        if (b == kEnd) {
            if (!letters) return std::nullopt;
            return s;
        }
        const bool colour = b <= 0x0f, letter = (b >= 0x20 && b <= 0x7e) || (b >= 0xa0 && b < kEnd);
        if (!colour && !letter) return std::nullopt;
        letters |= letter;
        s.push_back(b);
    }
    return std::nullopt;
}

// An instruction loading an address into a0 (or a1): lea abs.l, movea.l
// #imm, lea d16(pc). Its target, and whether it's a long (absolute).
struct Load {
    u32 at = 0, target = 0;
    bool absolute = false;
};
std::optional<Load> load(std::span<const u8> p, u32 a, int reg) {
    const u16 op = word(p, a);
    const u16 r = static_cast<u16>(reg << 9);
    if (op == (0x41f9 | r) || op == (0x207c | r)) return Load{a, lng(p, a + 2), true};
    if (op == (0x41fa | r)) return Load{a, a + 2 + static_cast<u32>(static_cast<s16>(word(p, a + 2))), false};
    return std::nullopt;
}

struct Found {
    TextString text;
    std::vector<Load> loads;
    bool table = false;
};

}  // namespace

std::vector<TextString> texts(std::span<const u8> p) {
    const std::optional<u32> print = printer(p);
    if (!print) return {};
    std::map<u32, Found> found;
    const auto add = [&](u32 address, const std::optional<Load> &l, int row, int column, u32 place,
                         const std::string &what) {
        const std::optional<std::vector<u8>> s = string_at(p, address);
        if (!s) return false;
        Found &f = found[address];
        f.text.address = address;
        f.text.bytes = *s;
        if (l) {
            f.text.used_at.push_back(l->at);
            f.loads.push_back(*l);
        }
        if (f.text.row < 0) f.text.row = row, f.text.column = column, f.text.place = place;
        if (!what.empty()) f.table = true, f.text.what = what;
        return true;
    };
    u32 after_last = 0;
    for (u32 c = 0; u64{c} + 6 <= p.size(); c += 2) {
        const int length = calls(p, c, *print);
        if (!length) continue;
        // Back from the call to the one before it or a return.
        const u32 from = std::max(after_last, c > kReach ? c - kReach : 0);
        after_last = c + static_cast<u32>(length);
        std::vector<Load> a0;
        std::optional<Load> a1;
        bool indexed = false;
        for (u32 b = c; b >= from + 2;) {
            b -= 2;
            if (word(p, b) == 0x4e75) break;  // rts
            if (const auto l = load(p, b, 0); l && l->target < p.size() && b + (l->absolute ? 6u : 4u) <= c) a0.push_back(*l);
            if (const auto l = load(p, b, 1); l && !a1 && b + 6 <= c) a1 = l;
            if (word(p, b) == 0x41f0) indexed = true;  // lea (d8,a0,Xn),a0
        }
        int row = -1, column = -1;
        u32 place = 0;
        if (a1 && a1->target >= kTextRam && a1->target < kTextRamEnd) {
            row = static_cast<int>((a1->target - kTextRam) / kRowBytes);
            column = static_cast<int>((a1->target - kTextRam) % kRowBytes / 2);
            if (a1->absolute && !(a1->target & 1)) place = a1->at;
        }
        for (const Load &l : a0) {
            if (!indexed) {
                add(l.target, l, row, column, place, "");
                continue;
            }
            // A table the program indexes: strings of the same length one
            // after another, an end mark or more between.
            const std::optional<std::vector<u8>> first = string_at(p, l.target);
            if (!first) continue;
            u32 stride = 0;
            for (u32 n = static_cast<u32>(first->size()); l.target + n < p.size() && p[l.target + n] == kEnd; ++n) stride = n + 1;
            for (int i = 0; i < 64; ++i) {
                const u32 at = l.target + static_cast<u32>(i) * stride;
                const std::optional<std::vector<u8>> s = string_at(p, at);
                if (!s || (i && s->size() != first->size())) break;
                add(at, i ? std::nullopt : std::optional<Load>(l), row, column, place,
                    "entry " + std::to_string(i) + " of a table");
            }
        }
    }
    // Where each can grow: none in a table; else where only the pointers
    // found point at it (each a long), into free space.
    // Any other long that is its address: something else points at it.
    std::map<u32, int> longs;
    for (u32 a = 0; u64{a} + 4 <= p.size(); a += 2)
        if (const auto it = found.find(lng(p, a)); it != found.end()) ++longs[it->first];
    std::vector<TextString> out;
    for (auto &[address, f] : found) {
        TextString &t = f.text;
        t.room = static_cast<int>(t.bytes.size());
        t.movable = !f.table && !f.loads.empty() &&
                    std::all_of(f.loads.begin(), f.loads.end(), [](const Load &l) { return l.absolute; }) &&
                    longs[address] == static_cast<int>(f.loads.size());
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<TextFont> fonts(int text_bank) {
    return {
        {"8 x 8", text_bank, 0x20, 0x60, 1, 1, false, {}, "space to ~ (20-7e): the letters the text printer prints"},
        {"8 x 8, bold", text_bank, 0xa0, 0x60, 1, 1, false, {},
         "the same letters, bold (a text byte 80 more: a0-fe), a few of the signs others"},
        {"16 x 16", text_bank, 0x100, 0x80, 2, 2, true, {},
         "A to Z, ! ? &, and the name entry's space, rub and end (printed by 4ed6, which nothing calls)"},
        // In 16 x 16 quarters, each down its columns, the quarters down
        // their columns too: as 4efe puts them on screen.
        {"32 x 32", text_bank, 0x180, 0x1c0, 4, 4, false, {0, 2, 8, 10, 1, 3, 9, 11, 4, 6, 12, 14, 5, 7, 13, 15},
         "A to Z, ! and ? (printed by 4efe, which nothing calls)"},
        {"Words", text_bank, 0x340, 0xc0, 1, 1, false, {}, "whole words as tiles: credits, press start..."},
    };
}

bool edit_text(std::span<const u8> p, u32 address, const std::vector<u8> &bytes, u32 free_from, ScriptWrites &out,
               std::string &error) {
    const std::vector<TextString> all = texts(p);
    const auto it = std::find_if(all.begin(), all.end(), [&](const TextString &t) { return t.address == address; });
    if (it == all.end()) {
        error = "No text the program prints is there.";
        return false;
    }
    if (std::find(bytes.begin(), bytes.end(), kEnd) != bytes.end() || bytes.size() >= kLongest) {
        error = "A text can't have the end mark (ff) in it, or be that long.";
        return false;
    }
    std::vector<u8> rom(p.begin(), p.end());
    std::vector<u8> s = bytes;
    s.push_back(kEnd);
    if (bytes.size() <= static_cast<size_t>(it->room)) {
        std::copy(s.begin(), s.end(), rom.begin() + address);
        changes(p, rom, out);
        return true;
    }
    if (!it->movable || !free_from) {
        error = "This text has room for " + std::to_string(it->room) + " bytes where it is" +
                (it->what.empty() ? ", and the program points at it in a way that can't be moved." : " (in a table).");
        return false;
    }
    // A copy in free space before: free again.
    if (address >= free_from) std::fill_n(rom.begin() + address, it->bytes.size() + 1, kEnd);
    const std::optional<u32> at = free_place(rom, free_from, s.size());
    if (!at) {
        error = "No free space for it in the program ROM.";
        return false;
    }
    std::copy(s.begin(), s.end(), rom.begin() + *at);
    for (u32 from : it->used_at)
        for (int i = 0; i < 4; ++i) rom[from + 2 + static_cast<u32>(i)] = static_cast<u8>(*at >> (24 - 8 * i));
    changes(p, rom, out);
    return true;
}

int text_length(const std::vector<u8> &bytes) {
    return static_cast<int>(std::count_if(bytes.begin(), bytes.end(), [](u8 b) { return b > 0x0f; }));
}

bool move_text(std::span<const u8> p, u32 address, int row, int column, ScriptWrites &out, std::string &error) {
    const std::vector<TextString> all = texts(p);
    const auto it = std::find_if(all.begin(), all.end(), [&](const TextString &t) { return t.address == address; });
    if (it == all.end()) {
        error = "No text the program prints is there.";
        return false;
    }
    if (!it->place) {
        error = it->row < 0 ? "This text goes on where the text before it ended: move that one."
                            : "The program puts this text where it goes in a way the editor can't change.";
        return false;
    }
    // Every text this place puts there: the longest must fit.
    int length = 0;
    for (const TextString &t : all)
        if (t.place == it->place) length = std::max(length, text_length(t.bytes));
    const int columns = static_cast<int>(kRowBytes / 2), rows = static_cast<int>((kTextRamEnd - kTextRam) / kRowBytes);
    if (row < 0 || column < 0 || column >= columns || row * columns + column + length > rows * columns) {
        error = "It doesn't fit there: the text RAM has " + std::to_string(rows) + " rows of " + std::to_string(columns) +
                " characters.";
        return false;
    }
    const u32 target = kTextRam + static_cast<u32>(row) * kRowBytes + static_cast<u32>(column) * 2;
    std::vector<u8> rom(p.begin(), p.end());
    for (int i = 0; i < 4; ++i) rom[it->place + 2 + static_cast<u32>(i)] = static_cast<u8>(target >> (24 - 8 * i));
    changes(p, rom, out);
    return true;
}

}  // namespace tad::bloodbro
