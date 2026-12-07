// SPDX-License-Identifier: GPL-3.0-or-later
// The write tracer (Inspect::trace_writes) on Blood Bros.: trace_test DIR
// (DIR holding bloodbro/), or --roms PATH. Tracing must not change the game
// (it runs interpreted: the same frames and state as native code), and each
// value it says came from the ROM must be there.
#include <cstdio>
#include <string>
#include <vector>

#include "boards/inspect.h"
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

}  // namespace

int main(int argc, char **argv) {
    std::string roms;
    if (argc == 2) roms = std::string(argv[1]) + "/bloodbro";
    else if (argc == 3 && std::string(argv[1]) == "--roms") roms = argv[2];
    else {
        std::fprintf(stderr, "usage: trace_test DIR | --roms PATH\n");
        return 2;
    }
    frontend::Options o;
    o.roms = roms;
    o.game.clear();
    frontend::Session s;
    std::string err;
    if (!frontend::open_session(o, s, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    Game &game = *s.game;
    Inspect *ins = game.inspect();
    if (!ins) return 1;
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
    ins->trace_writes(0x80000, 0x90000, [&](const TracedWrite &t) {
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
    std::printf("%ld writes, %ld from the ROM (%ld immediates), %ld wrong\n", writes, found, immediates, wrong);
    if (wrong || found == 0 || immediates == 0) ok = false;
    std::printf("%s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
