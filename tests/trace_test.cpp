// SPDX-License-Identifier: GPL-3.0-or-later
// The write tracer (Inspect::trace_writes) on the 68000 boards: trace_test
// DIR (DIR holding bloodbro/, cabal/ and toki/), or --roms PATH. Tracing
// must not change the game (it runs interpreted: the same frames and state
// as native code), and each value it says came from the ROM must be there.
// Then the tilemaps' sources (trace_tiles()): the cells the synthetic
// programs write, from their instructions' operands; and on Blood Bros.,
// what fired what (trace_slots()).
#include <cstdio>
#include <string>
#include <vector>

#include "boards/inspect.h"
#include "editor/scene_trace.h"
#include "editor/tile_trace.h"
#include "frontend/options.h"
#include "romset/crc32.h"

using namespace tad;

namespace {

Inputs inputs_at(int frame) {
    Inputs in;
    if (frame % 200 >= 10 && frame % 200 < 14) in.player[0] |= kCoin;
    if (frame % 200 >= 40 && frame % 200 < 44) in.player[0] |= kStart;
    if (frame % 7 < 3) in.player[0] |= kButton1;
    in.player[0] |= (frame / 16) % 2 ? kLeft : kRight;
    return in;
}

u32 picture(Game &g) {
    const VideoInfo v = g.video();
    return romset::crc32({reinterpret_cast<const u8 *>(g.frame()), static_cast<size_t>(v.width) * v.height * 4});
}

// A cell the synthetic program writes, with an instruction's operand.
struct Expected {
    int layer, col, row;
    u32 rom, value;
};

bool open(const std::string &roms, frontend::Session &s) {
    frontend::Options o;
    o.roms = roms;
    o.game.clear();
    std::string err;
    if (!frontend::open_session(o, s, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return false;
    }
    return s.game->inspect() != nullptr;
}

bool trace(const std::string &roms, bool synthetic) {
    frontend::Session s;
    if (!open(roms, s)) return false;
    const std::string board = s.set.def->board;
    std::printf("%s:\n", board.c_str());
    // The work and video RAM.
    u32 from = 0x80000, to = 0x90000;
    std::vector<Expected> expected;
    if (board == "bloodbro") {
        expected = {{0, 2, 2, 0x436, 0x1000}, {1, 8, 8, 0x43e, 0x3001}, {2, 4, 4, 0x446, 0x1001}};
    } else if (board == "cabal") {
        from = 0x40000;
        expected = {{1, 4, 4, 0x41e, 0x0401}};
    } else if (board == "toki") {
        from = 0x60000;
        to = 0x70000;
        expected = {{0, 2, 2, 0x42e, 0x1000}, {2, 4, 4, 0x436, 0x1001}};
    } else {
        std::printf("  not a 68000 board\n");
        return false;
    }
    if (!synthetic) expected.clear();
    Game &game = *s.game;
    Inspect *ins = game.inspect();
    const std::span<const u8> rom = s.set.region("maincpu");
    constexpr int kBefore = 0, kTraced = 200;  // from reset: the synthetic program sets RAM up then
    for (int f = 0; f < kBefore; ++f) game.run_frame(inputs_at(f));
    std::vector<u8> start, end;
    game.save_state(start);
    std::vector<u32> pictures;
    for (int f = kBefore; f < kBefore + kTraced; ++f) {
        game.run_frame(inputs_at(f));
        pictures.push_back(picture(game));
    }
    game.save_state(end);

    game.load_state(start);
    long writes = 0, found = 0, immediates = 0, wrong = 0;
    ins->trace_writes(from, to, [&](const TracedWrite &t) {
        ++writes;
        if (!t.found) return;
        ++found;
        if (t.immediate) ++immediates;
        u32 v = 0;
        for (int i = 0; i < t.size; ++i) v = v << 8 | (t.rom + i < rom.size() ? rom[t.rom + i] : 0x100);
        if (v != t.value && wrong++ < 5)
            std::printf("  %05x <- %x, said to be from %05x, which holds %x\n", t.address, t.value, t.rom, v);
    });
    bool ok = true;
    for (int f = kBefore; f < kBefore + kTraced; ++f) {
        game.run_frame(inputs_at(f));
        if (picture(game) != pictures[static_cast<size_t>(f - kBefore)]) {
            std::printf("  frame %d differs while tracing\n", f);
            ok = false;
            break;
        }
    }
    ins->trace_writes(0, 0, {});
    std::vector<u8> traced_end;
    game.save_state(traced_end);
    if (traced_end != end) {
        std::printf("  the state after tracing differs\n");
        ok = false;
    }
    std::printf("  %ld writes, %ld from the ROM (%ld immediates), %ld wrong\n", writes, found, immediates, wrong);
    if (wrong || found == 0 || immediates == 0) ok = false;

    // The tilemaps' sources over a timeline's first frames, on a new game.
    frontend::Session s2;
    if (!open(roms, s2)) return false;
    Game &g2 = *s2.game;
    editor::Timeline t(g2);
    constexpr int kFrames = 30;
    for (int f = 0; f < kFrames; ++f) t.advance(inputs_at(f));
    const u32 before = picture(g2);
    const editor::TileSources src = editor::trace_tiles(g2, t, 0, kFrames);
    if (t.current() != kFrames || picture(g2) != before) {
        std::printf("  the timeline isn't put back after tracing its tiles\n");
        ok = false;
    }
    long cells = 0, from_rom = 0, bad = 0;
    for (const editor::TileSources::Layer &l : src.layers)
        for (const editor::TileSource &c : l.cells) {
            if (c.frame < 0) continue;
            ++cells;
            if (!c.write.found) continue;
            ++from_rom;
            u32 v = 0;
            for (int i = 0; i < c.write.size; ++i) v = v << 8 | (c.write.rom + i < rom.size() ? rom[c.write.rom + i] : 0x100);
            if (v != c.write.value) ++bad;
        }
    std::printf("  %ld cells written, %ld from the ROM, %ld wrong\n", cells, from_rom, bad);
    if (bad || (synthetic && from_rom == 0)) ok = false;
    for (const Expected &e : expected) {
        const editor::TileSource *c = src.at(e.layer, e.col, e.row);
        if (!c || c->frame < 0 || !c->write.found || !c->write.immediate || c->write.rom != e.rom || c->write.value != e.value ||
            ins->cell_address(e.layer, e.col, e.row) != c->write.address) {
            std::printf("  layer %d cell %d,%d: not from the operand at %05x\n", e.layer, e.col, e.row, e.rom);
            ok = false;
        }
    }

    // What fired what (trace_slots()): the synthetic Blood Bros. program
    // writes an enemy's slot, then a fired thing's type from an operand.
    if (synthetic && board == "bloodbro") {
        const std::vector<editor::SlotLife> lives = editor::trace_slots(g2, t, 0, kFrames);
        int enemy = -1;
        for (size_t i = 0; i < lives.size(); ++i)
            if (lives[i].table == 0 && lives[i].type == 0x11 && lives[i].slot == 0) enemy = static_cast<int>(i);
        bool fired = false;
        for (const editor::SlotLife &l : lives) {
            const editor::TracedField *type = l.field(0);
            if (l.table == 1 && l.type == 4 && l.slot == 0 && enemy >= 0 && l.parent == enemy && type && type->found &&
                type->immediate && type->rom < rom.size() && rom[type->rom] == 4)
                fired = true;
        }
        std::printf("  %zu slot lives; the fired thing %s\n", lives.size(), fired ? "is the enemy's" : "isn't the enemy's");
        if (!fired || t.current() != kFrames) ok = false;
    }
    return ok;
}

}  // namespace

int main(int argc, char **argv) {
    bool ok = true;
    if (argc == 2) {
        for (const char *board : {"bloodbro", "cabal", "toki"}) ok = trace(std::string(argv[1]) + "/" + board, true) && ok;
    } else if (argc == 3 && std::string(argv[1]) == "--roms") {
        ok = trace(argv[2], false);
    } else {
        std::fprintf(stderr, "usage: trace_test DIR | --roms PATH\n");
        return 2;
    }
    std::printf("%s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
