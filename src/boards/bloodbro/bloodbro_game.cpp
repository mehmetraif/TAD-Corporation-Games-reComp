// SPDX-License-Identifier: GPL-3.0-or-later
#include "boards/bloodbro/bloodbro_game.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

namespace tad::bloodbro {

namespace {

u32 long_at(std::span<const u8> p, size_t at) {
    return at + 4 <= p.size() ? (u32{p[at]} << 24) | (u32{p[at + 1]} << 16) | (u32{p[at + 2]} << 8) | p[at + 3] : 0;
}

// The first even address from `from` where `pattern` matches (-1: a wild
// byte), before `to`.
std::optional<size_t> find(std::span<const u8> p, std::span<const int> pattern, size_t from = 0,
                           size_t to = SIZE_MAX) {
    to = std::min(to, p.size());
    for (size_t at = from; at + pattern.size() <= to; at += 2) {
        size_t i = 0;
        while (i < pattern.size() && (pattern[i] < 0 || p[at + i] == pattern[i])) ++i;
        if (i == pattern.size()) return at;
    }
    return std::nullopt;
}

std::string scene_name(u8 id) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "%d-%d", id >> 4, id & 15);
    return buf;
}

}  // namespace

std::vector<SceneInfo> find_scenes(std::span<const u8> p) {
    // The scene loader:
    //   lea     table, a0          41f9 xxxx xxxx
    //   lea     (a0,d0.w), a0      41f0 0000
    //   move.b  (a0)+, $85c29      13d8 0008 5c29
    // with 8 bytes a scene: its id, the enemy gauge, the left and right
    // limits, and the players' y.
    static constexpr std::array<int, 16> kLoader = {0x41, 0xf9, -1,   -1,   -1,   -1,   0x41, 0xf0,
                                                   0x00, 0x00, 0x13, 0xd8, 0x00, 0x08, 0x5c, 0x29};
    // ... and after it, each scene's setup routine:
    //   lea     routines, a0       41f9 xxxx xxxx
    //   movea.l (a0,d0.w), a0      2070 0000
    //   jsr     (a0)               4e90
    static constexpr std::array<int, 12> kSetups = {0x41, 0xf9, -1, -1, -1, -1, 0x20, 0x70, 0x00, 0x00, 0x4e, 0x90};
    // The routines that copy a 16x16 map into the background and foreground
    // layers: lea $8c000 (or $8d000), a1; move.w #15, d7; move.w #15, d6.
    static constexpr std::array<int, 14> kBgCopy = {0x43, 0xf9, 0x00, 0x08, 0xc0, 0x00, 0x3e,
                                                    0x3c, 0x00, 0x0f, 0x3c, 0x3c, 0x00, 0x0f};
    std::array<int, 14> fg_copy = kBgCopy;
    fg_copy[4] = 0xd0;

    const auto loader = find(p, kLoader);
    if (!loader) return {};
    const auto setups = find(p, kSetups, *loader, *loader + 0x400);
    const auto bg_copy = find(p, kBgCopy), fg_copy_at = find(p, fg_copy);
    if (!setups || !bg_copy || !fg_copy_at) return {};
    const u32 table = long_at(p, *loader + 2), routines = long_at(p, *setups + 2);

    std::vector<SceneInfo> out;
    for (u32 i = 0; i < 64; ++i) {
        const u32 at = table + i * 8;
        if (at + 8 > p.size() || p[at] == 0) break;
        SceneInfo s;
        s.name = scene_name(p[at]);
        s.enemies = p[at + 1];
        s.left = p[at + 2];
        s.right = p[at + 3];
        s.entry = at;
        s.setup = long_at(p, routines + i * 4);
        // In the setup routine, up to its first rts:
        //   lea map, a0; jsr copy     41f9 xxxx xxxx 4eb9 cccc cccc
        if (s.setup + 2 > p.size()) break;
        size_t end = s.setup;
        while (end + 2 <= p.size() && !(p[end] == 0x4e && p[end + 1] == 0x75)) end += 2;
        for (size_t a = s.setup; a + 12 <= end; a += 2) {
            if (p[a] != 0x41 || p[a + 1] != 0xf9 || p[a + 6] != 0x4e || p[a + 7] != 0xb9) continue;
            const u32 map = long_at(p, a + 2), copy = long_at(p, a + 8);
            if (map + 0x200 > p.size()) continue;  // 16 x 16 words
            // Layers 0 and 1 of Board::tile_layers(): the background and
            // the foreground.
            if (copy == *bg_copy) s.maps.push_back({0, map, 16, 16});
            if (copy == *fg_copy_at) s.maps.push_back({1, map, 16, 16});
        }
        out.push_back(std::move(s));
    }
    return out;
}

GameState game_state(const RamView &ram, const std::vector<SceneInfo> &scenes) {
    GameState g;
    if (scenes.empty() || ram.words.empty()) return g;
    const u8 flags = ram.byte(ram::kGameFlags), id = ram.byte(ram::kSceneId);
    const int index = ram.byte(ram::kScene);
    const bool in_scene = index < static_cast<int>(scenes.size()) && scenes[static_cast<size_t>(index)].name == scene_name(id);
    if (in_scene) {
        g.scene = index;
        g.enemies = ram.byte(ram::kEnemies);
        g.enemies_left = ram.byte(ram::kEnemiesLeft);
    }
    if (flags & 0x80) {  // a game
        g.section = id == 0x55 ? "ending" : in_scene ? scene_name(id) : "game";
    } else if ((flags & 0x07) && ram.byte(ram::kAttractScreen) == 1) {
        g.section = in_scene ? "demo " + scene_name(id) : "demo";
    } else {
        switch (ram.byte(ram::kAttractScreen)) {
        case 4: g.section = "TAD logo"; break;
        case 2: g.section = "title"; break;
        default: g.section = "high scores"; break;
        }
        g.scene = -1;
        g.enemies = g.enemies_left = -1;
    }
    return g;
}

}  // namespace tad::bloodbro
