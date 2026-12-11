// SPDX-License-Identifier: GPL-3.0-or-later
// Save states on every board, on the synthetic sets (state_test DIR, DIR
// holding cabal/, toki/, bloodbro/, exzisus/), or on any set given with
// --roms. A state saved after some frames, loaded into the same game and
// into a new one, must give the same frames, sound and state as the run it
// was saved from; a state from another board, or cut short, must not load,
// and one with damaged values must not take the game with it.
// The editor's hidden layers change the pictures, never the game.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "boards/inspect.h"
#include "frontend/options.h"
#include "romset/crc32.h"

using namespace tad;

namespace {

struct Run {
    std::vector<u32> frames, sounds;
    std::vector<u8> end;
};

// Inputs that change: a coin, start, then the stick and buttons.
Inputs inputs_at(int frame) {
    Inputs in;
    if (frame % 200 >= 10 && frame % 200 < 14) in.player[0] |= kCoin;
    if (frame % 200 >= 40 && frame % 200 < 44) in.player[0] |= kStart;
    if (frame % 7 < 3) in.player[0] |= kButton1;
    in.player[0] |= (frame / 16) % 2 ? kLeft : kRight;
    if (frame % 11 == 0) in.player[1] |= kButton2;
    return in;
}

Run play(Game &game, int from, int count) {
    Run r;
    for (int f = from; f < from + count; ++f) {
        game.run_frame(inputs_at(f));
        const VideoInfo v = game.video();
        r.frames.push_back(romset::crc32({reinterpret_cast<const u8 *>(game.frame()),
                                          static_cast<size_t>(v.width) * v.height * 4}));
        const std::vector<s16> &a = game.audio();
        r.sounds.push_back(romset::crc32({reinterpret_cast<const u8 *>(a.data()), a.size() * 2}));
    }
    game.save_state(r.end);
    return r;
}

bool same(const char *what, const Run &a, const Run &b) {
    for (size_t i = 0; i < a.frames.size(); ++i) {
        if (a.frames[i] != b.frames[i] || a.sounds[i] != b.sounds[i]) {
            std::printf("  %s: frame %zu differs (picture %08x/%08x, sound %08x/%08x)\n", what, i, a.frames[i],
                        b.frames[i], a.sounds[i], b.sounds[i]);
            return false;
        }
    }
    if (a.end != b.end) {
        std::printf("  %s: the states at the end differ\n", what);
        return false;
    }
    return true;
}

bool open(const std::filesystem::path &roms, frontend::Session &session) {
    frontend::Options o;
    o.roms = roms;
    o.game.clear();
    std::string error;
    if (!frontend::open_session(o, session, error)) {
        std::printf("%s: %s\n", roms.string().c_str(), error.c_str());
        return false;
    }
    return true;
}

bool check(const std::filesystem::path &roms, int before, int after) {
    frontend::Session a, b;
    if (!open(roms, a) || !open(roms, b)) return false;
    Game &game = *a.game;
    game.reset();
    play(game, 0, before);
    std::vector<u8> saved;
    if (!game.save_state(saved)) {
        std::printf("%s: no save states\n", roms.string().c_str());
        return false;
    }
    const Run first = play(game, before, after);

    bool ok = true;
    // Back to the saved state in the same game.
    if (!game.load_state(saved)) {
        std::printf("  the state didn't load\n");
        return false;
    }
    ok &= same("loaded into the same game", first, play(game, before, after));

    // Into a new game, which hasn't run at all.
    Game &other = *b.game;
    other.reset();
    if (!other.load_state(saved)) {
        std::printf("  the state didn't load into a new game\n");
        return false;
    }
    ok &= same("loaded into a new game", first, play(other, before, after));

    // Every layer hidden: other pictures, the same game.
    if (Inspect *inspect = other.inspect(); inspect && !inspect->layers().empty()) {
        inspect->set_hidden_layers((1u << inspect->layers().size()) - 1);
        other.load_state(saved);
        const Run hidden = play(other, before, after);
        inspect->set_hidden_layers(0);
        if (hidden.end != first.end || hidden.sounds != first.sounds) {
            std::printf("  hiding the layers changed the game\n");
            ok = false;
        }
        if (hidden.frames == first.frames) {
            std::printf("  hiding the layers didn't change the pictures\n");
            ok = false;
        }
    }

    // A state cut short, or with a byte of its header changed, doesn't load
    // and leaves the game as it was.
    std::vector<u8> now, after_fail;
    other.save_state(now);
    std::vector<u8> cut(saved.begin(), saved.end() - 1), bad = saved;
    bad[0] ^= 1;
    if (other.load_state(cut) || other.load_state(bad)) {
        std::printf("  a broken state loaded\n");
        ok = false;
    }
    other.save_state(after_fail);
    if (after_fail != now) {
        std::printf("  a state that didn't load changed the game\n");
        ok = false;
    }
    // A damaged state: each byte of the first 64 after a part's tag, and of
    // the state's last 64, set to ff in turn. Such a state loads or doesn't,
    // and the game runs on either way (no value in it is taken as an index
    // or a clock unchecked); the good state then plays as it did.
    std::vector<size_t> spots;
    for (size_t i = 0; i + 4 <= saved.size(); ++i) {
        bool tag = saved[i] != ' ';
        for (size_t k = 0; k < 4; ++k) {
            const u8 c = saved[i + k];
            tag &= (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ';
        }
        for (size_t k = 4; tag && k < 68 && i + k < saved.size(); ++k) spots.push_back(i + k);
    }
    for (size_t i = saved.size() > 64 ? saved.size() - 64 : 0; i < saved.size(); ++i) spots.push_back(i);
    int loaded = 0;
    for (const size_t at : spots) {
        if (saved[at] == 0xff) continue;
        std::vector<u8> damaged = saved;
        damaged[at] = 0xff;
        if (!other.load_state(damaged)) continue;
        ++loaded;
        other.run_frame(inputs_at(before));
    }
    if (!other.load_state(saved) || !same("after the damaged states", first, play(other, before, after))) {
        std::printf("  the game wasn't the same after %d damaged states had loaded\n", loaded);
        ok = false;
    }
    // Frames run without their pictures (Game::set_drawing(), for the frames
    // on the way to another): the same sound and state, and the same
    // picture whenever one is drawn.
    if (other.load_state(saved)) {
        Run undrawn = first;
        bool pictures = true;
        for (int f = before; f < before + after; ++f) {
            const bool drawn = f % 5 == 4 || f + 1 == before + after;
            other.set_drawing(drawn);
            other.run_frame(inputs_at(f));
            other.set_drawing(true);
            const size_t i = static_cast<size_t>(f - before);
            const VideoInfo v = other.video();
            const u32 picture = romset::crc32(
                {reinterpret_cast<const u8 *>(other.frame()), static_cast<size_t>(v.width) * v.height * 4});
            if (drawn) undrawn.frames[i] = picture;
            // Not drawn: the picture before stays.
            else pictures = pictures && (i == 0 || picture == undrawn.frames[i - 1]), undrawn.frames[i] = picture;
            const std::vector<s16> &a = other.audio();
            undrawn.sounds[i] = romset::crc32({reinterpret_cast<const u8 *>(a.data()), a.size() * 2});
        }
        other.save_state(undrawn.end);
        // The frames not drawn are compared as drawn ones' pictures only.
        for (int f = before; f < before + after; ++f)
            if (!(f % 5 == 4 || f + 1 == before + after)) undrawn.frames[static_cast<size_t>(f - before)] = first.frames[static_cast<size_t>(f - before)];
        if (!pictures || !same("with frames not drawn", first, undrawn)) {
            std::printf("  frames run without their pictures: not the same game%s\n", pictures ? "" : " (a picture changed without being drawn)");
            ok = false;
        }
    } else {
        ok = false;
    }
    std::printf("%s: %s (%zu bytes of state; %d of %zu damaged states loaded)\n", roms.string().c_str(),
                ok ? "ok" : "FAILED", saved.size(), loaded, spots.size());
    return ok;
}

}  // namespace

int main(int argc, char **argv) {
    int before = 120, after = 240;
    std::vector<std::filesystem::path> sets;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--roms" && i + 1 < argc) sets.emplace_back(argv[++i]);
        else if (a == "--frames" && i + 2 < argc) before = std::atoi(argv[++i]), after = std::atoi(argv[++i]);
        else
            for (const char *board : {"cabal", "toki", "bloodbro", "exzisus"})
                sets.push_back(std::filesystem::path(a) / board);
    }
    if (sets.empty()) {
        std::fprintf(stderr, "usage: state_test DIR | --roms PATH... [--frames BEFORE AFTER]\n");
        return 2;
    }
    bool ok = true;
    for (const auto &set : sets) ok &= check(set, before, after);

    // A state from one board doesn't load into another.
    if (sets.size() > 1) {
        frontend::Session a, b;
        if (open(sets[0], a) && open(sets[1], b)) {
            std::vector<u8> s;
            a.game->save_state(s);
            if (b.game->load_state(s)) {
                std::printf("a %s state loaded into %s\n", sets[0].string().c_str(), sets[1].string().c_str());
                ok = false;
            }
        }
    }
    return ok ? 0 : 1;
}
