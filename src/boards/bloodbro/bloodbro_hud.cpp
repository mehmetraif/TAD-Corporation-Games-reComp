// SPDX-License-Identifier: GPL-3.0-or-later
// The Blood Bros. HUD: the scores, lives, dynamite, the enemy gauge and the
// credits, each drawn on the text layer by a routine of its own from a text
// RAM address it loads with lea (found by their code). Moving a part moves
// those addresses, and the other places that hold the part's cells: where
// the game keeps the lives over a screen, where name entry wipes the
// dynamite, where the gauge is wiped before it is drawn; and, for the top
// line, the picture of it the game starts with. Nothing here comes from the
// ROMs.
#include <algorithm>
#include <initializer_list>
#include <optional>

#include "boards/bloodbro/bloodbro_game.h"

namespace tad::bloodbro {

namespace {

constexpr u32 kTextRam = 0x8d800, kTextRamEnd = 0x8e000, kWorkRam = 0x80000;
constexpr u32 kRowBytes = 0x40;
constexpr int kColumns = 32, kFirstRow = 2, kLastRow = 29;  // rows on screen
constexpr int kTopRow = 2;                                   // the top line, as the game keeps it
constexpr int kAny = -1;

u16 word(std::span<const u8> p, u32 a) { return a + 1 < p.size() ? static_cast<u16>(p[a] << 8 | p[a + 1]) : 0; }
u32 lng(std::span<const u8> p, u32 a) { return static_cast<u32>(word(p, a)) << 16 | word(p, a + 2); }
bool in_text(u32 v) { return v >= kTextRam && v < kTextRamEnd && !(v & 1); }

bool matches(std::span<const u8> p, u32 a, std::initializer_list<int> words) {
    for (int w : words) {
        if (w != kAny && word(p, a) != w) return false;
        a += 2;
    }
    return true;
}

std::optional<u32> find(std::span<const u8> p, std::initializer_list<int> words, u32 from = 0) {
    for (u32 a = from; a + 2 * words.size() <= p.size(); a += 2)
        if (matches(p, a, words)) return a;
    return std::nullopt;
}

struct Spec {
    const char *name, *about;
    std::initializer_list<int> code;
    std::initializer_list<u32> leas;  // where its longs are, from the code's start
    int offset;                       // bytes from the first long's cell to the box's
    int w, h;
};

// The parts, in the order hud() gives them.
const Spec kSpecs[] = {
    {"Hi score", "TOP and the best score (routine 0052ec in bloodbroja)",
     {0x43f9, kAny, kAny, 0x32fc, 0x0006, 0x32fc, 0x0007, 0x41f9}, {2}, 0, 10, 1},
    {"1UP score", "Player 1's mark and score (005304)",
     {0x43f9, kAny, kAny, 0x32fc, 0x1002, 0x32fc, 0x1003, 0x41f9}, {2}, 0, 10, 1},
    {"2UP score", "Player 2's mark and score (00531c)",
     {0x43f9, kAny, kAny, 0x32fc, 0x2004, 0x32fc, 0x2005, 0x41f9}, {2}, 0, 10, 1},
    {"1UP lives", "Player 1's lives left, three a row (005334)",
     {0x1c39, kAny, kAny, 0x5306, 0x43f9, kAny, kAny, 0x5306, kAny, 0x32fc, 0x1364}, {10, 0x3a}, 0, 3, 2},
    {"2UP lives", "Player 2's lives left, drawn right to left (00539e)",
     {0x1c39, kAny, kAny, 0x5306, 0x43f9, kAny, kAny, 0x5306, kAny, 0x333c, 0x2364}, {10, 0x3a}, -6, 3, 2},
    {"1UP dynamite", "Player 1's dynamite: its picture and count (005408)",
     {0x43f9, kAny, kAny, 0x32fc, 0x1360, 0x32bc, 0x1362, 0x43f9, kAny, kAny, 0x32fc, 0x1361, 0x32bc, 0x1363, 0x43f9},
     {2, 0x10, 0x1e}, 0, 2, 3},
    {"2UP dynamite", "Player 2's dynamite (005442)",
     {0x43f9, kAny, kAny, 0x32fc, 0x2360, 0x32bc, 0x2362, 0x43f9, kAny, kAny, 0x32fc, 0x2361, 0x32bc, 0x2363, 0x43f9},
     {2, 0x10, 0x1e}, 0, 2, 3},
    {"Enemy gauge", "FOE and a bar for what is left of the scene's enemies, up to 21 (00547c)",
     {0x43f9, kAny, kAny, 0x32fc, 0x0365, 0x32fc, 0x0366, 0x32fc, 0x0367, 0x32fc, 0x0368}, {2}, 0, 25, 1},
    {"Credits", "CREDIT(S) and their count, or FREE PLAY, on the title and attract screens (00526a)",
     {0x43f9, kAny, kAny, 0x0839, 0x0007, kAny, kAny, 0x6710, 0x7e04, 0x303c, 0x0398}, {2}, 0, 7, 1},
};
constexpr int kLives1 = 3, kLives2 = 4, kDynamite2 = 6, kGauge = 7;  // 1UP dynamite: 5

struct Part {
    HudPart part;
    u32 code = 0;
    int offset = 0;
    u32 slip = 0;  // 2UP lives: a write that goes forward where the others go back
};

// Where a part's box starts in text RAM.
u32 box_start(std::span<const u8> p, const Part &x) {
    return lng(p, x.part.places.front()) + static_cast<u32>(x.offset);
}
bool in_box(const HudPart &h, u32 v) {
    if (!in_text(v)) return false;
    const int r = static_cast<int>((v - kTextRam) / kRowBytes), c = static_cast<int>((v - kTextRam) % kRowBytes / 2);
    return r >= h.row && r < h.row + h.h && c >= h.column && c < h.column + h.w;
}

std::vector<Part> find_parts(std::span<const u8> p) {
    std::vector<Part> parts;
    for (const Spec &s : kSpecs) {
        const std::optional<u32> at = find(p, s.code);
        if (!at) return {};
        Part x;
        x.code = *at;
        x.offset = s.offset;
        x.part.name = s.name;
        x.part.about = s.about;
        x.part.w = s.w;
        x.part.h = s.h;
        for (u32 l : s.leas) {
            if (word(p, *at + l - 2) != 0x43f9 || !in_text(lng(p, *at + l))) return {};
            x.part.places.push_back(*at + l);
        }
        const u32 start = box_start(p, x);
        if (!in_text(start)) return {};
        x.part.row = static_cast<int>((start - kTextRam) / kRowBytes);
        x.part.column = static_cast<int>((start - kTextRam) % kRowBytes / 2);
        parts.push_back(std::move(x));
    }
    // 2UP lives: the fourth's blank goes forward, (a1)+ for -(a1).
    if (const u32 slip = parts[kLives2].code + 0x48; matches(p, slip, {0x32fc, 0x0000})) parts[kLives2].slip = slip;
    // The other places that hold a part's cells.
    for (u32 a = 0; a + 10 <= p.size(); a += 2) {
        const u16 op = word(p, a);
        for (int i = kLives1; i <= kDynamite2; ++i) {
            HudPart &h = parts[static_cast<size_t>(i)].part;
            const bool lives = i <= kLives2, dynamite = !lives;
            // move.w abs.l,abs.l: the lives kept over a screen, and back.
            if (lives && op == 0x33f9) {
                const u32 from = lng(p, a + 2), to = lng(p, a + 6);
                if (in_box(h, from) && to >= kWorkRam && to < kTextRam) h.places.push_back(a + 2);
                if (in_box(h, to) && from >= kWorkRam && from < kTextRam) h.places.push_back(a + 6);
            }
            // move.l #0,abs.l: name entry wipes the dynamite.
            if (dynamite && op == 0x23fc && lng(p, a + 2) == 0 && in_box(h, lng(p, a + 6))) h.places.push_back(a + 6);
        }
        // lea abs.l,a1; move.w #n,d7; jsr wipe; jsr gauge: the gauge's bars wiped first.
        if (op == 0x43f9 && word(p, a + 6) == 0x3e3c && word(p, a + 10) == 0x4eb9 && word(p, a + 16) == 0x4eb9 &&
            lng(p, a + 18) == parts[kGauge].code && in_box(parts[kGauge].part, lng(p, a + 2)))
            parts[kGauge].part.places.push_back(a + 2);
    }
    return parts;
}

// The picture of the top line the game starts with: lea d16(pc),a0;
// lea abs.l,a1; moveq #31,d7; move.w (a0)+,(a1)+.
std::optional<u32> top_line(std::span<const u8> p) {
    const std::optional<u32> at = find(p, {0x41fa, kAny, 0x43f9, kAny, kAny, 0x7e1f, 0x32d8});
    if (!at) return std::nullopt;
    const u32 image = *at + 2 + static_cast<u32>(static_cast<s16>(word(p, *at + 2)));
    if (image + 2 * kColumns > p.size()) return std::nullopt;
    return image;
}

}  // namespace

Hud hud(std::span<const u8> program) {
    Hud h;
    h.columns = kColumns;
    h.first_row = kFirstRow;
    h.last_row = kLastRow;
    for (Part &x : find_parts(program)) h.parts.push_back(std::move(x.part));
    return h;
}

bool move_hud(std::span<const u8> program, int part, int row, int column, ScriptWrites &out, std::string &error) {
    const std::vector<Part> parts = find_parts(program);
    if (parts.empty()) {
        error = "The HUD's routines weren't found in this program.";
        return false;
    }
    if (part < 0 || part >= static_cast<int>(parts.size())) {
        error = "No such part of the HUD.";
        return false;
    }
    const Part &x = parts[static_cast<size_t>(part)];
    const HudPart &h = x.part;
    if (row < kFirstRow || row + h.h - 1 > kLastRow || column < 0 || column + h.w > kColumns) {
        char why[160];
        std::snprintf(why, sizeof why, "%s is %d by %d: it fits from row %d to %d and column 0 to %d.", h.name.c_str(),
                      h.w, h.h, kFirstRow, kLastRow - h.h + 1, kColumns - h.w);
        error = why;
        return false;
    }
    for (const Part &o : parts)
        if (&o != &x && row < o.part.row + o.part.h && o.part.row < row + h.h && column < o.part.column + o.part.w &&
            o.part.column < column + h.w) {
            error = "That would cover the " + o.part.name + ".";
            return false;
        }
    if (row == h.row && column == h.column) return true;
    std::vector<u8> rom(program.begin(), program.end());
    const auto put = [&](u32 a, u16 v) {
        rom[a] = static_cast<u8>(v >> 8);
        rom[a + 1] = static_cast<u8>(v);
    };
    const s32 delta = (row - h.row) * static_cast<s32>(kRowBytes) + (column - h.column) * 2;
    for (u32 a : h.places) {
        const u32 v = lng(program, a) + static_cast<u32>(delta);
        put(a, static_cast<u16>(v >> 16));
        put(a + 2, static_cast<u16>(v));
    }
    // Moved, its slip would blank a cell on screen: it goes back like the rest.
    if (x.slip) put(x.slip, 0x333c);
    // The top line as the game starts (and the attract screens show it):
    // the part goes where it now is, if it stays on it.
    if (h.row == kTopRow && h.h == 1)
        if (const std::optional<u32> image = top_line(program)) {
            std::vector<u16> words;
            for (int c = h.column; c < h.column + h.w; ++c) {
                words.push_back(word(program, *image + 2 * static_cast<u32>(c)));
                put(*image + 2 * static_cast<u32>(c), 0);
            }
            if (row == kTopRow)
                for (int i = 0; i < h.w; ++i) put(*image + 2 * static_cast<u32>(column + i), words[static_cast<size_t>(i)]);
        }
    changes(program, rom, out);
    return true;
}

}  // namespace tad::bloodbro
