// SPDX-License-Identifier: GPL-3.0-or-later
// Checks what the editor reads of Blood Bros.' program, on a program put
// together here (no game data): the scenes found by the code that loads
// them, each with its maps (or none, keeping the scene before's), and the
// game's state read from its RAM.
#include <cstdio>
#include <initializer_list>
#include <vector>

#include "boards/bloodbro/bloodbro_game.h"
#include "synthetic.h"

using namespace tad;
using namespace synthetic;

namespace {

struct Program {
    std::vector<u8> bytes = std::vector<u8>(0x1800, 0);
    void words(u32 at, std::initializer_list<u16> ws) {
        for (u16 w : ws) {
            bytes[at++] = static_cast<u8>(w >> 8);
            bytes[at++] = static_cast<u8>(w);
        }
    }
    void put_long(u32 at, u32 v) { words(at, {static_cast<u16>(v >> 16), static_cast<u16>(v)}); }
};

constexpr u32 kTable = 0x800, kRoutines = 0x900, kBgCopy = 0x200, kFgCopy = 0x240;

Program program() {
    Program p;
    // Some code before, then the scene loader and the setup call after it.
    p.words(0x100, {0x4e71, 0x41f9, 0, kTable, 0x41f0, 0x0000, 0x13d8, 0x0008, 0x5c29, 0x4e71});
    p.words(0x140, {0x41f9, 0, kRoutines, 0x2070, 0x0000, 0x4e90, 0x4e75});
    // The map copiers.
    p.words(kBgCopy, {0x43f9, 0x0008, 0xc000, 0x3e3c, 0x000f, 0x3c3c, 0x000f, 0x4e75});
    p.words(kFgCopy, {0x43f9, 0x0008, 0xd000, 0x3e3c, 0x000f, 0x3c3c, 0x000f, 0x4e75});
    // Three scenes: id, gauge, left, right, y...
    p.words(kTable, {0x1108, 0x20b8, 0x9000, 0, 0x120c, 0x18c0, 0x9000, 0, 0x2110, 0x20b8, 0x9000, 0});
    p.put_long(kRoutines, 0xa00);
    p.put_long(kRoutines + 4, 0xa40);
    p.put_long(kRoutines + 8, 0xa80);
    // 1-1 sets both maps up; 1-2 only the background; 2-1 none of them,
    // and a map past its rts doesn't count.
    p.words(0xa00, {0x41f9, 0, 0x1000, 0x4eb9, 0, kBgCopy, 0x41f9, 0, 0x1200, 0x4eb9, 0, kFgCopy, 0x4e75});
    p.words(0xa40, {0x7000, 0x41f9, 0, 0x1400, 0x4eb9, 0, kBgCopy, 0x4e75});
    p.words(0xa80, {0x4e75, 0x41f9, 0, 0x1600, 0x4eb9, 0, kBgCopy});
    return p;
}

struct Ram {
    std::vector<u16> words = std::vector<u16>(0x6000 / 2, 0);
    void byte(u32 address, u8 v) {
        u16 &w = words[(address - 0x80000) >> 1];
        w = address & 1 ? static_cast<u16>((w & 0xff00) | v) : static_cast<u16>((w & 0x00ff) | (v << 8));
    }
    RamView view() const { return {0x80000, words}; }
};

}  // namespace

int main() {
    namespace ram = bloodbro::ram;
    std::printf("bloodbro: scenes\n");
    const Program p = program();
    const std::vector<SceneInfo> scenes = bloodbro::find_scenes(p.bytes);
    check(scenes.size() == 3, "three scenes, up to the table's end");
    if (scenes.size() == 3) {
        check(scenes[0].name == "1-1" && scenes[1].name == "1-2" && scenes[2].name == "2-1", "named by their ids");
        check(scenes[1].enemies == 12 && scenes[1].left == 0x18 && scenes[1].right == 0xc0, "gauge and walk limits");
        check(scenes[0].entry == kTable + 0 && scenes[2].entry == kTable + 16 && scenes[1].setup == 0xa40,
              "their table entries and setup routines");
        check(scenes[0].maps.size() == 2 && scenes[0].maps[0].layer == 0 && scenes[0].maps[0].address == 0x1000 &&
                  scenes[0].maps[1].layer == 1 && scenes[0].maps[1].address == 0x1200,
              "1-1: a background and a foreground map");
        check(scenes[1].maps.size() == 1 && scenes[1].maps[0].layer == 0 && scenes[1].maps[0].address == 0x1400,
              "1-2: the background only");
        check(scenes[2].maps.empty(), "2-1: none (a map after the rts is not its)");
    }
    {
        Program other = program();
        other.words(0x110, {0x5c2a});  // it loads another byte: not the loader
        check(bloodbro::find_scenes(other.bytes).empty(), "another program: no scenes");
    }

    std::printf("bloodbro: game state\n");
    Ram r;
    r.byte(ram::kAttractScreen, 4);
    check(bloodbro::game_state(r.view(), scenes).section == "TAD logo", "the TAD logo");
    r.byte(ram::kAttractScreen, 2);
    check(bloodbro::game_state(r.view(), scenes).section == "title", "the title");
    r.byte(ram::kAttractScreen, 0);
    check(bloodbro::game_state(r.view(), scenes).section == "high scores", "the high scores");

    r.byte(ram::kGameFlags, 0x01);
    r.byte(ram::kAttractScreen, 1);
    r.byte(ram::kScene, 0);
    r.byte(ram::kSceneId, 0x11);
    GameState g = bloodbro::game_state(r.view(), scenes);
    check(g.section == "demo 1-1" && g.scene == 0, "the demo, in 1-1");

    r.byte(ram::kGameFlags, 0x80);
    r.byte(ram::kScene, 1);
    r.byte(ram::kSceneId, 0x12);
    r.byte(ram::kEnemies, 12);
    r.byte(ram::kEnemiesLeft, 5);
    g = bloodbro::game_state(r.view(), scenes);
    check(g.section == "1-2" && g.scene == 1 && g.enemies == 12 && g.enemies_left == 5,
          "a game in 1-2, 5 of 12 enemies left");

    r.byte(ram::kSceneId, 0x21);  // the index and the id disagree: between scenes
    g = bloodbro::game_state(r.view(), scenes);
    check(g.section == "game" && g.scene == -1 && g.enemies == -1, "between scenes: a game, no scene");

    r.byte(ram::kSceneId, 0x55);
    check(bloodbro::game_state(r.view(), scenes).section == "ending", "the ending");
    check(bloodbro::game_state(r.view(), {}).section.empty(), "no scenes known: nothing told");

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
