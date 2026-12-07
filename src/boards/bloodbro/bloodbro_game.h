// SPDX-License-Identifier: GPL-3.0-or-later
// What the Blood Bros. program does, as the editor needs it: where it keeps
// the game's state in RAM, and where its scenes are defined in the program
// ROM. Nothing here comes from the ROMs: the scenes are found in the dump
// by the code that loads them, so every version of the program works.
#pragma once

#include <span>
#include <vector>

#include "boards/inspect.h"

namespace tad::bloodbro {

// Work RAM (the same in every version dumped).
namespace ram {
constexpr u32 kGameFlags = 0x80058;     // bit 7: a game is on; bits 0-2: the attract mode's demo
constexpr u32 kAttractScreen = 0x85aeb; // 0 high scores, 4 TAD logo, 2 title, 1 demo
constexpr u32 kEnemies = 0x85c20;       // the scene's enemy gauge, full
constexpr u32 kEnemiesLeft = 0x85c21;   // ... and now
constexpr u32 kFirstScene = 0x85c24;    // a new game begins at the scene after this one (ff: the first)
constexpr u32 kScene = 0x85c28;         // the scene, counted from 0
constexpr u32 kSceneId = 0x85c29;       // the scene as stage and screen: 0x23 is 2-3; 0x55 the ending
}  // namespace ram

// The scenes of the program ROM (empty if it isn't one this knows).
std::vector<SceneInfo> find_scenes(std::span<const u8> program);
GameState game_state(const RamView &ram, const std::vector<SceneInfo> &scenes);

}  // namespace tad::bloodbro
